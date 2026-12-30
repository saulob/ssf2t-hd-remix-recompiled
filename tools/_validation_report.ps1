# What a validation run says: the diagnosis of each failure, the failures grouped by what they have in common, and the
# reports (summary.txt, summary.json, failures.txt and the short summary on the terminal). Dot-sourced by _validation.ps1.

$script:ValidationFailed = 'FAIL', 'CRASH', 'TIMEOUT'
$script:ValidationCountOnly = '^(\d+ checks?, )?\d+ failures?\b|^# fail \d+|^TARGET \S+ FAIL|^FAIL(ED)?:? \d+|\sFAIL\s{4,}|: FAIL$'

function Read-ValidationText([string]$Path) {
    $reader = [IO.StreamReader]::new([IO.FileStream]::new($Path, 'Open', 'Read', 'ReadWrite'), $script:ValidationUtf8)
    try { return $reader.ReadToEnd() } finally { $reader.Dispose() }
}

# What a step printed; of a very long output the crash report in it and the end.
function Read-ValidationBody([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return @() }
    return [Ssf2tLogText]::Body($Path, 4000)
}

function Get-ValidationFailureLines([string]$Path, [int]$Max = 40) {
    $pattern = 'PARITY FAIL|\bFAIL(ED|URE)?\b|^(\[stderr\] )?not ok\b|^\s*✖|(?i:\b(fatal )?error( [A-Z]+\d+)?:)|^(\[stderr\] )?ERROR\b|' +
        'Exception:|Assertion .*fail|^TIMEOUT\b|\b[1-9]\d* failures?\b|^# fail [1-9]|went unnoticed|broke more than it should'
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return @() }
    return [Ssf2tLogText]::Find($Path, $pattern, $Max)
}

# A runner that ends before reporting any step says why on stderr.
function Get-ValidationFailureCause([string]$Summary, [string]$Path, [int]$Count = 3) {
    $errors = @(Read-ValidationBody $Path | ForEach-Object { if ($_ -match '^\[stderr\] (.*\S)') { $Matches[1] } } | Select-Object -Last $Count)
    if (-not $errors.Count) { return $Summary }
    return "$($Summary): $($errors -join ' / ')"
}

function Get-ValidationTail([string]$Path, [int]$Count = 8) {
    return @(Read-ValidationBody $Path | Where-Object { $_.Trim() -and $_ -notmatch '^> ' } | Select-Object -Last $Count)
}

# windows/select_screen_tu023_quads-stay is the suite select_screen, image tu023, variant quads-stay.
function Get-ValidationFamily($Step) {
    $family = Get-ValidationShortId $Step
    $image = $variant = ''
    if ($family -match '^(.+?)_(base013|tu023)(?:_(.+))?$') { $family, $image, $variant = $Matches[1], $Matches[2], "$($Matches[3])" }
    elseif ($family -match '^(.+?)_--defect=(.+)$') { $family, $variant = $Matches[1], $Matches[2] }
    elseif ($family -match '^(.+?)_(without_\d{4}.*)$') { $family, $variant = $Matches[1], $Matches[2] }
    return @{ Family = $family; Image = $image; Variant = $variant }
}

# The same failure reads the same on every platform and run: no folders, process ids, durations or 64-bit addresses.
function ConvertTo-ValidationSignature([string]$Line) {
    $text = $Line -replace '^\[stderr\] ', '' -replace '^\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\S* \w \S+ +\w+ ', ''
    $text = $text -replace '(?<![\w.])(?:[A-Za-z]:|\.{1,2})?(?:[\\/][^\\/\s:"''|]+)*[\\/]([^\\/\s:"''|]+\.\w+)', '$1'
    $text = $text -replace '\b0x[0-9A-Fa-f]{9,16}\b', '0x*' -replace '\b(pid|process|thread) \d+\b', '$1 *' -replace '\b\d+([.,]\d+)? ?(ms|s|seconds)\b', '* $2'
    return ($text -replace '^\s*(PARITY )?FAIL(ED|URE)?\b:?\s*', '' -replace '^\s*(not ok \d+ -|✖)\s*', '' -replace '\s+', ' ').Trim()
}

