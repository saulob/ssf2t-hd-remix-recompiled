<#
.SYNOPSIS
  Builds the Release configuration and packages the Windows release ZIP into dist\.
  Local only: nothing is published, tagged or uploaded.

.DESCRIPTION
  Builds into build-release\ (the normal build\ folder is not touched), checks that the ReXGlue modules are
  the Release files built from this branch's ReXGlue patches, stages exactly the files the program needs, checks the
  staging folder with check-release-folder.ps1, then writes dist\SSF2THDRemix-v<version>-windows-x64.zip and its
  .sha256 file. The ZIP is extracted again and checked, so the artifact itself is verified, not only the staging folder.
  Everything is made in out\package-windows and replaces what dist\ holds only after the last check; a failure keeps the
  earlier package.
  The update helper, trg-updater.exe, is built with MSYS2 CLANG64 by build-updater.ps1; its debug information,
  trg-updater.debug, goes to dist\SSF2THDRemix-v<version>-windows-x64-symbols\, which is not packaged. The program and
  its PDB go there too: a crash dump of this release can only be read with that exact pair.
  The ZIP holds one top-level folder named after it, written with PowerShell 7's .NET ZIP support.
  A package is only made from a commit: a source file that differs from HEAD stops it. The .manifest file next to the ZIP
  names the commit and every file with its SHA-256; -VerifyOnly checks a ZIP against its .sha256 and, when there is one, its .manifest.
  The version is the project VERSION in CMakeLists.txt.

.EXAMPLE
  .\tools\package-release.ps1              # incremental Release build, then package
  .\tools\package-release.ps1 -Clean       # clean Release build first
  .\tools\package-release.ps1 -SkipBuild   # package the existing build-release\ output
  .\tools\package-release.ps1 -VerifyOnly dist\SSF2THDRemix-v0.3.0-windows-x64.zip   # check a staged folder or a ZIP
  .\tools\package-release.ps1 -CheckRecords   # both packages in dist, their hashes and manifests, and the documents that name them
  .\tools\package-release.ps1 -WriteManifest dist\SSF2THDRemix-v0.5.0-windows-x64.zip -Commit d4407b0
                                           # for a ZIP made before manifests existed: compare it with the build and the commit first
#>
#Requires -Version 7.0
param(
    [switch]$Clean,
    [switch]$SkipBuild,
    [string]$VerifyOnly,  # only check a staged folder or a release ZIP, then exit
    [string]$WriteManifest,
    [string]$Commit,
    [switch]$CheckRecords  # only check that dist and the release notes name the same packages, then exit
)
$ErrorActionPreference = 'Stop'

$Root = Split-Path $PSScriptRoot -Parent
$ReleaseBuild = Join-Path $Root 'build-release'
$UpdaterBuild = Join-Path $ReleaseBuild 'trg-updater-clang64'
$Packaging = Join-Path $Root 'packaging'
. (Join-Path $PSScriptRoot 'rexruntime-patch.ps1')
. (Join-Path $PSScriptRoot 'character-packages.ps1')
. (Join-Path $PSScriptRoot 'package-verify.ps1')
. (Join-Path $PSScriptRoot 'package-publish.ps1')
$Runtime = Get-RuntimeLayout 'Release'
$RuntimeDlls = @(Get-RuntimeDllNames $Runtime)

$Utf8NoBom = New-Object System.Text.UTF8Encoding $false
$ProgramFiles = @('ssf2t_hd_remix.exe') + $RuntimeDlls + @('ssf2t_hd_remix.toml')
$LicenseFiles = @('ReXGlue-LICENSE.txt', 'THIRD-PARTY-LICENSES.txt')
$AssetFiles = @('assets\launcher\header-art.png', 'assets\launcher\sponsor-heart.png')
$CheckFolder = Join-Path $PSScriptRoot 'check-release-folder.ps1'
$CharacterInputs = Join-Path $Root 'assets\characters'
$CharacterPackages = Get-CharacterPackages (Join-Path $Root 'src\character\character_packages.h')

