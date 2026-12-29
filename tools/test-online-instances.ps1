<#
.SYNOPSIS
  Checks tools\online-instances.ps1 without starting the game. -Stop and -Status run against process tables kept in
  memory, then against hidden shells that end when they are signaled; no process is ever ended by force. The files the
  run makes are removed one by one, only its own.
  -Defect puts one defect into a copy of the script (or of the cleanup); the run passes only when a check catches it.
#>
param(
    [ValidateSet('', 'localhost_service', 'shared_profile', 'identity_copied', 'same_controller', 'linked_profile',
        'main_profile', 'held_profile_opened', 'other_process_taken', 'both_audible', 'other_program_selected',
        'reused_pid_accepted', 'player_ignored', 'repeat_has_effect', 'wrong_target', 'forced_although_closed',
        'failure_stops_the_rest', 'left_open_reported_closed', 'temporaries_kept', 'persistent_as_temporary')][string]$Defect = ''
)
$ErrorActionPreference = 'Stop'
$Work = [IO.Path]::GetFullPath((Join-Path ([IO.Path]::GetTempPath()) ('ssf2t-online-instances-' + [guid]::NewGuid().ToString('N'))))
$failed = @{}
$checks = 0
function Check([bool]$ok, [string]$name, [string]$where) {
    $script:checks++
    if (-not $ok -and -not $failed.ContainsKey($name)) { $script:failed[$name] = $true; Write-Host "  $(if ($Defect) { 'caught' } else { 'FAIL' }) $name ($where)" }
}

# Each defect: the text it replaces, what replaces it, and the check that must fail.
$Defects = @{
    localhost_service         = @('SSF2T_LOBBY        = $null', "SSF2T_LOBBY        = 'ws://127.0.0.1:8787/'", 'official')
    shared_profile            = @('"player$Number"', "'player1'", 'separate')
    identity_copied           = @('    $name = "ssf2t_online_name', ('    Copy-Item -LiteralPath (Join-Path $CopyFrom ''online_identity.ini'') -Destination $Profile.User' + "`n" + '    $name = "ssf2t_online_name'), 'identity')
    same_controller           = @('$Controller1 -eq $Controller2', '$false', 'controllers')
    linked_profile            = @('if ($item -and ($item.Attributes', 'if ($false -and ($item.Attributes', 'linked')
    main_profile              = @('if ((Test-Inside $Profile.User $CopyFrom) -or (Test-Inside $CopyFrom $Profile.User)) {', 'if ($false) {', 'main')
    held_profile_opened       = @('(Get-PlayerProcess $one) -or (Test-Held $one)', '(Get-PlayerProcess $one)', 'held')
    other_process_taken       = @('$_.Path -eq $Executable -and $_.CommandLine -match $argument', '$_.Path -eq $Executable', 'others')
    both_audible              = @("`$muted = `$Audio -ne 'Both' -and `$Audio -ne `"Player`$number`"", '$muted = $false', 'audio')
    other_program_selected    = @('$_.Path -eq $Executable -and $_.CommandLine -match $argument', '$_.CommandLine -match $argument', 'programs')
    reused_pid_accepted       = @(' -and $_.Started -eq $Target.Started }', ' }', 'reused')
    player_ignored            = @('foreach ($target in $found) {', 'foreach ($target in @($found | Select-Object -Skip 1)) {', 'closed')
    repeat_has_effect         = @('    foreach ($target in $found) {', ('    if (-not $found) { & $operations.Close ([pscustomobject]@{ Id = 0 }) }' + "`n" + '    foreach ($target in $found) {'), 'repeat')
    wrong_target              = @('& $operations.Close $target | Out-Null', '& $operations.Close ([pscustomobject]@{ Id = $target.Id + 1000000 }) | Out-Null', 'targets')
    forced_although_closed    = @('if (-not (& $operations.Wait $target 8000) -and', 'if ($true -and', 'forced')
    failure_stops_the_rest    = @('could not be closed: $($_.Exception.Message)"', ('could not be closed: $($_.Exception.Message)"' + "`n" + '            throw'), 'partial')
    left_open_reported_closed = @('$left = @($found | Where-Object { Test-Same $Profile $_ })', '$left = @()', 'report')
    temporaries_kept          = @('[IO.File]::Delete($path)', '$null = $path', 'temporaries')
    persistent_as_temporary   = @('if (-not $full.StartsWith("$Root\", [StringComparison]::OrdinalIgnoreCase)) { return $false }', '', 'persistent')
}
# Caught by the process tables alone: these runs make no files.
$InMemory = 'other_process_taken', 'other_program_selected', 'reused_pid_accepted', 'player_ignored', 'repeat_has_effect',
'wrong_target', 'forced_although_closed', 'failure_stops_the_rest', 'left_open_reported_closed'