# Reads the crash report of the SDK, or whatever the step printed, into what the failures are grouped by.
function Get-ValidationDiagnosis($Step) {
    $name = Get-ValidationFamily $Step
    $found = [pscustomobject]@{ Family = $name.Family; Image = $name.Image; Variant = $name.Variant; Text = ''; Key = ''; Guest = ''
        Exception = ''; Module = ''; Frames = @(); Functions = @(); Signature = '' }
    $body = @(Read-ValidationBody $Step.Log)
    if ($Step.Status -eq 'CRASH') {
        $trace = $false
        foreach ($raw in $body) {
            $line = $raw -replace '^\[stderr\] ', '' -replace '^\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\S* \w \S+ +\w+ ', ''
            if (-not $found.Exception -and $line -match '^exception: (.+?)(?: \(0x[0-9A-Fa-f]+\))?(?: at 0x[0-9A-Fa-f]+ \((\S+)\+(0x[0-9A-Fa-f]+)\))?$') {
                $found.Exception = $Matches[1]
                if ($Matches[2]) { $found.Module = $Matches[2]; $found.Frames = @($Matches[3]) }
            } elseif (-not $found.Guest -and $line -match '^unhandled (?:title|guest physical) (read|write) of (0x[0-9A-Fa-f]{8})') {
                $found.Guest = "$($Matches[1]) $($Matches[2])"
            } elseif ($line -match '^backtrace:') { $trace = $true }
            elseif ($trace -and $line -match '^\s*\[ *\d+\] 0x[0-9A-Fa-f]+ \((\S+)\+(0x[0-9A-Fa-f]+)\)' -and $Matches[1] -eq $found.Module -and
                $found.Frames.Count -lt 8 -and $Matches[2] -ne $found.Frames[0]) { $found.Frames += $Matches[2] }
            elseif ($line -match '^==== end of crash report') { break }
        }
        if ($found.Exception -in 'ACCESS_VIOLATION', 'SIGSEGV', 'SIGBUS') { $found.Exception = 'invalid memory access' }
    }
    Update-ValidationDiagnosis $Step $found $body
    return $found
}

function Update-ValidationDiagnosis($Step, $Found, [string[]]$Body) {
    if ($Step.Status -eq 'CRASH' -and $Found.Exception) {
        $where = if ($Found.Functions.Count) { $Found.Functions[0] } elseif ($Found.Frames.Count) { "$($Found.Module)+$($Found.Frames[0])" } else { '' }
        $stack = if ($Found.Functions.Count) { $Found.Functions } else { @($Found.Frames | ForEach-Object { "$($Found.Module)+$_" }) }
        $Found.Signature = $stack -join ' < '
        $Found.Text = if ($Found.Guest) { "guest $($Found.Guest)" } else { "$($Found.Exception)$(if ($where) { " in $where" })" }
        $Found.Key = "$($Found.Family)|CRASH|$($Found.Exception)|$(if ($Found.Guest) { $Found.Guest } else { $where })"
        return
    }
    $lines = @($Step.Failures | ForEach-Object { ConvertTo-ValidationSignature $_ })
    $named = @(for ($index = 0; $index -lt $lines.Count; $index++) {
            $plain = $Step.Failures[$index] -replace '^\[stderr\] ', ''
            if ($plain -cnotmatch $script:ValidationCountOnly) { @{ Text = $lines[$index]; Rank = $(if ($plain -cmatch 'went unnoticed|broke more than it should|(?i:\berror( [A-Z]+\d+)?:)') { 0 } elseif ($plain -cmatch '^\s*((PARITY )?FAIL|not ok|✖)') { 1 } else { 2 }) } } })
    $main = if ($named.Count) { @($named | Sort-Object { $_.Rank } -Stable)[0].Text }
    $exit = $Step.Detail -replace '^exit code (-?\d+) \(0x[0-9A-F]+\)$', 'exit code $1'
    if (-not $main) {
        $said = @($Body | ForEach-Object { $_ -replace '^\[stderr\] ?', '' } | Where-Object { $_.Trim() -and $_ -notmatch '^> ' })
        # An uncaught PowerShell error puts its message after "|", under the line that failed.
        $thrown = @($said | ForEach-Object { if ($_ -match '^\s+\|\s+([^~\s].*)$') { $Matches[1].Trim() } })
        $last = if ($thrown.Count) { ConvertTo-ValidationSignature ($thrown -join ' ') } elseif ($said.Count) { ConvertTo-ValidationSignature $said[-1] }
        $main = if ($Step.Detail -and $Step.Detail -notmatch '^exit code') { ConvertTo-ValidationSignature $Step.Detail }
        elseif ($thrown.Count) { $last } elseif ($last) { "$exit, last output: $last" } else { "$exit, no output" }
        # Nothing but an exit code says too little to tell two failures of one suite apart.
        $Found.Key = "$($Found.Family)|$($Step.Status)|$main$(if (-not $last) { "|$($Step.Id)" })"
    } else { $Found.Key = "$($Found.Family)|$($Step.Status)|$main" }
    $Found.Text = $main
    if ($Step.Status -ne 'CRASH' -and $Step.Status -ne 'TIMEOUT') { $Found.Signature = $main }
}

