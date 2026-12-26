# One validation run: a numbered folder under build\logs\validation, steps run as captured processes (several at once
# when safe) and one progress area. _validation_report.ps1 groups the failures and writes the reports.
# Dot-sourced by tools\test.ps1 and tools\test-validation.ps1.

$script:ValidationBad = 'FAIL', 'CRASH', 'TIMEOUT', 'BLOCKED', 'NOT RUN'
$script:ValidationStatuses = @('PASS') + $script:ValidationBad + 'SKIPPED'
$script:ValidationUtf8 = [Text.UTF8Encoding]::new($false)
$script:ValidationStrictUtf8 = [Text.UTF8Encoding]::new($false, $true)
. (Join-Path $PSScriptRoot '_validation_report.ps1')
. (Join-Path $PSScriptRoot '_issues.ps1')

# A console Ctrl+C that reaches PowerShell stops the pipeline, so the script's "exit" never runs and "-File" reports 0.
# This handler runs before the host's and only counts; the third press is left to the host.
if (-not ('Ssf2tValidationInterrupt' -as [type])) {
    Add-Type -TypeDefinition @'
using System.Runtime.InteropServices;
using System.Threading;
public static class Ssf2tValidationInterrupt {
    delegate bool Handler(uint type);
    [DllImport("kernel32.dll")] static extern bool SetConsoleCtrlHandler(Handler handler, bool add);
    static readonly Handler handler = On;
    static int count;
    public static bool Requested { get { return Volatile.Read(ref count) > 0; } }
    static bool On(uint type) { return type <= 1 && Interlocked.Increment(ref count) < 3; }
    public static void Start() { Stop(); count = 0; SetConsoleCtrlHandler(handler, true); }
    public static void Stop() { SetConsoleCtrlHandler(handler, false); }
}
'@
}

function Start-ValidationInterrupt { [Ssf2tValidationInterrupt]::Start() }

function Stop-ValidationInterrupt { [Ssf2tValidationInterrupt]::Stop() }

function Test-ValidationInterrupt($V) {
    if (-not $V.Interrupted -and [Ssf2tValidationInterrupt]::Requested) {
        $V.Interrupted = $true
        $V.StopReason = 'the run was interrupted'
    }
    return $V.Interrupted
}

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
        Verdict = $null; Reported = $false; RemoteId = ''; Diagnosis = $null
    }
}

function New-Validation([string]$Root, [string]$Title, [string]$Command, [int]$Jobs = 1, [bool]$ShowVerbose = $false,
    [bool]$ShowFailures = $false, [bool]$FailFast = $false) {
    $Root = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Root)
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
        Steps = [ordered]@{}; Running = [Collections.Generic.List[object]]::new(); Stage = ''; Drawn = @(); DrawnText = ''; LastDraw = 0.0; PipeGrace = 10
        Closed = $false; Closing = $false; Encoding = $encoding; Footer = $null; Error = ''; Commit = ''; Latest = $latest
        Scope = ''; Issues = @(); HistoryPath = $historyPath; History = Read-ValidationHistory $historyPath; Samples = @{}
        ShowFailures = $ShowFailures; FailFast = $FailFast; StopReason = ''; Interrupted = $false; Symbolizer = $null; ConsoleSize = $null; LastSummary = -10.0
        Log = [IO.StreamWriter]::new([IO.FileStream]::new((Join-Path $directory 'validation.log'), 'Append', 'Write', 'ReadWrite'), $script:ValidationUtf8)
    }
    $v.Log.AutoFlush = $true
    $v.Log.WriteLine("$Title | $Command | started $($v.Started)")
    return $v
}

function Add-ValidationStep($V, $Step) {
    if ($V.Steps.Contains($Step.Id)) { throw "two validation steps are named $($Step.Id)" }
    $file = ($Step.Id -replace '/', '-') -replace '[^A-Za-z0-9._-]+', '_'
    $Step.Log = Join-Path $V.Directory "suites\$file.log"
    $V.Steps[$Step.Id] = $Step
}

# A runner that ends before reporting any step says why on stderr.
function Get-ValidationFailureCause([string]$Summary, [string]$Path, [int]$Count = 3) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $Summary }
    $errors = @((Read-ValidationText $Path) -split "`r?`n" | ForEach-Object { if ($_ -match '^\[stderr\] (.*\S)') { $Matches[1] } } | Select-Object -Last $Count)
    if (-not $errors.Count) { return $Summary }
    return "$($Summary): $($errors -join ' / ')"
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

