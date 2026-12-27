<#
.SYNOPSIS
  Tests what the validation runner does with the output of its steps: speed, completeness, memory, parallel steps, a slow
  terminal, limits, failures and Ctrl+C. The steps are tests\log_producer.cpp, whose numbered lines prove that nothing is
  lost, doubled, reordered or damaged. Neither the game nor ReXGlue is used, and the runs have folders of their own.
.PARAMETER Build
  Compiles the producer and ends.
.PARAMETER Scenario
  Runs these scenarios.
.PARAMETER Defect
  Runs the scenario of one defect with the real runner, puts the defect into a copy of its sources, and passes when
  exactly the checks declared for it fail there.
.PARAMETER Measure
  One measurement; the result is one line of JSON.
.PARAMETER Benchmark
  Every volume, delay and number of processes, for comparing two versions of the runner (-Tools names the other one).
.PARAMETER Drive
  For the scenario "interrupt": the run that gets a Ctrl+C. -Press sends it.
.NOTES
  ASCII and Windows PowerShell 5.1 syntax: the scenario "engine" also runs there.
#>
param([switch]$Build, [string[]]$Scenario = @(), [string]$Defect = '', [switch]$Measure, [switch]$Benchmark, [string]$Drive = '', [string]$Tools = $PSScriptRoot,
    [string]$ResultFile = '', [string]$Folder = '', [long]$Bytes = 3MB, [int]$LineBytes = 200, [int]$Processes = 1, [int]$StderrEvery = 0, [int]$Plan = 0,
    [switch]$Progress, [int]$ScreenDelay = 0, [string]$Label = '', [int]$Repeat = 1,
    [int]$Press = 0, [int]$Presses = 1, [string]$Distro = $(if ($env:SSF2T_WSL_DISTRO) { $env:SSF2T_WSL_DISTRO } else { 'UbuntuBuild' }))
$ErrorActionPreference = 'Stop'

$Root = Split-Path $PSScriptRoot -Parent
$BinDir = Join-Path $Root 'build\runner-log'
$Producer = Join-Path $BinDir 'log_producer.exe'
$Shell = (Get-Process -Id $PID).Path

if ($Build) {
    $source = Join-Path $Root 'tests\log_producer.cpp'
    # Another run may be using the program: it is only built when it is older than its source.
    if (-not (Test-Path -LiteralPath $Producer) -or (Get-Item -LiteralPath $Producer).LastWriteTimeUtc -lt (Get-Item -LiteralPath $source).LastWriteTimeUtc) {
        $vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Llvm.Clang -property installationPath
        if (-not $vs) { throw 'Visual Studio with clang was not found' }
        New-Item -ItemType Directory -Force -Path $BinDir | Out-Null
        & (Join-Path $vs 'VC\Tools\Llvm\x64\bin\clang++.exe') -std=c++17 -O2 -Wall -Wextra -Werror -D_CRT_SECURE_NO_WARNINGS $source -o $Producer
        if ($LASTEXITCODE) { exit 1 }
    }
    & $Producer --lines=2 --stderr-every=2
    exit $LASTEXITCODE
}
if (-not (Test-Path -LiteralPath $Producer) -and $Scenario -notcontains 'interrupt-wsl' -and $Drive -ne 'wsl' -and -not $Press) { throw "$Producer does not exist; run $PSCommandPath -Build" }

$OldShell = $PSVersionTable.PSVersion.Major -lt 7
if ($OldShell) { Add-Type -TypeDefinition ([IO.File]::ReadAllText((Join-Path $Tools 'ValidationOutput.cs'))) }
else { . (Join-Path $Tools '_validation.ps1') }

Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;

// What a log holds of one producer. Problems is empty when each stream is there from the first line to the last, in order.
public class LogCheck {
    public long Out, Err, Doubled, Reordered, Damaged, Foreign, Parts;
    public List<string> Other = new List<string>();
    public string Problems(long expectedOut, long expectedErr) {
        var text = new StringBuilder();
        if (Out + Err - Doubled < expectedOut + expectedErr || Out < expectedOut || Err < expectedErr) text.Append("lines missing; ");
        if (Doubled > 0 || Out > expectedOut || Err > expectedErr) text.Append("lines doubled; ");
        if (Reordered > 0) text.Append("lines out of order; ");
        if (Damaged > 0) text.Append("lines damaged; ");
        if (Foreign > 0) text.Append("lines of another step; ");
        return text.Length == 0 ? "" : text + "(" + Out + "/" + expectedOut + " stdout, " + Err + "/" + expectedErr + " stderr)";
    }
    static uint Checksum(byte[] bytes) {
        uint value = 2166136261;
        foreach (byte one in bytes) value = (value ^ one) * 16777619;
        return value;
    }
    // prefix: "[id] " selects the lines of one step in validation.log; "" is a step log.
    public static LogCheck Read(string path, string prefix, string id) {
        var check = new LogCheck();
        long nextOut = 0, nextErr = 0;
        string held = null;
        bool heldError = false;
        using (var reader = new StreamReader(new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite, 65536), new UTF8Encoding(false, true))) {
            string line;
            while ((line = reader.ReadLine()) != null) {
                if (!line.StartsWith(prefix, StringComparison.Ordinal)) continue;
                line = line.Substring(prefix.Length);
                bool error = line.StartsWith("[stderr] ", StringComparison.Ordinal);
                if (error) line = line.Substring(9);
                if (line.StartsWith("(same line) ", StringComparison.Ordinal)) {
                    check.Parts++;
                    if (held != null && error == heldError) held += line.Substring(12);
                } else { check.Take(held, heldError, id, ref nextOut, ref nextErr); held = line; heldError = error; }
            }
        }
        check.Take(held, heldError, id, ref nextOut, ref nextErr);
        return check;
    }
    void Take(string line, bool error, string id, ref long nextOut, ref long nextErr) {
        if (line == null) return;
        int at = line.IndexOf('@');
        if (at < 0) { if (Other.Count < 200) Other.Add((error ? "[stderr] " : "") + line); return; }
        string[] parts = line.Substring(at + 1).Split('|');
        long sequence;
        uint sum;
        if (at > 0 || parts.Length != 5 || parts[1].Length != 1 || !long.TryParse(parts[2], out sequence) ||
            !uint.TryParse(parts[4], System.Globalization.NumberStyles.HexNumber, null, out sum)) { Damaged++; return; }
        if (parts[0] != id) { Foreign++; return; }
        if (Checksum(Encoding.UTF8.GetBytes(line.Substring(0, line.Length - 9))) != sum || (parts[1] == "e") != error) { Damaged++; return; }
        long next = error ? nextErr : nextOut;
        if (error) Err++; else Out++;
        if (sequence < next) { if (sequence == next - 1) Doubled++; else Reordered++; return; }
        if (error) nextErr = sequence + 1; else nextOut = sequence + 1;
    }
}

// A terminal that takes a fixed time for each text, or takes none until it is released.
public class TestScreen : TextWriter {
    public int Delay;
    public long Writes;
    public bool Overdue;
    public readonly ManualResetEvent Open = new ManualResetEvent(true);
    readonly StringBuilder text = new StringBuilder();
    Timer limit;
    public override Encoding Encoding { get { return Encoding.UTF8; } }
    public override void Write(char value) { Write(value.ToString()); }
    public override void Write(string value) {
        Open.WaitOne();
        if (Delay > 0) Thread.Sleep(Delay);
        Interlocked.Increment(ref Writes);
        lock (text) text.Append(value);
    }
    public override void WriteLine(string value) { Write(value + "\r\n"); }
    public string Text { get { lock (text) return text.ToString(); } }
    // Holds every write; after the limit it lets go and says so, for a runner that would wait for ever.
    public void Hold(int milliseconds) {
        Open.Reset();
        limit = new Timer(delegate { Overdue = !Open.WaitOne(0); Open.Set(); }, null, milliseconds, Timeout.Infinite);
    }
    public void Release() { if (limit != null) limit.Dispose(); Open.Set(); }
}

