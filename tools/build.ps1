<#
.SYNOPSIS
  Builds build\ssf2t_hd_remix.exe with Visual Studio's clang++, lld-link, CMake and Ninja.
  Only -Run launches the game.

.DESCRIPTION
  First runs codegen.ps1, which regenerates only a missing or out-of-date game image: the 0.0.1.3 image always, and the
  0.0.2.3 image only when default.xexp is present. Without default.xexp the build holds the 0.0.1.3 game alone. Then makes
  sure the ReXGlue runtime of the configuration in tools\rexglue matches the baseline and the patches in
  patches\rexglue-sdk, rebuilding it with build-patched-rexruntime.ps1 when it does not. After the build it makes sure the
  DLLs next to the executable are the ones in tools\rexglue, and it never launches without that.

.EXAMPLE
  .\tools\build.ps1              # incremental build only
  .\tools\build.ps1 -Clean       # clean configure and build
  .\tools\build.ps1 -Run         # build, then launch the game
  .\tools\build.ps1 -Clean -Run
  .\tools\build.ps1 -Config Release -BuildDir build-release   # separate tree
#>
param(
    [switch]$Clean,
    [switch]$Run,
    [switch]$NoRun,  # overrides -Run; building only is the default
    [switch]$RequireTitleUpdate,  # a universal build: fail unless the 0.0.2.3 image is generated too
    [ValidateSet('Debug', 'RelWithDebInfo', 'Release')]
    [string]$Config = 'RelWithDebInfo',
    [string]$BuildDir,  # relative to the repository root; default: build
    [int]$Jobs = 0
)
$ErrorActionPreference = 'Stop'

