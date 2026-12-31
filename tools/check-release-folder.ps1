<#
.SYNOPSIS
  Checks a staged release folder: only the files the program needs, no game files, packages, player data, logs,
  debug output or developer paths. Reads the folder only; exits 1 and lists the problems when it is not clean.

.EXAMPLE
  .\tools\check-release-folder.ps1 dist\SSF2THDRemix-v0.3.0-windows-x64
#>
param(
    [Parameter(Mandatory)][string]$Folder,
    [string]$PackageTable  # default: src\character\character_packages.h
)
$ErrorActionPreference = 'Stop'

$Root = Split-Path $PSScriptRoot -Parent
. (Join-Path $PSScriptRoot 'character-packages.ps1')
. (Join-Path $PSScriptRoot 'rexruntime-patch.ps1')
if (-not $PackageTable) { $PackageTable = Join-Path $Root 'src\character\character_packages.h' }
$CharacterPackages = Get-CharacterPackages $PackageTable
$CharacterFolder = 'assets\characters'
$RuntimeDlls = @(Get-RuntimeDllNames (Get-RuntimeLayout 'Release'))
$RequiredFiles = @('ssf2t_hd_remix.exe', 'trg-updater.exe', 'ssf2t_hd_remix.toml', 'README.txt', 'LICENSE') + $RuntimeDlls
$LicenseFiles = @('ReXGlue-LICENSE.txt', 'THIRD-PARTY-LICENSES.txt')
$AssetFiles = @('assets\launcher\header-art.png', 'assets\launcher\sponsor-heart.png')
# Names that mean game data, a package, saves, settings, caches or logs.
$ForbiddenNames = @('default.xex', 'default.xexp', 'game', 'game-install-temp', 'game-install-backup', 'user_data', 'user_data.migrating',
    'content', 'cache', 'logs', 'settings.toml', 'settings.toml.bak', 'flog_x360.fpg', '584108A4', 'renderdoc', 'renderdoc.dll',
    'vulkan-1.dll', '$SystemUpdate')
$ForbiddenPatterns = @('*.xex', '*.xexp', '*.iso', '*.fpg', '*.log', '*.dmp', '*.pdb', '*.debug', '*.xsh', '*.xpso', '*.bak', '*.tmp', '*.sav',
    '*.invalid', 'VkLayer_*', 'renderdoc*', 'TracyClient*', '*.pyc', '*.obj', '*.lib', '*.ilk', '*.orig', '*.rej', '*.rdc', 'Thumbs.db',
    'desktop.ini', '.git*', '*~', 'settings.toml.*')
$PackageMagic = @('LIVE', 'PIRS', 'CON ', 'XEX2')
$Markers = @('DEBUG_SAULO')

# The same as SECRET_PATTERN in tools/linux-policy.sh.
$SecretRegex = [regex]::new('(ghp_|gho_)[A-Za-z0-9]{30,}|github_pat_[A-Za-z0-9_]{30,}|AKIA[0-9A-Z]{16}|xox[baprs]-[A-Za-z0-9-]{10,}|-----BEGIN [A-Z ]*PRIVATE KEY-----|ADMIN_TOKEN|CLOUDFLARE_API_TOKEN|CF_API_TOKEN')

