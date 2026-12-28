# Shared by codegen.ps1, build.ps1, build-patched-rexruntime.ps1, package-release.ps1 and test.ps1: the ReXGlue release
# pinned by patches\rexglue-sdk\baseline.env, its folder in tools\rexglue, the modules of a configuration, the check that
# the installed ones were built from this branch's patches, and the check that a build folder holds exactly those.

. (Join-Path $PSScriptRoot 'sdk-workspace.ps1')

$RuntimeRoot = Split-Path $PSScriptRoot -Parent
$RuntimePlatform = 'windows'
$RuntimePreset = 'win-amd64'
$RuntimeBuildFlags = '-march=x86-64-v2'
$RuntimeConfigs = @('Debug', 'RelWithDebInfo', 'Release')
$MinimumClangMajor = 22
# The runtime files of ReXGlue 0.10, which 0.15 replaced with one library per module.
$RetiredRuntimePattern = '^(rexruntime|rexgpu-xenos)(d|rd)?\.dll$'

function Get-VisualStudioRoot {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path $vswhere)) { throw 'Visual Studio Installer (vswhere.exe) not found' }
    $vsRoot = "$(& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 Microsoft.VisualStudio.Component.VC.Llvm.Clang -property installationPath)".Trim()
    if (-not $vsRoot) { throw 'Visual Studio with the C++ x64 tools and C++ Clang tools is required' }
    return $vsRoot
}

function Get-ClangMajorVersion([string]$Banner) {
    if ($Banner -match 'clang version (\d+)\.') { return [int]$Matches[1] }
    return 0
}

# The clang and MSVC toolset versions ReXGlue is built with.
$script:RuntimeCompiler = $null
function Get-RuntimeCompiler {
    if (-not $script:RuntimeCompiler) {
        $vsRoot = Get-VisualStudioRoot
        $clang = "$(& (Join-Path $vsRoot 'VC\Tools\Llvm\x64\bin\clang++.exe') --version | Select-Object -First 1)".Trim()
        if ((Get-ClangMajorVersion $clang) -lt $MinimumClangMajor) {
            throw "ReXGlue needs Clang $MinimumClangMajor or newer; Visual Studio's C++ Clang tools report '$clang'. Update them in the Visual Studio Installer."
        }
        $msvc = "$(Get-Content -LiteralPath (Join-Path $vsRoot 'VC\Auxiliary\Build\Microsoft.VCToolsVersion.default.txt') -TotalCount 1)".Trim()
        $script:RuntimeCompiler = "$clang; MSVC $msvc"
    }
    return $script:RuntimeCompiler
}

# The fxc.exe the ReXGlue build compiles its Direct3D 12 shaders with, found the way the build finds it: the Windows SDK of
# the environment first, else the newest installed one.
function Get-ShaderCompilerPath([string]$KitsRoot, [string]$Selected = $env:WindowsSdkVerBinPath) {
    if (-not $KitsRoot) {
        $KitsRoot = "$((Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots', 'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows Kits\Installed Roots' -ErrorAction SilentlyContinue |
            Where-Object { $_.PSObject.Properties['KitsRoot10'] } | Select-Object -First 1).KitsRoot10)"
    }
    $folders = @(if ($Selected) { $Selected })
    if ($KitsRoot -and (Test-Path -LiteralPath (Join-Path $KitsRoot 'bin'))) {
        $folders += @(Get-ChildItem -LiteralPath (Join-Path $KitsRoot 'bin') -Directory | Where-Object { $_.Name -match '^10(\.\d+)+$' } |
            Sort-Object { [version]$_.Name } -Descending | ForEach-Object { $_.FullName })
    }
    foreach ($folder in $folders) {
        foreach ($architecture in 'x64', 'x86') {
            $path = Join-Path $folder "$architecture\fxc.exe"
            if (Test-Path -LiteralPath $path -PathType Leaf) { return $path }
        }
    }
    throw 'fxc.exe was not found. ReXGlue compiles its Direct3D 12 shaders with it: install a Windows 10 or Windows 11 SDK with the Visual Studio Installer.'
}