# Names the functions of the crash addresses, when the run has a symbolizer. A failure to do so changes nothing else.
function Resolve-ValidationSymbols($V) {
    if (-not $V.Symbolizer) { return }
    $crashed = @($V.Steps.Values | Where-Object { $_.Status -eq 'CRASH' -and $_.Diagnosis -and $_.Diagnosis.Frames.Count })
    foreach ($same in @($crashed | Group-Object { "$($_.Platform)|$($_.Diagnosis.Module)" })) {
        $first = $same.Group[0]
        $offsets = @($same.Group | ForEach-Object { $_.Diagnosis.Frames } | Select-Object -Unique)
        try { $names = & $V.Symbolizer $first.Platform $first.Diagnosis.Module $offsets } catch { $names = $null; $V.Log.WriteLine("No function names for $($first.Diagnosis.Module): $($_.Exception.Message)") }
        if ($names -isnot [Collections.IDictionary]) { continue }
        foreach ($offset in @($names.Keys)) { $names[$offset] = $names[$offset] -replace '^__imp__', '' -replace '\(.*', '' }
        foreach ($step in $same.Group) {
            $functions = @($step.Diagnosis.Frames | ForEach-Object { if ($names[$_]) { $names[$_] } else { "$($step.Diagnosis.Module)+$_" } })
            if ($names[$step.Diagnosis.Frames[0]]) {
                $step.Diagnosis.Functions = $functions
                Update-ValidationDiagnosis $step $step.Diagnosis @()
            }
        }
    }
}

# The id of the step a BLOCKED one was waiting for, as its detail names it.
function Get-ValidationBlocker($Step) {
    if ($Step.Status -ne 'BLOCKED') { return }
    $id = if ($Step.Detail -match '(windows/build) is ') { $Matches[1] }
    elseif ($Step.Detail -match '^blocked by (\S+)') { $Matches[1] }
    elseif ($Step.Detail -match '^build_suites failed') { 'build_suites' }
    if ($id -and $id -notmatch '/') { $id = "linux/$id" }
    return $id
}

# How many steps each first cause kept from running.
function Get-ValidationBlocked($V) {
    $counts = [ordered]@{}
    foreach ($step in $V.Steps.Values) {
        $id = Get-ValidationBlocker $step
        $seen = @{}
        while ($id -and -not $seen[$id] -and $V.Steps.Contains($id) -and (Get-ValidationBlocker $V.Steps[$id])) { $seen[$id] = $true; $id = Get-ValidationBlocker $V.Steps[$id] }
        if ($id) { $counts[$id] = 1 + $counts[$id] }
    }
    return $counts
}

