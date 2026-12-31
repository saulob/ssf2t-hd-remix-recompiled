# Checks of a finished Windows package and of the sources it was built from, shared by package-release.ps1 and
# test-package-security.ps1. Dot-source it. They only read: nothing in the package is started and git writes nothing.

# What decides the bytes of the package. generated\ and assets\characters are not in git and have checks of their own.
$PackageSources = @('CMakeLists.txt', 'CMakePresets.json', 'LICENSE', 'assets', 'cmake', 'config', 'src', 'packaging', 'patches',
    'third_party', 'tools/build.ps1', 'tools/build-updater.ps1', 'tools/build-patched-rexruntime.ps1', 'tools/rexruntime-patch.ps1', 'tools/sdk-workspace.ps1',
    'tools/guest-code.ps1', 'tools/character-packages.ps1')

# The files that differ from a commit. Line endings and permissions are no difference: git stores LF and 100644 for both systems.
function Get-SourceChanges([string]$Repository, [string]$Commit, [string[]]$Paths = $PackageSources) {
    $git = @('--no-optional-locks', '-C', $Repository, '-c', 'core.autocrlf=true', '-c', 'core.safecrlf=false', '-c', 'core.fileMode=false')
    $changed = @(git @git diff --name-only $Commit -- @Paths)
    if ($LASTEXITCODE) { throw "git cannot compare the sources with $Commit" }
    $added = @(git @git ls-files --others --exclude-standard -- @Paths)
    if ($LASTEXITCODE) { throw 'git cannot list the untracked files' }
    return @($changed + $added | Sort-Object -Unique)
}

function Get-PackageCommit([string]$Repository, [string]$Name = 'HEAD') {
    $commit = git -C $Repository rev-parse --verify --quiet "$Name^{commit}"
    if ($LASTEXITCODE -or -not $commit) { throw "Unknown commit $Name (a release needs the git repository it is built from)" }
    return $commit
}

function Assert-PackageSource([string]$Repository, [string]$Commit) {
    $changes = @(Get-SourceChanges $Repository $Commit)
    if ($changes.Count) { throw "The sources differ from commit $($Commit.Substring(0, 7)). Commit them first:`n  $($changes -join "`n  ")" }
}

# One line per file: SHA-256 and path.
function Get-ComponentLines([string]$Folder) {
    $base = (Resolve-Path -LiteralPath $Folder).Path.TrimEnd('\')
    $lines = foreach ($file in Get-ChildItem -LiteralPath $base -Recurse -File -Force) {
        "$((Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()) $($file.FullName.Substring($base.Length + 1).Replace('\', '/'))"
    }
    return @($lines | Sort-Object { $_.Substring(65) } -CaseSensitive -Culture '')
}

function Write-PackageManifest([string]$Manifest, [string]$Package, [string]$Folder, [string]$Commit) {
    $lines = @("package $(Split-Path $Package -Leaf)", "sha256 $((Get-FileHash -LiteralPath $Package -Algorithm SHA256).Hash.ToLowerInvariant())",
        "source $Commit", 'components') + @(Get-ComponentLines $Folder)
    [IO.File]::WriteAllText($Manifest, ($lines -join "`n") + "`n", (New-Object System.Text.UTF8Encoding $false))
}

function Test-PackageManifest([string]$Manifest, [string]$Package, [string]$Folder) {
    $lines = @(Get-Content -LiteralPath $Manifest)
    $hash = (Get-FileHash -LiteralPath $Package -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($lines.Count -lt 5 -or $lines[0] -cne "package $(Split-Path $Package -Leaf)" -or $lines[1] -cne "sha256 $hash" -or $lines[3] -cne 'components') {
        return "$Manifest is the manifest of another package"
    }
    foreach ($difference in Compare-Object @($lines[4..($lines.Count - 1)]) @(Get-ComponentLines $Folder) -CaseSensitive) {
        "differs from the manifest: $($difference.InputObject.Substring(65))"
    }
}

# The hash a package has in its .sha256 and .manifest must be its own, and the documents must name no other package as the download.
function Test-ReleaseRecords([string]$Dist, [string]$Notes, [string]$Version) {
    $hashes = foreach ($leaf in "SSF2THDRemix-v$Version-windows-x64.zip", "SSF2THDRemix-v$Version-x86_64.AppImage") {
        $package = Join-Path $Dist $leaf
        if (-not (Test-Path -LiteralPath $package -PathType Leaf)) { "missing $package"; continue }
        Test-PackageSum $package
        $hash = (Get-FileHash -LiteralPath $package -Algorithm SHA256).Hash.ToLowerInvariant()
        $manifest = [IO.Path]::ChangeExtension($package, '.manifest')
        if (-not (Test-Path -LiteralPath $manifest -PathType Leaf)) { "missing $manifest" }
        elseif (@(Get-Content -LiteralPath $manifest -TotalCount 2)[1] -cne "sha256 $hash") { "$manifest is the manifest of another package" }
        [pscustomobject]@{ Leaf = $leaf; Hash = $hash }
    }
    $hashes | Where-Object { $_ -is [string] }
    $current = @($hashes | Where-Object { $_ -isnot [string] })
    $documents = @($Notes) + @(Get-ChildItem -LiteralPath $Dist -File | Where-Object { $_.Name -match "-v$([regex]::Escape($Version))\.(md|json)$" } | ForEach-Object FullName)
    foreach ($document in $documents) {
        $text = [IO.File]::ReadAllText($document)
        $named = @([regex]::Matches($text, '(?<![0-9a-fA-F])[0-9a-fA-F]{64}(?![0-9a-fA-F])') | ForEach-Object { $_.Value.ToLowerInvariant() })
        foreach ($package in $current) { if ($text.Contains($package.Leaf) -and $named -cnotcontains $package.Hash) { "$document does not name the SHA-256 of $($package.Leaf)" } }
        # An analysis request also lists earlier packages and the tools they were made with.
        if ((Split-Path $document -Leaf) -like 'microsoft-analysis-request-*') { continue }
        foreach ($hash in $named | Sort-Object -Unique) { if ($current.Hash -cnotcontains $hash) { "$document names a file that is not a current package: $hash" } }
    }
    Get-ChildItem -LiteralPath $Dist -Directory | ForEach-Object { Get-ChildItem -LiteralPath $_.FullName -Recurse -File -Include '*.zip', '*.AppImage' } |
        ForEach-Object { "a package outside the release folder: $($_.FullName)" }
}

# "<name>.sha256" is the file the updater reads.
function Test-PackageSum([string]$Package) {
    $sums = [IO.Path]::ChangeExtension($Package, '.sha256')
    if (-not (Test-Path -LiteralPath $sums -PathType Leaf)) { return "missing $sums" }
    $hash = (Get-FileHash -LiteralPath $Package -Algorithm SHA256).Hash.ToLowerInvariant()
    if ((Get-Content -LiteralPath $sums -Raw).Trim() -cne "$hash  $(Split-Path $Package -Leaf)") { return "$sums does not match $Package" }
}