# Logs are text: terminal colors go, any other control character stays visible as \xNN.
function ConvertTo-ValidationText([string]$Line) {
    $Line = $Line -replace "$([char]27)\[[0-9;?]*[A-Za-z]", ''
    if ($Line -notmatch '[\x00-\x08\x0B-\x1F\x7F]') { return $Line }
    return [regex]::Replace($Line, '[\x00-\x08\x0B-\x1F\x7F]', { param($match) '\x{0:X2}' -f [int][char]$match.Value })
}

function Add-ValidationLine($V, $Step, [string]$Line, [bool]$IsError = $false) {
    $Line = ConvertTo-ValidationText $Line
    if ($Step.OnLine) { $null = & $Step.OnLine $Line $Step }
    if ($IsError) { $Line = "[stderr] $Line" }
    if ($Step.Writer) { $Step.Writer.WriteLine($Line) }
    $V.Log.WriteLine("[$($Step.Id)] $Line")
    if ($V.Verbose) { [Console]::WriteLine($Line) }
}

# Steps by status; Planned leaves out the skipped ones, Done has a result, Executed really ran.
function Get-ValidationTotals($V) {
    $totals = [ordered]@{}
    foreach ($status in $script:ValidationStatuses) { $totals[$status] = 0 }
    $open = 0
    foreach ($step in $V.Steps.Values) { if ($step.Status) { $totals[$step.Status]++ } else { $open++ } }
    $done = $V.Steps.Count - $open - $totals['SKIPPED']
    return @{ ByStatus = $totals; Planned = $done + $open; Done = $done; Executed = $done - $totals['BLOCKED'] - $totals['NOT RUN'] }
}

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
        $written = "$($V.HistoryPath).$PID.tmp"
        [IO.File]::WriteAllText($written, (ConvertTo-Json ([ordered]@{ schema = 1; steps = $history }) -Depth 4), $script:ValidationUtf8)
        [IO.File]::Move($written, $V.HistoryPath, $true)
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
    $text = Format-ValidationTime ([Math]::Ceiling($eta.Seconds / $unit) * $unit)
    if ($eta.Confidence -lt 0.75) { $text += ' (low confidence)' }
    return $text
}

# The first text that fits, else the last one cut short: a line that wraps would break the redraw.
function Get-ValidationFit([string[]]$Texts, [int]$Width) {
    foreach ($text in $Texts) { if ($Width -le 0 -or $text.Length -le $Width) { return $text } }
    $last = $Texts[-1]
    if ($Width -le 3) { return $last.Substring(0, $Width) }
    return $last.Substring(0, $Width - 3) + '...'
}

function Get-ValidationShortId($Step) { return $Step.Id -replace '^(windows|linux|cross)/', '' }

function Get-ValidationPlatforms($V) {
    return @($V.Steps.Values | Where-Object { $_.Status -ne 'SKIPPED' } | ForEach-Object { $_.Platform } | Select-Object -Unique)
}

function Get-ValidationHeader($V) {
    "$($V.Title) - Validation"
    "Run $((Split-Path $V.Directory -Leaf) -replace '^run_', '') | $((Get-ValidationPlatforms $V) -join ' + ')"
}

function Get-ValidationProgressLines($V, [int]$Width = 0) {
    $totals = Get-ValidationTotals $V
    $percent = [int][Math]::Floor(100 * $totals.Done / [Math]::Max($totals.Planned, 1))
    if (-not $V.Closed) { $percent = [Math]::Min($percent, 99) }
    $bar = if ($Width -gt 0) { [Math]::Max(5, [Math]::Min(30, $Width - 7)) } else { 30 }
    $fill = [int][Math]::Floor($percent * $bar / 100)
    $active = @($V.Steps.Values | Where-Object { -not $_.Status -and $_.Clock })
    $external = @($active | Where-Object External)
    if ($external.Count) { $active = $external }
    $ids = @($active | ForEach-Object { Get-ValidationShortId $_ })
    $running = @(for ($shown = [Math]::Min(3, $ids.Count); $shown -gt 0; $shown--) {
            $text = $ids[0..($shown - 1)] -join ', '
            if ($ids.Count -gt $shown) { $text += ", +$($ids.Count - $shown)" }
            "Running: $text"
        })
    if (-not $running.Count) { $running = @('Running:') }
    $counts = @(@('Passed', 'Pass', 'P', $totals.ByStatus['PASS'], $true), @('Failed', 'Fail', 'F', $totals.ByStatus['FAIL'], $true),
        @('Crashed', 'Crash', 'C', $totals.ByStatus['CRASH'], $true), @('Timed out', 'Time', 'T', $totals.ByStatus['TIMEOUT'], $false),
        @('Blocked', 'Block', 'B', $totals.ByStatus['BLOCKED'], $false), @('Not run', 'NoRun', 'N', $totals.ByStatus['NOT RUN'], $false) |
            Where-Object { $_[4] -or $_[3] })
    $eta = Format-ValidationEta $V
    $shortEta = $eta -replace ' \(.*', ''
    $elapsed = "Elapsed: $(Format-ValidationTime $V.Clock.Elapsed.TotalSeconds)"
    $lines = @(
        Get-ValidationHeader $V
        ''
        '[{0}{1}] {2}%' -f ('=' * $fill), ('-' * ($bar - $fill)), $percent
        "Stage: $($V.Stage)"
        Get-ValidationFit $running $Width
        "Completed: $($totals.Done)/$($totals.Planned)"
        Get-ValidationFit @(0..2 | ForEach-Object { $name = $_; @($counts | ForEach-Object { "$($_[$name]): $($_[3])" }) -join $(if ($name -lt 2) { ' | ' } else { ' ' }) }) $Width
        Get-ValidationFit @("$elapsed | ETA: $eta", "$elapsed | ETA: $shortEta", "ETA: $shortEta") $Width)
    if ($Width -gt 0) { $lines = @($lines | ForEach-Object { Get-ValidationFit $_ $Width }) }
    return $lines
}