function Get-ValidationRootCauses($V) {
    $counts = Get-ValidationBlocked $V
    foreach ($entry in @($counts.GetEnumerator() | Sort-Object Value -Descending)) {
        $cause = if ($V.Steps.Contains($entry.Key)) { $V.Steps[$entry.Key] }
        "  $($entry.Key)$(if ($cause) { " $($cause.Status)" }): $($entry.Value) steps BLOCKED"
        if (-not $cause) { continue }
        $lines = @($cause.Failures | Where-Object { $_ -match '(?i)error' -and $_ -notmatch 'FAILED:' } | Select-Object -First 3)
        if (-not $lines.Count -and $cause.Detail) { $lines = @($cause.Detail) }
        foreach ($line in $lines) { "        $(if ($line.Length -gt 240) { $line.Substring(0, 237) + '...' } else { $line })" }
    }
}

# Failures that share suite, kind and diagnosis. Confirmed: also the same failed check, or the same crash stack; anything
# else is only alike. What -FailFast or an interruption left out is no failure.
function Get-ValidationGroups($V) {
    $groups = [ordered]@{}
    $blocked = Get-ValidationBlocked $V
    foreach ($step in $V.Steps.Values) {
        if ($step.Diagnosis) { $key = $step.Diagnosis.Key }
        elseif ($step.Status -eq 'NOT RUN' -and -not ($V.StopReason -and $step.Detail.StartsWith($V.StopReason))) { $key = "|NOT RUN|$($step.Detail)" }
        else { continue }
        if (-not $groups.Contains($key)) { $groups[$key] = [Collections.Generic.List[object]]::new() }
        $groups[$key].Add($step)
    }
    $order = 0
    $made = foreach ($steps in $groups.Values) {
        $first = $steps[0]
        $signatures = @($steps | ForEach-Object { if ($_.Diagnosis) { $_.Diagnosis.Signature } } | Select-Object -Unique)
        [pscustomobject]@{
            Family = $(if ($first.Diagnosis) { $first.Diagnosis.Family } else { Get-ValidationShortId $first }); Status = $first.Status; Steps = $steps.ToArray(); Count = $steps.Count
            Text = $(if ($first.Diagnosis) { $first.Diagnosis.Text } else { $first.Detail }); Signatures = $signatures
            Confirmed = ($steps.Count -eq 1 -or $first.Status -eq 'NOT RUN' -or ($signatures.Count -eq 1 -and [bool]$signatures[0]))
            Blocked = ($steps | ForEach-Object { [int]$blocked[$_.Id] } | Measure-Object -Sum).Sum; Order = $order++ }
    }
    # An empty pipeline would hand the callers one $null.
    if ($made) { return @($made | Sort-Object @{ Expression = 'Blocked'; Descending = $true }, @{ Expression = 'Count'; Descending = $true }, 'Order') }
}

function Get-ValidationGroupText($Group, [int]$Width = 0) {
    $one, $many = switch ($Group.Status) { 'CRASH' { 'crash', 'crashes' } 'TIMEOUT' { 'timeout', 'timeouts' } 'NOT RUN' { 'not run', 'not run' } default { '', 'failures' } }
    $lead = if ($Group.Count -gt 1 -and $Group.Status -eq 'NOT RUN') { "$($Group.Count) steps not run: " }
    elseif ($Group.Count -gt 1) { "$($Group.Family): $($Group.Count) $many, " }
    elseif ($one) { "$($Group.Family): $one, " } else { "$($Group.Family): " }
    $tail = "$(if (-not $Group.Confirmed) { ' (similar symptoms)' })$(if ($Group.Blocked) { " ($($Group.Blocked) blocked)" })"
    # A narrow terminal keeps the diagnosis rather than the note after it.
    $room = $Width - $lead.Length - $tail.Length
    if ($Width -gt 0 -and $room -lt [Math]::Min(24, $Group.Text.Length)) { return Get-ValidationFit "$lead$($Group.Text)" $Width }
    return "$lead$(Get-ValidationFit $Group.Text $(if ($Width -gt 0) { $room } else { 0 }))$tail"
}

