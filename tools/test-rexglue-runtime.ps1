<#
.SYNOPSIS
  Checks the rules that keep one ReXGlue release in the build: which SDK folder is accepted, which runtime modules a
  configuration loads, when an installed or staged runtime is stock, stale, mixed or incomplete, the patch series and the
  code generator. Uses a small fixture SDK in a scratch folder; nothing is downloaded, built or launched. The patch series
  is also replayed on the pinned source when the ReXGlue workspace of an earlier build is there.
#>
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'rexruntime-patch.ps1')
$script:RuntimeCompiler = 'clang version 22.0.0 (fixture); MSVC 0'

$failures = 0
$checks = 0
function Assert-That([bool]$Condition, [string]$What) {
    $script:checks++
    if (-not $Condition) { $script:failures++; Write-Host "  FAIL $What" -ForegroundColor Red }
}
function Assert-Problem($Problems, [string]$Pattern, [string]$What) {
    Assert-That (@($Problems | Where-Object { $_ -match $Pattern }).Count -gt 0) "$What (expected /$Pattern/, got: $(@($Problems) -join ' | '))"
}
function Assert-Throws([scriptblock]$Action, [string]$Pattern, [string]$What) {
    $message = ''
    try { & $Action | Out-Null } catch { $message = "$($_.Exception.Message)" }
    Assert-That ($message -match $Pattern) "$What (expected /$Pattern/, got: $message)"
}
function Write-Text([string]$Path, [string]$Text) {
    New-Item -ItemType Directory -Force (Split-Path $Path) | Out-Null
    [IO.File]::WriteAllText($Path, $Text)
}

$RealLayout = Get-RuntimeLayout 'Release'
$Version = $RealLayout.Baseline['SDK_VERSION']
$Work = Join-Path ([IO.Path]::GetTempPath()) ('ssf2t_rexglue_' + [Guid]::NewGuid().ToString('N'))

function Write-SdkIdentity([string]$Sdk, [string]$Package, [string]$Config = $Package, [string]$Header = $Package) {
    Write-Text (Join-Path $Sdk 'lib\cmake\rexglue\rexglueConfigVersion.cmake') "set(PACKAGE_VERSION `"$Package`")`n"
    Write-Text (Join-Path $Sdk 'lib\cmake\rexglue\rexglueConfig.cmake') "set(REXGLUE_VERSION_STRING `"$Config`")`n"
    Write-Text (Join-Path $Sdk 'include\rex\version.h') "#pragma once`n#define REXGLUE_VERSION_STRING `"$Header`"`n"
}

function New-FixturePatch([string]$Name, [string]$Header) {
    Write-Text (Join-Path $Work "patches\rexglue-sdk\$Name") "diff --git a/$Header b/$Header`n--- a/$Header`n+++ b/$Header`n@@ -1 +1 @@`n-a`n+b`n"
}

# The real baseline, with the hash of every stock file replaced by the hash of the fixture's.
function New-Fixture {
    Remove-Item -LiteralPath $Work -Recurse -Force -ErrorAction SilentlyContinue
    $stock = Join-Path $Work 'stock\win-amd64'
    $lines = foreach ($line in [IO.File]::ReadAllLines((Join-Path $RealLayout.PatchDir 'baseline.env'))) {
        if ($line -match '^SHA256_((?:bin|lib)/.+\.(?:dll|lib|exe))=') {
            $leaf = $Matches[1]
            Write-Text (Join-Path $stock $leaf) "stock $leaf"
            "SHA256_$leaf=$((Get-FileSha256 (Join-Path $stock $leaf)).ToUpperInvariant())"
        } else { $line }
    }
    Write-SdkIdentity $stock $Version
    Write-Text (Join-Path $stock 'include\rex\common.h') 'stock'
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    New-Item -ItemType Directory -Force (Join-Path $Work 'tools\rexglue') | Out-Null
    $zip = Join-Path $Work "tools\rexglue\rexglue-sdk-$Version-win-amd64.zip"
    [IO.Compression.ZipFile]::CreateFromDirectory((Join-Path $Work 'stock'), $zip)
    $lines = $lines -replace '^SDK_ZIP_SHA256=.*', "SDK_ZIP_SHA256=$((Get-FileSha256 $zip).ToUpperInvariant())"
    Write-Text (Join-Path $Work 'patches\rexglue-sdk\baseline.env') (($lines -join "`n") + "`n")
    New-FixturePatch '0001-common.patch' 'include/rex/common.h'
    New-FixturePatch '0002-windows-only.windows.patch' 'include/rex/windows_only.h'
    New-FixturePatch '0003-linux-only.linux.patch' 'include/rex/linux_only.h'
}