function Get-ValidationConsoleSize($V) {
    if ($V.ConsoleSize) { return $V.ConsoleSize }
    try { return @([Console]::WindowWidth, [Console]::WindowHeight) } catch { return @(101, 50) }
}

# Goes back to the first row of the area. A window made narrower since then has wrapped the lines into more rows.
function Get-ValidationRewind($V, [int]$Columns) {
    $rows = 0
    foreach ($length in $V.Drawn) { $rows += [Math]::Max(1, [int][Math]::Ceiling($length / [Math]::Max(1, $Columns))) }
    if ($rows) { return "$([char]27)[${rows}A`r" }
    return ''
}

function Clear-ValidationProgress($V) {
    if (-not $V.Interactive -or -not $V.Drawn.Count) { return }
    [Console]::Out.Write("$(Get-ValidationRewind $V (Get-ValidationConsoleSize $V)[0])$([char]27)[0J")
    $V.Drawn = @()
    $V.DrawnText = ''
}

# An interactive terminal redraws one area in place; other outputs get one line a minute.
function Write-ValidationProgress($V, [switch]$Force) {
    if ($V.Verbose) { return }
    $now = $V.Clock.Elapsed.TotalSeconds
    if (-not $V.Interactive) {
        if ($now - $V.LastDraw -lt 60) { return }
        $lines = @(Get-ValidationProgressLines $V)
        [Console]::WriteLine("$($lines[6]) | $($lines[7]) | $($lines[8])")
        $V.LastDraw = $now
        return
    }
    if (-not $Force -and $now - $V.LastDraw -lt 0.25) { return }
    $V.LastDraw = $now
    $columns, $rows = Get-ValidationConsoleSize $V
    $lines = @(Get-ValidationProgressLines $V ([Math]::Max(10, $columns - 1)))
    if ($rows -le $lines.Count) { $lines = @($lines[3, 7, 8, 6] | Select-Object -First ([Math]::Max(1, $rows - 1))) }
    $text = "$columns|$($lines -join "`n")"
    if ($text -eq $V.DrawnText) { return }
    $escape = [char]27
    $drawing = @($lines | ForEach-Object {
            $line = if ($_ -match '^P(assed|ass)?: \d') { $_ -replace '\b(Failed|Fail|F|Crashed|Crash|C|Timed out|Time|T): [1-9]\d*', "$escape[31m`$0$escape[0m" } else { $_ }
            "$line$escape[K`n" }) -join ''
    [Console]::Out.Write("$escape[?25l$(Get-ValidationRewind $V $columns)$drawing$escape[0J$escape[?25h")
    $V.Drawn = @($lines | ForEach-Object { $_.Length })
    $V.DrawnText = $text
}

