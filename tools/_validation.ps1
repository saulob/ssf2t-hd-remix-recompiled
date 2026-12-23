# One validation run: a numbered folder under build\logs\validation, steps run as captured processes (several at once
# when safe), one progress area, summary.txt/summary.json and a copy of the newest ones in latest. Dot-sourced by tools\test.ps1 and tools\test-validation.ps1.

$script:ValidationBad = 'FAIL', 'CRASH', 'TIMEOUT', 'BLOCKED', 'NOT RUN'
$script:ValidationStatuses = @('PASS') + $script:ValidationBad + 'SKIPPED'
$script:ValidationUtf8 = [Text.UTF8Encoding]::new($false)

function New-ValidationRunDirectory([string]$Root) {
    New-Item -ItemType Directory -Force -Path $Root | Out-Null
    $last = 0
    foreach ($directory in Get-ChildItem -LiteralPath $Root -Directory -Filter 'run_*') {
        if ($directory.Name -match '^run_(\d+)$') { $last = [Math]::Max($last, [int]$Matches[1]) }
    }
    for ($number = $last + 1; $number -lt $last + 1000; $number++) {
        $path = Join-Path $Root ('run_{0:D3}' -f $number)
        try {
            New-Item -ItemType Directory -Path $path -ErrorAction Stop | Out-Null
            return $path
        } catch { if (-not (Test-Path -LiteralPath $path)) { throw } }
    }
    throw "no free run folder under $Root"
}

function Format-ExitCode([long]$Code) { 'exit code {0} (0x{1:X8})' -f $Code, [uint32]($Code -band 0xFFFFFFFFL) }

# 77 is the suites' "local fixture is missing"; NTSTATUS error codes and breakpoints are crashes.
function Get-ValidationExitStatus([long]$Code) {
    if ($Code -eq 0) { return 'PASS' }
    if ($Code -eq 77) { return 'NOT RUN' }
    $unsigned = [uint32]($Code -band 0xFFFFFFFFL)
    if ($unsigned -ge [uint32]3221225472 -or $unsigned -eq [uint32]2147483651) { return 'CRASH' }
    return 'FAIL'
}

function Format-ValidationTime([double]$Seconds) {
    $span = [TimeSpan]::FromSeconds([Math]::Floor($Seconds))
    if ($span.TotalHours -ge 1) { return '{0}:{1:00}:{2:00}' -f [int][Math]::Floor($span.TotalHours), $span.Minutes, $span.Seconds }
    return '{0:00}:{1:00}' -f $span.Minutes, $span.Seconds
}

# Id or name, case ignored: a pattern with * or ? is a wildcard over the whole text, any other one a substring.
function Test-ValidationFilter([string[]]$Patterns, [string]$Id, [string]$Name) {
    if (-not $Patterns) { return $true }
    foreach ($pattern in $Patterns) {
        $wildcard = if ($pattern -match '[*?]') { $pattern } else { '*' + [Management.Automation.WildcardPattern]::Escape($pattern) + '*' }
        if ($Id -like $wildcard -or $Name -like $wildcard) { return $true }
    }
    return $false
}

function New-ValidationStep {
    param([Parameter(Mandatory)][string]$Id, [Parameter(Mandatory)][string]$Name, [string]$Stage = 'Checks', [string]$Platform = 'Windows',
        [string]$File, [string[]]$Arguments = @(), [scriptblock]$Run, [string[]]$Needs = @(), [string[]]$Areas = @(), [switch]$Alone,
        [int]$Timeout = 600, [string]$Directory, [Collections.IDictionary]$Environment, [scriptblock]$Precheck, [scriptblock]$OnStart,
        [scriptblock]$OnLine, [scriptblock]$OnStop, [string]$Distro, [switch]$External, [object]$Data)
    [pscustomobject]@{
        Id = $Id; Name = $Name; Stage = $Stage; Platform = $Platform; File = $File; Arguments = $Arguments; Run = $Run; Needs = $Needs
        Areas = $Areas; Alone = [bool]($Alone -or $Run); Timeout = $Timeout; Directory = $Directory; Environment = $Environment
        Precheck = $Precheck; OnStart = $OnStart; OnLine = $OnLine; OnStop = $OnStop; Distro = $Distro; External = [bool]$External
        Data = $Data; Status = ''; Code = $null; Seconds = 0.0; Detail = ''; Failures = @(); Log = ''; Writer = $null; Clock = $null
        Verdict = $null; Reported = $false; RemoteId = ''
    }
}