# Deletes only the named files and then the named folders, one at a time and never through a link. Kept as text so that
# a counterproof can change it in memory.
$Cleanup = @'
function Test-Owned([string]$Root, [string]$Path) {
    $full = [IO.Path]::GetFullPath($Path)
    if (-not $full.StartsWith("$Root\", [StringComparison]::OrdinalIgnoreCase)) { return $false }
    for ($parent = Split-Path $full -Parent; $parent.Length -gt $Root.Length; $parent = Split-Path $parent -Parent) {
        $item = Get-Item -LiteralPath $parent -Force -ErrorAction SilentlyContinue
        if ($item -and ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) { return $false }
    }
    $true
}
function Remove-Owned([string]$Root, [string[]]$Files, [string[]]$Folders) {
    foreach ($name in $Files) {
        $path = Join-Path $Root $name
        if ((Test-Owned $Root $path) -and [IO.File]::Exists($path)) { [IO.File]::Delete($path) }
    }
    foreach ($path in @($Folders | ForEach-Object { Join-Path $Root $_ }) + $Root) {
        if (($path -ne $Root -and -not (Test-Owned $Root $path)) -or -not [IO.Directory]::Exists($path)) { continue }
        # A folder that still holds something stays, and the run reports it.
        try { [IO.Directory]::Delete($path) } catch [IO.IOException] { }
    }
}
'@

$source = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'online-instances.ps1')).Replace("`r`n", "`n")
$cleanupText = $Cleanup.Replace("`r`n", "`n")
$expected = ''
if ($Defect) {
    if ($Defects[$Defect].Count -ne 3) { Write-Host "the defect $Defect needs its text, its replacement and its check"; exit 2 }
    $old, $new, $expected = $Defects[$Defect]
    $inCleanup = $Defect -in 'temporaries_kept', 'persistent_as_temporary'
    $text = if ($inCleanup) { $cleanupText } else { $source }
    if ($text.IndexOf($old) -lt 0 -or $text.IndexOf($old) -ne $text.LastIndexOf($old)) { Write-Host "the text must be there once: $old"; exit 2 }
    if ($inCleanup) { $cleanupText = $text.Replace($old, $new) } else { $source = $text.Replace($old, $new) }
}
$Tool = [scriptblock]::Create($source)

$program = Join-Path $Work 'program.exe'
$root = Join-Path $Work 'instances é'
$main = Join-Path $Work 'main'
$user1 = Join-Path $root 'player1\user_data'
$user2 = Join-Path $root 'player2\user_data'

# What the script says, kept even when it ends with an error.
function Invoke-Tool([hashtable]$Options) {
    $all = @{ InstanceRoot = $root; CopyFrom = $main; GameData = (Join-Path $Work 'game data'); Executable = $program }
    foreach ($key in $Options.Keys) { $all[$key] = $Options[$key] }
    $lines = [Collections.Generic.List[string]]::new()
    try { & $Tool @all 6>&1 | ForEach-Object { $lines.Add("$_") }; $ok = $true } catch { $lines.Add("$_"); $ok = $false }
    [pscustomobject]@{ Ok = $ok; Text = $lines -join "`n" }
}

