<#
.SYNOPSIS
  What the move from ReXGlue 0.16.0 to 0.16.1 rests on: the pinned code generator translates the corrected PowerPC
  instructions, both generated game images are of the pinned generator and hold the same code as the ones of 0.16.0, and
  nothing of 0.16.0 is taken for the pinned release. Each rule is also checked with the rule gone.
  Needs the SDK archive and generated\base and generated\tu; opens no window and changes nothing in the repository.
#>
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'guest-code-digest.ps1')
. (Join-Path $PSScriptRoot 'codegen-fixture.ps1')

$Repo = Split-Path $PSScriptRoot -Parent
$Pinned = $GuestLayout.Baseline['SDK_VERSION']
$Before = '0.16.0'
$Work = Join-Path ([IO.Path]::GetTempPath()) ('ssf2t_rexglue_0161_' + [Guid]::NewGuid().ToString('N'))
$failures = 0
$checks = 0

function Assert-That([bool]$Condition, [string]$What) {
    $script:checks++
    if (-not $Condition) { $script:failures++; Write-Host "  FAIL $What" -ForegroundColor Red }
}

function Write-Text([string]$Path, [string]$Text) {
    New-Item -ItemType Directory -Force (Split-Path $Path) | Out-Null
    [IO.File]::WriteAllText($Path, $Text, (New-Object Text.UTF8Encoding $false))
}

# ---- The rules of tools\*.ps1, on files of a scratch folder -----------------------------------------------------------

function Set-FixtureSdk($Layout, [string]$Package, [string]$Header) {
    Write-Text (Join-Path $Layout.SdkDir 'lib\cmake\rexglue\rexglueConfigVersion.cmake') "set(PACKAGE_VERSION `"$Package`")`n"
    Write-Text (Join-Path $Layout.SdkDir 'lib\cmake\rexglue\rexglueConfig.cmake') "set(REXGLUE_VERSION_STRING `"$Package`")`n"
    Write-Text (Join-Path $Layout.SdkDir 'include\rex\version.h') "#define REXGLUE_VERSION_STRING `"$Header`"`n"
}