$Root = Split-Path $PSScriptRoot -Parent
. (Join-Path $PSScriptRoot 'rexruntime-patch.ps1')
. (Join-Path $PSScriptRoot 'character-packages.ps1')
$Runtime = Get-RuntimeLayout $Config
$BuildDir = if (-not $BuildDir) { Join-Path $Root 'build' } elseif ([IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $Root $BuildDir }
$GameData = Join-Path $Root 'game\extracted'
$UserData = Join-Path $BuildDir 'user_data'
$Exe = Join-Path $BuildDir 'ssf2t_hd_remix.exe'
$XexSha256 = '6E1C2F9ED7D1102A311A5F5626563527EDA5F85B2FBE8DB8405B866DED3F31EE'
$XexpSha256 = 'A2E8E66B482C5D3A0D3A5D3F67A3CECB7A12CE1F6189196694FD3E765910606C'
$GuestCodegen = Join-Path $PSScriptRoot 'codegen.ps1'

$VsRoot = Get-VisualStudioRoot
$VsDevCmd = Join-Path $VsRoot 'Common7\Tools\VsDevCmd.bat'
$LlvmBin = Join-Path $VsRoot 'VC\Tools\Llvm\x64\bin'
$ClangXX = Join-Path $LlvmBin 'clang++.exe'
$LldLink = Join-Path $LlvmBin 'lld-link.exe'
$CMake = Join-Path $VsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$Ninja = Join-Path $VsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'

foreach ($tool in @($VsDevCmd, $ClangXX, $LldLink, $CMake, $Ninja)) {
    if (-not (Test-Path $tool)) { throw "Required tool not found: $tool (install Visual Studio with the LLVM and CMake components)" }
}

$Xex = Join-Path $Root 'game\extracted\default.xex'
if (-not (Test-Path $Xex)) { throw "Missing $Xex (extract the XBLA package into game\extracted first)" }
if ((Get-FileHash $Xex -Algorithm SHA256).Hash -ne $XexSha256) { throw "Unsupported $Xex (expected SHA-256 $XexSha256)" }
$Xexp = Join-Path $Root 'game\extracted\default.xexp'
if (-not (Test-Path $Xexp)) {
    Write-Host 'game\extracted: no Title Update, the game runs as version 0.0.1.3'
} elseif ((Get-FileHash $Xexp -Algorithm SHA256).Hash -eq $XexpSha256) {
    Write-Host 'game\extracted: Title Update #1 installed, the game runs as version 0.0.2.3'
} else {
    Write-Warning "$Xexp is not the supported Title Update (SHA-256 $XexpSha256); the launcher will not allow Play"
}

# Both recompiled guest images are compiled in; codegen runs here, before CMake and Ninja look at the files, and
# regenerates only an image that is missing or out of date.
& $GuestCodegen
if ($LASTEXITCODE) { throw "codegen failed ($LASTEXITCODE)" }
Initialize-RexglueSdk $Runtime
$TitleUpdateImage = Test-Path (Join-Path $Root 'generated\tu\ssf2t-guest.stamp')
if ($RequireTitleUpdate -and -not $TitleUpdateImage) { throw 'A universal build needs the 0.0.2.3 image: extract default.xexp into game\extracted and run tools\codegen.ps1' }
$TitleUpdateSetting = if ($TitleUpdateImage) { 'ON' } else { 'OFF' }
Write-Host "Game versions built in: 0.0.1.3$(if ($TitleUpdateImage) { ', 0.0.2.3' })"

function Assert-RuntimeReady {
    $problems = @(Test-StagedRuntime $Runtime $BuildDir) + @(Test-PatchedRuntime $Runtime)
    if (-not $problems.Count) { return }
    Write-Host ''
    Write-Host 'RUNTIME CHECK FAILED' -ForegroundColor Red
    foreach ($problem in $problems) { Write-Host "  $problem" -ForegroundColor Red }
    throw 'The files next to ssf2t_hd_remix.exe are not the current ReXGlue runtime from tools\rexglue'
}

Update-PatchedRuntime $Runtime $Jobs

$SavedEnv = [Environment]::GetEnvironmentVariables()
try {
    # Keep MSYS2's gcc, cmake and ninja out of the build.
    $env:PATH = (($env:PATH -split ';') | Where-Object { $_ -and $_ -notmatch '\\msys64\\' -and $_ -notmatch '^C:\\msys64' }) -join ';'

    Write-Host ''
    Write-Host '===================================================='
    Write-Host " Super Street Fighter II Turbo HD Remix - $Config build"
    Write-Host '===================================================='
    $env:PATH = "$env:PATH;$(Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer')"
    $vsEnv = cmd.exe /c "`"$VsDevCmd`" -arch=x64 -host_arch=x64 -no_logo >nul && set"
    foreach ($line in $vsEnv) {
        if ($line -match '^([^=]+)=(.*)$') { Set-Item -Path "Env:$($Matches[1])" -Value $Matches[2] }
    }
    if (-not $env:VCToolsVersion) { throw 'VsDevCmd.bat did not set up the x64 environment' }

    $env:PATH = "$LlvmBin;$(Split-Path $CMake);$(Split-Path $Ninja);$env:PATH"
    $env:CC = Join-Path $LlvmBin 'clang.exe'
    $env:CXX = $ClangXX

    Write-Host "Clang C++: $(& $ClangXX --version | Select-Object -First 1)"
    Write-Host "CMake:     $(& $CMake --version | Select-Object -First 1)"
    Write-Host "Ninja:     $(& $Ninja --version)"
    Write-Host "MSVC:      $env:VCToolsVersion"
    Write-Host ''

    if ($Clean -and (Test-Path $BuildDir)) {
        Write-Host 'Cleaning build (keeping build\user_data)...'
        Get-ChildItem $BuildDir -Force | Where-Object { $_.Name -ne 'user_data' } | Remove-Item -Recurse -Force
    }

    $cache = Join-Path $BuildDir 'CMakeCache.txt'
    $configured = (Test-Path (Join-Path $BuildDir 'build.ninja')) -and (Test-Path $cache) -and
        (Select-String -Path $cache -SimpleMatch "CMAKE_BUILD_TYPE:STRING=$Config" -Quiet) -and
        (Select-String -Path $cache -SimpleMatch "SSF2T_TITLE_UPDATE_IMAGE:STRING=$TitleUpdateSetting" -Quiet) -and
        (Select-String -Path $cache -SimpleMatch "CMAKE_CXX_COMPILER:FILEPATH=$($ClangXX -replace '\\', '/')" -Quiet)
    # A cache keeps the package folders of the SDK it was configured with, and CMake would mix them with the new one.
    $staleSdk = @(Get-StaleSdkCacheEntries $Runtime $BuildDir)
    $fresh = @(if ($staleSdk.Count) { '--fresh' })
    if ($staleSdk.Count) { Write-Host "The build folder was configured with another ReXGlue SDK ($($staleSdk -join ', ')); configuring it again from scratch." }
    Remove-ForeignRuntimeDlls $Runtime $BuildDir
    if (-not $configured -or $staleSdk.Count) {
        Write-Host 'Configuring...'
        & $CMake -S $Root -B $BuildDir @fresh -G Ninja "-DCMAKE_BUILD_TYPE=$Config" "-DSSF2T_TITLE_UPDATE_IMAGE=$TitleUpdateSetting" `
            "-DCMAKE_CXX_COMPILER:FILEPATH=$ClangXX" "-DCMAKE_LINKER:FILEPATH=$LldLink" "-DCMAKE_MAKE_PROGRAM:FILEPATH=$Ninja"
        if ($LASTEXITCODE) { throw "CMake configure failed ($LASTEXITCODE)" }
    }

    Write-Host 'Building...'
    $parallel = if ($Jobs -gt 0) { @('--parallel', $Jobs) } else { @() }
    & $CMake --build $BuildDir @parallel
    if ($LASTEXITCODE) { throw "Build failed ($LASTEXITCODE)" }
} finally {
    foreach ($name in @([Environment]::GetEnvironmentVariables().Keys)) {
        if (-not $SavedEnv.Contains($name)) { Remove-Item "Env:$name" }
    }
    foreach ($name in $SavedEnv.Keys) { Set-Item "Env:$name" $SavedEnv[$name] }
}