function Get-FileSha256([string]$Path) {
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

function Get-TextSha256([string]$Text) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try { return ([BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($Text))) -replace '-', '').ToLowerInvariant() }
    finally { $sha.Dispose() }
}

function Read-RuntimeBaseline([string]$PatchDir = (Join-Path $RuntimeRoot 'patches\rexglue-sdk')) {
    $values = [ordered]@{}
    foreach ($line in [IO.File]::ReadAllLines((Join-Path $PatchDir 'baseline.env'))) {
        if ($line -match '^([A-Za-z0-9_./-]+)=(.*?)\s*$') { $values[$Matches[1]] = $Matches[2] }
    }
    foreach ($key in 'SDK_VERSION', 'SDK_TAG', 'SDK_COMMIT', 'SDK_ZIP_SHA256', 'SDK_WINDOWS_MODULES') {
        if (-not $values[$key]) { throw "$PatchDir\baseline.env has no $key" }
    }
    return $values
}

# Where one configuration of the pinned SDK lives. The tests pass their own folders.
function Get-RuntimeLayout([string]$Config = 'Release', [string]$Root = $RuntimeRoot) {
    $patchDir = Join-Path $Root 'patches\rexglue-sdk'
    $baseline = Read-RuntimeBaseline $patchDir
    $version = $baseline['SDK_VERSION']
    $store = Join-Path $Root 'tools\rexglue'
    $sdk = Join-Path $store "$version\win-amd64"
    return @{
        Root       = $Root
        Config     = $Config
        PatchDir   = $patchDir
        Baseline   = $baseline
        SdkDir     = $sdk
        SdkZip     = Join-Path $store "rexglue-sdk-$version-win-amd64.zip"
        CodegenDir = Join-Path $store "$version\codegen-win-amd64"
        StampName  = "rexruntime-patch-$Config.txt"
        StampFile  = Join-Path $sdk "rexruntime-patch-$Config.txt"
    }
}

function Get-RuntimeConfigSuffix([string]$Config) { return @{ Debug = 'd'; RelWithDebInfo = 'rd'; Release = '' }[$Config] }

function Get-BaselineList($Layout, [string]$Key) {
    return @("$($Layout.Baseline[$Key])" -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ })
}

# NNNN-name.patch applies on every platform, NNNN-name.windows.patch only here and NNNN-name.linux.patch only on
# Linux (tools/build-patched-rexruntime.sh). The numbers are unique, so the order is unambiguous.
$RuntimePatchNamePattern = '^(?<number>[0-9]{4})-[a-z0-9]+(-[a-z0-9]+)*(\.(?<platform>windows|linux))?\.patch$'

# The patches a platform applies, in the order they are applied (by ordinal name).
function Get-RuntimePatchFiles($Layout, [string]$Platform = $RuntimePlatform) {
    $files = @{}
    $numbers = @{}
    foreach ($file in Get-ChildItem -LiteralPath $Layout.PatchDir -Force) {
        if ($file.Name -eq 'baseline.env') { continue }
        if ($file.Name -notmatch $RuntimePatchNamePattern) { throw "patches\rexglue-sdk\$($file.Name) is not named NNNN-name[.windows|.linux].patch" }
        $number = $Matches['number']
        if ($numbers.ContainsKey($number)) { throw "patches\rexglue-sdk\$($file.Name) and $($numbers[$number]) share the number $number" }
        $numbers[$number] = $file.Name
        if ($Matches['platform'] -and $Matches['platform'] -ne $Platform) { continue }
        $files[$file.Name] = $file.FullName
    }
    if (-not $files.Count) { throw 'No patches in patches\rexglue-sdk' }
    $names = [string[]]@($files.Keys)
    [Array]::Sort($names, [StringComparer]::Ordinal)
    return @($names | ForEach-Object { [pscustomobject]@{ Name = $_; Path = $files[$_] } })
}

