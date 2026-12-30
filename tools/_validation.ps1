# One validation run: a numbered folder under build\logs\validation, steps run as captured processes (several at once
# when safe) and one progress area. _validation_report.ps1 groups the failures and writes the reports.
# Dot-sourced by tools\test.ps1 and tools\test-validation.ps1.

$script:ValidationBad = 'FAIL', 'CRASH', 'TIMEOUT', 'BLOCKED', 'NOT RUN'
$script:ValidationStatuses = @('PASS') + $script:ValidationBad + 'SKIPPED'
$script:ValidationUtf8 = [Text.UTF8Encoding]::new($false)
$script:ValidationStrictUtf8 = [Text.UTF8Encoding]::new($false, $true)
# A terminal keeps the types it has compiled, so an older copy would be used with this newer script.
$engineSource = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'ValidationOutput.cs'))
if (-not ('Ssf2tStepOutput' -as [type])) {
    Add-Type -TypeDefinition $engineSource
    [AppDomain]::CurrentDomain.SetData('Ssf2tValidationOutput', $engineSource)
} elseif ($null -ne [AppDomain]::CurrentDomain.GetData('Ssf2tValidationOutput') -and [AppDomain]::CurrentDomain.GetData('Ssf2tValidationOutput') -cne $engineSource) {
    throw 'tools\ValidationOutput.cs changed since this terminal loaded it: run the tests in a new terminal'
}
. (Join-Path $PSScriptRoot '_validation_report.ps1')
. (Join-Path $PSScriptRoot '_issues.ps1')
. (Join-Path $PSScriptRoot '_evidence.ps1')

# A console Ctrl+C that reaches PowerShell stops the pipeline, so the script's "exit" never runs and "-File" reports 0.
# This handler runs before the host's and only counts; the third press is left to the host, unless
# the run is already being closed: stopping that would lose the reports and the exit code.
# The number goes up with every change of the class, for the same reason.
if (-not ('Ssf2tValidationInterrupt2' -as [type])) {
    Add-Type -TypeDefinition @'
using System.Runtime.InteropServices;
using System.Threading;
public static class Ssf2tValidationInterrupt2 {
    delegate bool Handler(uint type);
    [DllImport("kernel32.dll")] static extern bool SetConsoleCtrlHandler(Handler handler, bool add);
    static readonly Handler handler = On;
    static int count;
    public static volatile bool Closing;
    public static bool Requested { get { return Volatile.Read(ref count) > 0; } }
    static bool On(uint type) { return type <= 1 && Interlocked.Increment(ref count) < (Closing ? 10 : 3); }
    public static void Start() { Stop(); count = 0; Closing = false; SetConsoleCtrlHandler(handler, true); }
    public static void Stop() { SetConsoleCtrlHandler(handler, false); }
}
'@
}

function Start-ValidationInterrupt { [Ssf2tValidationInterrupt2]::Start() }

function Stop-ValidationInterrupt { [Ssf2tValidationInterrupt2]::Stop() }

function Test-ValidationInterrupt($V) {
    if (-not $V.Interrupted -and [Ssf2tValidationInterrupt2]::Requested) {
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
        [scriptblock]$OnLine, [scriptblock]$OnStop, [string]$Distro, [switch]$External, [object]$Data, [int]$Weight = 1, [string]$Lane)
    [pscustomobject]@{
        Id = $Id; Name = $Name; Stage = $Stage; Platform = $Platform; File = $File; Arguments = $Arguments; Run = $Run; Needs = $Needs
        Areas = $Areas; Alone = [bool]($Alone -or $Run); Timeout = $Timeout; Directory = $Directory; Environment = $Environment
        Precheck = $Precheck; OnStart = $OnStart; OnLine = $OnLine; OnStop = $OnStop; Distro = $Distro; External = [bool]$External
        Data = $Data; Status = ''; Code = $null; Seconds = 0.0; Detail = ''; Failures = @(); Log = ''; Writer = $null; Clock = $null
        Verdict = $null; Reported = $false; RemoteId = ''; Diagnosis = $null; Timing = ''
        Weight = $Weight; Lane = $Lane; Key = $null; Reused = $null; Outcome = ''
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
        SummarySeconds = 0.0; LatestLog = 0L; Screen = [Ssf2tScreen]::new(); Activity = [Threading.AutoResetEvent]::new($false)
        Log = New-ValidationLog (Join-Path $directory 'validation.log')
        EvidencePath = (Join-Path $Root 'evidence.jsonl'); Evidence = Read-ValidationEvidence (Join-Path $Root 'evidence.jsonl')
        Resume = $false; KeyOf = $null; ChangedKeys = $null; ResumeCommand = ''; Limit = 0.0; OutOfTime = $false; LongFirst = $false; TempCount = 0
    }
    $v.Log.WriteLine("$Title | $Command | started $($v.Started)")
    return $v
}