# The files a run left, as full paths, in the order they are shown: the whole log last. A single failed step adds its own.
function Get-ValidationArtifacts($V) {
    $paths = [ordered]@{ 'Logs' = $V.Directory }
    foreach ($file in @(@('Summary', 'summary.txt'), @('Failures', 'failures.txt'), @('JSON', 'summary.json'))) {
        $paths[$file[0]] = Join-Path $V.Directory $file[1]
    }
    if (-not (Test-Path -LiteralPath $paths['Failures'] -PathType Leaf)) { $paths.Remove('Failures') }
    $failed = @($V.Steps.Values | Where-Object { $_.Status -in $script:ValidationFailed })
    if ($failed.Count -eq 1) { $paths['Failed suite log'] = $failed[0].Log }
    $paths['Log'] = Join-Path $V.Directory 'validation.log'
    return $paths
}

function Get-ValidationArtifactLines($V) {
    $paths = Get-ValidationArtifacts $V
    foreach ($label in $paths.Keys) { "$($label): $($paths[$label])" }
}

function Get-ValidationPlatformState($V, [string]$Platform) {
    $counts = @{}
    foreach ($step in $V.Steps.Values) { if ($step.Platform -eq $Platform) { $counts[$step.Status] = 1 + $counts[$step.Status] } }
    if ($counts['FAIL'] -or $counts['CRASH'] -or $counts['TIMEOUT']) { return 'FAILED' }
    if ($counts['BLOCKED'] -or $counts['NOT RUN']) { return $(if ($counts['PASS']) { 'INCOMPLETE' } else { 'NOT RUN' }) }
    if (-not $counts['PASS']) { return 'SKIPPED' }
    return $(if ($counts['SKIPPED']) { 'PARTIAL' } else { 'PASSED' })
}