$Latin1 = [Text.Encoding]::GetEncoding(28591)
function Get-Needles([string[]]$Text) {
    foreach ($item in $Text) {
        $item
        $Latin1.GetString([Text.Encoding]::Unicode.GetBytes($item))
    }
}
# The repository and profile folders in either slash style, as text or UTF-16.
$LocalPaths = @(Get-Needles @($Root, $Root.Replace('\', '/'), $env:USERPROFILE, $env:USERPROFILE.Replace('\', '/')) | Where-Object { $_ })
$MarkerNeedles = @(Get-Needles $Markers)
# Any user profile folder or Visual Studio repository folder; matched against the file text with the NUL bytes
# removed, so UTF-16 text is found too.
$LocalPathRegexes = @(
    '[A-Za-z]:[\\/]Users[\\/][^\\/\x00-\x1f"<>|*?]+',
    '[\\/]VisualStudio[\\/]repos[\\/]',
    '[A-Za-z]:[\\/]msys64'
) | ForEach-Object { [regex]::new($_, 'IgnoreCase') }

# The DLL names in the import and delay import tables of a PE file; nothing for anything else.
function Get-PeImports([byte[]]$Bytes) {
    if ($Bytes.Length -lt 0x40 -or $Bytes[0] -ne 0x4D -or $Bytes[1] -ne 0x5A) { return }
    $pe = [BitConverter]::ToInt32($Bytes, 0x3C)
    if ($pe -lt 0 -or $pe + 24 -gt $Bytes.Length -or [BitConverter]::ToUInt32($Bytes, $pe) -ne 0x4550) { return }
    $sections = [BitConverter]::ToUInt16($Bytes, $pe + 6)
    $optional = $pe + 24
    $directories = $optional + $(if ([BitConverter]::ToUInt16($Bytes, $optional) -eq 0x20B) { 112 } else { 96 })
    $table = $optional + [BitConverter]::ToUInt16($Bytes, $pe + 20)
    $offsetOf = {
        param([uint32]$Rva)
        for ($i = 0; $i -lt $sections; $i++) {
            $header = $table + 40 * $i
            $start = [BitConverter]::ToUInt32($Bytes, $header + 12)
            $size = [Math]::Max([BitConverter]::ToUInt32($Bytes, $header + 8), [BitConverter]::ToUInt32($Bytes, $header + 16))
            if ($Rva -ge $start -and $Rva -lt $start + $size) { return [int]($Rva - $start + [BitConverter]::ToUInt32($Bytes, $header + 20)) }
        }
        throw 'a PE import table points outside every section'
    }
    # Directory index, size of one descriptor, offset of the name in it.
    foreach ($kind in @(@(1, 20, 12), @(13, 32, 4))) {
        $index, $stride, $nameAt = $kind
        if ($index -ge [BitConverter]::ToUInt32($Bytes, $directories - 4)) { continue }
        $rva = [BitConverter]::ToUInt32($Bytes, $directories + 8 * $index)
        if (-not $rva) { continue }
        for ($at = & $offsetOf $rva; ; $at += $stride) {
            $name = [BitConverter]::ToUInt32($Bytes, $at + $nameAt)
            if (-not $name) { break }
            $start = & $offsetOf $name
            [Text.Encoding]::ASCII.GetString($Bytes, $start, [Array]::IndexOf($Bytes, [byte]0, $start) - $start)
        }
    }
}

# ASLR and DEP on, and no section both writable and executable.
function Test-PeProtection([byte[]]$Bytes) {
    if ($Bytes.Length -lt 0x40 -or $Bytes[0] -ne 0x4D -or $Bytes[1] -ne 0x5A) { return }
    $optional = [BitConverter]::ToInt32($Bytes, 0x3C) + 24
    $flags = [BitConverter]::ToUInt16($Bytes, $optional + 70)
    if (($flags -band 0x140) -ne 0x140) { 'program file without ASLR or DEP' }
    $table = $optional + [BitConverter]::ToUInt16($Bytes, $optional - 4)
    for ($i = 0; $i -lt [BitConverter]::ToUInt16($Bytes, $optional - 18); $i++) {
        $section = [BitConverter]::ToUInt32($Bytes, $table + 40 * $i + 36)
        if (($section -band 0x20000000) -and ($section -band 2147483648L)) { 'writable and executable section' }
    }
}

function Test-SystemLibrary([string]$Name) {
    $Name -like 'api-ms-win-*' -or $Name -like 'ext-ms-*' -or (Test-Path -LiteralPath (Join-Path ([Environment]::SystemDirectory) $Name))
}

function Test-ReleaseFolder([string]$Dir) {
    $problems = New-Object System.Collections.Generic.List[string]
    if (-not (Test-Path -LiteralPath $Dir -PathType Container)) { throw "Not a folder: $Dir" }
    $base = (Resolve-Path -LiteralPath $Dir).Path.TrimEnd('\')
    foreach ($item in Get-ChildItem -LiteralPath $base -Recurse -Force) {
        $relative = $item.FullName.Substring($base.Length + 1)
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { $problems.Add("reparse point: $relative") }
        if ($ForbiddenNames -contains $item.Name) { $problems.Add("forbidden name: $relative") }
        foreach ($pattern in $ForbiddenPatterns) {
            if ($item.Name -like $pattern) { $problems.Add("forbidden file type: $relative") }
        }
        if (-not $item.PSIsContainer) {
            $bytes = [IO.File]::ReadAllBytes($item.FullName)
            if ($bytes.Length -ge 4 -and [Text.Encoding]::ASCII.GetString($bytes, 0, 4) -in $PackageMagic) {
                $problems.Add("Xbox 360 package or executable: $relative")
            }
            if ($item.Extension -in '.exe', '.dll') {
                try {
                    foreach ($import in @(Get-PeImports $bytes)) {
                        if (-not (Test-Path -LiteralPath (Join-Path $base $import) -PathType Leaf) -and -not (Test-SystemLibrary $import)) {
                            $problems.Add("library not in the package: $import, needed by $relative")
                        }
                    }
                    foreach ($problem in @(Test-PeProtection $bytes)) { $problems.Add("${problem}: $relative") }
                } catch { $problems.Add("unreadable program file: $relative") }
            }
            $text = $Latin1.GetString($bytes)
            foreach ($path in $LocalPaths) {
                if ($text.IndexOf($path, [StringComparison]::OrdinalIgnoreCase) -ge 0) { $problems.Add("local path in file: $relative"); break }
            }
            if ($SecretRegex.IsMatch($text)) { $problems.Add("secret or token in file: $relative") }
            $stripped = $text.Replace([string][char]0, '')
            foreach ($regex in $LocalPathRegexes) {
                if ($regex.IsMatch($stripped)) { $problems.Add("user or repository path in file: $relative"); break }
            }
            foreach ($marker in $MarkerNeedles) {
                if ($text.IndexOf($marker, [StringComparison]::Ordinal) -ge 0) { $problems.Add("debug marker in file: $relative"); break }
            }
        }
        $parts = $relative -split '\\'
        if ($parts.Count -eq 1) {
            if ($item.PSIsContainer) { if (@('licenses', 'assets') -notcontains $item.Name) { $problems.Add("unexpected folder: $relative") } }
            elseif ($RequiredFiles -notcontains $item.Name) { $problems.Add("unexpected file: $relative") }
        } elseif ($parts[0] -eq 'licenses') {
            if ($parts.Count -gt 2 -or $item.PSIsContainer -or $LicenseFiles -notcontains $item.Name) { $problems.Add("unexpected item: $relative") }
        } elseif ($parts[0] -eq 'assets') {
            if ($item.PSIsContainer) {
                if ($relative -notin 'assets\launcher', $CharacterFolder) { $problems.Add("unexpected folder: $relative") }
            } elseif ($AssetFiles -notcontains $relative -and
                ($parts.Count -ne 3 -or $parts[1] -ne 'characters' -or $CharacterPackages.File -notcontains $item.Name)) {
                $problems.Add("unexpected item: $relative")
            }
        } else {
            $problems.Add("unexpected item: $relative")
        }
    }
    foreach ($leaf in $RequiredFiles) {
        if (-not (Test-Path -LiteralPath (Join-Path $base $leaf) -PathType Leaf)) { $problems.Add("missing: $leaf") }
    }
    foreach ($leaf in $LicenseFiles) {
        if (-not (Test-Path -LiteralPath (Join-Path $base "licenses\$leaf") -PathType Leaf)) { $problems.Add("missing: licenses\$leaf") }
    }
    foreach ($asset in $AssetFiles) {
        if (-not (Test-Path -LiteralPath (Join-Path $base $asset) -PathType Leaf)) { $problems.Add("missing: $asset") }
    }
    foreach ($problem in Test-CharacterPackages (Join-Path $base $CharacterFolder) $CharacterPackages) { $problems.Add($problem) }
    return $problems
}

$problems = Test-ReleaseFolder $Folder
if ($problems.Count) {
    Write-Host ''
    Write-Host 'RELEASE CHECK FAILED' -ForegroundColor Red
    foreach ($problem in $problems) { Write-Host "  $problem" -ForegroundColor Red }
    exit 1
}
Write-Host "Release folder is clean: $Folder"