function New-ValidationLog([string]$Path) { return [Ssf2tLogFile]::new($Path) }

function Add-ValidationStep($V, $Step) {
    if ($V.Steps.Contains($Step.Id)) { throw "two validation steps are named $($Step.Id)" }
    $file = ($Step.Id -replace '/', '-') -replace '[^A-Za-z0-9._-]+', '_'
    $Step.Log = Join-Path $V.Directory "suites\$file.log"
    $V.Steps[$Step.Id] = $Step
}

function Format-ValidationCommand($Step) {
    if (-not $Step.File) { return "(in tools\test.ps1: $($Step.Name))" }
    return (@($Step.File) + $Step.Arguments | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }) -join ' '
}

function Open-ValidationStepLog($V, $Step) {
    $Step.Writer = New-ValidationLog $Step.Log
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
    $Line = [Ssf2tStepOutput]::Clean($Line)
    if ($Step.OnLine) { $null = & $Step.OnLine $Line $Step }
    if ($IsError) { $Line = "[stderr] $Line" }
    if ($Step.Writer) { $Step.Writer.WriteLine($Line) }
    $V.Log.WriteLine("[$($Step.Id)] $Line")
    if ($V.Verbose) { $V.Screen.Echo($Line) }
}

# Steps by status; Planned leaves out the skipped ones, Done has a result, Executed really ran, Open waits or runs.
function Get-ValidationTotals($V) {
    $totals = [ordered]@{}
    foreach ($status in $script:ValidationStatuses) { $totals[$status] = 0 }
    $open = [Collections.Generic.List[object]]::new()
    $skipped = $reused = $cancelled = $pending = 0
    foreach ($step in $V.Steps.Values) {
        $status = $step.Status
        if ($step.Reused) { $reused++ } elseif ($step.Outcome -eq 'CANCELLED') { $cancelled++ } elseif ($step.Outcome -eq 'PENDING') { $pending++ }
        if ($status -eq 'SKIPPED') { $skipped++ } elseif ($status) { $totals[$status]++ } else { $open.Add($step) }
    }
    $totals['SKIPPED'] = $skipped
    $done = $V.Steps.Count - $open.Count - $skipped
    return @{ ByStatus = $totals; Planned = $done + $open.Count; Done = $done; Executed = $done - $totals['BLOCKED'] - $totals['NOT RUN']; Open = $open
        Reused = $reused; Cancelled = $cancelled; Pending = $pending }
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
    } catch { $V.Screen.WriteLine("The step timings could not be saved: $($_.Exception.Message)") }
}

# The average duration of the passed steps, of each platform and ('') of all.
function Get-ValidationAverages($V) {
    $sums = @{}
    foreach ($step in $V.Steps.Values) {
        if ($step.Status -ne 'PASS' -or $step.Reused) { continue }
        foreach ($key in '', $step.Platform) {
            if (-not $sums.ContainsKey($key)) { $sums[$key] = @(0.0, 0) }
            $sums[$key][0] += $step.Seconds
            $sums[$key][1]++
        }
    }
    $averages = @{}
    foreach ($key in $sums.Keys) { $averages[$key] = $sums[$key][0] / $sums[$key][1] }
    return $averages
}

# Seconds left and how much of them rests on earlier runs; $null without any basis.
function Get-ValidationEta($V, $Open = (Get-ValidationTotals $V).Open) {
    $external = $false
    foreach ($step in $Open) { if ($step.External) { $external = $true; break } }
    $averages = $null
    $serial = $parallel = $longest = $sum = $known = 0.0
    $lanes = @{}
    foreach ($step in $Open) {
        # The host of a runner of another system lasts as long as the steps of that runner.
        if ($external -and $step.Distro -and $step.OnLine) { continue }
        $estimate = Get-ValidationEstimate $V $step
        $samples = $null -ne $estimate
        if (-not $samples) {
            if ($null -eq $averages) { $averages = Get-ValidationAverages $V }
            $estimate = $averages[$step.Platform] ?? $averages['']
            if ($null -eq $estimate) { return $null }
        }
        if ($step.Clock) {
            $elapsed = $step.Clock.Elapsed.TotalSeconds
            $estimate = [Math]::Max($estimate - $elapsed, 0.15 * $elapsed)
        }
        $sum += $estimate
        if ($samples) { $known += $estimate }
        if ($step.Alone) { $serial += $estimate } else { $parallel += $estimate * (Get-ValidationWeight $V $step); $lanes[$step.Lane] += $(if ($step.Lane) { $estimate }); $longest = [Math]::Max([Math]::Max($longest, $estimate), [double]$lanes[$step.Lane]) }
    }
    return @{ Seconds = $serial + [Math]::Max($parallel / $V.Jobs, $longest); Confidence = $(if ($sum) { $known / $sum } else { 1.0 }) }
}