// A disk with room for so many bytes.
public class BrokenDisk : Stream {
    readonly FileStream file;
    long room;
    public BrokenDisk(string path, long room) { file = new FileStream(path, FileMode.Append, FileAccess.Write, FileShare.ReadWrite, 1); this.room = room; }
    public override void Write(byte[] data, int start, int count) {
        room -= count;
        if (room < 0) throw new IOException("There is not enough space on the disk (simulated).");
        file.Write(data, start, count);
    }
    public override void Flush() { }
    protected override void Dispose(bool disposing) { file.Dispose(); base.Dispose(disposing); }
    public override bool CanRead { get { return false; } }
    public override bool CanSeek { get { return false; } }
    public override bool CanWrite { get { return true; } }
    public override long Length { get { throw new NotSupportedException(); } }
    public override long Position { get { throw new NotSupportedException(); } set { throw new NotSupportedException(); } }
    public override int Read(byte[] data, int start, int count) { throw new NotSupportedException(); }
    public override long Seek(long offset, SeekOrigin origin) { throw new NotSupportedException(); }
    public override void SetLength(long value) { throw new NotSupportedException(); }
}

public static class IoCount {
    [StructLayout(LayoutKind.Sequential)] struct Counters { public ulong Reads, Writes, Others, ReadBytes, WriteBytes, OtherBytes; }
    [DllImport("kernel32.dll")] static extern IntPtr GetCurrentProcess();
    [DllImport("kernel32.dll")] static extern bool GetProcessIoCounters(IntPtr process, out Counters counters);
    static Counters Now { get { Counters now; GetProcessIoCounters(GetCurrentProcess(), out now); return now; } }
    public static long Writes { get { return (long)Now.Writes; } }
    public static long Reads { get { return (long)Now.Reads; } }
}
'@

$Work = if ($Folder) { $Folder } else { Join-Path ([IO.Path]::GetTempPath()) "ssf2t-runner-log-$([guid]::NewGuid().ToString('N'))" }
if (-not $Press) { New-Item -ItemType Directory -Force -Path $Work | Out-Null }
$script:Checks = 0
$script:Failed = New-Object Collections.Generic.List[string]

function Check([string]$What, [bool]$Ok, [string]$Why = '') {
    $script:Checks++
    if ($Ok) { return }
    if (-not $script:Failed.Contains($What)) { $script:Failed.Add($What) }
    [Console]::WriteLine("FAIL: $What$(if ($Why) { " - $Why" })")
}

function New-Producer([string]$Id, [string[]]$Options, [hashtable]$Extra = @{}) {
    New-ValidationStep -Id $Id -Name "producer $Id" -File $Producer -Arguments (@("--id=$Id") + $Options) @Extra
}

# One run of the real runner in this process. Its terminal is a TestScreen; with -Hold it takes nothing until the steps have ended.
function Invoke-LogRun([object[]]$Steps, [int]$Jobs = 1, [int]$Delay = 0, [switch]$Terminal, [switch]$ShowVerbose, [int]$Hold = 0, [int]$Grace = 10,
    [int]$LeftOut = 0, [scriptblock]$Prepare, [scriptblock]$BeforeReports) {
    $console = [Console]::Out
    $screen = New-Object TestScreen
    $screen.Delay = $Delay
    $saved = $env:SSF2T_PROGRESS
    $env:SSF2T_PROGRESS = if ($Terminal) { '1' } else { '0' }
    [Console]::SetOut($screen)
    try {
        $run = New-Validation (Join-Path $Work 'runs') 'synthetic' 'synthetic run' $Jobs ([bool]$ShowVerbose)
        $run.ConsoleSize = @(120, 40)
        $run.PipeGrace = $Grace
        foreach ($step in $Steps) { Add-ValidationStep $run $step }
        for ($n = 0; $n -lt $LeftOut; $n++) {
            $step = New-ValidationStep -Id "windows/left_out_$n" -Name "a step the filter leaves out ($n)" -File 'none'
            Add-ValidationStep $run $step
            Complete-ValidationStep $run $step 'SKIPPED' 'left out by -Filter'
        }
        if ($Prepare) { $null = & $Prepare $run }
        if ($Hold) { $screen.Hold($Hold) }
        $writes = [IoCount]::Writes
        $watch = [Diagnostics.Stopwatch]::StartNew()
        Invoke-ValidationSteps $run $Steps
        $seconds = $watch.Elapsed.TotalSeconds
        $writes = [IoCount]::Writes - $writes
        $overdue = $screen.Overdue
        $screen.Release()
        if ($BeforeReports) { $null = & $BeforeReports $run }
        $code = Complete-Validation $run
    } finally {
        $screen.Release()
        [Console]::SetOut($console)
        $env:SSF2T_PROGRESS = $saved
    }
    return @{ Run = $run; Code = $code; Output = $screen.Text; Seconds = $seconds; Writes = $writes; Overdue = $overdue; Draws = $screen.Writes }
}

# Both logs of a finished step against what its producer printed.
function Test-Whole([string]$What, $Result, $Step, [long]$Out, [long]$Err = 0) {
    $own = [LogCheck]::Read($Step.Log, '', $Step.Id).Problems($Out, $Err)
    Check "${What}: its own log is whole" (-not $own) $own
    $all = [LogCheck]::Read((Join-Path $Result.Run.Directory 'validation.log'), "[$($Step.Id)] ", $Step.Id).Problems($Out, $Err)
    Check "${What}: its part of validation.log is whole" (-not $all) $all
}

function Test-LastLine([string]$What, $Result) {
    $last = @(($Result.Output -replace "`r", '').TrimEnd("`n") -split "`n")[-1]
    $path = Join-Path $Result.Run.Directory 'validation.log'
    Check "${What}: the last line is the path of an existing log" ($last -ceq "Log: $path" -and (Test-Path -LiteralPath $path -PathType Leaf)) $last
}

function Get-Alive([string]$PidFile) {
    if (-not (Test-Path -LiteralPath $PidFile)) { return }
    $written = (Get-Item -LiteralPath $PidFile).LastWriteTime
    [IO.File]::ReadAllLines($PidFile) | Where-Object { Get-Process -Id ([int]$_) -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -eq 'log_producer' -and $_.StartTime -le $written } }
}

function Test-Gone([string]$What, [string]$PidFile, [int]$Count) {
    $ids = @(if (Test-Path -LiteralPath $PidFile) { [IO.File]::ReadAllLines($PidFile) })
    # Windows gives the number of an ended process to a new one: only one older than the list counts.
    $alive = @(Get-Alive $PidFile)
    foreach ($id in $alive) { Stop-Process -Id ([int]$id) -Force -ErrorAction SilentlyContinue }
    Check "${What}: no process is left" ($ids.Count -eq $Count -and -not $alive.Count) "$($ids.Count) started, $($alive.Count) alive"
}

# ---- Scenarios --------------------------------------------------------------------------------------------------

$Scenarios = [ordered]@{}

# What run_088 did: 15,000 lines while a terminal redraws a plan of 1,700 steps. It used to take up to 111.9 seconds.
$Scenarios['reference'] = {
    for ($turn = 0; $turn -lt $Repeat; $turn++) {
        $step = New-Producer 'windows/p' @('--lines=15000', '--line-bytes=200') @{ Timeout = 8 }
        $result = Invoke-LogRun @($step) -Terminal -Delay 72 -LeftOut 1700
        Check 'run_088: the step ends long before its limit' ($step.Status -eq 'PASS') "$($step.Status) after $($result.Seconds) s"
        Test-Whole 'run_088' $result $step 15000
        Check 'run_088: the logs are written in blocks' ($result.Writes -lt 1500) "$($result.Writes) writes for 15000 lines"
    }
}