# ---- -Stop and -Status on process tables in memory: nothing is read from or written to disk.

function New-Entry([int]$Id, [string]$User, [string]$Path = $program, [string]$CommandLine = '', [datetime]$Started = [datetime]'2026-01-01') {
    if (-not $CommandLine) { $CommandLine = "`"$program`" `"--game_data_root=x`" --user_data_root=`"$User`"" }
    [pscustomobject]@{ Id = $Id; Path = $Path; CommandLine = $CommandLine; Started = $Started }
}

# Processes that are nobody's, some of them very close to a player's.
function Get-Bystanders {
    New-Entry 901 $user1 (Join-Path $Work 'elsewhere\program.exe')
    New-Entry 902 $user1 (Join-Path $Work 'program2.exe')
    New-Entry 903 (Join-Path $Work 'no build\user_data')
    New-Entry 904 "${user1}2"
    New-Entry 905 $user1 $program "`"$program`" --other_root=`"$user1`""
    New-Entry 906 $user1 $null
    New-Entry 907 $user1 $program ' '
    $unstarted = New-Entry 908 $user1
    $unstarted.Started = $null
    $unstarted
    New-Entry 909 $user2 'C:\Windows\notepad.exe' "notepad.exe `"--user_data_root=$user2`""
    New-Entry 910 $main
}

# A table and the operations on it. A process asked to close ends while it is waited for. `Ignores` stay open when
# asked, `Stays` also when forced, `Refuses` throw, and `Change` runs before each listing after the first.
function New-Table([object[]]$Players, [int[]]$Ignores = @(), [int[]]$Stays = @(), [int[]]$Refuses = @(), [scriptblock]$Change) {
    $table = @{ Entries = [Collections.Generic.List[object]]::new(); Asked = [Collections.Generic.List[int]]::new()
        Forced = [Collections.Generic.List[int]]::new(); Lists = 0 }
    foreach ($entry in @(Get-Bystanders) + $Players) { $table.Entries.Add($entry) }
    $table.Operations = @{
        List  = {
            param($Name)
            if ($table.Lists++ -and $Change) { & $Change $table }
            # New records each time, as a real listing gives.
            foreach ($entry in $table.Entries) { $entry.PSObject.Copy() }
        }.GetNewClosure()
        Close = {
            param($Target)
            if ($Target.Id -in $Refuses) { throw 'access is denied' }
            $table.Asked.Add($Target.Id)
        }.GetNewClosure()
        Wait  = {
            param($Target, $Milliseconds)
            if ($table.Asked.Contains($Target.Id) -and $Target.Id -notin $Ignores -and $Target.Id -notin $Stays) {
                [void]$table.Entries.RemoveAll({ param($one) $one.Id -eq $Target.Id -and $one.Started -eq $Target.Started })
            }
            -not @($table.Entries | Where-Object { $_.Id -eq $Target.Id -and $_.Started -eq $Target.Started }).Count
        }.GetNewClosure()
        Force = {
            param($Target)
            $table.Forced.Add($Target.Id)
            if ($Target.Id -notin $Stays) { [void]$table.Entries.RemoveAll({ param($one) $one.Id -eq $Target.Id }) }
        }.GetNewClosure()
    }
    $table
}

function Get-Ids($List) { @($List | Sort-Object) -join ',' }
function Both { New-Entry 11 $user1; New-Entry 22 $user2 }

function Test-StopInMemory {
    $table = New-Table (Both)
    $status = Invoke-Tool @{ Status = $true; Processes = $table.Operations }
    Check ($status.Text -match 'Player 1: running \(process 11\)' -and $status.Text -match 'Player 2: running \(process 22\)') 'others' "status: $($status.Text)"
    Check ($table.Asked.Count -eq 0) 'targets' 'status asks nothing to close'

    $stop = Invoke-Tool @{ Stop = $true; Processes = $table.Operations }
    Check ($stop.Ok -and $stop.Text -match 'Player 1: closed' -and $stop.Text -match 'Player 2: closed') 'closed' "two open: $($stop.Text)"
    Check ((Get-Ids $table.Asked) -eq '11,22') 'targets' "two open asked $(Get-Ids $table.Asked)"
    Check (@($table.Asked | Where-Object { $_ -ge 900 }).Count -eq 0) 'programs' 'no one else is asked'
    Check ($table.Forced.Count -eq 0) 'forced' 'a player that closes is not ended'
    Check ($table.Entries.Count -eq @(Get-Bystanders).Count) 'closed' 'only the players left the table'

    $table.Asked.Clear()
    $again = Invoke-Tool @{ Stop = $true; Processes = $table.Operations }
    Check ($again.Ok -and $table.Asked.Count -eq 0 -and $again.Text -match 'Player 1: not running' -and $again.Text -match 'Player 2: not running') 'repeat' "again: $($again.Text)"

    $table = New-Table @(New-Entry 22 $user2)
    $one = Invoke-Tool @{ Stop = $true; Processes = $table.Operations }
    Check ($one.Ok -and (Get-Ids $table.Asked) -eq '22' -and $one.Text -match 'Player 1: not running' -and $one.Text -match 'Player 2: closed') 'closed' "one open: $($one.Text)"

    $table = New-Table @()
    $none = Invoke-Tool @{ Stop = $true; Processes = $table.Operations }
    Check ($none.Ok -and $table.Asked.Count -eq 0 -and $table.Forced.Count -eq 0) 'repeat' "none open: $($none.Text)"

    $table = New-Table (Both)
    $second = Invoke-Tool @{ Stop = $true; Player = 2; Processes = $table.Operations }
    Check ($second.Ok -and (Get-Ids $table.Asked) -eq '22') 'targets' '-Player 2 reaches player 2 alone'

    # Player 1's process ends between being found and being asked.
    $table = New-Table (Both) -Change { param($t) [void]$t.Entries.RemoveAll({ param($one) $one.Id -eq 11 }) }
    $ended = Invoke-Tool @{ Stop = $true; Processes = $table.Operations }
    Check ($ended.Ok -and (Get-Ids $table.Asked) -eq '22') 'reused' "already ended: asked $(Get-Ids $table.Asked)"

    # Its id goes to another process of the same kind between being found and being asked.
    $table = New-Table (Both) -Change {
        param($t)
        foreach ($entry in $t.Entries) { if ($entry.Id -eq 11) { $entry.Started = [datetime]'2026-02-02' } }
    }
    $reused = Invoke-Tool @{ Stop = $true; Processes = $table.Operations }
    Check ((Get-Ids $table.Asked) -eq '22' -and $table.Forced.Count -eq 0) 'reused' "id reused before the request: asked $(Get-Ids $table.Asked)"

    # The same after it was asked and before it would be ended.
    $table = New-Table (Both) -Ignores 11 -Change {
        param($t)
        if ($t.Asked.Contains(11)) { foreach ($entry in $t.Entries) { if ($entry.Id -eq 11) { $entry.Started = [datetime]'2026-02-02' } } }
    }
    [void](Invoke-Tool @{ Stop = $true; Processes = $table.Operations })
    Check ($table.Forced.Count -eq 0) 'reused' 'id reused after the request'

    $table = New-Table (Both) -Ignores 11
    $stubborn = Invoke-Tool @{ Stop = $true; Processes = $table.Operations }
    Check ($stubborn.Ok -and (Get-Ids $table.Forced) -eq '11') 'forced' "one that ignores the request: forced $(Get-Ids $table.Forced)"

    $table = New-Table (Both) -Refuses 11
    $refused = Invoke-Tool @{ Stop = $true; Processes = $table.Operations }
    Check ((Get-Ids $table.Asked) -eq '22' -and $refused.Text -match 'Player 2: closed') 'partial' "one refuses: $($refused.Text)"
    Check (-not $refused.Ok -and $refused.Text -match 'Player 1: still open \(process 11\)') 'report' "one refuses: $($refused.Text)"

    $table = New-Table (Both) -Stays 11
    $stays = Invoke-Tool @{ Stop = $true; Processes = $table.Operations }
    Check (-not $stays.Ok -and $stays.Text -match 'Player 1: still open' -and $stays.Text -match 'Player 2: closed') 'report' "one stays: $($stays.Text)"

    Check (-not (Test-Path -LiteralPath $Work)) 'persists' '-Stop and -Status create nothing'
}

# ---- Profiles on disk and hidden shells that stand in for the games.

$files = @('main\settings.toml', 'main\online_identity.ini', 'program.exe', 'old.exe', 'standin.ps1', 'foreign\keep.txt',
    # Only a script with the link defect writes these.
    'foreign\settings.toml', 'linked\player2\user_data\settings.toml', 'instances é\player1\user_data\save.bin') +
    @(foreach ($number in 1, 2) {
            foreach ($name in 'settings.toml', 'online_identity.ini', 'online_instance.lock', 'instance.ini') { "instances é\player$number\user_data\$name" }
        }) + @('ready-1', 'ready-2', 'ready-3')
$folders = @(foreach ($number in 1, 2) { "instances é\player$number\user_data"; "instances é\player$number\logs"; "instances é\player$number" }) +
    @('instances é', 'main', 'linked\player1\user_data', 'linked\player1\logs', 'linked\player1', 'linked\player2\user_data',
        'linked\player2\logs', 'linked\player2', 'linked', 'foreign')

function Test-Profiles {
    New-Item -ItemType Directory $Work, $main | Out-Null
    Set-Content (Join-Path $main 'settings.toml') @('resolution_scale = 2', 'ssf2t_online_name = "Main"', 'ssf2t_online_enabled = true',
        'ssf2t_online_connection_test = "udp 7001,7002"', 'ssf2t_launcher_x = 5', 'fullscreen = true', '[video]', 'vsync = true')
    Set-Content (Join-Path $main 'online_identity.ini') 'token=secret'
    [IO.File]::WriteAllText($program, 'ssf2t-online-instance/1')
    $mainBefore = (Get-ChildItem -LiteralPath $main | ForEach-Object { "$($_.Name):$((Get-FileHash -LiteralPath $_.FullName).Hash)" }) -join ' '

    # In place of the real start: what each game would be given.
    $global:started = @()
    $global:refuseStart = ''
    function global:Start-Process {
        param($FilePath, $ArgumentList, $WorkingDirectory)
        if ($env:SSF2T_LOCAL_PLAYER -eq $global:refuseStart) { throw 'the program did not start' }
        $global:started += [pscustomobject]@{ Args = $ArgumentList -join ' '; Lobby = $env:SSF2T_LOBBY; Player = $env:SSF2T_LOCAL_PLAYER
            Input = $env:SSF2T_LOCAL_INPUT; Mute = "$env:SSF2T_LOCAL_MUTE"; Logs = $env:SSF2T_LOCAL_LOGS }
    }

    $env:SSF2T_LOBBY = 'ws://127.0.0.1:1/'
    $first = Invoke-Tool @{}
    $started = $global:started
    Check ($first.Ok -and $started.Count -eq 2) 'two' $first.Text
    Check ($started.Count -eq 2 -and -not $started[0].Lobby -and -not $started[1].Lobby -and $env:SSF2T_LOBBY -eq 'ws://127.0.0.1:1/') 'official' 'no other service reaches a game, the caller keeps its own'
    Check ($started.Count -eq 2 -and $started[0].Args.Contains("--user_data_root=`"$user1`"") -and $started[1].Args.Contains("--user_data_root=`"$user2`"")) 'separate' 'one profile each'
    Check ($started.Count -eq 2 -and $started[0].Player -eq '1' -and $started[1].Player -eq '2' -and $started[0].Logs -ne $started[1].Logs) 'separate' 'player and logs'
    Check ($started.Count -eq 2 -and $started[0].Input -eq 'pad1' -and $started[1].Input -eq 'pad2') 'controllers' 'by default'
    Check ($started.Count -eq 2 -and $started[0].Mute -eq '' -and $started[1].Mute -eq '1') 'audio' 'player 1 by default'
    Check (-not (Test-Path (Join-Path $user1 'online_identity.ini')) -and -not (Test-Path (Join-Path $user2 'online_identity.ini'))) 'identity' 'none is copied or made'
    $settings = @(Get-Content -LiteralPath (Join-Path $user2 'settings.toml') -ErrorAction SilentlyContinue)
    Check ($settings -contains 'ssf2t_online_name = "Player-2"' -and $settings -contains 'resolution_scale = 2' -and $settings -contains 'fullscreen = false') 'settings' 'named, windowed, display copied'
    Check (-not ($settings -match 'online_enabled|connection_test|launcher_x|Main|fullscreen = true')) 'settings' 'nothing online is copied'
    Check ([Array]::IndexOf($settings, 'fullscreen = false') -lt [Array]::IndexOf($settings, '[video]')) 'settings' 'keys before a table'

    Add-Content -LiteralPath (Join-Path $user1 'settings.toml') 'ssf2t_online_enabled = true'
    Set-Content -LiteralPath (Join-Path $user1 'online_identity.ini') 'token=kept'
    $global:started = @()
    $again = Invoke-Tool @{ Controller1 = 'keyboard'; Controller2 = 'pad1'; Audio = 'Both' }
    $started = $global:started
    Check ((Get-Content -LiteralPath (Join-Path $user1 'settings.toml')) -contains 'ssf2t_online_enabled = true' -and (Get-Content -LiteralPath (Join-Path $user1 'online_identity.ini')) -eq 'token=kept') 'persists' $again.Text
    Check ($started.Count -eq 2 -and $started[0].Input -eq 'keyboard' -and $started[1].Input -eq 'pad1') 'controllers' 'keyboard and controller'
    Check ($started.Count -eq 2 -and $started[0].Mute -eq '' -and $started[1].Mute -eq '') 'audio' 'both'
    $global:started = @()
    [void](Invoke-Tool @{ Audio = 'Muted'; Player = 2 })
    Check ($global:started.Count -eq 1 -and $global:started[0].Player -eq '2' -and $global:started[0].Mute -eq '1') 'audio' 'one player, muted'

    $global:started = @()
    $same = Invoke-Tool @{ Controller1 = 'pad1'; Controller2 = 'pad1' }
    Check (-not $same.Ok -and $global:started.Count -eq 0) 'controllers' 'one controller for two is refused'

    $global:started = @()
    $global:refuseStart = '2'
    $broken = Invoke-Tool @{}
    $global:refuseStart = ''
    Check (-not $broken.Ok -and $global:started.Count -eq 1 -and $global:started[0].Player -eq '1') 'start' "the second does not start: $($broken.Text)"
    Check ($env:SSF2T_LOBBY -eq 'ws://127.0.0.1:1/' -and -not $env:SSF2T_LOCAL_PLAYER) 'start' 'the variables are put back'

    $lock = [IO.File]::Open((Join-Path $user1 'online_instance.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
    try {
        $global:started = @()
        [void](Invoke-Tool @{})
        Check ($global:started.Count -eq 1 -and $global:started[0].Player -eq '2') 'held' 'a profile in use is left alone'
    } finally { $lock.Dispose() }

    $old = Join-Path $Work 'old.exe'
    [IO.File]::WriteAllText($old, 'a build without test instances')
    Check (-not (Invoke-Tool @{ Executable = $old }).Ok) 'old build' 'is refused'
    Check (-not (Invoke-Tool @{ CopyFrom = $user1; DryRun = $true }).Ok) 'main' 'the main user folder is not a test profile'

    $foreign = Join-Path $Work 'foreign'
    New-Item -ItemType Directory $foreign, (Join-Path $Work 'linked'), (Join-Path $Work 'linked\player1') | Out-Null
    Set-Content (Join-Path $foreign 'keep.txt') 'someone else'
    New-Item -ItemType Junction -Path (Join-Path $Work 'linked\player1\user_data') -Target $foreign | Out-Null
    Check (-not (Invoke-Tool @{ InstanceRoot = (Join-Path $Work 'linked'); DryRun = $true }).Ok) 'linked' 'a linked profile is refused'
    Check ((Get-ChildItem -LiteralPath $foreign).Count -eq 1) 'linked' 'nothing was written through the link'
    if (-not $Defect) {
        $mainAfter = (Get-ChildItem -LiteralPath $main | ForEach-Object { "$($_.Name):$((Get-FileHash -LiteralPath $_.FullName).Hash)" }) -join ' '
        Check ($mainAfter -eq $mainBefore) 'main' 'nothing was written there'
    }
    Remove-Item function:global:Start-Process
}

# Real listing, identification and waiting; the request to close is a signal the stand-in ends on. Nothing is forced:
# a stand-in that is never signaled ends by itself.
function Test-StandIns {
    $shell = (Get-Process -Id $PID).Path
    $standIn = Join-Path $Work 'standin.ps1'
    Set-Content -LiteralPath $standIn @'
param([string]$Signal, [string]$Lock, [string]$Ready)
$held = if ($Lock) { [IO.File]::Open($Lock, 'OpenOrCreate', 'ReadWrite', 'None') }
$socket = [Net.Sockets.UdpClient]::new([Net.IPEndPoint]::new([Net.IPAddress]::Loopback, 0))
Set-Content -LiteralPath $Ready $socket.Client.LocalEndPoint.Port
$asked = [Threading.EventWaitHandle]::new($false, 'ManualReset', $Signal).WaitOne(30000)
$socket.Dispose()
if ($held) { $held.Dispose() }
exit $(if ($asked) { 0 } else { 3 })
'@
    $run = [guid]::NewGuid().ToString('N')
    $standIns = @(foreach ($number in 1, 2, 3) {
            $user = if ($number -eq 3) { Join-Path $Work 'no build\user_data' } else { Join-Path $root "player$number\user_data" }
            $lock = @(if ($number -ne 3) { '-Lock', "`"$(Join-Path $user 'online_instance.lock')`"" })
            $signal = [Threading.EventWaitHandle]::new($false, 'ManualReset', "Local\ssf2t-$run-$number")
            $ready = Join-Path $Work "ready-$number"
            $process = Microsoft.PowerShell.Management\Start-Process -FilePath $shell -WindowStyle Hidden -PassThru -ArgumentList `
            (@('-NoProfile', '-File', "`"$standIn`"", '-Signal', "Local\ssf2t-$run-$number") + $lock + @('-Ready', "`"$ready`"", "--user_data_root=`"$user`""))
            $null = $process.Handle
            [pscustomobject]@{ Process = $process; Signal = $signal; Ready = $ready }
        })
    try {
        $limit = [datetime]::Now.AddSeconds(20)
        while (@($standIns | Where-Object { -not [int](Get-Content -LiteralPath $_.Ready -ErrorAction SilentlyContinue) }).Count -and [datetime]::Now -lt $limit) { Start-Sleep -Milliseconds 100 }
        $ports = @($standIns | ForEach-Object { [int](Get-Content -LiteralPath $_.Ready -ErrorAction SilentlyContinue) })

        $save = Join-Path $user1 'save.bin'
        [IO.File]::WriteAllText($save, 'progress')
        $signals = @{}
        foreach ($one in $standIns) { $signals[$one.Process.Id] = $one.Signal }
        $forced = [Collections.Generic.List[int]]::new()
        $operations = @{
            Close = { param($Target) if ($signals.ContainsKey($Target.Id)) { [void]$signals[$Target.Id].Set() } }.GetNewClosure()
            Force = { param($Target) $forced.Add($Target.Id) }.GetNewClosure()
        }
        $status = Invoke-Tool @{ Executable = $shell; Status = $true; Processes = $operations }
        Check ($status.Text -match "Player 1: running \(process $($standIns[0].Process.Id)\)" -and $status.Text -match "Player 2: running \(process $($standIns[1].Process.Id)\)") 'others' "real processes: $($status.Text)"

        $stop = Invoke-Tool @{ Executable = $shell; Stop = $true; Processes = $operations }
        Check ($stop.Ok -and $stop.Text -match 'Player 1: closed' -and $stop.Text -match 'Player 2: closed') 'closed' "real processes: $($stop.Text)"
        Check ($standIns[0].Process.WaitForExit(5000) -and $standIns[1].Process.WaitForExit(5000) -and $standIns[0].Process.ExitCode -eq 0 -and $standIns[1].Process.ExitCode -eq 0) 'closed' 'both ended on the request'
        Check (-not $standIns[2].Process.HasExited) 'others' 'the other process goes on'
        Check ($forced.Count -eq 0) 'forced' 'nothing was forced'
        foreach ($number in 1, 2) {
            $free = try { [IO.File]::Open((Join-Path $root "player$number\user_data\online_instance.lock"), 'Open', 'ReadWrite', 'None').Dispose(); $true } catch { $false }
            $port = try { [Net.Sockets.UdpClient]::new([Net.IPEndPoint]::new([Net.IPAddress]::Loopback, $ports[$number - 1])).Dispose(); $true } catch { $false }
            Check ($free -and $port -and $ports[$number - 1]) 'released' "player $number profile and port"
        }
        Check ((Get-Content -LiteralPath (Join-Path $user1 'online_identity.ini')) -eq 'token=kept') 'persists' 'closing keeps the profile'
        Check ([IO.File]::ReadAllText($save) -eq 'progress') 'persists' 'closing keeps the save'
    } finally {
        foreach ($one in $standIns) {
            [void]$one.Signal.Set()
            [void]$one.Process.WaitForExit(40000)
            $one.Signal.Dispose()
        }
    }
}

. ([scriptblock]::Create($cleanupText))
$lobbyBefore = $env:SSF2T_LOBBY
try {
    Test-StopInMemory
    if ($Defect -notin $InMemory) {
        try {
            Test-Profiles
            if (-not $Defect) { Test-StandIns }

            # What may be deleted, decided without deleting anything.
            foreach ($path in (Join-Path $PSScriptRoot '..\build\user_data\settings.toml'), (Join-Path ([IO.Path]::GetTempPath()) 'someone.txt'), "$Work-other\file", $Work) {
                Check (-not (Test-Owned $Work $path)) 'persistent' "not this run's: $path"
            }
            Check (-not (Test-Owned $Work (Join-Path $Work 'linked\player1\user_data\keep.txt'))) 'persistent' 'not through a link'
            Check (Test-Owned $Work (Join-Path $Work 'program.exe')) 'temporaries' "the run's own file"
        } finally {
            Remove-Owned $Work (@('linked\player1\user_data\keep.txt') + @($files | Where-Object { $_ -ne 'foreign\keep.txt' })) @()
            Check ([IO.File]::Exists((Join-Path $Work 'foreign\keep.txt'))) 'persistent' 'the linked folder keeps its file'
            Remove-Owned $Work $files $folders
            Check (-not (Test-Path -LiteralPath $Work)) 'temporaries' "left in $Work"
            # After a counterproof of the cleanup, the unchanged one still removes what the run made.
            if (Test-Path -LiteralPath $Work) {
                . ([scriptblock]::Create($Cleanup))
                Remove-Owned $Work $files $folders
            }
        }
    }
} finally {
    $env:SSF2T_LOBBY = $lobbyBefore
    Remove-Item function:global:Start-Process -ErrorAction SilentlyContinue
}

Write-Host "online instances script: $checks checks, $($failed.Count) failed"
if ($Defect) {
    if ($failed.ContainsKey($expected)) { exit 0 }
    Write-Host "the defect $Defect was not caught"
    exit 1
}
if ($failed.Count) { exit 1 }
