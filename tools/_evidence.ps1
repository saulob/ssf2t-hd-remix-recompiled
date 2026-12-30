# What earlier runs proved, how long steps take and how many fit at once. Dot-sourced by _validation.ps1.
# evidence.jsonl beside the run folders holds a line for each PASS with what it rests on (step-keys.mjs); the last line of
# a step counts, and one without a key takes the step's result back.

function Read-ValidationEvidence([string]$Path) {
    $evidence = @{}
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $evidence }
    foreach ($line in [IO.File]::ReadLines($Path)) {
        if (-not $line) { continue }
        # A run stopped in the middle of a line leaves half of it.
        try { $entry = $line | ConvertFrom-Json -AsHashtable -DateKind String -ErrorAction Stop } catch { continue }
        if (-not $entry.id) { continue }
        if ($entry.key -and $entry.run) { $evidence[$entry.id] = $entry } else { $evidence.Remove($entry.id) }
    }
    return $evidence
}

function Write-ValidationEvidence($V, $Step, [string]$Key) {
    $id = "$($V.Scope)|$($Step.Id)"
    $entry = [ordered]@{ id = $id }
    if ($Key) {
        $entry.key = $Key
        $entry.run = Split-Path $V.Directory -Leaf
        $entry.when = Get-Date -Format 'yyyy-MM-dd HH:mm:ss zzz'
        $entry.seconds = $Step.Seconds
    } elseif (-not $V.Evidence.ContainsKey($id)) { return }
    for ($try = 1; ; $try++) {
        try { [IO.File]::AppendAllText($V.EvidencePath, "`n$($entry | ConvertTo-Json -Compress)`n", $script:ValidationUtf8); break } catch {
            if ($try -ge 5) { $V.Screen.WriteLine("The result of $($Step.Id) could not be kept for -Resume: $($_.Exception.Message)"); return }
            Start-Sleep -Milliseconds 50
        }
    }
    if ($Key) { $V.Evidence[$id] = $entry } else { $V.Evidence.Remove($id) }
}

# Only what ran in this run is kept; a failure also takes back what an earlier run proved.
function Save-ValidationResult($V, $Step) {
    if ($Step.Reused) { return }
    if ($Step.Status -eq 'PASS') { if ($Step.Key) { Write-ValidationEvidence $V $Step $Step.Key } }
    elseif ($Step.Status -in 'FAIL', 'CRASH', 'TIMEOUT') { Write-ValidationEvidence $V $Step '' }
}

# Results whose files changed while the run went on prove nothing about the new ones.
function Remove-ValidationStaleResults($V) {
    if (-not $V.ChangedKeys) { return }
    try { $ids = @(& $V.ChangedKeys) } catch { $ids = @($V.Steps.Keys) }
    foreach ($id in $ids) {
        $step = $V.Steps[$id]
        if ($step -and $step.Key -and -not $step.Reused -and $step.Status -eq 'PASS') { Write-ValidationEvidence $V $step '' }
    }
}

# What the key of the earlier result has otherwise: why a step runs again.
function Get-ValidationKeyChange([string]$Old, [string]$New) {
    $parts = @{}
    foreach ($part in $Old -split ';') { $name, $hash = $part -split '=', 2; $parts[$name] = $hash }
    $changed = @(foreach ($part in $New -split ';') { $name, $hash = $part -split '=', 2; if ($parts[$name] -cne $hash) { $name }; $parts.Remove($name) }) + @($parts.Keys)
    return $changed -join ', '
}

# True when the step is over because an earlier result still holds.
function Test-ValidationReuse($V, $Step) {
    if ($null -ne $Step.Key) { return $false }
    $Step.Key = "$(if ($V.KeyOf) { & $V.KeyOf $Step })"
    if (-not $V.Resume -or -not $Step.Key) { return $false }
    $earlier = $V.Evidence["$($V.Scope)|$($Step.Id)"]
    if (-not $earlier) { return $false }
    if ($earlier.key -cne $Step.Key) {
        $V.Log.WriteLine("[$($Step.Id)] runs again: $(Get-ValidationKeyChange $earlier.key $Step.Key) changed since $($earlier.run)")
        return $false
    }
    if ($Step.Precheck -and (& $Step.Precheck $Step)) { return $false }
    Complete-ValidationReuse $V $Step $earlier
    return $true
}