$Scenarios['streams'] = {
    for ($turn = 0; $turn -lt $Repeat; $turn++) {
        $both = New-Producer 'windows/both' @('--lines=15000', '--stderr-every=2') @{ Timeout = 8 }
        $error_ = New-Producer 'windows/error' @('--lines=15000', '--stderr-every=1') @{ Timeout = 8 }
        # All of stderr comes before the first line of stdout: whoever reads them in turn waits for ever.
        $first = New-Producer 'windows/error_first' @('--lines=2000', '--stderr-every=1') @{ Timeout = 8 }
        $result = Invoke-LogRun @($both, $error_, $first) -Jobs 3 -Terminal
        Check 'streams: every step ends long before its limit' (@($both, $error_, $first | Where-Object { $_.Status -ne 'PASS' }).Count -eq 0) "$($both.Status) $($error_.Status) $($first.Status)"
        Test-Whole 'stdout and stderr in turn' $result $both 7500 7500
        Test-Whole 'stderr alone' $result $error_ 0 15000
        Test-Whole 'a little stderr' $result $first 0 2000
    }
}

# Lines of every kind, each kind a step.
$Scenarios['lines'] = {
    $cases = [ordered]@{
        'short lines' = @(20000, 0, @('--line-bytes=40')); 'a write for each line' = @(9000, 3000, @('--block=0', '--stderr-every=4')); 'two streams with every script' = @(6000, 2000, @('--line-bytes=300', '--unicode', '--stderr-every=4'))
        'lines of 4 KB' = @(500, 0, @('--line-bytes=4096', '--unicode')); 'lines of 64 KB' = @(60, 0, @('--line-bytes=65536', '--unicode'))
        'a line of 5 MB' = @(1, 0, @('--line-bytes=5000000', '--unicode')); 'no newline at the end' = @(1001, 1000, @('--stderr-every=2', '--no-final-newline'))
        'CRLF' = @(4000, 0, @('--crlf', '--unicode')); 'CR' = @(4000, 0, @('--cr')); 'colors' = @(4000, 0, @('--ansi', '--unicode'))
        'bursts and silence' = @(4000, 0, @('--burst=2000', '--pause=300', '--block=400000')); 'large writes' = @(20000, 0, @('--block=1000000', '--unicode', '--line-bytes=333'))
    }
    $steps = @(foreach ($name in $cases.Keys) { New-Producer ('windows/' + ($name -replace '\W', '_')) (@("--lines=$($cases[$name][0] + $cases[$name][1])") + $cases[$name][2]) @{ Timeout = 30 } })
    $silent = New-Producer 'windows/silent' @('--lines=0')
    $binary = New-Producer 'windows/binary' @('--lines=1', '--invalid')
    $result = Invoke-LogRun ($steps + $silent + $binary) -Jobs 4 -Terminal
    $index = 0
    foreach ($name in $cases.Keys) {
        Check "${name}: passes" ($steps[$index].Status -eq 'PASS') $steps[$index].Status
        Test-Whole $name $result $steps[$index] $cases[$name][0] $cases[$name][1]
        $index++
    }
    $long = [LogCheck]::Read($steps[5].Log, '', $steps[5].Id)
    Check 'a line of 5 MB: it is cut into marked parts, so it is never held whole' ($long.Parts -eq 4) "$($long.Parts) parts"
    Check 'colors: none in the log' ([IO.File]::ReadAllText($steps[9].Log).IndexOf([char]27) -lt 0)
    Check 'an empty output passes with an empty log' ($silent.Status -eq 'PASS' -and -not @(Read-ValidationBody $silent.Log).Count)
    $text = [LogCheck]::Read($binary.Log, '', $binary.Id).Other -join "`n"
    Check 'bytes that are not text stay visible' ($text.Contains('bytes \xE9\x8C that are not text \xC3\xA9 end')) $text
}

$Scenarios['last-line'] = {
    $cut = New-Producer 'windows/cut' @('--lines=1001', '--stderr-every=2', '--no-final-newline') @{ Timeout = 8 }
    $late = New-Producer 'windows/late' @('--lines=25000', '--fail=the last line of all', '--exit=3') @{ Timeout = 8 }
    $open = New-Producer 'windows/open' @('--lines=25000', '--fail=an end without newline', '--fail-stderr', '--no-final-newline', '--exit=1') @{ Timeout = 8 }
    $fine = New-Producer 'windows/fine' @('--lines=20000', '--line-bytes=300') @{ Timeout = 8 }
    $result = Invoke-LogRun @($cut, $late, $open, $fine) -Jobs 4
    Test-Whole 'a last line without newline' $result $cut 501 500
    Test-Whole 'the end of a long output' $result $fine 20000
    Check 'exit code 3 is a failure' ($late.Status -eq 'FAIL' -and $late.Code -eq 3) "$($late.Status) $($late.Code)"
    Check 'exit code 0 is a success' ($fine.Status -eq 'PASS') $fine.Status
    Check 'a failure in the last line is the diagnosis' ($late.Diagnosis -and $late.Diagnosis.Text -eq 'the last line of all')
    Check 'a failure without newline on stderr is the diagnosis' ($open.Diagnosis -and $open.Diagnosis.Text -eq 'an end without newline')
    Check 'a run with failures exits 1' ($result.Code -eq 1) "$($result.Code)"
    $json = Get-Content -LiteralPath (Join-Path $result.Run.Directory 'summary.json') -Raw | ConvertFrom-Json
    Check 'summary.json has the result of the run' ($json.result -eq 'FAILED' -and @($json.steps | Where-Object { $_.status -eq 'FAIL' }).Count -eq 2) "$($json.result)"
    Check 'latest holds the whole log of the run' ((Get-FileHash -LiteralPath (Join-Path $result.Run.Directory 'validation.log')).Hash -eq
        (Get-FileHash -LiteralPath (Join-Path $result.Run.Latest 'validation.log')).Hash)
    Test-LastLine 'a run with failures' $result
}

$Scenarios['quick-end'] = {
    for ($turn = 0; $turn -lt $Repeat; $turn++) {
        $steps = @(1..8 | ForEach-Object { New-Producer "windows/quick$_" @('--lines=300', '--stderr-every=3', '--no-final-newline', '--block=1000000') @{ Timeout = 15 } })
        $result = Invoke-LogRun $steps -Jobs 4
        foreach ($step in $steps) { Test-Whole 'a step that ends at once' $result $step 200 100 }
        Check 'a step that ends at once: passes' (@($steps | Where-Object { $_.Status -ne 'PASS' }).Count -eq 0)
    }
}

$Scenarios['volume'] = {
    $sizes = @(1KB, 64KB, 256KB, 1MB, 4MB, 8MB, 16MB, 32MB, 64MB)
    $self = [Diagnostics.Process]::GetCurrentProcess()
    $peaks = @{}
    $steps = @($sizes | ForEach-Object { New-Producer "windows/v$_" @("--bytes=$_", "--times=$Work\v$_") @{ Timeout = 120; OnStop = { $self.Refresh(); $peaks[$args[0].Id] = $self.PeakWorkingSet64 } } })
    $result = Invoke-LogRun $steps -Terminal -LeftOut 1700
    foreach ($index in 0..($sizes.Count - 1)) { Test-Whole "$($sizes[$index] / 1KB) KB" $result $steps[$index] ([long][Math]::Floor(($sizes[$index] + 200) / 201)) }
    $grown = ($peaks['windows/v67108864'] - $peaks['windows/v1048576']) / 1MB
    Check 'volume: 64 MB need no more memory than 1 MB does, but for the buffers' ($grown -lt 96) "$([Math]::Round($grown)) MB more"
    $rate = @{}
    foreach ($size in 16MB, 64MB) { $rate[$size] = $size / 1MB / [double]::Parse([IO.File]::ReadAllText("$Work\v$size"), [cultureinfo]::InvariantCulture) }
    Check 'volume: the time grows with the volume, not faster' ($rate[64MB] -gt $rate[16MB] / 4) "$($rate[16MB]) MB/s for 16 MB, $($rate[64MB]) MB/s for 64 MB"
    Write-Host ("16 MB: {0:N0} MB/s, 64 MB: {1:N0} MB/s, {2:N0} MB more memory" -f $rate[16MB], $rate[64MB], $grown)
}