# The names of the checks that fail with the tools of the repository copy $Root.
function Get-FailedRules([string]$Root) {
    . (Join-Path $Root 'tools\guest-code-digest.ps1')
    $layout = Get-RuntimeLayout 'Release' $Root
    $failed = New-Object System.Collections.Generic.List[string]
    $refuses = {
        param([string]$What, [string]$Pattern, [scriptblock]$Do)
        $message = ''
        try { & $Do | Out-Null } catch { $message = $_.Exception.Message }
        if ($message -notmatch $Pattern) { $failed.Add($What) }
    }
    $holds = { param([string]$What, [bool]$Condition) if (-not $Condition) { $failed.Add($What) } }

    $tool = Join-Path $Root 'generator.cmd'
    $generator = { param([string]$Lines) Write-Text $tool "@echo off`r`n$Lines`r`n"; Get-CodegenToolVersion $tool }
    & $holds 'the version of the generator is read' ((& $generator "echo $Pinned") -eq $Pinned)
    & $refuses 'a generator that is not there is named' 'did not start' { Get-CodegenToolVersion (Join-Path $Root 'none.exe') }
    & $refuses 'a generator without one of its DLLs gives the cause and the code' 'DLL it needs is missing \(exit code -1073741515, 0xC0000135\)' { & $generator 'exit /b -1073741515' }
    & $refuses 'a generator that prints nothing is refused' 'it printed nothing \(exit code 0' { & $generator 'rem' }
    & $refuses 'a generator that prints something else is refused' "it printed 'usage'" { & $generator 'echo usage' }
    & $refuses 'a generator that prints its version and fails is refused' 'exit code 3' { & $generator "echo $Pinned`r`nexit /b 3" }

    $tree = Join-Path $Root 'build'
    $source = { param([string]$Version) Write-Text (Join-Path $tree 'include\rex\version.h') "#define REXGLUE_VERSION_STRING `"$Version`"`n"; Assert-SdkSourceVersion $layout $tree }
    $accepted = try { & $source $Pinned; $true } catch { $false }
    & $holds 'the source of the pinned release is accepted' $accepted
    & $refuses 'a source without its tag is refused' 'configured as 0\.16\.1\.0-dev' { & $source '0.16.1.0-dev.unknown' }
    & $refuses 'the source of 0.16.0 is refused' 'configured as 0\.16\.0' { & $source $Before }
    & $refuses 'a source that was not configured is refused' 'configured as no version' { Assert-SdkSourceVersion $layout (Join-Path $Root 'nothing') }

    Set-FixtureSdk $layout $Pinned $Pinned
    & $holds 'the pinned SDK is accepted' (-not @(Get-SdkIdentityProblems $layout).Count)
    Set-FixtureSdk $layout $Before $Before
    & $holds 'the SDK of 0.16.0 is refused' (@(Get-SdkIdentityProblems $layout) -match 'wrong ReXGlue version: .* holds 0\.16\.0').Count
    Set-FixtureSdk $layout $Pinned $Before
    & $holds 'headers of 0.16.0 beside newer modules are refused' (@(Get-SdkIdentityProblems $layout) -match 'mixed ReXGlue versions').Count
    Set-FixtureSdk $layout $Before $Pinned
    & $holds 'a package of 0.16.0 beside newer headers is refused' (@(Get-SdkIdentityProblems $layout) -match 'mixed ReXGlue versions').Count

    $code = Join-Path $Root 'code'
    $functions = [ordered]@{ '82170000' = 'one'; '82180000' = 'two' }
    $compare = {
        param([hashtable]$Change)
        $text = "#include `"x.h`"`n"
        foreach ($address in $functions.Keys) { if ($Change[$address] -ne '-') { $text += "`nDEFINE_REX_FUNC(base013_sub_$address) {`n`t$($functions[$address])$($Change[$address]);`n}`n" } }
        if ($Change['new']) { $text += "`nDEFINE_REX_FUNC(base013_sub_82190000) {`n}`n" }
        Write-Text (Join-Path $code 'x_recomp.0.cpp') $text
        $lines = @(Get-GuestDigestLines $code)
        if ($Change.Count) { return (@(Compare-GuestDigest $reference $lines) -join ', ') }
        return $lines
    }
    $reference = @{ Pages = [ordered]@{} }
    foreach ($line in & $compare @{}) { $page, $rest = $line -split ' ', 2; $reference.Pages[$page] = $rest }
    & $holds 'the same code is equal to its reference' ($reference.Pages.Count -eq 2 -and (& $compare @{ same = 1 }) -eq '')
    & $holds 'one changed function is noticed' ((& $compare @{ '82180000' = '_changed' }) -eq '8218 changed')
    & $holds 'a function that is gone is noticed' ((& $compare @{ '82180000' = '-' }) -eq '8218 is missing')
    & $holds 'a function that is new is noticed' ((& $compare @{ new = 1 }) -eq '8219 is new')
    return $failed.ToArray()
}

function New-RulesCopy([string]$Name) {
    $root = Join-Path $Work $Name
    New-Item -ItemType Directory -Force (Join-Path $root 'tools'), (Join-Path $root 'patches\rexglue-sdk') | Out-Null
    Copy-Item (Join-Path $PSScriptRoot '*.ps1'), (Join-Path $PSScriptRoot '*.cs') (Join-Path $root 'tools')
    Copy-Item (Join-Path $Repo 'patches\rexglue-sdk\baseline.env') (Join-Path $root 'patches\rexglue-sdk')
    return $root
}

# File, the text that enforces the rule, what takes its place, and the checks that must fail then.
$Defects = @(
    @{ Name = 'a generator that fails is accepted'; File = 'rexruntime-patch.ps1'; Rule = 'if ($code -eq 0 -and $version -match'; Gone = 'if ($version -match'
        Caught = @('a generator that prints its version and fails is refused') },
    @{ Name = 'the cause of a failed start is not given'; File = 'rexruntime-patch.ps1'; Rule = "'0xC0000135' { 'a DLL it needs is missing' }"; Gone = ''
        Caught = @('a generator without one of its DLLs gives the cause and the code') },
    @{ Name = 'a source of any version is accepted'; File = 'rexruntime-patch.ps1'; Rule = 'if ($stated -ne $Layout.Baseline[''SDK_VERSION'']) {'; Gone = 'if ($false) {'
        Caught = @('a source without its tag is refused', 'the source of 0.16.0 is refused', 'a source that was not configured is refused') },
    @{ Name = 'an old SDK is accepted'; File = 'rexruntime-patch.ps1'; Rule = '$distinct.Count -and $distinct[0] -ne $expected'; Gone = '$false'
        Caught = @('the SDK of 0.16.0 is refused') },
    @{ Name = 'an SDK of two versions is accepted'; File = 'rexruntime-patch.ps1'; Rule = 'if ($distinct.Count -gt 1) {'; Gone = 'if ($false) {'
        Caught = @('headers of 0.16.0 beside newer modules are refused', 'a package of 0.16.0 beside newer headers is refused') },
    @{ Name = 'changed game code is accepted'; File = 'guest-code-digest.ps1'; Rule = '{ "$page changed" }'; Gone = '{ }'
        Caught = @('one changed function is noticed') },
    @{ Name = 'missing game code is accepted'; File = 'guest-code-digest.ps1'; Rule = '{ "$page is missing" }'; Gone = '{ }'
        Caught = @('a function that is gone is noticed') },
    @{ Name = 'added game code is accepted'; File = 'guest-code-digest.ps1'; Rule = '{ "$page is new" }'; Gone = '{ }'
        Caught = @('a function that is new is noticed') })

function Test-Rules {
    $failed = @(Get-FailedRules (New-RulesCopy 'healthy'))
    Assert-That (-not $failed.Count) "the rules hold (failed: $($failed -join '; '))"
    if ($failed.Count) { return }
    foreach ($defect in $Defects) {
        $root = New-RulesCopy ('defect-' + [Array]::IndexOf($Defects, $defect))
        $file = Join-Path $root "tools\$($defect.File)"
        $text = [IO.File]::ReadAllText($file)
        $changed = $text.Replace($defect.Rule, $defect.Gone)
        if ($changed -eq $text) { Assert-That $false "$($defect.File) has the rule of the counterproof '$($defect.Name)'"; continue }
        [IO.File]::WriteAllText($file, $changed)
        $failed = @(Get-FailedRules $root)
        Assert-That (($failed -join '; ') -ceq ($defect.Caught -join '; ')) "counterproof: $($defect.Name) (failed: $($failed -join '; '))"
    }
}

# ---- The pinned generator on the corrected instructions ----------------------------------------------------------------

function Get-GeneratedFixture([string]$Tool) {
    $folder = Join-Path $Work 'generator'
    New-Item -ItemType Directory -Force $folder | Out-Null
    Write-CodegenFixture (Join-Path $Repo 'tests\data\ppc_instructions\code.txt') (Join-Path $folder 'entry.xex')
    Write-Text (Join-Path $folder 'demo.toml') "[project]`nname = `"demo`"`n[entrypoint]`nfile_path = `"entry.xex`"`nout_directory_path = `"out`"`n"
    Push-Location $folder
    try {
        $ErrorActionPreference = 'Continue'
        $output = & $Tool codegen --ignore-stamp demo.toml 2>&1 | Out-String
        $code = $LASTEXITCODE
    } finally { Pop-Location }
    $file = Join-Path $folder 'out\demo_recomp.0.cpp'
    if ($code -ne 0 -or -not (Test-Path -LiteralPath $file)) { throw "$Tool ended with $code on the fixture: $output" }
    $text = [IO.File]::ReadAllText($file).Replace("`r", '')
    return ($text -replace '^#include "demo_funcs\.0\.h"\n\n', '').TrimEnd("`n")
}

function Read-Generated([string]$Version) {
    return [IO.File]::ReadAllText((Join-Path $Repo "tests\data\ppc_instructions\generated-$Version.inc")).Replace("`r", '').TrimEnd("`n")
}

function Test-Generator {
    $tool = Initialize-CodegenTool $GuestLayout
    Assert-That ((Get-CodegenToolVersion $tool) -eq $Pinned) "the code generator states $Pinned"
    $generated = Get-GeneratedFixture $tool
    Assert-That ($generated -ceq (Read-Generated '0.16.1')) 'the generator writes the code that ssf2t_ppc_instructions_tests runs'
    Assert-That ($generated -cne (Read-Generated $Before)) 'the code of the 0.16.0 generator is told apart'
    Assert-That (-not $generated.Contains('REX_UNIMPLEMENTED')) 'no corrected instruction is left out'
    Assert-That ((Read-Generated $Before).Contains('REX_UNIMPLEMENTED')) 'the 0.16.0 generator left instructions out'
}

# ---- The two game images -----------------------------------------------------------------------------------------------

function Test-GuestImages {
    foreach ($variant in $GuestVariants) {
        $name = $variant.Name
        $reference = Read-GuestDigest (Get-GuestDigestPath $name)
        Assert-That ($reference.Sdk -eq $Before -and $reference.Pages.Count -gt 100) "${name}: the reference is of the 0.16.0 code"
        if (-not (Test-GuestCurrent $variant)) {
            Assert-That $false "generated\$name is not of ReXGlue $Pinned and the current config\guest: run tools\build.ps1 -RequireTitleUpdate"
            continue
        }
        if ($reference.Sources -ne (Get-GuestSourcesSha256 $variant)) {
            Assert-That $false "${name}: config\guest changed after the reference was taken, so the two codes cannot be compared"
            continue
        }
        $differences = @(Compare-GuestDigest $reference @(Get-GuestDigestLines (Get-GuestPaths $variant).Output))
        Assert-That (-not $differences.Count) "${name}: the recompiled game is the code of 0.16.0 ($($differences.Count) differences: $(($differences | Select-Object -First 8) -join ', '))"
        Write-Host "  ${name}: $($reference.Pages.Count) pages of game code compared with 0.16.0"
    }
}

New-Item -ItemType Directory -Force $Work | Out-Null
try {
    Test-Rules
    Test-Generator
    Test-GuestImages
} finally {
    Remove-Item -LiteralPath $Work -Recurse -Force -ErrorAction SilentlyContinue
}
if ($failures) { Write-Host "ReXGlue ${Pinned}: $failures of $checks checks failed" -ForegroundColor Red; exit 1 }
Write-Host "ReXGlue ${Pinned}: $checks checks passed, $($Defects.Count) of them counterproofs"