# The files of the layout's configuration. IsPatched marks the modules a patched build must change, and StockAbsent the
# import libraries only a patched build has.
function Get-RuntimeFiles($Layout) {
    $suffix = Get-RuntimeConfigSuffix $Layout.Config
    $omits = @(if ($Layout.Config -eq 'Release') { Get-BaselineList $Layout 'SDK_RELEASE_OMITS' })
    $patched = Get-BaselineList $Layout 'SDK_WINDOWS_PATCHED_MODULES'
    $extra = @(Get-BaselineList $Layout 'SDK_WINDOWS_PATCHED_IMPORT_LIBS')
    foreach ($module in (Get-BaselineList $Layout 'SDK_WINDOWS_MODULES' | Where-Object { $omits -notcontains $_ })) {
        [pscustomobject]@{ Leaf = "bin/$module$suffix.dll"; IsPatched = $patched -contains $module; StockAbsent = $false }
    }
    $libraries = @(Get-BaselineList $Layout 'SDK_WINDOWS_IMPORT_LIBS') + $extra + @(Get-BaselineList $Layout 'SDK_WINDOWS_STATIC_LIBS')
    foreach ($library in ($libraries | Where-Object { $omits -notcontains $_ })) {
        [pscustomobject]@{ Leaf = "lib/$library$suffix.lib"; IsPatched = $false; StockAbsent = $extra -contains $library }
    }
}

# The DLLs a configuration loads.
function Get-RuntimeDllNames($Layout) {
    return @(Get-RuntimeFiles $Layout | Where-Object { $_.Leaf -like 'bin/*' } | ForEach-Object { Split-Path $_.Leaf -Leaf })
}

# The CMake targets that produce those files.
function Get-RuntimeBuildTargets($Layout) {
    return @(@(Get-BaselineList $Layout 'SDK_WINDOWS_MODULES') + @(Get-BaselineList $Layout 'SDK_WINDOWS_STATIC_LIBS') |
        ForEach-Object { if ($_ -eq 'SDL3') { 'SDL3-shared' } else { $_ } })
}

# The SDK headers the patches add or change: the program must compile against the ones the modules were built with.
function Get-RuntimeHeaders($Layout) {
    $leaves = @{}
    foreach ($patch in Get-RuntimePatchFiles $Layout) {
        foreach ($line in [IO.File]::ReadLines($patch.Path)) {
            if ($line -match '^diff --git a/(include/rex/\S+) b/') { $leaves[$Matches[1]] = $true }
        }
    }
    $names = [string[]]@($leaves.Keys)
    [Array]::Sort($names, [StringComparer]::Ordinal)
    return $names
}

# Everything the installed files are built from: the baseline, the compiler, the build settings and the ordered patches.
function Get-RuntimeInputs($Layout) {
    $inputs = [ordered]@{}
    $keys = [string[]]@($Layout.Baseline.Keys)
    [Array]::Sort($keys, [StringComparer]::Ordinal)
    foreach ($key in $keys) { $inputs["baseline.$key"] = $Layout.Baseline[$key] }
    $inputs['platform'] = $RuntimePlatform
    $inputs['config'] = $Layout.Config
    $inputs['compiler'] = Get-RuntimeCompiler
    $inputs['build.flags'] = $RuntimeBuildFlags
    $inputs['build.targets'] = (Get-RuntimeBuildTargets $Layout) -join ','
    foreach ($patch in Get-RuntimePatchFiles $Layout) { $inputs["patch.$($patch.Name)"] = Get-FileSha256 $patch.Path }
    return $inputs
}

function Get-InputsSha256($Inputs) {
    return Get-TextSha256 ((@($Inputs.Keys | ForEach-Object { "$_=$($Inputs[$_])" })) -join "`n")
}

# The keys added, changed or removed between two input lists.
function Get-RuntimeInputsChange($Old, $New) {
    $changes = @()
    foreach ($key in $New.Keys) {
        if (-not $Old.Contains($key)) { $changes += "$key added" }
        elseif ($Old[$key] -ne $New[$key]) { $changes += "$key changed" }
    }
    foreach ($key in $Old.Keys) { if (-not $New.Contains($key)) { $changes += "$key removed" } }
    if ($changes.Count -gt 6) { $changes = @($changes[0..5]) + "$($changes.Count - 6) more" }
    return $changes -join ', '
}

