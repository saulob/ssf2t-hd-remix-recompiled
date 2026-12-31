<#
.SYNOPSIS
  Checks that package-publish.ps1 never loses the earlier package and that package-verify.ps1 refuses records and documents
  of another package, over files made here. Nothing is built, started or published. With -Defect, exactly the cases it breaks must fail.
#>
param([string]$Defect)
$ErrorActionPreference = 'Stop'
$Work = Join-Path ([IO.Path]::GetTempPath()) ('ssf2t_package_integrity_' + [Guid]::NewGuid().ToString('N'))
$Defects = @{
    failure_not_undone = @{ File = 'package-publish.ps1'; From = "Restore-Package `$Hold`n        throw"; To = 'throw'; Breaks = @('a publication that fails halfway') }
    cut_short_forgotten = @{ File = 'package-publish.ps1'; From = "Restore-Package `$Hold`n    if"; To = 'if'; Breaks = @('a publication after one that was cut short') }
    damaged_copy_published = @{ File = 'package-publish.ps1'; From = '$lines[0] -cne $lines[1]'; To = '$false'; Breaks = @('a damaged copy') }
    old_hash_in_documents = @{ File = 'package-verify.ps1'; From = '$current.Hash -cnotcontains $hash'; To = '$false'; Breaks = @('a download table with an earlier package') }
    other_manifest = @{ File = 'package-verify.ps1'; From = '-cne "sha256 $hash")'; To = '-ceq "")'; Breaks = @('the manifest of an earlier package') }
    second_package_unseen = @{ File = 'package-verify.ps1'; From = "'*.zip', '*.AppImage'"; To = "'*.none'"; Breaks = @('a package in dist\rebuild') }
}

$failed = New-Object System.Collections.Generic.List[string]
$script:cases = 0
function Test-Case([string]$Name, [string]$Expected, [scriptblock]$Run) {
    $script:cases++
    try { $said = @(& $Run) -join '; ' } catch { $said = "error: $_" }
    $ok = if ($Expected) { $said.Contains($Expected) } else { -not $said }
    Write-Host "  $(if ($ok) { 'ok' } else { 'FAIL' }): $Name$(if (-not $ok) { " - expected '$Expected', got '$said'" })"
    if (-not $ok) { $failed.Add($Name) }
}

$Names = 'p.zip', 'p.sha256', 'p.manifest', 'p-symbols'
$Files = 'p.zip', 'p.sha256', 'p.manifest', 'p-symbols\p.pdb'
function New-Package([string]$Folder, [string]$Text) {
    New-Item -ItemType Directory -Force (Join-Path $Folder 'p-symbols') | Out-Null
    foreach ($file in $Files) { [IO.File]::WriteAllText((Join-Path $Folder $file), "$Text $file") }
}
function Test-Holds([string]$Folder, [string]$Text) {
    foreach ($file in $Files) {
        $path = Join-Path $Folder $file
        if (-not (Test-Path -LiteralPath $path) -or [IO.File]::ReadAllText($path) -cne "$Text $file") { "$file is not the $Text one" }
    }
}
function New-Publication([string]$Name) {
    $script:Made, $script:Dist, $script:Hold = 'made', 'dist', 'hold' | ForEach-Object { Join-Path $Work "$Name\$_" }
    New-Package $Made 'new'
    New-Package $Dist 'old'
}
# Says what is wrong when the publication is not refused or the earlier package is not whole.
function Test-RefusedAndKept {
    try { Publish-Package $Made $Dist $Hold $Names; 'it was published' } catch { }
    Test-Holds $Dist 'old'
}

$Zip = 'SSF2THDRemix-v9.9.9-windows-x64'
$Image = 'SSF2THDRemix-v9.9.9-x86_64'
$Earlier = 'e' * 64
function New-Release([string]$Name) {
    $script:Dist = Join-Path $Work "$Name\dist"
    New-Item -ItemType Directory -Force $Dist | Out-Null
    $hash = @{}
    foreach ($file in "$Zip.zip", "$Image.AppImage") {
        $path = Join-Path $Dist $file
        [IO.File]::WriteAllText($path, $file)
        $hash[$file] = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
        [IO.File]::WriteAllText([IO.Path]::ChangeExtension($path, '.sha256'), "$($hash[$file])  $file`n")
        [IO.File]::WriteAllText([IO.Path]::ChangeExtension($path, '.manifest'), "package $file`nsha256 $($hash[$file])`nsource c`ncomponents`n")
    }
    $script:Notes = Join-Path $Work "$Name\notes.md"
    $script:Table = Join-Path $Dist 'README-VirusTotal-v9.9.9.md'
    [IO.File]::WriteAllText($Notes, "| $Zip.zip | $($hash["$Zip.zip"]) |`n| $Image.AppImage | $($hash["$Image.AppImage"]) |`n")
    [IO.File]::WriteAllText($Table, "Windows $($hash["$Zip.zip"]) https://www.virustotal.com/gui/file/$($hash["$Zip.zip"])`nLinux $($hash["$Image.AppImage"])`n")
    [IO.File]::WriteAllText((Join-Path $Dist 'microsoft-analysis-request-v9.9.9.md'), "$Image.AppImage $($hash["$Image.AppImage"]), before it $Earlier`n")
}
$Records = { Test-ReleaseRecords $Dist $Notes '9.9.9' }

