# Self-test of the validation runner (tools\_validation.ps1) with short synthetic processes: nothing is built and no
# suite runs. The WSL cases use the WSL distro of the Linux gate and drive the real tools\test.sh over stand-in tools.
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '_validation.ps1')

$Root = Split-Path $PSScriptRoot -Parent
$Work = Join-Path ([IO.Path]::GetTempPath()) "ssf2t-validation-$([guid]::NewGuid().ToString('N'))"
New-Item -ItemType Directory -Path $Work | Out-Null
$Pwsh = (Get-Process -Id $PID).Path
$script:Failures = 0
$script:Checks = 0

function Check([string]$What, [bool]$Ok) {
    $script:Checks++
    if (-not $Ok) { $script:Failures++; Write-Host "FAIL: $What" }
}

# A child pwsh that runs the given code is the synthetic test program.
function New-FakeStep([string]$Id, [string]$Code, [hashtable]$Extra = @{}) {
    New-ValidationStep -Id $Id -Name "fake $Id" -File $Pwsh -Arguments @('-NoProfile', '-NonInteractive', '-Command', $Code) @Extra
}

function Invoke-FakeRun([object[]]$Steps, [int]$Jobs = 4, [switch]$Interrupt, [int]$PipeGrace = 10,
    [switch]$ShowFailures, [switch]$FailFast, [switch]$ShowVerbose) {
    $console = [Console]::Out
    $captured = [IO.StringWriter]::new()
    [Console]::SetOut($captured)
    try {
        $run = New-Validation (Join-Path $Work 'runs') 'synthetic' 'synthetic run' $Jobs $ShowVerbose $ShowFailures $FailFast
        $run.PipeGrace = $PipeGrace
        foreach ($step in $Steps) { Add-ValidationStep $run $step }
        if ($Interrupt) {
            Start-ValidationJob $run $Steps[0]
            Start-Sleep -Milliseconds 500
        } else { Invoke-ValidationSteps $run $Steps }
        $code = Complete-Validation $run -Interrupted:$Interrupt 6>$null
    } finally { [Console]::SetOut($console) }
    return @{ Run = $run; Code = $code; Output = $captured.ToString() }
}

function Get-OutputLines([string]$Text) { return @(($Text -replace "`r", '').TrimEnd("`n") -split "`n") }

# What a terminal shows after this output: every row, the scrolled ones first, and how many lines wrapped.
function Get-FakeScreen([string]$Text, [int]$Width, [int]$Height) {
    $rows = [Collections.Generic.List[string]]::new()
    $rows.Add('')
    $row = $column = $wraps = 0
    foreach ($token in [regex]::Matches($Text, "$([char]27)\[([?0-9;]*)([A-Za-z])|`n|`r|[^$([char]27)`n`r]+")) {
        if ($token.Value -eq "`n") {
            $row++
            $column = 0
            while ($rows.Count -le $row) { $rows.Add('') }
        } elseif ($token.Value -eq "`r") { $column = 0 }
        elseif ($token.Groups[2].Success) {
            switch -CaseSensitive ($token.Groups[2].Value) {
                'A' { $row = [Math]::Max([Math]::Max(0, $rows.Count - $Height), $row - [int]$token.Groups[1].Value) }
                'K' { if ($rows[$row].Length -gt $column) { $rows[$row] = $rows[$row].Substring(0, $column) } }
                'J' {
                    if ($rows[$row].Length -gt $column) { $rows[$row] = $rows[$row].Substring(0, $column) }
                    for ($below = $row + 1; $below -lt $rows.Count; $below++) { $rows[$below] = '' }
                }
                'm' { }
                default { if ($token.Groups[1].Value -ne '?25') { throw "unexpected terminal sequence $($token.Value -replace [char]27, 'ESC')" } }
            }
        } else {
            $left = $token.Value
            while ($left.Length) {
                if ($column -ge $Width) { $row++; $column = 0; $wraps++; while ($rows.Count -le $row) { $rows.Add('') } }
                $part = $left.Substring(0, [Math]::Min($left.Length, $Width - $column))
                $old = $rows[$row].PadRight($column)
                $rows[$row] = $old.Substring(0, $column) + $part + $(if ($old.Length -gt $column + $part.Length) { $old.Substring($column + $part.Length) })
                $column += $part.Length
                $left = $left.Substring($part.Length)
            }
        }
    }
    return @{ Rows = @(($rows -join "`n").TrimEnd("`n") -split "`n"); Wraps = $wraps }
}