# The terminal takes nothing at all until the steps have ended.
$Scenarios['held-screen'] = {
    foreach ($verbose in $false, $true) {
        $what = if ($verbose) { 'a stopped terminal, -Verbose' } else { 'a stopped terminal' }
        $loud = New-Producer 'windows/loud' @('--lines=30000') @{ Timeout = 15 }
        $bad = New-Producer 'windows/bad' @('--lines=3', '--fail=found', '--exit=1')
        $hung = New-Producer 'windows/hung' @('--hang=30') @{ Timeout = 2 }
        $after = New-Producer 'windows/after' @('--lines=5')
        $result = Invoke-LogRun @($loud, $bad, $hung, $after) -Jobs 2 -Terminal:(-not $verbose) -ShowVerbose:$verbose -Hold 12000
        Check "${what}: the steps end without it" (-not $result.Overdue) "$($result.Seconds) s"
        Check "${what}: every step has its result" ((@($loud, $bad, $hung, $after | ForEach-Object { $_.Status }) -join ' ') -eq 'PASS FAIL TIMEOUT PASS') (@($loud, $bad, $hung, $after | ForEach-Object { $_.Status }) -join ' ')
        Test-Whole $what $result $loud 30000
        Test-LastLine $what $result
        if ($verbose) { Check "${what}: it is told how many lines it missed" ($result.Output -match '\(\d+ lines were too many for this terminal; the logs have them\)') }
    }
}

$Scenarios['slow-screen'] = {
    foreach ($delay in 0, 10, 50, 72, 100, 250) {
        $step = New-Producer 'windows/p' @('--lines=15000', "--times=$Work\s$delay") @{ Timeout = 8 }
        $result = Invoke-LogRun @($step) -Terminal -Delay $delay -LeftOut 1700
        Check "a terminal that takes $delay ms: the step passes" ($step.Status -eq 'PASS') "$($step.Status) after $($result.Seconds) s"
        Test-Whole "a terminal that takes $delay ms" $result $step 15000
        Write-Host ("terminal {0,3} ms: producer {1} s, {2} draws" -f $delay, [IO.File]::ReadAllText("$Work\s$delay"), $result.Draws)
    }
    $quiet = New-Producer 'windows/quiet' @('--hang=3')
    $result = Invoke-LogRun @($quiet) -Terminal
    Check 'a step that prints nothing is not redrawn more than its clock changes' ($result.Draws -le 24) "$($result.Draws) writes in 3 s"
}

$Scenarios['parallel'] = {
    for ($turn = 0; $turn -lt $Repeat; $turn++) {
        foreach ($jobs in 1, 2, 4, 8) {
            $steps = @(1..$jobs | ForEach-Object { New-Producer "windows/loud$_" @('--lines=8000', '--stderr-every=3', '--unicode') @{ Timeout = 20 } })
            $steps += New-Producer 'windows/quiet' @('--lines=1', '--delay=200')
            $steps += New-Producer 'windows/bad' @('--lines=10', '--fail=found', '--exit=4')
            $result = Invoke-LogRun $steps -Jobs $jobs -Terminal
            foreach ($step in $steps[0..($jobs - 1)]) { Test-Whole "$jobs at once" $result $step 5334 2666 }
            Check "$jobs at once: each step has its own result" (@($steps | Where-Object { $_.Status -ne $(if ($_.Id -eq 'windows/bad') { 'FAIL' } else { 'PASS' }) }).Count -eq 0) (@($steps | ForEach-Object { $_.Status }) -join ' ')
        }
    }
}

# Short steps start and end beside one that prints until all of them have a result; 25 seconds are its own limit.
$Scenarios['slots'] = {
    $done = Join-Path $Work 'others-done'
    $left = @{ Count = 9 }
    $ended = { $left.Count--; if (-not $left.Count) { [IO.File]::WriteAllText($done, '') } }.GetNewClosure()
    $loud = New-Producer 'windows/loud' @('--seconds=25', '--burst=2000', '--pause=5', "--until=$done") @{ Timeout = 60 }
    $short = @(1..8 | ForEach-Object { New-Producer "windows/short$_" @('--lines=20') @{ OnStop = $ended } })
    $hung = New-Producer 'windows/hung' @('--hang=30') @{ Timeout = 1; OnStop = $ended }
    $result = Invoke-LogRun (@($loud, $hung) + $short) -Jobs 2 -Terminal
    $ends = @(Select-String -LiteralPath (Join-Path $result.Run.Directory 'validation.log') -Pattern '^\[windows/(\w+)\] (PASS|TIMEOUT) after' | ForEach-Object { $_.Matches[0].Groups[1].Value })
    Check 'a loud step keeps no other step from starting, ending or running out of time' ($ends.Count -eq 10 -and $ends[-1] -eq 'loud' -and $hung.Status -eq 'TIMEOUT') ($ends -join ' ')
}

$Scenarios['limits'] = {
    $still = New-Producer 'windows/still' @('--hang=14') @{ Timeout = 2 }
    $after = New-Producer 'windows/after_output' @('--lines=40000', '--hang=14') @{ Timeout = 3 }
    $loud = New-Producer 'windows/printing' @('--seconds=14', '--burst=200', '--pause=5') @{ Timeout = 2 }
    $near = New-Producer 'windows/near' @('--lines=100', '--delay=1500') @{ Timeout = 5 }
    $last = New-Producer 'windows/burst_and_end' @('--bytes=33554432', '--block=1048576', '--no-final-newline') @{ Timeout = 30 }
    $result = Invoke-LogRun @($still, $after, $loud, $near, $last) -Jobs 5 -Terminal
    foreach ($case in @(@($still, 'TIMEOUT', 'a silent step that hangs'), @($after, 'TIMEOUT', 'a step that hangs after its output'), @($loud, 'TIMEOUT', 'a step that never stops printing'),
            @($near, 'PASS', 'a step that ends before its limit'), @($last, 'PASS', 'a burst with the end right behind it'))) {
        Check "$($case[2]) is $($case[1])" ($case[0].Status -eq $case[1]) $case[0].Status
    }
    Check 'limits are kept in time' ($result.Seconds -lt 12) "$($result.Seconds) s"
    Test-Whole 'a step that hangs after its output' $result $after 40000
    Test-Whole 'a burst with the end right behind it' $result $last 166938
    $seen = [LogCheck]::Read($loud.Log, '', $loud.Id)
    Check 'a step that never stops printing: what it printed is kept' ($seen.Out -gt 200 -and -not $seen.Problems($seen.Out, 0)) "$($seen.Out) lines, $($seen.Problems($seen.Out, 0))"
}

# The process has ended; a program it started still has its pipes.
$Scenarios['held-pipe'] = {
    $pids = Join-Path $Work 'held.pid'
    $step = New-Producer 'windows/parent' @('--lines=5000', "--child=--hang=30 --pid=$pids", '--delay=200') @{ Timeout = 4 }
    $chatty = New-Producer 'windows/chatty' @('--lines=5000', "--child=--id=child --seconds=30 --burst=10 --pause=20 --pid=$pids") @{ Timeout = 4 }
    $result = Invoke-LogRun @($step, $chatty) -Jobs 2 -Grace 6
    foreach ($id in Get-Alive $pids) { Stop-Process -Id ([int]$id) -Force }
    Check 'a process that has ended passes although somebody else holds its pipe' ($step.Status -eq 'PASS' -and $chatty.Status -eq 'PASS') "$($step.Status) $($chatty.Status)"
    Check 'the wait for such a pipe ends' ($result.Seconds -lt 9.5) "$($result.Seconds) s"
    Test-Whole 'a held pipe' $result $step 5000
    Check 'a held pipe: the log says that it may go on' (([LogCheck]::Read($step.Log, '', $step.Id).Other -join "`n").Contains('still holds its output'))
}

# The program between the step and the one that stays is gone, so the process tree no longer shows it.
$Scenarios['orphans'] = {
    $pids = Join-Path $Work 'orphan.pid'
    $step = New-Producer 'windows/parent' @("--pid=$pids", "--orphan=--hang=25 --pid=$pids", '--hang=25') @{ Timeout = 2 }
    $null = Invoke-LogRun @($step)
    Check 'a step with a lost descendant is timed out' ($step.Status -eq 'TIMEOUT') $step.Status
    Test-Gone 'a step that is timed out' $pids 2
}