function Format-ValidationEta($V, $Open = (Get-ValidationTotals $V).Open) {
    $eta = Get-ValidationEta $V $Open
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
    $platforms = [ordered]@{}
    foreach ($step in $V.Steps.Values) { if ($step.Status -ne 'SKIPPED') { $platforms[$step.Platform] = $true } }
    return @($platforms.Keys)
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
    $active = @(foreach ($step in $totals.Open) { if ($step.Clock) { $step } })
    $external = @(foreach ($step in $active) { if ($step.External) { $step } })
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
    $eta = Format-ValidationEta $V $totals.Open
    $shortEta = $eta -replace ' \(.*', ''
    $elapsed = "Elapsed: $(Format-ValidationTime $V.Clock.Elapsed.TotalSeconds)"
    if ($V.Limit) { $elapsed += " | Left: $(Format-ValidationTime ([Math]::Max(0.0, (Get-ValidationTimeLeft $V)))) of $(Format-ValidationTime $V.Limit)" }
    $completed = "Completed: $($totals.Done)/$($totals.Planned)"
    if ($V.Resume -or $V.Limit) { $completed += " | Reused: $($totals.Reused) | Pending: $($totals.Open.Count - $active.Count + $totals.Pending)" }
    $lines = @(
        Get-ValidationHeader $V
        ''
        '[{0}{1}] {2}%' -f ('=' * $fill), ('-' * ($bar - $fill)), $percent
        "Stage: $($V.Stage)"
        Get-ValidationFit $running $Width
        $completed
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
    $V.Screen.Write("$(Get-ValidationRewind $V (Get-ValidationConsoleSize $V)[0])$([char]27)[0J")
    $V.Drawn = @()
    $V.DrawnText = ''
}

# An interactive terminal redraws one area in place; other outputs get one line a minute. While the terminal has not
# taken the last picture yet there is no new one, and nothing here asks it anything.
function Write-ValidationProgress($V, [switch]$Force) {
    if ($V.Verbose) { return }
    $now = $V.Clock.Elapsed.TotalSeconds
    if (-not $V.Interactive) {
        if ($now - $V.LastDraw -lt 60) { return }
        $lines = @(Get-ValidationProgressLines $V)
        $V.Screen.WriteLine("$($lines[6]) | $($lines[7]) | $($lines[8])")
        $V.LastDraw = $now
        return
    }
    if (-not $Force -and $now - $V.LastDraw -lt 0.25) { return }
    if (-not $V.Screen.WaitIdle($(if ($Force) { 200 } else { 0 }))) { return }
    $columns, $rows = Get-ValidationConsoleSize $V
    $lines = @(Get-ValidationProgressLines $V ([Math]::Max(10, $columns - 1)))
    if ($rows -le $lines.Count) { $lines = @($lines[3, 7, 8, 6] | Select-Object -First ([Math]::Max(1, $rows - 1))) }
    $text = "$columns|$($lines -join "`n")"
    $V.LastDraw = $V.Clock.Elapsed.TotalSeconds
    if ($text -eq $V.DrawnText) { return }
    $escape = [char]27
    $drawing = @($lines | ForEach-Object {
            $line = if ($_ -match '^P(assed|ass)?: \d') { $_ -replace '\b(Failed|Fail|F|Crashed|Crash|C|Timed out|Time|T): [1-9]\d*', "$escape[31m`$0$escape[0m" } else { $_ }
            "$line$escape[K`n" }) -join ''
    $V.Screen.Write("$escape[?25l$(Get-ValidationRewind $V $columns)$drawing$escape[0J$escape[?25h")
    $V.Drawn = @($lines | ForEach-Object { $_.Length })
    $V.DrawnText = $text
}

function Set-ValidationStage($V, [string]$Stage) {
    if ($V.Stage -eq $Stage) { return }
    $V.Stage = $Stage
    if (-not $V.Interactive) { $V.Screen.WriteLine("Stage: $Stage") }
}

# A step whose output did not reach the logs cannot pass.
function Get-ValidationLogLoss($V, $Step) {
    if (-not $Step.Writer) { return }
    $Step.Writer.Flush()
    if ($Step.Writer.Failure) { return "its log could not be written: $($Step.Writer.Failure)" }
    if ($V.Log.Failure) { return "validation.log could not be written: $($V.Log.Failure)" }
}

