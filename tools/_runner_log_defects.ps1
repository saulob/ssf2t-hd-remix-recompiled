# The defects that test-runner-log.ps1 -Defect puts into a copy of the runner. Each has the scenario that must notice
# it, the text it replaces (File, Old, New; Old exists exactly once) and the checks that must fail, no other. What a
# defect may break besides, depending on timing, is in Also.
$script:RunnerLogDefects = [ordered]@{}

function Add-RunnerLogDefect([string]$Name, [string]$What, [string]$Scenario, [object[]]$Edits, [string[]]$Fails, [string[]]$Also = @()) {
    $script:RunnerLogDefects[$Name] = @{ Name = $Name; What = $What; Scenario = $Scenario; Edits = $Edits; Fails = $Fails; Also = $Also }
}

function New-RunnerLogEdit([string]$File, [string]$Old, [string]$New) { return @{ File = $File; Old = $Old; New = $New } }

$engine = 'ValidationOutput.cs'
$runner = '_validation.ps1'
$report = '_validation_report.ps1'
$whole = { param($what) "${what}: its own log is whole"; "${what}: its part of validation.log is whole" }
$late = @('run_088: the step ends long before its limit') + (& $whole 'run_088')
# One turn of the runner for each thing that is read, as when PowerShell did the reading between two redraws.
$turnField = New-RunnerLogEdit $engine '    readonly object gate = new object();
    readonly Ssf2tLogFile stepLog;' '    public static readonly AutoResetEvent Turn = new AutoResetEvent(false);
    readonly object gate = new object();
    readonly Ssf2tLogFile stepLog;'
$turnGiven = New-RunnerLogEdit $runner '        Write-ValidationProgress $V
    }
}' '        Write-ValidationProgress $V
        $null = [Ssf2tStepOutput]::Turn.Set()
    }
}'
$readerStart = '            thread = new Thread(Run, 262144) { IsBackground = true };'

Add-RunnerLogDefect 'block-per-redraw' 'one 4 KB block is read for each turn of the runner' 'reference' @($turnField, $turnGiven
    (New-RunnerLogEdit $engine 'const int BlockBytes = 65536;' 'const int BlockBytes = 4096;')
    (New-RunnerLogEdit $engine 'Interlocked.Increment(ref owner.reads);' 'Interlocked.Increment(ref owner.reads); if (!owner.closed) Turn.WaitOne(1000);')) $late
Add-RunnerLogDefect 'line-per-redraw' 'one line is taken for each turn of the runner' 'reference' @($turnField, $turnGiven
    (New-RunnerLogEdit $engine 'if (owner.lines != null) owner.Keep(text);' 'if (!owner.closed) Turn.WaitOne(1000);')) $late
Add-RunnerLogDefect 'pause-per-block' 'the reading pauses after each block' 'reference' @(
    (New-RunnerLogEdit $engine 'Interlocked.Increment(ref owner.reads);' 'Interlocked.Increment(ref owner.reads); if (!owner.closed) Thread.Sleep(250);')) $late
Add-RunnerLogDefect 'flush-per-line' 'every line is a write of its own' 'reference' @(
    (New-RunnerLogEdit $engine 'if (owner.echo != null) owner.echo.Echo(mark + text);' 'owner.Commit(step, run); owner.stepLog.Flush(); owner.runLog.Flush();')) @('run_088: the logs are written in blocks')
Add-RunnerLogDefect 'reading-waits-for-screen' 'whoever writes to the terminal waits for it' 'held-screen' @(
    (New-RunnerLogEdit $engine 'ThreadPool.QueueUserWorkItem(delegate { Drain(); });' 'Drain();')) @('a stopped terminal: the steps end without it', 'a stopped terminal, -Verbose: the steps end without it') @(
    'a stopped terminal, -Verbose: it is told how many lines it missed', 'a stopped terminal: every step has its result', 'a stopped terminal, -Verbose: every step has its result')
Add-RunnerLogDefect 'screen-queue-unlimited' 'the lines for a stopped terminal pile up' 'held-screen' @(
    (New-RunnerLogEdit $engine 'if (size > EchoLimit) { leftOut++; return; }' '')) @('a stopped terminal, -Verbose: it is told how many lines it missed')
Add-RunnerLogDefect 'redraw-unlimited' 'the progress area is drawn on every turn, changed or not' 'slow-screen' @(
    (New-RunnerLogEdit $runner '$now - $V.LastDraw -lt 0.25' '$now - $V.LastDraw -lt 0')
    (New-RunnerLogEdit $runner 'if ($text -eq $V.DrawnText) { return }' '')) @('a step that prints nothing is not redrawn more than its clock changes')