# The runner acts on each line of some steps; while it is busy those lines wait in a queue of limited size.
$Scenarios['queue'] = {
    $state = @{ Count = 0; Most = 0L; Run = $null }
    $step = New-Producer 'windows/acted_on' @('--bytes=25165824') @{ Timeout = 60; OnLine = {
            if ($state.Count++ -eq 0) {
                $output = $state.Run.Running[0].Output
                for ($turn = 0; $turn -lt 20 -and $output.BytesRead -lt 24MB; $turn++) { Start-Sleep -Milliseconds 100 }
                $state.Most = $output.BytesRead
            }
        } }
    $result = Invoke-LogRun @($step) -Prepare { param($run) $state.Run = $run }
    Check 'a busy runner: the lines that wait for it are limited' ($state.Most -lt 8MB) "$([Math]::Round($state.Most / 1MB, 1)) MB read while nothing was taken"
    Check 'a busy runner: it gets every line' ($state.Count -eq 125204) "$($state.Count) lines"
    Test-Whole 'a busy runner' $result $step 125204
}

$Scenarios['disk'] = {
    function New-ValidationLog([string]$Path) {
        if ($Path -like $script:Broken) { return [Ssf2tLogFile]::new([BrokenDisk]::new($Path, $script:Room)) }
        return [Ssf2tLogFile]::new($Path)
    }
    foreach ($case in @(@('a full disk in the middle of a step', '*\suites\windows-bad.log', 200000), @('a full disk at the last write of a step', '*\suites\windows-bad.log', 0))) {
        $script:Broken = $case[1]
        $script:Room = $case[2]
        $lines = if ($script:Room) { 20000 } else { 3 }
        $bad = New-Producer 'windows/bad' @("--lines=$lines") @{ Timeout = 15 }
        $good = New-Producer 'windows/good' @('--lines=5000') @{ Timeout = 15 }
        $result = Invoke-LogRun @($bad, $good) -Jobs 2
        Check "$($case[0]): it does not pass" ($bad.Status -eq 'FAIL' -and $result.Code -eq 1) "$($bad.Status), exit $($result.Code)"
        Check "$($case[0]): the reason is given" ($bad.Detail -match 'log could not be written.*not enough space') $bad.Detail
        Test-Whole "$($case[0]), the other step" $result $good 5000
        Test-LastLine $case[0] $result
    }
    $script:Broken = '*\validation.log'
    $script:Room = 100000
    $step = New-Producer 'windows/any' @('--lines=5000') @{ Timeout = 15 }
    $result = Invoke-LogRun @($step)
    Check 'a validation.log that cannot be written fails the run' ($result.Code -eq 1 -and $result.Run.Error -match 'validation.log could not be written') "exit $($result.Code), $($result.Run.Error)"
    $script:Broken = 'none'
    $step = New-Producer 'windows/any' @('--lines=5')
    $result = Invoke-LogRun @($step) -BeforeReports {
        param($run)
        Remove-Item -LiteralPath (Join-Path $run.Directory 'summary.json')
        New-Item -ItemType Directory -Path (Join-Path $run.Directory 'summary.json')
    }
    Check 'a report that cannot be written fails the run' ($step.Status -eq 'PASS' -and $result.Code -eq 1 -and $result.Output -match 'VALIDATION FAILED') "exit $($result.Code)"
    Test-LastLine 'a report that cannot be written' $result
}

# Many runs in one process leave nothing behind in it.
$Scenarios['leaks'] = {
    $self = [Diagnostics.Process]::GetCurrentProcess()
    $seen = @(foreach ($round in 1..3) {
            foreach ($turn in 1..5) {
                $steps = @(1..6 | ForEach-Object { New-Producer "windows/a$_" @('--lines=1000', '--stderr-every=2') })
                $null = Invoke-LogRun ($steps + (New-Producer 'windows/b' @('--lines=10', '--child=--hang=1')) + (New-Producer 'windows/c' @('--hang=9') @{ Timeout = 1 })) -Jobs 8 -Grace 0
            }
            Start-Sleep -Milliseconds 1200
            [GC]::Collect(); [GC]::WaitForPendingFinalizers(); [GC]::Collect()
            $self.Refresh()
            , @($self.HandleCount, $self.Threads.Count, [GC]::GetTotalMemory($true))
        })
    Write-Host "handles $(@($seen | ForEach-Object { $_[0] }) -join ' '), threads $(@($seen | ForEach-Object { $_[1] }) -join ' '), heap MB $(@($seen | ForEach-Object { [Math]::Round($_[2] / 1MB, 1) }) -join ' ')"
    Check 'five more runs leave no handles' ($seen[2][0] - $seen[1][0] -lt 24) "$($seen[1][0]) then $($seen[2][0])"
    Check 'five more runs leave no threads' ($seen[2][1] - $seen[1][1] -lt 6) "$($seen[1][1]) then $($seen[2][1])"
    Check 'five more runs leave no memory' ($seen[2][2] - $seen[1][2] -lt 8MB) "$($seen[1][2]) then $($seen[2][2])"
}

# The reading and writing alone, without the PowerShell part: Windows PowerShell 5.1 can do this too.
$Scenarios['engine'] = {
    $folder = Join-Path $Work "engine$($PSVersionTable.PSVersion.Major)"
    New-Item -ItemType Directory -Force -Path $folder | Out-Null
    foreach ($case in @(@('two streams', '--id=e --lines=20000 --stderr-every=2 --unicode --line-bytes=333', 10000, 10000, $false), @('a held pipe', '--id=e --lines=5000 --child=--hang=3', 5000, 0, $true))) {
        $info = New-Object Diagnostics.ProcessStartInfo $Producer, $case[1]
        $info.UseShellExecute = $false
        $info.CreateNoWindow = $true
        $info.RedirectStandardOutput = $true
        $info.RedirectStandardError = $true
        $name = $case[0] -replace ' ', '-'
        $step = New-Object Ssf2tLogFile (Join-Path $folder "$name.log")
        $all = New-Object Ssf2tLogFile (Join-Path $folder "$name.all.log")
        $signal = New-Object Threading.AutoResetEvent $false
        $output = New-Object Ssf2tStepOutput $step, $all, 'e', $false, $null, $signal
        $process = [Diagnostics.Process]::Start($info)
        $output.Start($process.StandardOutput.BaseStream, $process.StandardError.BaseStream)
        $process.WaitForExit(15000) | Out-Null
        $watch = [Diagnostics.Stopwatch]::StartNew()
        while (-not $output.Ended -and $watch.Elapsed.TotalSeconds -lt 1) { $signal.WaitOne(50) | Out-Null }
        $watch.Restart()
        $output.Close()
        Check "engine, $($case[0]): the end of the reading" ($output.Ended -and $watch.Elapsed.TotalSeconds -lt 1.5) "ended $($output.Ended) after $($watch.Elapsed.TotalSeconds) s"
        $step.Dispose()
        $all.Dispose()
        Check "engine, $($case[0]): nothing failed" (-not $output.Failure -and -not $step.Failure) $output.Failure
        foreach ($log in @("$name.log", ''), @("$name.all.log", '[e] ')) {
            $problems = [LogCheck]::Read((Join-Path $folder $log[0]), $log[1], 'e').Problems($case[2], $case[3])
            Check "engine, $($case[0]): the log is whole" (-not $problems) $problems
        }
    }
    Check 'engine: colors go, control characters stay visible' ([Ssf2tStepOutput]::Clean("a$([char]27)[31mb$([char]7)c`td$([char]27)x") -ceq "ab\x07c`td\x1Bx")
    Write-Host "engine on PowerShell $($PSVersionTable.PSVersion)"
}

$Scenarios['unicode'] = {
    $step = New-Producer 'windows/p' @('--lines=6000', '--line-bytes=300', '--unicode', '--stderr-every=3') @{ Timeout = 15 }
    $result = Invoke-LogRun @($step) -Terminal
    Test-Whole 'characters of several bytes' $result $step 4000 2000
}