function Write-Problems($problems) {
    Write-Host ''
    Write-Host 'RELEASE CHECK FAILED' -ForegroundColor Red
    foreach ($problem in $problems) { Write-Host "  $problem" -ForegroundColor Red }
}

function Invoke-FolderCheck([string]$Folder) {
    $global:LASTEXITCODE = 0
    & $CheckFolder -Folder $Folder
    return $LASTEXITCODE -eq 0
}

function Expand-ReleaseZip([string]$Zip) {
    Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
    $target = Join-Path ([IO.Path]::GetTempPath()) ('ssf2t_release_zip_' + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory $target | Out-Null
    $archive = [IO.Compression.ZipFile]::OpenRead($Zip)
    try {
        foreach ($entry in $archive.Entries) {
            if ($entry.FullName -match '^[\\/]|\.\.|:|\\') { throw "The ZIP holds an unsafe entry name: $($entry.FullName)" }
            if (-not $entry.Name) { throw "The ZIP holds a folder entry: $($entry.FullName)" }
            $path = Join-Path $target $entry.FullName
            New-Item -ItemType Directory -Force (Split-Path $path) | Out-Null
            [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $path)
        }
    } finally { $archive.Dispose() }
    return $target
}

# The updater installs the files at the root or inside one top-level folder.
function Get-ZipContentRoot([string]$Folder) {
    $items = @(Get-ChildItem -LiteralPath $Folder -Force)
    if ($items.Count -eq 1 -and $items[0].PSIsContainer) { return $items[0].FullName }
    return $Folder
}

# The program files of the package are the ones in build-release.
function Test-BuildOutput([string]$Folder) {
    foreach ($leaf in $ProgramFiles + 'trg-updater.exe') {
        $built = Join-Path $(if ($leaf -eq 'trg-updater.exe') { $UpdaterBuild } else { $ReleaseBuild }) $leaf
        if (-not (Test-Path -LiteralPath $built) -or (Get-FileSha256 $built) -ne (Get-FileSha256 (Join-Path $Folder $leaf))) { "not the build output: $leaf" }
    }
    Test-PatchedRuntime $Runtime
    Test-StagedRuntime $Runtime $ReleaseBuild
}

function Invoke-ZipCheck([string]$Zip, [string]$ManifestCommit) {
    $manifest = [IO.Path]::ChangeExtension($Zip, '.manifest')
    $problems = @(Test-PackageSum $Zip)
    $folder = Expand-ReleaseZip $Zip
    try {
        $content = Get-ZipContentRoot $folder
        if (-not (Invoke-FolderCheck $content)) { return $false }
        if ($ManifestCommit) {
            $source = Get-PackageCommit $Root $ManifestCommit
            Assert-PackageSource $Root $source
            $problems += @(Test-BuildOutput $content)
            if (-not $problems.Count) { Write-PackageManifest $manifest $Zip $content $source }
        }
        if (Test-Path -LiteralPath $manifest) { $problems += @(Test-PackageManifest $manifest $Zip $content) }
    } finally { Remove-Item -LiteralPath $folder -Recurse -Force -ErrorAction SilentlyContinue }
    if ($problems.Count) { Write-Problems $problems; return $false }
    Write-Host "Verified $Zip$(if (Test-Path -LiteralPath $manifest) { " with its manifest ($((Get-Content -LiteralPath $manifest)[2]))" } else { ', no manifest beside it' })"
    return $true
}

if ($WriteManifest) {
    if (-not $Commit) { throw '-WriteManifest needs -Commit' }
    if (-not (Invoke-ZipCheck (Resolve-Path -LiteralPath $WriteManifest).Path $Commit)) { exit 1 }
    return
}
if ($VerifyOnly) {
    $path = (Resolve-Path -LiteralPath $VerifyOnly).Path
    if (Test-Path -LiteralPath $path -PathType Leaf) {
        $ok = Invoke-ZipCheck $path
    } else {
        $ok = Invoke-FolderCheck $path
    }
    if (-not $ok) { exit 1 }
    return
}

$cmake = Get-Content (Join-Path $Root 'CMakeLists.txt') -Raw
if ($cmake -notmatch '(?m)^\s*project\(\s*ssf2t_hd_remix\s+VERSION\s+(\d+\.\d+\.\d+)') { throw 'Project VERSION not found in CMakeLists.txt' }
$Version = $Matches[1]
$Name = "SSF2THDRemix-v$Version-windows-x64"
$Dist = Join-Path $Root 'dist'
$Made = Join-Path $Root 'out\package-windows'
$Stage = Join-Path $Made $Name
$Symbols = Join-Path $Made "$Name-symbols"
$Zip = Join-Path $Made "$Name.zip"
$ShaFile = Join-Path $Made "$Name.sha256"

if ($CheckRecords) {
    $problems = @(Test-ReleaseRecords $Dist (Join-Path $Root ".github\release-notes-v$Version.md") $Version)
    if ($problems.Count) { Write-Problems $problems; exit 1 }
    Write-Host "The packages of $Version in dist, their hashes and manifests, and the documents agree"
    return
}

Write-Host ''
Write-Host "Super Street Fighter II Turbo HD Remix PC port $Version - Windows release package (local only)"

$BuiltFrom = Get-PackageCommit $Root
Assert-PackageSource $Root $BuiltFrom
Write-Host "Source: $BuiltFrom"

# Fails before the long build: a release holds every character package or none is made.
$characterProblems = @(Test-CharacterPackages $CharacterInputs $CharacterPackages)
if ($characterProblems.Count) { Write-Problems $characterProblems; throw 'assets\characters does not hold the packages src\character\character_packages.h names' }

if (-not $SkipBuild) {
    $build = @{ Config = 'Release'; BuildDir = $ReleaseBuild; RequireTitleUpdate = $true }
    if ($Clean) { $build.Clean = $true }
    & (Join-Path $PSScriptRoot 'build.ps1') @build
    & (Join-Path $PSScriptRoot 'build-updater.ps1') -OutDir $UpdaterBuild
}

# tools\rexglue must hold the Release runtime built from this branch's patches, and the build must use them.
$runtimeProblems = @(Test-PatchedRuntime $Runtime) + @(Test-StagedRuntime $Runtime $ReleaseBuild)
if ($runtimeProblems.Count) { Write-Problems $runtimeProblems; throw 'tools\rexglue or the release build does not hold the ReXGlue runtime this branch needs (build without -SkipBuild)' }
$cache = Join-Path $ReleaseBuild 'CMakeCache.txt'
if (-not (Select-String -Path $cache -SimpleMatch 'CMAKE_BUILD_TYPE:STRING=Release' -Quiet)) { throw "$ReleaseBuild is not a Release build" }
if (-not (Select-String -Path $cache -SimpleMatch 'SSF2T_TITLE_UPDATE_IMAGE:STRING=ON' -Quiet)) { throw "$ReleaseBuild does not contain both game versions (build without -SkipBuild, with default.xexp present)" }
$stamp = Read-RuntimeStamp $Runtime

foreach ($leaf in $ProgramFiles) {
    if (-not (Test-Path (Join-Path $ReleaseBuild $leaf))) { throw "Release build output is missing $leaf (run without -SkipBuild)" }
}
if ((Get-Item (Join-Path $ReleaseBuild 'ssf2t_hd_remix.exe')).Length -lt 1MB) { throw 'ssf2t_hd_remix.exe is implausibly small' }
$Updater = Join-Path $UpdaterBuild 'trg-updater.exe'
$UpdaterDebug = Join-Path $UpdaterBuild 'trg-updater.debug'
$ProgramPdb = Join-Path $ReleaseBuild 'ssf2t_hd_remix.pdb'
foreach ($file in $Updater, $UpdaterDebug, $ProgramPdb) {
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing $file (run without -SkipBuild)" }
}

if (Test-Path -LiteralPath $Made) { Remove-Item -LiteralPath $Made -Recurse -Force }
New-Item -ItemType Directory $Stage, (Join-Path $Stage 'licenses'), $Symbols | Out-Null
Copy-Item -LiteralPath $UpdaterDebug, $ProgramPdb, (Join-Path $ReleaseBuild 'ssf2t_hd_remix.exe') $Symbols

foreach ($leaf in $ProgramFiles) { Copy-Item (Join-Path $ReleaseBuild $leaf) $Stage }
Copy-Item -LiteralPath $Updater $Stage
$AssetDir = Join-Path $Stage 'assets\launcher'
New-Item -ItemType Directory -Force $AssetDir | Out-Null
foreach ($asset in $AssetFiles) {
    Copy-Item -LiteralPath (Join-Path $Root $asset) $AssetDir
}
Copy-CharacterPackages (Join-Path $ReleaseBuild 'assets\characters') (Join-Path $Stage 'assets\characters') $CharacterPackages
foreach ($leaf in $RuntimeDlls) {
    $staged = Get-FileSha256 (Join-Path $Stage $leaf)
    if ($staged -ne (Get-FileSha256 (Join-Path $Runtime.SdkDir "bin\$leaf"))) { throw "$leaf is not the file installed in tools\rexglue" }
    if ($staged -ne $stamp.Hashes["bin/$leaf"]) { throw "$leaf does not match the hash recorded in $($Runtime.StampName)" }
}
$RootLicense = Join-Path $Root 'LICENSE'
if (-not (Test-Path -LiteralPath $RootLicense -PathType Leaf)) { throw "Missing project license: $RootLicense" }
Copy-Item -LiteralPath $RootLicense $Stage
foreach ($leaf in $LicenseFiles) {
    $source = Join-Path $Packaging "licenses\$leaf"
    if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "Missing license file: $source" }
    Copy-Item -LiteralPath $source (Join-Path $Stage 'licenses')
}
$readme = (Get-Content (Join-Path $Packaging 'README.txt') -Raw).Replace('@VERSION@', $Version) -replace "\r?\n", "`r`n"
[IO.File]::WriteAllText((Join-Path $Stage 'README.txt'), $readme, $Utf8NoBom)