# Records the installed files with the inputs they were built from.
function Write-RuntimeStamp($Layout, $Inputs) {
    $lines = @("inputs_sha256=$(Get-InputsSha256 $Inputs)") + @($Inputs.Keys | ForEach-Object { "input $_=$($Inputs[$_])" })
    foreach ($leaf in @(Get-RuntimeFiles $Layout | ForEach-Object { $_.Leaf }) + @(Get-RuntimeHeaders $Layout)) {
        $lines += "file $(Get-FileSha256 (Join-Path $Layout.SdkDir $leaf))  $leaf"
    }
    [IO.File]::WriteAllText($Layout.StampFile, (($lines -join "`n") + "`n"), (New-Object Text.UTF8Encoding $false))
}

function Read-RuntimeStamp($Layout) {
    if (-not (Test-Path -LiteralPath $Layout.StampFile -PathType Leaf)) { return $null }
    $stamp = @{ InputsSha256 = ''; Inputs = [ordered]@{}; Hashes = @{} }
    foreach ($line in [IO.File]::ReadAllLines($Layout.StampFile)) {
        if ($line -match '^inputs_sha256=([0-9a-f]{64})$') { $stamp.InputsSha256 = $Matches[1] }
        elseif ($line -match '^input ([^=]+)=(.*)$') { $stamp.Inputs[$Matches[1]] = $Matches[2] }
        elseif ($line -match '^file ([0-9a-f]{64})  (.+)$') { $stamp.Hashes[$Matches[2]] = $Matches[1] }
    }
    return $stamp
}

# What is wrong with the SDK folder itself: missing, another release than the pinned one, or a mix of two.
function Get-SdkIdentityProblems($Layout) {
    $expected = $Layout.Baseline['SDK_VERSION']
    if (-not (Test-Path -LiteralPath (Join-Path $Layout.SdkDir 'lib\cmake\rexglue') -PathType Container)) {
        return @("ReXGlue $expected is not in $($Layout.SdkDir) (tools\codegen.ps1 installs it)")
    }
    $problems = @()
    $versions = [ordered]@{}
    foreach ($source in @(
        @('lib\cmake\rexglue\rexglueConfigVersion.cmake', 'set\(PACKAGE_VERSION "([^"]+)"\)'),
        @('lib\cmake\rexglue\rexglueConfig.cmake', 'set\(REXGLUE_VERSION_STRING "([^"]+)"\)'),
        @('include\rex\version.h', '#define REXGLUE_VERSION_STRING "([^"]+)"'))) {
        $path = Join-Path $Layout.SdkDir $source[0]
        $match = if (Test-Path -LiteralPath $path -PathType Leaf) { [regex]::Match([IO.File]::ReadAllText($path), $source[1]) }
        if ($match -and $match.Success) { $versions[$source[0]] = $match.Groups[1].Value } else { $problems += "$($source[0]) does not state a ReXGlue version" }
    }
    $distinct = @($versions.Values | Sort-Object -Unique)
    if ($distinct.Count -gt 1) {
        $problems += "mixed ReXGlue versions in $($Layout.SdkDir): $(($versions.Keys | ForEach-Object { "$_ is $($versions[$_])" }) -join ', ')"
    } elseif ($distinct.Count -and $distinct[0] -ne $expected) {
        $problems += "wrong ReXGlue version: $($Layout.SdkDir) holds $($distinct[0]); patches\rexglue-sdk pins $expected"
    }
    foreach ($file in Get-ChildItem -LiteralPath (Join-Path $Layout.SdkDir 'bin') -Filter '*.dll' -File -ErrorAction SilentlyContinue) {
        if ($file.Name -match $RetiredRuntimePattern) { $problems += "bin\$($file.Name) belongs to ReXGlue 0.10; $expected has no such module" }
    }
    return $problems
}

