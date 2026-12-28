# A small XEX with the functions a text file lists, for checks of the ReXGlue code generator without a game file.

function Set-FixtureBytes([byte[]]$Image, [int]$At, [uint32]$Value, [int]$Size, [switch]$BigEndian) {
    $bytes = [BitConverter]::GetBytes($Value)[0..($Size - 1)]
    if ($BigEndian) { [Array]::Reverse($bytes) }
    [Array]::Copy([byte[]]$bytes, 0, $Image, $At, $Size)
}

# Lines of $CodeFile: the address of a function, its PowerPC words and a comment after ';'.
function Read-FixtureFunctions([string]$CodeFile) {
    foreach ($line in [IO.File]::ReadAllLines($CodeFile)) {
        if ($line -notmatch '^([0-9A-F]{8}) ([0-9A-F ]+?) *;') { continue }
        @{ Address = [Convert]::ToUInt32($Matches[1], 16); Words = @($Matches[2] -split ' ' | ForEach-Object { [Convert]::ToUInt32($_, 16) }) }
    }
}

# The program: .text at 0x1000 and .pdata, which says where each function starts and how long it is, at 0x2000.
function New-FixtureProgram($Functions, [uint32]$Base) {
    $image = New-Object byte[] 0x10000
    $little = @(
        @(0x00, 0x5A4D, 2), @(0x02, 0x90, 2), @(0x3C, 0x80, 4), @(0x80, 0x4550, 4), @(0x84, 0x1F2, 2), @(0x86, 2, 2), @(0x94, 224, 2), @(0x96, 0x100, 2),
        @(0x98, 0x10B, 2), @(0xB4, $Base, 4), @(0xD4, 0x1000, 4), @(0xDC, 14, 2), @(0x110, 0x2000, 4), @(0x114, ($Functions.Count * 8), 4))
    foreach ($field in $little) { Set-FixtureBytes $image $field[0] $field[1] $field[2] }
    $sections = @(@('.text', 0x1000, 0x200, 0x20000000), @('.pdata', 0x2000, 0x100, 0))
    for ($i = 0; $i -lt $sections.Count; $i++) {
        $name, $address, $size, $flags = $sections[$i]
        $at = 0x178 + 40 * $i
        [Text.Encoding]::ASCII.GetBytes($name).CopyTo($image, $at)
        Set-FixtureBytes $image ($at + 8) $size 4
        Set-FixtureBytes $image ($at + 12) $address 4
        Set-FixtureBytes $image ($at + 36) $flags 4
    }
    $entry = 0x2000
    foreach ($function in $Functions) {
        Set-FixtureBytes $image $entry $function.Address 4 -BigEndian
        Set-FixtureBytes $image ($entry + 4) (($function.Words.Count -shl 8) -bor 0x40000000) 4 -BigEndian
        $entry += 8
        $at = [int]($function.Address - $Base)
        foreach ($word in $function.Words) { Set-FixtureBytes $image $at $word 4 -BigEndian; $at += 4 }
    }
    return , $image
}

function Write-CodegenFixture([string]$CodeFile, [string]$Path) {
    $base = [Convert]::ToUInt32('82000000', 16)
    $program = New-FixtureProgram @(Read-FixtureFunctions $CodeFile) $base
    $security = 0x50
    $header = New-Object byte[] ($security + 0x19C)
    [Text.Encoding]::ASCII.GetBytes('XEX2').CopyTo($header, 0)
    # The three optional headers: file format (neither packed nor encrypted), entry point, execution info with a title id.
    $fields = @(
        @(0x04, 1), @(0x08, $header.Length), @(0x10, $security), @(0x14, 3),
        @(0x18, 0x3FF), @(0x1C, 0x30), @(0x20, 0x10100), @(0x24, ($base + 0x1000)), @(0x28, 0x40006), @(0x2C, 0x38),
        @(0x30, 8), @(0x44, 0x4D5307E6),
        @(($security + 0x04), 0x10000), @(($security + 0x110), $base), @(($security + 0x180), 1), @(($security + 0x184), 0x11))
    foreach ($field in $fields) { Set-FixtureBytes $header $field[0] $field[1] 4 -BigEndian }
    [IO.File]::WriteAllBytes($Path, [byte[]]($header + $program))
}
