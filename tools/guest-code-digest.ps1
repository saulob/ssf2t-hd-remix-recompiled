# A reference of the recompiled code of an image, taken before the SDK changes and compared after the next code generation.
# tests\data\guest_code\<image>.digest names the ReXGlue release and the config\guest sources it was taken with.
#   . .\tools\guest-code-digest.ps1; Write-GuestDigest (Get-GuestVariant 'base') <file>   takes one; nothing does it by itself

. (Join-Path $PSScriptRoot 'guest-code.ps1')

function Get-GuestDigestPath([string]$Name) { return Join-Path $GuestRoot "tests\data\guest_code\$Name.digest" }

function Get-GuestDigestLines([string]$Dir) {
    if (-not ('GuestCodeDigest' -as [type])) { Add-Type -Path (Join-Path $PSScriptRoot 'GuestCodeDigest.cs') }
    $files = [string[]]@(Get-ChildItem -LiteralPath $Dir -File -Filter '*_recomp.*.cpp' | ForEach-Object { $_.FullName })
    if (-not $files.Count) { throw "$Dir holds no recompiled code" }
    $workers = [Math]::Max(1, [Math]::Min(8, [int][Math]::Floor([Environment]::ProcessorCount / 2)))
    return [GuestCodeDigest]::Run($files, $workers)
}

# The config\guest sources of an image: other sources give other code whatever the SDK is.
function Get-GuestSourcesSha256($Variant) {
    $lines = @((Get-GuestStamp $Variant) -split "`n" | Where-Object { $_ -match '^(prefix|xex|xexp|manifest|overrides|discovered|prefix-rules)=' })
    return Get-TextSha256 ($lines -join "`n")
}

function Write-GuestDigest($Variant, [string]$Path) {
    $dir = (Get-GuestPaths $Variant).Output
    $stamp = [IO.File]::ReadAllText((Join-Path $dir $GuestStampName))
    if ($stamp -notmatch '(?m)^sdk=(\S+)') { throw "$dir has no codegen record" }
    $lines = @("sdk=$($Matches[1])", "sources=$(Get-GuestSourcesSha256 $Variant)") + @(Get-GuestDigestLines $dir)
    New-Item -ItemType Directory -Force (Split-Path $Path) | Out-Null
    [IO.File]::WriteAllText($Path, (($lines -join "`n") + "`n"), (New-Object Text.UTF8Encoding $false))
}

function Read-GuestDigest([string]$Path) {
    $digest = @{ Sdk = ''; Sources = ''; Pages = [ordered]@{} }
    foreach ($line in [IO.File]::ReadAllLines($Path)) {
        if ($line -match '^sdk=(.+)$') { $digest.Sdk = $Matches[1] }
        elseif ($line -match '^sources=(.+)$') { $digest.Sources = $Matches[1] }
        elseif ($line -match '^(\S+) (\d+ [0-9a-f]{24})$') { $digest.Pages[$Matches[1]] = $Matches[2] }
    }
    return $digest
}

# The pages of guest addresses whose functions are not those of the reference.
function Compare-GuestDigest($Reference, [string[]]$Lines) {
    $found = @{}
    foreach ($line in $Lines) { $page, $rest = $line -split ' ', 2; $found[$page] = $rest }
    foreach ($page in $Reference.Pages.Keys) {
        if (-not $found.ContainsKey($page)) { "$page is missing" }
        elseif ($found[$page] -ne $Reference.Pages[$page]) { "$page changed" }
    }
    foreach ($page in $found.Keys) { if (-not $Reference.Pages.Contains($page)) { "$page is new" } }
}