# Application identity: the version and name in the executable, the PerMonitorV2 manifest and no debug runtime.
$exe = Join-Path $Stage 'ssf2t_hd_remix.exe'
$info = (Get-Item $exe).VersionInfo
$identity = @()
if ($info.ProductVersion -ne $Version -or $info.FileVersion -ne $Version) { $identity += "ssf2t_hd_remix.exe reports version $($info.FileVersion) / $($info.ProductVersion), not $Version" }
if ($info.ProductName -ne 'Super Street Fighter II Turbo HD Remix') { $identity += "ssf2t_hd_remix.exe product name is '$($info.ProductName)'" }
$exeText = [Text.Encoding]::GetEncoding(28591).GetString([IO.File]::ReadAllBytes($exe))
if ($exeText.IndexOf('PerMonitorV2', [StringComparison]::Ordinal) -lt 0) { $identity += 'ssf2t_hd_remix.exe has no PerMonitorV2 manifest' }
$foreignDlls = @('ucrtbased.dll', 'vcruntime140d.dll', 'msvcp140d.dll', 'rexruntime.dll', 'rexruntimed.dll', 'rexruntimerd.dll')
foreach ($config in 'Debug', 'RelWithDebInfo') { $foreignDlls += @(Get-RuntimeDllNames (Get-RuntimeLayout $config)) }
foreach ($foreignDll in $foreignDlls) {
    if ($exeText.IndexOf($foreignDll, [StringComparison]::OrdinalIgnoreCase) -ge 0) { $identity += "ssf2t_hd_remix.exe refers to $foreignDll" }
}
if ($identity.Count) { Write-Problems $identity; throw 'The executable does not carry the release identity' }

