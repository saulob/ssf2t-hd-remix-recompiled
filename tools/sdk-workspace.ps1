# The one place that decides where the ReXGlue source of the active baseline lives, and whether a folder may be used as it.
# Dot-sourced by rexruntime-patch.ps1. Resolution never modifies, moves or deletes a folder.

$SdkWorkspaceOverrideVariables = @('SSF2T_SDK_SOURCE')

function Get-SdkWorkspaceFolderName($Baseline) {
    $commit = [string]$Baseline['SDK_COMMIT']
    if ($commit.Length -lt 12) { throw 'baseline.env has no SDK_COMMIT' }
    return "rexglue-sdk-$($Baseline['SDK_VERSION'])-$($commit.Substring(0, 12))"
}

function Get-SdkWorkspaceHead([string]$Path) {
    if (-not (Test-Path -LiteralPath (Join-Path $Path '.git'))) { return '' }
    $head = & git -C $Path rev-parse HEAD 2>$null
    if ($LASTEXITCODE) { return '' }
    return "$head".Trim()
}

# missing, empty, foreign (not a git checkout), wrong-commit or ready.
function Get-SdkWorkspaceState([string]$Path, $Baseline) {
    if (-not (Test-Path -LiteralPath $Path)) { return [pscustomobject]@{ State = 'missing'; Commit = '' } }
    if (-not (Test-Path -LiteralPath $Path -PathType Container) -or
        -not (Test-Path -LiteralPath (Join-Path $Path '.git'))) {
        $any = Test-Path -LiteralPath $Path -PathType Container
        if ($any) { $any = [bool](Get-ChildItem -LiteralPath $Path -Force | Select-Object -First 1) }
        return [pscustomobject]@{ State = $(if ($any) { 'foreign' } else { 'empty' }); Commit = '' }
    }
    $commit = Get-SdkWorkspaceHead $Path
    $state = if ($commit -eq $Baseline['SDK_COMMIT']) { 'ready' } else { 'wrong-commit' }
    return [pscustomobject]@{ State = $state; Commit = $commit }
}

function Resolve-SdkWorkspacePath([string]$Root, [string]$Candidate) {
    if ([string]::IsNullOrWhiteSpace($Candidate)) { throw 'The SDK workspace path is empty' }
    $full = if ([IO.Path]::IsPathRooted($Candidate)) { $Candidate } else { Join-Path $Root $Candidate }
    return Get-CanonicalSdkPath $full
}

