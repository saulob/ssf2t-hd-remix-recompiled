# The issue registry (issues.json) and what it selects. Dot-sourced by test.ps1 and test-validation.ps1.

function Read-IssueRegistry([string]$Path) {
    $data = Get-Content -LiteralPath $Path -Raw | ConvertFrom-Json -AsHashtable
    $issues = [ordered]@{}
    foreach ($record in $data.issues) {
        $number = [int]$record.number
        if ($issues.Contains("$number")) { throw "$Path registers issue #$number twice" }
        $issues["$number"] = $record
    }
    foreach ($record in $issues.Values) {
        if (-not $record.sameTestsAs) { continue }
        $source = $issues["$($record.sameTestsAs)"]
        if (-not $source -or $source.sameTestsAs) { throw "$Path gives issue #$($record.number) the tests of no registered issue" }
        foreach ($key in 'tests', 'counterproofs', 'linuxTests', 'linuxCounterproofs', 'evidence', 'optional') {
            if ($source.Contains($key)) { $record[$key] = $source[$key] }
        }
    }
    $filters = @{}
    foreach ($name in $data.filters.Keys) { $filters[$name] = @($data.filters[$name]) }
    return @{ Issues = $issues; Filters = $filters }
}

function ConvertTo-IssueNumbers([string[]]$Text) {
    $numbers = [Collections.Generic.List[int]]::new()
    foreach ($item in @($Text | ForEach-Object { "$_" -split ',' })) {
        if ($item.Trim() -notmatch '^#?(\d{1,6})$') { throw "'$item' is not an issue number" }
        if (-not $numbers.Contains([int]$Matches[1])) { $numbers.Add([int]$Matches[1]) }
    }
    return $numbers.ToArray()
}

function Get-IssuePatterns($Record, [string]$Platform) {
    @($Record.tests) + @($Record.counterproofs)
    if ($Platform -eq 'Linux') { @($Record.linuxTests) + @($Record.linuxCounterproofs) }
}

# $Ids holds, for each platform in scope, the step ids it has without their platform prefix.
function Resolve-Issues($Registry, [int[]]$Numbers, [Collections.IDictionary]$Ids) {
    $found = [Collections.Generic.List[object]]::new()
    $unknown = [Collections.Generic.List[int]]::new()
    $missing = [Collections.Generic.List[string]]::new()
    foreach ($number in $Numbers) {
        $record = $Registry.Issues["$number"]
        if (-not $record) { $unknown.Add($number); continue }
        $tests = [Collections.Generic.List[string]]::new()
        foreach ($platform in $Ids.Keys) {
            foreach ($pattern in @(Get-IssuePatterns $record $platform | Where-Object { $_ })) {
                $matched = @($Ids[$platform] | Where-Object { $_ -like $pattern })
                if (-not $matched.Count) { $missing.Add("#$number ${platform}: no step matches '$pattern'"); continue }
                foreach ($id in $matched) {
                    $full = "$($platform.ToLowerInvariant())/$id"
                    if (-not $tests.Contains($full)) { $tests.Add($full) }
                }
            }
        }
        if (-not $tests.Count -and $Ids.Count) { $missing.Add("#$number has no test on $(@($Ids.Keys) -join ' or ')") }
        $found.Add([pscustomobject]@{ Number = $number; Title = "$($record.title)"; Tests = $tests.ToArray(); Steps = @() })
    }
    return @{ Issues = $found.ToArray(); Unknown = $unknown.ToArray(); Missing = $missing.ToArray() }
}

# What a run of only the selected steps has to compile; nothing when every suite is selected.
function Get-PartialBuildTargets([object[]]$Plan, $Selected) {
    $suites = @($Plan | Where-Object { $_.Platform -eq 'Windows' -and $_.Data.Target })
    if (-not @($suites | Where-Object { -not $Selected.Contains($_.Id) }).Count) { return }
    $targets = @($suites | Where-Object { $Selected.Contains($_.Id) } | ForEach-Object { $_.Data.Target })
    if (@($Selected | Where-Object { $_ -in 'cross/wire_identical', 'linux/wire_peer', 'linux/wire_worker_peer' }).Count) { $targets += 'ssf2t_wire_parity_tests' }
    $targets | Sort-Object -Unique
}

# The tests of one issue with everything they need.
function Get-IssueClosure([string[]]$Tests, [Collections.IDictionary]$ById) {
    $seen = [Collections.Generic.HashSet[string]]::new()
    $queue = [Collections.Generic.Queue[string]]::new()
    foreach ($id in $Tests) { $queue.Enqueue($id) }
    $ordered = [Collections.Generic.List[string]]::new()
    while ($queue.Count) {
        $id = $queue.Dequeue()
        if (-not $ById[$id] -or -not $seen.Add($id)) { continue }
        $ordered.Add($id)
        foreach ($need in $ById[$id].Data.Requires) { $queue.Enqueue($need) }
    }
    return $ordered.ToArray()
}

function Get-IssueState([string[]]$Statuses) {
    if (@($Statuses | Where-Object { $_ -in 'FAIL', 'CRASH', 'TIMEOUT', 'BLOCKED', 'NOT RUN' }).Count) { return 'FAIL' }
    if (-not $Statuses.Count -or @($Statuses | Where-Object { $_ -ne 'PASS' }).Count) { return 'INCOMPLETE' }
    return 'PASS'
}

function Get-IssueResults($V) {
    foreach ($issue in $V.Issues) {
        $steps = @($issue.Steps | ForEach-Object { $V.Steps[$_] } | Where-Object { $_ })
        $failed = @($steps | Where-Object { $_.Status -in 'FAIL', 'CRASH', 'TIMEOUT', 'BLOCKED', 'NOT RUN' } | ForEach-Object { $_.Id })
        $shared = [ordered]@{}
        foreach ($id in $failed) {
            $others = @($V.Issues | Where-Object { $_.Number -ne $issue.Number -and $_.Steps -contains $id } | ForEach-Object { $_.Number })
            if ($others.Count) { $shared[$id] = $others }
        }
        [ordered]@{
            number = $issue.Number; title = $issue.Title; result = Get-IssueState @($steps | ForEach-Object { "$($_.Status)" })
            steps = @($issue.Steps); tests = @($issue.Tests); failed = $failed; sharedFailures = $shared
        }
    }
}

function Get-IssueLines([object[]]$Results) {
    if ($Results.Count -eq 1) { return "Issue: #$($Results[0].number) - $($Results[0].title)" }
    $width = ($Results | ForEach-Object { $_.title.Length } | Measure-Object -Maximum).Maximum
    foreach ($result in $Results) { "{0,-5}{1}  {2}" -f "#$($result.number)", $result.title.PadRight($width), $result.result }
}