# A step of a scripted run: its output and result are given, no process starts.
function New-ScriptedStep([string]$Id, [string]$Status = 'PASS', [string[]]$Output = @('fine'), $Code = $null, [string]$Detail = '') {
    $platform = if ($Id -like 'linux/*') { 'Linux' } else { 'Windows' }
    New-ValidationStep -Id $Id -Name "scripted $Id" -Stage $(if ($platform -eq 'Linux') { 'Linux' } else { 'Windows suites' }) -Platform $platform -File 'scripted' `
        -External:($platform -eq 'Linux') -Data @{ Status = $Status; Output = $Output; Code = $Code; Detail = $Detail }
}

function Invoke-ScriptedRun([object[]]$Steps, [int[]]$Size, [switch]$ShowFailures, [string]$In = (Join-Path $Work 'scripted')) {
    $console = [Console]::Out
    $captured = [IO.StringWriter]::new()
    [Console]::SetOut($captured)
    $saved = $env:SSF2T_PROGRESS
    $env:SSF2T_PROGRESS = if ($Size) { '1' } else { '0' }
    try {
        $run = New-Validation $In 'SSF2T HD Remix' 'scripted run' 4 $false $ShowFailures
        $run.ConsoleSize = $Size
        foreach ($step in $Steps) { Add-ValidationStep $run $step }
        foreach ($step in $Steps) {
            $step.Clock = [Diagnostics.Stopwatch]::StartNew()
            Set-ValidationStage $run $step.Stage
            if ($step.Data.Status -ne 'SKIPPED') { Open-ValidationStepLog $run $step }
            foreach ($line in $step.Data.Output) { Add-ValidationLine $run $step $line }
            Complete-ValidationStep $run $step $step.Data.Status $step.Data.Detail $step.Data.Code 1
        }
        $code = Complete-Validation $run
    } finally {
        [Console]::SetOut($console)
        $env:SSF2T_PROGRESS = $saved
    }
    return @{ Run = $run; Code = $code; Output = $captured.ToString() }
}

# A crash report of the runtime. Every run loads the program at another address; the offsets stay.
function New-CrashReport([string]$Module, [long]$Offset, [string]$Guest, [string]$Exception = 'ACCESS_VIOLATION (0xc0000005)', [string]$Prefix = '') {
    [long]$base = 0x7ff600000000 + 0x10000L * (Get-Random -Maximum 60000)
    $lines = @("==== $Module crash report, rexglue 0.16.0 ====",
        ('exception: {0} at 0x{1:x16} ({2}+0x{3:x8})' -f $Exception, ($base + $Offset), $Module, $Offset))
    if ($Guest) { $lines += "unhandled title read of $Guest, guest address $Guest" }
    $lines += 'registers:', ('    rip = 0x{0:x16}' -f ($base + $Offset)), 'backtrace:', ('    [ 0] 0x{0:x16} (rexbase.dll+0x{1:x8})' -f ($base + 77), 77)
    foreach ($frame in 0, 0x1000, 0x2000) { $lines += '    [ 1] 0x{0:x16} ({1}+0x{2:x8})' -f ($base + $Offset + $frame), $Module, ($Offset + $frame) }
    return @($lines + '==== end of crash report ====' | ForEach-Object { "$Prefix$_" })
}

$script:PathLine = '^(Logs|Summary|Failures|JSON|Failed suite log|Log): (.+)$'

function Remove-PathLines([string]$Text) { return (@($Text -split "`n" | Where-Object { $_.TrimEnd("`r") -notmatch $script:PathLine }) -join "`n") }

# Every path line of an output is a whole, absolute, existing path of this run and nothing else.
function Test-PathLines([string]$What, [string]$Output, [string]$Directory, [string[]]$Labels, [string]$SuiteLog = '') {
    $found = [ordered]@{}
    foreach ($line in Get-OutputLines $Output) { if ($line -match $script:PathLine) { $found[$Matches[1]] = $Matches[2] } }
    Check "${What}: the path lines are $($Labels -join ', ') (got $($found.Keys -join ', '))" (($found.Keys -join '|') -ceq ($Labels -join '|'))
    $names = @{ 'Summary' = 'summary.txt'; 'Failures' = 'failures.txt'; 'JSON' = 'summary.json'; 'Log' = 'validation.log' }
    $last = @(Get-OutputLines $Output | Where-Object { $_ })[-1]
    Check "${What}: the last line is the path of the whole log" ($last -ceq "Log: $(Join-Path $Directory 'validation.log')")
    foreach ($label in @($found.Keys)) {
        $expected = if ($label -eq 'Logs') { $Directory } elseif ($label -eq 'Failed suite log') { $SuiteLog } else { Join-Path $Directory $names[$label] }
        $kind = if ($label -eq 'Logs') { 'Container' } else { 'Leaf' }
        Check "${What}: $label is the whole path of an existing file or folder: $($found[$label])" ($found[$label] -ceq $expected -and
            [IO.Path]::IsPathFullyQualified($found[$label]) -and (Test-Path -LiteralPath $found[$label] -PathType $kind))
    }
}

function Get-Summary($Result) { Get-Content -LiteralPath (Join-Path $Result.Run.Directory 'summary.txt') -Raw }

$savedProgress = $env:SSF2T_PROGRESS
try {
    $env:SSF2T_PROGRESS = '0'

    # ---- Run folders ----
    $numbering = Join-Path $Work 'numbering'
    Check 'the first run folder is run_001' ((Split-Path (New-ValidationRunDirectory $numbering) -Leaf) -eq 'run_001')
    New-Item -ItemType Directory -Path (Join-Path $numbering 'run_007') | Out-Null
    Set-Content -LiteralPath (Join-Path $numbering 'run_007\summary.txt') -Value 'earlier'
    Check 'the next run folder follows the highest one' ((Split-Path (New-ValidationRunDirectory $numbering) -Leaf) -eq 'run_008')
    Check 'an earlier run is not touched' ((Get-Content -LiteralPath (Join-Path $numbering 'run_007\summary.txt')) -eq 'earlier')

    # ---- Exit codes and filters ----
    foreach ($case in @(@(0, 'PASS'), @(1, 'FAIL'), @(77, 'NOT RUN'), @(-1073741819, 'CRASH'), @(-1073740791, 'CRASH'), @(-2147483645, 'CRASH'), @(3, 'FAIL'))) {
        Check "exit code $($case[0]) is $($case[1])" ((Get-ValidationExitStatus $case[0]) -eq $case[1])
    }
    Check 'no filter selects everything' (Test-ValidationFilter @() 'a' 'b')
    Check 'a filter is a substring of the id, case ignored' (Test-ValidationFilter @('NetPlay') 'windows/netplay_state' 'x')
    Check 'a filter matches the name' (Test-ValidationFilter @('rollback') 'x' 'netplay Rollback')
    Check 'a wildcard covers the whole id' (Test-ValidationFilter @('windows/*state') 'windows/netplay_state' 'x')
    Check 'a wildcard is not a substring' (-not (Test-ValidationFilter @('netplay*') 'windows/netplay_state' 'x'))
    Check 'brackets in a filter are literal' (Test-ValidationFilter @('[x]') 'a[x]b' 'n')
    Check 'any of several filters selects' (Test-ValidationFilter @('zzz', 'state') 'netplay_state' 'x')
    Check 'a filter that matches nothing selects nothing' (-not (Test-ValidationFilter @('zzz') 'netplay_state' 'x'))

    # ---- Every status, the logs and the exit code ----
    $childPid = Join-Path $Work 'child.pid'
    $steps = @(
        New-FakeStep 'ok' "'out line'"
        New-FakeStep 'bad' "'FAIL: the synthetic assertion'; [Console]::Error.WriteLine('to stderr'); exit 3"
        New-FakeStep 'crash' '[Environment]::Exit(-1073741819)'
        New-FakeStep 'slow' "`$child = Start-Process -FilePath '$Pwsh' -ArgumentList '-NoProfile','-Command','Start-Sleep 60' -NoNewWindow -PassThru; `$child.Id | Set-Content -LiteralPath '$childPid'; Start-Sleep 60" @{ Timeout = 6 }
        New-ValidationStep -Id 'missing' -Name 'missing program' -File (Join-Path $Work 'no-such.exe')
        New-FakeStep 'blocked' "'never'" @{ Needs = 'bad' }
        New-FakeStep 'unmet' "'never'" @{ Precheck = { @{ Status = 'NOT RUN'; Detail = 'no fixture' } } }
        New-ValidationStep -Id 'block' -Name 'in-process block' -Run { param($step) 'from the block'; $step.Verdict = @{ Status = 'FAIL'; Detail = 'block verdict' } }
        New-ValidationStep -Id 'throws' -Name 'throwing block' -Run { throw 'synthetic exception' }
    )
    $result = Invoke-FakeRun $steps
    $status = @{}
    foreach ($step in $steps) { $status[$step.Id] = $step.Status }
    foreach ($case in @(@('ok', 'PASS'), @('bad', 'FAIL'), @('crash', 'CRASH'), @('slow', 'TIMEOUT'), @('missing', 'FAIL'), @('blocked', 'BLOCKED'),
            @('unmet', 'NOT RUN'), @('block', 'FAIL'), @('throws', 'FAIL'))) {
        Check "$($case[0]) is $($case[1]) (was $($status[$case[0]]))" ($status[$case[0]] -eq $case[1])
    }
    Check 'a run with failures exits 1' ($result.Code -eq 1)
    $summary = Get-Summary $result
    Check 'the summary says FAILED' ($summary.StartsWith('synthetic - Validation FAILED'))
    Check 'the summary gives the failure reason' ($summary.Contains('FAIL: the synthetic assertion'))
    Check 'the summary gives the log of the failed step' ($summary.Contains($steps[1].Log))
    $lines = Get-OutputLines $result.Output
    Check 'the terminal names the failure and the log folder' ($lines -contains '- bad: the synthetic assertion' -and $lines -contains "Logs: $($result.Run.Directory)")
    Check 'the terminal counts each status' (@('Completed: 7/9', 'Passed: 1', 'Failed: 4', 'Crashed: 1', 'Timed out: 1', 'Blocked: 1', 'Not run: 1' | Where-Object { $lines -cnotcontains $_ }).Count -eq 0)
    $report = Get-Content -LiteralPath (Join-Path $result.Run.Directory 'failures.txt') -Raw
    Check 'failures.txt has each failed step, its reason and its log' ($report.Contains($steps[1].Log) -and $report.Contains('FAIL: the synthetic assertion') -and
        $report.Contains($steps[3].Log) -and $report.Contains('synthetic exception'))
    Test-PathLines 'several failures' $result.Output $result.Run.Directory @('Logs', 'Summary', 'Failures', 'JSON', 'Log')
    Check 'the terminal does not repeat passing output' (-not $result.Output.Contains('out line'))
    $bad = Get-Content -LiteralPath $steps[1].Log -Raw
    foreach ($text in 'Command:', '-Command', 'Platform:  Windows', '[stderr] to stderr', 'Exit code: exit code 3 (0x00000003)', 'Duration:', 'Status:    FAIL') {
        Check "the step log holds '$text'" ($bad.Contains($text))
    }
    $all = Get-Content -LiteralPath (Join-Path $result.Run.Directory 'validation.log') -Raw
    Check 'validation.log holds the output of each step' ($all.Contains('[ok] out line') -and $all.Contains('[bad] [stderr] to stderr'))
    Check 'a block step logs its output' ((Get-Content -LiteralPath $steps[7].Log -Raw).Contains('from the block'))
    $left = if (Test-Path -LiteralPath $childPid) { Get-Process -Id ([int](Get-Content -LiteralPath $childPid)) -ErrorAction SilentlyContinue }
    Check 'a timeout stops the whole process tree' ((Test-Path -LiteralPath $childPid) -and -not $left)

    $result = Invoke-FakeRun @(New-FakeStep 'ok' "'fine'")
    Check 'a clean run exits 0 and says PASSED' ($result.Code -eq 0 -and (Get-Summary $result).StartsWith('synthetic - Validation PASSED'))
    Check 'a clean run ends with a smaller summary' ((Get-OutputLines $result.Output).Count -le 16 -and $result.Output -notmatch 'Failed|Crashed|Main failures')
    Check 'a clean run leaves no failures.txt, not even an older one' (-not (Test-Path -LiteralPath (Join-Path $result.Run.Directory 'failures.txt')) -and
        -not (Test-Path -LiteralPath (Join-Path $result.Run.Latest 'failures.txt')))

    $skipped = New-FakeStep 'left_out' "'never'"
    $steps = @((New-FakeStep 'ok' "'fine'"), $skipped)
    $console = [Console]::Out
    [Console]::SetOut([IO.StringWriter]::new())
    try {
        $run = New-Validation (Join-Path $Work 'runs') 'synthetic' 'synthetic run' 1
        foreach ($step in $steps) { Add-ValidationStep $run $step }
        Complete-ValidationStep $run $skipped 'SKIPPED' 'left out by -Filter'
        Invoke-ValidationSteps $run $steps
        $code = Complete-Validation $run 6>$null
    } finally { [Console]::SetOut($console) }
    Check 'a partial run exits 2' ($code -eq 2 -and $skipped.Status -eq 'SKIPPED')

    $result = Invoke-FakeRun @((New-FakeStep 'chatty' "'spoken'; [Console]::Error.WriteLine('muttered')")) -ShowVerbose
    Check '-Verbose shows the output and the result of each step' ($result.Output.Contains("spoken") -and $result.Output.Contains('[stderr] muttered') -and
        $result.Output -match '\[1/1\] PASS +chatty')

    # ---- -FailFast ----
    $never = Join-Path $Work 'never.txt'
    $steps = @(
        New-FakeStep 'proof' "'FAIL the defect that the counterproof put in'; 'the defect is detected'"
        New-ValidationStep -Id 'fixture' -Name 'no fixture' -File $Pwsh -Precheck { @{ Status = 'NOT RUN'; Detail = 'no fixture' } }
        New-FakeStep 'first_bad' "'FAIL: the first one'; exit 1" @{ Alone = $true }
        New-FakeStep 'later' "Set-Content -LiteralPath '$never' -Value x"
    )
    $result = Invoke-FakeRun $steps 1 -FailFast
    Check '-FailFast passes a counterproof and a missing fixture and stops at the first failure' ((@($steps | ForEach-Object { $_.Status }) -join ',') -eq 'PASS,NOT RUN,FAIL,NOT RUN')
    Check '-FailFast starts nothing after it' (-not (Test-Path -LiteralPath $never) -and $result.Code -eq 1)
    Check '-FailFast says why the rest did not run' ($steps[3].Detail -eq '-FailFast stopped the run after first_bad FAIL' -and $result.Output.Contains($steps[3].Detail))
    Check 'what -FailFast left out is no failure group' ($result.Output -match '- first_bad: the first one' -and $result.Output -notmatch 'steps not run|- later')
    $steps = @((New-FakeStep 'long' 'Start-Sleep 60'), (New-FakeStep 'proof_--defect=x' '[Environment]::Exit(-1073741819)'))
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $null = Invoke-FakeRun $steps 2 -FailFast
    Check '-FailFast stops what runs beside a crashed counterproof' ($steps[1].Status -eq 'CRASH' -and $steps[0].Status -eq 'NOT RUN' -and $watch.Elapsed.TotalSeconds -lt 40)

    # ---- Interruption ----
    $result = Invoke-FakeRun @((New-FakeStep 'running' 'Start-Sleep 60'), (New-FakeStep 'pending' "'never'")) -Interrupt
    Check 'an interrupted run exits 1' ($result.Code -eq 1 -and (Get-Summary $result).StartsWith('synthetic - Validation INTERRUPTED'))
    Check 'an interrupted run marks every step NOT RUN' (@($result.Run.Steps.Values | Where-Object Status -ne 'NOT RUN').Count -eq 0)

    # ---- A process that leaves its pipes held ----
    $holder = New-FakeStep 'holder' "`$info = [Diagnostics.ProcessStartInfo]::new('$Pwsh'); foreach (`$a in '-NoProfile','-Command','Start-Sleep 25') { `$info.ArgumentList.Add(`$a) }; `$info.UseShellExecute = `$false; `$null = [Diagnostics.Process]::Start(`$info); 'parent done'" @{ Timeout = 60 }
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $result = Invoke-FakeRun @($holder) -PipeGrace 2
    Check 'a finished step does not wait for a pipe its child keeps open' ($holder.Status -eq 'PASS' -and $watch.Elapsed.TotalSeconds -lt 20)

    # ---- Parallel and exclusive steps ----
    # Each fake marks its start and end in one file; with -Meet it also waits for the other one to have started.
    $marker = {
        param($name, $meet)
        $wait = if ($meet) { "for (`$i = 0; `$i -lt 200 -and -not ((Get-Marks) -contains 'start $meet'); `$i++) { Start-Sleep -Milliseconds 100 }" } else { 'Start-Sleep -Milliseconds 1200' }
        "`$m = [Threading.Mutex]::new(`$false, 'ssf2t-validation-order'); function Add-Mark(`$t) { `$null = `$m.WaitOne(); [IO.File]::AppendAllText('$Work\order.txt', `$t + ""`n""); `$m.ReleaseMutex() }; function Get-Marks { `$null = `$m.WaitOne(); [IO.File]::ReadAllLines('$Work\order.txt'); `$m.ReleaseMutex() }; Add-Mark 'start $name'; $wait; Add-Mark 'end $name'"
    }
    $readOrder = { @(Get-Content -LiteralPath "$Work\order.txt"); Remove-Item -LiteralPath "$Work\order.txt" }
    $null = Invoke-FakeRun @((New-FakeStep 'a' (& $marker 'a' 'b')), (New-FakeStep 'b' (& $marker 'b' 'a'))) 2
    $order = @(& $readOrder)
    Check "two steps run at once with two jobs ($($order -join ', '))" ($order[0] -like 'start *' -and $order[1] -like 'start *')
    $null = Invoke-FakeRun @((New-FakeStep 'a' (& $marker 'a')), (New-FakeStep 'b' (& $marker 'b'))) 1
    $order = @(& $readOrder)
    Check "one job runs them in order ($($order -join ', '))" (($order -join ',') -eq 'start a,end a,start b,end b')
    $null = Invoke-FakeRun @((New-FakeStep 'a' (& $marker 'a')), (New-FakeStep 'b' (& $marker 'b') @{ Alone = $true }), (New-FakeStep 'c' (& $marker 'c'))) 4
    $order = @(& $readOrder)
    Check "a step marked Alone never shares the machine ($($order -join ', '))" (($order -join ',') -eq 'start a,end a,start b,end b,start c,end c')

    # ---- Earlier results, the time limit and the places of the machine ----
    # Each run adds what it really started to one file.
    $started = Join-Path $Work 'started.txt'
    function New-CountedStep([string]$Id, [string]$Code = '', [hashtable]$Extra = @{}) {
        New-ValidationStep -Id $Id -Name "fake $Id" -File $env:ComSpec -Directory $Work @Extra `
            -Arguments @('/d', '/c', (@("echo $Id>>started.txt", $Code | Where-Object { $_ }) -join '& '))
    }
    function Invoke-KeyedRun([string]$In, [object[]]$Steps, [hashtable]$Keys = @{}, [switch]$Resume, [double]$Limit = 0, [string[]]$Changed = @(), [int]$Jobs = 1) {
        [IO.File]::WriteAllText($started, '')
        $console = [Console]::Out
        $captured = [IO.StringWriter]::new()
        [Console]::SetOut($captured)
        try {
            $run = New-Validation $In 'synthetic' 'synthetic run' $Jobs
            $run.Resume = [bool]$Resume
            $run.Limit = $Limit
            $run.ResumeCommand = 'the command -Resume'
            $run.KeyOf = { param($step) $Keys[$step.Id] }.GetNewClosure()
            $run.ChangedKeys = { $Changed }.GetNewClosure()
            foreach ($step in $Steps) { Add-ValidationStep $run $step }
            Invoke-ValidationSteps $run $Steps
            $code = Complete-Validation $run
        } finally { [Console]::SetOut($console) }
        $json = Get-Content -LiteralPath (Join-Path $run.Directory 'summary.json') -Raw | ConvertFrom-Json
        $outcome = @{}
        foreach ($step in $json.steps) { $outcome[$step.id] = $step.outcome }
        return @{ Run = $run; Code = $code; Output = $captured.ToString(); Json = $json; Outcome = $outcome; Started = ([IO.File]::ReadAllText($started) -replace '\s+', ' ').Trim() }
    }
    # What a resumed run gets wrong; nothing with the real functions.
    function Get-ResumeFaults([string]$Name) {
        $in = Join-Path $Work "resume-$Name"
        $keys = @{ good = 'program=1;library=1'; changed = 'program=1;library=1'; bad = 'program=1'; broken = 'program=1'; touched = 'program=1' }
        $plan = { param($Bad = 'exit 1', $Broken = 'exit -1073741819') @((New-CountedStep 'good'), (New-CountedStep 'changed'), (New-CountedStep 'keyless'), (New-CountedStep 'bad' $Bad), (New-CountedStep 'broken' $Broken), (New-CountedStep 'touched')) }
        $first = Invoke-KeyedRun $in (& $plan) $keys -Changed 'touched'
        # A run that was killed leaves half a line.
        [IO.File]::AppendAllText((Join-Path $in 'evidence.jsonl'), '{"id":"|bad","key":"program=1","ru')
        $keys.changed = 'program=1;library=2'
        $second = Invoke-KeyedRun $in (& $plan '' '') $keys -Resume
        if ($second.Started -ne 'changed keyless bad broken touched') { "a resumed run starts '$($second.Started)'" }
        if ($second.Outcome['good'] -ne 'REUSED' -or $second.Outcome['bad'] -ne 'PASS') { "good is $($second.Outcome['good']), bad is $($second.Outcome['bad'])" }
        if ($second.Json.steps[0].from -ne 'run_001' -or $second.Json.totals.reused -ne 1 -or $second.Code -ne 0) { "good comes from '$($second.Json.steps[0].from)', $($second.Json.totals.reused) reused, exit $($second.Code)" }
        if (-not (Get-OutputLines $second.Output).Contains('  reused from earlier runs: 1')) { 'the terminal does not tell a reused result' }
        $log = Get-Content -LiteralPath (Join-Path $second.Run.Directory 'validation.log') -Raw
        if (-not $log.Contains('[changed] runs again: library changed since run_001')) { 'the log does not say why a step runs again' }
        $third = Invoke-KeyedRun $in (& $plan '' '') $keys -Resume
        if ($third.Started -ne 'keyless') { "a run with nothing new starts '$($third.Started)'" }
        $null = Invoke-KeyedRun $in @(New-CountedStep 'good' 'exit 1') $keys
        $fifth = Invoke-KeyedRun $in (& $plan '' '') $keys -Resume
        if ($fifth.Started -ne 'good keyless') { "after a failure of good, a resumed run starts '$($fifth.Started)'" }
        $all = Invoke-KeyedRun $in (& $plan '' '') $keys
        if ($all.Started -ne 'good changed keyless bad broken touched') { "a run without -Resume starts '$($all.Started)'" }
    }
    $faults = @(Get-ResumeFaults 'healthy')
    Check "-Resume runs what failed, changed or has no result, and nothing else: $($faults -join '; ')" (-not $faults.Count)
    foreach ($defect in @(
            @('a failure kept as a result', { function Save-ValidationResult($V, $Step) { if (-not $Step.Reused -and $Step.Key) { Write-ValidationEvidence $V $Step $Step.Key } }; Get-ResumeFaults 'failures-kept' }),
            @('a failure that leaves the earlier result', { function Save-ValidationResult($V, $Step) { if (-not $Step.Reused -and $Step.Key -and $Step.Status -eq 'PASS') { Write-ValidationEvidence $V $Step $Step.Key } }; Get-ResumeFaults 'failure-forgotten' }),
            @('results of files that changed meanwhile', { function Remove-ValidationStaleResults($V) { }; Get-ResumeFaults 'stale-kept' }),
            @('a reused result shown as run', { function Get-ValidationOutcome($V, $Step) { $Step.Status }; Get-ResumeFaults 'shown-as-run' }))) {
        Check "counterproof: $($defect[0]) is caught" (@(& $defect[1]).Count -gt 0)
    }

    $in = Join-Path $Work 'limit'
    New-Item -ItemType Directory -Path $in | Out-Null
    Set-Content -LiteralPath (Join-Path $in 'timings.json') -Value '{"schema":1,"steps":{"|long":[500],"|short":[1]}}'
    $keys = @{ short = 'a=1'; long = 'a=1'; after = 'a=1' }
    $plan = { @((New-CountedStep 'long'), (New-CountedStep 'after' '' @{ Needs = 'long' }), (New-CountedStep 'short')) }
    $limited = Invoke-KeyedRun $in (& $plan) $keys -Limit 100
    Check "a step that would not end in time does not start, nor what needs it ($($limited.Started))" ($limited.Started -eq 'short' -and
        $limited.Outcome['long'] -eq 'PENDING' -and $limited.Outcome['after'] -eq 'PENDING' -and $limited.Outcome['short'] -eq 'PASS')
    $lines = Get-OutputLines $limited.Output
    Check 'a run out of time is INCOMPLETE, never passed, and says how to go on' ($limited.Code -eq 1 -and $limited.Json.result -eq 'INCOMPLETE' -and
        $lines -contains 'Continue: the command -Resume' -and $lines -contains '  pending: 2' -and $lines[-1] -eq "Log: $(Join-Path $limited.Run.Directory 'validation.log')")
    $resumed = Invoke-KeyedRun $in (& $plan) $keys -Limit 1000 -Resume
    Check "the next run goes on where it stopped ($($resumed.Started))" ($resumed.Started -eq 'long after' -and $resumed.Code -eq 0 -and $resumed.Outcome['short'] -eq 'REUSED')
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $stopped = Invoke-KeyedRun (Join-Path $Work 'stopped') @((New-CountedStep 'endless' 'ping -n 61 127.0.0.1 >nul'), (New-CountedStep 'later')) @{ endless = 'a=1'; later = 'a=1' } -Limit 4
    Check "what runs at the limit is stopped ($([int]$watch.Elapsed.TotalSeconds) s)" ($watch.Elapsed.TotalSeconds -lt 30 -and $stopped.Code -eq 1 -and $stopped.Json.result -eq 'INCOMPLETE' -and
        $stopped.Outcome['endless'] -eq 'CANCELLED' -and $stopped.Outcome['later'] -eq 'PENDING' -and $stopped.Started -eq 'endless')
    $again = Invoke-KeyedRun (Join-Path $Work 'stopped') @((New-CountedStep 'endless'), (New-CountedStep 'later')) @{ endless = 'a=1'; later = 'a=1' } -Resume
    Check 'neither a stopped nor a pending step counts as passed' ($again.Started -eq 'endless later')

    # The same file name in the temporary folder, at the same time.
    $claim = { param($Own, $Other)
        "`$file = Join-Path ([IO.Path]::GetTempPath()) 'ssf2t_shared_name.txt'; if (Test-Path -LiteralPath `$file) { 'FAIL: taken'; exit 1 }; Set-Content -LiteralPath `$file -Value $Own; " +
        "Set-Content -LiteralPath '$Work\claim-$Own' -Value ([IO.Path]::GetTempPath()); for (`$i = 0; `$i -lt 200 -and -not (Test-Path -LiteralPath '$Work\claim-$Other'); `$i++) { Start-Sleep -Milliseconds 100 }; " +
        "if ((Get-Content -LiteralPath `$file) -ne '$Own') { 'FAIL: changed'; exit 1 }" }
    $side = @((New-FakeStep 'one' (& $claim 'one' 'two')), (New-FakeStep 'two' (& $claim 'two' 'one')))
    $null = Invoke-FakeRun $side 2
    $folders = @(Get-Content -LiteralPath "$Work\claim-one", "$Work\claim-two")
    Check "each step has a temporary folder of its own ($($folders -join ', '))" ($side[0].Status -eq 'PASS' -and $side[1].Status -eq 'PASS' -and $folders[0] -ne $folders[1])
    Check 'the temporary folders of the steps are removed' (-not @($folders | Where-Object { Test-Path -LiteralPath $_ }).Count)
    Remove-Item -LiteralPath "$Work\claim-one", "$Work\claim-two"
    $shared = @(& { function New-ValidationTemp($V) { [IO.Path]::GetTempPath() }; function Remove-ValidationTemp($Job) { }
            $steps = @((New-FakeStep 'one' (& $claim 'one' 'two')), (New-FakeStep 'two' (& $claim 'two' 'one')))
            $null = Invoke-FakeRun $steps 2
            $steps | ForEach-Object Status })
    Remove-Item -LiteralPath (Join-Path ([IO.Path]::GetTempPath()) 'ssf2t_shared_name.txt') -ErrorAction SilentlyContinue
    Check "counterproof: steps that share the temporary folder are caught ($($shared -join ', '))" ($shared -contains 'FAIL')

    $null = Invoke-FakeRun @((New-FakeStep 'a' (& $marker 'a' 'c') @{ Lane = 'x' }), (New-FakeStep 'b' (& $marker 'b') @{ Lane = 'x' }), (New-FakeStep 'c' (& $marker 'c' 'a'))) 3
    $order = @(& $readOrder)
    Check "steps of one lane take turns beside the others ($($order -join ', '))" ($order.IndexOf('start b') -gt $order.IndexOf('end a') -and $order.IndexOf('start c') -lt $order.IndexOf('end a'))
    foreach ($case in @(@(32, 24, 8), @(32, 9, 4), @(32, 2, 1), @(64, 64, 8), @(8, 32, 2), @(6, 32, 2), @(2, 32, 1))) {
        $places = Get-ValidationJobs $case[0] $case[1]
        Check "$($case[0]) processors and $($case[1]) GB run $($case[2]) steps at once (was $places)" ($places -eq $case[2])
    }
    foreach ($case in @(@(8, 2, 2), @(4, 2, 1), @(1, 2, 1), @(8, 1, 1), @(16, 2, 2))) {
        $weight = Get-ValidationWeight @{ Jobs = $case[0] } @{ Weight = $case[1] }
        Check "of $($case[0]) places a step of weight $($case[1]) takes $($case[2]) (was $weight)" ($weight -eq $case[2])
    }
    $order = @(Get-ValidationOrder @{ Scope = ''; History = @{ '|short' = @(1); '|long' = @(50); '|alone' = @(500) } } @(
            (New-FakeStep 'alone' '' @{ Alone = $true }), (New-FakeStep 'short' ''), (New-FakeStep 'long' '' @{ Data = @{ Requires = @('base') } }), (New-FakeStep 'base' '' @{ Alone = $true })) | ForEach-Object Id)
    Check "what others need starts first, then the longest, then what runs alone ($($order -join ', '))" (($order -join ',') -eq 'base,long,short,alone')

    $console = [Console]::Out
    [Console]::SetOut([IO.StringWriter]::new())
    try {
        $in = Join-Path $Work 'remote'
        $ids = 'same', 'other', 'edited', 'forged', 'late', 'stopped', 'lost'
        New-Item -ItemType Directory -Path $in | Out-Null
        foreach ($id in $ids | Where-Object { $_ -ne 'lost' }) { foreach ($stream in 'out', 'err') { [IO.File]::WriteAllText((Join-Path $in "$id.$stream"), '') } }
        $outcomes = foreach ($turn in 1, 2) {
            $run = New-Validation $in 'synthetic' 'synthetic remote' 1
            $run.Resume = $true
            foreach ($id in $ids) { Add-ValidationStep $run (New-ValidationStep -Id "linux/$id" -Name $id -Platform 'Linux' -External) }
            $said = @($ids | ForEach-Object { "@@KEY $_ a=$(if ($_ -eq 'other') { $turn } else { 1 })" })
            $said += if ($turn -eq 1) {
                @('same', 'other', 'edited', 'lost' | ForEach-Object { "@@BEGIN $_"; "@@END $_|PASS|0|3|" }) + '@@UNKEY edited' + '@@REUSED forged' + '@@END forged|FAIL|1|1|' +
                '@@END late|NOT RUN||0|PENDING: no time' + '@@BEGIN stopped' + '@@END stopped|NOT RUN||2|CANCELLED: no time'
            } else { @($ids | ForEach-Object { "@@REUSED $_"; "@@END $_|FAIL|1|1|" }) }
            foreach ($line in $said) { Read-ValidationRemoteLine $run $line 'linux/' $in 'Linux suites' }
            $null = Complete-Validation $run
            ($run.Steps.Values | ForEach-Object Outcome) -join ','
        }
    } finally { [Console]::SetOut($console) }
    Check "results of the other system are kept, used again and taken back in the same way ($($outcomes -join ' / '))" (($outcomes -join ' / ') -eq
        'PASS,PASS,PASS,FAIL,PENDING,CANCELLED,FAIL / REUSED,FAIL,FAIL,FAIL,FAIL,FAIL,FAIL')

    # ---- summary.json and latest ----
    $reports = Join-Path $Work 'reports'
    $console = [Console]::Out
    [Console]::SetOut([IO.StringWriter]::new())
    try {
        $runs = foreach ($outcome in 'exit 0', "'main.cpp(3): error C2065: x'; exit 1") {
            $run = New-Validation $reports 'synthetic' 'synthetic run' 1
            $run.Commit = 'abc1234'
            $step = New-FakeStep 'only' $outcome
            Add-ValidationStep $run $step
            Invoke-ValidationSteps $run @($step)
            $null = Complete-Validation $run 6>$null
            $run
        }
    } finally { [Console]::SetOut($console) }
    $json = Get-Content -LiteralPath (Join-Path $runs[1].Directory 'summary.json') -Raw | ConvertFrom-Json
    Check 'summary.json gives the result, commit and totals' ($json.result -eq 'FAILED' -and $json.commit -eq 'abc1234' -and $json.totals.total -eq 1 -and $json.totals.FAIL -eq 1)
    Check 'summary.json describes each step' ($json.steps[0].id -eq 'only' -and $json.steps[0].status -eq 'FAIL' -and $json.steps[0].exitCode -eq 1 -and
        $json.steps[0].log -eq $runs[1].Steps['only'].Log -and $json.steps[0].failures.Count -eq 1)
    Check 'summary.json lists compile errors' ($json.compileErrors.Count -eq 1 -and $json.compileErrors[0].place -eq 'main.cpp(3)' -and $json.compileErrors[0].results[0] -eq 'only')
    foreach ($name in 'summary.txt', 'summary.json', 'validation.log') {
        Check "latest holds the newest $name" ((Get-FileHash (Join-Path $reports "latest\$name")).Hash -eq (Get-FileHash (Join-Path $runs[1].Directory $name)).Hash)
    }
    Check 'latest does not replace the numbered runs' ((Split-Path $runs[1].Directory -Leaf) -eq 'run_002' -and (Test-Path -LiteralPath (Join-Path $runs[0].Directory 'summary.json')))

    # ---- Estimated time left ----
    $eta = Join-Path $Work 'eta'
    New-Item -ItemType Directory -Path $eta | Out-Null
    Set-Content -LiteralPath (Join-Path $eta 'timings.json') -Value '{"schema":1,"steps":{"|a":[90],"|b":[10,90,95],"|c":[60],"|host":[900],"|r":[60]}}'
    function Get-FakeEta([object[]]$Steps, [int]$Jobs = 2) {
        $console = [Console]::Out
        [Console]::SetOut([IO.StringWriter]::new())
        try {
            $run = New-Validation $eta 'synthetic' 'synthetic run' $Jobs
            foreach ($step in $Steps) { Add-ValidationStep $run $step }
            $text = Format-ValidationEta $run
            $run.Log.Dispose()
        } finally { [Console]::SetOut($console) }
        return $text
    }
    $text = Get-FakeEta @(New-FakeStep 'new' "'x'")
    Check "no history and nothing finished is calculating ($text)" ($text -eq 'calculating')
    $text = Get-FakeEta @((New-FakeStep 'a' "'x'"), (New-FakeStep 'b' "'x'"))
    Check "parallel steps share the jobs ($text)" ($text -eq '01:30')
    $text = Get-FakeEta @((New-FakeStep 'a' "'x'"), (New-FakeStep 'c' "'x'" @{ Alone = $true }))
    Check "a step marked Alone adds its whole time ($text)" ($text -eq '02:30')
    $finishedStep = New-FakeStep 'done' "'x'"
    $finishedStep.Status = 'PASS'
    $finishedStep.Seconds = 300
    $text = Get-FakeEta @($finishedStep, (New-FakeStep 'c' "'x'"), (New-FakeStep 'new' "'x'")) 1
    Check "an estimate mostly without history says so ($text)" ($text -eq '06:00 (low confidence)')
    $late = New-FakeStep 'r' "'x'"
    $late.Clock = [pscustomobject]@{ Elapsed = [TimeSpan]::FromSeconds(200) }
    $text = Get-FakeEta @($late)
    Check "an overdue step still has time left ($text)" ($text -eq '00:30')
    $hostStep = New-ValidationStep -Id 'host' -Name 'host' -File 'wsl.exe' -Distro 'x' -OnLine { } -Alone
    $text = Get-FakeEta @($hostStep, (New-ValidationStep -Id 'c' -Name 'remote' -External)) 1
    Check "a runner of another system is not counted twice ($text)" ($text -eq '01:00')

    $console = [Console]::Out
    [Console]::SetOut([IO.StringWriter]::new())
    try {
        foreach ($pass in 1..9) {
            $run = New-Validation $eta 'synthetic' 'synthetic run' 1
            $steps = @((New-FakeStep 'kept' "'x'"), (New-FakeStep 'broken' "'x'"))
            foreach ($step in $steps) { Add-ValidationStep $run $step }
            Complete-ValidationStep $run $steps[0] 'PASS' '' 0 $pass
            Complete-ValidationStep $run $steps[1] 'FAIL' 'synthetic' 1 $pass
            $null = Complete-Validation $run 6>$null
        }
    } finally { [Console]::SetOut($console) }
    $stored = Read-ValidationHistory (Join-Path $eta 'timings.json')
    Check 'the last eight passing durations are kept' (($stored['|kept'] -join ',') -eq '2,3,4,5,6,7,8,9')
    Check 'a failed step leaves no duration' (-not $stored.ContainsKey('|broken'))
    Set-Content -LiteralPath (Join-Path $eta 'timings.json') -Value 'not json'
    $text = Get-FakeEta @(New-FakeStep 'a' "'x'")
    Check "a damaged history file counts as none ($text)" ($text -eq 'calculating')

    # ---- Progress ----
    $env:SSF2T_PROGRESS = '1'
    $console = [Console]::Out
    $drawn = [IO.StringWriter]::new()
    [Console]::SetOut($drawn)
    try {
        $run = New-Validation (Join-Path $Work 'runs') 'synthetic' 'synthetic run' 1
        $run.ConsoleSize = @(100, 30)
        $steps = @((New-FakeStep 'windows/one' "'x'"), (New-FakeStep 'windows/two' "'x'"), (New-FakeStep 'left_out' "'x'"))
        foreach ($step in $steps) { Add-ValidationStep $run $step }
        Complete-ValidationStep $run $steps[2] 'SKIPPED' 'left out by -Filter'
        Set-ValidationStage $run 'Checks'
        $steps[1].Clock = [Diagnostics.Stopwatch]::StartNew()
        Complete-ValidationStep $run $steps[0] 'PASS'
        $lines = @(Get-ValidationProgressLines $run)
        $narrow = @(Get-ValidationProgressLines $run 20)
        $many = foreach ($id in 'windows/three', 'linux/four', 'five') { $extra = New-FakeStep $id "'x'"; $extra.Clock = [Diagnostics.Stopwatch]::StartNew(); Add-ValidationStep $run $extra; $extra }
        $crowded = @(Get-ValidationProgressLines $run)[5], @(Get-ValidationProgressLines $run 22)[5]
        foreach ($extra in $many) { $run.Steps.Remove($extra.Id) }
        Write-ValidationProgress $run -Force
        Complete-ValidationStep $run $steps[1] 'FAIL' 'synthetic'
        Write-ValidationProgress $run -Force
        $run.Drawn = @(60, 0, 39)
        $rewind = Get-ValidationRewind $run 40
        $null = Complete-Validation $run 6>$null
    } finally { [Console]::SetOut($console) }
    Check 'the progress area names the run and its platforms' ($lines[0] -eq 'synthetic - Validation' -and $lines[1] -match '^Run \d{3} \| Windows$' -and $lines[2] -eq '')
    Check 'the progress area has a bar with the percentage of the selected steps' ($lines[3] -eq ('[' + ('=' * 15) + ('-' * 15) + '] 50%'))
    Check 'the progress area shows stage, running, counts, elapsed and ETA' (
        $lines[4] -eq 'Stage: Checks' -and $lines[5] -eq 'Running: two' -and $lines[6] -eq 'Completed: 1/2' -and
        $lines[7] -eq 'Passed: 1 | Failed: 0 | Crashed: 0' -and $lines[8] -match '^Elapsed: \d\d:\d\d \| ETA: \S' -and $lines.Count -eq 9)
    Check "several running steps share one line ($($crowded -join ' / '))" ($crowded[0] -eq 'Running: two, three, four, +1' -and $crowded[1] -eq 'Running: two, +3')
    Check "a narrow terminal keeps every line inside it ($($narrow -join ' / '))" (@($narrow | Where-Object { $_.Length -gt 20 }).Count -eq 0 -and $narrow[7] -match '1\D+0\D+0' -and $narrow[3].EndsWith('50%'))
    Check 'the area is redrawn in place' ($drawn.ToString().Contains("$([char]27)[9A"))
    Check 'the failure counter turns red' ($drawn.ToString().Contains("$([char]27)[31mFailed: 1$([char]27)[0m"))
    Check 'a window made narrower is redrawn over its wrapped lines' ($rewind -eq "$([char]27)[4A`r")
    $env:SSF2T_PROGRESS = '0'

    # ---- A run like run_033: 428 steps, 13 failures, 68 crashes of one kind ----
    function New-GateSteps([switch]$Clean) {
        $defects = @('') + @(1..16 | ForEach-Object { "_defect-$_" })
        $shared = @('parity_static', 'roster_cells', 'online_setting', 'achievement', 'log_filter', 'lifecycle')
        foreach ($platform in 'windows', 'linux') {
            foreach ($image in 'base013', 'tu023') {
                $offset = if ($image -eq 'base013') { 0x2cbb45f } else { 0x2dbb45f }
                foreach ($defect in $defects) {
                    $id = "$platform/select_screen_$image$defect"
                    if ($Clean) { New-ScriptedStep $id 'PASS' @('  caught a grid that stays', 'FAIL is what the defect looks like', 'the defect is detected') 0; continue }
                    $exception, $prefix = if ($platform -eq 'linux') { 'SIGSEGV (0xb)', '[stderr] ' } else { 'ACCESS_VIOLATION (0xc0000005)', '2026-12-23 21:53:01.042 C system     t91404 ' }
                    New-ScriptedStep $id 'CRASH' (New-CrashReport 'select_screen_tests' $offset '0x00000006' $exception $prefix) $(if ($platform -eq 'linux') { 139 } else { -1073741819 })
                }
            }
            foreach ($suite in $shared) {
                if ($Clean) { New-ScriptedStep "$platform/$suite"; continue }
                $folder = if ($platform -eq 'linux') { '../../../tests' } else { 'S:/repos/port/tests' }
                New-ScriptedStep "$platform/$suite" 'FAIL' @("FAIL $folder/$($suite)_tests.cpp:86  !Has(exit, `"$suite`")", '86 checks, 1 failures') 1 'exit code 1 (0x00000001)'
            }
            foreach ($number in 1..$(if ($platform -eq 'linux') { 174 } else { 173 })) { New-ScriptedStep "$platform/passing_$number" }
        }
        if ($Clean) { New-ScriptedStep 'windows/launcher_lifecycle' } else {
            New-ScriptedStep 'windows/launcher_lifecycle' 'FAIL' @('  FAIL restart: the game keeps running without the launcher') 1 'exit code 1 (0x00000001)' }
    }
    $plain = @('Logs', 'Summary', 'JSON', 'Log')
    $longest = 0
    foreach ($size in @(120, 30), @(80, 25), @(42, 14), @(30, 6)) {
        $gate = @(New-GateSteps)
        $result = Invoke-ScriptedRun $gate $size
        $screen = Get-FakeScreen ("earlier 1`nearlier 2`n" + (Remove-PathLines $result.Output)) $size[0] $size[1]
        Test-PathLines "run_033, $($size[0]) columns" $result.Output $result.Run.Directory @('Logs', 'Summary', 'Failures', 'JSON', 'Log')
        $where = "$($size[0]) columns"
        Check "run_033, ${where}: 428 steps, 347 passed, 13 failed, 68 crashed" ($gate.Count -eq 428 -and
            @('Completed: 428/428', 'Passed: 347', 'Failed: 13', 'Crashed: 68' | Where-Object { $screen.Rows -cnotcontains $_ }).Count -eq 0)
        Check "run_033, ${where}: no line wraps" ($screen.Wraps -eq 0)
        Check "run_033, ${where}: only the summary stays, after what the terminal held before ($($screen.Rows.Count - 2) lines)" (
            $screen.Rows[0] -eq 'earlier 1' -and $screen.Rows[1] -eq 'earlier 2' -and $screen.Rows[2] -eq (Get-ValidationFit 'SSF2T VALIDATION FAILED' ($size[0] - 1)) -and $screen.Rows.Count -le 27)
        $longest = [Math]::Max($longest, $screen.Rows.Count - 2)
        if ($size[0] -eq 120) {
            Check 'run_033: the 68 crashes are one group, first, with the guest address' ($screen.Rows -ccontains '- select_screen: 68 crashes, guest read 0x00000006 (similar symptoms)')
            Check 'run_033: one suite that fails the same check on both platforms is one group' ($screen.Rows -ccontains '- roster_cells: 2 failures, roster_cells_tests.cpp:86 !Has(exit, "roster_cells")')
            Check 'run_033: five groups and the count of the others' (@($screen.Rows -like '- *').Count -eq 6 -and $screen.Rows -ccontains '- 3 additional failure groups')
            Check 'run_033: the counters turned red in place' ($result.Output -match "$([char]27)\[31mFailed: \d+$([char]27)\[0m \| $([char]27)\[31mCrashed: \d+$([char]27)\[0m")
            Check 'run_033: every individual log is kept' (@($gate | Where-Object { -not (Test-Path -LiteralPath $_.Log) }).Count -eq 0)
            $report = Get-Content -LiteralPath (Join-Path $result.Run.Directory 'failures.txt') -Raw
            Check 'run_033: failures.txt lists every failed step' (@($gate | Where-Object { $_.Status -ne 'PASS' -and -not $report.Contains($_.Log) }).Count -eq 0)
            Check 'run_033: failures.txt keeps the two stacks apart' ([regex]::Matches($report, '(?m)^    Stack: .*\(34 steps\)\r?$').Count -eq 2)
            $json = Get-Content -LiteralPath (Join-Path $result.Run.Directory 'summary.json') -Raw | ConvertFrom-Json
            Check 'run_033: summary.json has the real counts and the groups' ($json.totals.CRASH -eq 68 -and $json.totals.FAIL -eq 13 -and $json.groups.Count -eq 8 -and
                $json.groups[0].count -eq 68 -and -not $json.groups[0].confirmed -and $json.groups[1].confirmed)
        }
    }
    $result = Invoke-ScriptedRun @(New-GateSteps)
    $lines = Get-OutputLines $result.Output
    Check "run_033, redirected: short plain text ($($lines.Count) lines)" ($lines.Count -le 35 -and -not $result.Output.Contains([char]27) -and -not $result.Output.Contains("`b"))
    Check 'run_033, redirected: no line twice' (@($lines | Where-Object { $_ -and $_ -notlike 'Stage: *' } | Group-Object | Where-Object Count -gt 1).Count -eq 0)
    Check 'run_033, redirected: nothing of a crash report or a counterproof' ($result.Output -cnotmatch 'crash report|registers|backtrace|exception:|scripted (windows|linux)|FAIL ')
    $listed = Invoke-ScriptedRun @(New-GateSteps) -ShowFailures
    $shown = Get-OutputLines $listed.Output
    Check '-ShowFailures lists each failed step once, after the summary' (@($shown -clike 'CRASH  *').Count -eq 68 -and @($shown -clike 'FAIL  *').Count -eq 13 -and
        [Array]::IndexOf($shown, 'Failures:') -gt [Array]::IndexOf($shown, "JSON: $(Join-Path $listed.Run.Directory 'summary.json')") -and
        @($shown | Where-Object { $_ })[-1] -ceq "Log: $(Join-Path $listed.Run.Directory 'validation.log')")
    $logs = @($shown -like '      *' | ForEach-Object { $_.Trim() })
    Check '-ShowFailures gives each log as a whole path' ($logs.Count -eq 81 -and @($logs | Where-Object {
                -not [IO.Path]::IsPathFullyQualified($_) -or -not (Test-Path -LiteralPath $_ -PathType Leaf) }).Count -eq 0)
    $result = Invoke-ScriptedRun @(New-GateSteps -Clean) @(100, 30)
    Test-PathLines 'the gate that passes' $result.Output $result.Run.Directory $plain
    $clean = Get-FakeScreen (Remove-PathLines $result.Output) 100 30
    Check "a gate that passes ends in $($clean.Rows.Count) lines" ($result.Code -eq 0 -and $clean.Rows.Count -le 12 -and $clean.Rows[0] -eq 'SSF2T VALIDATION PASSED' -and
        $clean.Rows -ccontains 'Windows: PASSED' -and $clean.Rows -ccontains 'Linux: PASSED')
    Write-Host "run_033 again: at most $longest lines stay on a terminal, $($lines.Count) when redirected; all passing: $($clean.Rows.Count)"

    # ---- What is one failure and what is not ----
    function Get-Groups([object[]]$Steps) { return @(Get-ValidationGroups (Invoke-ScriptedRun $Steps).Run) }
    $violation = -1073741819
    $groups = @(Get-Groups @((New-ScriptedStep 'windows/a' 'CRASH' (New-CrashReport 'a.exe' 0x1000) $violation), (New-ScriptedStep 'windows/a_--defect=x' 'CRASH' (New-CrashReport 'a.exe' 0x1000) $violation)))
    Check 'the same stack at other load addresses is one confirmed failure' ($groups.Count -eq 1 -and $groups[0].Confirmed -and $groups[0].Text -eq 'invalid memory access in a.exe+0x00001000')
    $groups = @(Get-Groups @((New-ScriptedStep 'windows/a' 'CRASH' (New-CrashReport 'a.exe' 0x1000) $violation), (New-ScriptedStep 'windows/a_--defect=x' 'CRASH' (New-CrashReport 'a.exe' 0x5000) $violation)))
    Check 'one exit code at two places is two failures' ($groups.Count -eq 2)
    $groups = @(Get-Groups @((New-ScriptedStep 'windows/a' 'CRASH' (New-CrashReport 'a.exe' 0x1000 '0x00000006') $violation), (New-ScriptedStep 'windows/a_--defect=x' 'CRASH' (New-CrashReport 'a.exe' 0x1000 '0x00000010') $violation)))
    Check 'two guest addresses are two failures' ($groups.Count -eq 2)
    $groups = @(Get-Groups @((New-ScriptedStep 'windows/a' 'CRASH' @('starting') $violation), (New-ScriptedStep 'windows/b' 'CRASH' @('starting') $violation)))
    Check 'one exit code in two suites is two failures' ($groups.Count -eq 2)
    $groups = @(Get-Groups @((New-ScriptedStep 'windows/a_base013' 'CRASH' @('step 7') $violation), (New-ScriptedStep 'windows/a_tu023' 'CRASH' @('step 7') $violation)))
    Check 'crashes without a report are only alike' ($groups.Count -eq 1 -and -not $groups[0].Confirmed)
    $groups = @(Get-Groups @((New-ScriptedStep 'windows/a_base013' 'FAIL' @() 1 'exit code 1 (0x00000001)'), (New-ScriptedStep 'windows/a_tu023' 'FAIL' @() 1 'exit code 1 (0x00000001)')))
    Check 'an exit code alone groups nothing' ($groups.Count -eq 2)
    $groups = @(Get-Groups @(New-ScriptedStep 'windows/a_base013_x' 'FAIL' @('  FAIL an expected one', '  caught it', 'the defect went unnoticed') 1))
    Check "a counterproof that fails is named by its verdict ($($groups[0].Text))" ($groups[0].Text -eq 'the defect went unnoticed')
    $thrower = Join-Path $Work 'thrower.ps1'
    Set-Content -LiteralPath $thrower -Value '$ErrorActionPreference = "Stop"', 'Get-Content -LiteralPath C:\no\such\file.txt'
    $step = New-ValidationStep -Id 'thrower' -Name 'thrower' -File $Pwsh -Arguments @('-NoProfile', '-NonInteractive', '-File', $thrower)
    $null = Invoke-FakeRun @($step)
    Check "an uncaught PowerShell error is named by its message ($($step.Diagnosis.Text))" ($step.Diagnosis.Text -match '^Cannot find path .*file\.txt.* does not exist')
    $console = [Console]::Out
    [Console]::SetOut([IO.StringWriter]::new())
    try {
        $run = New-Validation (Join-Path $Work 'scripted') 'synthetic' 'symbols' 1
        $run.Symbolizer = { param($platform, $module, $offsets) $names = @{}; foreach ($offset in $offsets) { $names[$offset] = "__imp__guest_sub_$([long]$offset % 0x100000)(PPCContext&)" }; $names }
        $steps = @((New-ScriptedStep 'windows/a' 'CRASH' (New-CrashReport 'a.exe' 0x101000)), (New-ScriptedStep 'linux/a' 'CRASH' (New-CrashReport 'a' 0x201000 -Exception 'SIGSEGV (0xb)')))
        foreach ($step in $steps) {
            Add-ValidationStep $run $step
            Open-ValidationStepLog $run $step
            foreach ($line in $step.Data.Output) { Add-ValidationLine $run $step $line }
            Complete-ValidationStep $run $step 'CRASH'
        }
        $null = Complete-Validation $run
    } finally { [Console]::SetOut($console) }
    $groups = @(Get-ValidationGroups $run)
    Check "function names join the platforms ($($groups[0].Text))" ($groups.Count -eq 1 -and $groups[0].Confirmed -and $groups[0].Text -eq 'invalid memory access in guest_sub_4096')

    # ---- Full paths, ready to copy ----
    $folders = [ordered]@{
        'spaces and accents' = Join-Path $Work 'pasta com espaços\validação é ã ç'
        'Unicode' = Join-Path $Work 'Ω 日本語 ✓ — Ünïcode'
        'long' = Join-Path $Work "$('longa-' * 14)\$('caminho-' * 11)\$('muito-' * 14)"
    }
    $oneBroken = @('Logs', 'Summary', 'Failures', 'JSON', 'Failed suite log', 'Log')
    foreach ($case in $folders.Keys) {
        foreach ($size in $null, @(50, 20), @(100, 30), @(260, 50)) {
            $where = "$case folder, $(if ($size) { "$($size[0]) columns" } else { 'redirected' })"
            $clean = Invoke-ScriptedRun @((New-ScriptedStep 'windows/one'), (New-ScriptedStep 'linux/one')) $size -In $folders[$case]
            Test-PathLines "$where, passed" $clean.Output $clean.Run.Directory $plain
            Check "$where, passed: no color inside a path" (@(Get-OutputLines $clean.Output | Where-Object { $_ -match $script:PathLine -and $_.Contains([char]27) }).Count -eq 0)
            $single = New-ScriptedStep 'linux/title_thread_shutdown' 'FAIL' @('FAIL: never-waiting thread: forced before the timeout (exit code 5, expected 0)',
                'FAIL: 1 of 6 shutdowns failed') 1 'exit code 1 (0x00000001)'
            $one = Invoke-ScriptedRun @((New-ScriptedStep 'windows/one'), $single) $size -In $folders[$case]
            Test-PathLines "$where, one failure" $one.Output $one.Run.Directory $oneBroken $single.Log
        }
    }
    Check "the long folder is past 260 characters" ($folders['long'].Length -gt 260)
    Check 'the summary names the failed scenario, not the last line' ((Get-OutputLines $one.Output) -ccontains
        '- title_thread_shutdown: never-waiting thread: forced before the timeout (exit code 5, expected 0)')
    Check 'summary.txt gives the same whole paths' (@(Get-ValidationArtifactLines $one.Run | Where-Object { (Get-OutputLines (Get-Summary $one)) -cnotcontains $_ }).Count -eq 0)
    $partial = Invoke-ScriptedRun @((New-ScriptedStep 'windows/one'), (New-ScriptedStep 'windows/two' 'SKIPPED'))
    Check 'a partial run says PARTIAL' ($partial.Code -eq 2)
    Test-PathLines 'partial' $partial.Output $partial.Run.Directory $plain
    $stopped = New-FakeStep 'stopped' 'Start-Sleep 60'
    $interrupted = Invoke-FakeRun @($stopped) -Interrupt
    Test-PathLines 'interrupted' $interrupted.Output $interrupted.Run.Directory $plain
    $first = New-FakeStep 'first' 'exit 1'
    $stop = Invoke-FakeRun @($first, (New-FakeStep 'second' "'never'")) -Jobs 1 -FailFast
    Test-PathLines 'fail fast' $stop.Output $stop.Run.Directory $oneBroken $first.Log

    # A process of its own whose output goes to a file, from a relative run folder.
    $probe = Join-Path $Work 'redirect.ps1'
    Set-Content -LiteralPath $probe -Encoding utf8 -Value @'
param([string]$Tools, [string]$Dir)
. (Join-Path $Tools '_validation.ps1')
Set-Location -LiteralPath $Dir
$run = New-Validation '.\relative logs' 'SSF2T HD Remix' 'redirected run'
$step = New-ValidationStep -Id 'windows/one' -Name 'one' -Run { 'fine' }
Add-ValidationStep $run $step
Invoke-ValidationSteps $run @($step)
exit (Complete-Validation $run)
'@
    $captured = Join-Path $Work 'redirected.txt'
    $folder = $folders['spaces and accents']
    & $Pwsh -NoProfile -NonInteractive -File $probe $PSScriptRoot $folder > $captured
    $code = $LASTEXITCODE
    $output = Get-Content -LiteralPath $captured -Raw -Encoding utf8
    $directory = Join-Path $folder 'relative logs\run_001'
    Check 'a redirected run has no terminal sequence' ($code -eq 0 -and -not $output.Contains([char]27))
    Test-PathLines 'redirected to a file, relative run folder' $output $directory $plain

    # ---- Logs are text ----
    $capture = Join-Path $Work 'capture'
    New-Item -ItemType Directory -Path $capture | Out-Null
    [IO.File]::WriteAllBytes((Join-Path $capture 'dirty.err'), [byte[]](@([Text.Encoding]::UTF8.GetBytes("exceção ✖`nread of 0x00000006")) + 0, 0xE9, 0x8C, 7, 10 + @([Text.Encoding]::ASCII.GetBytes("next`n"))))
    [IO.File]::WriteAllText((Join-Path $capture 'dirty.out'), "plain`n")
    $console = [Console]::Out
    [Console]::SetOut([IO.StringWriter]::new())
    try {
        $run = New-Validation (Join-Path $Work 'scripted') 'synthetic' 'capture' 1
        $step = New-ScriptedStep 'linux/dirty'
        Add-ValidationStep $run $step
        $step.RemoteId = 'dirty'
        Open-ValidationStepLog $run $step
        Import-ValidationCapture $run $step $capture
        Complete-ValidationStep $run $step 'CRASH' '' 139
        $null = Complete-Validation $run
    } finally { [Console]::SetOut($console) }
    foreach ($file in $step.Log, (Join-Path $run.Directory 'validation.log')) {
        $bytes = [IO.File]::ReadAllBytes($file)
        Check "$(Split-Path $file -Leaf) holds text only" (@($bytes | Where-Object { $_ -lt 32 -and $_ -notin 9, 10, 13 }).Count -eq 0 -and $script:ValidationStrictUtf8.GetString($bytes).Contains('exceção ✖'))
    }
    $text = Get-Content -LiteralPath $step.Log -Raw
    Check 'bytes that are not text stay visible beside the text' ($text.Contains('read of 0x00000006\x00\xE9\x8C\x07') -and $text.Contains('[stderr] next'))
    Check 'the log says where the raw bytes are' ($text.Contains('the raw output is capture\dirty.err') -and (Get-Item -LiteralPath (Join-Path $capture 'dirty.err')).Length -gt 0)

    # ---- Root cause of blocked steps and of a runner that reports nothing ----
    $broken = New-FakeStep 'windows/build' "'lld-link: error: undefined symbol: synthetic'; [Console]::Error.WriteLine('Unknown step id: synthetic_id'); exit 2"
    $blockedSteps = foreach ($id in 'windows/one', 'windows/two') {
        New-FakeStep $id 'exit 0' @{ Precheck = { @{ Status = 'BLOCKED'; Detail = 'windows/build is FAIL: exit code 2' } } }
    }
    $result = Invoke-FakeRun (@($broken) + $blockedSteps)
    $summary = Get-Summary $result
    Check 'the terminal gives the build error and how many steps it blocked, once' ($result.Output -match '- build: lld-link: error: undefined symbol: synthetic \(2 blocked\)' -and
        [regex]::Matches($result.Output, 'undefined symbol').Count -eq 1 -and $result.Output -notmatch '(?m)^- (one|two)')
    $prepare = New-FakeStep 'linux/prepare' "'ERROR: no compiler'; exit 1" @{ Platform = 'Linux' }
    $gate = New-FakeStep 'linux/gate' "'never'" @{ Needs = 'linux/prepare'; Platform = 'Linux' }
    $remote = @('one', 'two', 'three' | ForEach-Object { New-ValidationStep -Id "linux/$_" -Name $_ -Platform 'Linux' -External -Needs 'linux/gate' })
    $early = Invoke-FakeRun (@($prepare, $gate) + $remote)
    Check 'suites of a Linux gate that never started are blocked by what stopped it' (@($remote | Where-Object Status -ne 'BLOCKED').Count -eq 0 -and
        $early.Output -match '- prepare: ERROR: no compiler \(4 blocked\)' -and $early.Output -match 'Linux: FAILED')
    Check 'the root cause names the failed build and how many steps it blocked' ($summary.Contains('windows/build FAIL: 2 steps BLOCKED'))
    Check 'the root cause shows the build error' ($summary.Contains('undefined symbol: synthetic'))
    Check 'the root cause comes before the failed steps' ($summary.IndexOf('ROOT CAUSE') -lt $summary.IndexOf("`nFAILED"))
    Check 'stderr explains a runner that reported nothing' (
        (Get-ValidationFailureCause 'no step result' $broken.Log) -eq 'no step result: Unknown step id: synthetic_id')
    Check 'without stderr the summary is unchanged' ((Get-ValidationFailureCause 'no step result' $blockedSteps[0].Log) -eq 'no step result')

    # ---- What test.ps1 sends to the Linux gate after a failed Windows build ----
    $ast = [System.Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot 'test.ps1'), [ref]$null, [ref]$null)
    $isFunction = { param($node) $node -is [System.Management.Automation.Language.FunctionDefinitionAst] }
    $isCommand = { param($node) $node -is [System.Management.Automation.Language.CommandAst] }
    $functions = @{}
    foreach ($function in $ast.FindAll($isFunction, $true)) { $functions[$function.Name] = $function }
    $shared = foreach ($script in Get-ChildItem -LiteralPath $PSScriptRoot -Filter '*.ps1') {
        [System.Management.Automation.Language.Parser]::ParseFile($script.FullName, [ref]$null, [ref]$null).FindAll($isFunction, $true).Name
    }
    $unknown = @($ast.FindAll($isCommand, $true) | ForEach-Object { $_.GetCommandName() } | Where-Object { $_ -match '^[A-Z][a-z]+-[A-Za-z0-9]+$' } |
            Sort-Object -Unique | Where-Object { -not $functions.ContainsKey($_) -and $_ -notin $shared -and -not (Get-Command $_ -ErrorAction Ignore) })
    Check "every function test.ps1 calls is defined ($($unknown -join ', '))" (-not $unknown.Count)

    # The gate functions come with everything of test.ps1 they call; the two below are replaced by stubs.
    $wanted = [Collections.Generic.List[object]]::new()
    $pending = [Collections.Generic.Queue[string]]::new([string[]]@('Get-LinuxSteps', 'Invoke-LinuxGate'))
    $taken = @{ 'Get-BuildBlock' = $true; 'ConvertTo-WslPath' = $true }
    while ($pending.Count) {
        $name = $pending.Dequeue()
        if ($taken[$name] -or -not $functions.ContainsKey($name)) { continue }
        $taken[$name] = $true
        $wanted.Add($functions[$name])
        foreach ($call in $functions[$name].FindAll($isCommand, $true)) { if ($call.GetCommandName()) { $pending.Enqueue($call.GetCommandName()) } }
    }
    $wanted.AddRange(@($ast.FindAll({ param($node)
                    $node -is [System.Management.Automation.Language.AssignmentStatementAst] -and $node.Left.Extent.Text -eq '$LinuxPeerSteps' }, $true)))
    $sent = & {
        foreach ($part in $wanted) { . ([scriptblock]::Create($part.Extent.Text)) }
        function Get-BuildBlock([string]$Target) { @{ Status = 'BLOCKED' } }
        function ConvertTo-WslPath($Distro, [string]$Path) { $Path }
        $LinuxWork = @{ Distro = 'synthetic'; Work = '/work'; Build = '/build' }
        $BuildDir = $Work
        $JobCount = 1
        $script:Run = New-Validation (Join-Path $Work 'runs') 'synthetic' 'synthetic gate ids' 1 6>$null
        $build = New-FakeStep 'windows/build' 'exit 1'
        $remote = @('wire_vectors', 'wire_peer', 'wire_worker_peer' |
                ForEach-Object { New-ValidationStep -Id "linux/$_" -Name $_ -Platform 'Linux' -External -Data @{ LinuxId = $_ } })
        foreach ($step in @($build) + $remote) { Add-ValidationStep $script:Run $step }
        $build.Status = 'FAIL'
        $gate = @{ Arguments = @() }
        $console = [Console]::Out
        [Console]::SetOut([IO.StringWriter]::new())
        try { Invoke-LinuxGate $gate } finally { [Console]::SetOut($console); $script:Run.Log.Dispose() }
        $many = @(1..600 | ForEach-Object { "synthetic_step_$_" })
        @{ Only = $gate.Arguments[[Array]::IndexOf($gate.Arguments, '--only') + 1]; Peers = @($remote | Where-Object Status -eq 'BLOCKED')
            Many = $many -join ','; Long = Get-LinuxIdArgument 'synthetic' $many 'long-ids.txt' }
    }
    Check 'a long list of ids goes to the Linux gate in a file of the run' ($sent.Long.StartsWith('@') -and
        (Get-Content -LiteralPath $sent.Long.Substring(1) -Raw) -ceq "$($sent.Many)`n")
    Check "no Windows vectors: the peer steps are not sent ($($sent.Only))" ($sent.Only -eq 'wire_vectors')
    Check 'no Windows vectors: the peer steps are BLOCKED' ($sent.Peers.Count -eq 2 -and $sent.Peers[0].Detail -match 'windows/build is FAIL')

    # ---- Programs of a build that failed, and matches between the two systems ----
    $isPart = { param($node) $node -is [System.Management.Automation.Language.AssignmentStatementAst] -and
        $node.Left.Extent.Text -in '$ReadLinuxLine', '$MatchReady', '$KeyOfStep' -and $node.Parent.Parent.Parent -eq $null }
    $parts = @($functions['Test-ProgramReady'], $functions['Get-BuildBlock'], $functions['Get-LinuxBlock']) + @($ast.FindAll($isPart, $true))
    Check "the parts of test.ps1 under test are there ($($parts.Count))" ($parts.Count -eq 6)
    & {
        . (Join-Path $PSScriptRoot 'rexruntime-patch.ps1')
        foreach ($part in $parts) { . ([scriptblock]::Create($part.Extent.Text)) }
        $BuildDir = Join-Path $Work 'small build'
        New-Item -ItemType Directory -Path $BuildDir | Out-Null
        $edges = @('rule copy', '  command = cmd /c copy /y $in $out >nul', 'rule broken', '  command = cmd /c exit 1', 'rule check', '  command = cmd /c if not exist checked exit 1',
            '  description = Generated game code check', 'build check: check', 'build good.exe: copy good.txt || check', 'build bad.exe: broken good.txt')
        Set-Content -LiteralPath (Join-Path $BuildDir 'edges.ninja') -Value $edges
        Set-Content -LiteralPath (Join-Path $BuildDir 'build.ninja') -Value ($edges + @('rule renew', '  command = cmd /c rem', '  generator = 1', 'build force: phony', 'build build.ninja: renew force'))
        foreach ($name in 'good.txt', 'checked') { Set-Content -LiteralPath (Join-Path $BuildDir $name) -Value 'x' }
        $ninja = Join-Path (Get-VisualStudioRoot) 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
        $null = & $ninja -C $BuildDir -f edges.ninja good.exe
        Check "the small build is made and has an edge that always runs ($LASTEXITCODE)" ($LASTEXITCODE -eq 0 -and (@(& $ninja -C $BuildDir -n good.exe) -join ' ') -notmatch 'no work to do')
        $build = [pscustomobject]@{ Status = 'FAIL'; Detail = 'exit code 1'; Data = @{ Compiled = $true; BadRuntime = $false; Ninja = $ninja; Ready = @{} } }
        $script:Run = [pscustomobject]@{ Directory = $BuildDir; Steps = @{ 'windows/build' = $build } }
        Check 'a failed build does not block a program that is up to date' (-not (Get-BuildBlock 'good'))
        Check 'the program that failed, and one nobody knows, are BLOCKED' ((Get-BuildBlock 'bad').Status -eq 'BLOCKED' -and (Get-BuildBlock 'unknown').Status -eq 'BLOCKED')
        Remove-Item -LiteralPath (Join-Path $BuildDir 'checked')
        $build.Data.Ready = @{}
        Check 'a program is BLOCKED when the check of the generated code fails' ((Get-BuildBlock 'good').Status -eq 'BLOCKED')
        Set-Content -LiteralPath (Join-Path $BuildDir 'checked') -Value 'x'
        [IO.File]::SetLastWriteTime((Join-Path $BuildDir 'good.txt'), [DateTime]::Now.AddHours(1))
        $build.Data.Ready = @{}
        Check 'a program older than its source is BLOCKED' ((Get-BuildBlock 'good').Status -eq 'BLOCKED')

        $LinuxWork = @{ Ready = @{} }
        $PlayersReady = { }
        $match = @{ Id = 'cross/match'; Data = @{ Target = 'player'; Requires = @('windows/build', 'linux/player') } }
        Check 'a match with a Linux program nobody confirmed is BLOCKED' ((& $MatchReady $match).Status -eq 'BLOCKED')
        & $ReadLinuxLine '@@READY another'
        Check 'another program that is confirmed does not let it start' ((& $MatchReady $match).Status -eq 'BLOCKED')
        & $ReadLinuxLine '@@READY player'
        Check 'the match starts once its Linux program is confirmed' (-not (& $MatchReady $match))
        $PlayersReady = { @{ Status = 'BLOCKED' } }
        Check 'and not without its Windows program' ((& $MatchReady $match).Status -eq 'BLOCKED')

        function Add-StepKeys([bool]$Built) { }
        $StepKeys = @{ 'cross/match' = 'player.exe=1' }
        $script:Run.Steps['linux/player'] = [pscustomobject]@{ Key = 'player=1' }
        $first = & $KeyOfStep $match
        $same = & $KeyOfStep $match
        $script:Run.Steps['linux/player'].Key = 'player=2'
        $changed = & $KeyOfStep $match
        $script:Run.Steps['linux/player'].Key = ''
        Check "a match runs again when its Linux side changed, and always when that side is unknown ($first, $changed)" ($first -and $first -ceq $same -and $first -cne $changed -and -not (& $KeyOfStep $match))
    }

    # ---- The issue registry: -Issue and -ListIssues ----
    $registryPath = Join-Path $Work 'issues.json'
    function Save-Registry([string]$Issues) { Set-Content -LiteralPath $registryPath -Value "{ `"issues`": [ $Issues ], `"filters`": {} }" }
    function Test-Refused([scriptblock]$Call) { try { $null = & $Call; return $false } catch { return $true } }
    Save-Registry '{"number":2,"title":"two","tests":["a"],"counterproofs":["a_*_mutant"]},
        {"number":5,"title":"five","tests":["b","s"],"linuxTests":["only_linux"]},
        {"number":7,"title":"same as five","sameTestsAs":5},
        {"number":8,"title":"empty","tests":[],"counterproofs":[]},
        {"number":9,"title":"gone","tests":["a","vanished"]}'
    $registry = Read-IssueRegistry $registryPath
    $ids = @{ Windows = @('a', 'a_x_mutant', 'a_y_mutant', 'b', 's', 'unrelated'); Linux = @('a', 'a_x_mutant', 'b', 's', 'only_linux', 'unrelated') }
    Check 'issue numbers are read from lists and # forms, once each' (((ConvertTo-IssueNumbers @('19,26', '#2', '19')) -join ' ') -eq '19 26 2')
    Check 'a text that is no issue number is refused' (Test-Refused { ConvertTo-IssueNumbers 'two' })
    $one = Resolve-Issues $registry @(2) $ids
    Check 'one issue takes its tests and counterproofs on both platforms' (($one.Issues[0].Tests | Sort-Object) -join ' ' -ceq
        'linux/a linux/a_x_mutant windows/a windows/a_x_mutant windows/a_y_mutant')
    Check 'a Windows run resolves Windows tests alone' (@((Resolve-Issues $registry @(5) @{ Windows = $ids.Windows }).Issues[0].Tests) -join ' ' -ceq 'windows/b windows/s')
    Check 'a Linux run adds the tests only Linux has' (@((Resolve-Issues $registry @(5) @{ Linux = $ids.Linux }).Issues[0].Tests) -contains 'linux/only_linux')
    $two = Resolve-Issues $registry @(5, 7) $ids
    Check 'two issues can name the same tests' (-not $two.Missing.Count -and ($two.Issues[0].Tests -join ' ') -ceq ($two.Issues[1].Tests -join ' '))
    Check 'an unknown issue is named' (((Resolve-Issues $registry @(99) $ids).Unknown -join ' ') -eq '99')
    Check 'an issue without tests is an error' ((Resolve-Issues $registry @(8) $ids).Missing.Count -gt 0)
    $gone = Resolve-Issues $registry @(9) $ids
    Check 'a registered test that no runner has is an error on each platform' ($gone.Missing.Count -eq 2 -and $gone.Missing[0].Contains("'vanished'"))
    Save-Registry '{"number":2,"title":"a","tests":["a"]},{"number":2,"title":"b","tests":["a"]}'
    Check 'a number registered twice is refused' (Test-Refused { Read-IssueRegistry $registryPath })
    Save-Registry '{"number":2,"title":"a","sameTestsAs":3}'
    Check 'tests borrowed from no issue are refused' (Test-Refused { Read-IssueRegistry $registryPath })

    $planned = @(foreach ($case in @(@('windows/build', ''), @('windows/a', 'ssf2t_a'), @('windows/b', 'ssf2t_b'), @('windows/s', 'ssf2t_a'), @('windows/unrelated', 'ssf2t_u'))) {
            [pscustomobject]@{ Id = $case[0]; Platform = 'Windows'; Data = @{ Target = $case[1]; Requires = @($(if ($case[1]) { 'windows/build' })) } }
        })
    $byId = @{}
    foreach ($step in $planned) { $byId[$step.Id] = $step }
    $closure = @(Get-IssueClosure @('windows/a', 'windows/s', 'windows/a') $byId)
    Check "what the tests need is taken once ($($closure -join ' '))" (($closure | Sort-Object) -join ' ' -ceq 'windows/a windows/build windows/s')
    $chosen = [Collections.Generic.HashSet[string]]::new([string[]]$closure)
    Check 'only the targets of the selected suites are built, each once' ((@(Get-PartialBuildTargets $planned $chosen) -join ' ') -ceq 'ssf2t_a')
    $chosen.UnionWith([string[]]@($planned.Id))
    Check 'the whole selection builds the aggregate target' (-not @(Get-PartialBuildTargets $planned $chosen).Count)

    foreach ($case in @(@('PASS', 'PASS PASS'), @('FAIL', 'PASS FAIL'), @('FAIL', 'CRASH'), @('FAIL', 'TIMEOUT'), @('FAIL', 'PASS BLOCKED'),
            @('FAIL', 'PASS NOT~RUN'), @('INCOMPLETE', 'PASS SKIPPED'), @('FAIL', 'SKIPPED FAIL'), @('INCOMPLETE', ''))) {
        $statuses = @($case[1] -split ' ' | Where-Object { $_ } | ForEach-Object { $_ -replace '~', ' ' })
        Check "an issue with steps '$($case[1])' is $($case[0])" ((Get-IssueState $statuses) -eq $case[0])
    }

    function New-Issue([int]$Number, [string]$Title, [string[]]$Steps) {
        [pscustomobject]@{ Number = $Number; Title = $Title; Tests = @($Steps | Where-Object { $_ -ne 'windows/build' }); Steps = $Steps }
    }
    function Invoke-IssueRun([object[]]$Steps, [object[]]$Issues) {
        $console = [Console]::Out
        $captured = [IO.StringWriter]::new()
        [Console]::SetOut($captured)
        try {
            $run = New-Validation (Join-Path $Work 'issues') 'SSF2T HD Remix' 'issue run'
            $run.Issues = $Issues
            foreach ($step in $Steps) { Add-ValidationStep $run $step }
            foreach ($step in $Steps) { Complete-ValidationStep $run $step $step.Data.Status '' $null 1 }
            $code = Complete-Validation $run
        } finally { [Console]::SetOut($console) }
        $json = Get-Content -LiteralPath (Join-Path $run.Directory 'summary.json') -Raw | ConvertFrom-Json
        return @{ Run = $run; Code = $code; Output = $captured.ToString(); Lines = @(Get-OutputLines $captured.ToString()); Json = $json }
    }
    $single = Invoke-IssueRun @((New-ScriptedStep 'windows/build'), (New-ScriptedStep 'windows/a'), (New-ScriptedStep 'linux/a')) `
        @(New-Issue 2 'Linux file picker' 'windows/build', 'windows/a', 'linux/a')
    Check 'a passing issue run exits 0 and says so' ($single.Code -eq 0 -and $single.Lines[0] -ceq 'SSF2T ISSUE VALIDATION PASSED')
    Check 'one issue is named on a line of its own, with each platform' (@('Issue: #2 - Linux file picker', 'Windows: PASSED', 'Linux: PASSED', 'Completed: 3/3' |
                Where-Object { $single.Lines -cnotcontains $_ }).Count -eq 0)
    Check 'a passing issue run has nothing skipped or partial' (-not ($single.Output -match 'Skipped|PARTIAL'))
    Test-PathLines 'an issue run' $single.Output $single.Run.Directory @('Logs', 'Summary', 'JSON', 'Log')
    Check 'summary.json records the issue' ($single.Json.issues.Count -eq 1 -and $single.Json.issues[0].number -eq 2 -and $single.Json.issues[0].result -eq 'PASS')

    foreach ($status in 'FAIL', 'CRASH', 'TIMEOUT', 'BLOCKED', 'NOT RUN') {
        $broken = Invoke-IssueRun @((New-ScriptedStep 'windows/a'), (New-ScriptedStep 'windows/s' $status), (New-ScriptedStep 'windows/b')) `
            @((New-Issue 2 'two' 'windows/a'), (New-Issue 5 'five' 'windows/s', 'windows/b'), (New-Issue 7 'seven' 'windows/s'))
        Check "a $status test fails the run and every issue that needs it" ($broken.Code -eq 1 -and $broken.Lines -ccontains '#2   two    PASS' -and
            $broken.Lines -ccontains '#5   five   FAIL' -and $broken.Lines -ccontains '#7   seven  FAIL')
        Check "$status, summary.json: the shared step names the other issue" (@($broken.Json.issues[1].sharedFailures.'windows/s') -contains 7 -and
            @($broken.Json.issues[2].sharedFailures.'windows/s') -contains 5 -and -not @($broken.Json.issues[0].failed).Count)
    }
    Check 'summary.txt lists the issues and what they share' ((Get-Summary $broken).Contains('windows/s (also #7)'))
    $short = Invoke-IssueRun @((New-ScriptedStep 'windows/a'), (New-ScriptedStep 'windows/s' 'SKIPPED')) @(New-Issue 5 'five' 'windows/a', 'windows/s')
    Check 'a required test left out makes the issue incomplete, exit 2' ($short.Code -eq 2 -and $short.Json.issues[0].result -eq 'INCOMPLETE')

    # The planning of test.ps1 itself: -List and -ListIssues build and run nothing.
    function Invoke-Gate([string[]]$Arguments) {
        $text = @(& $Pwsh -NoProfile -NonInteractive -File (Join-Path $PSScriptRoot 'test.ps1') @Arguments 2>&1 | ForEach-Object { "$_" })
        $listedIds = @($text | ForEach-Object { if ($_ -match '^  ((windows|linux|cross)/\S+)') { $Matches[1] } })
        return @{ Code = $LASTEXITCODE; Text = $text -join "`n"; Ids = $listedIds }
    }
    $real = Read-IssueRegistry (Join-Path $PSScriptRoot 'issues.json')
    $listing = Invoke-Gate '-ListIssues', '-Platform', 'Windows'
    Check "every registered test exists: $($listing.Text)" ($listing.Code -eq 0)
    Check '-ListIssues shows every issue with its title and test count' (@($real.Issues.Values | Where-Object {
                $listing.Text -notmatch "#$($_.number)\s+$([regex]::Escape($_.title))\s+Windows [1-9]" }).Count -eq 0)
    $gate = Invoke-Gate '-List', '-Platform', 'Windows'
    $picker = Invoke-Gate '-Issue', '2', '-List', '-Platform', 'Windows'
    Check "-Issue 2 selects its suites and their build alone ($($picker.Ids.Count))" ($picker.Code -eq 0 -and $picker.Ids -contains 'windows/build' -and
        @($picker.Ids | Where-Object { $_ -notmatch '^windows/(build$|file_)' }).Count -eq 0)
    $first = Invoke-Gate '-Issue', '19', '-List', '-Platform', 'Windows'
    $both = Invoke-Gate '-Issue', '19,26', '-List', '-Platform', 'Windows'
    Check 'issues that share their tests run them once' ($both.Code -eq 0 -and ($both.Ids -join ' ') -ceq ($first.Ids -join ' ') -and
        $both.Ids.Count -eq @($both.Ids | Sort-Object -Unique).Count)
    $mixed = Invoke-Gate '-Issue', '2,23', '-List', '-Platform', 'Windows'
    Check 'several issues share one build' (@($mixed.Ids | Where-Object { $_ -eq 'windows/build' }).Count -eq 1 -and $mixed.Ids.Count -gt $picker.Ids.Count)
    Check 'the full gate holds every step of every issue' ($gate.Code -eq 0 -and @(@($picker.Ids) + $mixed.Ids + $both.Ids | Where-Object { $gate.Ids -notcontains $_ }).Count -eq 0)
    $old = Invoke-Gate '-Filter', 'issue-2', '-List', '-Platform', 'Windows'
    Check '-Filter issue-2 still selects its wider set' ($old.Code -eq 0 -and $old.Ids -contains 'windows/log_filter' -and $old.Ids -contains 'windows/platform_parity')
    $reports = Invoke-Gate '-Filter', 'worker-admin', '-List', '-Platform', 'Windows'
    Check "-Filter worker-admin selects the Worker, bug report and page steps alone ($($reports.Ids.Count))" ($reports.Code -eq 0 -and
        @('worker_script', 'node_reports', 'node_report_counterproofs', 'report_tracker', 'report_page', 'report_page_sent_by_itself_mutant' |
                Where-Object { $reports.Ids -notcontains "windows/$_" }).Count -eq 0 -and
        @($reports.Ids | Where-Object { $_ -match '^windows/(netplay|select_grid|launcher_)' -or $gate.Ids -notcontains $_ }).Count -eq 0)
    $dumps = Invoke-Gate '-Filter', 'minidump', '-List', '-Platform', 'Windows'
    Check "-Filter minidump selects the crash dump steps and what they rest on alone ($($dumps.Ids.Count))" ($dumps.Code -eq 0 -and
        @('node_dumps', 'node_dump_counterproofs', 'crash_dump', 'crash_dump_handled_as_crash_mutant', 'crash_dump_file', 'dump_upload', 'dump_page', 'crash_report' |
                Where-Object { $dumps.Ids -notcontains "windows/$_" }).Count -eq 0 -and
        @($dumps.Ids | Where-Object { $_ -match '^windows/(netplay|select_grid|launcher_|node_reports|report_page)' -or $gate.Ids -notcontains $_ }).Count -eq 0)
    $output = Invoke-Gate '-Filter', 'runner-log-throughput', '-List', '-Platform', 'Windows'
    Check "-Filter runner-log-throughput selects the runner's own steps alone, no build and no benchmark ($($output.Ids.Count))" ($output.Code -eq 0 -and
        @('validation_runner', 'runner_log_producer', 'runner_log_reference', 'runner_log_interrupt', 'runner_log_engine_powershell51', 'runner_log_defect_--defect=block-per-redraw' |
                Where-Object { $output.Ids -notcontains "windows/$_" }).Count -eq 0 -and
        @($output.Ids | Where-Object { $_ -notmatch '^windows/(validation_runner$|runner_log_)' -or $_ -like '*benchmark*' -or $gate.Ids -notcontains $_ }).Count -eq 0)
    $buyScreen = Invoke-Gate '-Filter', 'SSF2-28576Y', '-List', '-Platform', 'Windows'
    Check "-Filter SSF2-28576Y selects the report's steps and what they rest on alone ($($buyScreen.Ids.Count))" ($buyScreen.Code -eq 0 -and
        @('ssf2_28576y_base013', 'ssf2_28576y_base013_menus', 'ssf2_28576y_tu023_refused-invite-stays', 'online_access_base013', 'game_license' |
                Where-Object { $buyScreen.Ids -notcontains "windows/$_" }).Count -eq 0 -and
        @($buyScreen.Ids | Where-Object { $_ -notmatch '^windows/(build$|ssf2_28576y_|online_access_|game_license(_\w+_mutant)?$)' -or $gate.Ids -notcontains $_ }).Count -eq 0)
    $licenses = Invoke-Gate '-Filter', 'issues-19-26', '-List', '-Platform', 'Windows'
    Check 'a new report adds no steps to the filters of older ones' ($licenses.Code -eq 0 -and $licenses.Ids -contains 'windows/game_license_fix_removed_mutant' -and
        @(@($old.Ids) + $licenses.Ids + $buyScreen.Ids | Where-Object { $_ -match '_defect_|ssf2_3hbc4r_|purchase_menus|play_page|unsafe_menus' }).Count -eq 0)
    $noSale = Invoke-Gate '-Filter', 'SSF2-3HBC4R', '-List', '-Platform', 'Windows'
    Check "-Filter SSF2-3HBC4R selects the report's steps and what they rest on alone ($($noSale.Ids.Count))" ($noSale.Code -eq 0 -and
        @('ssf2_3hbc4r_base013_purchase-flows-left', 'ssf2_3hbc4r_base013_license-lost', 'ssf2_3hbc4r_tu023_exit-still-sells', 'ssf2_3hbc4r_tu023_marketplace-after-sign-in',
            'ssf2_3hbc4r_base013_no-memory-sells', 'ssf2_3hbc4r_tu023_unsafe-menu-runs', 'purchase_menus_defect_--defect=offers_left', 'purchase_menus_defect_--defect=dead_end',
            'purchase_menus_defect_--defect=starts_on_an_offer', 'purchase_menus_defect_--defect=exit_game_lost', 'game_files_defect_--defect=trial_record_missed',
            'purchase_menus', 'purchase_menus_defect_--defect=flows_left', 'game_license_defect_--defect=refusal_ignored', 'game_files_defect_--defect=unlicensed_accepted',
            'play_page', 'unsafe_menus', 'unsafe_menus_defect_--defect=in_place_overflow', 'ssf2_28576y_base013', 'ssf2_28576y_tu023_menus', 'online_access_tu023', 'game_files', 'skip_intro' |
                Where-Object { $noSale.Ids -notcontains "windows/$_" }).Count -eq 0 -and
        @($noSale.Ids | Where-Object { $_ -notmatch '^windows/(build$|ssf2_3hbc4r_|ssf2_28576y_|online_(access_|menu$|setting$)|game_license|game_files|purchase_menus|play_page$|unsafe_menus|skip_intro$|player_match$|log_filter$|localization_source$|global_feature_parity)' -or $gate.Ids -notcontains $_ }).Count -eq 0 -and
        $noSale.Ids.Count -eq @($noSale.Ids | Sort-Object -Unique).Count)
    $news = Invoke-Gate '-Filter', 'SSF2-EU6TA6', '-List', '-Platform', 'Windows'
    Check "-Filter SSF2-EU6TA6 selects the report's steps and what they rest on alone ($($news.Ids.Count))" ($news.Code -eq 0 -and
        @('ssf2_eu6ta6_base013_menus', 'ssf2_eu6ta6_tu023_menus', 'ssf2_eu6ta6_base013_news-popup-returns', 'ssf2_eu6ta6_tu023_news-returns', 'ssf2_eu6ta6_tu023_online-stays-closed',
            'report_log', 'report_log_defect_--defect=old_mark_only', 'report_log_defect_--defect=crowded_out', 'report_log_defect_--defect=preview_differs', 'bug_report',
            'ssf2_28576y_tu023_menus', 'ssf2_3hbc4r_base013_purchase-flows-left' | Where-Object { $news.Ids -notcontains "windows/$_" }).Count -eq 0 -and
        @($news.Ids | Where-Object { $_ -notmatch '^windows/(build$|ssf2_eu6ta6_|ssf2_28576y_|ssf2_3hbc4r_|report_(log|graphics|tracker|page)|bug_report$|arena_log|dump_upload$|log_filter$|game_license$|player_match$|global_feature_parity)' -or $gate.Ids -notcontains $_ }).Count -eq 0 -and
        @(@($noSale.Ids) + $buyScreen.Ids + $licenses.Ids | Where-Object { $_ -match 'ssf2_eu6ta6_|report_log' }).Count -eq 0)
    $visits = Invoke-Gate '-Filter', 'SSF2-7365LS', '-List', '-Platform', 'Windows'
    Check "-Filter SSF2-7365LS selects the report's steps and what they rest on alone ($($visits.Ids.Count))" ($visits.Code -eq 0 -and
        @('ssf2_7365ls_base013_menus', 'ssf2_7365ls_tu023_menus', 'ssf2_7365ls_base013_offer-after-sign-in', 'ssf2_7365ls_tu023_return-reason-lost',
            'online_restart', 'online_restart_defect_--defect=relay_ignored', 'online_restart_defect_--defect=test_not_saved', 'report_log_defect_--defect=ending_lost',
            'online_connection', 'online_integration', 'ssf2_28576y_base013', 'ssf2_3hbc4r_tu023_license-lost' | Where-Object { $visits.Ids -notcontains "windows/$_" }).Count -eq 0 -and
        @($visits.Ids | Where-Object { $_ -notmatch '^windows/(build$|ssf2_7365ls_|ssf2_28576y_|ssf2_3hbc4r_|online_(restart|menu$|setting$|connection$|service$|integration$)|report_log$|report_log_defect_--defect=ending_lost$|log_filter$|game_license$|player_match(_online_off_mutant)?$|relaunch$|global_feature_parity)' -or $gate.Ids -notcontains $_ }).Count -eq 0 -and
        @(@($news.Ids) + $noSale.Ids + $buyScreen.Ids + $licenses.Ids | Where-Object { $_ -match 'ssf2_7365ls_|online_restart|ending_lost' }).Count -eq 0)
    $friends = Invoke-Gate '-Filter', 'SSF2-9VLGXF', '-List', '-Platform', 'Windows'
    Check "-Filter SSF2-9VLGXF selects the report's steps and what they rest on alone ($($friends.Ids.Count))" ($friends.Code -eq 0 -and
        @('friend_match', 'friend_match_defect_--defect=relay_never_chosen', 'friend_match_defect_--defect=starts_alone', 'friend_match_defect_--defect=join_outlives_lobby',
            'friend_invite', 'friend_invite_defect_--defect=crossed_invites_lost', 'friend_invite_defect_--defect=expired_invite_accepted',
            'friend_invite_0_4_0', 'friend_invite_defect_--defect=match_not_recovered', 'friend_invite_defect_--defect=old_end_told', 'node_recovery', 'node_recovery_counterproofs',
            'invite_ui', 'invite_ui_defect_--defect=prompt_outlives_invite', 'invite_ui_defect_--defect=notice_text_cut',
            'fight_match_base013_direct', 'fight_match_tu023_transports', 'fight_match_tu023_wrong_state_restored', 'fight_match_base013_wrong_state_restored',
            'fight_match_base013_natural', 'fight_match_tu023_evening', 'fight_match_base013_resources', 'fight_match_tu023_rollback_buffers_pile_up',
            'ssf2_9vlgxf_base013', 'ssf2_9vlgxf_tu023', 'online_service', 'online_integration', 'netplay_session', 'netplay_online_game_socket', 'online_access_tu023',
            'ssf2_28576y_base013_menus', 'ssf2_3hbc4r_tu023_marketplace-after-sign-in', 'ssf2_7365ls_base013_return-reason-lost' | Where-Object { $friends.Ids -notcontains "windows/$_" }).Count -eq 0 -and
        @($friends.Ids | Where-Object { $_ -notmatch '^windows/(build$|friend_(match|invite)(_0_4_0$|_defect_|$)|invite_ui(_defect_|$)|node_recovery(_counterproofs)?$|fight_match_(base013|tu023)_|ssf2_9vlgxf_|ssf2_28576y_|ssf2_3hbc4r_|ssf2_7365ls_|online_(service|integration|rendezvous|connection|access_(base013|tu023))$|online_(latency|restart)|netplay_(session|rollback|online_game_socket)$|wire_parity$|player_match$|report_log$|log_(filter|scrubber)$|global_feature_parity)' -or $gate.Ids -notcontains $_ }).Count -eq 0 -and
        $friends.Ids.Count -eq @($friends.Ids | Sort-Object -Unique).Count -and
        @(@($visits.Ids) + $news.Ids + $noSale.Ids + $buyScreen.Ids + $licenses.Ids | Where-Object { $_ -match 'friend_(match|invite)|invite_ui|node_recovery|fight_match|ssf2_9vlgxf_' }).Count -eq 0)
    $sides = Invoke-Gate '-Filter', 'SSF2-8DAU7J', '-List', '-Platform', 'Windows'
    Check "-Filter SSF2-8DAU7J selects the report's steps and what they rest on alone ($($sides.Ids.Count))" ($sides.Code -eq 0 -and
        @('ssf2_8dau7j_base013', 'ssf2_8dau7j_base013_surround', 'ssf2_8dau7j_tu023_guile', 'ssf2_8dau7j_tu023_wrong-matrix', 'audio_driver_described', 'log_filter' |
                Where-Object { $sides.Ids -notcontains "windows/$_" }).Count -eq 0 -and
        @($sides.Ids | Where-Object { $_ -notmatch '^windows/(build$|ssf2_8dau7j_|audio_driver_(without_0082_)?described$|log_filter)' -or $gate.Ids -notcontains $_ }).Count -eq 0)
    $selectSound = Invoke-Gate '-Filter', 'SSF2-CJUTR7', '-List', '-Platform', 'Windows'
    Check "-Filter SSF2-CJUTR7 selects the report's steps and what they rest on alone ($($selectSound.Ids.Count))" ($selectSound.Code -eq 0 -and
        @('ssf2_cjutr7_base013', 'ssf2_cjutr7_base013_stress', 'ssf2_cjutr7_tu023_two-processors', 'ssf2_cjutr7_tu023_leave', 'ssf2_cjutr7_tu023_mixer-stands-still',
            'audio_pass_base013_original-barrier', 'audio_pass_tu023', 'audio_worker_without_0086', 'audio_worker_gone_client_submits_mutant', 'thread_processor',
            'audio_progress_stall_unseen_mutant', 'report_graphics_processor_and_sound_lost_mutant', 'xma_context' |
                Where-Object { $selectSound.Ids -notcontains "windows/$_" }).Count -eq 0 -and
        @($selectSound.Ids | Where-Object { $_ -notmatch '^windows/(build$|ssf2_cjutr7_|audio_(pass|progress|worker)|thread_processor|xma_context|diagnostics$|crash_report$|log_filter$|report_graphics|guest_parity|global_feature_parity)' -or $gate.Ids -notcontains $_ }).Count -eq 0)
    $edges = Invoke-Gate '-Filter', 'SSF2-AMZHP5', '-List', '-Platform', 'Windows'
    Check "-Filter SSF2-AMZHP5 selects the report's steps and what they rest on alone ($($edges.Ids.Count))" ($edges.Code -eq 0 -and
        @('ssf2_amzhp5_base013', 'ssf2_amzhp5_tu023', 'ssf2_amzhp5_base013_ground_ends_early', 'ssf2_amzhp5_tu023_update_left_out', 'arena_log', 'arena_log_defect_--defect=always_on',
            'report_graphics' | Where-Object { $edges.Ids -notcontains "windows/$_" }).Count -eq 0 -and
        @($edges.Ids | Where-Object { $_ -notmatch '^windows/(build$|ssf2_amzhp5_|arena_log|report_graphics)' -or $gate.Ids -notcontains $_ }).Count -eq 0)
    $latency = Invoke-Gate '-Filter', 'SSF2-PNZSUH', '-List', '-Platform', 'Windows'
    Check "-Filter SSF2-PNZSUH selects the report's steps and what they rest on alone ($($latency.Ids.Count))" ($latency.Code -eq 0 -and
        @('ssf2_pnzsuh_base013', 'ssf2_pnzsuh_tu023', 'ssf2_pnzsuh_tu023_waits-twice', 'input_source_latency', 'online_latency', 'online_latency_delay_twice_mutant_--expect=delay-twice',
            'present_latency', 'present_latency_without_0083', 'gpu_fence_wait' | Where-Object { $latency.Ids -notcontains "windows/$_" }).Count -eq 0 -and
        @($latency.Ids | Where-Object { $_ -notmatch '^windows/(build$|ssf2_pnzsuh_|input_source_latency|online_latency|present_latency|gpu_fence_wait)' -or $gate.Ids -notcontains $_ }).Count -eq 0)
    $sdk = Invoke-Gate '-Filter', 'rexglue-0160', '-List', '-Platform', 'Windows'
    Check "-Filter rexglue-0160 selects the SDK's steps and single scenarios of the reports ($($sdk.Ids.Count))" ($sdk.Code -eq 0 -and
        @('rexglue_runtime', 'rexglue_counterproofs', 'guest_code', 'guest_arithmetic_base013', 'guest_arithmetic_tu023_diverges-on-replay', 'key_chord', 'key_chord_right_side_ignored_mutant',
            'gpu_diagnostics', 'gpu_diagnostics_last_error_wins_mutant', 'report_graphics_summary_not_scrubbed_mutant', 'present_latency_vsync_off_waits_mutant',
            'audio_driver_without_0082_described', 'audio_worker_stream_left_open_mutant', 'ssf2_pnzsuh_base013_waits-twice', 'match_end_fade_audio_tu023_wrong-duration',
            'launcher_session_heavy_renderer_mutant' | Where-Object { $sdk.Ids -notcontains "windows/$_" }).Count -eq 0 -and
        @($sdk.Ids | Where-Object { $_ -match '^windows/(ssf2_28576y|select_grid|sound_voices_[a-z0-9]+$|ssf2_(8dau7j|pnzsuh)_[a-z0-9]+$|match_end_fade_audio_[a-z0-9]+$)' -or $gate.Ids -notcontains $_ }).Count -eq 0)
    $minor = Invoke-Gate '-Filter', 'rexglue-0161', '-List', '-Platform', 'Windows'
    Check "-Filter rexglue-0161 selects the tests of the release and single scenarios of the reports ($($minor.Ids.Count))" ($minor.Code -eq 0 -and
        @('rexglue_0161', 'rexglue_runtime', 'rexglue_counterproofs', 'ppc_instructions', 'ppc_instructions_--defect=generator-0160', 'page_entry_entry_of_0160_mutant', 'keyboard_text_text_read_late_mutant',
            'content_root_root_read_late_mutant', 'save_content_base013', 'save_content_tu023_root-read-late', 'guest_arithmetic_tu023_diverges-on-replay', 'gpu_fence_wait', 'audio_worker',
            'fight_match_base013_direct', 'fight_match_tu023_wrong_state_restored', 'diagnostics' | Where-Object { $minor.Ids -notcontains "windows/$_" }).Count -eq 0 -and
        @($minor.Ids | Where-Object { $_ -match '^windows/(select_grid|fight_match_[a-z0-9]+_(evening|resources|stability)$|friend_)' -or $gate.Ids -notcontains $_ }).Count -eq 0)
    $cleanup = Invoke-Gate '-Filter', 'rexglue-0161-log-cleanup', '-List', '-Platform', 'Windows'
    Check "-Filter rexglue-0161-log-cleanup selects its suites, their counterproofs and what they rest on alone ($($cleanup.Ids.Count))" ($cleanup.Code -eq 0 -and
        @('log_digest', 'log_digest_--defect=unexpected-error-hidden', 'handle_ownership', 'handle_ownership_--defect=double-handle-close', 'controller_mappings',
            'controller_mappings_--defect=controller-mapping-lost', 'dispatch_shutdown', 'dispatch_shutdown_--defect=handles-left', 'title_thread_shutdown', 'runtime_modules',
            'sound_voices_base013', 'sound_voices_tu023_original', 'save_content_tu023' | Where-Object { $cleanup.Ids -notcontains "windows/$_" }).Count -eq 0 -and
        @($cleanup.Ids | Where-Object { $_ -match '^windows/(rexglue_|guest_code|fight_match|save_content_[a-z0-9]+_|sound_voices_[a-z0-9]+_(volume|selection|stage))' -or $gate.Ids -notcontains $_ }).Count -eq 0 -and
        @($minor.Ids | Where-Object { $_ -match '^windows/(log_digest|handle_ownership|controller_mappings|dispatch_shutdown_)' }).Count -eq 0)
    $local = Invoke-Gate '-Filter', 'online-instances', '-List', '-Platform', 'Windows'
    Check "-Filter online-instances selects its suites, their counterproofs and what they rest on alone ($($local.Ids.Count))" ($local.Code -eq 0 -and
        @('online_instances', 'online_instances_localhost_service', 'online_instances_other_process_taken',
            'online_instances_reused_pid_accepted', 'online_instances_persistent_as_temporary', 'local_session',
            'local_session_defect_--defect=normal_play_is_local', 'local_controller', 'local_controller_defect_--defect=shared_controller',
            'local_controller_defect_--defect=filter_lets_all', 'local_controller_defect_--defect=claim_kept', 'instance_port',
            'instance_port_defect_--defect=spare_port_off', 'instance_port_defect_--defect=port_shared', 'local_updater',
            'local_updater_defect_--defect=local_updater_enabled', 'local_handover', 'local_handover_defect_--defect=controller_kept',
            'local_play_base013_pad1', 'local_play_tu023_other_index', 'local_sound_base013', 'local_sound_tu023_muted-output-leaks',
            'netplay_online_game_socket', 'online_rendezvous', 'friend_invite', 'friend_match', 'dual_pacing', 'dual_pacing_schedule_drifts_mutant',
            'dual_pacing_burst_after_stall_mutant', 'fight_match_base013_direct', 'fight_match_tu023_transports',
            'global_feature_parity_static' | Where-Object { $local.Ids -notcontains "windows/$_" }).Count -eq 0 -and
        @($local.Ids | Where-Object { $_ -match '^windows/(rexglue_|guest_code|local_match|local_transport|local_multiplayer|friend_match_defect|friend_invite_defect|fight_match_[a-z0-9]+_(evening|resources|stability)$)' -or $gate.Ids -notcontains $_ }).Count -eq 0 -and
        @(@($friends.Ids) + $minor.Ids + $cleanup.Ids | Where-Object { $_ -match '/(local_(play|sound|handover|updater)|instance_port|online_instances)' }).Count -eq 0)
    $stable = Invoke-Gate '-Filter', 'pre-release-stability', '-List', '-Platform', 'Windows'
    $fast = Invoke-Gate '-Filter', 'pre-release-performance', '-List', '-Platform', 'Windows'
    $release = Invoke-Gate '-Filter', 'pre-release-stability-performance', '-List', '-Platform', 'Windows'
    Check "-Filter pre-release-stability selects its suites, their counterproofs and single scenarios of the reports ($($stable.Ids.Count))" ($stable.Code -eq 0 -and
        @('select_safety', 'select_safety_defect_--defect=closed_akuma_reachable', 'select_safety_defect_--defect=guest_grid_left_open', 'select_safety_defect_--defect=akuma_palette_lent',
            'select_safety_defect_--defect=names_need_code_page', 'secret_determinism_base013', 'secret_determinism_tu023', 'secret_determinism_base013_addresses_from_heap',
            'secret_determinism_tu023_taken_memory_overwritten', 'secret_determinism_base013_rollback_forgets_moves', 'pre_release_fault_base013', 'pre_release_fault_tu023',
            'fight_start', 'fight_start_defect_--defect=refusal_never_ends', 'fade_cut', 'fade_cut_--defect=cut_read_after_unlock', 'ultra_offer',
            'ultra_offer_defect_--defect=offered_without_memory', 'secret_determinism_base013_copy_too_long', 'secret_determinism_tu023_draws_follow_seed',
            'secret_determinism_tu023_trail_in_the_fight', 'pre_release_match_base013_secrets', 'pre_release_match_tu023_endings',
            'match_record_base013', 'match_record_tu023_session_row_left', 'text_buffer_base013', 'text_buffer_tu023_original_left', 'pre_release_match_tu023_one_sided', 'pre_release_match_base013_refused', 'pre_release_match_tu023_tables_differ',
            'pre_release_fault_base013_defect', 'pre_release_fault_tu023_defect', 'fight_match_base013_evening', 'match_end_fade_tu023', 'cpu_palette_base013' |
                Where-Object { $stable.Ids -notcontains "windows/$_" }).Count -eq 0 -and
        @($stable.Ids | Where-Object { $_ -match '^windows/(rollback_work|secret_determinism_[a-z0-9]+_(work|memory_grows)|rexglue_|guest_code|friend_|fight_match_[a-z0-9]+_(resources|stability|transports)$)' -or $gate.Ids -notcontains $_ }).Count -eq 0)
    Check "-Filter pre-release-performance selects its suites, their counterproofs and single scenarios of the reports ($($fast.Ids.Count))" ($fast.Code -eq 0 -and
        @('rollback_work', 'rollback_work_defect_--defect=every_rollback_logged', 'secret_determinism_base013_work', 'secret_determinism_tu023_work', 'secret_determinism_base013_memory_grows',
            'secret_determinism_tu023_memory_grows', 'present_latency', 'gpu_fence_wait', 'audio_worker', 'online_latency', 'log_digest', 'fight_match_tu023_resources' |
                Where-Object { $fast.Ids -notcontains "windows/$_" }).Count -eq 0 -and
        @($fast.Ids | Where-Object { $_ -match '^windows/(select_|pre_release_|fight_start|fade_cut|ultra_offer|match_record|text_buffer|cpu_palette|rexglue_|guest_code|fight_match_[a-z0-9]+_(evening|direct)$)' -or $gate.Ids -notcontains $_ }).Count -eq 0)
    $either = @(@($stable.Ids) + $fast.Ids | Sort-Object -Unique)
    Check "-Filter pre-release-stability-performance is the other two together, each step once ($($release.Ids.Count))" ($release.Code -eq 0 -and
        (@($release.Ids | Sort-Object) -join ' ') -ceq ($either -join ' '))
    $verdict = Invoke-Gate '-Filter', 'rollback-counterproof-safety', '-List', '-Platform', 'Windows'
    $verdictSteps = @('secret_determinism_base013', 'secret_determinism_tu023', 'secret_determinism_base013_rollback_forgets_moves',
        'secret_determinism_tu023_rollback_forgets_moves', 'rollback_verdict' | ForEach-Object { "windows/$_" })
    Check "-Filter rollback-counterproof-safety selects the determinism suites, the forgotten moves and their verdict alone ($($verdict.Ids.Count))" ($verdict.Code -eq 0 -and
        @($verdictSteps | Where-Object { $verdict.Ids -notcontains $_ }).Count -eq 0 -and
        @($verdict.Ids | Where-Object { $_ -match '^windows/(secret_determinism|pre_release_|fight_|select_|match_record|text_buffer)' -and $verdictSteps -notcontains $_ }).Count -eq 0)
    $review = Invoke-Gate '-Filter', 'post-040-review', '-List', '-Platform', 'Windows'
    $reviewSteps = @(@('fight_start', 'fight_start_defect_--defect=held_start_dropped', 'node_dumps', 'node_dump_counterproofs',
            'netplay_session', 'netplay_guest', 'netplay_setting', 'player_match_lobby', 'online_setting', 'release_check', 'akuma_bug_fixes', 'validation_runner', 'gpu_draw_state_memo', 'global_feature_parity_static',
            'online_service', 'log_scrubber', 'log_scrubber_defect_--defect=earlier_name_kept') +
        @('leave_not_resent', 'cancel_not_resent', 'failed_invite_kept' | ForEach-Object { "online_service_defect_--defect=$_" }) +
        @('fade_cut') + @('cut_read_after_unlock', 'lock_over_the_game', 'cut_outlives_its_music', 'cut_lost_without_music' | ForEach-Object { "fade_cut_--defect=$_" }) +
        @(foreach ($image in 'base013', 'tu023') { "ssf2_amzhp5_$image", "ssf2_amzhp5_${image}_high_sky_ends", "select_screen_${image}_arcade-rejected",
                "sound_voices_${image}_original", "online_access_${image}_license-from-settings-file" }) +
        @(foreach ($image in 'base013', 'tu023') { 'match_record', 'match_record_winner_swapped', 'text_buffer', 'text_buffer_unchanged_given_back' |
                ForEach-Object { $_ -replace '^(match_record|text_buffer)', "`$1_$image" } }) +
        @(foreach ($image in 'base013', 'tu023') { 'direct', 'rough', 'stability', 'record', 'predicted_result_kept' | ForEach-Object { "fight_match_${image}_$_" }; "pre_release_match_${image}_refused" }) |
            ForEach-Object { "windows/$_" })
    Check "-Filter post-040-review selects what the review changed, with its counterproofs ($($review.Ids.Count))" ($review.Code -eq 0 -and
        @($reviewSteps | Where-Object { $review.Ids -notcontains $_ }).Count -eq 0 -and
        @($review.Ids | Where-Object { $_ -match '^windows/(select_(?!screen_)|secret_determinism|sound_voices_(?!\w+_original$)|ssf2_(?!amzhp5_)|launcher_(?!host|visual|pages|renderer$|quit$|handover($|_messages_)))' }).Count -eq 0)
    $parity = Invoke-Gate '-Filter', 'release-050-parity', '-List', '-Platform', 'Windows'
    $paritySteps = @(@('version_update', 'public_updater', 'hook_equivalence_--case=all', 'node_next_version', 'launcher_host', 'launcher_visual', 'dpi', 'update', 'local_updater',
            'report_tracker', 'node_reports', 'node_report_counterproofs', 'platform_parity', 'global_feature_parity_static', 'global_feature_parity_images', 'game_license', 'game_files', 'player_match') +
        @('source', 'pairs', 'base013', 'tu023' | ForEach-Object { "guest_parity_$_" }) +
        @('tag_of_two_numbers', 'package_renamed' | ForEach-Object { "public_updater_--defect=$_" }) +
        @('numbers_compared_as_text', 'damaged_package_accepted', 'player_files_replaced', 'failed_update_left_half', 'player_file_removed', 'old_versions_shortened' |
            ForEach-Object { "version_update_defect_--defect=$_" }) +
        @('missing_base', 'missing_tu', 'shifted_address', 'other_function', 'twin_function', 'shifted_site', 'shifted_data', 'name_twin', 'status_twin', 'status_shifted', 'role_moved_in_both' | ForEach-Object { "hook_equivalence_--defect=$_" }) +
        @('redraw_while_replaced', 'drawn_without_renderer', 'events_without_renderer' | ForEach-Object { "launcher_host_${_}_mutant" }) +
        @('refused_sign_in_hammers', 'unanswered_room_kept', 'unanswered_room_kept_when_off' | ForEach-Object { "online_service_defect_--defect=$_" }) +
        @('websocket_winhttp', 'launcher_pages', 'launcher_pages_--defect=last_pages_cut', 'launcher_pages_--defect=description_cut', 'launcher_pages_--defect=message_under_buttons',
            'launcher_renderer', 'launcher_quit',
            'launcher_handover', 'launcher_handover_messages_always_english_mutant') +
        @('failed_send_goes_on', 'stuck_goodbye_holds_close', 'goodbye_during_send', 'sends_overlap', 'session_left_open' |
            ForEach-Object { "websocket_winhttp_defect_--defect=$_" }) +
        @(foreach ($image in 'base013', 'tu023') { '', '_defects', '_original_moves' | ForEach-Object { "results_match_$image$_" } }) +
        @('websocket_threads', 'websocket_threads_defect_--defect=stuck_send_holds_stream', 'upnp_socket', 'upnp_socket_defect_--defect=truncated_head',
            'upnp_socket_defect_--defect=truncated_description', 'log_scrubber', 'log_scrubber_defect_--defect=system_name_in_code_page', 'file_browser',
            'file_browser_home_in_code_page_mutant', 'online_service', 'defect_verdict', 'audio_worker', 'audio_worker_one_signal_for_all_mutant', 'runtime_modules',
            'crash_address', 'crash_address_whole_buffer_mutant') +
        @(foreach ($image in 'base013', 'tu023') { 'menus', 'results-ignored', 'result-twice', 'wrong-winner', 'secret-lost', 'lobby-not-restored', 'session-kept',
                'rematch-keeps-state', 'next-match-blocked' | ForEach-Object { "results_lobby_${image}_$_" } }) +
        @(foreach ($image in 'base013', 'tu023') { 'matches', 'results-ignored', 'wrong-winner', 'winner-stays', 'fade-kept' | ForEach-Object { "results_fight_${image}_$_" } }) +
        @('report_tracker_current_status_ignored_mutant') + @('base013', 'tu023' | ForEach-Object { "select_screen_$_", "select_screen_${_}_aspect-in-state" }) | ForEach-Object { "windows/$_" })
    Check "-Filter release-050-parity selects the version, the parity and their counterproofs ($($parity.Ids.Count))" ($parity.Code -eq 0 -and
        @($paritySteps | Where-Object { $parity.Ids -notcontains $_ }).Count -eq 0 -and
        @($parity.Ids | Where-Object { $_ -match '^windows/(fight_|pre_release_|select_(?!screen_)|secret_determinism|sound_voices|ssf2_)' }).Count -eq 0)
    Check '-Filter post-040-review holds every step of release-050-parity once' (@($parity.Ids | Where-Object { $review.Ids -notcontains $_ }).Count -eq 0 -and
        @($review.Ids | Group-Object | Where-Object { $_.Count -gt 1 }).Count -eq 0)
    $recovery = Invoke-Gate '-Filter', 'release-050-recovery', '-List', '-Platform', 'Windows'
    $recoverySteps = @(@('websocket_threads', 'websocket_threads_defect_--defect=stuck_send_holds_stream', 'websocket_winhttp', 'version_update',
            'public_updater', 'update', 'node_next_version', 'platform_parity', 'validation_runner', 'build') +
        @(foreach ($image in 'base013', 'tu023') {
                'menus', 'results-ignored', 'result-twice', 'wrong-winner', 'secret-lost', 'lobby-not-restored', 'session-kept', 'rematch-keeps-state',
                'next-match-blocked' | ForEach-Object { "results_lobby_${image}_$_" }
                'matches', 'results-ignored', 'wrong-winner', 'winner-stays', 'fade-kept' | ForEach-Object { "results_fight_${image}_$_" }
                '', '_defects', '_original_moves' | ForEach-Object { "results_match_$image$_" }
                '', '_high_sky_ends', '_transparency_opens', '_black_art_opens', '_far_wall_late', '_far_layer_ends' | ForEach-Object { "ssf2_amzhp5_$image$_" }
                "ssf2_28576y_${image}_menus", "ssf2_7365ls_${image}_menus" }) | ForEach-Object { "windows/$_" })
    Check "-Filter release-050-recovery selects the corrected suites and the version, each step once ($($recovery.Ids.Count))" ($recovery.Code -eq 0 -and
        @($recoverySteps | Where-Object { $recovery.Ids -notcontains $_ }).Count -eq 0 -and
        @($recovery.Ids | Group-Object | Where-Object { $_.Count -gt 1 }).Count -eq 0 -and
        @($recovery.Ids | Where-Object { $_ -match '^windows/(fight_match|audio_|launcher_|sound_|select_|guest_parity|node_(?!next_version))' }).Count -eq 0)
    $results = Invoke-Gate '-Filter', 'release-050-results-fix', '-List', '-Platform', 'Windows'
    $resultsSteps = @(@('netplay_guest', 'guest_parity_source', 'guest_parity_pairs', 'guest_parity_base013', 'guest_parity_tu023', 'hook_equivalence_--case=all',
            'global_feature_parity_static', 'global_feature_parity_images', 'validation_runner', 'build') +
        @(foreach ($image in 'base013', 'tu023') {
                'matches', 'results-ignored', 'wrong-winner', 'winner-stays', 'fade-kept' | ForEach-Object { "results_fight_${image}_$_" }
                '', '_defects', '_original_moves' | ForEach-Object { "results_match_$image$_" }
                "results_lobby_${image}_menus", "fight_match_${image}_direct", "secret_determinism_$image" }) | ForEach-Object { "windows/$_" })
    Check "-Filter release-050-results-fix selects the fought matches and what their fix changed, and nothing else ($($results.Ids.Count))" (
        $results.Code -eq 0 -and -not (Compare-Object @($resultsSteps | Sort-Object) @($results.Ids | Sort-Object)))
    $final = Invoke-Gate '-Filter', 'release-050-results-final', '-List', '-Platform', 'Windows'
    $finalSteps = @(@('build') + @(foreach ($image in 'base013', 'tu023') {
                '', '_defects', '_original_moves' | ForEach-Object { "results_match_$image$_" }
                "results_lobby_${image}_menus", "results_fight_${image}_matches", "pre_release_match_${image}_secrets" }) | ForEach-Object { "windows/$_" })
    Check "-Filter release-050-results-final selects the matches up to the Results and the suites that share their scripts, and nothing else ($($final.Ids.Count))" (
        $final.Code -eq 0 -and -not (Compare-Object @($finalSteps | Sort-Object) @($final.Ids | Sort-Object)))
    $last = Invoke-Gate '-Filter', 'release-050-final-recovery', '-List', '-Platform', 'Windows'
    $lastSteps = @(@('build', 'select_safety', 'dispatch_shutdown', 'd3d12_async_submission', 'fight_match_tu023_delays', 'player_ending', 'step_keys', 'validation_runner',
            'runner_log_producer', 'runner_log_reference', 'runner_log_limits', 'runner_log_slots', 'runner_log_queue', 'runner_log_interrupt') + @($gate.Ids | Where-Object { $_ -match '^windows/(select_safety_defect|dispatch_shutdown|player_ending|step_keys)_--defect=' } |
                ForEach-Object { $_ -replace '^windows/' }) | ForEach-Object { "windows/$_" })
    Check "-Filter release-050-final-recovery selects the corrected suites, their counterproofs and the runner, and nothing else ($($last.Ids.Count))" (
        $last.Code -eq 0 -and $lastSteps.Count -ge 32 -and -not (Compare-Object @($lastSteps | Sort-Object) @($last.Ids | Sort-Object)))
    $small = Invoke-Gate '-Filter', 'release-050-run163-fix', '-List', '-Platform', 'Windows'
    $smallSteps = @('windows/validation_runner') + @($gate.Ids | Where-Object { $_ -match '^windows/(player_ending|step_keys)(_--defect=|$)' })
    Check "-Filter release-050-run163-fix repeats on Windows only what failed there and the key suite ($($small.Ids -join ', '))" (
        $small.Code -eq 0 -and $smallSteps.Count -eq 12 -and -not (Compare-Object @($smallSteps | Sort-Object) @($small.Ids | Sort-Object)))
    Check 'no earlier filter gained a step of the pre-release suites' (@(@($friends.Ids) + $visits.Ids + $minor.Ids + $cleanup.Ids + $local.Ids + $sdk.Ids + $latency.Ids |
                Where-Object { $_ -match '/(select_safety|rollback_work|secret_determinism|pre_release_|fight_start|fade_cut|ultra_offer|match_record|text_buffer)' }).Count -eq 0)
    $upper = Invoke-Gate '-Filter', 'ISSUE-2', '-List', '-Platform', 'Windows'
    Check 'a filter name ignores case' (($upper.Ids -join ' ') -ceq ($old.Ids -join ' '))
    foreach ($arguments in @(@('-Issue', '99'), @('-Issue', 'two'), @('-Issue', '2', '-Filter', 'netplay'))) {
        $refused = Invoke-Gate ($arguments + '-List' + '-Platform' + 'Windows')
        Check "test.ps1 $($arguments -join ' ') ends with 1 and no step ($($refused.Code))" ($refused.Code -eq 1 -and -not $refused.Ids.Count)
    }

    # ---- Ctrl+C: real console events, each run in a hidden console of its own ----
    $press = Join-Path $Work 'press.ps1'
    Set-Content -LiteralPath $press -Value @'
param([int]$Target, [int]$Presses)
Add-Type -Namespace Ssf2t -Name Press -MemberDefinition @"
[DllImport("kernel32.dll")] public static extern bool FreeConsole();
[DllImport("kernel32.dll")] public static extern bool AttachConsole(uint id);
[DllImport("kernel32.dll")] public static extern bool SetConsoleCtrlHandler(System.IntPtr handler, bool add);
[DllImport("kernel32.dll")] public static extern bool GenerateConsoleCtrlEvent(uint type, uint group);
"@
$null = [Ssf2t.Press]::FreeConsole()
if (-not [Ssf2t.Press]::AttachConsole($Target)) { exit 1 }
$null = [Ssf2t.Press]::SetConsoleCtrlHandler([IntPtr]::Zero, $true)
for ($i = 0; $i -lt $Presses; $i++) {
    if (-not [Ssf2t.Press]::GenerateConsoleCtrlEvent(0, 0)) { exit 1 }
    Start-Sleep -Milliseconds 300
}
exit 0
'@
    # The run section of test.ps1 itself, over a synthetic plan.
    $harness = Join-Path $Work 'harness.ps1'
    Set-Content -LiteralPath $harness -Value @'
param([string]$Tools, [string]$Dir, [string]$Case, [string]$Distro, [int]$Sleeper)
$ErrorActionPreference = 'Stop'
# A parent may have started this with Ctrl+C switched off.
Add-Type -Namespace Ssf2t -Name Console -MemberDefinition '[DllImport("kernel32.dll")] public static extern bool SetConsoleCtrlHandler(System.IntPtr handler, bool add);'
$null = [Ssf2t.Console]::SetConsoleCtrlHandler([IntPtr]::Zero, $false)
. (Join-Path $Tools '_validation.ps1')
$text = Get-Content -LiteralPath (Join-Path $Tools 'test.ps1') -Raw
$ast = [System.Management.Automation.Language.Parser]::ParseInput($text, [ref]$null, [ref]$null)
foreach ($part in $ast.FindAll({ param($node) $node -is [System.Management.Automation.Language.AssignmentStatementAst] -and $node.Left.Extent.Text -in '$SnapshotMutated', '$RestoreMutated' }, $true)) {
    . ([scriptblock]::Create($part.Extent.Text))
}
$pw = (Get-Process -Id $PID).Path
function New-Child([string]$Id, [string]$Code, [hashtable]$Extra = @{}) {
    New-ValidationStep -Id $Id -Name "fake $Id" -File $pw -Arguments @('-NoProfile', '-NonInteractive', '-Command', $Code) @Extra
}
function Get-LeftOutReason($Step) { '-Filter' }
$Root = $Dir; $Lobby = Join-Path $Dir 'lobby'; $BuildDir = Join-Path $Dir 'build'; $CommandLine = "harness $Case"; $JobCount = 2
$ShowVerbose = $false; $ShowFailures = $true; $FailFast = $false; $ResolveSymbols = $null; $ParityFooter = $null; $Config = 'Release'
$KeyOfStep = { param($step) 'a=1' }
$Node = $null; $IncludeLinux = $true; $SkipLinux = $false; $Platform = 'All'
$Plan = [Collections.Generic.List[object]]::new()
$ready = Join-Path $Dir 'ready'
switch -Wildcard ($Case) {
    'issue-*' {
        $broken = @{ 'issue-failed' = 'exit 1'; 'issue-crashed' = '[Environment]::Exit(-1073741819)'; 'issue-failfast' = 'exit 1' }[$Case]
        $Plan.Add((New-Child 'windows/build' $(if ($Case -eq 'issue-blocked') { 'exit 1' } else { "'fine'" })))
        $Plan.Add((New-Child 'windows/a' $(if ($broken) { $broken } else { "'fine'" }) @{ Needs = 'windows/build' }))
        $Plan.Add((New-Child 'windows/s' "'fine'" @{ Needs = 'windows/a' }))
        $Plan.Add((New-Child 'windows/unrelated' 'exit 1'))
        $IssueScope = [Collections.Generic.HashSet[string]]::new([string[]]@('windows/build', 'windows/a', 'windows/s'))
        $IssueList = @([pscustomobject]@{ Number = 5; Title = 'five'; Tests = @('windows/a', 'windows/s'); Steps = @($IssueScope) })
        $FailFast = $Case -eq 'issue-failfast'
    }
    'build' {
        $Plan.Add((New-Child 'windows/early_bad' "'FAIL: early'; exit 1"))
        $Plan.Add((New-Child 'windows/ok' "'fine'"))
        $Plan.Add((New-Child 'windows/build' "`$g = Start-Process -FilePath '$pw' -ArgumentList '-NoProfile','-Command','Start-Sleep 60' -NoNewWindow -PassThru; Set-Content -LiteralPath '$Dir\pids' -Value `$PID, `$g.Id; Start-Sleep 60"))
        $Plan.Add((New-Child 'windows/mutations' "Set-Content -LiteralPath '$Dir\victim.txt' -Value mutated; Set-Content -LiteralPath '$Dir\mutated' -Value x; Start-Sleep 60" @{ OnStart = $SnapshotMutated; OnStop = $RestoreMutated; Data = @{} }))
        $Plan.Add((New-Child 'windows/suite' "'never'" @{ Needs = 'windows/build' }))
    }
    'linux' {
        $Plan.Add((New-ValidationStep -Id 'linux/prepare' -Name 'prepare' -Platform 'Linux' -File 'wsl.exe' -Distro $Distro `
                    -Arguments @('-d', $Distro, '--exec', 'bash', '-c', "sleep $Sleeper & echo ready; wait") -OnLine { param($line) if ($line -eq 'ready') { Set-Content -LiteralPath $ready -Value x } }))
        $Plan.Add((New-Child 'linux/gate' "'never'" @{ Needs = 'linux/prepare'; Platform = 'Linux' }))
        $Plan.Add((New-ValidationStep -Id 'linux/remote' -Name 'remote' -Platform 'Linux' -External -Needs 'linux/gate'))
    }
    'block' { $Plan.Add((New-ValidationStep -Id 'windows/block' -Name 'block' -Run { Set-Content -LiteralPath $ready -Value x; Start-Sleep 30 })) }
    default {
        $Plan.Add((New-Child 'windows/ok' $(if ($Case -eq 'failed') { 'exit 1' } else { "'fine'" })))
        if ($Case -eq 'partial') { $Plan.Add((New-Child 'windows/left_out' "'never'")) }
        # The footer is written with the reports, after the last step: it holds them until the Ctrl+C is there.
        if ($Case -eq 'report') { $ParityFooter = { Set-Content -LiteralPath $ready -Value x; for ($i = 0; $i -lt 600 -and -not [Ssf2tValidationInterrupt2]::Requested; $i++) { Start-Sleep -Milliseconds 100 } } }
    }
}
$selected = [Collections.Generic.HashSet[string]]::new([string[]]@($Plan | ForEach-Object Id | Where-Object { $_ -ne 'windows/left_out' }))
if ($IssueScope) {
    $selected = [Collections.Generic.HashSet[string]]::new([string[]]@($IssueScope))
    if ($Case -eq 'issue-incomplete') { $null = $selected.Remove('windows/s') }
}
Start-ValidationInterrupt
. ([scriptblock]::Create($text.Substring($text.IndexOf('# ---- Run ---'))))
'@
    function Start-Hidden([string]$File, [string[]]$Arguments, [switch]$Terminal) {
        $info = [Diagnostics.ProcessStartInfo]::new($File)
        foreach ($argument in $Arguments) { $info.ArgumentList.Add($argument) }
        $info.UseShellExecute = $false
        $info.CreateNoWindow = $true
        $info.RedirectStandardOutput = $true
        $info.RedirectStandardError = $true
        $info.Environment['SSF2T_PROGRESS'] = if ($Terminal) { '1' } else { '0' }
        $process = [Diagnostics.Process]::Start($info)
        return @{ Process = $process; Out = $process.StandardOutput.ReadToEndAsync(); Err = $process.StandardError.ReadToEndAsync() }
    }
    function Start-Case([string]$Name, [string]$Case, [string[]]$Ready, [int]$Presses = 1, [switch]$Direct, [switch]$Terminal, [int]$Sleeper = 0) {
        $dir = Join-Path $Work "ctrl-$Name"
        New-Item -ItemType Directory -Force -Path (Join-Path $dir 'lobby\test') | Out-Null
        Set-Content -LiteralPath (Join-Path $dir 'lobby\test\mutations.mjs') -Value "{ file: 'victim.txt' }"
        Set-Content -LiteralPath (Join-Path $dir 'victim.txt') -Value 'original'
        $arguments = @($harness, '-Tools', $PSScriptRoot, '-Dir', $dir, '-Case', $Case, '-Distro', "$distro", '-Sleeper', "$Sleeper")
        $arguments = if ($Direct) { @('-NoProfile', '-NonInteractive', '-Command', "& $(@($arguments | ForEach-Object { if ($_ -like '-*') { $_ } else { "'$_'" } }) -join ' '); exit `$LASTEXITCODE") }
        else { @('-NoProfile', '-NonInteractive', '-File') + $arguments }
        $case_ = Start-Hidden $Pwsh $arguments -Terminal:$Terminal
        $case_ += @{ Name = $Name; Dir = $dir; Ready = @($Ready | ForEach-Object { Join-Path $dir $_ }); Presses = $Presses; Sender = $null }
        return $case_
    }
    $distro = if ($env:SSF2T_WSL_DISTRO) { $env:SSF2T_WSL_DISTRO } else { 'UbuntuBuild' }
    $env:WSL_UTF8 = '1'
    $hasWsl = (Get-Command wsl.exe -ErrorAction SilentlyContinue) -and @(& wsl.exe --list --quiet 2>$null | ForEach-Object { ("$_" -replace "`0", '').Trim() }) -contains $distro
    $sleeper = 50000 + (Get-Random -Maximum 9999)
    $cases = @(
        Start-Case 'passed' 'passed' @() 0
        Start-Case 'failed' 'failed' @() 0
        Start-Case 'partial' 'partial' @() 0
        foreach ($name in 'passed', 'failed', 'crashed', 'blocked', 'failfast', 'incomplete') { Start-Case "issue-$name" "issue-$name" @() 0 }
        Start-Case 'build' 'build' @('pids', 'mutated')
        Start-Case 'direct' 'build' @('pids', 'mutated') -Direct
        Start-Case 'terminal' 'build' @('pids', 'mutated') -Terminal
        Start-Case 'report' 'report' @('ready')
        Start-Case 'pressed-thrice' 'block' @('ready') 3
        if ($hasWsl) { Start-Case 'linux' 'linux' @('ready') -Sleeper $sleeper }
    )
    $limit = [Diagnostics.Stopwatch]::StartNew()
    $waiting = [Collections.Generic.List[object]]::new()
    foreach ($case_ in $cases) { if ($case_.Presses) { $waiting.Add($case_) } }
    while ($waiting.Count -and $limit.Elapsed.TotalSeconds -lt 60) {
        foreach ($case_ in $waiting.ToArray()) {
            if (@($case_.Ready | Where-Object { -not (Test-Path -LiteralPath $_) }).Count -and -not $case_.Process.HasExited) { continue }
            $case_.Sender = Start-Hidden $Pwsh @('-NoProfile', '-NonInteractive', '-File', $press, "$($case_.Process.Id)", "$($case_.Presses)")
            $null = $waiting.Remove($case_)
        }
        Start-Sleep -Milliseconds 50
    }
    foreach ($case_ in $cases) {
        if (-not $case_.Process.WaitForExit(60000)) { $case_.Process.Kill($true) }
        $name = $case_.Name
        $code = $case_.Process.ExitCode
        $output = $case_.Out.Result + $case_.Err.Result
        $run = Join-Path $case_.Dir 'build\logs\validation\run_001'
        $json = if (Test-Path -LiteralPath "$run\summary.json") { Get-Content -LiteralPath "$run\summary.json" -Raw | ConvertFrom-Json }
        $head = if (Test-Path -LiteralPath "$run\summary.txt") { Get-Content -LiteralPath "$run\summary.txt" -TotalCount 1 }
        $state, $expected = switch -Wildcard ($name) { '*passed' { 'PASSED', 0; break } { $_ -in 'partial', 'issue-incomplete' } { 'PARTIAL', 2; break }
            { $_ -eq 'failed' -or $_ -like 'issue-*' } { 'FAILED', 1; break } default { 'INTERRUPTED', 1 } }
        $kind = if ($name -like 'issue-*') { 'ISSUE VALIDATION' } else { 'VALIDATION' }
        Write-Host "Ctrl+C case ${name}: exit $code, $($json.result)"
        Check "${name}: the parent sees exit code $expected (saw $code) $(if ($code -ne $expected) { $output })" ($code -eq $expected)
        Check "${name}: terminal, summary.txt and summary.json say $state" ($output.Contains("SSF2T $kind $state") -and $head -eq "SSF2T HD Remix - Validation $state" -and $json.result -eq $state)
        Check "${name}: every step has a status" ($json -and @($json.steps | Where-Object { -not $_.status }).Count -eq 0)
        Check "${name}: latest holds this run" ((Get-FileHash -LiteralPath "$run\summary.json").Hash -eq (Get-FileHash -LiteralPath (Join-Path $case_.Dir 'build\logs\validation\latest\summary.json')).Hash)
        if ($name -like 'issue-*') {
            Check "${name}: steps of no issue are not part of the run" (@($json.steps.id) -notcontains 'windows/unrelated' -and $json.steps.Count -eq 3)
            if ($name -eq 'issue-failfast') { Check 'issue-failfast: what did not run is NOT RUN' (@($json.steps | Where-Object status -eq 'NOT RUN').Count -ge 1) }
        }
        if ($state -ne 'INTERRUPTED') { continue }
        Check "${name}: the Ctrl+C was delivered" ($case_.Sender -and $case_.Sender.Process.WaitForExit(30000) -and $case_.Sender.Process.ExitCode -eq 0)
        Check "${name}: nothing says PASSED" (-not $output.Contains('VALIDATION PASSED'))
        # What stays on a terminal is what follows the last redraw.
        $stays = @($output.Substring($output.LastIndexOf("$([char]27)[?25h") + 1) -split "`n")
        Check "${name}: the output stays short ($($stays.Count) lines)" ($stays.Count -le 45)
        if ($name -eq 'pressed-thrice') { Check 'pressed-thrice: the third press stops a step that would not end' ($json.steps[0].status -eq 'NOT RUN') }
        if ($name -in 'build', 'direct', 'terminal') {
            $ids = @(Get-Content -LiteralPath (Join-Path $case_.Dir 'pids'))
            Check "${name}: the step and what it started are gone" ($ids.Count -eq 2 -and -not (Get-Process -Id $ids -ErrorAction SilentlyContinue))
            Check "${name}: the mutated source is restored" ((Get-Content -LiteralPath (Join-Path $case_.Dir 'victim.txt')) -eq 'original')
            $by = @{}
            foreach ($step in $json.steps) { $by[$step.id] = $step }
            Check "${name}: finished steps keep their result, the rest are NOT RUN" ($by['windows/ok'].status -eq 'PASS' -and $by['windows/early_bad'].status -eq 'FAIL' -and
                @('windows/build', 'windows/mutations', 'windows/suite' | Where-Object { $by[$_].status -ne 'NOT RUN' -or $by[$_].detail -notlike 'the run was interrupted*' }).Count -eq 0)
            $kept = @(Get-Content -LiteralPath (Join-Path $case_.Dir 'build\logs\validation\evidence.jsonl') | Where-Object { $_ } | ForEach-Object { ($_ | ConvertFrom-Json).id })
            Check "${name}: -Resume finds what passed before the Ctrl+C and nothing else ($($kept -join ', '))" (($kept -join ',') -eq 'Release|windows/ok')
            Check "${name}: failures.txt and the step logs are kept" ((Test-Path -LiteralPath "$run\failures.txt") -and (Test-Path -LiteralPath "$run\suites\windows-build.log"))
        }
        if ($name -eq 'terminal') { Check 'terminal: the cursor is shown again' ($output.LastIndexOf("$([char]27)[?25h") -gt $output.LastIndexOf("$([char]27)[?25l")) }
        if ($name -eq 'linux') {
            $alive = @(& wsl.exe -d $distro --exec bash -c "pgrep -f '^sleep $sleeper' || true") | Where-Object { $_ }
            Check 'linux: no process is left in WSL' (-not $alive)
            Check 'linux: the steps of the gate that never started are NOT RUN' (@($json.steps | Where-Object status -ne 'NOT RUN').Count -eq 0)
        }
    }
    if (Get-Command powershell.exe -ErrorAction SilentlyContinue) {
        $old = Start-Hidden 'powershell.exe' @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $PSScriptRoot 'test.ps1'), '-List')
        $null = $old.Process.WaitForExit(60000)
        Check "Windows PowerShell 5.1 refuses the gate with exit code 1 ($($old.Process.ExitCode))" ($old.Process.ExitCode -eq 1)
    }

    # ---- No window of its own ----
    $visible = foreach ($script in Get-ChildItem -LiteralPath $PSScriptRoot -Filter '*.ps1' | Where-Object Name -match '^(test|_validation)') {
        $tree = [System.Management.Automation.Language.Parser]::ParseFile($script.FullName, [ref]$null, [ref]$null)
        $commands = $tree.FindAll({ param($node) $node -is [System.Management.Automation.Language.CommandAst] -or $node -is [System.Management.Automation.Language.StringConstantExpressionAst] -or $node -is [System.Management.Automation.Language.ExpandableStringExpressionAst] }, $true)
        foreach ($node in $commands) {
            $code = if ($node -is [System.Management.Automation.Language.CommandAst]) { if ($node.GetCommandName() -ne 'Start-Process') { continue }; $node.Extent.Text }
            else { [regex]::Match($node.Extent.Text, 'Start-Proc' + 'ess -[^;]+').Value }
            if ($code -and $code -notmatch '-NoNewWindow|-WindowStyle Hidden') { "$($script.Name):$($node.Extent.StartLineNumber)" }
        }
    }
    Check "no test script opens a console window: $($visible -join ', ')" (-not $visible)

    # ---- WSL ----
    $distro = if ($env:SSF2T_WSL_DISTRO) { $env:SSF2T_WSL_DISTRO } else { 'UbuntuBuild' }
    $env:WSL_UTF8 = '1'
    $installed = Get-Command wsl.exe -ErrorAction SilentlyContinue
    if ($installed) { $installed = @(& wsl.exe --list --quiet 2>$null | ForEach-Object { ("$_" -replace "`0", '').Trim() }) -contains $distro }
    if (-not $installed) {
        Write-Host "WSL checks left out: the distribution $distro is not installed"
    } else {
        function New-WslStep([string]$Id, [string]$Script, [hashtable]$Extra = @{}) {
            New-ValidationStep -Id $Id -Name "fake $Id" -File 'wsl.exe' -Arguments @('-d', $distro, '--exec', 'bash', '-c', $Script) -Distro $distro @Extra
        }
        $fail = New-WslStep 'wsl_fail' 'echo from-linux; echo linux-error >&2; exit 5'
        $segv = New-WslStep 'wsl_signal' 'kill -SEGV $$'
        $marker = 40000 + (Get-Random -Maximum 9999)
        $hang = New-WslStep 'wsl_hang' "sleep $marker & wait" @{ Timeout = 8 }
        $null = Invoke-FakeRun @($fail, $segv, $hang)
        $log = Get-Content -LiteralPath $fail.Log -Raw
        Check 'a WSL exit code reaches the step' ($fail.Status -eq 'FAIL' -and $fail.Code -eq 5)
        Check 'WSL stdout and stderr are captured apart' ($log.Contains("from-linux") -and $log.Contains('[stderr] linux-error'))
        Check "a WSL process ended by a signal does not pass ($($segv.Status) $($segv.Code))" ($segv.Status -ne 'PASS')
        Check 'a hung WSL step times out' ($hang.Status -eq 'TIMEOUT')
        $alive = @(& wsl.exe -d $distro --exec bash -c "pgrep -f '^sleep $marker' || true") | Where-Object { $_ }
        Check 'a timeout stops the Linux processes of the step' (-not $alive)

        # The real tools/test.sh over stand-in tools: a configured build folder that names a tiny source tree.
        $fixture = Join-Path $Work 'linux'
        $captures = Join-Path $fixture 'captures'
        New-Item -ItemType Directory -Force -Path $captures | Out-Null
        $setup = @'
set -e
src="$1/src"; build="$1/build"; bin="$1/bin"
mkdir -p "$src/tools" "$src/packaging/linux" "$src/server/ssf2t-lobby" "$build" "$bin"
touch "$src/CMakeLists.txt" "$build/build.ninja"
echo "CMAKE_HOME_DIRECTORY:INTERNAL=$src" >"$build/CMakeCache.txt"
printf 'echo "out of the step"; echo "err of the step" >&2\n' >"$src/tools/check-guest-code.sh"
printf 'echo "FAIL: synthetic linux assertion"; exit 1\n' >"$src/tools/test-appimage-release.sh"
printf 'import sys; sys.exit(77)\n' >"$src/tools/find-missing-functions.py"
printf 'exit 0\n' >"$src/packaging/linux/AppRun"
cat >"$bin/node" <<'NODE'
#!/usr/bin/env bash
case "$*" in
  -e*) exit 0 ;;
  --version) echo v0-stand-in ;;
  *recent*) kill -SEGV $$ ;;
  *abuse*) sleep 60 ;;
  *) echo "@@END guest_code|FAIL|9|0" ;;
esac
NODE
chmod +x "$bin/node"
'@
        [IO.File]::WriteAllText((Join-Path $fixture 'setup.sh'), ($setup -replace "`r", ''), [Text.UTF8Encoding]::new($false))
        $linuxFixture = "$(& wsl.exe -d $distro --exec wslpath -a $fixture)".Trim()
        $linuxRoot = "$(& wsl.exe -d $distro --exec wslpath -a $Root)".Trim()
        $linuxCaptures = "$(& wsl.exe -d $distro --exec wslpath -a $captures)".Trim()
        $linuxWork = "/tmp/ssf2t-validation-$marker"
        & wsl.exe -d $distro --exec bash "$linuxFixture/setup.sh" $linuxWork
        if ($LASTEXITCODE) { throw 'the Linux fixture could not be created' }
        try {
            $ids = 'guest_code', 'codegen_selftest', 'appimage_pins', 'node_service', 'node_recent', 'node_abuse'
            $remote = @($ids | ForEach-Object { New-ValidationStep -Id "linux/$_" -Name "linux $_" -Platform 'Linux' -External })
            $gate = New-ValidationStep -Id 'linux/gate' -Name 'fixture gate' -Platform 'Linux' -File 'wsl.exe' -Distro $distro -Timeout 120 -Alone `
                -Arguments @('-d', $distro, '--exec', 'env', 'UB_RUN_ID=validation-selftest', "PATH=$linuxWork/bin:/usr/local/bin:/usr/bin:/bin", 'bash',
                    "$linuxRoot/tools/test.sh", '--build-dir', "$linuxWork/build", '--only', ($ids -join ','), '--jobs', '3', '--timeout', '6', '--log-dir', $linuxCaptures) `
                -OnLine { param($line) if ($line -match '^@@(BEGIN|END) ') { Read-ValidationRemoteLine $script:fixtureRun $line 'linux/' $script:captures 'Linux suites' } } `
                -OnStop { param($step, $hostStatus) Close-ValidationRemote $script:fixtureRun 'linux/' $script:captures $hostStatus }
            $console = [Console]::Out
            [Console]::SetOut([IO.StringWriter]::new())
            try {
                $script:fixtureRun = New-Validation (Join-Path $Work 'runs') 'synthetic' 'synthetic gate' 1
                foreach ($step in @($gate) + $remote) { Add-ValidationStep $script:fixtureRun $step }
                Invoke-ValidationSteps $script:fixtureRun (@($gate) + $remote)
                $code = Complete-Validation $script:fixtureRun 6>$null
            } finally { [Console]::SetOut($console) }
            $got = @{}
            foreach ($step in $remote) { $got[$step.Id -replace '^linux/', ''] = $step }
            foreach ($case in @(@('guest_code', 'PASS'), @('codegen_selftest', 'NOT RUN'), @('appimage_pins', 'FAIL'), @('node_service', 'PASS'),
                    @('node_recent', 'CRASH'), @('node_abuse', 'TIMEOUT'))) {
                Check "test.sh $($case[0]) reaches Windows as $($case[1]) (was $($got[$case[0]].Status))" ($got[$case[0]].Status -eq $case[1])
            }
            Check 'a failed Linux gate fails the run' ($code -eq 1 -and $gate.Status -eq 'FAIL')
            $log = Get-Content -LiteralPath $got['guest_code'].Log -Raw
            Check 'each Linux step has its own log with both streams' ($log.Contains('out of the step') -and $log.Contains('[stderr] err of the step'))
            Check 'the Linux failure reason is extracted' ($got['appimage_pins'].Failures -contains 'FAIL: synthetic linux assertion')
            Check 'output of a step cannot forge a protocol line' ($got['guest_code'].Status -eq 'PASS')
            $said = @((Get-Content -LiteralPath $gate.Log -Raw) -split "`r?`n")
            Check 'test.sh gives the full path of its logs, and no single log for several failures' ($said -ccontains "Logs: $linuxCaptures" -and
                -not @($said -like 'Failed suite *').Count)
            $spaced = "$linuxCaptures/uma falha só"
            $encoding = [Console]::OutputEncoding
            try {
                [Console]::OutputEncoding = $script:ValidationUtf8
                $said = @(& wsl.exe -d $distro --exec env UB_RUN_ID=validation-selftest "PATH=$linuxWork/bin:/usr/local/bin:/usr/bin:/bin" bash "$linuxRoot/tools/test.sh" `
                        --build-dir "$linuxWork/build" --only appimage_pins --log-dir $spaced 2>&1 | ForEach-Object { "$_" })
            } finally { [Console]::OutputEncoding = $encoding }
            $times = (@("guest_code`t500", "appimage_pins`t1") -join "`n") + "`n"
            [IO.File]::WriteAllText((Join-Path $fixture 'times'), $times)
            $timed = @(& wsl.exe -d $distro --exec env UB_RUN_ID=validation-selftest "PATH=$linuxWork/bin:/usr/local/bin:/usr/bin:/bin" bash "$linuxRoot/tools/test.sh" `
                    --build-dir "$linuxWork/build" --only guest_code,appimage_pins --times "$linuxFixture/times" --limit 60 --log-dir "$linuxCaptures/timed" 2>&1 | ForEach-Object { "$_" })
            Check "test.sh --limit leaves out what would not end in time and runs the rest ($(@($timed -like '@@END*') -join ' / '))" ($LASTEXITCODE -eq 1 -and
                @($timed -like '@@END guest_code|NOT RUN||0|PENDING: *').Count -eq 1 -and @($timed -like '@@END appimage_pins|FAIL|1|*').Count -eq 1)
            Check 'test.sh names the one failed log with its full path, spaces and accents included' ($said -ccontains "Logs: $spaced" -and
                $said -ccontains "Failed suite log: $spaced/appimage_pins.out" -and $said -ccontains "Failed suite errors: $spaced/appimage_pins.err" -and
                (Test-Path -LiteralPath (Join-Path $captures 'uma falha só\appimage_pins.out')))
        } finally {
            & wsl.exe -d $distro --exec rm -rf $linuxWork
        }

        # Every id test.ps1 can send must be one the real tools/test.sh accepts, with and without the Windows vectors.
        $gateScript = "$linuxRoot/tools/test.sh"
        $listed = @(& wsl.exe -d $distro --exec bash $gateScript --list 2>&1 | ForEach-Object { if ("$_" -match '^@@STEP ([^|]+)\|') { $Matches[1] } })
        Check "test.sh lists its steps ($($listed.Count))" ($listed.Count -gt 0)
        $named = @([regex]::Matches((Get-Content -LiteralPath (Join-Path $PSScriptRoot 'test.ps1') -Raw), "'(?:linux/)?(wire_[a-z_]+)'") |
                ForEach-Object { $_.Groups[1].Value } | Sort-Object -Unique)
        $unlisted = @($named | Where-Object { $_ -notin $listed })
        Check "test.ps1 names only Linux steps that exist: $($unlisted -join ', ')" ($named.Count -gt 0 -and -not $unlisted.Count)
        foreach ($name in 'Linux', 'All') {
            $scoped = Invoke-Gate '-Issue', '2', '-List', '-Platform', $name
            Check "-Issue 2 -Platform $name lists its Linux steps" ($scoped.Code -eq 0 -and $scoped.Ids -contains 'linux/file_picker' -and
                $scoped.Ids -notcontains 'linux/netplay_state' -and ($scoped.Ids -contains 'windows/file_picker') -eq ($name -eq 'All'))
        }
        $everywhere = Invoke-Gate '-ListIssues'
        Check "every registered test exists on Windows and Linux: $($everywhere.Text)" ($everywhere.Code -eq 0)
        $named = @(& wsl.exe -d $distro --exec bash $gateScript --list --filter issue-2 | ForEach-Object { if ("$_" -match '^@@STEP ([^|]+)\|') { $Matches[1] } })
        Check "test.sh --filter reads the names of issues.json ($($named.Count))" ($named -contains 'log_filter' -and $named -notcontains 'netplay_state')

        $idFile = Join-Path $Work 'linux-ids.txt'
        [IO.Directory]::CreateDirectory($Work) | Out-Null
        [IO.File]::WriteAllText($idFile, ($listed -join ','))
        $wslFile = (& wsl.exe -d $distro --exec wslpath -a $idFile).Trim()
        $output = @(& wsl.exe -d $distro --exec bash $gateScript --check-ids --only "@$wslFile" 2>&1 | ForEach-Object { "$_" })
        Check "test.sh accepts every listed id without the Windows vectors: $($output -join ' ')" ($LASTEXITCODE -eq 0)
        $output = @(& wsl.exe -d $distro --exec bash $gateScript --check-ids --only "$($listed[0]),not_a_step" 2>&1 | ForEach-Object { "$_" })
        Check 'test.sh rejects an unknown id and names it' ($LASTEXITCODE -eq 2 -and ($output -join ' ').Contains('Unknown step id: not_a_step'))
    }
} finally {
    $env:SSF2T_PROGRESS = $savedProgress
    for ($turn = 0; $turn -lt 20 -and (Test-Path -LiteralPath $Work); $turn++) {
        if ($turn) { Start-Sleep -Milliseconds 500 }
        Remove-Item -LiteralPath $Work -Recurse -Force -ErrorAction SilentlyContinue
    }
    Check "nothing keeps the temporary folder: $Work" (-not (Test-Path -LiteralPath $Work))
}

Write-Host "validation runner: $($script:Checks) checks, $($script:Failures) failures"
if ($script:Failures) { exit 1 }
exit 0
