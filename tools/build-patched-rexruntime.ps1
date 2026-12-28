<#
.SYNOPSIS
  Builds the ReXGlue runtime modules of one configuration from the pinned source with this project's patches and installs
  them into tools\rexglue\<version>\win-amd64, replacing the stock files.

.DESCRIPTION
  patches\rexglue-sdk\baseline.env names the ReXGlue version, commit, modules and hashes. The source is fetched from the
  official repository (network needed the first time) into out\rexglue-sdk-<version>-<commit>, checked against the pinned
  commit, patched with the patches that apply to Windows (NNNN-name.patch and NNNN-name.windows.patch, in name order), and
  built. The modules, their import libraries and the SDK headers the patches change are installed together, because the
  program compiles against those headers; that is why Debug needs the patched build too. The installed files are recorded
  with everything they were built from in rexruntime-patch-<Config>.txt, which build.ps1, package-release.ps1 and every
  CMake build check.
  tools\build.ps1 runs this script by itself when that check fails, so it is only needed by hand for the options below.

.EXAMPLE
  .\tools\build-patched-rexruntime.ps1 -Config Release  # build and install the patched Release modules
  .\tools\build-patched-rexruntime.ps1 -Check -Config Release -Staged build-release   # verify only (the CMake build does)
  .\tools\build-patched-rexruntime.ps1 -Restore         # put the stock files back (the next build.ps1 patches them again)
#>
param(
    [string]$WorkDir,     # ReXGlue source and build folder; default: out\rexglue-sdk-<version>-<commit>, or SSF2T_SDK_SOURCE
    [switch]$Check,       # only verify tools\rexglue, and with -Staged the DLLs in that build folder
    [ValidateSet('Debug', 'RelWithDebInfo', 'Release')]
    [string]$Config = 'Release',
    [string]$Staged,
    [switch]$Restore,     # reinstall the stock files of the configuration from the SDK download and exit
    [int]$Jobs = 0
)
$ErrorActionPreference = 'Stop'

$Root = Split-Path $PSScriptRoot -Parent
. (Join-Path $PSScriptRoot 'rexruntime-patch.ps1')
$Layout = Get-RuntimeLayout $Config
$Baseline = $Layout.Baseline

if ($Check) {
    $problems = @(Test-PatchedRuntime $Layout)
    if ($Staged) {
        $stagedDir = if ([IO.Path]::IsPathRooted($Staged)) { $Staged } else { Join-Path $Root $Staged }
        $problems += @(Test-StagedRuntime $Layout $stagedDir)
    }
    if (-not $problems.Count) { exit 0 }
    Write-Host "ReXGlue: tools\rexglue or the build folder does not match this branch ($Config):"
    foreach ($problem in $problems) { Write-Host "  $problem" }
    Write-Host "Run .\tools\build.ps1 -Config $Config, which rebuilds the runtime and stages it."
    exit 1
}

function Invoke-Native([string]$What, [scriptblock]$Command) {
    & $Command
    if ($LASTEXITCODE) { throw "$What failed ($LASTEXITCODE)" }
}

