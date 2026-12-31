<#
.SYNOPSIS
  Checks that package-verify.ps1 accepts the package and the sources of a commit and refuses altered ones, over a scratch
  repository and files made here. Nothing is built, started or published. With -Defect, exactly the cases it breaks must fail.
#>
param([string]$Defect)
$ErrorActionPreference = 'Stop'
$Work = Join-Path ([IO.Path]::GetTempPath()) ('ssf2t_package_security_' + [Guid]::NewGuid().ToString('N'))
$Defects = @{
    sum_unchecked = @{ From = '-cne "$hash  $(Split-Path $Package -Leaf)"'; To = '-ceq ""'; Breaks = @('a hash of another file') }
    manifest_unchecked = @{ From = '"differs from the manifest: $($difference.InputObject.Substring(65))"'; To = ''
        Breaks = @('an altered file', 'an added file', 'a removed file') }
    line_endings_are_changes = @{ From = "'core.autocrlf=true'"; To = "'core.autocrlf=false'"; Breaks = @('a Windows checkout of the commit', 'changed release notes', 'an ignored file') }
    added_source_unseen = @{ From = '$changed + $added'; To = '$changed'; Breaks = @('a source that is not in the commit') }
    change_unseen = @{ From = '$changed + $added'; To = '$added'; Breaks = @('a changed source', 'a missing source', 'a changed source that was committed later') }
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

function Invoke-FixtureGit {
    git -C $Repository -c user.name=test -c user.email=test@example.invalid -c commit.gpgsign=false -c core.autocrlf=true -c core.safecrlf=false @args
    if ($LASTEXITCODE) { throw "git $args failed" }
}

try {
    New-Item -ItemType Directory -Force $Work | Out-Null
    $library = Join-Path $PSScriptRoot 'package-verify.ps1'
    if ($Defect) {
        $change = $Defects[$Defect]
        if (-not $change) { throw "Unknown defect $Defect" }
        $text = [IO.File]::ReadAllText($library)
        if ($text.Split($change.From).Count -ne 2) { throw "The defect $Defect does not apply" }
        $library = Join-Path $Work 'package-verify.ps1'
        [IO.File]::WriteAllText($library, $text.Replace($change.From, $change.To))
    }
    . $library

    $folder = Join-Path $Work 'package'
    New-Item -ItemType Directory -Force (Join-Path $folder 'licenses') | Out-Null
    [IO.File]::WriteAllText((Join-Path $folder 'program.exe'), 'program')
    [IO.File]::WriteAllText((Join-Path $folder 'licenses\LICENSE'), 'license')
    $zip = Join-Path $Work 'package.zip'
    [IO.File]::WriteAllText($zip, 'the package')
    $sums = Join-Path $Work 'package.sha256'
    Test-Case 'a missing hash' 'missing' { Test-PackageSum $zip }
    [IO.File]::WriteAllText($sums, "$((Get-FileHash $zip).Hash.ToLowerInvariant())  package.zip`n")
    Test-Case 'the hash of the package' '' { Test-PackageSum $zip }
    [IO.File]::WriteAllText($sums, "$('0' * 64)  package.zip`n")
    Test-Case 'a hash of another file' 'does not match' { Test-PackageSum $zip }

    $manifest = Join-Path $Work 'package.manifest'
    Write-PackageManifest $manifest $zip $folder 'commit'
    Test-Case 'the manifest of the package' '' { Test-PackageManifest $manifest $zip $folder }
    [IO.File]::WriteAllText((Join-Path $folder 'program.exe'), 'Program')
    Test-Case 'an altered file' 'differs from the manifest: program.exe' { Test-PackageManifest $manifest $zip $folder }
    [IO.File]::WriteAllText((Join-Path $folder 'program.exe'), 'program')
    [IO.File]::WriteAllText((Join-Path $folder 'added.dll'), 'x')
    Test-Case 'an added file' 'differs from the manifest: added.dll' { Test-PackageManifest $manifest $zip $folder }
    Remove-Item (Join-Path $folder 'added.dll'), (Join-Path $folder 'licenses\LICENSE')
    Test-Case 'a removed file' 'differs from the manifest: licenses/LICENSE' { Test-PackageManifest $manifest $zip $folder }
    [IO.File]::WriteAllText($zip, 'another package')
    Test-Case 'the manifest of another package' 'manifest of another package' { Test-PackageManifest $manifest $zip $folder }

    $Repository = Join-Path $Work 'repository'
    New-Item -ItemType Directory -Force (Join-Path $Repository 'src'), (Join-Path $Repository 'docs') | Out-Null
    git init -q $Repository
    if ($LASTEXITCODE) { throw 'git init failed' }
    $source = Join-Path $Repository 'src\a.cpp'
    $lf = "int a;`nint b;`n"
    [IO.File]::WriteAllText($source, $lf)
    [IO.File]::WriteAllText((Join-Path $Repository '.gitignore'), "/src/ignored.bin`n")
    [IO.File]::WriteAllText((Join-Path $Repository 'docs\notes.md'), "notes`n")
    Invoke-FixtureGit add .
    Invoke-FixtureGit commit -qm test
    $first = Get-PackageCommit $Repository
    $check = { Assert-PackageSource $Repository $first }
    $PackageSources = @('src')
    Test-Case 'the files of the commit' '' $check
    [IO.File]::WriteAllText($source, $lf.Replace("`n", "`r`n"))
    Test-Case 'a Windows checkout of the commit' '' $check
    [IO.File]::WriteAllText((Join-Path $Repository 'docs\notes.md'), "more`n")
    Test-Case 'changed release notes' '' $check
    [IO.File]::WriteAllText((Join-Path $Repository 'src\ignored.bin'), 'x')
    Test-Case 'an ignored file' '' $check
    [IO.File]::WriteAllText($source, $lf)
    $added = Join-Path $Repository 'src\added.cpp'
    [IO.File]::WriteAllText($added, 'x')
    Test-Case 'a source that is not in the commit' 'src/added.cpp' $check
    Remove-Item $added
    [IO.File]::WriteAllText($source, "int c;`n")
    Test-Case 'a changed source' 'src/a.cpp' $check
    Invoke-FixtureGit commit -qam later
    Test-Case 'a changed source that was committed later' 'src/a.cpp' $check
    Remove-Item $source
    Test-Case 'a missing source' 'src/a.cpp' $check
    Test-Case 'an unknown commit' 'Unknown commit' { Get-PackageCommit $Repository 'no-such-commit' }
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
    if ($failed.Count) { throw 'Package security tests failed' }
}
$global:LASTEXITCODE = 0