# What the Linux gate reports: its steps are captured in files, which are imported when a step has ended.
# A terminal where the runner of an earlier version already ran, and one whose engine file has changed since.
$Scenarios['old-session'] = {
    $old = "Add-Type 'public static class Ssf2tValidationInterrupt { public static bool Requested { get { return false; } } }'"
    $run = "`$ErrorActionPreference = 'Stop'; . '$Tools\_validation.ps1'; `$run = New-Validation '$Work\old' 'synthetic' 'synthetic run' 1; exit (Complete-Validation `$run)"
    $said = & $Shell -NoProfile -NonInteractive -Command "$old; $run" 2>&1
    Check 'an older terminal: the run closes and passes' ($LASTEXITCODE -eq 0 -and (Test-Path -LiteralPath "$Work\old\run_001\summary.json")) "exit $LASTEXITCODE $said"
    $changed = "[AppDomain]::CurrentDomain.SetData('Ssf2tValidationOutput', 'other'); Add-Type 'public static class Ssf2tStepOutput { }'"
    $said = & $Shell -NoProfile -NonInteractive -Command "$changed; . '$Tools\_validation.ps1'" 2>&1
    Check 'a changed engine: it asks for a new terminal' ($LASTEXITCODE -ne 0 -and "$said" -match 'new terminal') "exit $LASTEXITCODE $said"
}

