<#
.SYNOPSIS
  Opens two copies of the game on this PC to test online play between them. Each has its own profile (settings, online
  identity, friend code, saves, logs), controller, UDP port and window; both use the official online service.
.DESCRIPTION
  Player N uses build\online-instances\playerN. The first start copies the display settings of the main user folder and
  names the player Player-N; the online identity is never copied, so the game makes one per profile and keeps it.
  Friends, rooms and invites are made in the game's own screens. docs\online-instances.md explains it.
.EXAMPLE
  tools\online-instances.ps1
.EXAMPLE
  tools\online-instances.ps1 -Controller1 keyboard -Controller2 pad1
.EXAMPLE
  tools\online-instances.ps1 -Status
  tools\online-instances.ps1 -Stop
#>
[CmdletBinding()]
param(
    [ValidateSet(2)][int]$Players = 2,
    [ValidateSet(0, 1, 2)][int]$Player = 0,
    [ValidateSet('keyboard', 'pad1', 'pad2', 'pad3', 'pad4')][string]$Controller1 = 'pad1',
    [ValidateSet('keyboard', 'pad1', 'pad2', 'pad3', 'pad4')][string]$Controller2 = 'pad2',
    [ValidateSet('Player1', 'Player2', 'Both', 'Muted')][string]$Audio = 'Player1',
    [switch]$Status,
    [switch]$Stop,
    [switch]$DryRun,
    [string]$Executable = '',
    [string]$GameData = '',
    [string]$InstanceRoot = '',
    [string]$CopyFrom = '',
    # Replaces some of the process operations below; for tests.
    [hashtable]$Processes = $null
)
$ErrorActionPreference = 'Stop'

$Root = if ($PSScriptRoot) { Split-Path $PSScriptRoot -Parent } else { (Get-Location).Path }
$BuildDir = Join-Path $Root 'build'
function Get-Full([string]$Path) { $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Path).TrimEnd('\', '/') }
$Executable = Get-Full $(if ($Executable) { $Executable } else { Join-Path $BuildDir 'ssf2t_hd_remix.exe' })
$GameData = Get-Full $(if ($GameData) { $GameData } else { Join-Path $Root 'game\extracted' })
$CopyFrom = Get-Full $(if ($CopyFrom) { $CopyFrom } else { Join-Path $BuildDir 'user_data' })
$InstanceRoot = Get-Full $(if ($InstanceRoot) { $InstanceRoot } else { Join-Path $BuildDir 'online-instances' })

# In src\local_session.h too: a program without it gives no player its own controller, window or name.
$Marker = 'ssf2t-online-instance/1'
# Window placement, the online choice, the cheats and the logging choice stay with the main folder.
$OwnKeys = '^\s*(ssf2t|hcu)_(launcher_(x|y|width|height|maximized|fullscreen)|online_(enabled|name|ping_display|connection_test)|infinite_time|enable_akuma|enable_ultra_fighters)\s*=|^\s*detailed_logging\s*='

function Get-Profile([int]$Number) {
    $folder = Join-Path $InstanceRoot "player$Number"
    [pscustomobject]@{ Number = $Number; Folder = $folder; User = Join-Path $folder 'user_data'; Logs = Join-Path $folder 'logs' }
}

function Test-Inside([string]$Path, [string]$Folder) {
    "$Path\".StartsWith("$Folder\", [StringComparison]::OrdinalIgnoreCase)
}

# A link or the main user folder would give two players one profile, or a player the profile of normal play.
function Assert-OwnFolders($Profile) {
    foreach ($path in $InstanceRoot, $Profile.Folder, $Profile.User, $Profile.Logs) {
        $item = Get-Item -LiteralPath $path -Force -ErrorAction SilentlyContinue
        if ($item -and ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "$path is a link to another folder. Remove the link; nothing was changed."
        }
    }
    if ((Test-Inside $Profile.User $CopyFrom) -or (Test-Inside $CopyFrom $Profile.User)) {
        throw "Player $($Profile.Number) would use the main user folder $CopyFrom. Choose another -InstanceRoot."
    }
}

# The game holds this file while it uses the profile.
function Test-Held($Profile) {
    $lock = Join-Path $Profile.User 'online_instance.lock'
    if (-not (Test-Path -LiteralPath $lock)) { return $false }
    try { [IO.File]::Open($lock, 'Open', 'ReadWrite', 'None').Dispose(); $false } catch [IO.IOException] { $true }
}

# The process a record names, while it is still the same one: an id is given to another program after it ends.
function Get-Open($Target) {
    try {
        $process = Get-Process -Id $Target.Id -ErrorAction Stop
        if ([Math]::Abs(($process.StartTime - $Target.Started).TotalMilliseconds) -lt 1000) { $process }
    } catch { $null }
}

$operations = @{
    List  = {
        param($Name)
        Get-CimInstance Win32_Process -Filter "Name = '$($Name -replace "'", "''")'" | ForEach-Object {
            [pscustomobject]@{ Id = [int]$_.ProcessId; Path = $_.ExecutablePath; CommandLine = $_.CommandLine; Started = $_.CreationDate }
        }
    }
    Close = { param($Target) $process = Get-Open $Target; if ($process) { [void]$process.CloseMainWindow() } }
    Wait  = { param($Target, $Milliseconds) $process = Get-Open $Target; -not $process -or $process.WaitForExit($Milliseconds) }
    Force = { param($Target) $process = Get-Open $Target; if ($process) { $process.Kill(); [void]$process.WaitForExit(5000) } }
}
if ($Processes) {
    foreach ($key in $Processes.Keys) {
        if (-not $operations.ContainsKey($key)) { throw "There is no process operation $key." }
        $operations[$key] = $Processes[$key]
    }
}