Sync-StagedRuntime $Runtime $BuildDir
$required = @('ssf2t_hd_remix.exe', 'trg-updater.exe', 'ssf2t_hd_remix.toml') + @(Get-RuntimeDllNames $Runtime)
foreach ($file in $required) {
    $path = Join-Path $BuildDir $file
    if (-not (Test-Path $path)) { throw "Build output is missing $path" }
}
Assert-RuntimeReady
$CharacterPackages = Get-CharacterPackages (Join-Path $Root 'src\character\character_packages.h')
$CharacterProblems = @(Test-CharacterPackages (Join-Path $BuildDir 'assets\characters') $CharacterPackages)
foreach ($problem in $CharacterProblems) { Write-Warning "$problem (assets\characters); the fighter it belongs to may be disabled" }

Write-Host ''
Write-Host '===================================================='
Write-Host ' BUILD SUCCESSFUL'
Write-Host '===================================================='
Write-Host "  $Exe"
Write-Host "  runtime: $(Get-RuntimeSummary $Runtime); its $(@(Get-RuntimeDllNames $Runtime).Count) DLLs match tools\rexglue"
Write-Host "  character packages: $($CharacterPackages.Count - $CharacterProblems.Count) of $($CharacterPackages.Count) staged"
Write-Host ''

if (-not $Run -or $NoRun) { return }

$running = Get-Process -Name 'ssf2t_hd_remix' -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $Exe }
if ($running) {
    Write-Warning "ssf2t_hd_remix.exe is already running (PID $($running.Id -join ', ')); not launching another copy."
    return
}

Assert-RuntimeReady
$gameArgs = @("--game_data_root=`"$GameData`"", "--user_data_root=`"$UserData`"")
Write-Host 'Launching:'
Write-Host "  $Exe $($gameArgs -join ' ')"
Write-Host "  working directory: $BuildDir"
Write-Host "  logs: $(Join-Path $BuildDir 'logs')"
Start-Process -FilePath $Exe -ArgumentList $gameArgs -WorkingDirectory $BuildDir