function New-Validation([string]$Root, [string]$Title, [string]$Command, [int]$Jobs = 1, [bool]$ShowVerbose = $false) {
    $directory = New-ValidationRunDirectory $Root
    $latest = Join-Path $Root 'latest'
    New-Item -ItemType Directory -Force -Path $latest | Out-Null
    $historyPath = Join-Path $Root 'timings.json'
    New-Item -ItemType Directory -Force -Path (Join-Path $directory 'suites') | Out-Null
    $interactive = switch ($env:SSF2T_PROGRESS) {
        '1' { $true }
        '0' { $false }
        default { try { -not [Console]::IsOutputRedirected -and [bool]$Host.UI.SupportsVirtualTerminal } catch { $false } }
    }
    $encoding = [Console]::OutputEncoding
    try { [Console]::OutputEncoding = $script:ValidationUtf8 } catch { $null = $_ }
    $v = [pscustomobject]@{
        Title = $Title; Command = $Command; Directory = $directory; Jobs = [Math]::Max(1, $Jobs); Verbose = $ShowVerbose
        Interactive = ($interactive -and -not $ShowVerbose); Clock = [Diagnostics.Stopwatch]::StartNew()
        Started = (Get-Date -Format 'yyyy-MM-dd HH:mm:ss zzz'); Header = [Collections.Generic.List[string]]::new()
        Steps = [ordered]@{}; Running = [Collections.Generic.List[object]]::new(); Stage = ''; Drawn = 0; LastDraw = 0.0; PipeGrace = 10
        Closed = $false; Closing = $false; Encoding = $encoding; Footer = $null; Error = ''; Commit = ''; Latest = $latest
        Scope = ''; HistoryPath = $historyPath; History = Read-ValidationHistory $historyPath; Samples = @{}
        Log = [IO.StreamWriter]::new([IO.FileStream]::new((Join-Path $directory 'validation.log'), 'Append', 'Write', 'ReadWrite'), $script:ValidationUtf8)
    }
    $v.Log.AutoFlush = $true
    $v.Log.WriteLine("$Title | $Command | started $($v.Started)")
    [Console]::WriteLine("$Title - logs: $directory")
    return $v
}

function Add-ValidationStep($V, $Step) {
    if ($V.Steps.Contains($Step.Id)) { throw "two validation steps are named $($Step.Id)" }
    $file = ($Step.Id -replace '/', '-') -replace '[^A-Za-z0-9._-]+', '_'
    $Step.Log = Join-Path $V.Directory "suites\$file.log"
    $V.Steps[$Step.Id] = $Step
}

function Get-ValidationFailureLines([string]$Path, [int]$Max = 40) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return @() }
    $pattern = 'PARITY FAIL|\bFAIL(ED|URE)?\b|^(\[stderr\] )?not ok\b|^\s*✖|(?i:\b(fatal )?error( [A-Z]+\d+)?:)|^(\[stderr\] )?ERROR\b|' +
        'Exception:|Assertion .*fail|^TIMEOUT\b|\b[1-9]\d* failures?\b|^# fail [1-9]'
    $found = [ordered]@{}
    $stream = [IO.FileStream]::new($Path, 'Open', 'Read', 'ReadWrite')
    $reader = [IO.StreamReader]::new($stream, $script:ValidationUtf8)
    try {
        $body = $false
        while ($null -ne ($line = $reader.ReadLine())) {
            if ($line -eq '--- output ---' -or $line -eq '--- stdout ---') { $body = $true; continue }
            if ($body -and $line -cmatch $pattern) {
                $found[$line.Trim()] = $true
                if ($found.Count -ge $Max) { break }
            }
        }
    } finally { $reader.Dispose() }
    return @($found.Keys)
}

function Get-ValidationTail([string]$Path, [int]$Count = 8) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return @() }
    $lines = @(Get-Content -LiteralPath $Path -Encoding utf8)
    $start = [Array]::IndexOf($lines, '--- output ---')
    if ($start -lt 0) { $start = [Array]::IndexOf($lines, '--- stdout ---') }
    return @($lines | Select-Object -Skip ($start + 1) |
            Where-Object { $_.Trim() -and $_ -notmatch '^(---|Status:|Exit code:|Duration:|Diagnosis:)' } | Select-Object -Last $Count)
}

function Format-ValidationCommand($Step) {
    if (-not $Step.File) { return "(in tools\test.ps1: $($Step.Name))" }
    return (@($Step.File) + $Step.Arguments | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }) -join ' '
}

function Open-ValidationStepLog($V, $Step) {
    $Step.Writer = [IO.StreamWriter]::new([IO.FileStream]::new($Step.Log, 'Append', 'Write', 'ReadWrite'), $script:ValidationUtf8)
    $Step.Writer.AutoFlush = $true
    if ($Step.External) {
        $command = 'run by the runner that owns it; its command is the first output line'
        $directory = 'work tree of that runner'
        $limit = 'enforced by that runner'
    } else {
        $command = Format-ValidationCommand $Step
        $directory = if ($Step.Directory) { $Step.Directory } else { (Get-Location).Path }
        $limit = if ($Step.File) { "$($Step.Timeout) s" } else { 'none' }
        $V.Log.WriteLine("[$($Step.Id)] > $command")
    }
    foreach ($line in @(
            "Step:      $($Step.Name)", "Id:        $($Step.Id)", "Platform:  $($Step.Platform)", "Command:   $command",
            "Directory: $directory", "Started:   $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss zzz')", "Timeout:   $limit", '--- output ---')) {
        $Step.Writer.WriteLine($line)
    }
}