Add-RunnerLogDefect 'stdout-not-read' 'stdout is not read' 'streams' @(
    (New-RunnerLogEdit $engine $readerStart '            thread = new Thread(isError ? (ThreadStart)Run : delegate { while (!owner.closed) Thread.Sleep(10); this.ended = true; }, 262144) { IsBackground = true };')) @(
    'streams: every step ends long before its limit', 'stdout and stderr in turn: its own log is whole', 'stdout and stderr in turn: its part of validation.log is whole')
Add-RunnerLogDefect 'stderr-not-read' 'stderr is not read' 'streams' @(
    (New-RunnerLogEdit $engine $readerStart '            thread = new Thread(!isError ? (ThreadStart)Run : delegate { while (!owner.closed) Thread.Sleep(10); this.ended = true; }, 262144) { IsBackground = true };')) (
    @('streams: every step ends long before its limit') + (& $whole 'stdout and stderr in turn') + (& $whole 'stderr alone') + (& $whole 'a little stderr'))
Add-RunnerLogDefect 'streams-in-sequence' 'stderr is read only after the end of stdout' 'streams' @(
    (New-RunnerLogEdit $engine $readerStart '            thread = new Thread(!isError ? (ThreadStart)Run : delegate { while (!owner.closed && !owner.readers[0].Ended) Thread.Sleep(10); Run(); }, 262144) { IsBackground = true };')) (
    @('streams: every step ends long before its limit') + (& $whole 'stdout and stderr in turn') + (& $whole 'stderr alone') + (& $whole 'a little stderr'))