# What a patched build leaves in the SDK folder.
function Install-FixtureRuntime($Layout, [string]$Content = 'patched') {
    foreach ($file in Get-RuntimeFiles $Layout) { Write-Text (Join-Path $Layout.SdkDir $file.Leaf) "$Content $($file.Leaf)" }
    foreach ($leaf in Get-RuntimeHeaders $Layout) { Write-Text (Join-Path $Layout.SdkDir $leaf) 'patched' }
    Write-RuntimeStamp $Layout (Get-RuntimeInputs $Layout)
}

function New-StagedBuild($Layout, [string]$Name) {
    $dir = Join-Path $Work $Name
    Write-Text (Join-Path $dir 'CMakeCache.txt') ''
    Write-Text (Join-Path $dir 'ssf2t_hd_remix.exe') 'exe'
    foreach ($dll in Get-RuntimeDllNames $Layout) { Copy-Item (Join-Path $Layout.SdkDir "bin\$dll") (Join-Path $dir $dll) }
    return $dir
}

function Invoke-SeriesReplay([string]$Source, [string]$Platform, [string]$Target) {
    $commit = $RealLayout.Baseline['SDK_COMMIT']
    $patches = @(Get-RuntimePatchFiles $RealLayout $Platform)
    $touched = @($patches | ForEach-Object { [IO.File]::ReadLines($_.Path) } | Where-Object { $_ -match '^diff --git a/(\S+) b/' } |
        ForEach-Object { $Matches[1] } | Sort-Object -Unique)
    $modules = @(& git -C $Source ls-tree -r $commit | Where-Object { $_ -match '^160000 commit (\S+)\t(.+)$' } | ForEach-Object { @{ Commit = $Matches[1]; Path = $Matches[2] } })
    $folders = @(@{ Commit = $commit; Path = '' }) + $modules
    New-Item -ItemType Directory -Force $Target | Out-Null
    foreach ($folder in $folders) {
        $prefix = if ($folder.Path) { "$($folder.Path)/" } else { '' }
        $files = @($touched | Where-Object { $_.StartsWith($prefix) } | ForEach-Object { $_.Substring($prefix.Length) })
        if (-not $prefix) { $files = @($files | Where-Object { $file = $_; -not @($modules | Where-Object { $file.StartsWith("$($_.Path)/") }).Count }) }
        if (-not $files.Count) { continue }
        $repository = if ($prefix) { Join-Path $Source $folder.Path } else { $Source }
        $known = @(& git -C $repository ls-tree -r --name-only $folder.Commit -- @files)
        if ($LASTEXITCODE) { return "cannot read $($folder.Path) at $($folder.Commit)" }
        if (-not $known.Count) { continue }
        $tar = Join-Path $Work 'source.tar'
        & git -C $repository -c core.autocrlf=false -c core.eol=lf archive --format=tar "--prefix=$prefix" -o $tar $folder.Commit -- @known
        if ($LASTEXITCODE) { return "cannot archive $($folder.Path)" }
        & (Join-Path $env:SystemRoot 'System32\tar.exe') -xf $tar -C $Target
        if ($LASTEXITCODE) { return 'cannot extract the source files' }
    }
    $ceiling = $env:GIT_CEILING_DIRECTORIES
    $env:GIT_CEILING_DIRECTORIES = Split-Path $Target
    try {
        foreach ($patch in $patches) {
            $output = & git -C $Target -c core.autocrlf=false -c core.eol=lf apply --whitespace=error $patch.Path 2>&1
            if ($LASTEXITCODE) { return "$($patch.Name): $(@($output)[0])" }
        }
    } finally { $env:GIT_CEILING_DIRECTORIES = $ceiling }
    return ''
}

