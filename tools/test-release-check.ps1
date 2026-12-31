<#
.SYNOPSIS
  Checks that check-release-folder.ps1 accepts a fresh extraction and refuses player data, logs, game files,
  debug markers and developer paths. Scratch folders only; nothing is built, launched or published.
#>
$ErrorActionPreference = 'Stop'
$ReleaseCheck = Join-Path $PSScriptRoot 'check-release-folder.ps1'
$Root = Split-Path $PSScriptRoot -Parent
$StageRoot = Join-Path ([IO.Path]::GetTempPath()) 'ssf2t_release_check'
. (Join-Path $PSScriptRoot 'character-packages.ps1')
. (Join-Path $PSScriptRoot 'rexruntime-patch.ps1')
$RuntimeDlls = @(Get-RuntimeDllNames (Get-RuntimeLayout 'Release'))
$Placeholder = [Text.Encoding]::ASCII.GetBytes('placeholder package')
$PlaceholderHash = (Get-FileHash -InputStream ([IO.MemoryStream]::new($Placeholder)) -Algorithm SHA256).Hash.ToLowerInvariant()
# The real list of names, with the size and hash of the placeholder every case stages.
$FixtureTable = Join-Path $StageRoot 'character_packages.h'
$Packages = Get-CharacterPackages (Join-Path $Root 'src\character\character_packages.h')
$FirstPackage = "assets\characters\$($Packages[0].File)"

# A minimal 64-bit PE whose one section holds an import or delay import table naming $Imports.
function New-PeBytes([string[]]$Imports, [switch]$Delayed, [int]$Protection = 0x160, [long]$SectionFlags = 0x40000040) {
    $bytes = New-Object byte[] 0x600
    $put = { param($At, $Value, $Size) [Array]::Copy([BitConverter]::GetBytes([uint64]$Value), 0, $bytes, $At, $Size) }
    & $put 0 0x5A4D 2; & $put 0x3C 0x40 4; & $put 0x40 0x4550 4
    & $put 0x44 0x8664 2; & $put 0x46 1 2; & $put 0x54 240 2
    & $put 0x58 0x20B 2; & $put (0x58 + 108) 16 4; & $put (0x58 + 70) $Protection 2
    $index, $stride, $nameAt = if ($Delayed) { 13, 32, 4 } else { 1, 20, 12 }
    & $put (0x58 + 112 + 8 * $index) 0x1000 4
    $section = 0x58 + 240
    & $put ($section + 36) $SectionFlags 4
    & $put ($section + 8) 0x400 4; & $put ($section + 12) 0x1000 4; & $put ($section + 16) 0x400 4; & $put ($section + 20) 0x200 4
    $text = $stride * ($Imports.Count + 1)
    for ($i = 0; $i -lt $Imports.Count; $i++) {
        & $put (0x200 + $stride * $i + $nameAt) (0x1000 + $text) 4
        $name = [Text.Encoding]::ASCII.GetBytes($Imports[$i])
        [Array]::Copy($name, 0, $bytes, 0x200 + $text, $name.Length)
        $text += $name.Length + 1
    }
    return , $bytes
}