function Add-ValidationLine($V, $Step, [string]$Line, [bool]$IsError = $false) {
    $Line = $Line -replace "$([char]27)\[[0-9;?]*[A-Za-z]", ''
    if ($Step.OnLine) { $null = & $Step.OnLine $Line $Step }
    if ($IsError) { $Line = "[stderr] $Line" }
    if ($Step.Writer) { $Step.Writer.WriteLine($Line) }
    $V.Log.WriteLine("[$($Step.Id)] $Line")
    if ($V.Verbose) { [Console]::WriteLine($Line) }
}

function Get-ValidationCount($V, [string[]]$Statuses) { return @($V.Steps.Values | Where-Object { $_.Status -in $Statuses }).Count }

function Get-ValidationPlanned($V) { return @($V.Steps.Values | Where-Object { $_.Status -ne 'SKIPPED' }).Count }

function Read-ValidationHistory([string]$Path) {
    $history = @{}
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $history }
    try {
        $stored = Get-Content -LiteralPath $Path -Raw -Encoding utf8 | ConvertFrom-Json -AsHashtable
        foreach ($key in $stored.steps.Keys) { $history[$key] = @($stored.steps[$key] | ForEach-Object { [double]$_ }) }
    } catch { return @{} }
    return $history
}

function Save-ValidationHistory($V) {
    if (-not $V.Samples.Count) { return }
    try {
        $history = Read-ValidationHistory $V.HistoryPath
        foreach ($key in $V.Samples.Keys) { $history[$key] = @(@($history[$key]) + $V.Samples[$key] | Where-Object { $null -ne $_ } | Select-Object -Last 8) }
        [IO.File]::WriteAllText($V.HistoryPath, (ConvertTo-Json ([ordered]@{ schema = 1; steps = $history }) -Depth 4), $script:ValidationUtf8)
    } catch { [Console]::WriteLine("The step timings could not be saved: $($_.Exception.Message)") }
}

function Get-ValidationAverage([object[]]$Steps) {
    if (-not $Steps) { return $null }
    return ($Steps | Measure-Object -Property Seconds -Average).Average
}

# Seconds left and how much of them rests on earlier runs; $null without any basis.
function Get-ValidationEta($V) {
    $pending = @($V.Steps.Values | Where-Object { -not $_.Status })
    if (@($pending | Where-Object External).Count) { $pending = @($pending | Where-Object { -not ($_.Distro -and $_.OnLine) }) }
    $passed = @($V.Steps.Values | Where-Object Status -eq 'PASS')
    $overall = Get-ValidationAverage $passed
    $byPlatform = @{}
    $serial = $parallel = $longest = $sum = $known = 0.0
    foreach ($step in $pending) {
        $samples = @($V.History["$($V.Scope)|$($step.Id)"] | Where-Object { $null -ne $_ } | Sort-Object)
        if ($samples.Count) { $estimate = $samples[[int][Math]::Floor($samples.Count / 2)] }
        else {
            if (-not $byPlatform.ContainsKey($step.Platform)) { $byPlatform[$step.Platform] = Get-ValidationAverage @($passed | Where-Object Platform -eq $step.Platform) }
            $estimate = if ($null -ne $byPlatform[$step.Platform]) { $byPlatform[$step.Platform] } else { $overall }
            if ($null -eq $estimate) { return $null }
        }
        if ($step.Clock) {
            $elapsed = $step.Clock.Elapsed.TotalSeconds
            $estimate = [Math]::Max($estimate - $elapsed, 0.15 * $elapsed)
        }
        $sum += $estimate
        if ($samples.Count) { $known += $estimate }
        if ($step.Alone) { $serial += $estimate } else { $parallel += $estimate; $longest = [Math]::Max($longest, $estimate) }
    }
    return @{ Seconds = $serial + [Math]::Max($parallel / $V.Jobs, $longest); Confidence = $(if ($sum) { $known / $sum } else { 1.0 }) }
}

function Format-ValidationEta($V) {
    $eta = Get-ValidationEta $V
    if (-not $eta) { return 'calculating' }
    $unit = if ($eta.Seconds -lt 60) { 2 } elseif ($eta.Seconds -lt 600) { 30 } else { 60 }
    $text = '~' + (Format-ValidationTime ([Math]::Ceiling($eta.Seconds / $unit) * $unit))
    if ($eta.Confidence -lt 0.75) { $text += ' (low confidence)' }
    return $text
}