# Returns the problems found; an empty list means the SDK folder holds this configuration of the project's patched
# runtime, built from the current baseline and patches.
function Test-PatchedRuntime($Layout) {
    $identity = @(Get-SdkIdentityProblems $Layout)
    if ($identity.Count) { return $identity }
    $problems = New-Object System.Collections.Generic.List[string]
    $stamp = Read-RuntimeStamp $Layout
    if (-not $stamp) {
        $problems.Add("$($Layout.StampName) is missing in $($Layout.SdkDir): the $($Layout.Config) runtime is not built from patches\rexglue-sdk yet")
    } else {
        $inputs = Get-RuntimeInputs $Layout
        if ($stamp.InputsSha256 -ne (Get-InputsSha256 $stamp.Inputs)) { $problems.Add("$($Layout.StampName) is damaged") }
        elseif ($stamp.InputsSha256 -ne (Get-InputsSha256 $inputs)) { $problems.Add("runtime was built from other inputs than the current ones ($(Get-RuntimeInputsChange $stamp.Inputs $inputs))") }
    }
    foreach ($file in Get-RuntimeFiles $Layout) {
        $path = Join-Path $Layout.SdkDir $file.Leaf
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { $problems.Add("missing: $($file.Leaf)"); continue }
        $hash = Get-FileSha256 $path
        if ($file.IsPatched -and $hash -eq $Layout.Baseline["SHA256_$($file.Leaf)"]) { $problems.Add("$($file.Leaf) is the stock ReXGlue release file"); continue }
        if (-not $stamp) { continue }
        if (-not $stamp.Hashes.ContainsKey($file.Leaf)) { $problems.Add("$($file.Leaf) is not in $($Layout.StampName)") }
        elseif ($hash -ne $stamp.Hashes[$file.Leaf]) { $problems.Add("$($file.Leaf) does not match the patched build") }
    }
    if ($stamp) {
        foreach ($leaf in Get-RuntimeHeaders $Layout) {
            $path = Join-Path $Layout.SdkDir $leaf
            if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { $problems.Add("missing: $leaf") }
            elseif ((Get-FileSha256 $path) -ne $stamp.Hashes[$leaf]) { $problems.Add("$leaf does not match the patched build") }
        }
    }
    return $problems.ToArray()
}

function Get-RuntimeSummary($Layout) {
    $stamp = Read-RuntimeStamp $Layout
    $patches = @($stamp.Inputs.Keys | Where-Object { $_ -like 'patch.*' }).Count
    return "ReXGlue $($stamp.Inputs['baseline.SDK_VERSION']) $($Layout.Config), $patches patches, fingerprint $($stamp.InputsSha256.Substring(0, 12))"
}

# Rebuilds and installs the configuration if the installed one is not current, and stops if it still is not afterwards.
function Update-PatchedRuntime($Layout, [int]$Jobs = 0, [string]$Builder = (Join-Path $PSScriptRoot 'build-patched-rexruntime.ps1')) {
    $problems = @(Test-PatchedRuntime $Layout)
    if ($problems.Count) {
        Write-Host "ReXGlue patches: the installed $($Layout.Config) runtime is out of date, rebuilding it:"
        foreach ($problem in $problems) { Write-Host "  $problem" }
        $builderArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $Builder, '-Config', $Layout.Config)
        if ($Jobs -gt 0) { $builderArgs += @('-Jobs', $Jobs) }
        & (Get-Process -Id $PID).Path @builderArgs
        if ($LASTEXITCODE) { throw "Building the patched ReXGlue runtime failed ($LASTEXITCODE)" }
        $problems = @(Test-PatchedRuntime $Layout)
        if ($problems.Count) {
            foreach ($problem in $problems) { Write-Host "  $problem" -ForegroundColor Red }
            throw 'The rebuilt ReXGlue runtime still does not match patches\rexglue-sdk'
        }
    }
    Write-Host "ReXGlue patches: current ($(Get-RuntimeSummary $Layout))"
}

# Copies a file through a temporary name, and leaves an identical one alone so nothing that depends on it is rebuilt.
function Install-RuntimeFile([string]$Source, [string]$Target) {
    if ((Test-Path -LiteralPath $Target -PathType Leaf) -and (Get-FileSha256 $Source) -eq (Get-FileSha256 $Target)) { return $false }
    New-Item -ItemType Directory -Force (Split-Path $Target) | Out-Null
    Copy-Item -LiteralPath $Source -Destination "$Target.tmp" -Force
    (Get-Item -LiteralPath "$Target.tmp").LastWriteTimeUtc = [DateTime]::UtcNow
    try { Move-Item -LiteralPath "$Target.tmp" -Destination $Target -Force }
    catch {
        Remove-Item -LiteralPath "$Target.tmp" -Force -ErrorAction SilentlyContinue
        throw "Could not replace $Target (is the game still running?): $($_.Exception.Message)"
    }
    return $true
}

