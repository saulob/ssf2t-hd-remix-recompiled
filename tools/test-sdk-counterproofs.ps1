<#
.SYNOPSIS
  Proves that the checks of the ReXGlue rules notice each rule when it is gone. The rules, their inputs and their checks are
  copied to a scratch folder; the checks must pass there, and with one rule disabled exactly the checks of that rule must
  fail. Nothing in the repository is changed, and nothing is downloaded, built or launched.
.PARAMETER Case
  Runs one case instead of all of them.
#>
param([string]$Case = '')
$ErrorActionPreference = 'Stop'

$Root = Split-Path $PSScriptRoot -Parent
$Work = Join-Path ([IO.Path]::GetTempPath()) ('ssf2t_sdk_counterproofs_' + [Guid]::NewGuid().ToString('N'))
$Copied = 'patches\rexglue-sdk', 'config\guest', 'cmake', 'docs\rexglue-runtime-patch.md', 'packaging\licenses', 'CMakeLists.txt', 'CMakePresets.json'

# Edits holds the file, the text that enforces the rule and what takes its place. Caught names every check that must fail.
$Cases = @(
    @{ Name = 'old-sdk-accepted'; What = 'an SDK of another version'; Test = 'test-rexglue-runtime.ps1'
        Edits = @(, @('rexruntime-patch.ps1', '$distinct.Count -and $distinct[0] -ne $expected', '$false')) },
    @{ Name = 'mixed-sdk-accepted'; What = 'headers and package files of two versions'; Test = 'test-rexglue-runtime.ps1'
        Edits = @(, @('rexruntime-patch.ps1', 'if ($distinct.Count -gt 1) {', 'if ($false) {')) },
    @{ Name = 'old-runtime-accepted'; What = 'the modules of an old runtime in the SDK'; Test = 'test-rexglue-runtime.ps1'
        Edits = @(, @('rexruntime-patch.ps1', 'if ($file.Name -match $RetiredRuntimePattern) { $problems', 'if ($false) { $problems')) },
    @{ Name = 'stock-runtime-accepted'; What = 'the stock runtime where the patched one is needed'; Test = 'test-rexglue-runtime.ps1'
        Edits = @(@('rexruntime-patch.ps1', '$file.IsPatched -and $hash -eq $Layout.Baseline["SHA256_$($file.Leaf)"]', '$false'),
            @('rexruntime-patch.ps1', "if (-not `$stamp) {`r`n        `$problems.Add(", "if (-not `$stamp) {`r`n        `$null = @(")) },
    @{ Name = 'fingerprint-ignored'; What = 'a runtime built from other inputs'; Test = 'test-rexglue-runtime.ps1'
        Edits = @(, @('rexruntime-patch.ps1', '$stamp.InputsSha256 -ne (Get-InputsSha256 $inputs)', '$false')) },
    @{ Name = 'plugin-of-another-build-accepted'; What = 'a module of another build beside the executable'; Test = 'test-rexglue-runtime.ps1'
        Edits = @(, @('rexruntime-patch.ps1', '$hash -ne $stamp.Hashes[$file.Leaf]', '$false')) },
    @{ Name = 'patch-removed'; What = 'a series that lost a patch'; Test = 'test-rexglue-runtime.ps1'
        Edits = @(, @('..\patches\rexglue-sdk\0083-', $null, $null)) },
    @{ Name = 'patch-partly-applied'; What = 'a source with half of the patches'; Test = 'test-rexglue-runtime.ps1'
        Edits = @(, @('sdk-workspace.ps1', 'return ([IO.File]::ReadAllText($file).Trim() -eq "$SeriesStamp $(Get-SdkWorkspaceDiffStamp $Src)")', 'return $true')) },
    @{ Name = 'other-generator-accepted'; What = 'a code generator of another version'; Test = 'test-rexglue-runtime.ps1'
        Edits = @(, @('rexruntime-patch.ps1', '(Get-FileSha256 $path) -ne $Layout.Baseline["SHA256_$leaf"]', '$false')) },
    @{ Name = 'stale-codegen-accepted'; What = 'guest code of another generator'; Test = 'test-guest-code.ps1'
        Edits = @(, @('guest-code.ps1', "return ([IO.File]::ReadAllText(`$stamp).Replace(`"``r`", '')) -eq (Get-GuestStamp `$Variant)", 'return $true')) }
)
$Caught = @{
    'old-sdk-accepted' = @(
        'an SDK of another release is refused',
        'an SDK of another release is refused as a runtime',
        'an SDK of another release stops code generation',
        'the SDK of the release before is refused',
        'the SDK of the release before is refused as a runtime',
        'the SDK of the release before stops code generation',
        'an SDK of a later release is refused',
        'an SDK of a later release is refused as a runtime',
        'an SDK of a later release stops code generation')
    'mixed-sdk-accepted' = @(
        '0.15 headers beside the pinned package is refused',
        '0.15 headers beside the pinned package is refused as a runtime',
        '0.15 headers beside the pinned package stops code generation',
        'a 0.15 package file beside the pinned headers is refused',
        'a 0.15 package file beside the pinned headers is refused as a runtime',
        'a 0.15 package file beside the pinned headers stops code generation',
        '0.10 headers beside the pinned package is refused',
        '0.10 headers beside the pinned package is refused as a runtime',
        '0.10 headers beside the pinned package stops code generation',
        'a 0.10 package file beside the pinned headers is refused',
        'a 0.10 package file beside the pinned headers is refused as a runtime',
        'a 0.10 package file beside the pinned headers stops code generation')
    'old-runtime-accepted' = @(
        'rexruntime.dll in the SDK is refused',
        'rexruntimerd.dll in the SDK is refused',
        'rexgpu-xenos.dll in the SDK is refused')
    'stock-runtime-accepted' = @(
        'Debug: a stock SDK is refused',
        'Debug: stock modules are named',
        'RelWithDebInfo: a stock SDK is refused',
        'RelWithDebInfo: stock modules are named',
        'Release: a stock SDK is refused',
        'Release: stock modules are named',
        'one stock module in a patched runtime is refused')
    'fingerprint-ignored' = @(
        'an edited patch makes the runtime stale',
        'a new patch makes the runtime stale',
        'a removed patch makes the runtime stale',
        'another compiler makes the runtime stale')
    'plugin-of-another-build-accepted' = @(
        "another build's bin/rexkernel.dll is refused",
        "another build's bin/rexgpu-xenos-d3d12.dll is refused",
        "another build's bin/rexhid-sdl3.dll is refused",
        "another build's bin/SDL3.dll is refused",
        "another build's lib/rexui.lib is refused",
        "another build's lib/rexhid.lib is refused",
        "another build's lib/rexfilesystem.lib is refused",
        "another build's lib/tlsf.lib is refused")
    'patch-removed' = @(
        'every number is a patch or a documented removal',
        'docs\rexglue-runtime-patch.md counts the patches')
    'patch-partly-applied' = @(
        'a source that lost one patched file is not patched',
        'a source patched with another series is not patched',
        'a source whose patching was interrupted is not patched')
    'other-generator-accepted' = @(
        'a patched module beside the generator is refused',
        'a generator of another release is refused')
    'stale-codegen-accepted' = @(
        'base: it is not current as the tu image',
        'base: code generated by another ReXGlue is stale',
        "base: a stamp without the generator's identity is stale",
        'tu: it is not current as the base image',
        'tu: code generated by another ReXGlue is stale',
        "tu: a stamp without the generator's identity is stale")
}

$selected = @($Cases | Where-Object { -not $Case -or $_.Name -eq $Case })
if (-not $selected.Count) { throw "Unknown case '$Case'. Known: $(($Cases | ForEach-Object { $_.Name }) -join ', ')" }

function New-RuleCopy([string]$Name) {
    $target = Join-Path $Work $Name
    New-Item -ItemType Directory -Force (Join-Path $target 'tools') | Out-Null
    Get-ChildItem $PSScriptRoot -File | Where-Object { $_.Extension -in '.ps1', '.sh', '.py', '.cs' } | Copy-Item -Destination (Join-Path $target 'tools')
    foreach ($leaf in $Copied) {
        New-Item -ItemType Directory -Force (Split-Path (Join-Path $target $leaf)) | Out-Null
        Copy-Item -LiteralPath (Join-Path $Root $leaf) -Destination (Join-Path $target $leaf) -Recurse
    }
    return $target
}

function Disable-Rule([string]$Copy, $Edit) {
    $leaf, $old, $new = $Edit
    if (-not $old) {
        $files = @(Get-ChildItem (Join-Path $Copy "tools\$leaf*"))
        if ($files.Count -ne 1) { throw "setup: $leaf names $($files.Count) files" }
        Remove-Item -LiteralPath $files[0].FullName
        return
    }
    $path = Join-Path $Copy "tools\$leaf"
    $text = [IO.File]::ReadAllText($path)
    if (($text.Length - $text.Replace($old, '').Length) -ne $old.Length) { throw "setup: tools\$leaf does not contain once: $old" }
    [IO.File]::WriteAllText($path, $text.Replace($old, $new))
}

function Start-Checks([string]$Copy, [string]$Test) {
    $start = New-Object Diagnostics.ProcessStartInfo (Get-Process -Id $PID).Path
    $start.Arguments = "-NoProfile -NonInteractive -ExecutionPolicy Bypass -File `"$(Join-Path $Copy "tools\$Test")`""
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $process = [Diagnostics.Process]::Start($start)
    return @{ Process = $process; Output = $process.StandardOutput.ReadToEndAsync(); Errors = $process.StandardError.ReadToEndAsync() }
}

function Wait-Checks($Run) {
    if (-not $Run.Process.WaitForExit(240000)) { $Run.Process.Kill(); return @{ Code = -1; Failed = @(); Errors = 'timeout' } }
    $text = $Run.Output.Result -replace "`e\[[0-9;]*m", ''
    $failed = @([regex]::Matches($text, '(?m)^  FAIL (.+?)\r?$') | ForEach-Object { ($_.Groups[1].Value -replace ' \(expected /.*$', '').Trim() })
    return @{ Code = $Run.Process.ExitCode; Failed = $failed; Errors = $Run.Errors.Result.Trim() }
}

$bad = 0
try {
    foreach ($item in $selected) {
        $item.Copy = New-RuleCopy $item.Name
        foreach ($edit in $item.Edits) { Disable-Rule $item.Copy $edit }
    }
    $healthy = New-RuleCopy 'healthy'
    $tests = @($selected | ForEach-Object { $_.Test } | Sort-Object -Unique)
    $runs = @(foreach ($test in $tests) { Start-Checks $healthy $test })
    for ($i = 0; $i -lt $tests.Count; $i++) {
        $test = $tests[$i]
        $run = Wait-Checks $runs[$i]
        if ($run.Code -ne 0 -or $run.Failed.Count -or $run.Errors) {
            Write-Host "setup: $test does not pass with every rule in place (exit $($run.Code)): $(($run.Failed + $run.Errors) -join ' | ')" -ForegroundColor Red
            exit 1
        }
        Write-Host "$test passes with every rule in place"
    }
    foreach ($group in @(0..[Math]::Floor(($selected.Count - 1) / 5))) {
        $runs = foreach ($item in $selected[($group * 5)..([Math]::Min($group * 5 + 4, $selected.Count - 1))]) {
            @{ Case = $item; Run = Start-Checks $item.Copy $item.Test }
        }
        foreach ($entry in $runs) {
            $run = Wait-Checks $entry.Run
            $name = $entry.Case.Name
            $expected = @($Caught[$name] | Where-Object { $_ })
            $missing = @($expected | Where-Object { $_ -cnotin $run.Failed })
            $extra = @($run.Failed | Where-Object { $_ -cnotin $expected })
            if ($expected.Count -and $run.Code -eq 1 -and -not $run.Errors -and -not $missing.Count -and -not $extra.Count) {
                Write-Host "caught: $($entry.Case.What) ($name, $($run.Failed.Count) checks)"
                continue
            }
            $bad++
            Write-Host "FAIL ${name}: $($entry.Case.What) (exit $($run.Code))" -ForegroundColor Red
            foreach ($line in $missing) { Write-Host "  not caught by: $line" }
            foreach ($line in $extra) { Write-Host "  failed too: $line" }
            if ($run.Errors) { Write-Host "  $($run.Errors)" }
        }
    }
} finally { Remove-Item -LiteralPath $Work -Recurse -Force -ErrorAction SilentlyContinue }

if ($bad) { Write-Host "$bad of $($selected.Count) counterproofs failed" -ForegroundColor Red; exit 1 }
Write-Host "ReXGlue SDK rules: $($selected.Count) counterproofs caught"