function Get-ValidationProgressLines($V, [int]$Width = 0) {
    $planned = Get-ValidationPlanned $V
    $done = @($V.Steps.Values | Where-Object { $_.Status -and $_.Status -ne 'SKIPPED' }).Count
    $percent = [int][Math]::Floor(100 * $done / [Math]::Max($planned, 1))
    if (-not $V.Closed) { $percent = [Math]::Min($percent, 99) }
    $fill = [int][Math]::Floor($percent * 30 / 100)
    $active = @($V.Steps.Values | Where-Object { -not $_.Status -and $_.Clock })
    $external = @($active | Where-Object External)
    if ($external.Count) { $active = $external }
    $running = @($active | Select-Object -First 3 | ForEach-Object { "$($_.Name) ($(Format-ValidationTime $_.Clock.Elapsed.TotalSeconds))" }) -join ', '
    if ($active.Count -gt 3) { $running += ", +$($active.Count - 3) more" }
    $counts = 'Passed: {0} | Failed: {1}' -f (Get-ValidationCount $V 'PASS'), (Get-ValidationCount $V 'FAIL', 'CRASH', 'TIMEOUT')
    $notRun = Get-ValidationCount $V 'BLOCKED', 'NOT RUN'
    if ($notRun) { $counts += " | Blocked or not run: $notRun" }
    $lines = @(
        '[{0}{1}] {2}%' -f ('=' * $fill), ('-' * (30 - $fill)), $percent
        "Stage:     $($V.Stage)"
        "Running:   $running"
        "Completed: $done/$planned"
        $counts
        "Elapsed:   $(Format-ValidationTime $V.Clock.Elapsed.TotalSeconds)"
        "ETA:       $(Format-ValidationEta $V)")
    if ($Width -gt 3) { $lines = @($lines | ForEach-Object { if ($_.Length -gt $Width) { $_.Substring(0, $Width - 3) + '...' } else { $_ } }) }
    return $lines
}

function Clear-ValidationProgress($V) {
    if (-not $V.Interactive -or -not $V.Drawn) { return }
    $escape = [char]27
    [Console]::Out.Write("$escape[$($V.Drawn)A`r$escape[0J")
    $V.Drawn = 0
}

# An interactive terminal redraws one area in place; other outputs get one line a minute while nothing finishes.
function Write-ValidationProgress($V, [switch]$Force) {
    if ($V.Verbose) { return }
    $now = $V.Clock.Elapsed.TotalSeconds
    if ($V.Interactive) {
        if (-not $Force -and $now - $V.LastDraw -lt 0.5) { return }
        $width = 100
        try { $width = [Math]::Max(20, [Console]::WindowWidth - 1) } catch { $null = $_ }
        $lines = @(Get-ValidationProgressLines $V $width)
        $escape = [char]27
        $text = if ($V.Drawn) { "$escape[$($V.Drawn)A`r" } else { '' }
        foreach ($line in $lines) { $text += "$escape[2K$line`n" }
        [Console]::Out.Write("$text$escape[0J")
        $V.Drawn = $lines.Count
    } elseif ($now - $V.LastDraw -ge 60) {
        $lines = @(Get-ValidationProgressLines $V)
        [Console]::WriteLine("   $($lines[2]) | $($lines[3]) | $($lines[5]) | $($lines[6])")
    } else { return }
    $V.LastDraw = $now
}

function Set-ValidationStage($V, [string]$Stage) {
    if ($V.Stage -eq $Stage) { return }
    $V.Stage = $Stage
    if (-not $V.Interactive) { [Console]::WriteLine("== $Stage") }
}

function Complete-ValidationStep($V, $Step, [string]$Status, [string]$Detail = '', $Code = $null, $Seconds = $null) {
    if ($Step.Status) { return }
    if ($Status -notin $script:ValidationStatuses) { throw "unknown validation status $Status" }
    $Step.Status = $Status
    $Step.Detail = $Detail -replace '[\r\n]+', ' '
    $Step.Code = $Code
    $Step.Seconds = if ($null -ne $Seconds) { [Math]::Round([double]$Seconds, 1) } elseif ($Step.Clock) { [Math]::Round($Step.Clock.Elapsed.TotalSeconds, 1) } else { 0.0 }
    if ($Status -eq 'SKIPPED') { return }
    if ($Status -eq 'PASS') { $V.Samples["$($V.Scope)|$($Step.Id)"] = $Step.Seconds }
    if ($Status -in 'FAIL', 'CRASH', 'TIMEOUT') { $Step.Failures = @(Get-ValidationFailureLines $Step.Log) }
    $footer = @('---', "Status:    $Status", "Exit code: $(if ($null -ne $Code) { Format-ExitCode $Code } else { 'none' })",
        "Duration:  $($Step.Seconds) s", "Diagnosis: $(if ($Step.Detail) { $Step.Detail } else { 'none' })")
    if (-not $Step.Writer -and -not (Test-Path -LiteralPath $Step.Log)) {
        Open-ValidationStepLog $V $Step
        if ($Step.Detail) { $Step.Writer.WriteLine("$($Status): $($Step.Detail)") }
    }
    if ($Step.Writer) {
        foreach ($line in $footer) { $Step.Writer.WriteLine($line) }
        $Step.Writer.Dispose()
        $Step.Writer = $null
    }
    $V.Log.WriteLine("[$($Step.Id)] $Status after $($Step.Seconds) s $($Step.Detail)")
    if ($V.Closing) { return }
    $done = @($V.Steps.Values | Where-Object { $_.Status -and $_.Status -ne 'SKIPPED' }).Count
    $bad = $Status -in $script:ValidationBad
    if ($V.Interactive) {
        if ($bad -and $Status -notin 'BLOCKED', 'NOT RUN') {
            Clear-ValidationProgress $V
            foreach ($line in Get-ValidationProblemLines $Step 3) { [Console]::WriteLine($line) }
        }
        Write-ValidationProgress $V -Force
    } else {
        [Console]::WriteLine(('[{0}/{1}] {2,-7} {3} ({4} s)' -f $done, (Get-ValidationPlanned $V), $Status, $Step.Name, $Step.Seconds))
        if ($bad) { foreach ($line in @(Get-ValidationProblemLines $Step 3 | Select-Object -Skip 1)) { [Console]::WriteLine($line) } }
        $V.LastDraw = $V.Clock.Elapsed.TotalSeconds
    }
    Write-ValidationSummary $V 'RUNNING'
}