function Set-ValidationStage($V, [string]$Stage) {
    if ($V.Stage -eq $Stage) { return }
    $V.Stage = $Stage
    if (-not $V.Interactive) { [Console]::WriteLine("Stage: $Stage") }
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
    if ($Status -in 'FAIL', 'CRASH', 'TIMEOUT') {
        $Step.Failures = @(Get-ValidationFailureLines $Step.Log)
        $Step.Diagnosis = Get-ValidationDiagnosis $Step
        if ($V.FailFast -and -not $V.StopReason) { $V.StopReason = "-FailFast stopped the run after $($Step.Id) $Status" }
    }
    $V.Log.WriteLine("[$($Step.Id)] $Status after $($Step.Seconds) s $($Step.Detail)")
    if ($V.Closing) { return }
    if ($V.Verbose) {
        $totals = Get-ValidationTotals $V
        [Console]::WriteLine(('[{0}/{1}] {2,-7} {3} ({4} s)' -f $totals.Done, $totals.Planned, $Status, $Step.Id, $Step.Seconds))
    } elseif ($V.Interactive) { Write-ValidationProgress $V }
    Write-ValidationSummary $V 'RUNNING'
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
        if (Test-ValidationInterrupt $V) {
            if ($Step.OnStop) { $null = & $Step.OnStop $Step 'NOT RUN' }
            Complete-ValidationStep $V $Step 'NOT RUN' "$($V.StopReason), while this step was starting"
            return
        }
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
    if ((Test-ValidationInterrupt $V) -and $status -ne 'PASS') { $status = 'NOT RUN'; $detail = "$($V.StopReason), while this step ran" }
    if ($detail -and $status -ne 'PASS') { Add-ValidationLine $V $Step "$($status): $detail" }
    Complete-ValidationStep $V $Step $status $detail
}

# The lines of a captured stream. Bytes that are not UTF-8 become \xNN.
function Read-ValidationCapture([string]$Path) {
    $bytes = [IO.File]::ReadAllBytes($Path)
    $binary = $false
    try { $text = $script:ValidationStrictUtf8.GetString($bytes) } catch {
        $binary = $true
        $text = @([Text.Encoding]::Latin1.GetString($bytes) -split "`n" | ForEach-Object {
                $line = $_
                try { $script:ValidationStrictUtf8.GetString([Text.Encoding]::Latin1.GetBytes($line)) }
                catch { [regex]::Replace($line, '[\x80-\xFF]', { param($match) '\x{0:X2}' -f [int][char]$match.Value }) }
            }) -join "`n"
    }
    if ($text -match '[\x00-\x08]') { $binary = $true }
    $lines = @($text -split "`r?`n")
    if ($lines[-1] -eq '') { $lines = @($lines | Select-Object -SkipLast 1) }
    return @{ Lines = $lines; Binary = $binary }
}

# External steps belong to a runner of another system, started by one of these steps. It reports them as
# "@@BEGIN id" and "@@END id|STATUS|code|seconds|detail" and writes their output to <CaptureDir>\<id>.out and .err.
function Import-ValidationCapture($V, $Step, [string]$CaptureDir) {
    foreach ($stream in 'out', 'err') {
        $path = Join-Path $CaptureDir "$($Step.RemoteId).$stream"
        if (-not (Test-Path -LiteralPath $path)) { continue }
        $captured = Read-ValidationCapture $path
        foreach ($line in $captured.Lines) { Add-ValidationLine $V $Step $line ($stream -eq 'err') }
        if ($captured.Binary) { Add-ValidationLine $V $Step "(bytes that are not text are shown as \xNN; the raw output is $(Split-Path $CaptureDir -Leaf)\$(Split-Path $path -Leaf))" }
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
            Complete-ValidationStep $V $remote 'NOT RUN' $(if ($V.StopReason) { $V.StopReason } else { "the runner that owns it ended before it ($HostStatus)" })
            continue
        }
        Import-ValidationCapture $V $remote $CaptureDir
        $status = if ($HostStatus -in 'TIMEOUT', 'NOT RUN') { $HostStatus } else { 'CRASH' }
        Complete-ValidationStep $V $remote $status $(if ($V.StopReason) { "$($V.StopReason), while this step ran" } else { 'the runner that owns it ended while this step ran' })
    }
}

# Starts what can start: plan order, a step waits for the steps it needs, and one marked Alone never shares the machine.
function Start-ValidationReady($V, [Collections.Generic.List[object]]$Queue) {
    $index = 0
    while ($index -lt $Queue.Count -and -not (Test-ValidationInterrupt $V) -and -not $V.StopReason) {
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
        if (Test-ValidationInterrupt $V) { Complete-ValidationStep $V $step 'NOT RUN' "$($V.StopReason), while this step was starting"; return }
        if ($reason) { Complete-ValidationStep $V $step $reason.Status $reason.Detail; continue }
        if ($step.Run) { Invoke-ValidationBlockStep $V $step } else { Start-ValidationJob $V $step }
    }
}