# The whole of what the terminal gets at the end of a run.
function Get-ValidationFinalLines($V, [string]$State, [int]$Width = 0) {
    $totals = Get-ValidationTotals $V
    $counts = $totals.ByStatus
    $bad = $State -in 'FAILED', 'INTERRUPTED', 'INCOMPLETE'
    $kind = if ($V.Issues) { 'ISSUE VALIDATION' } else { 'VALIDATION' }
    $lines = @("$(($V.Title -split ' ')[0]) $kind $State", '')
    if ($V.Issues) { $lines += @(Get-IssueLines @(Get-IssueResults $V)) + '' }
    $lines += @($V.Steps.Values | ForEach-Object { $_.Platform } | Select-Object -Unique | ForEach-Object { "$($_): $(Get-ValidationPlatformState $V $_)" })
    $lines += '', "Completed: $($totals.Executed)/$($totals.Planned)", "Passed: $($counts['PASS'])"
    if ($totals.Reused) { $lines += "  run now: $($counts['PASS'] - $totals.Reused)", "  reused from earlier runs: $($totals.Reused)" }
    foreach ($entry in @(@('Failed', 'FAIL', $bad), @('Crashed', 'CRASH', $bad), @('Timed out', 'TIMEOUT', $false), @('Blocked', 'BLOCKED', $bad), @('Not run', 'NOT RUN', $false), @('Skipped', 'SKIPPED', $false))) {
        if ($entry[2] -or $counts[$entry[1]]) { $lines += "$($entry[0]): $($counts[$entry[1]])" }
    }
    if ($V.Resume -or $V.Limit) {
        if ($totals.Cancelled) { $lines += "  cancelled while running: $($totals.Cancelled)" }
        if ($totals.Pending) { $lines += "  pending: $($totals.Pending)" }
    }
    $lines += "Duration: $(Format-ValidationTime $V.Clock.Elapsed.TotalSeconds)$(if ($V.Limit) { " of $(Format-ValidationTime $V.Limit)" })", ''
    $groups = @(Get-ValidationGroups $V)
    if ($V.Error) { $lines += "Runner error: $(($V.Error -split "`n")[0])", '' }
    elseif ($V.StopReason -and $State -in 'FAILED', 'INCOMPLETE') { $lines += $V.StopReason, '' }
    if ($groups.Count) {
        $lines += 'Main failures:'
        $lines += @($groups | Select-Object -First 5 | ForEach-Object { "- $(Get-ValidationGroupText $_ ($Width - 2))" })
        $more = $groups.Count - 5
        if ($more -gt 0) { $lines += "- $more additional failure group$(if ($more -gt 1) { 's' })" }
        $lines += ''
    }
    # A path or a command is never cut: it has to stay usable.
    $continue = @(if ($V.ResumeCommand -and $State -notin 'PASSED', 'PARTIAL') { "Continue: $($V.ResumeCommand)" })
    return @($lines | ForEach-Object { Get-ValidationFit $_ $Width }) + $continue + @(Get-ValidationArtifactLines $V)
}

function Get-ValidationProblemLines($Step, [int]$Shown) {
    "  $($Step.Status)  $($Step.Id) - $($Step.Name)$(if ($Step.Detail) { ": $($Step.Detail)" })"
    if ($Step.Status -in $script:ValidationFailed) {
        $lines = if ($Step.Failures.Count) { @($Step.Failures | Select-Object -First $Shown) } else { @(Get-ValidationTail $Step.Log $Shown) }
        foreach ($line in $lines) { "        $line" }
        if ($Step.Failures.Count -gt $Shown) { "        ... $($Step.Failures.Count - $Shown) more in the log" }
    }
    "        Log: $($Step.Log)"
}

# -ShowFailures: every failure on the terminal, once, between the summary and the line of the whole log.
function Get-ValidationFailureList($V) {
    $failed = @($V.Steps.Values | Where-Object { $_.Status -in $script:ValidationFailed })
    if (-not $failed.Count) { return }
    ''
    'Failures:'
    foreach ($step in $failed) {
        "$($step.Status)  $($step.Id): $($step.Diagnosis.Text)"
        "      $($step.Log)"
    }
}

function Get-ValidationReport($V, [string]$State) {
    "$($V.Title) - Validation $State"
    ''
    "Command:  $($V.Command)"
    "Started:  $($V.Started)"
    "Duration: $(Format-ValidationTime $V.Clock.Elapsed.TotalSeconds)"
    $V.Header
    if ($V.Error) { "Runner error: $($V.Error)" }
    if ($V.StopReason) { "Stopped:  $($V.StopReason)" }
    if ($V.Issues) {
        ''
        'ISSUES'
        foreach ($issue in Get-IssueResults $V) {
            "  #$($issue.number) $($issue.title): $($issue.result), $($issue.tests.Count) tests"
            foreach ($id in $issue.failed) { "      $id$(if ($issue.sharedFailures[$id]) { " (also #$($issue.sharedFailures[$id] -join ', #'))" })" }
        }
    }
    $counts = (Get-ValidationTotals $V).ByStatus
    "Steps:    $($V.Steps.Count) ($(@($counts.Keys | ForEach-Object { "$($counts[$_]) $_" }) -join ', '))"
    $causes = @(Get-ValidationRootCauses $V)
    if ($causes.Count) {
        ''
        'ROOT CAUSE (BLOCKED steps never ran: they say nothing about what they test)'
        $causes
    }
    $groups = @(Get-ValidationGroups $V)
    if ($groups.Count) {
        ''
        'FAILURE GROUPS (details in failures.txt)'
        foreach ($group in $groups) { "  $(Get-ValidationGroupText $group)" }
    }
    $failed = @($V.Steps.Values | Where-Object { $_.Status -in $script:ValidationFailed })
    if ($failed.Count) {
        ''
        'FAILED'
        foreach ($step in $failed) {
            Get-ValidationProblemLines $step 40
            "        Duration: $($step.Seconds) s"
        }
    }
    $unrun = @($V.Steps.Values | Where-Object { $_.Status -in 'BLOCKED', 'NOT RUN' })
    if ($unrun.Count) {
        ''
        'NOT EXECUTED (required, so the run does not pass)'
        foreach ($step in $unrun) { "  $($step.Outcome)  $($step.Id): $($step.Detail)" }
    }
    if ($V.Footer -and $State -ne 'RUNNING') { & $V.Footer }
    ''
    'STEPS'
    foreach ($step in @($V.Steps.Values | Where-Object { $_.Status -and $_.Status -ne 'SKIPPED' })) {
        '  {0,-8} {1,8:N1} s  {2,-44} {3}' -f $step.Outcome, $step.Seconds, $step.Id, $step.Name
    }
    $skipped = @($V.Steps.Values | Where-Object Status -eq 'SKIPPED')
    if ($skipped.Count) {
        ''
        'SKIPPED'
        foreach ($step in $skipped) { "  $($step.Id): $($step.Detail)" }
    }
    ''
    Get-ValidationArtifactLines $V
}

function Get-ValidationExcerpt($Step, [int]$Max = 40) {
    $body = @(Read-ValidationBody $Step.Log | Where-Object { $_.Trim() })
    $start = -1
    for ($index = 0; $index -lt $body.Count; $index++) { if ($body[$index] -match 'crash report, ') { $start = $index; break } }
    if ($start -lt 0) { return @(if ($Step.Failures.Count) { $Step.Failures | Select-Object -First $Max } else { $body | Select-Object -Last ([Math]::Min($Max, 20)) }) }
    return @($body[$start..([Math]::Min($start + $Max, $body.Count) - 1)])
}

# failures.txt: each group with what it rests on, one excerpt and every step in it.
function Get-ValidationFailureReport($V, [object[]]$Groups) {
    "$($V.Title) - Validation: $($Groups.Count) failure group(s)"
    "Command:  $($V.Command)"
    $number = 0
    foreach ($group in $Groups) {
        $number++
        $steps = $group.Steps
        $first = $steps[0]
        ''
        "[$number] $(Get-ValidationGroupText $group)"
        if ($group.Count -gt 1 -and $first.Diagnosis) {
            "    Basis:      $(if (-not $group.Confirmed) { 'similar symptoms; a common cause is not confirmed' } elseif ($group.Status -eq 'CRASH') { 'the same crash stack' } else { 'the same failed check' })"
        }
        "    Platforms:  $(@($steps | ForEach-Object { $_.Platform } | Select-Object -Unique) -join ', ')"
        if ($first.Diagnosis) {
            foreach ($field in @(@('Images:    ', 'Image'), @('Variants:  ', 'Variant'), @('Exception: ', 'Exception'), @('Guest:     ', 'Guest'))) {
                $values = @($steps | ForEach-Object { $_.Diagnosis.($field[1]) } | Where-Object { $_ } | Select-Object -Unique)
                if ($values.Count) { "    $($field[0]) $($values -join ', ')" }
            }
        }
        $codes = @($steps | Where-Object { $null -ne $_.Code } | ForEach-Object { Format-ExitCode $_.Code } | Select-Object -Unique)
        if ($codes.Count) { "    Exit codes: $($codes -join ', ')" }
        if ($group.Status -eq 'CRASH') {
            foreach ($signature in $group.Signatures) {
                if ($signature) { "    Stack:      $signature ($(@($steps | Where-Object { $_.Diagnosis.Signature -eq $signature }).Count) steps)" }
            }
        }
        if ($group.Blocked) { "    Blocked:    $($group.Blocked) steps that need it" }
        "    Excerpt of $($first.Id):"
        foreach ($line in Get-ValidationExcerpt $first) { "        $line" }
        "    Steps ($($group.Count)):"
        foreach ($step in $steps) {
            "      $($step.Status)  $($step.Id) - $($step.Name)$(if ($step.Detail) { ": $($step.Detail)" })"
            if ($step.Diagnosis -and $step.Diagnosis.Text -ne $group.Text) { "            $($step.Diagnosis.Text)" }
            "            Log: $($step.Log)"
        }
    }
}

function Get-ValidationCompileErrors($V) {
    $found = [ordered]@{}
    foreach ($step in $V.Steps.Values) {
        foreach ($line in $step.Failures) {
            if ($line -notmatch '^(?:\[stderr\] )?(?<place>.+?(?:\(\d+(?:,\d+)?\)|:\d+:\d+)|LINK|[^:]+\.obj)\s*:\s*(?<message>(?:fatal )?error\b.*)$') { continue }
            $key = "$($Matches.place)|$($Matches.message)"
            if (-not $found.Contains($key)) { $found[$key] = [ordered]@{ place = $Matches.place; message = $Matches.message; results = @() } }
            if ($found[$key].results -notcontains $step.Id) { $found[$key].results = @($found[$key].results) + $step.Id }
        }
    }
    return @($found.Values)
}

# While the run goes on the files are a few seconds old, more when writing them takes long; the final call always writes them.
function Write-ValidationSummary($V, [string]$State) {
    $now = $V.Clock.Elapsed.TotalSeconds
    if ($State -eq 'RUNNING' -and $now - $V.LastSummary -lt [Math]::Max(5, 20 * $V.SummarySeconds)) { return }
    $totals = [ordered]@{ total = $V.Steps.Count }
    $all = Get-ValidationTotals $V
    $counts = $all.ByStatus
    foreach ($status in $counts.Keys) { $totals[$status] = $counts[$status] }
    $totals['reused'] = $all.Reused
    $totals['cancelled'] = $all.Cancelled
    $totals['pending'] = $all.Pending
    $groups = @(Get-ValidationGroups $V)
    $names = @('summary.txt', 'summary.json')
    if ($State -ne 'RUNNING') {
        Remove-Item -LiteralPath (Join-Path $V.Latest 'failures.txt') -ErrorAction SilentlyContinue
        if ($groups.Count) {
            [IO.File]::WriteAllLines((Join-Path $V.Directory 'failures.txt'), [string[]]@(Get-ValidationFailureReport $V $groups), $script:ValidationUtf8)
            $names += 'failures.txt'
        }
    }
    [IO.File]::WriteAllLines((Join-Path $V.Directory 'summary.txt'), [string[]]@(Get-ValidationReport $V $State), $script:ValidationUtf8)
    $json = [ordered]@{
        title = $V.Title; command = $V.Command; commit = $V.Commit; result = $State; started = $V.Started
        seconds = [Math]::Round($now, 1); directory = $V.Directory; log = (Join-Path $V.Directory 'validation.log')
        limit = $V.Limit; resumed = $V.Resume; continueWith = $V.ResumeCommand; error = $V.Error; stopped = $V.StopReason; issues = @(if ($V.Issues) { Get-IssueResults $V }); totals = $totals; compileErrors = @(Get-ValidationCompileErrors $V)
        groups = @($groups | ForEach-Object {
                [ordered]@{ suite = $_.Family; status = $_.Status; count = $_.Count; diagnosis = $_.Text; confirmed = $_.Confirmed; blocked = $_.Blocked
                    signatures = @($_.Signatures | Where-Object { $_ }); steps = @($_.Steps | ForEach-Object { $_.Id }) } })
        steps = @($V.Steps.Values | ForEach-Object {
                [ordered]@{ id = $_.Id; name = $_.Name; stage = $_.Stage; platform = $_.Platform; status = $_.Status; outcome = $_.Outcome; from = "$($_.Reused.run)"; key = "$($_.Key)"; exitCode = $_.Code
                    seconds = $_.Seconds; detail = $_.Detail; diagnosis = "$($_.Diagnosis.Text)"; log = $_.Log; failures = @($_.Failures) } })
    }
    [IO.File]::WriteAllText((Join-Path $V.Directory 'summary.json'), (ConvertTo-Json $json -Depth 6), $script:ValidationUtf8)
    foreach ($name in $names) {
        try { [IO.File]::WriteAllText((Join-Path $V.Latest $name), (Read-ValidationText (Join-Path $V.Directory $name)), $script:ValidationUtf8) }
        catch { $null = $_ }
    }
    $V.Log.Flush()
    if ($State -ne 'RUNNING') { $V.LatestLog = 0L }
    try { $V.LatestLog = [Ssf2tLogText]::Follow((Join-Path $V.Directory 'validation.log'), (Join-Path $V.Latest 'validation.log'), $V.LatestLog) } catch { $V.LatestLog = 0L }
    $V.LastSummary = $V.Clock.Elapsed.TotalSeconds
    $V.SummarySeconds = $V.LastSummary - $now
}