# This program on this profile. A process whose path, command line or start time cannot be read is nobody's.
function Get-PlayerProcess($Profile) {
    $argument = '(?i)(^|[\s"])--user_data_root="?' + [regex]::Escape($Profile.User) + '("|\s|$)'
    @(& $operations.List (Split-Path $Executable -Leaf) |
            Where-Object { $_.Id -and $_.Started -and $_.Path -eq $Executable -and $_.CommandLine -match $argument })
}

function Test-Same($Profile, $Target) {
    @(Get-PlayerProcess $Profile | Where-Object { $_.Id -eq $Target.Id -and $_.Started -eq $Target.Started }).Count -gt 0
}

function Initialize-Profile($Profile) {
    New-Item -ItemType Directory -Force $Profile.User, $Profile.Logs | Out-Null
    $settings = Join-Path $Profile.User 'settings.toml'
    $name = "ssf2t_online_name = `"Player-$($Profile.Number)`""
    if (-not (Test-Path -LiteralPath $settings)) {
        $source = Join-Path $CopyFrom 'settings.toml'
        $lines = @("# Player $($Profile.Number) of tools\online-instances.")
        if (Test-Path -LiteralPath $source) { $lines = @(Get-Content -LiteralPath $source | Where-Object { $_ -notmatch $OwnKeys }) }
        $lines = @($lines | Where-Object { $_ -notmatch '^\s*fullscreen\s*=' })
        # Top-level keys go first: a table header ends them.
        Set-Content -LiteralPath $settings -Value (@($name, 'fullscreen = false') + $lines) -Encoding utf8
    } elseif (-not (Select-String -LiteralPath $settings -Pattern '^\s*ssf2t_online_name\s*=' -Quiet)) {
        Set-Content -LiteralPath $settings -Value (@($name) + @(Get-Content -LiteralPath $settings)) -Encoding utf8
    }
}

# Asked to close first and ended only if it stays, each time only while it is still the process that was found.
# Returns whether the player is closed.
function Stop-Player($Profile) {
    $found = Get-PlayerProcess $Profile
    foreach ($target in $found) {
        try {
            if (-not (Test-Same $Profile $target)) { continue }
            & $operations.Close $target | Out-Null
            if (-not (& $operations.Wait $target 8000) -and (Test-Same $Profile $target)) { & $operations.Force $target | Out-Null }
        } catch {
            Write-Host "Player $($Profile.Number): process $($target.Id) could not be closed: $($_.Exception.Message)"
        }
    }
    $left = @($found | Where-Object { Test-Same $Profile $_ })
    $state = if ($left) { "still open (process $(@($left.Id) -join ', '))" } elseif ($found) { 'closed' } else { 'not running' }
    Write-Host "Player $($Profile.Number): $state"
    -not $left
}

$wanted = if ($Player) { @($Player) } else { @(1..$Players) }
$profiles = @($wanted | ForEach-Object { Get-Profile $_ })

if ($Status) {
    foreach ($one in $profiles) {
        $running = Get-PlayerProcess $one
        $state = if ($running) { "running (process $(@($running.Id) -join ', '))" } else { 'not running' }
        Write-Host "Player $($one.Number): $state"
        Write-Host "  profile: $($one.User)"
        Write-Host "  logs:    $($one.Logs)"
    }
    return
}
if ($Stop) {
    $open = @(foreach ($one in $profiles) { if (-not (Stop-Player $one)) { $one.Number } })
    if ($open) { throw "Still open: player $($open -join ', ')." }
    return
}

if (-not $Player -and $Controller1 -eq $Controller2) { throw "Both players have $Controller1. Give each its own controller." }
foreach ($one in $profiles) { Assert-OwnFolders $one }
if (-not $DryRun) {
    if (-not (Test-Path -LiteralPath $Executable)) { throw "Not built yet: $Executable" }
    if (-not [Text.Encoding]::GetEncoding(28591).GetString([IO.File]::ReadAllBytes($Executable)).Contains($Marker)) {
        throw "$Executable was built before the test instances. Build the game again."
    }
}

$controllers = @{ 1 = $Controller1; 2 = $Controller2 }
# SSF2T_LOBBY is cleared: the test instances use the official service.
$variables = 'SSF2T_LOCAL_PLAYER', 'SSF2T_LOCAL_INPUT', 'SSF2T_LOCAL_MUTE', 'SSF2T_LOCAL_LOGS', 'SSF2T_LOBBY'
$before = @{}
foreach ($variable in $variables) { $before[$variable] = [Environment]::GetEnvironmentVariable($variable) }
try {
    foreach ($one in $profiles) {
        $number = $one.Number
        if ((Get-PlayerProcess $one) -or (Test-Held $one)) {
            Write-Host "Player $number is already open; it is left as it is."
            continue
        }
        Initialize-Profile $one
        $muted = $Audio -ne 'Both' -and $Audio -ne "Player$number"
        $environment = [ordered]@{
            SSF2T_LOCAL_PLAYER = "$number"
            SSF2T_LOCAL_INPUT  = $controllers[$number]
            SSF2T_LOCAL_MUTE   = if ($muted) { '1' } else { $null }
            SSF2T_LOCAL_LOGS   = $one.Logs
            SSF2T_LOBBY        = $null
        }
        foreach ($variable in $environment.Keys) { [Environment]::SetEnvironmentVariable($variable, $environment[$variable]) }
        $arguments = @("--game_data_root=`"$GameData`"", "--user_data_root=`"$($one.User)`"")

        Write-Host "Player $number"
        Write-Host "  profile:    $($one.User)"
        Write-Host "  logs:       $($one.Logs)"
        Write-Host "  controller: $($controllers[$number])"
        Write-Host "  sound:      $(if ($muted) { 'off' } else { 'on' })"
        Write-Host "  service:    official"
        if ($DryRun) {
            Write-Host "  would run:  `"$Executable`" $($arguments -join ' ')"
        } else {
            Start-Process -FilePath $Executable -ArgumentList $arguments -WorkingDirectory (Split-Path -Parent $Executable)
        }
    }
} finally {
    foreach ($variable in $variables) { [Environment]::SetEnvironmentVariable($variable, $before[$variable]) }
}