function Complete-ValidationStep($V, $Step, [string]$Status, [string]$Detail = '', $Code = $null, $Seconds = $null) {
    if ($Step.Status) { return }
    if ($Status -notin $script:ValidationStatuses) { throw "unknown validation status $Status" }
    $lost = Get-ValidationLogLoss $V $Step
    if ($lost) {
        if ($Status -eq 'PASS') { $Status = 'FAIL' }
        $Detail = @($Detail, $lost | Where-Object { $_ }) -join '; '
    }
    $Step.Status = $Status
    $Step.Outcome = Get-ValidationOutcome $V $Step
    $Step.Detail = $Detail -replace '[\r\n]+', ' '
    $Step.Code = $Code
    $Step.Seconds = if ($null -ne $Seconds) { [Math]::Round([double]$Seconds, 1) } elseif ($Step.Clock) { [Math]::Round($Step.Clock.Elapsed.TotalSeconds, 1) } else { 0.0 }
    if ($Status -eq 'SKIPPED') { return }
    $footer = @('---', "Status:    $($Step.Outcome)", "Exit code: $(if ($null -ne $Code) { Format-ExitCode $Code } else { 'none' })",
        "Duration:  $($Step.Seconds) s", $Step.Timing, "Diagnosis: $(if ($Step.Detail) { $Step.Detail } else { 'none' })")
    if (-not $Step.Writer -and -not (Test-Path -LiteralPath $Step.Log)) {
        Open-ValidationStepLog $V $Step
        if ($Step.Detail) { $Step.Writer.WriteLine("$($Step.Outcome): $($Step.Detail)") }
    }
    if ($Step.Writer) {
        foreach ($line in $footer) { if ($line) { $Step.Writer.WriteLine($line) } }
        $Step.Writer.Dispose()
        $lost = $Step.Writer.Failure
        $Step.Writer = $null
        if ($lost -and $Status -eq 'PASS') {
            $Status = $Step.Status = $Step.Outcome = 'FAIL'
            $Step.Detail = "its log could not be written: $lost"
        }
    }
    if ($Status -eq 'PASS' -and -not $Step.Reused) { $V.Samples["$($V.Scope)|$($Step.Id)"] = $Step.Seconds }
    Save-ValidationResult $V $Step
    if ($Status -in 'FAIL', 'CRASH', 'TIMEOUT') {
        $Step.Failures = @(Get-ValidationFailureLines $Step.Log)
        $Step.Diagnosis = Get-ValidationDiagnosis $Step
        if ($V.FailFast -and -not $V.StopReason) { $V.StopReason = "-FailFast stopped the run after $($Step.Id) $Status" }
    }
    $V.Log.WriteLine("[$($Step.Id)] $($Step.Outcome) after $($Step.Seconds) s $($Step.Detail)")
    if ($V.Closing) { return }
    if ($V.Verbose) {
        $totals = Get-ValidationTotals $V
        $V.Screen.WriteLine(('[{0}/{1}] {2,-7} {3} ({4} s)' -f $totals.Done, $totals.Planned, $Step.Outcome, $Step.Id, $Step.Seconds))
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

function Stop-ValidationJob($V, $Job) {
    try { if (-not $Job.Process.HasExited) { $Job.Process.Kill($true) } } catch { $null = $_ }
    $Job.Group.Stop()
    Stop-WslOwned $Job.Step.Distro $Job.Owner
    try { $null = $Job.Process.WaitForExit(10000) } catch { $null = $_ }
    $limit = [Diagnostics.Stopwatch]::StartNew()
    while (-not $Job.Output.Ended -and $limit.Elapsed.TotalSeconds -lt 2) {
        Read-ValidationJob $V $Job
        $null = $V.Activity.WaitOne(50)
    }
    Close-ValidationOutput $V $Job
}

# Suites name their files in the temporary folder as they like: each step has a folder of its own there.
function New-ValidationTemp($V) {
    $V.TempCount++
    $folder = Join-Path ([IO.Path]::GetTempPath()) "ssf2t-$PID-$($V.TempCount)-$([guid]::NewGuid().ToString('N').Substring(0, 6))"
    return (New-Item -ItemType Directory -Path $folder -ErrorAction Stop).FullName
}

function Remove-ValidationTemp($Job) {
    if (-not $Job.Temp) { return }
    try { [IO.Directory]::Delete($Job.Temp, $true) } catch { $null = $_ }
}

# After this the logs of the step hold all they will ever get from its process.
function Close-ValidationOutput($V, $Job) {
    $Job.Drained = $Job.Clock.Elapsed.TotalSeconds
    $held = -not $Job.Output.Ended
    $Job.Output.Close()
    Read-ValidationJob $V $Job
    $Job.Group.Dispose()
    if ($held) { Add-ValidationLine $V $Job.Step '(a process this step left behind still holds its output; what it prints from here on is not in this log)' }
}

function Start-ValidationJob($V, $Step) {
    $Step.Clock = [Diagnostics.Stopwatch]::StartNew()
    Set-ValidationStage $V $Step.Stage
    $process = $temp = $null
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
        if (-not $Step.Distro) {
            $temp = New-ValidationTemp $V
            foreach ($name in 'TMP', 'TEMP') { $info.Environment[$name] = $temp }
        }
        if ($extra -is [Collections.IDictionary]) { foreach ($key in $extra.Keys) { $info.Environment[$key] = "$($extra[$key])" } }
        $owner = [guid]::NewGuid().ToString('N')
        $info.Environment['SSF2T_RUN_OWNER'] = $owner
        if ($Step.Distro) {
            $info.Environment['WSL_UTF8'] = '1'
            $info.Environment['WSLENV'] = (@($env:WSLENV, 'SSF2T_RUN_OWNER/u') | Where-Object { $_ }) -join ':'
        }
        $process = [Diagnostics.Process]::Start($info)
        $clock = [Diagnostics.Stopwatch]::StartNew()
        $group = [Ssf2tProcessGroup]::new($process.Handle)
        $process.StandardInput.Close()
    } catch {
        $message = "could not start: $($_.Exception.Message)"
        try { if ($process) { $process.Kill($true) } } catch { $null = $_ }
        if (-not $Step.Writer) { Open-ValidationStepLog $V $Step }
        Add-ValidationLine $V $Step "ERROR: $message"
        if ($Step.OnStop) { $null = & $Step.OnStop $Step 'FAIL' }
        Remove-ValidationTemp @{ Temp = $temp }
        Complete-ValidationStep $V $Step 'FAIL' $message
        return
    }
    $output = [Ssf2tStepOutput]::new($Step.Writer, $V.Log, $Step.Id, [bool]$Step.OnLine, $(if ($V.Verbose) { $V.Screen }), $V.Activity)
    $V.Running.Add([pscustomobject]@{ Step = $Step; Process = $process; Owner = $owner; ExitedAt = $null; Drained = $null; ReadAtExit = 0L; Stuck = $false
            Clock = $clock; Group = $group; Output = $output; Temp = $temp })
    $output.Start($process.StandardOutput.BaseStream, $process.StandardError.BaseStream)
}

# The threads of the output do the reading; only lines the runner acts on come here.
function Read-ValidationJob($V, $Job) {
    if (-not $Job.Step.OnLine) { return }
    foreach ($line in $Job.Output.TakeLines()) { $null = & $Job.Step.OnLine $line $Job.Step }
}

# Something the step left behind can hold its pipes open: after a grace period the step has ended all the same, once
# all that its own process wrote has been read. Reading that gets nowhere ends too, and then the step cannot pass.
function Test-ValidationDrained($V, $Job) {
    if ($Job.Output.Ended) { return $true }
    if ($Job.Clock.Elapsed.TotalSeconds - $Job.ExitedAt -lt $V.PipeGrace) { return $false }
    if ($Job.Output.Waiting -or $Job.Output.BytesRead - $Job.ReadAtExit -ge 1MB) { return $true }
    $Job.Stuck = $Job.Clock.Elapsed.TotalSeconds - $Job.ExitedAt -ge $V.PipeGrace + $Job.Step.Timeout
    return $Job.Stuck
}

function Complete-ValidationJob($V, $Job, [bool]$TimedOut) {
    $step = $Job.Step
    $code = $null
    if ($null -eq $Job.Drained) { Close-ValidationOutput $V $Job }
    $step.Writer.Flush()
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
    $lost = if ($Job.Stuck) { 'the reading did not end' } else { $Job.Output.Failure }
    if ($lost) {
        if ($status -eq 'PASS') { $status = 'FAIL' }
        $detail = @($detail, "its output was not kept whole: $lost" | Where-Object { $_ }) -join '; '
    }
    if (-not $TimedOut) {
        $ran = ($Job.Process.ExitTime - $Job.Process.StartTime).TotalSeconds
        $step.Timing = "Process:   $([Math]::Round($ran, 2)) s, its output was complete $([Math]::Round([Math]::Max(0.0, $Job.Drained - $ran), 2)) s after it ended"
    }
    $Job.Process.Dispose()
    $null = $V.Running.Remove($Job)
    Remove-ValidationTemp $Job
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

# External steps belong to a runner of another system, started by one of these steps. It reports them as
# "@@BEGIN id" and "@@END id|STATUS|code|seconds|detail" and writes their output to <CaptureDir>\<id>.out and .err.
# "@@KEY id key" says what a result rests on, "@@REUSED id" that the earlier one holds, and "@@UNKEY id" takes the key back.
function Import-ValidationCapture($V, $Step, [string]$CaptureDir) {
    $output = [Ssf2tStepOutput]::new($Step.Writer, $V.Log, $Step.Id, $false, $(if ($V.Verbose) { $V.Screen }), $V.Activity)
    foreach ($stream in 'out', 'err') {
        $path = Join-Path $CaptureDir "$($Step.RemoteId).$stream"
        try {
            if ($output.Import($path, $stream -eq 'err')) {
                Add-ValidationLine $V $Step "(bytes that are not text are shown as \xNN; the raw output is $(Split-Path $CaptureDir -Leaf)\$(Split-Path $path -Leaf))"
            }
        } catch { "its captured output could not be read: $($_.Exception.InnerException.Message ?? $_.Exception.Message)" }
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
    } elseif ($Line -match '^@@KEY (\S+) (\S.*)$') {
        $remote = $V.Steps["$Prefix$($Matches[1])"]
        if ($remote -and -not $remote.Status) { $remote.Key = $Matches[2] }
    } elseif ($Line -match '^@@REUSED (\S+)$') {
        $remote = $V.Steps["$Prefix$($Matches[1])"]
        $earlier = if ($remote) { $V.Evidence["$($V.Scope)|$($remote.Id)"] }
        if ($remote -and -not $remote.Status -and $V.Resume -and $earlier -and $earlier.key -ceq $remote.Key) {
            $remote.RemoteId = $Matches[1]
            $remote.Reported = $true
            Complete-ValidationReuse $V $remote $earlier
        }
    } elseif ($Line -match '^@@UNKEY (\S+)$') {
        $remote = $V.Steps["$Prefix$($Matches[1])"]
        if ($remote -and $remote.Status -eq 'PASS' -and -not $remote.Reused) { Write-ValidationEvidence $V $remote '' }
    } elseif ($Line -match '^@@END (\S+?)\|([A-Z ]+)\|(-?\d*)\|(\d+)\|?(.*)$') {
        $id, $status, $code, $seconds, $detail = $Matches[1], $Matches[2], $Matches[3], $Matches[4], $Matches[5]
        $remote = $V.Steps["$Prefix$id"]
        if (-not $remote -or $remote.Status) { return }
        $remote.RemoteId = $id
        $remote.Reported = $true
        $lost = @(if ($remote.Writer) { Import-ValidationCapture $V $remote $CaptureDir })
        if ($lost.Count) {
            foreach ($line in $lost) { Add-ValidationLine $V $remote $line }
            if ($status -eq 'PASS') { $status = 'FAIL' }
            $detail = @($detail, $lost[0] | Where-Object { $_ }) -join '; '
        }
        if ($status -eq 'NOT RUN' -and $detail -match '^(PENDING|CANCELLED): (.*)$') { $remote.Outcome, $detail = $Matches[1], $Matches[2] }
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
        foreach ($line in @(Import-ValidationCapture $V $remote $CaptureDir)) { Add-ValidationLine $V $remote $line }
        $status = if ($HostStatus -in 'TIMEOUT', 'NOT RUN') { $HostStatus } else { 'CRASH' }
        Complete-ValidationStep $V $remote $status $(if ($V.StopReason) { "$($V.StopReason), while this step ran" } else { 'the runner that owns it ended while this step ran' })
    }
}

# Starts what can start, in the order of the queue. A step waits for the steps it needs, and for the others it requires to
# end; one marked Alone never shares the machine, and those of one lane run one at a time.
function Start-ValidationReady($V, [Collections.Generic.List[object]]$Queue) {
    $index = 0
    while ($index -lt $Queue.Count -and -not (Test-ValidationInterrupt $V) -and -not $V.StopReason) {
        $step = $Queue[$index]
        $needed = @($step.Needs | ForEach-Object { $V.Steps[$_] } | Where-Object { $_ })
        $broken = $needed | Where-Object { $_.Status -and $_.Status -ne 'PASS' } | Select-Object -First 1
        if ($broken.Outcome -in 'PENDING', 'CANCELLED') {
            $Queue.RemoveAt($index)
            Set-ValidationPending $V $step "it needs $($broken.Id), which has not run"
            continue
        }
        if ($broken) {
            $Queue.RemoveAt($index)
            Complete-ValidationStep $V $step 'BLOCKED' "blocked by $($broken.Id) ($($broken.Status))"
            continue
        }
        $ordered = @(@($step.Data.Requires) + @($step.Data.After) | Where-Object { $_ } | ForEach-Object { $V.Steps[$_] } | Where-Object { $_ -and -not $_.Status })
        if ($ordered.Count -or @($needed | Where-Object { -not $_.Status }).Count) { $index++; continue }
        if (Test-ValidationReuse $V $step) { $Queue.RemoveAt($index); continue }
        $estimate = Get-ValidationEstimate $V $step
        if ($V.Limit -and $step.Stage -ne 'Windows build' -and -not ($step.Distro -and $step.OnLine) -and [double]$estimate -gt (Get-ValidationTimeLeft $V)) {
            $Queue.RemoveAt($index)
            Set-ValidationPending $V $step "it takes about $(Format-ValidationTime $estimate), more than the time that was left"
            continue
        }
        if ($V.Running.Count) {
            $load = 0
            foreach ($job in $V.Running) { $load += Get-ValidationWeight $V $job.Step }
            if ($step.Alone -or $load + (Get-ValidationWeight $V $step) -gt $V.Jobs -or @($V.Running | Where-Object { $_.Step.Alone }).Count) { return }
            if ($step.Lane -and @($V.Running | Where-Object { $_.Step.Lane -eq $step.Lane }).Count) { $index++; continue }
            if ([Ssf2tMemory]::FreeGigabytes() -lt $script:ValidationReserve) { return }
        }
        $Queue.RemoveAt($index)
        $reason = if ($step.Precheck) { & $step.Precheck $step }
        if (Test-ValidationInterrupt $V) { Complete-ValidationStep $V $step 'NOT RUN' "$($V.StopReason), while this step was starting"; return }
        if ($reason) { Complete-ValidationStep $V $step $reason.Status $reason.Detail; continue }
        if ($step.Run) { Invoke-ValidationBlockStep $V $step } else { Start-ValidationJob $V $step }
    }
}

function Invoke-ValidationSteps($V, [object[]]$Steps) {
    $queue = [Collections.Generic.List[object]]::new()
    if ($V.LongFirst) { $Steps = Get-ValidationOrder $V $Steps }
    foreach ($step in $Steps) { if (-not $step.External -and -not $step.Status) { $queue.Add($step) } }
    Write-ValidationSummary $V 'RUNNING'
    if (-not $V.Interactive) { foreach ($line in @(Get-ValidationHeader $V) + '') { $V.Screen.WriteLine($line) } }
    while (($queue.Count -or $V.Running.Count) -and -not (Test-ValidationInterrupt $V) -and -not $V.StopReason) {
        Start-ValidationReady $V $queue
        Test-ValidationTimeLimit $V
        if ($V.StopReason) { break }
        if (-not $V.Running.Count) {
            foreach ($step in $queue) { Complete-ValidationStep $V $step 'BLOCKED' "the steps it needs never ran: $($step.Needs -join ', ')" }
            $queue.Clear()
            break
        }
        $null = $V.Activity.WaitOne(100)
        foreach ($job in $V.Running.ToArray()) {
            Read-ValidationJob $V $job
            # The end of the output is normally the end of the process, a moment later.
            if ($job.Output.Ended) { $null = $job.Process.WaitForExit(20) }
            if ($job.Process.HasExited) {
                if ($null -eq $job.ExitedAt) {
                    $job.ExitedAt = $job.Clock.Elapsed.TotalSeconds
                    $job.ReadAtExit = $job.Output.BytesRead
                }
                if (Test-ValidationDrained $V $job) { Complete-ValidationJob $V $job $false }
            } elseif ($job.Clock.Elapsed.TotalSeconds -ge $job.Step.Timeout) {
                Stop-ValidationJob $V $job
                Complete-ValidationJob $V $job $true
            }
        }
        Write-ValidationProgress $V
    }
}

# Reports that cannot be written fail the run; the terminal still gets its result.
function Write-ValidationFinalSummary($V, [string]$State) {
    try { Write-ValidationSummary $V $State; return $State } catch {
        $V.Error = @($V.Error, "the reports could not be written: $($_.Exception.Message)" | Where-Object { $_ }) -join '; '
    }
    if ($State -ne 'INTERRUPTED') { $State = 'FAILED' }
    try { Write-ValidationSummary $V $State } catch { $null = $_ }
    return $State
}

# Ends the run, also from a finally block after Ctrl+C. 0: all passed; 1: something required failed or did not run, or
# the run was interrupted or out of time; 2: partial (steps left out on purpose) with nothing failed.
function Complete-Validation($V, [switch]$Interrupted) {
    if ($V.Closed) { return }
    [Ssf2tValidationInterrupt2]::Closing = $true
    $terminal = $V.Interactive
    Clear-ValidationProgress $V
    $V.Interactive = $false
    $V.Closing = $true
    $Interrupted = (Test-ValidationInterrupt $V) -or $Interrupted
    if ($Interrupted) { $V.StopReason = 'the run was interrupted' }
    if (@($V.Steps.Values | Where-Object Outcome -eq 'PENDING').Count) { $V.OutOfTime = $true }
    foreach ($job in $V.Running.ToArray()) {
        Stop-ValidationJob $V $job
        if ($job.Step.OnStop) { $null = & $job.Step.OnStop $job.Step 'NOT RUN' }
        $null = $V.Running.Remove($job)
        Remove-ValidationTemp $job
        Complete-ValidationStep $V $job.Step 'NOT RUN' "$(if ($V.StopReason) { $V.StopReason } else { 'the run ended' }), while this step ran"
    }
    foreach ($step in @($V.Steps.Values | Where-Object { -not $_.Status })) {
        $owner = if ($step.External -and -not $V.StopReason) { $step.Needs | ForEach-Object { $V.Steps[$_] } | Where-Object { $_ -and $_.Status -notin 'PASS', 'SKIPPED' } | Select-Object -First 1 }
        if ($owner) { Complete-ValidationStep $V $step 'BLOCKED' "blocked by $($owner.Id) ($($owner.Status))"; continue }
        Complete-ValidationStep $V $step 'NOT RUN' $(if ($V.StopReason) { $V.StopReason } else { 'it never reported a result' })
    }
    Remove-ValidationStaleResults $V
    $counts = (Get-ValidationTotals $V).ByStatus
    $state = if ($Interrupted) { 'INTERRUPTED' }
    elseif ($V.OutOfTime -and -not $V.Error -and -not @($script:ValidationBad | Where-Object { $_ -ne 'NOT RUN' -and $counts[$_] }).Count) { 'INCOMPLETE' }
    elseif ($V.Error -or @($script:ValidationBad | Where-Object { $counts[$_] }).Count) { 'FAILED' }
    elseif ($counts['SKIPPED']) { 'PARTIAL' } else { 'PASSED' }
    $V.Closed = $true
    if (-not $Interrupted) { Resolve-ValidationSymbols $V }
    $V.Log.Flush()
    $V.Log.WriteLine("$($V.Title) $state after $(Format-ValidationTime $V.Clock.Elapsed.TotalSeconds)")
    $V.Log.Dispose()
    if ($V.Log.Failure) {
        $V.Error = @($V.Error, "validation.log could not be written: $($V.Log.Failure)" | Where-Object { $_ }) -join '; '
        if ($state -ne 'INTERRUPTED') { $state = 'FAILED' }
    }
    $state = Write-ValidationFinalSummary $V $state
    Save-ValidationHistory $V
    # Ctrl+C while the reports were written: the run did not end, whatever its steps say.
    if ($state -ne 'INTERRUPTED' -and (Test-ValidationInterrupt $V)) {
        $state = 'INTERRUPTED'
        [IO.File]::AppendAllText((Join-Path $V.Directory 'validation.log'), "$($V.Title) $state while its reports were written`n", $script:ValidationUtf8)
        $state = Write-ValidationFinalSummary $V $state
    }
    $lines = @(Get-ValidationFinalLines $V $state $(if ($terminal) { [Math]::Max(20, (Get-ValidationConsoleSize $V)[0] - 1) } else { 110 }))
    if ($V.ShowFailures -and ($failures = @(Get-ValidationFailureList $V))) { $lines = @($lines | Select-Object -SkipLast 1) + $failures + '' + $lines[-1] }
    if ($terminal) { $lines[0] = "$([char]27)[$(@{ PASSED = 32; PARTIAL = 33 }[$state] ?? 31)m$($lines[0])$([char]27)[0m" }
    foreach ($line in $lines) { $V.Screen.WriteLine($line) }
    $null = $V.Screen.WaitIdle(-1)
    try { [Console]::OutputEncoding = $V.Encoding } catch { $null = $_ }
    return @{ PASSED = 0; FAILED = 1; INTERRUPTED = 1; INCOMPLETE = 1; PARTIAL = 2 }[$state]
}