function Get-CanonicalSdkPath([string]$Path) {
    $full = [IO.Path]::GetFullPath($Path)
    if ($full.Length -gt 3) { $full = $full.TrimEnd('\', '/') }
    return $full
}

# A workspace is reset to the pinned commit before the patches are applied, so it must never be the repository, one of its
# ancestors, a repository metadata folder or a drive root.
function Assert-SdkWorkspaceSafe([string]$Root, [string]$Path) {
    $full = Get-CanonicalSdkPath $Path
    $repo = Get-CanonicalSdkPath $Root
    $comparison = [StringComparison]::OrdinalIgnoreCase
    if ($full.Length -le 3) { throw "SDK workspace '$Path' is a drive root" }
    if ($repo.Equals($full, $comparison) -or $repo.StartsWith($full + '\', $comparison)) {
        throw "SDK workspace '$Path' is the repository or one of its ancestors"
    }
    foreach ($segment in ($full -split '[\\/]')) {
        if ($segment -in @('.git', '.claude', '..', '.')) { throw "SDK workspace '$Path' contains the forbidden segment '$segment'" }
    }
}

# A project-managed folder that holds something else is left alone and the next free numbered sibling is used.
function Get-UsableDefaultSdkWorkspace([string]$Path, $Baseline) {
    for ($n = 1; $n -le 99; $n++) {
        $candidate = if ($n -eq 1) { $Path } else { "$Path-$n" }
        if ((Get-SdkWorkspaceState $candidate $Baseline).State -in @('missing', 'empty', 'ready')) { return $candidate }
    }
    throw "No usable SDK workspace next to $Path"
}

# Normal builds use out\rexglue-sdk-<version>-<commit>; -WorkDir and SSF2T_SDK_SOURCE are optional overrides.
function Resolve-SdkWorkspace([string]$Root, $Baseline, [string]$WorkDir = '') {
    $origin = ''
    $path = ''
    if ($WorkDir) {
        $origin = 'WorkDir'
        $path = Resolve-SdkWorkspacePath $Root $WorkDir
    } else {
        foreach ($name in $SdkWorkspaceOverrideVariables) {
            $value = [Environment]::GetEnvironmentVariable($name)
            if ($value) { $origin = $name; $path = Resolve-SdkWorkspacePath $Root $value; break }
        }
    }
    if (-not $path) {
        $origin = 'default'
        $path = Get-UsableDefaultSdkWorkspace (Join-Path $Root (Join-Path 'out' (Get-SdkWorkspaceFolderName $Baseline))) $Baseline
    }
    Assert-SdkWorkspaceSafe $Root $path
    $state = Get-SdkWorkspaceState $path $Baseline
    return [pscustomobject]@{ Path = $path; Origin = $origin; State = $state.State; Commit = $state.Commit }
}

# The reason a workspace cannot be used, or an empty string. Missing and empty folders are fine: the build fetches into them.
function Get-SdkWorkspaceProblem($Workspace, $Baseline) {
    switch ($Workspace.State) {
        'wrong-commit' {
            return "SDK workspace $($Workspace.Path) is ReXGlue $($Workspace.Commit); the active baseline needs $($Baseline['SDK_TAG']) $($Baseline['SDK_COMMIT']). Nothing was changed. Remove the -WorkDir or SSF2T_SDK_SOURCE override so the build uses its own workspace under out\."
        }
        'foreign' {
            return "SDK workspace $($Workspace.Path) is not empty and is not a git checkout. Nothing was changed. Remove the -WorkDir or SSF2T_SDK_SOURCE override so the build uses its own workspace under out\."
        }
    }
    return ''
}

# The workspace a read-only consumer (the tests) may use: ready and at the pinned commit, otherwise null.
function Get-ReadySdkWorkspace([string]$Root, $Baseline) {
    try { $workspace = Resolve-SdkWorkspace $Root $Baseline } catch { return $null }
    if ($workspace.State -eq 'ready') { return $workspace }
    return $null
}

function Get-SdkPatchSeriesStamp($Baseline, $Patches) {
    $text = "$($Baseline['SDK_COMMIT'])`n" + (($Patches | ForEach-Object { "$($_.Name) $(Get-FileSha256 $_.Path)" }) -join "`n")
    $sha = [Security.Cryptography.SHA256]::Create()
    try { return [BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($text))).Replace('-', '') } finally { $sha.Dispose() }
}

function Get-SdkWorkspaceStampPath([string]$Src) { Join-Path $Src 'out\ssf2t-patch-series.stamp' }

# The submodules that are not at the commit the SDK pins. The diff stamp does not see a clean checkout of another commit.
function Get-SdkSubmoduleDrift([string]$Src) {
    $status = @(& git -C $Src submodule status --recursive 2>$null)
    if ($LASTEXITCODE) { return 'the submodules cannot be read' }
    return @($status | Where-Object { $_ -match '^[-+U]\S+ (\S+)' } | ForEach-Object { $Matches[1] })
}

# The reset discards local work, so it runs only on a workspace this tooling prepared (it leaves a stamp before it patches),
# and it says what it discards.
function Assert-SdkWorkspaceResettable([string]$Src) {
    $changed = @(Get-SdkWorkspaceChangedFiles $Src)
    $drift = @(Get-SdkSubmoduleDrift $Src)
    if (-not ($changed.Count + $drift.Count)) { return }
    if (-not (Test-Path -LiteralPath (Get-SdkWorkspaceStampPath $Src) -PathType Leaf)) {
        throw "SDK workspace $Src has $($changed.Count) changed files and $($drift.Count) submodules at another commit, and was not prepared by this build. Nothing was changed. Move or remove it, or remove the -WorkDir or SSF2T_SDK_SOURCE override."
    }
    Write-Host "Resetting the SDK workspace: $($changed.Count) files differ from the pinned commit and $($drift.Count) submodules are at another commit."
}

function Test-SdkWorkspacePatched([string]$Src, [string]$SeriesStamp) {
    $file = Get-SdkWorkspaceStampPath $Src
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { return $false }
    if (@(Get-SdkSubmoduleDrift $Src).Count) { return $false }
    return ([IO.File]::ReadAllText($file).Trim() -eq "$SeriesStamp $(Get-SdkWorkspaceDiffStamp $Src)")
}

function Write-SdkWorkspaceStamp([string]$Src, [string]$SeriesStamp) {
    $file = Get-SdkWorkspaceStampPath $Src
    New-Item -ItemType Directory -Force (Split-Path $file) | Out-Null
    [IO.File]::WriteAllText($file, "$SeriesStamp $(Get-SdkWorkspaceDiffStamp $Src)")
}

# The submodule folders and the files of the workspace that differ from the pinned commit, as absolute paths.
function Get-SdkWorkspaceChangedFiles([string]$Src) {
    $folders = @($Src)
    $folders += @(& git -C $Src submodule foreach --quiet --recursive 'echo $displaypath' 2>$null | ForEach-Object { Join-Path $Src $_ })
    $files = foreach ($folder in $folders) {
        foreach ($line in (& git -C $folder status --porcelain=v1 --untracked-files=all --ignore-submodules=all 2>$null)) {
            if ($line -match '^.. "?(.+?)"?$' -and $Matches[1] -notmatch '^out/') { Join-Path $folder $Matches[1] }
        }
    }
    return @($files | Sort-Object -Unique)
}

function Get-SdkWorkspaceDiffStamp([string]$Src) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        $text = foreach ($file in (Get-SdkWorkspaceChangedFiles $Src)) {
            $relative = $file.Substring($Src.Length)
            if (Test-Path -LiteralPath $file -PathType Leaf) { "$relative $(Get-FileSha256 $file)" } else { "$relative deleted" }
        }
        return [BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes(($text -join "`n")))).Replace('-', '')
    } finally { $sha.Dispose() }
}

# Content and time of every changed file, taken before a reset so files that come out identical keep their time and the
# incremental build does not recompile them.
function Get-SdkWorkspaceFileTimes([string]$Src) {
    $times = @{}
    foreach ($file in (Get-SdkWorkspaceChangedFiles $Src)) {
        if (Test-Path -LiteralPath $file -PathType Leaf) {
            $times[$file] = [pscustomobject]@{ Hash = Get-FileSha256 $file; Time = (Get-Item -LiteralPath $file).LastWriteTimeUtc }
        }
    }
    return $times
}

function Restore-SdkWorkspaceFileTimes($Times) {
    foreach ($file in $Times.Keys) {
        if ((Test-Path -LiteralPath $file -PathType Leaf) -and (Get-FileSha256 $file) -eq $Times[$file].Hash) {
            (Get-Item -LiteralPath $file).LastWriteTimeUtc = $Times[$file].Time
        }
    }
}