function Get-ValidationProblemLines($Step, [int]$Shown) {
    "  $($Step.Status)  $($Step.Id) - $($Step.Name)$(if ($Step.Detail) { ": $($Step.Detail)" })"
    if ($Step.Status -in 'FAIL', 'CRASH', 'TIMEOUT') {
        $lines = if ($Step.Failures.Count) { @($Step.Failures | Select-Object -First $Shown) } else { @(Get-ValidationTail $Step.Log $Shown) }
        foreach ($line in $lines) { "        $line" }
        if ($Step.Failures.Count -gt $Shown) { "        ... $($Step.Failures.Count - $Shown) more in the log" }
    }
    "        Log: $($Step.Log)"
}

function Stop-WslOwned([string]$Distro, [string]$Owner) {
    if (-not $Distro -or -not $Owner) { return }
    $script = 'list() { for f in /proc/[0-9]*/environ; do p=${f%/environ}; p=${p#/proc/}; [ "$p" = "$$" ] && continue; ' +
        'grep -qsz -e "^SSF2T_RUN_OWNER=$1" "$f" && echo "$p"; done; }; pids=$(list "$1"); [ -z "$pids" ] && exit 0; ' +
        'kill -TERM $pids 2>/dev/null; sleep 2; pids=$(list "$1"); [ -z "$pids" ] || kill -KILL $pids 2>/dev/null; exit 0'
    try {
        $info = [Diagnostics.ProcessStartInfo]::new('wsl.exe')
        foreach ($argument in '-d', $Distro, '--exec', 'bash', '-c', $script, 'ssf2t-stop', $Owner) { $info.ArgumentList.Add($argument) }
        $info.UseShellExecute = $false
        $info.CreateNoWindow = $true
        $process = [Diagnostics.Process]::Start($info)
        if (-not $process.WaitForExit(30000)) { $process.Kill($true) }
    } catch { [Console]::WriteLine("The Linux processes of this run could not be stopped: $($_.Exception.Message)") }
}

function Stop-ValidationJob($Job) {
    try { if (-not $Job.Process.HasExited) { $Job.Process.Kill($true) } } catch { $null = $_ }
    Stop-WslOwned $Job.Step.Distro $Job.Owner
    try { $null = $Job.Process.WaitForExit(10000) } catch { $null = $_ }
}

function Start-ValidationJob($V, $Step) {
    $Step.Clock = [Diagnostics.Stopwatch]::StartNew()
    Set-ValidationStage $V $Step.Stage
    try {
        $extra = if ($Step.OnStart) { & $Step.OnStart $Step }
        Open-ValidationStepLog $V $Step
        $info = [Diagnostics.ProcessStartInfo]::new($Step.File)
        foreach ($argument in $Step.Arguments) { $info.ArgumentList.Add($argument) }
        if ($Step.Directory) { $info.WorkingDirectory = $Step.Directory }
        $info.UseShellExecute = $false
        $info.CreateNoWindow = $true
        $info.RedirectStandardInput = $true
        $info.RedirectStandardOutput = $true
        $info.RedirectStandardError = $true
        $info.StandardOutputEncoding = $script:ValidationUtf8
        $info.StandardErrorEncoding = $script:ValidationUtf8
        if ($Step.Environment) {
            $info.Environment.Clear()
            foreach ($key in $Step.Environment.Keys) { $info.Environment[$key] = "$($Step.Environment[$key])" }
        }
        if ($extra -is [Collections.IDictionary]) { foreach ($key in $extra.Keys) { $info.Environment[$key] = "$($extra[$key])" } }
        $owner = [guid]::NewGuid().ToString('N')
        $info.Environment['SSF2T_RUN_OWNER'] = $owner
        if ($Step.Distro) {
            $info.Environment['WSL_UTF8'] = '1'
            $info.Environment['WSLENV'] = (@($env:WSLENV, 'SSF2T_RUN_OWNER/u') | Where-Object { $_ }) -join ':'
        }
        $process = [Diagnostics.Process]::Start($info)
        $process.StandardInput.Close()
    } catch {
        $message = "could not start: $($_.Exception.Message)"
        if (-not $Step.Writer) { Open-ValidationStepLog $V $Step }
        Add-ValidationLine $V $Step "ERROR: $message"
        if ($Step.OnStop) { $null = & $Step.OnStop $Step 'FAIL' }
        Complete-ValidationStep $V $Step 'FAIL' $message
        return
    }
    $job = [pscustomobject]@{ Step = $Step; Process = $process; Owner = $owner; ExitedAt = $null
        Readers = @($process.StandardOutput, $process.StandardError); Pending = @($null, $null) }
    $job.Pending = @($job.Readers[0].ReadLineAsync(), $job.Readers[1].ReadLineAsync())
    $V.Running.Add($job)
}