# The update helper runs alone from a temporary folder, so it must not need any runtime library from the installation.
$helperText = [Text.Encoding]::GetEncoding(28591).GetString([IO.File]::ReadAllBytes((Join-Path $Stage 'trg-updater.exe')))
$helper = @()
foreach ($dependency in @('vcruntime140.dll', 'vcruntime140_1.dll', 'msvcp140.dll', 'ucrtbase.dll', 'libc++.dll', 'ssf2t_hd_remix.exe') + $RuntimeDlls) {
    if ($helperText.IndexOf($dependency, [StringComparison]::OrdinalIgnoreCase) -ge 0) { $helper += "trg-updater.exe refers to $dependency" }
}
if ($helper.Count) { Write-Problems $helper; throw 'trg-updater.exe is not self-contained' }
if ($helperText.IndexOf('.debug_', [StringComparison]::Ordinal) -ge 0 -or $helperText.IndexOf('trg-updater.debug', [StringComparison]::Ordinal) -lt 0) {
    throw 'trg-updater.exe is not the build-updater.ps1 build without debug information (run without -SkipBuild)'
}

if (-not (Invoke-FolderCheck $Stage)) { throw 'The staging folder holds files that must not be released' }

Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$files = Get-ChildItem -LiteralPath $Stage -Recurse -File | Sort-Object { $_.FullName.Substring($Stage.Length + 1).Replace('\', '/') }
$stream = [IO.File]::Open($Zip, [IO.FileMode]::CreateNew)
try {
    $archive = New-Object IO.Compression.ZipArchive($stream, [IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($file in $files) {
            $entry = "$Name/" + $file.FullName.Substring($Stage.Length + 1).Replace('\', '/')
            [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $file.FullName, $entry, [IO.Compression.CompressionLevel]::Optimal)
        }
    } finally { $archive.Dispose() }
} finally { $stream.Dispose() }

$entries = @($files | ForEach-Object { $_.FullName.Substring($Stage.Length + 1).Replace('\', '/') })
$extracted = Expand-ReleaseZip $Zip
try {
    $listed = @(Get-ChildItem -LiteralPath $extracted -Recurse -File | ForEach-Object { $_.FullName.Substring($extracted.Length + 1).Replace('\', '/') } | Sort-Object)
    if (Compare-Object @($entries | ForEach-Object { "$Name/$_" }) $listed) { throw "The ZIP does not hold exactly the staged files inside $Name/" }
    $content = Join-Path $extracted $Name
    foreach ($entry in $entries) {
        $relative = $entry.Replace('/', '\')
        if ((Get-FileSha256 (Join-Path $Stage $relative)) -ne (Get-FileSha256 (Join-Path $content $relative))) { throw "$entry in the ZIP differs from the staged file" }
    }
    if (-not (Invoke-FolderCheck $content)) { throw 'The ZIP holds files that must not be released' }
} finally { Remove-Item -LiteralPath $extracted -Recurse -Force -ErrorAction SilentlyContinue }

Assert-PackageSource $Root $BuiltFrom  # nothing changed while it was built
$hash = Get-FileSha256 $Zip
[IO.File]::WriteAllText($ShaFile, "$hash  $Name.zip`n", $Utf8NoBom)
Write-PackageManifest (Join-Path $Made "$Name.manifest") $Zip $Stage $BuiltFrom
Publish-Package $Made $Dist (Join-Path $Root 'out\publish-windows') @("$Name.zip", "$Name.sha256", "$Name.manifest", "$Name-symbols")

Write-Host ''
Write-Host '===================================================='
Write-Host ' RELEASE PACKAGE READY (nothing was published)'
Write-Host '===================================================='
Write-Host "  ZIP:       $Dist\$Name.zip ($([math]::Round((Get-Item $Zip).Length / 1MB, 1)) MB)"
Write-Host "  SHA-256:   $hash"
Write-Host "  Hash file: $Dist\$Name.sha256"
Write-Host "  Manifest:  $Dist\$Name.manifest (source $BuiltFrom)"
Write-Host "  Symbols:   $Dist\$Name-symbols (not in the package)"
Write-Host "  Runtime:   $(Get-RuntimeSummary $Runtime), commit $($Runtime.Baseline['SDK_COMMIT'].Substring(0, 12))"
Write-Host "  Contents (inside $Name/):"
foreach ($entry in $entries) { Write-Host "    $entry" }
Write-Host ''