function Complete-ValidationReuse($V, $Step, $Earlier) {
    $Step.Reused = $Earlier
    Complete-ValidationStep $V $Step 'PASS' "not run again: $($Earlier.run) passed it on $($Earlier.when) and nothing it rests on has changed" $null 0
}

# REUSED, CANCELLED and PENDING say more than the status the run counts.
function Get-ValidationOutcome($V, $Step) {
    if ($Step.Reused) { return 'REUSED' }
    if ($Step.Status -ne 'NOT RUN') { return $Step.Status }
    if ($Step.Outcome) { return $Step.Outcome }
    if (-not $V.StopReason) { return 'NOT RUN' }
    return $(if ($Step.Clock) { 'CANCELLED' } else { 'PENDING' })
}

# ---- Time --------------------------------------------------------------------------------------------------------

# The median of the last runs; $null for a step that never ran.
function Get-ValidationEstimate($V, $Step) {
    $samples = @($V.History["$($V.Scope)|$($Step.Id)"] | Where-Object { $null -ne $_ } | Sort-Object)
    if ($samples.Count) { return $samples[[int][Math]::Floor($samples.Count / 2)] }
}

function Get-ValidationTimeLeft($V) {
    if (-not $V.Limit) { return [double]::MaxValue }
    return $V.Limit - $V.Clock.Elapsed.TotalSeconds
}

function Test-ValidationTimeLimit($V) {
    if (-not $V.StopReason -and (Get-ValidationTimeLeft $V) -le 0) {
        $V.OutOfTime = $true
        $V.StopReason = "the time limit of $(Format-ValidationTime $V.Limit) was reached"
    }
}

function Set-ValidationPending($V, $Step, [string]$Why) {
    $Step.Outcome = 'PENDING'
    Complete-ValidationStep $V $Step 'NOT RUN' $Why
}

# ---- The machine ---------------------------------------------------------------------------------------------------

if (-not ('Ssf2tMemory' -as [type])) {
    Add-Type -TypeDefinition @'
using System.Runtime.InteropServices;
public static class Ssf2tMemory {
    [StructLayout(LayoutKind.Sequential)] struct Status { public uint Length, Load; public ulong Total, Free, TotalPage, FreePage, TotalVirtual, FreeVirtual, Extended; }
    [DllImport("kernel32.dll")] static extern bool GlobalMemoryStatusEx(ref Status status);
    public static double FreeGigabytes() {
        var status = new Status { Length = (uint)Marshal.SizeOf<Status>() };
        return GlobalMemoryStatusEx(ref status) ? status.Free / 1073741824.0 : 0;
    }
}
'@
}
$script:ValidationReserve = 3.0  # GB that stay free

# A quarter of the processors, as a step has more than one busy thread, and what fits in memory. Past 8 the steps that
# measure time would share a machine that is full.
function Get-ValidationJobs([int]$Processors, [double]$FreeGigabytes) {
    $fit = [int][Math]::Floor(($FreeGigabytes - $script:ValidationReserve) / 1.5)
    return [Math]::Max(1, [Math]::Min(8, [Math]::Min([int][Math]::Ceiling($Processors / 4), $fit)))
}

# A heavy step counts for more once there are places enough: four of them run at once on 4 as on 8.
function Get-ValidationWeight($V, $Step) { return [Math]::Max(1, [Math]::Min($Step.Weight, [int][Math]::Floor($V.Jobs / 4))) }

# What others wait for comes first, then the longest, then what needs the machine for itself.
function Get-ValidationOrder($V, [object[]]$Steps) {
    $needed = @{}
    foreach ($step in $Steps) { foreach ($id in @($step.Needs) + @($step.Data.Requires)) { if ($id) { $needed[$id] = $true } } }
    # The gate of the other system is needed too, but it is a long run of its own.
    $isFirst = { $needed[$_.Id] -and -not ($_.Distro -and $_.OnLine -and @($_.Needs).Count) }
    $first = @($Steps | Where-Object $isFirst)
    $rest = @($Steps | Where-Object { -not (& $isFirst) })
    $shared = @($rest | Where-Object { -not $_.Alone })
    $longest = @($shared | Sort-Object -Stable -Descending { [double](Get-ValidationEstimate $V $_) })
    return $first + $longest + @($rest | Where-Object Alone)
}