try {
    New-Item -ItemType Directory -Force $Work | Out-Null
    $change = $null
    if ($Defect) {
        $change = $Defects[$Defect]
        if (-not $change) { throw "Unknown defect $Defect" }
    }
    foreach ($leaf in 'package-verify.ps1', 'package-publish.ps1') {
        $text = [IO.File]::ReadAllText((Join-Path $PSScriptRoot $leaf)).Replace("`r`n", "`n")
        if ($change -and $change.File -eq $leaf) {
            if ($text.Split($change.From).Count -ne 2) { throw "The defect $Defect does not apply" }
            $text = $text.Replace($change.From, $change.To)
        }
        $library = Join-Path $Work $leaf
        [IO.File]::WriteAllText($library, $text)
        . $library
    }

    New-Publication 'good'
    Test-Case 'a package takes the place of the earlier one' '' {
        [IO.File]::WriteAllText((Join-Path $Dist 'other.zip'), 'other')
        Publish-Package $Made $Dist $Hold $Names
        Test-Holds $Dist 'new'
        if (Test-Path -LiteralPath $Hold) { 'files were left behind' }
        if (-not (Test-Path -LiteralPath (Join-Path $Dist 'other.zip'))) { 'another version is gone' }
    }
    New-Publication 'first'
    Test-Case 'the first package' '' { Remove-Item -LiteralPath $Dist -Recurse; Publish-Package $Made $Dist $Hold $Names; Test-Holds $Dist 'new' }
    New-Publication 'missing'
    Test-Case 'an incomplete package' '' { Remove-Item -LiteralPath (Join-Path $Made 'p.manifest'); Test-RefusedAndKept }
    New-Publication 'damaged'
    Test-Case 'a damaged copy' '' {
        function Copy-Item([string]$LiteralPath, [Parameter(Position = 0)][string]$Destination, [switch]$Recurse) {
            Microsoft.PowerShell.Management\Copy-Item -LiteralPath $LiteralPath $Destination -Recurse:$Recurse
            if ($LiteralPath -like '*.zip') { [IO.File]::WriteAllText((Join-Path $Destination 'p.zip'), 'damaged') }
        }
        Test-RefusedAndKept
    }
    New-Publication 'halfway'
    Test-Case 'a publication that fails halfway' '' {
        $held = [IO.File]::Open((Join-Path $Dist 'p.manifest'), 'Open', 'Read', 'None')
        try { Publish-Package $Made $Dist $Hold $Names; 'it was published' } catch { } finally { $held.Dispose() }
        Test-Holds $Dist 'old'
    }
    New-Publication 'cut'
    Test-Case 'a publication after one that was cut short' '' {
        $old = Join-Path $Hold 'old'
        New-Item -ItemType Directory -Force $old | Out-Null
        [IO.File]::WriteAllText((Join-Path $Hold 'to'), $Dist)
        Move-Item -LiteralPath (Join-Path $Dist 'p.zip') $old
        [IO.File]::WriteAllText((Join-Path $Dist 'p.zip'), 'new p.zip')
        Remove-Item -LiteralPath (Join-Path $Made 'p.manifest')
        Test-RefusedAndKept
    }

    New-Release 'records'
    Test-Case 'the records of the current packages' '' $Records
    New-Release 'table'
    [IO.File]::AppendAllText($Table, "https://www.virustotal.com/gui/file/$Earlier`n")
    Test-Case 'a download table with an earlier package' "names a file that is not a current package: $Earlier" $Records
    New-Release 'notes'
    [IO.File]::WriteAllText($Notes, "| $Zip.zip | |`n")
    Test-Case 'release notes without the hash of a package' "does not name the SHA-256 of $Zip.zip" $Records
    New-Release 'manifest'
    [IO.File]::WriteAllText((Join-Path $Dist "$Image.manifest"), "package $Image.AppImage`nsha256 $Earlier`n")
    Test-Case 'the manifest of an earlier package' 'is the manifest of another package' $Records
    New-Release 'sum'
    [IO.File]::WriteAllText((Join-Path $Dist "$Zip.sha256"), "$Earlier  $Zip.zip`n")
    Test-Case 'the .sha256 of an earlier package' 'does not match' $Records
    New-Release 'rebuild'
    New-Item -ItemType Directory (Join-Path $Dist 'rebuild') | Out-Null
    [IO.File]::WriteAllText((Join-Path $Dist "rebuild\$Image.AppImage"), 'x')
    Test-Case 'a package in dist\rebuild' 'a package outside the release folder' $Records
    New-Release 'absent'
    Remove-Item -LiteralPath (Join-Path $Dist "$Image.AppImage")
    Test-Case 'a missing package' 'missing' $Records
} finally {
    if (Test-Path -LiteralPath $Work) { Remove-Item -LiteralPath $Work -Recurse -Force -ErrorAction SilentlyContinue }
}

if ($Defect) {
    if (Compare-Object @($failed | Sort-Object) @($Defects[$Defect].Breaks | Sort-Object)) {
        throw "The defect was not detected exactly; it must break: $($Defects[$Defect].Breaks -join ', ')"
    }
    Write-Host 'the defect is detected'
} else {
    Write-Host "$script:cases cases, $($failed.Count) failures"
    if ($failed.Count) { throw 'Package integrity tests failed' }
}
$global:LASTEXITCODE = 0