function Import-VsEnvironment {
    $vsRoot = Get-VisualStudioRoot
    $vsDevCmd = Join-Path $vsRoot 'Common7\Tools\VsDevCmd.bat'
    $llvmBin = Join-Path $vsRoot 'VC\Tools\Llvm\x64\bin'
    $cmakeBin = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'
    $ninjaBin = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja'
    foreach ($tool in @($vsDevCmd, (Join-Path $llvmBin 'clang++.exe'), (Join-Path $cmakeBin 'cmake.exe'), (Join-Path $ninjaBin 'ninja.exe'))) {
        if (-not (Test-Path $tool)) { throw "Required tool not found: $tool" }
    }
    $env:PATH = (($env:PATH -split ';') | Where-Object { $_ -and $_ -notmatch '\\msys64\\' }) -join ';'
    $env:PATH = "$env:PATH;$(Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer')"
    foreach ($line in (cmd.exe /c "`"$vsDevCmd`" -arch=x64 -host_arch=x64 -no_logo >nul && set")) {
        if ($line -match '^([^=]+)=(.*)$') { Set-Item -Path "Env:$($Matches[1])" -Value $Matches[2] }
    }
    if (-not $env:VCToolsVersion) { throw 'VsDevCmd.bat did not set up the x64 environment' }
    $env:PATH = "$llvmBin;$cmakeBin;$ninjaBin;$env:PATH"
}

# Windows checks out the libmspack symlinks as one-line text files; use copies of their targets.
function Repair-SymlinkCopies([string]$Folder) {
    foreach ($line in (git -C $Folder ls-files -s)) {
        if ($line -notmatch '^120000 \S+ \d\t(.+)$') { continue }
        $file = Join-Path $Folder $Matches[1]
        $item = Get-Item -LiteralPath $file
        if ($item.LinkType -or $item.Length -gt 260) { continue }
        $target = Join-Path (Split-Path $file) (Get-Content -LiteralPath $file -Raw).Trim()
        if (Test-Path -LiteralPath $target -PathType Leaf) { Copy-Item -LiteralPath $target $file -Force }
    }
}

# Fetches the pinned source if needed and brings it to the pinned commit plus the Windows patches.
function Initialize-RuntimeSource($Workspace, $Patches) {
    $src = $Workspace.Path
    $problem = Get-SdkWorkspaceProblem $Workspace $Baseline
    if ($problem) { throw $problem }
    if ($Workspace.State -ne 'ready') {
        Write-Host "Fetching ReXGlue $($Baseline['SDK_TAG']) from $($Baseline['SDK_REPO']) (network) into $src..."
        New-Item -ItemType Directory -Force (Split-Path $src) | Out-Null
        Invoke-Native 'git clone' { git clone --branch $Baseline['SDK_TAG'] --depth 1 --recurse-submodules --shallow-submodules --jobs 8 $Baseline['SDK_REPO'] $src }
        $commit = Get-SdkWorkspaceHead $src
        if ($commit -ne $Baseline['SDK_COMMIT']) { throw "$($Baseline['SDK_REPO']) $($Baseline['SDK_TAG']) is $commit; expected $($Baseline['SDK_COMMIT']). $src was left as fetched." }
    }
    $series = Get-SdkPatchSeriesStamp $Baseline $Patches
    if (Test-SdkWorkspacePatched $src $series) { Write-Host 'The ReXGlue source already has the current patches applied'; return }

    Assert-SdkWorkspaceResettable $src
    $times = Get-SdkWorkspaceFileTimes $src
    New-Item -ItemType Directory -Force (Split-Path (Get-SdkWorkspaceStampPath $src)) | Out-Null
    [IO.File]::WriteAllText((Get-SdkWorkspaceStampPath $src), 'incomplete')
    Invoke-Native 'git checkout' { git -C $src checkout -- . }
    # Some patches change files of the SDL3 submodule, which the checkout above does not reset.
    Invoke-Native 'git submodule update' { git -C $src submodule --quiet update --init --recursive --force --depth 1 }
    Invoke-Native 'git submodule clean' { git -C $src submodule foreach --quiet --recursive 'git clean -fdq' }
    Invoke-Native 'git clean' { git -C $src clean -fdq -e out }
    $drift = @(Get-SdkSubmoduleDrift $src)
    if ($drift.Count) { throw "$src does not hold the submodules ReXGlue $($Baseline['SDK_TAG']) pins: $($drift -join ', ')" }
    Repair-SymlinkCopies (Join-Path $src 'thirdparty\libmspack')
    foreach ($patch in $Patches) {
        & git -C $src apply --check $patch.Path
        if ($LASTEXITCODE) { throw "patches\rexglue-sdk\$($patch.Name) no longer applies to ReXGlue $($Baseline['SDK_TAG'])" }
        Invoke-Native "git apply $($patch.Name)" { git -C $src apply $patch.Path }
    }
    Restore-SdkWorkspaceFileTimes $times
    Write-SdkWorkspaceStamp $src $series
}

function Build-Runtime([string]$Src) {
    Import-VsEnvironment
    # -ffile-prefix-map keeps the build folder out of the runtime's log strings.
    $flags = "$RuntimeBuildFlags -ffile-prefix-map=$($Src.Replace('\', '/'))=."
    $targets = Get-RuntimeBuildTargets $Layout
    $parallel = @(if ($Jobs -gt 0) { '--parallel'; $Jobs } else { '--parallel' })
    Push-Location $Src
    try {
        Invoke-Native 'ReXGlue configure' { cmake --preset $RuntimePreset '-DREXGLUE_BUILD_TESTS=OFF' "-DCMAKE_C_FLAGS=$flags" "-DCMAKE_CXX_FLAGS=$flags" }
        Assert-SdkSourceVersion $Layout (Join-Path $Src "out\build\$RuntimePreset")
        Invoke-Native "ReXGlue build ($Config)" { cmake --build "out/build/$RuntimePreset" --config $Config --target $targets @parallel }
    } finally { Pop-Location }
}

# The build output of every file of the configuration.
function Get-BuiltRuntime([string]$Src) {
    $built = [ordered]@{}
    foreach ($file in Get-RuntimeFiles $Layout) {
        $path = Join-Path $Src "out\win-amd64\$Config\$(Split-Path $file.Leaf -Leaf)"
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "ReXGlue build output is missing $path" }
        if ($file.IsPatched -and (Get-FileSha256 $path) -eq $Baseline["SHA256_$($file.Leaf)"]) { throw "$($file.Leaf) came out identical to the stock release; the patches were not built in" }
        if ($Config -eq 'Release' -and $file.Leaf -like 'bin/*') {
            $text = [Text.Encoding]::GetEncoding(28591).GetString([IO.File]::ReadAllBytes($path))
            foreach ($needle in @($Src, $Src.Replace('\', '/'))) {
                if ($text.IndexOf($needle, [StringComparison]::OrdinalIgnoreCase) -ge 0) { throw "$(Split-Path $file.Leaf -Leaf) embeds the build folder" }
            }
        }
        $built[$file.Leaf] = $path
    }
    foreach ($leaf in Get-RuntimeHeaders $Layout) {
        $path = Join-Path $Src $leaf
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "The patched source has no $leaf" }
        $built[$leaf] = $path
    }
    return $built
}

function Restore-StockRuntime {
    $headers = @(Get-RuntimeHeaders $Layout)
    $files = @(Get-RuntimeFiles $Layout)
    Remove-Item -LiteralPath $Layout.StampFile -ErrorAction SilentlyContinue
    foreach ($file in ($files | Where-Object { $_.StockAbsent })) { Remove-Item -LiteralPath (Join-Path $Layout.SdkDir $file.Leaf) -Force -ErrorAction SilentlyContinue }
    $stock = @($files | Where-Object { -not $_.StockAbsent } | ForEach-Object { $_.Leaf })
    Expand-SdkFiles $Layout $stock { param($Leaf) Join-Path $Layout.SdkDir $Leaf }
    foreach ($leaf in $stock) {
        if ((Get-FileSha256 (Join-Path $Layout.SdkDir $leaf)) -ne $Baseline["SHA256_$leaf"]) { throw "$leaf does not match the stock ReXGlue release" }
    }
    # Headers a patch adds are not in the archive.
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = [IO.Compression.ZipFile]::OpenRead($Layout.SdkZip)
    try { $shipped = @($headers | Where-Object { $archive.GetEntry("win-amd64/$_") }) } finally { $archive.Dispose() }
    if ($shipped.Count) { Expand-SdkFiles $Layout $shipped { param($Leaf) Join-Path $Layout.SdkDir $Leaf } }
    foreach ($leaf in ($headers | Where-Object { $shipped -notcontains $_ })) { Remove-Item -LiteralPath (Join-Path $Layout.SdkDir $leaf) -Force -ErrorAction SilentlyContinue }
    Write-Host "Stock ReXGlue $($Baseline['SDK_VERSION']) $Config runtime and headers restored. The headers are shared, so the other configurations need tools\build.ps1 again too."
}

Initialize-RexglueSdk $Layout
if ($Restore) { Restore-StockRuntime; return }

$inputs = Get-RuntimeInputs $Layout
Write-Host "Shader compiler: $(Get-ShaderCompilerPath)"
$patches = @(Get-RuntimePatchFiles $Layout)
$workspace = Resolve-SdkWorkspace $Root $Baseline $WorkDir
Write-Host "ReXGlue source: $($workspace.Path) ($($workspace.Origin), $($workspace.State))"
Initialize-RuntimeSource $workspace $patches
Build-Runtime $workspace.Path
$built = Get-BuiltRuntime $workspace.Path
Remove-Item -LiteralPath $Layout.StampFile -ErrorAction SilentlyContinue
foreach ($leaf in $built.Keys) { $null = Install-RuntimeFile $built[$leaf] (Join-Path $Layout.SdkDir $leaf) }
Write-RuntimeStamp $Layout $inputs
$problems = @(Test-PatchedRuntime $Layout)
if ($problems.Count) { throw "The installed runtime does not match the patches: $($problems -join '; ')" }
Write-Host "Patched ReXGlue runtime installed: $(Get-RuntimeSummary $Layout)"