Add-RunnerLogDefect 'last-block-lost' 'the block before the end never reaches the logs' 'last-line' @(
    (New-RunnerLogEdit $engine '            byte[] block = new byte[BlockBytes];
            try
            {' '            byte[] block = new byte[BlockBytes];
            byte[] late = null;
            try
            {')
    (New-RunnerLogEdit $engine 'if (owner.failure == null) channel.Take(block, count);' 'if (late != null) channel.Take(late, late.Length); late = new byte[count]; Buffer.BlockCopy(block, 0, late, 0, count);')) (
    (& $whole 'a last line without newline') + (& $whole 'the end of a long output') + 'a failure in the last line is the diagnosis' + 'a failure without newline on stderr is the diagnosis')
Add-RunnerLogDefect 'ended-with-its-process' 'the end of the process is taken for the end of its output' 'quick-end' @(
    (New-RunnerLogEdit $engine 'Interlocked.Increment(ref owner.reads);' 'Interlocked.Increment(ref owner.reads); Thread.Sleep(200);')
    (New-RunnerLogEdit $runner '    if ($Job.Output.Ended) { return $true }' '    return $true')) (
    & $whole 'a step that ends at once')
Add-RunnerLogDefect 'last-line-lost' 'a last line without newline is dropped' 'last-line' @(
    (New-RunnerLogEdit $engine 'if (heldBytes > 0 || inLine) EndLine(held, 0, 0);' '')) (
    (& $whole 'a last line without newline') + 'a failure without newline on stderr is the diagnosis')
Add-RunnerLogDefect 'line-doubled' 'a line cut by two blocks is written twice' 'streams' @(
    (New-RunnerLogEdit $engine '                heldBytes = 0;
            }' '                heldBytes = 0;
                WriteText(data, start, count);
            }')) ((& $whole 'stdout and stderr in turn') + (& $whole 'stderr alone') + (& $whole 'a little stderr'))
Add-RunnerLogDefect 'line-omitted' 'a line cut by two blocks is dropped' 'streams' @(
    (New-RunnerLogEdit $engine '                heldBytes = 0;
            }' '                heldBytes = 0;
                return;
            }')) ((& $whole 'stdout and stderr in turn') + (& $whole 'stderr alone') + (& $whole 'a little stderr'))
Add-RunnerLogDefect 'lines-reordered' 'the lines of a block reach the step log in another order' 'streams' @(
    (New-RunnerLogEdit $engine 'step.Append(mark).Append(text).Append(Environment.NewLine);' 'step.Insert(0, mark + text + Environment.NewLine);')) @(
    'stdout and stderr in turn: its own log is whole', 'stderr alone: its own log is whole', 'a little stderr: its own log is whole')
Add-RunnerLogDefect 'characters-split' 'each block is decoded by itself' 'unicode' @(
    (New-RunnerLogEdit $engine '            Buffer.BlockCopy(data, start, held, heldBytes, count);' '            string part = Loose.GetString(data, start, count);
            count = Loose.GetByteCount(part);
            if (held.Length < heldBytes + count) Array.Resize(ref held, heldBytes + count);
            Loose.GetBytes(part, 0, part.Length, held, heldBytes);')) (& $whole 'characters of several bytes')
Add-RunnerLogDefect 'colors-kept' 'terminal colors reach the logs' 'lines' @(
    (New-RunnerLogEdit $engine 'string text = Clean(line);' 'string text = line;')) (
    (& $whole 'colors') + 'colors: none in the log') @()
Add-RunnerLogDefect 'binary-hidden' 'bytes that are not text become the same sign' 'lines' @(
    (New-RunnerLogEdit $engine "if (line.IndexOf('\uFFFD') >= 0) line = Escape(data, start, count);" '')) @('bytes that are not text stay visible')
Add-RunnerLogDefect 'returns-ignored' 'a carriage return does not end a line' 'lines' @(
    (New-RunnerLogEdit $engine "else if (value == '\r' && returnEnds)" 'else if (count < 0)')) (& $whole 'CR') @(& $whole 'CRLF')
Add-RunnerLogDefect 'long-line-held' 'a line without an end is held whole' 'lines' @(
    (New-RunnerLogEdit $engine 'while (heldBytes > LineBytes) WritePiece();' '')) @('a line of 5 MB: it is cut into marked parts, so it is never held whole')
Add-RunnerLogDefect 'steps-mixed' 'lines go under the name of the step that started last' 'parallel' @(
    (New-RunnerLogEdit $engine '        prefix = "[" + id + "] ";' '        prefix = latest = "[" + id + "] ";')
    (New-RunnerLogEdit $engine '    readonly string prefix;' '    readonly string prefix;
    static volatile string latest;')
    (New-RunnerLogEdit $engine 'run.Append(owner.prefix)' 'run.Append(latest)')) @('2 at once: its part of validation.log is whole', '4 at once: its part of validation.log is whole', '8 at once: its part of validation.log is whole')
Add-RunnerLogDefect 'loud-step-first' 'the runner stays with a loud step until it ends' 'slots' @(
    (New-RunnerLogEdit $runner '            Read-ValidationJob $V $job
            # The end' '            Read-ValidationJob $V $job
            while ($job.Output.BytesRead -gt 100KB -and -not $job.Output.Ended) { Start-Sleep -Milliseconds 5 }
            # The end')) @('a loud step keeps no other step from starting, ending or running out of time')
Add-RunnerLogDefect 'queue-unlimited' 'lines the runner has not taken pile up' 'queue' @(
    (New-RunnerLogEdit $engine 'while (queued > QueueLimit && !closed) Monitor.Wait(lines);' '')) @('a busy runner: the lines that wait for it are limited')

Add-RunnerLogDefect 'timeout-after-exit' 'a step that has ended can still run out of time' 'held-pipe' @(
    (New-RunnerLogEdit $runner 'if (Test-ValidationDrained $V $job) { Complete-ValidationJob $V $job $false }' 'if (Test-ValidationDrained $V $job) { Complete-ValidationJob $V $job $false }
                elseif ($job.Clock.Elapsed.TotalSeconds -ge $job.Step.Timeout) { Stop-ValidationJob $V $job; Complete-ValidationJob $V $job $true }')) @(
    'a process that has ended passes although somebody else holds its pipe') @('a held pipe: the log says that it may go on')
Add-RunnerLogDefect 'held-pipe-awaited' 'a pipe somebody else holds is awaited for ever' 'held-pipe' @(
    (New-RunnerLogEdit $runner '    if ($Job.Output.Waiting -or $Job.Output.BytesRead - $Job.ReadAtExit -ge 1MB) { return $true }' '')) @(
    'the wait for such a pipe ends', 'a process that has ended passes although somebody else holds its pipe')
Add-RunnerLogDefect 'read-not-ended' 'a reader of a held pipe is not stopped' 'engine' @(
    (New-RunnerLogEdit $engine 'if (pipe != null) CancelIoEx(pipe.SafeFileHandle, IntPtr.Zero);' '')) @('engine, a held pipe: the end of the reading')
Add-RunnerLogDefect 'timeout-ignored' 'a step has no limit' 'limits' @(
    (New-RunnerLogEdit $runner '} elseif ($job.Clock.Elapsed.TotalSeconds -ge $job.Step.Timeout) {' '} elseif ($false) {')) @(
    'a silent step that hangs is TIMEOUT', 'a step that hangs after its output is TIMEOUT', 'a step that never stops printing is TIMEOUT', 'limits are kept in time')
Add-RunnerLogDefect 'descendant-left' 'only the process tree is stopped' 'orphans' @(
    (New-RunnerLogEdit $runner '    $Job.Group.Stop()' '')) @('a step that is timed out: no process is left')
Add-RunnerLogDefect 'handles-kept' 'the job object of a step is never closed' 'leaks' @(
    (New-RunnerLogEdit $runner '    $Job.Group.Dispose()' '')) @('five more runs leave no handles')

Add-RunnerLogDefect 'exit-code-lost' 'exit code 3 counts as a success' 'last-line' @(
    (New-RunnerLogEdit $runner 'if ($Code -eq 0) { return' 'if ($Code -in 0, 3) { return')) @(
    'exit code 3 is a failure', 'a failure in the last line is the diagnosis', 'summary.json has the result of the run')
Add-RunnerLogDefect 'report-incomplete' 'the steps that failed are missing in summary.json' 'last-line' @(
    (New-RunnerLogEdit $report '        steps = @($V.Steps.Values | ForEach-Object {' "        steps = @(`$V.Steps.Values | Where-Object { `$_.Status -ne 'FAIL' } | ForEach-Object {")) @('summary.json has the result of the run')
Add-RunnerLogDefect 'latest-incomplete' 'the copy of the log in latest is not finished' 'last-line' @(
    (New-RunnerLogEdit $report "    if (`$State -ne 'RUNNING') { `$V.LatestLog = 0L }" "    if (`$State -ne 'RUNNING') { return }")) @('latest holds the whole log of the run')
Add-RunnerLogDefect 'log-line-missing' 'the last line does not name the log' 'last-line' @(
    (New-RunnerLogEdit $report ' + @(Get-ValidationArtifactLines $V)' '')) @('a run with failures: the last line is the path of an existing log')
Add-RunnerLogDefect 'log-failure-passes' 'a log that could not be written does not matter' 'disk' @(
    (New-RunnerLogEdit $runner '    $Step.Writer.Flush()
    if ($Step.Writer.Failure) {' '    return
    if ($Step.Writer.Failure) {')
    (New-RunnerLogEdit $runner '        $lost = $Step.Writer.Failure' '        $lost = $null')
    (New-RunnerLogEdit $runner '    if ($lost) {
        if ($status' '    if ($false) {
        if ($status')
    (New-RunnerLogEdit $runner '    if ($V.Log.Failure) {
        $V.Error' '    if ($false) {
        $V.Error')) @('a full disk in the middle of a step: it does not pass', 'a full disk in the middle of a step: the reason is given', 'a full disk at the last write of a step: it does not pass',
    'a full disk at the last write of a step: the reason is given', 'a validation.log that cannot be written fails the run')
Add-RunnerLogDefect 'report-failure-passes' 'a report that could not be written does not matter' 'disk' @(
    (New-RunnerLogEdit $runner '    try { Write-ValidationSummary $V $State; return $State } catch {' '    try { Write-ValidationSummary $V $State; return $State } catch { return $State')) @('a report that cannot be written fails the run')
Add-RunnerLogDefect 'capture-lost' 'a missing capture of the Linux gate does not matter' 'captures' @(
    (New-RunnerLogEdit $runner '        } catch { "its captured output could not be read: $($_.Exception.InnerException.Message ?? $_.Exception.Message)" }' '        } catch { $null = $_ }')) @(
    'a capture that is missing cannot pass', 'a capture that is missing: the reason is given')
Add-RunnerLogDefect 'interrupt-passes' 'a run that Ctrl+C ended is a success' 'interrupt' @(
    (New-RunnerLogEdit $runner "    `$state = if (`$Interrupted) { 'INTERRUPTED' }" "    `$state = if (`$Interrupted) { 'PASSED' }")
    (New-RunnerLogEdit $runner "    if (`$state -ne 'INTERRUPTED' -and (Test-ValidationInterrupt `$V)) {" '    if ($false) {')) @(
    'Ctrl+C, a loud stdout: exit code 1 and INTERRUPTED', 'Ctrl+C, a loud stderr: exit code 1 and INTERRUPTED', 'Ctrl+C, several steps: exit code 1 and INTERRUPTED',
    'Ctrl+C, the end of the output is awaited: exit code 1 and INTERRUPTED', 'Ctrl+C, a silent step: exit code 1 and INTERRUPTED', 'Ctrl+C three times: exit code 1 and INTERRUPTED',
    'Ctrl+C, the reports are written: exit code 1 and INTERRUPTED')
Add-RunnerLogDefect 'closing-stopped' 'a repeated Ctrl+C stops the closing of the run' 'interrupt' @(
    (New-RunnerLogEdit $runner '(Closing ? 10 : 3)' '3')) @('Ctrl+C three times: exit code 1 and INTERRUPTED', 'Ctrl+C three times: the last line is the path of an existing log') @(
    'Ctrl+C three times: every step has the right status', 'Ctrl+C three times: it ends in a few seconds')
Add-RunnerLogDefect 'old-type-reused' 'the type an earlier runner compiled is taken for the new one' 'old-session' @(
    (New-RunnerLogEdit $runner "'Ssf2tValidationInterrupt2' -as [type]" "'Ssf2tValidationInterrupt' -as [type]")) @('an older terminal: the run closes and passes')