function Read-ValidationJob($V, $Job) {
    foreach ($slot in 0, 1) {
        for ($count = 0; $count -lt 2000 -and $Job.Pending[$slot] -and $Job.Pending[$slot].IsCompleted; $count++) {
            $line = $Job.Pending[$slot].Result
            if ($null -eq $line) { $Job.Pending[$slot] = $null; break }
            $Job.Pending[$slot] = $Job.Readers[$slot].ReadLineAsync()
            Add-ValidationLine $V $Job.Step $line ($slot -eq 1)
        }
    }
}

function Complete-ValidationJob($V, $Job, [bool]$TimedOut) {
    $step = $Job.Step
    $code = $null
    if ($TimedOut) {
        $status = 'TIMEOUT'
        $detail = "no result within $($step.Timeout) s; the process and what it started were stopped"
        Add-ValidationLine $V $step "TIMEOUT: $detail"
    } else {
        $Job.Process.WaitForExit()
        $code = $Job.Process.ExitCode
        $status = Get-ValidationExitStatus $code
        $detail = if ($status -eq 'PASS') { '' } elseif ($status -eq 'NOT RUN') { "its local fixture is missing ($(Format-ExitCode $code))" } else { Format-ExitCode $code }
    }
    if ($step.OnStop) {
        $verdict = & $step.OnStop $step $status
        if ($verdict -is [Collections.IDictionary]) {
            $status = $verdict.Status
            $detail = $verdict.Detail
            if ($detail) { Add-ValidationLine $V $step $detail }
        }
    }
    $Job.Process.Dispose()
    $null = $V.Running.Remove($Job)
    Complete-ValidationStep $V $step $status $detail $code
}

function Invoke-ValidationBlockStep($V, $Step) {
    $Step.Clock = [Diagnostics.Stopwatch]::StartNew()
    Set-ValidationStage $V $Step.Stage
    Open-ValidationStepLog $V $Step
    Write-ValidationProgress $V -Force
    $status = 'PASS'
    $detail = ''
    try {
        & $Step.Run $Step *>&1 | ForEach-Object { Add-ValidationLine $V $Step "$_" }
        if ($Step.Verdict) { $status = $Step.Verdict.Status; $detail = $Step.Verdict.Detail }
    } catch {
        $status = 'FAIL'
        $detail = $_.Exception.Message
        Add-ValidationLine $V $Step "ERROR: $detail"
    }
    if ($detail -and $status -ne 'PASS') { Add-ValidationLine $V $Step "$($status): $detail" }
    Complete-ValidationStep $V $Step $status $detail
}

# External steps belong to a runner of another system, started by one of these steps. It reports them as
# "@@BEGIN id" and "@@END id|STATUS|code|seconds|detail" and writes their output to <CaptureDir>\<id>.out and .err.
function Import-ValidationCapture($V, $Step, [string]$CaptureDir) {
    foreach ($stream in 'out', 'err') {
        $path = Join-Path $CaptureDir "$($Step.RemoteId).$stream"
        if (Test-Path -LiteralPath $path) {
            foreach ($captured in [IO.File]::ReadLines($path)) { Add-ValidationLine $V $Step $captured ($stream -eq 'err') }
        }
    }
}

function Read-ValidationRemoteLine($V, [string]$Line, [string]$Prefix, [string]$CaptureDir, [string]$Stage) {
    if ($Line -match '^@@BEGIN (\S+)$') {
        $remote = $V.Steps["$Prefix$($Matches[1])"]
        if (-not $remote -or $remote.Status) { return }
        $remote.RemoteId = $Matches[1]
        $remote.Clock = [Diagnostics.Stopwatch]::StartNew()
        Set-ValidationStage $V $Stage
        Open-ValidationStepLog $V $remote
    } elseif ($Line -match '^@@END (\S+?)\|([A-Z ]+)\|(-?\d*)\|(\d+)\|?(.*)$') {
        $id, $status, $code, $seconds, $detail = $Matches[1], $Matches[2], $Matches[3], $Matches[4], $Matches[5]
        $remote = $V.Steps["$Prefix$id"]
        if (-not $remote -or $remote.Status) { return }
        $remote.RemoteId = $id
        $remote.Reported = $true
        if ($remote.Writer) { Import-ValidationCapture $V $remote $CaptureDir }
        if (-not $detail -and $status -ne 'PASS' -and $code) { $detail = "exit code $code" }
        Complete-ValidationStep $V $remote $status $detail $(if ($code) { [long]$code }) ([double]$seconds)
    }
}