# The official release archive, downloaded once and only used when its hash is the pinned one.
function Get-SdkArchive($Layout) {
    $version = $Layout.Baseline['SDK_VERSION']
    if (-not (Test-Path -LiteralPath $Layout.SdkZip -PathType Leaf)) {
        New-Item -ItemType Directory -Force (Split-Path $Layout.SdkZip) | Out-Null
        $url = "https://github.com/rexglue/rexglue-sdk/releases/download/$($Layout.Baseline['SDK_TAG'])/$(Split-Path $Layout.SdkZip -Leaf)"
        Write-Host "Downloading ReXGlue SDK $version..."
        $ProgressPreference = 'SilentlyContinue'
        Invoke-WebRequest -Uri $url -OutFile "$($Layout.SdkZip).part" -UseBasicParsing
        Move-Item -LiteralPath "$($Layout.SdkZip).part" -Destination $Layout.SdkZip -Force
    }
    if ((Get-FileSha256 $Layout.SdkZip) -ne $Layout.Baseline['SDK_ZIP_SHA256']) { throw "$($Layout.SdkZip) is not the official ReXGlue $version release" }
    return $Layout.SdkZip
}

# Extracts the pinned SDK into its own folder when it is not there. Folders of other releases are never touched.
function Initialize-RexglueSdk($Layout) {
    if (-not (Test-Path -LiteralPath (Join-Path $Layout.SdkDir 'lib\cmake\rexglue') -PathType Container)) {
        $zip = Get-SdkArchive $Layout
        if (Test-Path -LiteralPath $Layout.SdkDir) { throw "$($Layout.SdkDir) exists but is not a ReXGlue SDK; remove it and run this again" }
        Write-Host "Extracting ReXGlue SDK $($Layout.Baseline['SDK_VERSION'])..."
        $staging = "$($Layout.SdkDir).new"
        Remove-Item -LiteralPath $staging -Recurse -Force -ErrorAction SilentlyContinue
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        [IO.Compression.ZipFile]::ExtractToDirectory($zip, $staging)
        Move-Item -LiteralPath (Join-Path $staging 'win-amd64') -Destination $Layout.SdkDir
        Remove-Item -LiteralPath $staging -Recurse -Force
    }
    $problems = @(Get-SdkIdentityProblems $Layout)
    if ($problems.Count) { throw "$($problems -join '; ') (remove $($Layout.SdkDir) to extract it again)" }
}

function Get-CodegenFiles($Layout) {
    return @(Get-BaselineList $Layout 'SDK_WINDOWS_CODEGEN_MODULES' | ForEach-Object { "bin/$_.dll" }) + 'bin/rexglue.exe'
}

# Identifies the code generator; part of the stamp of every generated image. tools/check-guest-code.sh computes the same.
function Get-CodegenIdentity($Layout) {
    return Get-TextSha256 ((Get-CodegenFiles $Layout | ForEach-Object { "$_ $($Layout.Baseline["SHA256_$_"].ToLowerInvariant())" }) -join "`n")
}

function Test-CodegenTool($Layout) {
    foreach ($leaf in Get-CodegenFiles $Layout) {
        $path = Join-Path $Layout.CodegenDir (Split-Path $leaf -Leaf)
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { "missing: $path" }
        elseif ((Get-FileSha256 $path) -ne $Layout.Baseline["SHA256_$leaf"]) { "$path is not the stock ReXGlue $($Layout.Baseline['SDK_VERSION']) file" }
    }
}

# rexglue.exe loads the runtime modules beside it, and the ones in the SDK folder are replaced by the patched build, so
# code generation runs the stock tool from a folder of its own. Returns its path.
function Initialize-CodegenTool($Layout) {
    $tool = Join-Path $Layout.CodegenDir 'rexglue.exe'
    if (-not @(Test-CodegenTool $Layout).Count) { return $tool }
    Expand-SdkFiles $Layout (Get-CodegenFiles $Layout) { param($Leaf) Join-Path $Layout.CodegenDir (Split-Path $Leaf -Leaf) }
    $problems = @(Test-CodegenTool $Layout)
    if ($problems.Count) { throw "The ReXGlue code generator is not usable: $($problems -join '; ')" }
    return $tool
}