function Invoke-ValidationSteps($V, [object[]]$Steps) {
    $queue = [Collections.Generic.List[object]]::new()
    foreach ($step in $Steps) { if (-not $step.External -and -not $step.Status) { $queue.Add($step) } }
    Write-ValidationSummary $V 'RUNNING'
    if (-not $V.Interactive) { foreach ($line in @(Get-ValidationHeader $V) + '') { [Console]::WriteLine($line) } }
    while (($queue.Count -or $V.Running.Count) -and -not (Test-ValidationInterrupt $V) -and -not $V.StopReason) {
        Start-ValidationReady $V $queue
        if ($V.StopReason) { break }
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

function Read-ValidationText([string]$Path) {
    $reader = [IO.StreamReader]::new([IO.FileStream]::new($Path, 'Open', 'Read', 'ReadWrite'), $script:ValidationUtf8)
    try { return $reader.ReadToEnd() } finally { $reader.Dispose() }
}

# Ends the run, also from a finally block after Ctrl+C. 0: all passed; 1: something required failed or did not run, or
# the run was interrupted; 2: partial (steps left out on purpose) with nothing failed.
function Complete-Validation($V, [switch]$Interrupted) {
    if ($V.Closed) { return }
    $terminal = $V.Interactive
    Clear-ValidationProgress $V
    $V.Interactive = $false
    $V.Closing = $true
    $Interrupted = (Test-ValidationInterrupt $V) -or $Interrupted
    if ($Interrupted) { $V.StopReason = 'the run was interrupted' }
    foreach ($job in $V.Running.ToArray()) {
        Stop-ValidationJob $job
        Read-ValidationJob $V $job
        if ($job.Step.OnStop) { $null = & $job.Step.OnStop $job.Step 'NOT RUN' }
        $null = $V.Running.Remove($job)
        Complete-ValidationStep $V $job.Step 'NOT RUN' "$(if ($V.StopReason) { $V.StopReason } else { 'the run ended' }), while this step ran"
    }
    foreach ($step in @($V.Steps.Values | Where-Object { -not $_.Status })) {
        $owner = if ($step.External -and -not $V.StopReason) { $step.Needs | ForEach-Object { $V.Steps[$_] } | Where-Object { $_ -and $_.Status -notin 'PASS', 'SKIPPED' } | Select-Object -First 1 }
        if ($owner) { Complete-ValidationStep $V $step 'BLOCKED' "blocked by $($owner.Id) ($($owner.Status))"; continue }
        Complete-ValidationStep $V $step 'NOT RUN' $(if ($V.StopReason) { $V.StopReason } else { 'it never reported a result' })
    }
    $counts = (Get-ValidationTotals $V).ByStatus
    $state = if ($Interrupted) { 'INTERRUPTED' }
    elseif ($V.Error -or @($script:ValidationBad | Where-Object { $counts[$_] }).Count) { 'FAILED' }
    elseif ($counts['SKIPPED']) { 'PARTIAL' } else { 'PASSED' }
    $V.Closed = $true
    if (-not $Interrupted) { Resolve-ValidationSymbols $V }
    $V.Log.WriteLine("$($V.Title) $state after $(Format-ValidationTime $V.Clock.Elapsed.TotalSeconds)")
    $V.Log.Dispose()
    Write-ValidationSummary $V $state
    Save-ValidationHistory $V
    # Ctrl+C while the reports were written: the run did not end, whatever its steps say.
    if ($state -ne 'INTERRUPTED' -and (Test-ValidationInterrupt $V)) {
        $state = 'INTERRUPTED'
        [IO.File]::AppendAllText((Join-Path $V.Directory 'validation.log'), "$($V.Title) $state while its reports were written`n", $script:ValidationUtf8)
        Write-ValidationSummary $V $state
    }
    $lines = @(Get-ValidationFinalLines $V $state $(if ($terminal) { [Math]::Max(20, (Get-ValidationConsoleSize $V)[0] - 1) } else { 110 }))
    if ($V.ShowFailures -and ($failures = @(Get-ValidationFailureList $V))) { $lines = @($lines | Select-Object -SkipLast 1) + $failures + '' + $lines[-1] }
    if ($terminal) { $lines[0] = "$([char]27)[$(@{ PASSED = 32; PARTIAL = 33 }[$state] ?? 31)m$($lines[0])$([char]27)[0m" }
    foreach ($line in $lines) { [Console]::WriteLine($line) }
    try { [Console]::OutputEncoding = $V.Encoding } catch { $null = $_ }
    return @{ PASSED = 0; FAILED = 1; INTERRUPTED = 1; PARTIAL = 2 }[$state]
}