# The other runner ended: what it never reported cannot pass.
function Close-ValidationRemote($V, [string]$Prefix, [string]$CaptureDir, [string]$HostStatus) {
    foreach ($remote in @($V.Steps.Values | Where-Object { $_.External -and $_.Id.StartsWith($Prefix) -and -not $_.Status })) {
        if (-not $remote.Clock) {
            Complete-ValidationStep $V $remote 'NOT RUN' "the runner that owns it ended before it ($HostStatus)"
            continue
        }
        Import-ValidationCapture $V $remote $CaptureDir
        $status = if ($HostStatus -in 'TIMEOUT', 'NOT RUN') { $HostStatus } else { 'CRASH' }
        Complete-ValidationStep $V $remote $status 'the runner that owns it ended while this step ran'
    }
}

# Starts what can start: plan order, a step waits for the steps it needs, and one marked Alone never shares the machine.
function Start-ValidationReady($V, [Collections.Generic.List[object]]$Queue) {
    $index = 0
    while ($index -lt $Queue.Count) {
        $step = $Queue[$index]
        $needed = @($step.Needs | ForEach-Object { $V.Steps[$_] } | Where-Object { $_ })
        $broken = $needed | Where-Object { $_.Status -and $_.Status -ne 'PASS' } | Select-Object -First 1
        if ($broken) {
            $Queue.RemoveAt($index)
            Complete-ValidationStep $V $step 'BLOCKED' "blocked by $($broken.Id) ($($broken.Status))"
            continue
        }
        if (@($needed | Where-Object { -not $_.Status }).Count) { $index++; continue }
        if ($V.Running.Count -and ($step.Alone -or $V.Running.Count -ge $V.Jobs -or @($V.Running | Where-Object { $_.Step.Alone }).Count)) { return }
        $Queue.RemoveAt($index)
        $reason = if ($step.Precheck) { & $step.Precheck $step }
        if ($reason) { Complete-ValidationStep $V $step $reason.Status $reason.Detail; continue }
        if ($step.Run) { Invoke-ValidationBlockStep $V $step } else { Start-ValidationJob $V $step }
    }
}

function Invoke-ValidationSteps($V, [object[]]$Steps) {
    $queue = [Collections.Generic.List[object]]::new()
    foreach ($step in $Steps) { if (-not $step.External -and -not $step.Status) { $queue.Add($step) } }
    Write-ValidationSummary $V 'RUNNING'
    while ($queue.Count -or $V.Running.Count) {
        Start-ValidationReady $V $queue
        if (-not $V.Running.Count) {
            foreach ($step in $queue) { Complete-ValidationStep $V $step 'BLOCKED' "the steps it needs never ran: $($step.Needs -join ', ')" }
            $queue.Clear()
            break
        }
        $pending = @($V.Running | ForEach-Object { $_.Pending } | Where-Object { $_ -and -not $_.IsCompleted })
        if ($pending.Count) { $null = [Threading.Tasks.Task]::WaitAny([Threading.Tasks.Task[]]$pending, 100) } else { Start-Sleep -Milliseconds 20 }
        foreach ($job in $V.Running.ToArray()) {
            Read-ValidationJob $V $job
            if ($job.Process.HasExited) {
                # Something the step left behind can hold its pipes open: after a grace period the step has ended all the same.
                if ($null -eq $job.ExitedAt) { $job.ExitedAt = $job.Step.Clock.Elapsed.TotalSeconds }
                if (-not ($job.Pending[0] -or $job.Pending[1]) -or $job.Step.Clock.Elapsed.TotalSeconds - $job.ExitedAt -ge $V.PipeGrace) {
                    Complete-ValidationJob $V $job $false
                }
            } elseif ($job.Step.Clock.Elapsed.TotalSeconds -ge $job.Step.Timeout) {
                Stop-ValidationJob $job
                Read-ValidationJob $V $job
                Complete-ValidationJob $V $job $true
            }
        }
        Write-ValidationProgress $V
    }
}