# The version the code generator states. One that does not run is reported with its path, exit code and output.
function Get-CodegenToolVersion([string]$Tool) {
    $ErrorActionPreference = 'Continue'
    $global:LASTEXITCODE = 0
    try { $output = "$(& $Tool --version 2>&1 | Out-String)".Trim() }
    catch { throw "The ReXGlue code generator $Tool did not start: $($_.Exception.Message)" }
    $code = $LASTEXITCODE
    $version = ($output -split '\s+')[0]
    if ($code -eq 0 -and $version -match '^\d+(\.\d+){2}') { return $version }
    $cause = switch (('0x{0:X8}' -f $code)) {
        '0xC0000135' { 'a DLL it needs is missing' }
        '0xC0000139' { 'a DLL it loads is of another build' }
        '0xC000007B' { 'a DLL it loads is damaged or for another processor' }
        '0xC000001D' { 'this processor lacks an instruction it uses' }
        '0xC0000005' { 'it crashed' }
        default { if ($output) { "it printed '$(($output -split "`r?`n")[0])'" } else { 'it printed nothing' } }
    }
    throw "The ReXGlue code generator $Tool states no version: $cause (exit code $code, $('0x{0:X8}' -f $code))"
}

# A configured SDK source takes its version from the git tag, not from its files, so one without the tag builds modules
# that give themselves another version.
function Assert-SdkSourceVersion($Layout, [string]$BuildTree) {
    $header = Join-Path $BuildTree 'include\rex\version.h'
    $match = if (Test-Path -LiteralPath $header -PathType Leaf) { [regex]::Match([IO.File]::ReadAllText($header), '#define REXGLUE_VERSION_STRING "([^"]*)"') }
    $stated = if ($match -and $match.Success) { $match.Groups[1].Value } else { 'no version' }
    if ($stated -ne $Layout.Baseline['SDK_VERSION']) {
        throw "The ReXGlue source is configured as $stated, not $($Layout.Baseline['SDK_VERSION']): its checkout has no tag $($Layout.Baseline['SDK_TAG']). Remove the source folder to fetch it again"
    }
}

# Extracts single files of the release archive; $Target maps a path in the archive to its destination.
function Expand-SdkFiles($Layout, [string[]]$Leaves, [scriptblock]$Target) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = [IO.Compression.ZipFile]::OpenRead((Get-SdkArchive $Layout))
    try {
        foreach ($leaf in $Leaves) {
            $path = & $Target $leaf
            $entry = $archive.GetEntry("win-amd64/$leaf")
            if (-not $entry) { throw "$leaf is not in the SDK download" }
            New-Item -ItemType Directory -Force (Split-Path $path) | Out-Null
            [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, "$path.stock", $true)
            $null = Install-RuntimeFile "$path.stock" $path
            Remove-Item -LiteralPath "$path.stock" -Force
        }
    } finally { $archive.Dispose() }
}

# The runtime DLLs in a build folder that do not belong to the configuration: another configuration's, or ReXGlue 0.10's.
function Get-ForeignRuntimeDlls($Layout, [string]$BuildDir) {
    $expected = @(Get-RuntimeDllNames $Layout)
    $others = foreach ($config in $RuntimeConfigs) {
        $other = $Layout.Clone()
        $other.Config = $config
        Get-RuntimeDllNames $other
    }
    return @(Get-ChildItem -LiteralPath $BuildDir -Filter '*.dll' -File -Force -ErrorAction SilentlyContinue | ForEach-Object { $_.Name } |
        Where-Object { $_ -match $RetiredRuntimePattern -or ($others -contains $_ -and $expected -notcontains $_) } | Sort-Object)
}