try {
    # ---- The real baseline and series ------------------------------------------------------------------------------

    foreach ($config in $RuntimeConfigs) {
        $layout = Get-RuntimeLayout $config
        $names = @(Get-RuntimeDllNames $layout)
        $suffix = Get-RuntimeConfigSuffix $config
        Assert-That (@($names | Sort-Object -Unique).Count -eq $names.Count) "${config}: no module is listed twice"
        Assert-That (($names -contains "TracyClient$suffix.dll") -eq ($config -ne 'Release')) "${config}: TracyClient ships only outside Release"
        foreach ($module in 'rexbase', 'rexppc', 'rexkernel', 'rexxam', 'rexxbdm', 'rexapp', 'rexfilesystem', 'rexapu', 'rexhid', 'rexui', 'rexgpu',
            'rexgpu-xenos-d3d12', 'rexgpu-xenos-vulkan', 'rexapu-sdl3', 'rexhid-sdl3', 'rexui-sdl3', 'SDL3') {
            Assert-That ($names -contains "$module$suffix.dll") "${config}: $module$suffix.dll is part of the runtime"
        }
        Assert-That (-not @($names | Where-Object { $_ -match $RetiredRuntimePattern }).Count) "${config}: no ReXGlue 0.10 file is part of the runtime"
        foreach ($file in (Get-RuntimeFiles $layout | Where-Object { -not $_.StockAbsent })) {
            Assert-That ("$($layout.Baseline["SHA256_$($file.Leaf)"])" -match '^[0-9A-F]{64}$') "${config}: baseline.env has the stock hash of $($file.Leaf)"
        }
    }
    Assert-That ($RealLayout.SdkDir.EndsWith("tools\rexglue\$Version\win-amd64")) 'the SDK folder is named after its version'
    foreach ($leaf in Get-CodegenFiles $RealLayout) { Assert-That ("$($RealLayout.Baseline["SHA256_$leaf"])" -match '^[0-9A-F]{64}$') "baseline.env has the hash of the code generator's $leaf" }

    $all = @(Get-ChildItem $RealLayout.PatchDir -Filter '*.patch' | ForEach-Object { $_.Name })
    $windows = @(Get-RuntimePatchFiles $RealLayout 'windows' | ForEach-Object { $_.Name })
    $linux = @(Get-RuntimePatchFiles $RealLayout 'linux' | ForEach-Object { $_.Name })
    Assert-That (@($windows | Where-Object { $_ -like '*.linux.patch' }).Count -eq 0 -and @($linux | Where-Object { $_ -like '*.windows.patch' }).Count -eq 0) 'each platform skips the other one''s patches'
    Assert-That (@(@($windows) + @($linux) | Sort-Object -Unique).Count -eq $all.Count) 'every patch is applied on at least one platform'
    $numbers = @($all | Sort-Object | ForEach-Object { [int]$_.Substring(0, 4) })
    Assert-That (@($numbers | Sort-Object -Unique).Count -eq $all.Count) 'every patch number is used once'
    foreach ($list in $windows, $linux) { Assert-That (($list -join "`n") -ceq ((@($list | Sort-Object { [int]$_.Substring(0, 4) })) -join "`n")) 'the patches are applied in number order' }
    foreach ($patch in Get-ChildItem $RealLayout.PatchDir -Filter '*.patch') {
        Assert-That (-not [IO.File]::ReadAllText($patch.FullName).Contains("`r")) "$($patch.Name) has LF endings"
    }

    $inventory = [IO.File]::ReadAllText((Join-Path $RealLayout.Root 'docs\rexglue-runtime-patch.md'))
    foreach ($name in $all) {
        Assert-That ($name -match '^(\d{4})-(.+?)(\.(windows|linux))?\.patch$' -and $inventory.Contains("| $($Matches[1]) | $($Matches[2]) |")) "docs\rexglue-runtime-patch.md lists $name"
    }
    # A dropped patch keeps its number, and the page says why it is gone.
    $dropped = @([regex]::Matches($inventory, '(?m)^\| (\d{4}) \| [^|]+ \| (?:REMOVE|MERGE) \|') | ForEach-Object { [int]$_.Groups[1].Value })
    Assert-That ((@($numbers + $dropped | Sort-Object) -join ',') -eq ((1..($numbers | Measure-Object -Maximum).Maximum) -join ',')) 'every number is a patch or a documented removal'
    Assert-That ($inventory.Contains("There are $($all.Count): $($windows.Count) apply on Windows and $($linux.Count) on Linux.")) 'docs\rexglue-runtime-patch.md counts the patches'

    # ---- One source of the version ---------------------------------------------------------------------------------

    foreach ($file in @(Get-ChildItem $PSScriptRoot -File | Where-Object { $_.Extension -in '.ps1', '.sh', '.py' -and $_.Name -notlike 'test-*' }) +
        @(Get-ChildItem (Join-Path $RealLayout.Root 'cmake') -File) + @(Get-Item (Join-Path $RealLayout.Root 'CMakeLists.txt'), (Join-Path $RealLayout.Root 'CMakePresets.json'))) {
        $text = [IO.File]::ReadAllText($file.FullName)
        Assert-That (-not $text.Contains($Version) -and $text -notmatch 'rexglue-sdk-\d|0\.10\.0') "$($file.Name) takes the ReXGlue version from baseline.env"
    }
    foreach ($leaf in 'THIRD-PARTY-LICENSES.txt', 'THIRD-PARTY-LICENSES-LINUX.txt') {
        $text = [IO.File]::ReadAllText((Join-Path $RealLayout.Root "packaging\licenses\$leaf"))
        Assert-That ($text.Contains("ReXGlue SDK $Version") -and $text.Contains($RealLayout.Baseline['SDK_COMMIT'].Substring(0, 7))) "$leaf names the pinned ReXGlue release"
        Assert-That ($text -notmatch 'rexruntime|rexgpu-xenos\.(dll|so)') "$leaf names no ReXGlue 0.10 file"
    }
    $licenses = [IO.File]::ReadAllText((Join-Path $RealLayout.Root 'packaging\licenses\THIRD-PARTY-LICENSES.txt'))
    foreach ($module in (Get-BaselineList $RealLayout 'SDK_WINDOWS_MODULES' | Where-Object { $_ -ne 'TracyClient' })) {
        Assert-That ($licenses -match "(?<![\w-])$([regex]::Escape($module))(?![\w-])") "THIRD-PARTY-LICENSES.txt lists $module"
    }

    # ---- The fixture: series rules ---------------------------------------------------------------------------------

    New-Fixture
    $layout = Get-RuntimeLayout 'Release' $Work
    Assert-That ((@(Get-RuntimePatchFiles $layout 'windows' | ForEach-Object { $_.Name }) -join ',') -eq '0001-common.patch,0002-windows-only.windows.patch') 'the Windows series is filtered and ordered'
    Assert-That ((@(Get-RuntimePatchFiles $layout 'linux' | ForEach-Object { $_.Name }) -join ',') -eq '0001-common.patch,0003-linux-only.linux.patch') 'the Linux series is filtered and ordered'
    Assert-That ((@(Get-RuntimeHeaders $layout) -join ',') -eq 'include/rex/common.h,include/rex/windows_only.h') 'the installed headers are the ones this platform''s patches change'
    New-FixturePatch '0002-duplicate.patch' 'include/rex/x.h'
    Assert-Throws { Get-RuntimePatchFiles $layout } 'share the number 0002' 'two patches with one number are refused'
    Remove-Item (Join-Path $layout.PatchDir '0002-duplicate.patch')
    Write-Text (Join-Path $layout.PatchDir '0004-name.macos.patch') ''
    Assert-Throws { Get-RuntimePatchFiles $layout } 'is not named NNNN-name' 'an unknown platform suffix is refused'
    Remove-Item (Join-Path $layout.PatchDir '0004-name.macos.patch')

    # ---- Build tools -----------------------------------------------------------------------------------------------

    $kits = Join-Path $Work 'kits'
    New-Item -ItemType Directory -Force (Join-Path $kits 'bin\10.0.99999.0\x64') | Out-Null
    Assert-Throws { Get-ShaderCompilerPath $kits '' } 'fxc\.exe was not found' 'a Windows SDK without fxc is refused before the build'
    foreach ($leaf in 'bin\10.0.9999.0\x64', 'bin\10.0.22621.0\x64', 'bin\10.0.22621.0\x86', 'chosen\x86') { Write-Text (Join-Path $kits "$leaf\fxc.exe") 'fxc' }
    Assert-That ((Get-ShaderCompilerPath $kits '') -eq (Join-Path $kits 'bin\10.0.22621.0\x64\fxc.exe')) 'the newest Windows SDK that has fxc is used'
    Assert-That ((Get-ShaderCompilerPath $kits (Join-Path $kits 'chosen')) -eq (Join-Path $kits 'chosen\x86\fxc.exe')) 'the Windows SDK of the environment comes first'

    # ---- SDK folder ------------------------------------------------------------------------------------------------

    Assert-Problem (Get-SdkIdentityProblems $layout) 'is not in' 'a missing SDK folder is reported'
    Initialize-RexglueSdk $layout 6>$null
    Assert-That (@(Get-SdkIdentityProblems $layout).Count -eq 0) 'the SDK is extracted from the pinned archive'
    Assert-That (-not (Test-Path "$($layout.SdkDir).new")) 'no half-extracted folder is left'
    foreach ($case in @(
            @(@('0.10.0'), "wrong ReXGlue version: .* holds 0\.10\.0", 'an SDK of another release'),
            @(@('0.15.0'), "wrong ReXGlue version: .* holds 0\.15\.0", 'the SDK of the release before'),
            @(@('99.0.0'), 'wrong ReXGlue version', 'an SDK of a later release'),
            @(@($Version, $Version, '0.15.0'), 'mixed ReXGlue versions', '0.15 headers beside the pinned package'),
            @(@('0.15.0', $Version, $Version), 'mixed ReXGlue versions', 'a 0.15 package file beside the pinned headers'),
            @(@($Version, $Version, '0.10.0'), 'mixed ReXGlue versions', '0.10 headers beside the pinned package'),
            @(@('0.10.0', $Version, $Version), 'mixed ReXGlue versions', 'a 0.10 package file beside the pinned headers'))) {
        $identity = $case[0]
        Write-SdkIdentity $layout.SdkDir @identity
        Assert-Problem (Get-SdkIdentityProblems $layout) $case[1] "$($case[2]) is refused"
        Assert-Problem (Test-PatchedRuntime $layout) $case[1] "$($case[2]) is refused as a runtime"
        Assert-Throws { Initialize-RexglueSdk $layout } $case[1] "$($case[2]) stops code generation"
    }
    Write-SdkIdentity $layout.SdkDir $Version
    Write-Text (Join-Path $layout.SdkDir 'include\rex\version.h') '#pragma once'
    Assert-Problem (Get-SdkIdentityProblems $layout) 'version.h does not state' 'headers without a version are refused'
    Write-SdkIdentity $layout.SdkDir $Version
    foreach ($name in 'rexruntime.dll', 'rexruntimerd.dll', 'rexgpu-xenos.dll') {
        Write-Text (Join-Path $layout.SdkDir "bin\$name") 'old'
        Assert-Problem (Get-SdkIdentityProblems $layout) "$([regex]::Escape($name)) belongs to ReXGlue 0\.10" "$name in the SDK is refused"
        Remove-Item (Join-Path $layout.SdkDir "bin\$name")
    }
    $archive = [IO.File]::ReadAllBytes($layout.SdkZip)
    [IO.File]::WriteAllBytes($layout.SdkZip, [byte[]](1, 2, 3))
    Assert-Throws { Get-SdkArchive $layout } 'is not the official ReXGlue' 'an archive with another hash is refused'
    [IO.File]::WriteAllBytes($layout.SdkZip, $archive)

    # ---- Installed runtime, in every configuration -----------------------------------------------------------------

    foreach ($config in $RuntimeConfigs) {
        $layout = Get-RuntimeLayout $config $Work
        Assert-Problem (Test-PatchedRuntime $layout) "rexruntime-patch-$config\.txt is missing" "${config}: a stock SDK is refused"
        $patchedModule = @(Get-RuntimeFiles $layout | Where-Object { $_.IsPatched })[0].Leaf
        Assert-Problem (Test-PatchedRuntime $layout) "$([regex]::Escape($patchedModule)) is the stock ReXGlue release file" "${config}: stock modules are named"
        Install-FixtureRuntime $layout
        Assert-That (@(Test-PatchedRuntime $layout).Count -eq 0) "${config}: a complete patched runtime is accepted ($(@(Test-PatchedRuntime $layout) -join '; '))"
    }
    $layout = Get-RuntimeLayout 'Release' $Work
    Assert-That (@(Test-PatchedRuntime (Get-RuntimeLayout 'Debug' $Work)).Count -eq 0) 'each configuration has its own record'

    foreach ($leaf in 'bin/rexkernel.dll', 'bin/rexgpu-xenos-d3d12.dll', 'bin/rexhid-sdl3.dll', 'bin/SDL3.dll', 'lib/rexui.lib', 'lib/rexhid.lib', 'lib/rexfilesystem.lib', 'lib/tlsf.lib', 'include/rex/common.h') {
        $path = Join-Path $layout.SdkDir $leaf
        $kept = [IO.File]::ReadAllBytes($path)
        Remove-Item -LiteralPath $path
        Assert-Problem (Test-PatchedRuntime $layout) "missing: $([regex]::Escape($leaf))" "a runtime without $leaf is incomplete"
        [IO.File]::WriteAllText($path, 'other')
        Assert-Problem (Test-PatchedRuntime $layout) "$([regex]::Escape($leaf)) does not match the patched build" "another build's $leaf is refused"
        [IO.File]::WriteAllBytes($path, $kept)
    }
    $kernel = Join-Path $layout.SdkDir 'bin\rexkernel.dll'
    Copy-Item (Join-Path $Work 'stock\win-amd64\bin\rexkernel.dll') $kernel -Force
    Assert-Problem (Test-PatchedRuntime $layout) 'rexkernel\.dll is the stock ReXGlue release file' 'one stock module in a patched runtime is refused'
    Install-FixtureRuntime $layout
    Assert-That (@(Test-PatchedRuntime $layout).Count -eq 0) 'the reinstalled runtime is accepted'

    $patch = Join-Path $layout.PatchDir '0001-common.patch'
    $patchText = [IO.File]::ReadAllText($patch)
    [IO.File]::WriteAllText($patch, "$patchText`n")
    Assert-Problem (Test-PatchedRuntime $layout) 'other inputs .*0001-common\.patch changed' 'an edited patch makes the runtime stale'
    [IO.File]::WriteAllText($patch, $patchText)
    New-FixturePatch '0004-new.windows.patch' 'include/rex/common.h'
    Assert-Problem (Test-PatchedRuntime $layout) '0004-new\.windows\.patch added' 'a new patch makes the runtime stale'
    Remove-Item (Join-Path $layout.PatchDir '0004-new.windows.patch')
    $required = Join-Path $layout.PatchDir '0002-windows-only.windows.patch'
    $requiredText = [IO.File]::ReadAllText($required)
    Remove-Item -LiteralPath $required
    Assert-Problem (Test-PatchedRuntime $layout) '0002-windows-only\.windows\.patch removed' 'a removed patch makes the runtime stale'
    [IO.File]::WriteAllText($required, $requiredText)
    New-FixturePatch '0004-new.linux.patch' 'include/rex/other.h'
    Assert-That (@(Test-PatchedRuntime $layout).Count -eq 0) 'a Linux patch leaves the Windows runtime current'
    Remove-Item (Join-Path $layout.PatchDir '0004-new.linux.patch')
    $script:RuntimeCompiler = 'clang version 23.0.0 (fixture); MSVC 0'
    Assert-Problem (Test-PatchedRuntime $layout) 'compiler changed' 'another compiler makes the runtime stale'
    $script:RuntimeCompiler = 'clang version 22.0.0 (fixture); MSVC 0'
    $stampText = [IO.File]::ReadAllText($layout.StampFile)
    [IO.File]::WriteAllText($layout.StampFile, $stampText.Replace('input platform=windows', 'input platform=linux'))
    Assert-Problem (Test-PatchedRuntime $layout) 'is damaged' 'an edited record is refused'
    [IO.File]::WriteAllText($layout.StampFile, $stampText)
    Assert-That (@(Test-PatchedRuntime $layout).Count -eq 0) 'the restored record is accepted'

    # ---- Build folder ----------------------------------------------------------------------------------------------

    $build = New-StagedBuild $layout 'build-release'
    Assert-That (@(Test-StagedRuntime $layout $build).Count -eq 0) "a complete build folder is accepted ($(@(Test-StagedRuntime $layout $build) -join '; '))"
    Remove-Item (Join-Path $build 'rexui-sdl3.dll')
    Assert-Problem (Test-StagedRuntime $layout $build) 'rexui-sdl3\.dll is not next to the executable' 'a missing module is reported'
    Write-Text (Join-Path $build 'rexapu.dll') 'stale'
    Assert-Problem (Test-StagedRuntime $layout $build) 'rexapu\.dll next to the executable is not the installed one' 'a stale module is reported'
    foreach ($name in 'rexruntime.dll', 'rexgpu-xenos.dll', 'rexkernelrd.dll', 'SDL3d.dll', 'TracyClient.dll', 'mine.dll') { Write-Text (Join-Path $build $name) 'x' }
    Assert-Problem (Test-StagedRuntime $layout $build) 'rexruntime\.dll .* belongs to ReXGlue 0\.10' '0.10 beside the pinned runtime is reported'
    Assert-Problem (Test-StagedRuntime $layout $build) 'rexkernelrd\.dll .* belongs to another configuration' 'another configuration''s module is reported'
    Assert-That (@(Get-ForeignRuntimeDlls $layout $build) -notcontains 'mine.dll') 'an unrelated DLL is not called a runtime file'
    Sync-StagedRuntime $layout $build 6>$null
    Remove-ForeignRuntimeDlls $layout $build 6>$null
    Assert-That (@(Test-StagedRuntime $layout $build).Count -eq 0) 'the build folder is repaired'
    Assert-That (Test-Path (Join-Path $build 'mine.dll')) 'an unrelated DLL is kept'

    $loose = Join-Path $Work 'not-a-build'
    Write-Text (Join-Path $loose 'rexruntime.dll') 'x'
    Assert-Throws { Remove-ForeignRuntimeDlls $layout $loose } 'is not a CMake build folder' 'a folder without a CMake cache is left alone'
    $outside = "$Work-outside"
    try {
        Write-Text (Join-Path $outside 'CMakeCache.txt') ''
        Write-Text (Join-Path $outside 'rexruntime.dll') 'x'
        Assert-Throws { Remove-ForeignRuntimeDlls $layout $outside } 'outside the repository' 'a folder outside the repository is left alone'
        Assert-That ((Test-Path (Join-Path $loose 'rexruntime.dll')) -and (Test-Path (Join-Path $outside 'rexruntime.dll'))) 'nothing was removed from either'
    } finally { Remove-Item -LiteralPath $outside -Recurse -Force -ErrorAction SilentlyContinue }
    $oldSdk = Join-Path $Work 'tools\rexglue\win-amd64\bin'
    Write-Text (Join-Path $oldSdk 'rexruntime.dll') 'x'
    Assert-Throws { Remove-ForeignRuntimeDlls $layout $oldSdk } 'outside the repository' 'the SDK folders are never cleaned'

    $store = $layout.SdkDir.Replace('\', '/')
    Write-Text (Join-Path $build 'CMakeCache.txt') "rexglue_DIR:PATH=$store/lib/cmake/rexglue`nOther_DIR:PATH=C:/x`n"
    Assert-That (@(Get-StaleSdkCacheEntries $layout $build).Count -eq 0) 'a build configured for the pinned SDK is kept'
    Write-Text (Join-Path $build 'CMakeCache.txt') "rexglue_DIR:PATH=$($Work.Replace('\', '/'))/tools/rexglue/win-amd64/lib/cmake/rexglue`n"
    Assert-That ((@(Get-StaleSdkCacheEntries $layout $build) -join ',') -eq 'rexglue_DIR') 'a build configured for the 0.10 folder is noticed'

    # ---- Code generator --------------------------------------------------------------------------------------------

    $tool = Initialize-CodegenTool $layout
    Assert-That ((Test-Path $tool) -and -not @(Test-CodegenTool $layout).Count) 'the generator is extracted into its own folder'
    Assert-That ((Get-FileSha256 (Join-Path $layout.CodegenDir 'rexkernel.dll')) -ne (Get-FileSha256 $kernel)) 'the generator uses the stock modules, not the patched ones'
    Copy-Item $kernel (Join-Path $layout.CodegenDir 'rexkernel.dll') -Force
    Assert-Problem (Test-CodegenTool $layout) 'rexkernel\.dll is not the stock ReXGlue' 'a patched module beside the generator is refused'
    $null = Initialize-CodegenTool $layout
    Assert-That (-not @(Test-CodegenTool $layout).Count) 'the generator is repaired from the archive'
    $identity = Get-CodegenIdentity $layout
    $layout.Baseline['SHA256_bin/rexppc.dll'] = 'A' * 64
    Assert-That ((Get-CodegenIdentity $layout) -ne $identity) 'the generator''s identity covers its modules'
    Assert-Problem (Test-CodegenTool $layout) 'rexppc\.dll is not the stock ReXGlue' 'a generator of another release is refused'

    # ---- Source workspace ------------------------------------------------------------------------------------------

    $layout = Get-RuntimeLayout 'Release' $Work
    $saved = $env:SSF2T_SDK_SOURCE
    try {
        $env:SSF2T_SDK_SOURCE = ''
        $workspace = Resolve-SdkWorkspace $Work $layout.Baseline
        Assert-That ($workspace.Path -eq (Join-Path $Work "out\rexglue-sdk-$Version-$($layout.Baseline['SDK_COMMIT'].Substring(0, 12))")) 'the source folder is named after the version and commit'
        Assert-Throws { Resolve-SdkWorkspace $Work $layout.Baseline $Work } 'the repository or one of its ancestors' 'the repository is refused as a source folder'
        Assert-Throws { Resolve-SdkWorkspace $Work $layout.Baseline (Split-Path $Work) } 'the repository or one of its ancestors' 'an ancestor is refused as a source folder'
        Write-Text (Join-Path $workspace.Path 'note.txt') 'x'
        Assert-That ((Resolve-SdkWorkspace $Work $layout.Baseline).Path -eq "$($workspace.Path)-2") 'a source folder that holds something else is left alone'
    } finally { $env:SSF2T_SDK_SOURCE = $saved }

    # ---- Patches applied to the source ------------------------------------------------------------------------------

    $tree = Join-Path $Work 'out\patched-source'
    Write-Text (Join-Path $tree 'src\a.cpp') "a`n"
    Write-Text (Join-Path $tree 'src\b.cpp') "a`n"
    $identityOptions = '-c', 'user.name=fixture', '-c', 'user.email=fixture@localhost', '-c', 'commit.gpgsign=false', '-c', 'core.autocrlf=false', '-c', 'core.hooksPath=none'
    & git -C $tree init --quiet
    & git -C $tree @identityOptions add -A
    & git -C $tree @identityOptions commit --quiet -m fixture
    $patches = @(Get-RuntimePatchFiles $layout)
    $series = Get-SdkPatchSeriesStamp $layout.Baseline $patches
    Assert-That (-not (Test-SdkWorkspacePatched $tree $series)) 'a source without a record is not patched'
    Write-Text (Join-Path $tree 'src\a.cpp') "b`n"
    Write-Text (Join-Path $tree 'src\b.cpp') "b`n"
    Write-SdkWorkspaceStamp $tree $series
    Assert-That (Test-SdkWorkspacePatched $tree $series) 'a source with every patch applied is accepted'
    Write-Text (Join-Path $tree 'src\b.cpp') "a`n"
    Assert-That (-not (Test-SdkWorkspacePatched $tree $series)) 'a source that lost one patched file is not patched'
    Write-Text (Join-Path $tree 'src\b.cpp') "b`n"
    Assert-That (-not (Test-SdkWorkspacePatched $tree (Get-SdkPatchSeriesStamp $layout.Baseline $patches[0]))) 'a source patched with another series is not patched'
    [IO.File]::WriteAllText((Get-SdkWorkspaceStampPath $tree), 'incomplete')
    Assert-That (-not (Test-SdkWorkspacePatched $tree $series)) 'a source whose patching was interrupted is not patched'

    # ---- Replay ----------------------------------------------------------------------------------------------------

    $source = Get-ReadySdkWorkspace $RealLayout.Root $RealLayout.Baseline
    if ($source) {
        foreach ($platform in 'windows', 'linux') {
            $problem = Invoke-SeriesReplay $source.Path $platform (Join-Path $Work "replay-$platform")
            Assert-That (-not $problem) "the $platform series applies to the pinned source ($problem)"
        }
        Write-Host "  patch series replayed on $($source.Path): $($windows.Count) Windows and $($linux.Count) Linux patches"
    } else { Write-Host '  (no ReXGlue source workspace yet: the series is not replayed here; tools\build.ps1 creates one and checks every patch)' }
} finally { Remove-Item -LiteralPath $Work -Recurse -Force -ErrorAction SilentlyContinue }

if ($failures) { Write-Host "$failures of $checks checks failed" -ForegroundColor Red; exit 1 }
Write-Host "ReXGlue SDK rules: $checks checks passed"
