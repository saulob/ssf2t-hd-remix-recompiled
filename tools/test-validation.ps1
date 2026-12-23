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

function Invoke-FakeRun([object[]]$Steps, [int]$Jobs = 4, [switch]$Interrupt, [int]$PipeGrace = 10) {
    $console = [Console]::Out
    $captured = [IO.StringWriter]::new()
    [Console]::SetOut($captured)
    try {
        $run = New-Validation (Join-Path $Work 'runs') 'synthetic' 'synthetic run' $Jobs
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
        New-FakeStep 'slow' "`$child = Start-Process -FilePath '$Pwsh' -ArgumentList '-NoProfile','-Command','Start-Sleep 60' -PassThru; `$child.Id | Set-Content -LiteralPath '$childPid'; Start-Sleep 60" @{ Timeout = 6 }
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
    Check 'the summary says FAILED' ($summary.StartsWith('synthetic FAILED'))
    Check 'the summary gives the failure reason' ($summary.Contains('FAIL: the synthetic assertion'))
    Check 'the summary gives the log of the failed step' ($summary.Contains($steps[1].Log))
    Check 'the terminal names the failed step and its log' ($result.Output.Contains('FAIL  bad') -and $result.Output.Contains($steps[1].Log))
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
    Check 'a clean run exits 0 and says PASSED' ($result.Code -eq 0 -and (Get-Summary $result).StartsWith('synthetic PASSED'))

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

    $result = Invoke-FakeRun @((New-FakeStep 'running' 'Start-Sleep 60'), (New-FakeStep 'pending' "'never'")) -Interrupt
    Check 'an interrupted run exits 1' ($result.Code -eq 1 -and (Get-Summary $result).StartsWith('synthetic INTERRUPTED'))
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
    Check "parallel steps share the jobs ($text)" ($text -eq '~01:30')
    $text = Get-FakeEta @((New-FakeStep 'a' "'x'"), (New-FakeStep 'c' "'x'" @{ Alone = $true }))
    Check "a step marked Alone adds its whole time ($text)" ($text -eq '~02:30')
    $finishedStep = New-FakeStep 'done' "'x'"
    $finishedStep.Status = 'PASS'
    $finishedStep.Seconds = 300
    $text = Get-FakeEta @($finishedStep, (New-FakeStep 'c' "'x'"), (New-FakeStep 'new' "'x'")) 1
    Check "an estimate mostly without history says so ($text)" ($text -eq '~06:00 (low confidence)')
    $late = New-FakeStep 'r' "'x'"
    $late.Clock = [pscustomobject]@{ Elapsed = [TimeSpan]::FromSeconds(200) }
    $text = Get-FakeEta @($late)
    Check "an overdue step still has time left ($text)" ($text -eq '~00:30')
    $hostStep = New-ValidationStep -Id 'host' -Name 'host' -File 'wsl.exe' -Distro 'x' -OnLine { } -Alone
    $text = Get-FakeEta @($hostStep, (New-ValidationStep -Id 'c' -Name 'remote' -External)) 1
    Check "a runner of another system is not counted twice ($text)" ($text -eq '~01:00')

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
        $steps = @((New-FakeStep 'one' "'x'"), (New-FakeStep 'two' "'x'"))
        foreach ($step in $steps) { Add-ValidationStep $run $step }
        Set-ValidationStage $run 'Checks'
        $steps[1].Clock = [Diagnostics.Stopwatch]::StartNew()
        Complete-ValidationStep $run $steps[0] 'PASS'
        $lines = @(Get-ValidationProgressLines $run)
        $narrow = @(Get-ValidationProgressLines $run 20)
        Complete-ValidationStep $run $steps[1] 'FAIL' 'synthetic'
        $null = Complete-Validation $run 6>$null
    } finally { [Console]::SetOut($console) }
    Check 'the progress area has a bar with a percentage' ($lines[0] -eq ('[' + ('=' * 15) + ('-' * 15) + '] 50%'))
    Check 'the progress area shows stage, running, counts, elapsed and ETA' (
        $lines[1] -eq 'Stage:     Checks' -and $lines[2] -like 'Running:   fake two (*)' -and $lines[3] -eq 'Completed: 1/2' -and
        $lines[4] -eq 'Passed: 1 | Failed: 0' -and $lines[5] -like 'Elapsed:   *' -and $lines[6] -like 'ETA:       *')
    Check 'a narrow terminal cuts the lines' (@($narrow | Where-Object { $_.Length -gt 20 }).Count -eq 0)
    Check 'the area is redrawn in place' ($drawn.ToString().Contains("$([char]27)[7A"))
    $env:SSF2T_PROGRESS = '0'
    $result = Invoke-FakeRun @(New-FakeStep 'ok' "'fine'")
    Check 'without a terminal each step is one line' ($result.Output -match '\[1/1\] PASS +fake ok')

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
        $work = "/tmp/ssf2t-validation-$marker"
        & wsl.exe -d $distro --exec bash "$linuxFixture/setup.sh" $work
        if ($LASTEXITCODE) { throw 'the Linux fixture could not be created' }
        try {
            $ids = 'guest_code', 'codegen_selftest', 'appimage_pins', 'node_service', 'node_recent', 'node_abuse'
            $remote = @($ids | ForEach-Object { New-ValidationStep -Id "linux/$_" -Name "linux $_" -Platform 'Linux' -External })
            $gate = New-ValidationStep -Id 'linux/gate' -Name 'fixture gate' -Platform 'Linux' -File 'wsl.exe' -Distro $distro -Timeout 120 -Alone `
                -Arguments @('-d', $distro, '--exec', 'env', 'UB_RUN_ID=validation-selftest', "PATH=$work/bin:/usr/local/bin:/usr/bin:/bin", 'bash',
                    "$linuxRoot/tools/test.sh", '--build-dir', "$work/build", '--only', ($ids -join ','), '--jobs', '3', '--timeout', '6', '--log-dir', $linuxCaptures) `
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
        } finally {
            & wsl.exe -d $distro --exec rm -rf $work
        }
    }
} finally {
    $env:SSF2T_PROGRESS = $savedProgress
    Remove-Item -LiteralPath $Work -Recurse -Force -ErrorAction SilentlyContinue
}

Write-Host "validation runner: $($script:Checks) checks, $($script:Failures) failures"
if ($script:Failures) { exit 1 }
exit 0