# Returns the problems found; an empty list means $BuildDir holds the executable and exactly the SDK's DLLs.
function Test-StagedRuntime($Layout, [string]$BuildDir) {
    $problems = New-Object System.Collections.Generic.List[string]
    $exe = Join-Path $BuildDir 'ssf2t_hd_remix.exe'
    if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) { $problems.Add("missing executable: $exe") }
    foreach ($name in Get-RuntimeDllNames $Layout) {
        $expected = Join-Path $Layout.SdkDir "bin\$name"
        $actual = Join-Path $BuildDir $name
        if (-not (Test-Path -LiteralPath $expected -PathType Leaf)) { $problems.Add("missing in the SDK: $expected"); continue }
        if (-not (Test-Path -LiteralPath $actual -PathType Leaf)) { $problems.Add("$name is not next to the executable`n    expected: $expected`n    actual:   (missing) $actual"); continue }
        $expectedHash = Get-FileSha256 $expected
        $actualHash = Get-FileSha256 $actual
        if ($expectedHash -ne $actualHash) {
            $problems.Add("$name next to the executable is not the installed one`n    expected: $expected ($($expectedHash.Substring(0, 12)))`n    actual:   $actual ($($actualHash.Substring(0, 12)))")
        }
    }
    foreach ($name in Get-ForeignRuntimeDlls $Layout $BuildDir) {
        $what = if ($name -match $RetiredRuntimePattern) { 'ReXGlue 0.10' } else { 'another configuration' }
        $problems.Add("$name in the $($Layout.Config) build folder belongs to $what")
    }
    return $problems.ToArray()
}

# Deletes the runtime DLLs that do not belong in one of the port's own build folders, and nothing else.
function Remove-ForeignRuntimeDlls($Layout, [string]$BuildDir) {
    if (-not (Test-Path -LiteralPath $BuildDir -PathType Container)) { return }
    $foreign = @(Get-ForeignRuntimeDlls $Layout $BuildDir)
    if (-not $foreign.Count) { return }
    $folder = Get-CanonicalSdkPath $BuildDir
    $root = Get-CanonicalSdkPath $Layout.Root
    $store = Join-Path $root 'tools'
    if (-not $folder.StartsWith("$root\", [StringComparison]::OrdinalIgnoreCase) -or "$folder\".StartsWith("$store\", [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to remove runtime DLLs outside the repository's build folders: $folder"
    }
    if (-not (Test-Path -LiteralPath (Join-Path $folder 'CMakeCache.txt') -PathType Leaf)) { throw "Refusing to remove runtime DLLs: $folder is not a CMake build folder" }
    foreach ($name in $foreign) {
        $path = Join-Path $folder $name
        if ((Get-Item -LiteralPath $path -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Refusing to remove $path, which is a link" }
        try { Remove-Item -LiteralPath $path -Force }
        catch { throw "Could not remove $path (is the game still running?): $($_.Exception.Message)" }
        Write-Host "Removed $name, which does not belong to the $($Layout.Config) runtime"
    }
}

# Copies the SDK's DLLs over the ones in $BuildDir that differ.
function Sync-StagedRuntime($Layout, [string]$BuildDir) {
    foreach ($name in Get-RuntimeDllNames $Layout) {
        $expected = Join-Path $Layout.SdkDir "bin\$name"
        if (-not (Test-Path -LiteralPath $expected -PathType Leaf)) { continue }
        if (Install-RuntimeFile $expected (Join-Path $BuildDir $name)) { Write-Host "Restaged $name from tools\rexglue" }
    }
}

# Package folders an existing CMake cache took from another SDK than the pinned one.
function Get-StaleSdkCacheEntries($Layout, [string]$BuildDir) {
    $cache = Join-Path $BuildDir 'CMakeCache.txt'
    if (-not (Test-Path -LiteralPath $cache -PathType Leaf)) { return @() }
    $store = (Get-CanonicalSdkPath (Join-Path $Layout.Root 'tools\rexglue')).Replace('\', '/')
    $current = (Get-CanonicalSdkPath $Layout.SdkDir).Replace('\', '/')
    return @([IO.File]::ReadAllLines($cache) | Where-Object {
        $_ -match '^([A-Za-z0-9_]+_DIR):PATH=(.+)$' -and
        $Matches[2].Replace('\', '/').StartsWith("$store/", [StringComparison]::OrdinalIgnoreCase) -and
        -not $Matches[2].Replace('\', '/').StartsWith("$current/", [StringComparison]::OrdinalIgnoreCase)
    } | ForEach-Object { ($_ -split ':')[0] })
}