$Scenarios['captures'] = {
    $captures = Join-Path $Work 'linux'
    New-Item -ItemType Directory -Force -Path $captures | Out-Null
    foreach ($name in 'big', 'cut', 'gone') {
        $info = New-Object Diagnostics.ProcessStartInfo 'cmd.exe', "/d /c `"`"$Producer`" --id=linux/$name --lines=40000 --stderr-every=4 --unicode --no-final-newline >`"$captures\$name.out`" 2>`"$captures\$name.err`"`""
        $info.UseShellExecute = $false
        $info.CreateNoWindow = $true
        [Diagnostics.Process]::Start($info).WaitForExit()
    }
    Remove-Item -LiteralPath (Join-Path $captures 'gone.err')
    [IO.File]::AppendAllText((Join-Path $captures 'cut.out'), "`na`rb")
    $steps = @('big', 'cut', 'gone' | ForEach-Object { New-ValidationStep -Id "linux/$_" -Name $_ -Platform 'Linux' -External })
    $lines = @(foreach ($name in 'big', 'cut', 'gone') { "@@BEGIN $name"; "@@END $name|PASS|0|1|" })
    $gate = New-ValidationStep -Id 'windows/gate' -Name 'gate' -File 'cmd.exe' -Arguments (@('/d', '/c') + (($lines | ForEach-Object { "echo $($_ -replace '\|', '^|')" }) -join '&')) `
        -OnLine { param($line) Read-ValidationRemoteLine $script:Gate $line.Trim() 'linux/' $captures 'Linux' }
    $result = Invoke-LogRun (@($gate) + $steps) -Terminal -Prepare { param($run) $script:Gate = $run }
    Check 'captures: whole ones pass' ($steps[0].Status -eq 'PASS' -and $steps[1].Status -eq 'PASS') "$($steps[0].Status) $($steps[1].Status) $($steps[0].Detail)"
    Test-Whole 'a large capture' $result $steps[0] 30000 10000
    Check 'captures: a carriage return stays visible' (([LogCheck]::Read($steps[1].Log, '', 'linux/cut').Other -join "`n").Contains('a\x0Db'))
    Check 'a capture that is missing cannot pass' ($steps[2].Status -eq 'FAIL') $steps[2].Status
    Check 'a capture that is missing: the reason is given' ($steps[2].Detail -match 'captured output could not be read') $steps[2].Detail
}

function Test-LinuxDistro {
    if (-not (Get-Command wsl.exe -ErrorAction SilentlyContinue)) { return $false }
    $env:WSL_UTF8 = '1'
    return @(& wsl.exe --list --quiet | ForEach-Object { $_.Trim() }) -contains $Distro
}

# ---- Ctrl+C: real console events, each run in a process with a hidden console of its own ------------------------

Add-Type -Namespace Ssf2t -Name TestConsole -MemberDefinition @'
[DllImport("kernel32.dll")] public static extern bool FreeConsole();
[DllImport("kernel32.dll", SetLastError = true)] public static extern bool AttachConsole(uint id);
[DllImport("kernel32.dll")] public static extern bool SetConsoleCtrlHandler(System.IntPtr handler, bool add);
[DllImport("kernel32.dll")] public static extern bool GenerateConsoleCtrlEvent(uint type, uint group);
'@

function Start-Hidden([string[]]$Arguments) {
    $info = New-Object Diagnostics.ProcessStartInfo $Shell
    foreach ($argument in @('-NoProfile', '-NonInteractive', '-File', $PSCommandPath, '-Tools', $Tools) + $Arguments) { $info.ArgumentList.Add($argument) }
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $process = [Diagnostics.Process]::Start($info)
    return @{ Process = $process; Out = $process.StandardOutput.ReadToEndAsync(); Err = $process.StandardError.ReadToEndAsync(); Clock = [Diagnostics.Stopwatch]::StartNew() }
}

# The run that gets the Ctrl+C. The file "ready" says when.
$Drives = @{
    'stdout' = { New-Producer 'windows/loud' @('--seconds=60', '--burst=500', '--pause=20', "--pid=$Folder\pids") }
    'stderr' = { New-Producer 'windows/loud' @('--seconds=60', '--burst=500', '--pause=20', '--stderr-every=1', "--pid=$Folder\pids") }
    'several' = { 1..3 | ForEach-Object { New-Producer "windows/loud$_" @('--seconds=60', '--burst=500', '--pause=20', '--stderr-every=2', "--pid=$Folder\pids", "--orphan=--hang=60 --pid=$Folder\pids") } }
    'draining' = { New-Producer 'windows/loud' @('--lines=20000', "--child=--hang=60 --pid=$Folder\pids", '--delay=300') }
    'silent' = { New-Producer 'windows/loud' @('--lines=5', '--hang=60', "--pid=$Folder\pids") }
    'reports' = { New-Producer 'windows/loud' @('--lines=20000', "--pid=$Folder\pids") }
    'three-times' = { New-Producer 'windows/loud' @('--seconds=60', '--burst=500', '--pause=20', "--pid=$Folder\pids") }
    'wsl' = { New-ValidationStep -Id 'linux/loud' -Name 'loud' -Platform 'Linux' -File 'wsl.exe' -Distro $Distro -Arguments @('-d', $Distro, '--exec', 'bash', '-c', "exec -a ssf2t-log-$Label yes 'a line from Linux'") }
}

function Invoke-Drive([string]$Name) {
    $null = [Ssf2t.TestConsole]::SetConsoleCtrlHandler([IntPtr]::Zero, $false)
    $steps = @(& $Drives[$Name]) + (New-Producer 'windows/never' @('--lines=1') @{ Needs = @(if ($Name -ne 'reports') { 'windows/loud', 'windows/loud1', 'linux/loud' }) })
    Start-ValidationInterrupt
    $run = New-Validation (Join-Path $Folder 'runs') 'synthetic' 'interrupted run' 4
    $run.PipeGrace = 60
    foreach ($step in $steps) { Add-ValidationStep $run $step }
    $ready = Join-Path $Folder 'ready'
    if ($Name -eq 'reports') {
        # The footer is written with the reports: it waits there for the Ctrl+C.
        $run.Footer = { Set-Content -LiteralPath $ready -Value x; for ($turn = 0; $turn -lt 300 -and -not [Ssf2tValidationInterrupt2]::Requested; $turn++) { Start-Sleep -Milliseconds 100 } }
    } else {
        # Ready: every process of the case has started and has had a moment to print.
        $count = switch ($Name) { 'several' { 6 } 'wsl' { 0 } default { 1 } }
        $signal = [powershell]::Create().AddScript("while (@(Get-Content -LiteralPath '$Folder\pids' -ErrorAction Ignore).Count -lt $count) { Start-Sleep -Milliseconds 50 }
            Start-Sleep -Milliseconds 1200; Set-Content -LiteralPath '$ready' -Value x")
        $null = $signal.BeginInvoke()
    }
    if ($Name -eq 'three-times') {
        # However fast the closing is, it waits here until the other two presses were sent.
        $run.Footer = { Set-Content -LiteralPath "$Folder\closing" -Value x; for ($turn = 0; $turn -lt 300 -and -not (Test-Path -LiteralPath "$Folder\pressed"); $turn++) { Start-Sleep -Milliseconds 100 } }
    }
    $finished = $false
    try {
        Invoke-ValidationSteps $run $steps
        $finished = $true
    } finally {
        $code = Complete-Validation $run -Interrupted:(-not $finished)
        Stop-ValidationInterrupt
        if (-not $finished) { exit $code }
    }
    exit $code
}

function Send-Interrupt([int]$Target, [int]$Presses) {
    $null = [Ssf2t.TestConsole]::FreeConsole()
    # Windows may refuse the first attempt. Nothing has been sent yet, so another one cannot double the Ctrl+C.
    $clock = [Diagnostics.Stopwatch]::StartNew()
    while (-not [Ssf2t.TestConsole]::AttachConsole($Target)) {
        $reason = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
        if ($clock.Elapsed.TotalSeconds -gt 10) { "the console of the run could not be attached: Windows error $reason"; exit 1 }
        Start-Sleep -Milliseconds 100
    }
    $null = [Ssf2t.TestConsole]::SetConsoleCtrlHandler([IntPtr]::Zero, $true)
    for ($press = 0; $press -lt $Presses; $press++) {
        "Ctrl+C sent: $([Ssf2t.TestConsole]::GenerateConsoleCtrlEvent(0, 0))"
        Start-Sleep -Milliseconds 200
    }
    exit 0
}

# The second and third Ctrl+C go in while the run is closing.
function Send-WhileClosing($Case) {
    while (-not (Test-Path -LiteralPath (Join-Path $Case.Folder 'closing')) -and -not $Case.Process.HasExited -and $Case.Clock.Elapsed.TotalSeconds -lt 20) { Start-Sleep -Milliseconds 20 }
    $more = Start-Hidden @('-Press', "$($Case.Process.Id)", '-Presses', '2')
    $null = $more.Process.WaitForExit(15000)
    Set-Content -LiteralPath (Join-Path $Case.Folder 'pressed') -Value x
}

function Test-Interrupts([Collections.IDictionary]$Cases) {
    $script:InterruptTurn++
    $started = @(foreach ($name in $Cases.Keys) {
            $folder = Join-Path $Work "ctrl-$name-$script:InterruptTurn"
            New-Item -ItemType Directory -Force -Path $folder | Out-Null
            $case = Start-Hidden @('-Drive', $name, '-Folder', $folder, '-Label', "$PID-$script:InterruptTurn", '-Distro', $Distro)
            $case += @{ Name = $name; What = $Cases[$name]; Folder = $folder; Sender = $null }
            $case
        })
    $clock = [Diagnostics.Stopwatch]::StartNew()
    while (@($started | Where-Object { -not $_.Sender }).Count -and $clock.Elapsed.TotalSeconds -lt 60) {
        foreach ($case in $started) {
            if ($case.Sender -or -not (Test-Path -LiteralPath (Join-Path $case.Folder 'ready')) -and -not $case.Process.HasExited) { continue }
            $case.Sender = Start-Hidden @('-Press', "$($case.Process.Id)")
            $case.Clock.Restart()
        }
        Start-Sleep -Milliseconds 20
    }
    foreach ($case in $started) { if ($case.Name -eq 'three-times') { Send-WhileClosing $case } }
    foreach ($case in $started) {
        $what = $case.What
        $ended = $case.Process.WaitForExit([int][Math]::Max(1, 30000 - $case.Clock.ElapsedMilliseconds))
        if (-not $ended) { $case.Process.Kill($true); $case.Process.WaitForExit() }
        Check "${what}: the run ends" $ended "still running $($case.Clock.Elapsed.TotalSeconds) s after it"
        $text = $case.Out.Result + $case.Err.Result
        $run = Join-Path $case.Folder 'runs\run_001'
        $json = if (Test-Path -LiteralPath "$run\summary.json") { Get-Content -LiteralPath "$run\summary.json" -Raw | ConvertFrom-Json }
        Check "${what}: exit code 1 and INTERRUPTED" ($case.Process.ExitCode -eq 1 -and $json.result -eq 'INTERRUPTED' -and $text -match 'VALIDATION INTERRUPTED') "exit $($case.Process.ExitCode), $($json.result), $(if ($case.Sender) { $case.Sender.Out.Result } else { 'never ready' }) $(if (-not $json) { $text })"
        $last = @(($text -replace "`r", '').TrimEnd("`n") -split "`n")[-1]
        Check "${what}: the last line is the path of an existing log" ($last -ceq "Log: $run\validation.log" -and (Test-Path -LiteralPath "$run\validation.log")) $last
        $expected = if ($case.Name -eq 'reports') { 'PASS PASS' } else { (@($json.steps | ForEach-Object { 'NOT RUN' }) -join ' ') }
        Check "${what}: every step has the right status" ($json.steps.Count -gt 1 -and (@($json.steps | ForEach-Object { $_.status }) -join ' ') -eq $expected) (@($json.steps | ForEach-Object { $_.status }) -join ' ')
        foreach ($step in $json.steps) {
            if ($step.id -notlike 'windows/loud*') { continue }
            $seen = [LogCheck]::Read($step.log, '', $step.id)
            # The line that the end of the process cut in two is the only one that may be damaged.
            $seen.Damaged = [Math]::Max(0, $seen.Damaged - 2)
            Check "${what}: what was printed is kept, in order" ($seen.Out + $seen.Err -gt 4 -and -not $seen.Problems($seen.Out, $seen.Err)) "$($seen.Problems($seen.Out, $seen.Err)) of $($seen.Out + $seen.Err)"
        }
        if ($case.Name -eq 'wsl') {
            $alive = @(& wsl.exe -d $Distro --exec bash -c "pgrep -f '^ssf2t-log-$PID-$script:InterruptTurn' || true" | Where-Object { $_ })
            Check "${what}: no process is left in Linux" (-not $alive.Count) "$alive"
        } else { Test-Gone $what (Join-Path $case.Folder 'pids') $(if ($case.Name -eq 'several') { 6 } else { 1 }) }
        if ($case.Name -ne 'reports') { Check "${what}: it ends in a few seconds" ($json.seconds -lt 20) "$($json.seconds) s" }
    }
}

$Scenarios['interrupt'] = {
    for ($turn = 0; $turn -lt $Repeat; $turn++) {
        Test-Interrupts ([ordered]@{ 'stdout' = 'Ctrl+C, a loud stdout'; 'stderr' = 'Ctrl+C, a loud stderr'; 'several' = 'Ctrl+C, several steps'; 'draining' = 'Ctrl+C, the end of the output is awaited'
                'silent' = 'Ctrl+C, a silent step'; 'reports' = 'Ctrl+C, the reports are written'; 'three-times' = 'Ctrl+C three times' })
    }
}
$Scenarios['interrupt-wsl'] = {
    for ($turn = 0; $turn -lt $Repeat; $turn++) { Test-Interrupts @{ 'wsl' = 'Ctrl+C, a loud Linux step' } }
}

# ---- Defects ------------------------------------------------------------------------------------------------------

# Runs one scenario over a copy of the runner; the result is the list of the checks that failed.
function Invoke-CopiedScenario([string]$Name, [string]$Copy, [string]$What) {
    $answer = Join-Path $Work "$What.json"
    $info = New-Object Diagnostics.ProcessStartInfo $Shell
    foreach ($argument in '-NoProfile', '-NonInteractive', '-File', $PSCommandPath, '-Scenario', $Name, '-Tools', $Copy, '-ResultFile', $answer) { $info.ArgumentList.Add($argument) }
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $process = [Diagnostics.Process]::Start($info)
    if (-not $process.WaitForExit(240000)) {
        $process.Kill($true)
        throw "$What did not end: that is no detection"
    }
    if ($process.ExitCode -notin 0, 1 -or -not (Test-Path -LiteralPath $answer)) { throw "$What broke down (exit code $($process.ExitCode)): that is no detection" }
    return Get-Content -LiteralPath $answer -Raw | ConvertFrom-Json
}

function Test-Defect([string]$Name) {
    . (Join-Path $PSScriptRoot '_runner_log_defects.ps1')
    $case = $script:RunnerLogDefects[$Name]
    if (-not $case) { throw "there is no defect $Name" }
    $copy = Join-Path $Work 'tools'
    New-Item -ItemType Directory -Path $copy | Out-Null
    Copy-Item -Path (Join-Path $Tools '_validation.ps1'), (Join-Path $Tools '_validation_report.ps1'), (Join-Path $Tools '_issues.ps1'), (Join-Path $Tools 'ValidationOutput.cs') -Destination $copy
    Write-Host "defect ${Name}: $($case.What); scenario $($case.Scenario)"
    $healthy = Invoke-CopiedScenario $case.Scenario $copy 'the healthy runner'
    if ($healthy.failed.Count) { throw "the healthy runner fails $($healthy.failed.Count) checks: $($healthy.failed -join '; ')" }
    foreach ($edit in $case.Edits) {
        $path = Join-Path $copy $edit.File
        $text = [IO.File]::ReadAllText($path) -replace "`r`n", "`n"
        $old = $edit.Old -replace "`r`n", "`n"
        $count = ($text.Length - $text.Replace($old, '').Length) / $old.Length
        if ($count -ne 1) { throw "the text to replace is $count times in $($edit.File): $old" }
        [IO.File]::WriteAllText($path, $text.Replace($old, ($edit.New -replace "`r`n", "`n")))
    }
    $broken = Invoke-CopiedScenario $case.Scenario $copy 'the runner with the defect'
    $missed = @($case.Fails | Where-Object { $broken.failed -notcontains $_ })
    $more = @($broken.failed | Where-Object { $case.Fails -notcontains $_ -and $case.Also -notcontains $_ })
    foreach ($name_ in $missed) { Write-Host "FAIL: the defect was not noticed by: $name_" }
    foreach ($name_ in $more) { Write-Host "FAIL: the defect also broke: $name_" }
    if ($healthy.checks -lt 1 -or $missed.Count -or $more.Count) { return 1 }
    Write-Host "the healthy runner passed $($healthy.checks) checks; the defect failed the $($broken.failed.Count) expected"
    return 0
}

# ---- Measurements -------------------------------------------------------------------------------------------------

# One line of JSON. -Tools can name the tools folder of another version of the runner.
function Get-Measurement {
    $self = [Diagnostics.Process]::GetCurrentProcess()
    $counted = @{ Lines = 0L }
    $steps = @(1..$Processes | ForEach-Object { New-Producer "windows/p$_" @("--bytes=$Bytes", "--line-bytes=$LineBytes", "--stderr-every=$StderrEvery", "--times=$Work\t$_") @{ Timeout = 3600 } })
    $cpu = $self.TotalProcessorTime
    $reads = [IoCount]::Reads
    $result = Invoke-LogRun $steps -Jobs $Processes -Terminal:$Progress -Delay $ScreenDelay -LeftOut $Plan
    $self.Refresh()
    $spent = @(1..$Processes | ForEach-Object { [double]::Parse([IO.File]::ReadAllText("$Work\t$_"), [cultureinfo]::InvariantCulture) } | Sort-Object)[-1]
    foreach ($step in $steps) { $counted.Lines += [Math]::Ceiling($Bytes / ($LineBytes + 1)) }
    $mb = $Bytes * $Processes / 1MB
    return [ordered]@{ label = $Label; mb = [Math]::Round($mb, 3); processes = $Processes; progress = [bool]$Progress; screenDelay = $ScreenDelay; plan = $Plan
        status = (@($steps | ForEach-Object { $_.Status } | Select-Object -Unique) -join ','); seconds = [Math]::Round($result.Seconds, 3); producer = [Math]::Round($spent, 3)
        drain = [Math]::Round([Math]::Max(0.0, $result.Seconds - $spent), 3); mbPerSecond = [Math]::Round($mb / $result.Seconds, 2); linesPerSecond = [Math]::Round($counted.Lines / $result.Seconds)
        runnerCpu = [Math]::Round(($self.TotalProcessorTime - $cpu).TotalSeconds, 2); peakMB = [Math]::Round($self.PeakWorkingSet64 / 1MB); reads = [IoCount]::Reads - $reads; writes = $result.Writes; redraws = $result.Draws }
}

function Measure-Direct([string]$What, [string]$Target) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $info = New-Object Diagnostics.ProcessStartInfo 'cmd.exe', "/d /c `"`"$Producer`" --id=p --bytes=$Bytes >`"$Target`"`""
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    [Diagnostics.Process]::Start($info).WaitForExit()
    Write-Host (ConvertTo-Json -Compress ([ordered]@{ label = $What; mb = [Math]::Round($Bytes / 1MB, 3); seconds = [Math]::Round($watch.Elapsed.TotalSeconds, 3) }))
}

function Invoke-Benchmark {
    function Measure-Case([string]$What, [string[]]$Options) {
        $line = & $Shell -NoProfile -NonInteractive -File $PSCommandPath -Measure -Tools $Tools -Label $What @Options
        Write-Host $line
        if ($LASTEXITCODE -or "$line" -notmatch '"status":"PASS"') { Check "$What $Options" $false }
    }
    $all = 1KB, 64KB, 256KB, 1MB, 4MB, 8MB, 16MB, 32MB, 64MB, 128MB
    foreach ($Bytes in $all) { Measure-Direct 'A producer alone, discarded' 'NUL'; Measure-Direct 'B producer alone, to a file' (Join-Path $Work 'direct.txt') }
    foreach ($size in $all) { Measure-Case 'C runner without progress' @('-Bytes', $size) }
    foreach ($size in $all) { Measure-Case 'D runner with progress, plan of run_088' @('-Bytes', $size, '-Progress', '-Plan', 1700) }
    foreach ($delay in 10, 50, 72, 100, 250) { Measure-Case 'D slow terminal' @('-Bytes', 4MB, '-Progress', '-Plan', 1700, '-ScreenDelay', $delay) }
    foreach ($count in 1, 2, 4, 8) { Measure-Case 'E processes, half on stderr' @('-Bytes', 4MB, '-Progress', '-Processes', $count, '-StderrEvery', 2) }
    if (-not (Test-LinuxDistro)) { Write-Host "F NOT MEASURED: there is no WSL distribution $Distro"; return }
    $script_, $logs = @((Join-Path $PSScriptRoot 'test-runner-log.sh'), $Work | ForEach-Object { "$(& wsl.exe -d $Distro --exec wslpath -a $_)".Trim() })
    & wsl.exe -d $Distro --exec bash $script_ --benchmark "$logs/linux"
    if ($LASTEXITCODE) { Check 'F the Linux gate' $false }
}

# ---- What this script was asked for -------------------------------------------------------------------------------

if ($Press) { Send-Interrupt $Press $Presses }
if ($Drive) { Invoke-Drive $Drive }
if ('interrupt-wsl' -in $Scenario -and -not (Test-LinuxDistro)) {
    Write-Host "NOT RUN: there is no WSL distribution $Distro"
    exit 77
}
try {
    if ($Defect) { exit (Test-Defect $Defect) }
    if ($Measure) { ConvertTo-Json -Compress (Get-Measurement); exit 0 }
    if ($Benchmark) { Invoke-Benchmark }
    foreach ($name in $Scenario) {
        if (-not $Scenarios.Contains($name)) { throw "there is no scenario $name" }
        $watch = [Diagnostics.Stopwatch]::StartNew()
        & $Scenarios[$name]
        Write-Host ('{0}: {1:N1} s' -f $name, $watch.Elapsed.TotalSeconds)
    }
} finally { if (-not $Folder) { Remove-Item -LiteralPath $Work -Recurse -Force -ErrorAction SilentlyContinue } }
Write-Host "runner output: $($script:Checks) checks, $($script:Failed.Count) failures"
if ($ResultFile) { [IO.File]::WriteAllText($ResultFile, (ConvertTo-Json @{ checks = $script:Checks; failed = @($script:Failed) })) }
exit $(if ($script:Failed.Count) { 1 } else { 0 })