function Get-ValidationReport($V, [string]$State, [switch]$Compact) {
    "$($V.Title) $State"
    ''
    "Command:  $($V.Command)"
    "Started:  $($V.Started)"
    "Duration: $(Format-ValidationTime $V.Clock.Elapsed.TotalSeconds)"
    if (-not $Compact) { $V.Header }
    if ($V.Error) { "Runner error: $($V.Error)" }
    $counts = @($script:ValidationStatuses | ForEach-Object { "$(Get-ValidationCount $V $_) $_" }) -join ', '
    "Steps:    $($V.Steps.Count) ($counts)"
    $failed = @($V.Steps.Values | Where-Object { $_.Status -in 'FAIL', 'CRASH', 'TIMEOUT' })
    if ($failed.Count) {
        ''
        'FAILED'
        foreach ($step in $failed) {
            Get-ValidationProblemLines $step $(if ($Compact) { 5 } else { 40 })
            if (-not $Compact) { "        Duration: $($step.Seconds) s" }
        }
    }
    $unrun = @($V.Steps.Values | Where-Object { $_.Status -in 'BLOCKED', 'NOT RUN' })
    if ($unrun.Count) {
        ''
        'NOT EXECUTED (required, so the run does not pass)'
        $shown = if ($Compact) { 10 } else { $unrun.Count }
        foreach ($step in @($unrun | Select-Object -First $shown)) { "  $($step.Status)  $($step.Id): $($step.Detail)" }
        if ($unrun.Count -gt $shown) { "  ... $($unrun.Count - $shown) more in summary.txt" }
    }
    if ($V.Footer -and $State -ne 'RUNNING') { & $V.Footer ([bool]$Compact) }
    if (-not $Compact) {
        ''
        'STEPS'
        foreach ($step in @($V.Steps.Values | Where-Object { $_.Status -and $_.Status -ne 'SKIPPED' })) {
            '  {0,-8} {1,8:N1} s  {2,-44} {3}' -f $step.Status, $step.Seconds, $step.Id, $step.Name
        }
        $skipped = @($V.Steps.Values | Where-Object Status -eq 'SKIPPED')
        if ($skipped.Count) {
            ''
            'SKIPPED'
            foreach ($step in $skipped) { "  $($step.Id): $($step.Detail)" }
        }
    }
    ''
    "Summary:  $(Join-Path $V.Directory 'summary.txt')"
    "JSON:     $(Join-Path $V.Directory 'summary.json')"
    "Full log: $(Join-Path $V.Directory 'validation.log')"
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

function Read-ValidationText([string]$Path) {
    $reader = [IO.StreamReader]::new([IO.FileStream]::new($Path, 'Open', 'Read', 'ReadWrite'), $script:ValidationUtf8)
    try { return $reader.ReadToEnd() } finally { $reader.Dispose() }
}

function Write-ValidationSummary($V, [string]$State) {
    [IO.File]::WriteAllLines((Join-Path $V.Directory 'summary.txt'), [string[]]@(Get-ValidationReport $V $State), $script:ValidationUtf8)
    $totals = [ordered]@{ total = $V.Steps.Count }
    foreach ($status in $script:ValidationStatuses) { $totals[$status] = Get-ValidationCount $V $status }
    $json = [ordered]@{
        title = $V.Title; command = $V.Command; commit = $V.Commit; result = $State; started = $V.Started
        seconds = [Math]::Round($V.Clock.Elapsed.TotalSeconds, 1); directory = $V.Directory; log = (Join-Path $V.Directory 'validation.log')
        error = $V.Error; totals = $totals; compileErrors = @(Get-ValidationCompileErrors $V)
        steps = @($V.Steps.Values | ForEach-Object {
                [ordered]@{ id = $_.Id; name = $_.Name; stage = $_.Stage; platform = $_.Platform; status = $_.Status; exitCode = $_.Code
                    seconds = $_.Seconds; detail = $_.Detail; log = $_.Log; failures = @($_.Failures) } })
    }
    [IO.File]::WriteAllText((Join-Path $V.Directory 'summary.json'), (ConvertTo-Json $json -Depth 6), $script:ValidationUtf8)
    foreach ($name in 'summary.txt', 'summary.json', 'validation.log') {
        try { [IO.File]::WriteAllText((Join-Path $V.Latest $name), (Read-ValidationText (Join-Path $V.Directory $name)), $script:ValidationUtf8) }
        catch { $null = $_ }
    }
}

# Ends the run, also from a finally block after Ctrl+C. 0: all passed; 1: something required failed or did not run, or
# the run was interrupted; 2: partial (steps left out on purpose) with nothing failed.
function Complete-Validation($V, [switch]$Interrupted) {
    if ($V.Closed) { return }
    Clear-ValidationProgress $V
    $V.Interactive = $false
    $V.Closing = $true
    foreach ($job in $V.Running.ToArray()) {
        Stop-ValidationJob $job
        if ($job.Step.OnStop) { $null = & $job.Step.OnStop $job.Step 'NOT RUN' }
        $null = $V.Running.Remove($job)
        Complete-ValidationStep $V $job.Step 'NOT RUN' 'interrupted while running'
    }
    foreach ($step in @($V.Steps.Values | Where-Object { -not $_.Status })) {
        Complete-ValidationStep $V $step 'NOT RUN' $(if ($Interrupted) { 'the run was interrupted before it' } else { 'it never reported a result' })
    }
    $state = if ($Interrupted) { 'INTERRUPTED' } elseif ($V.Error -or (Get-ValidationCount $V $script:ValidationBad)) { 'FAILED' }
    elseif (Get-ValidationCount $V 'SKIPPED') { 'PARTIAL' } else { 'PASSED' }
    $V.Closed = $true
    $V.Log.WriteLine("$($V.Title) $state after $(Format-ValidationTime $V.Clock.Elapsed.TotalSeconds)")
    $V.Log.Dispose()
    Write-ValidationSummary $V $state
    Save-ValidationHistory $V
    [Console]::WriteLine('')
    foreach ($line in Get-ValidationReport $V $state -Compact) { [Console]::WriteLine($line) }
    Write-Host "RESULT: $state" -ForegroundColor @{ PASSED = 'Green'; FAILED = 'Red'; INTERRUPTED = 'Red'; PARTIAL = 'Yellow' }[$state]
    try { [Console]::OutputEncoding = $V.Encoding } catch { $null = $_ }
    return @{ PASSED = 0; FAILED = 1; INTERRUPTED = 1; PARTIAL = 2 }[$state]
}