# Each case adds one item to a clean extraction: a relative path, or path -> content. Only a case marked Accept passes.
$Cases = [ordered]@{
    'fresh extraction'   = $null
    'empty user_data'    = @{ Path = 'user_data\' }
    'settings'           = @{ Path = 'user_data\settings.toml' }
    'title save folder'  = @{ Path = '584108A4\content' }
    'cache'              = @{ Path = 'cache\shaders\a.bin' }
    'migration leftover' = @{ Path = 'user_data.migrating\' }
    'log'                = @{ Path = 'logs\ssf2t_hd_remix_001.log' }
    'game file'          = @{ Path = 'game\default.xex' }
    'game file mixed'    = @{ Path = 'game\Default.xex' }
    'game file upper'    = @{ Path = 'DEFAULT.XEX' }
    'title update'       = @{ Path = 'game\default.xexp' }
    'any xexp'           = @{ Path = 'other.xexp' }
    'asset archive'      = @{ Path = 'flog_x360.fpg' }
    'pdb'                = @{ Path = 'ssf2t_hd_remix.pdb' }
    'updater pdb'        = @{ Path = 'trg-updater.pdb' }
    'debug file'         = @{ Path = 'trg-updater.debug' }
    'renderdoc'          = @{ Path = 'renderdoc.dll' }
    'vulkan layer'       = @{ Path = 'VkLayer_test.json' }
    'unexpected file'    = @{ Path = 'notes.txt' }
    'nested xex'         = @{ Path = 'licenses\Default.Xex' }
    'any xex'            = @{ Path = 'other.xex' }
    'crash dump'         = @{ Path = 'crash.dmp' }
    'backup'             = @{ Path = 'ssf2t_hd_remix.toml.bak' }
    'temp file'          = @{ Path = 'x.tmp' }
    'save file'          = @{ Path = 'slot.sav' }
    'user profile data'  = @{ Path = 'achievements\584108A4.toml' }
    'missing license'    = @{ Path = 'licenses\ReXGlue-LICENSE.txt'; Delete = $true }
    'missing readme'     = @{ Path = 'README.txt'; Delete = $true }
    'missing updater'    = @{ Path = 'trg-updater.exe'; Delete = $true }
    'updater workspace'  = @{ Path = 'trg-update-1234\job.txt' }
    'updater log'        = @{ Path = 'trg-updater.log' }
    'old runtime'        = @{ Path = 'rexruntime.dll' }
    'old GPU plugin'     = @{ Path = 'rexgpu-xenos.dll' }
    'debug module'       = @{ Path = 'rexkerneld.dll' }
    'RelWithDebInfo module' = @{ Path = 'rexkernelrd.dll' }
    'tracy client'       = @{ Path = 'TracyClient.dll' }
    'save data'          = @{ Path = 'savegames.dat' }
    'user profile path'  = @{ Path = 'rexkernel.dll'; Bytes = [Text.Encoding]::ASCII.GetBytes('x C:\Users\someone\source\a.cpp') }
    'user path 16'       = @{ Path = 'rexgpu-xenos-d3d12.dll'; Bytes = [Text.Encoding]::Unicode.GetBytes('x D:\Users\someone\a.cpp') }
    'repos path'         = @{ Path = 'ssf2t_hd_remix.exe'; Bytes = [Text.Encoding]::ASCII.GetBytes('x:/VisualStudio/repos/y/a.cpp') }
    'xex magic'          = @{ Path = 'rexkernel.dll'; Bytes = [Text.Encoding]::ASCII.GetBytes('XEX2....') }
    'package magic'      = @{ Path = 'rexkernel.dll'; Bytes = [Text.Encoding]::ASCII.GetBytes('LIVE....') }
    'debug marker'       = @{ Path = 'ssf2t_hd_remix.toml'; Bytes = [Text.Encoding]::ASCII.GetBytes('DEBUG_SAULO: x') }
    'repository path'    = @{ Path = 'rexkernel.dll'; Bytes = [Text.Encoding]::ASCII.GetBytes("path $Root x") }
    'repository path 16' = @{ Path = 'rexgpu-xenos-d3d12.dll'; Bytes = [Text.Encoding]::Unicode.GetBytes("path $Root x") }
    'missing character package' = @{ Path = $FirstPackage; Delete = $true }
    'stale character package'   = @{ Path = $FirstPackage; Bytes = [Text.Encoding]::ASCII.GetBytes('placeholder packagf') }
    'unknown character package' = @{ Path = 'assets\characters\other.bin' }
    'character notes'           = @{ Path = 'assets\characters\notes.txt' }
    'nested character folder'   = @{ Path = 'assets\characters\extra\ultra_portraits.bin' }
    'package outside its folder' = @{ Path = "assets\launcher\$($Packages[0].File)" }
    'package at the top'        = @{ Path = $Packages[0].File }
    'character game file'       = @{ Path = 'assets\characters\default.xex' }
    'character archive'         = @{ Path = 'assets\characters\flog_x360.fpg' }
    'character package magic'   = @{ Path = 'assets\characters\evil_ryu_audio.bin'; Bytes = [Text.Encoding]::ASCII.GetBytes('LIVE....') }
    'character debug marker'    = @{ Path = 'assets\characters\evil_ryu_audio.bin'; Bytes = [Text.Encoding]::ASCII.GetBytes('DEBUG_SAULO') }
    'analysis folder'           = @{ Path = 'analysis\default.image.bin' }
    'build output'              = @{ Path = 'out\codegen\a.bin' }
    'imports in the package'    = @{ Path = 'rexkernel.dll'; Accept = $true; Bytes = New-PeBytes 'KERNEL32.dll', 'api-ms-win-crt-runtime-l1-1-0.dll', 'rexbase.dll' }
    'delayed imports in the package' = @{ Path = 'rexkernel.dll'; Accept = $true; Bytes = New-PeBytes 'rexbase.dll' -Delayed }
    'import left out'           = @{ Path = 'rexkernel.dll'; Bytes = New-PeBytes 'rexbase.dll', 'ssf2t-absent-library.dll' }
    'delayed import left out'   = @{ Path = 'ssf2t_hd_remix.exe'; Bytes = New-PeBytes 'ssf2t-absent-library.dll' -Delayed }
    'program without ASLR'      = @{ Path = 'rexkernel.dll'; Bytes = New-PeBytes 'rexbase.dll' -Protection 0x100 }
    'program without DEP'       = @{ Path = 'trg-updater.exe'; Bytes = New-PeBytes 'KERNEL32.dll' -Protection 0x40 }
    'writable code'             = @{ Path = 'rexkernel.dll'; Bytes = New-PeBytes 'rexbase.dll' -SectionFlags 0xE0000020L }
    'access token'              = @{ Path = 'ssf2t_hd_remix.toml'; Bytes = [Text.Encoding]::ASCII.GetBytes('x = "ghp_' + 'a' * 36 + '"') }
    'private key'               = @{ Path = 'rexkernel.dll'; Bytes = [Text.Encoding]::ASCII.GetBytes('x -----BEGIN RSA ' + 'PRIVATE KEY----- x') }
    'broken program file'       = @{ Path = 'rexkernel.dll'; Bytes = (New-PeBytes 'rexbase.dll')[0..0x20F] }
}
foreach ($dll in $RuntimeDlls) { $Cases["missing $dll"] = @{ Path = $dll; Delete = $true } }
$failures = 0
if ($RuntimeDlls.Count -lt 19 -or $RuntimeDlls -contains 'rexruntime.dll') { Write-Host "  FAIL the Release module list: $($RuntimeDlls -join ', ')"; $failures++ }
try {
    New-Item -ItemType Directory -Force $StageRoot | Out-Null
    Set-Content -LiteralPath $FixtureTable -Value @($Packages | ForEach-Object {
        "    {`"$($_.File)`", $($Placeholder.Length), `"$PlaceholderHash`", PackageOwner::$($_.Owner), PackageNeed::$($_.Need)},"
    })
    foreach ($case in $Cases.Keys) {
        $stage = Join-Path $StageRoot ($case -replace '\W', '_')
        New-Item -ItemType Directory -Force $stage | Out-Null
        foreach ($leaf in @('ssf2t_hd_remix.exe', 'trg-updater.exe', 'ssf2t_hd_remix.toml', 'README.txt', 'LICENSE') + $RuntimeDlls) {
            Set-Content -LiteralPath (Join-Path $stage $leaf) -Value 'placeholder'
        }
        New-Item -ItemType Directory -Force (Join-Path $stage 'assets\launcher') | Out-Null
        Set-Content -LiteralPath (Join-Path $stage 'assets\launcher\header-art.png') -Value 'placeholder'
        Set-Content -LiteralPath (Join-Path $stage 'assets\launcher\sponsor-heart.png') -Value 'placeholder'
        New-Item -ItemType Directory -Force (Join-Path $stage 'licenses') | Out-Null
        foreach ($leaf in 'ReXGlue-LICENSE.txt', 'THIRD-PARTY-LICENSES.txt') {
            Set-Content -LiteralPath (Join-Path $stage "licenses\$leaf") -Value 'placeholder'
        }
        New-Item -ItemType Directory -Force (Join-Path $stage 'assets\characters') | Out-Null
        foreach ($package in $Packages) { [IO.File]::WriteAllBytes((Join-Path $stage "assets\characters\$($package.File)"), $Placeholder) }
        $extra = $Cases[$case]
        if ($extra) {
            $target = Join-Path $stage $extra.Path
            if ($extra.Delete) {
                Remove-Item -LiteralPath $target
            } elseif ($extra.Path.EndsWith('\')) {
                New-Item -ItemType Directory -Force $target | Out-Null
            } else {
                New-Item -ItemType Directory -Force (Split-Path $target) | Out-Null
                if ($extra.Bytes) { [IO.File]::WriteAllBytes($target, $extra.Bytes) } else { Set-Content -LiteralPath $target -Value 'placeholder' }
            }
        }
        $global:LASTEXITCODE = 0
        & $ReleaseCheck -Folder $stage -PackageTable $FixtureTable *> $null
        $accepted = $LASTEXITCODE -eq 0
        if ($accepted -ne ($null -eq $extra -or [bool]$extra.Accept)) {
            Write-Host "  FAIL $case"
            $failures++
        }
    }
} finally {
    Remove-Item -LiteralPath $StageRoot -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Host "$($Cases.Count) release check cases, $failures failures"
if ($failures) { throw 'Release check tests failed' }
$global:LASTEXITCODE = 0
