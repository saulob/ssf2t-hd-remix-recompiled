<#
.SYNOPSIS
  The headless parity gate for Windows and Linux: every check that needs no window, audio, controller, game run or
  Internet peer, for both game images (0.0.1.3 base013, Title Update 0.0.2.3 tu023) and both platforms, then one parity
  summary. This is the only command needed for deterministic parity.

.DESCRIPTION
  The Windows suites run here. The Linux suites run inside WSL by tools/test.sh (UbuntuBuild: Ubuntu 20.04, glibc 2.31): this script
  finds the distro, hands it this checkout (the real game images are read in place), and folds its results into the
  summary. That stage compiles the real production sources, builds and runs the C++ suites, the Worker and a local
  lobby (also behind TLS), stages and scans a fixture AppDir, runs a fixture AppImage in extract-and-run mode, and
  inspects the glibc versions, RUNPATH and dependencies of the Linux binaries. The wire vectors each platform
  produces are checked by the other platform and by the Worker.

  The terminal shows one progress area and, at the end, one short summary with the failures grouped by what they have in
  common. Everything else goes to a new folder build\logs\validation\run_NNN: validation.log, summary.txt, summary.json,
  failures.txt (each group with its evidence) and suites\<step>.log; latest\ holds the newest reports. Redirected output
  is plain text: the stages, a line a minute and the same summary.

  Every check runs even after one fails. Step results are PASS, FAIL, CRASH, TIMEOUT, BLOCKED, NOT RUN or SKIPPED.
  Exit 0: everything passed. Exit 1: something required failed, crashed, timed out, was blocked or could not run, or
  the run was interrupted or out of time (Ctrl+C included; Windows PowerShell 5.1 cannot run this script and
  "powershell.exe -File" also exits 1). Exit 2: nothing failed, but steps were left out on purpose (-Filter, -Platform, -SkipRuntime,
  -SkipLinux), so the run is partial and is not the parity gate.

  The C++ suites are built into the configured build folder against the patched runtime in tools\rexglue, so run
  tools\build.ps1 once first. The online integration suite talks to a local lobby on 127.0.0.1 that this script starts
  and stops. The updater suites run the real install transaction and trg-updater.exe against a marker program (the
  release CLANG64 helper is built here when it is missing or stale); nothing starts the game or the launcher.

.PARAMETER Issue
  Run only the tests that prove the fix of these issues (tools\issues.json), with what they need. Several numbers run the
  shared tests and builds once. It is a complete validation of that scope: exit 0 when all of it passed. -Platform
  narrows the scope; -Filter, -SkipRuntime and -SkipLinux leave part of it out, which makes the run incomplete (exit 2).

.PARAMETER ListIssues
  Show the registered issues and how many tests each has, then exit. Nothing is built or run.

.PARAMETER Filter
  Run only the steps whose id or name matches: substrings, or wildcards when the pattern has * or ?. What a selected
  step needs (the build, the Linux work tree) runs too.

.PARAMETER List
  Show the step ids and names, then exit. Nothing is run and no log folder is made.

.PARAMETER Resume
  Run only what has no valid result yet: steps that failed, never ran or were stopped, and steps whose program, libraries,
  sources, scripts, game files, arguments or machine changed since they passed. A result that still holds is shown as
  REUSED with the run it comes from. Without it every selected step runs.

.PARAMETER MaxMinutes
  Time limit of the whole run, Windows and Linux together (default 60; 0 for none). A step that would not end in time does
  not start, and what still runs at the limit is stopped. Such a run is INCOMPLETE (exit 1); -Resume continues it.

.PARAMETER Jobs
  How many steps run at once (default: a quarter of the processors, up to 8, as far as the free memory allows). Steps that
  share files, timing or the machine always run alone. When given, it also limits the compile jobs of the Windows build
  (ub-run already limits the Linux ones to 4).

.PARAMETER Timeout
  Seconds any one test step may take, instead of the defaults (600 for a suite, 900 for Node and script checks).

.PARAMETER ShowFailures
  After the summary, list every failed step with its diagnosis and log.

.PARAMETER FailFast
  Stop at the first step that fails, crashes or times out. What did not run is reported as NOT RUN.

.PARAMETER Verbose
  Print the output of every step as it arrives, instead of the progress area.

.EXAMPLE
  .\tools\test.ps1
  .\tools\test.ps1 -List
  .\tools\test.ps1 -Issue 2                # the check after fixing an issue
  .\tools\test.ps1 -Issue 19,26 -Platform Windows
  .\tools\test.ps1 -ListIssues
  .\tools\test.ps1 -Filter netplay
  .\tools\test.ps1 -Platform Windows -Filter 'localization*' -Verbose
  .\tools\test.ps1 -Filter issue-23 -FailFast -ShowFailures
  .\tools\test.ps1 -Resume          # continue: only what has no valid result yet
  .\tools\test.ps1 -SkipLinux       # Windows checks only (partial)
  .\tools\test.ps1 -SkipRuntime     # no Windows C++ build or suites (partial)
  $env:SSF2T_WSL_DISTRO = 'OtherBuild'; .\tools\test.ps1    # another WSL distro; the default is UbuntuBuild
#>
#requires -Version 7.0
[CmdletBinding()]
param(
    [ValidateSet('RelWithDebInfo', 'Release')]
    [string]$Config = 'RelWithDebInfo',
    [string]$BuildDir,  # relative to the repository root; default: build
    [switch]$SkipRuntime,
    [switch]$SkipLinux,
    [ValidateSet('All', 'Windows', 'Linux')]
    [string]$Platform = 'All',
    [string[]]$Filter,
    [string[]]$Issue,
    [switch]$ListIssues,
    [switch]$List,
    [ValidateRange(1, 16)]
    [int]$Jobs,
    [switch]$Resume,
    [ValidateRange(0, 1440)]
    [int]$MaxMinutes = 60,
    [ValidateRange(1, 86400)]
    [int]$Timeout,
    [switch]$ShowFailures,
    [switch]$FailFast
)
$ErrorActionPreference = 'Stop'
$ShowVerbose = $VerbosePreference -eq 'Continue'
$VerbosePreference = 'SilentlyContinue'

$Root = Split-Path $PSScriptRoot -Parent
. (Join-Path $PSScriptRoot 'rexruntime-patch.ps1')
. (Join-Path $PSScriptRoot '_validation.ps1')
# Every way out of this script removes the handler: an interactive session must get its Ctrl+C back.
trap { Stop-ValidationInterrupt; break }
Start-ValidationInterrupt
$CommandLine = (@('.\tools\test.ps1') + @($PSBoundParameters.GetEnumerator() | ForEach-Object {
            if ($_.Value -is [Management.Automation.SwitchParameter]) { "-$($_.Key)" } else { "-$($_.Key) $($_.Value -join ',')" } })) -join ' '
$ResumeCommand = if ($Resume) { $CommandLine } else { "$CommandLine -Resume" }
$BuildDir = if (-not $BuildDir) { Join-Path $Root 'build' } elseif ([IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $Root $BuildDir }
$Filter = @($Filter | ForEach-Object { "$_" -split ',' } | Where-Object { $_ })
$Registry = Read-IssueRegistry (Join-Path $PSScriptRoot 'issues.json')
$FilterAliases = $Registry.Filters
$IssueNumbers = @()
$IssueError = ''
if ($PSBoundParameters.ContainsKey('Issue')) {
    try { $IssueNumbers = @(ConvertTo-IssueNumbers $Issue) } catch { $IssueError = "$_" }
    $unknown = @($IssueNumbers | Where-Object { -not $Registry.Issues["$_"] })
    if (-not $IssueError -and $unknown.Count) { $IssueError = "No test is registered for issue #$($unknown -join ', #')" }
    if (-not $IssueError -and -not $IssueNumbers.Count) { $IssueError = '-Issue needs an issue number' }
    if ($IssueError) {
        Write-Host "$IssueError (use -ListIssues to see the registered issues)." -ForegroundColor Red
        Stop-ValidationInterrupt
        exit 1
    }
}
$CpuMatrix = $Filter -contains 'issue-17-matrix'
$AkumaMatrix = $Filter -contains 'issue-13-matrix'
$LogBenchmark = $Filter -contains 'runner-log-benchmark'
$Filter = @($Filter | ForEach-Object { if ($FilterAliases.ContainsKey($_)) { $FilterAliases[$_] } else { $_ } })
$JobsGiven = $PSBoundParameters.ContainsKey('Jobs')
$JobCount = if ($JobsGiven) { $Jobs } else { Get-ValidationJobs ([Environment]::ProcessorCount) ([Ssf2tMemory]::FreeGigabytes()) }
$IncludeWindows = $Platform -ne 'Linux'
$IncludeLinux = $Platform -ne 'Windows' -and -not $SkipLinux
$Lobby = Join-Path $Root 'server\ssf2t-lobby'
$Pwsh = (Get-Process -Id $PID).Path
$Python = "$((Get-Command python -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1).Source)"
$Node = "$((Get-Command node -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1).Source)"

# The summary areas, in order. A check counts for every area it names.
$Areas = @(
    'Base013', 'TU023', 'Base013/TU023 pairs', 'Hooks and patches', 'Windows platform paths', 'Linux platform paths',
    'Online protocol', 'Direct / Relay', 'Player Match', 'Rollback', 'Frame Zero', 'Multiple fights / matches',
    'Launcher controls', 'Local multiplayer', 'Overlays / hotkeys', 'Settings', 'Display / Graphics', 'Achievements',
    'Saves / user data', 'Updates', 'Packaging structure', 'Core runtime', 'Global feature parity',
    'Windows/Base013 feature set', 'Windows/TU023 feature set', 'Localization pt-BR', 'Online parity', 'Fight telemetry', 'Worker',
    'Dashboard', 'Recent matches', 'Abuse protection', 'Character analytics', 'Matchup analytics', 'Validation runner'
)
$AreaLabels = @{
    'Base013' = 'Windows Base013 structural parity'
    'TU023' = 'Windows TU023 structural parity'
    'Linux platform paths' = 'Linux platform paths (static, Windows run)'
}
$TargetAreas = [ordered]@{
    'windows/base013' = 'Windows/Base013 feature set'
    'windows/tu023' = 'Windows/TU023 feature set'
}
$CrossArea = 'Windows/Linux wire compatibility'

$Suites = @(
    # Game images and hooks
    @('guest parity: counterparts in source', 'guest_parity source', 'Base013', 'TU023', 'Base013/TU023 pairs', 'Hooks and patches'),
    @('guest parity: address pairs on the real images', 'guest_parity pairs', 'Base013/TU023 pairs', 'Hooks and patches'),
    @('guest parity: Base013 fingerprints on the real image', 'guest_parity base013', 'Base013', 'Hooks and patches'),
    @('guest parity: TU023 fingerprints on the real image', 'guest_parity tu023', 'TU023', 'Hooks and patches'),
    @('release-050-parity: every hook and guest address is the same code or data in both images', 'hook_equivalence --case=all', 'Base013', 'TU023', 'Base013/TU023 pairs', 'Hooks and patches'),
    @('release-050-parity counterproof: a hook without its Base013 side is caught', 'hook_equivalence --defect=missing_base', 'Base013', 'TU023', 'Base013/TU023 pairs', 'Hooks and patches'),
    @('release-050-parity counterproof: a hook without its TU023 side is caught', 'hook_equivalence --defect=missing_tu', 'Base013', 'TU023', 'Base013/TU023 pairs', 'Hooks and patches'),
    @('release-050-parity counterproof: an address that is wrong in one image is caught', 'hook_equivalence --defect=shifted_address', 'Base013', 'TU023', 'Base013/TU023 pairs', 'Hooks and patches'),
    @('release-050-parity counterproof: a hook on another function is caught', 'hook_equivalence --defect=other_function', 'Base013', 'TU023', 'Base013/TU023 pairs', 'Hooks and patches'),
    @('release-050-parity counterproof: a hook on a function with the same code but another purpose is caught', 'hook_equivalence --defect=twin_function', 'Base013', 'TU023', 'Base013/TU023 pairs', 'Hooks and patches'),
    @('release-050-parity counterproof: a wrong return site is caught', 'hook_equivalence --defect=shifted_site', 'Base013', 'TU023', 'Base013/TU023 pairs', 'Hooks and patches'),
    @('release-050-parity counterproof: a wrong data address is caught', 'hook_equivalence --defect=shifted_data', 'Base013', 'TU023', 'Base013/TU023 pairs', 'Hooks and patches'),
    @('release-050-parity counterproof: the HUD name hook on its twin function is caught', 'hook_equivalence --defect=name_twin', 'Base013', 'TU023', 'Base013/TU023 pairs', 'Hooks and patches'),
    @('release-050-parity counterproof: the connection status hook on another network function is caught', 'hook_equivalence --defect=status_twin', 'Base013', 'TU023', 'Base013/TU023 pairs', 'Hooks and patches'),
    @('release-050-parity counterproof: a shifted connection status hook is caught', 'hook_equivalence --defect=status_shifted', 'Base013', 'TU023', 'Base013/TU023 pairs', 'Hooks and patches'),
    @('release-050-parity counterproof: a hook moved to the same wrong function in both images is caught', 'hook_equivalence --defect=role_moved_in_both', 'Base013', 'TU023', 'Base013/TU023 pairs', 'Hooks and patches'),
    @('global feature parity: source (every build and platform)', 'global_feature_parity static', 'Global feature parity', 'Base013', 'TU023', 'Hooks and patches', 'Windows platform paths', 'Linux platform paths'),
    @('global feature parity: real images', 'global_feature_parity images', 'Global feature parity', 'Base013', 'TU023', 'Hooks and patches'),
    @('guest build (both images in one program)', 'guest_build', 'Base013', 'TU023'),
    @('game files', 'game_files', 'Base013', 'TU023'),
    @('game files, base-only build', 'game_files_base_only', 'Base013'),
    @('menu text', 'menu_text', 'Hooks and patches', 'Player Match'),
    @('localization pt-BR: registration, tables, placeholders, encoding (source)', 'localization source', 'Localization pt-BR', 'Settings', 'Windows platform paths', 'Linux platform paths'),
    @('localization pt-BR: real game string tables and fonts', 'localization game', 'Localization pt-BR', 'Base013', 'TU023', 'Hooks and patches'),
    @('localization pt-BR: runtime literals of both guest images and their reachability', 'localization runtime', 'Localization pt-BR', 'Base013', 'TU023', 'Hooks and patches'),
    @('fight area', 'fight_area', 'Hooks and patches', 'Display / Graphics'),
    @('infinite time', 'infinite_time', 'Hooks and patches', 'Overlays / hotkeys', 'Settings'),
    # Platforms and wire formats
    @('wire bytes (tests/wire-vectors.txt)', 'wire_parity', 'Online protocol', 'Direct / Relay', 'Windows platform paths', 'Linux platform paths', 'Online parity'),
    @('platform parity', 'platform_parity', 'Windows platform paths', 'Linux platform paths', 'Packaging structure', 'Launcher controls'),
    @('user data', 'user_data', 'Saves / user data', 'Linux platform paths'),
    @('relaunch', 'relaunch', 'Windows platform paths', 'Linux platform paths'),
    # Online
    @('netplay packets', 'netplay_packet', 'Online protocol', 'Rollback'),
    @('netplay rollback', 'netplay_rollback', 'Rollback'),
    @('netplay session', 'netplay_session', 'Rollback', 'Frame Zero', 'Multiple fights / matches'),
    @('netplay guest', 'netplay_guest', 'Rollback', 'Frame Zero', 'Base013', 'TU023'),
    @('netplay input', 'netplay_input', 'Rollback', 'Local multiplayer'),
    @('netplay state', 'netplay_state', 'Rollback', 'Frame Zero'),
    @('netplay online game socket', 'netplay_online_game_socket', 'Direct / Relay'),
    @('netplay setting', 'netplay_setting', 'Settings'),
    @('online protocol', 'online_protocol', 'Online protocol'),
    @('online identity', 'online_identity', 'Online protocol', 'Saves / user data'),
    @('online service', 'online_service', 'Online protocol', 'Direct / Relay', 'Player Match', 'Multiple fights / matches', 'Online parity'),
    @('post-040-review counterproof: a match left as the link fell and never left again is caught', 'online_service_defect --defect=leave_not_resent', 'Online protocol', 'Player Match'),
    @('post-040-review counterproof: a room closed as the link fell and left open is caught', 'online_service_defect --defect=cancel_not_resent', 'Online protocol', 'Player Match'),
    @('post-040-review counterproof: a refused invite that still reserves the seat is caught', 'online_service_defect --defect=failed_invite_kept', 'Online protocol', 'Player Match'),
    @('release-050-parity counterproof: a refused sign-in that is tried again every second is caught', 'online_service_defect --defect=refused_sign_in_hammers', 'Online protocol', 'Player Match'),
    @('release-050-parity counterproof: a room whose answer was lost and that stays open is caught', 'online_service_defect --defect=unanswered_room_kept', 'Online protocol', 'Player Match'),
    @('release-050-parity counterproof: a room that stays open when Online is turned off is caught', 'online_service_defect --defect=unanswered_room_kept_when_off', 'Online protocol', 'Player Match'),
    @('release-050-parity: one WebSocket stream used by several threads (waiting reader, close, stuck send, lost and silent service)', 'websocket_threads', 'Online protocol', 'Direct / Relay'),
    @('release-050-parity counterproof: a stuck send that holds the reader and the close is caught', 'websocket_threads_defect --defect=stuck_send_holds_stream', 'Online protocol', 'Direct / Relay'),
    @('release-050-parity: the WebSocket on Windows: read, send, close and a lost service in every order (WinHTTP''s own rules)', 'websocket_winhttp', 'Online protocol', 'Direct / Relay'),
    @('release-050-parity counterproof: a stream that goes on after half a message is caught', 'websocket_winhttp_defect --defect=failed_send_goes_on', 'Online protocol', 'Direct / Relay'),
    @('release-050-parity counterproof: a close that waits for a silent service is caught', 'websocket_winhttp_defect --defect=stuck_goodbye_holds_close', 'Online protocol', 'Direct / Relay'),
    @('release-050-parity counterproof: a goodbye sent in the middle of a message is caught', 'websocket_winhttp_defect --defect=goodbye_during_send', 'Online protocol', 'Direct / Relay'),
    @('release-050-parity counterproof: two messages sent at once is caught', 'websocket_winhttp_defect --defect=sends_overlap', 'Online protocol', 'Direct / Relay'),
    @('release-050-parity counterproof: a connection left open after its stream is caught', 'websocket_winhttp_defect --defect=session_left_open', 'Online protocol', 'Direct / Relay'),
    @('release-050-parity: UPnP against a router that hangs up, refuses, stays silent or cuts its answer', 'upnp_socket', 'Online protocol', 'Direct / Relay'),
    @('release-050-parity counterproof: a UPnP answer cut off in its head is caught', 'upnp_socket_defect --defect=truncated_head', 'Online protocol', 'Direct / Relay'),
    @('release-050-parity counterproof: a UPnP description that is cut off is caught', 'upnp_socket_defect --defect=truncated_description', 'Online protocol', 'Direct / Relay'),
    @('post-040-review counterproof: an earlier online name left in a shared log is caught', 'log_scrubber_defect --defect=earlier_name_kept', 'Online protocol', 'Saves / user data'),
    @('release-050-parity counterproof: a user name read in the code page that stays in the report is caught', 'log_scrubber_defect --defect=system_name_in_code_page', 'Online protocol', 'Saves / user data'),
    @('fight telemetry (reporter, guest reads on both images, queue, wire)', 'fight_telemetry', 'Fight telemetry', 'Base013', 'TU023', 'Online protocol', 'Direct / Relay', 'Multiple fights / matches', 'Hooks and patches', 'Online parity'),
    @('secret characters (negotiation rule, select gating, rollback host state, validation)', 'secret_select', 'Online protocol', 'Rollback', 'Base013', 'TU023', 'Multiple fights / matches'),
    @('violent ken (identity, navigation, negotiation, moves, gameplay package)', 'violent_ken', 'Online protocol', 'Rollback', 'Base013', 'TU023', 'Multiple fights / matches'),
    @('local join select (defender keeps Ultra cell, guest join path on both images)', 'local_join_select', 'Local multiplayer', 'Base013', 'TU023'),
    @('evil ryu moves (recognizers, ground, render state)', 'evil_ryu_moves', 'Base013', 'TU023'),
    @('debug hotkeys removed (F1, F4-F8 dispatch gone, real inputs wired)', 'debug_hotkeys_removed', 'Base013', 'TU023'),
    @('console removed (Backtick bind, key reservation, logging kept)', 'console_removed', 'Overlays / hotkeys'),
    @('skip intro (setting, launcher row, gameflow patch, hooks of both builds)', 'skip_intro', 'Base013', 'TU023', 'Hooks and patches', 'Settings'),
    @('game license and online access (issues 19 and 26, both builds)', 'game_license', 'Base013', 'TU023', 'Player Match', 'Settings'),
    @('issues 19 and 26 mutation: removing the license fix is caught', 'game_license_fix_removed_mutant', 'Base013', 'TU023', 'Settings'),
    @('issues 19 and 26 mutation: unlocking the trial is caught', 'game_license_trial_unlocked_mutant', 'Base013', 'TU023', 'Settings'),
    @('issues 19 and 26 mutation: ignoring Online play off is caught', 'player_match_online_off_mutant', 'Base013', 'TU023', 'Player Match'),
    @('issues 19 and 26 mutation: ignoring the license record is caught', 'game_license_record_ignored_mutant', 'Base013', 'TU023', 'Settings'),
    @('issues 19 and 26 mutation: installing a trial package is caught', 'game_files_trial_package_mutant', 'Base013', 'TU023'),
    @('SSF2-3HBC4R: the purchase flows leave the game''s own menu files, and nothing else does', 'purchase_menus', 'Base013', 'TU023', 'Hooks and patches', 'Player Match'),
    @('SSF2-3HBC4R counterproof: purchase flows left in the menus are caught', 'purchase_menus_defect --defect=flows_left', 'Base013', 'TU023', 'Hooks and patches', 'Player Match'),
    @('SSF2-3HBC4R counterproof: a menu that is never shown is caught', 'purchase_menus_defect --defect=menu_not_shown', 'Base013', 'TU023', 'Hooks and patches', 'Player Match'),
    @('SSF2-3HBC4R counterproof: a menu file edited by half is caught', 'purchase_menus_defect --defect=half_edited', 'Base013', 'TU023', 'Hooks and patches', 'Player Match'),
    @('SSF2-3HBC4R counterproof: a Network Smoothing row that does nothing is caught', 'purchase_menus_defect --defect=smoothing_left', 'Base013', 'TU023', 'Hooks and patches', 'Player Match'),
    @('SSF2-3HBC4R counterproof: a menu file of another layout left as it was is caught', 'purchase_menus_defect --defect=offers_left', 'Base013', 'TU023', 'Hooks and patches', 'Player Match'),
    @('SSF2-3HBC4R counterproof: a menu file of another layout that traps the player is caught', 'purchase_menus_defect --defect=dead_end', 'Base013', 'TU023', 'Hooks and patches', 'Player Match'),
    @('SSF2-3HBC4R counterproof: a menu file that starts on an offer and runs is caught', 'purchase_menus_defect --defect=starts_on_an_offer', 'Base013', 'TU023', 'Hooks and patches', 'Player Match'),
    @('SSF2-3HBC4R counterproof: a menu file that loses its Exit Game and runs is caught', 'purchase_menus_defect --defect=exit_game_lost', 'Base013', 'TU023', 'Hooks and patches', 'Player Match'),
    @('SSF2-3HBC4R counterproof: an unlicensed install that starts is caught', 'game_license_defect --defect=refusal_ignored', 'Base013', 'TU023', 'Settings'),
    @('SSF2-3HBC4R counterproof: an unlicensed install shown as ready is caught', 'game_files_defect --defect=unlicensed_accepted', 'Base013', 'TU023', 'Settings'),
    @('SSF2-3HBC4R counterproof: a license lost with the Title Update is caught', 'game_files_defect --defect=update_removal_drops_license', 'Base013', 'TU023', 'Settings'),
    @('SSF2-3HBC4R counterproof: a trial''s license record written another way and missed is caught', 'game_files_defect --defect=trial_record_missed', 'Base013', 'TU023', 'Settings'),
    @('SSF2-3HBC4R: menus without guest memory and the end of the game an unsafe menu causes (headless processes, English and pt-BR)', 'unsafe_menus', 'Base013', 'TU023', 'Hooks and patches', 'Player Match'),
    @('SSF2-3HBC4R counterproof: a menu text written past the guest''s own buffer is caught', 'unsafe_menus_defect --defect=in_place_overflow', 'Base013', 'TU023', 'Hooks and patches'),
    @('SSF2-3HBC4R: the Play page for every state of the install (keyboard, controller, scales, pt-BR)', 'play_page', 'Launcher controls', 'Settings', 'Localization pt-BR'),
    @('pre-release-stability: a closed Akuma online, his portrait beside Evil Ryu, game folders with names of any language', 'select_safety', 'Base013', 'TU023', 'Hooks and patches'),
    @('pre-release-stability counterproof: an Akuma nobody agreed on in reach online is caught', 'select_safety_defect --defect=closed_akuma_reachable', 'Base013', 'TU023', 'Hooks and patches'),
    @('pre-release-stability counterproof: the guest''s own way to a closed Akuma is caught', 'select_safety_defect --defect=guest_grid_left_open', 'Base013', 'TU023', 'Hooks and patches'),
    @('pre-release-stability counterproof: an Akuma who loses his palette beside Evil Ryu is caught', 'select_safety_defect --defect=akuma_palette_lent', 'Base013', 'TU023', 'Hooks and patches'),
    @('pre-release-stability counterproof: a file name of another language that stops the port is caught', 'select_safety_defect --defect=names_need_code_page', 'Base013', 'TU023', 'Hooks and patches'),
    @('release-050-final-recovery counterproof: copies of the suite in one folder are caught', 'select_safety_defect --defect=folder_shared', 'Base013', 'TU023', 'Validation runner'),
    @('pre-release-stability: an online fight starts from one state on both sides, or ends for both in a limited time', 'fight_start', 'Rollback', 'Frame Zero', 'Player Match'),
    @('pre-release-stability counterproof: a refused fight that holds both players is caught', 'fight_start_defect --defect=refusal_never_ends', 'Rollback', 'Frame Zero', 'Player Match'),
    @('pre-release-stability counterproof: a player left waiting for an answer is caught', 'fight_start_defect --defect=no_answer_never_ends', 'Rollback', 'Frame Zero', 'Player Match'),
    @('pre-release-stability counterproof: a slow start cut short is caught', 'fight_start_defect --defect=stage_time_carried', 'Rollback', 'Frame Zero', 'Player Match'),
    @('pre-release-stability counterproof: a fight from two different states is caught', 'fight_start_defect --defect=different_state_accepted', 'Rollback', 'Frame Zero', 'Player Match'),
    @('pre-release-stability counterproof: a match given up because its host was busy is caught', 'fight_start_defect --defect=busy_host_given_up', 'Rollback', 'Frame Zero', 'Player Match'),
    @('post-040-review counterproof: a joiner left to run alone after a late or busy host is caught', 'fight_start_defect --defect=held_start_dropped', 'Rollback', 'Frame Zero', 'Player Match'),
    @('pre-release-stability: the sound cut held at the end of a match, with threads that meet at chosen points', 'fade_cut', 'Base013', 'TU023', 'Hooks and patches'),
    @('pre-release-stability counterproof: a held cut read after its lock is caught', 'fade_cut --defect=cut_read_after_unlock', 'Base013', 'TU023', 'Hooks and patches'),
    @('pre-release-stability counterproof: a lock held while the game runs its sounds is caught', 'fade_cut --defect=lock_over_the_game', 'Base013', 'TU023', 'Hooks and patches'),
    @('pre-release-stability counterproof: a cut of the last match in the next one is caught', 'fade_cut --defect=cut_outlives_its_music', 'Base013', 'TU023', 'Hooks and patches'),
    @('pre-release-stability counterproof: a held cut that is lost is caught', 'fade_cut --defect=cut_lost_without_music', 'Base013', 'TU023', 'Hooks and patches'),
    @('pre-release-stability: the extra fighters are not offered without the memory of their moves', 'ultra_offer', 'Base013', 'TU023', 'Hooks and patches'),
    @('pre-release-stability counterproof: extra fighters offered without that memory are caught', 'ultra_offer_defect --defect=offered_without_memory', 'Base013', 'TU023', 'Hooks and patches'),
    @('pre-release-performance: frames played again, saved states and lines written on good and bad links', 'rollback_work', 'Rollback'),
    @('pre-release-performance counterproof: a line for every frame taken back is caught', 'rollback_work_defect --defect=every_rollback_logged', 'Rollback'),
    @('akuma bug fixes (setting, Remix frame patches on both builds, Classic and online safety, rejection)', 'akuma_bug_fixes', 'Base013', 'TU023', 'Hooks and patches', 'Settings'),
    @('versus cpu (opponent model, lobby patches, guest AI path on both images, hooks)', 'versus_cpu', 'Local multiplayer', 'Base013', 'TU023', 'Hooks and patches'),
    @('character moves page, winner quotes and legacy text lines', 'character_moves', 'Base013', 'TU023'),
    @('ultra endings (Evil Ryu and Violent Ken: package, text, routing, patches, guest switch)', 'ultra_ending', 'Base013', 'TU023', 'Hooks and patches'),
    @('character packages (table, consumers, required sets, fixture validation)', 'character_packages', 'Packaging structure', 'Base013', 'TU023'),
    @('roster cells (Akuma and Ultra cells inside the native roster pass: lifetime, fade order, geometry, plan)', 'roster_cells', 'Base013', 'TU023', 'Hooks and patches'),
    @('issue 23: the 7x3 Character Select grid (layout, approved picture, moves, offers, picture formats, both images)', 'select_grid', 'Base013', 'TU023', 'Hooks and patches', 'Display / Graphics', 'Local multiplayer'),
    @('issue 23 mutation: an Ultra column over player 2''s portrait is caught', 'select_grid_ultra_over_p2_mutant', 'Base013', 'TU023', 'Display / Graphics'),
    @('issue 23 mutation: Akuma above the grid, over the map is caught', 'select_grid_akuma_over_map_mutant', 'Base013', 'TU023', 'Display / Graphics'),
    @('issue 23 mutation: a fighter with two cells is caught', 'select_grid_duplicate_cell_mutant', 'Base013', 'TU023', 'Display / Graphics'),
    @('issue 23 mutation: a fourth column out of place is caught', 'select_grid_fourth_column_shifted_mutant', 'Base013', 'TU023', 'Display / Graphics'),
    @('issue 23 mutation: player 1''s portrait moved too far is caught', 'select_grid_p1_portrait_too_far_mutant', 'Base013', 'TU023', 'Display / Graphics'),
    @('issue 23 mutation: a defect on the side of player 2 alone is caught', 'select_grid_p2_left_behind_mutant', 'Base013', 'TU023', 'Display / Graphics'),
    @('issue 23 mutation: a cursor outside its cell is caught', 'select_grid_cursor_off_cell_mutant', 'Base013', 'TU023', 'Display / Graphics'),
    @('issue 23 mutation: Evil Ryu and Violent Ken swapped is caught', 'select_grid_ultra_cells_swapped_mutant', 'Base013', 'TU023', 'Display / Graphics'),
    @('issue 23 mutation: a fighter no move reaches is caught', 'select_grid_fighter_unreachable_mutant', 'Base013', 'TU023', 'Display / Graphics'),
    @('issue 23 mutation: the old way in from the right side is caught', 'select_grid_old_side_route_mutant', 'Base013', 'TU023', 'Display / Graphics'),
    @('issue 23 mutation: a cell that confirms another fighter is caught', 'select_grid_wrong_fighter_mutant', 'Base013', 'TU023', 'Display / Graphics'),
    @('issue 23 mutation: a closed cell that can be selected is caught', 'select_grid_closed_cell_selectable_mutant', 'Base013', 'TU023', 'Display / Graphics'),
    @('issue 23 mutation: Arcade left on its old 2x8 grid is caught', 'select_grid_arcade_left_out_mutant', 'Base013', 'TU023', 'Display / Graphics'),
    @('issue 23 mutation: Arcade''s title over the third row is caught', 'select_grid_arcade_title_stays_mutant', 'Base013', 'TU023', 'Display / Graphics'),
    @('violent ken audio (package, Ken event map, side routing, announcer)', 'violent_ken_audio', 'Base013', 'TU023'),
    @('akuma setting', 'akuma_setting', 'Settings', 'Base013', 'TU023'),
    @('fighter identity', 'fighter_identity', 'Base013', 'TU023'),
    @('rollback counterproof: a crash, a hang, a cut trace or another failure proves nothing', 'rollback_verdict', 'Base013', 'TU023', 'Rollback'),
    @('release-050-parity: only the exact failures of two whole walks count as a detection', 'defect_verdict', 'Base013', 'TU023', 'Rollback'),
    @('ultra navigation', 'ultra_navigation', 'Base013', 'TU023'),
    @('ultra portraits', 'ultra_portraits', 'Base013', 'TU023'),
    @('ultra select presentation', 'ultra_select_presentation', 'Base013', 'TU023'),
    @('evil ryu actions', 'evil_ryu_actions', 'Base013', 'TU023'),
    @('evil ryu assets', 'evil_ryu_assets', 'Base013', 'TU023'),
    @('evil ryu audio', 'evil_ryu_audio', 'Base013', 'TU023'),
    @('evil ryu fingerprint', 'evil_ryu_fingerprint', 'Base013', 'TU023'),
    @('evil ryu HUD', 'evil_ryu_hud', 'Base013', 'TU023'),
    @('evil ryu palette', 'evil_ryu_palette', 'Base013', 'TU023'),
    @('evil ryu results', 'evil_ryu_results', 'Base013', 'TU023'),
    @('online rendezvous', 'online_rendezvous', 'Direct / Relay'),
    @('online connection test', 'online_connection', 'Online protocol', 'Direct / Relay'),
    @('friend code field', 'friend_field', 'Online protocol'),
    @('bug report: log privacy scrubber', 'log_scrubber', 'Online protocol', 'Saves / user data'),
    @('bug report: logs, preview, tickets, My reports, service calls', 'bug_report', 'Online protocol', 'Saves / user data', 'Settings'),
    @('bug report feedback: My reports, answers, 0.4.0 files, logs (scripted service)', 'report_tracker', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('bug report feedback: the page with keyboard and controller, both languages, every scale', 'report_page', 'Launcher controls', 'Saves / user data', 'Online protocol', 'Localization pt-BR'),
    @('bug report feedback counterproof: an open test request that is not shown is caught', 'report_tracker_request_invisible_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('bug report feedback counterproof: a new message without its mark is caught', 'report_tracker_reply_unmarked_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('bug report feedback counterproof: opening one report marking every report as read is caught', 'report_tracker_opening_marks_all_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('bug report feedback counterproof: a status change taken for a message is caught', 'report_tracker_status_as_reply_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('bug report feedback counterproof: reports of 0.4.0 lost on loading is caught', 'report_tracker_old_file_dropped_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('bug report feedback counterproof: a file on which 0.4.0 loses a report is caught', 'report_tracker_old_launcher_loses_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('release-050-parity counterproof: a newer report status read behind the older one is caught', 'report_tracker_current_status_ignored_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('bug report feedback counterproof: an answer lost after a restart is caught', 'report_tracker_answer_forgotten_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('bug report feedback counterproof: a network failure taken for a removed report is caught', 'report_tracker_failure_as_removed_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('bug report feedback counterproof: a crash named on another session''s log is caught', 'report_tracker_crash_of_another_log_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('bug report feedback counterproof: a request on every frame is caught', 'report_tracker_asks_every_frame_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('bug report feedback counterproof: a check that blocks the launcher is caught', 'report_tracker_check_blocks_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('bug report feedback counterproof: an answer sent twice is caught', 'report_tracker_answers_twice_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('bug report feedback counterproof: a page without the test question is caught', 'report_page_question_hidden_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('bug report feedback counterproof: a row without New reply is caught', 'report_page_row_unmarked_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('bug report feedback counterproof: a report sent without Send is caught', 'report_page_sent_by_itself_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('bug report feedback counterproof: an old service that keeps the page from opening is caught', 'report_page_old_service_blocks_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('crash dump: a minidump beside its log for every kind of crash, in child processes', 'crash_dump', 'Core runtime', 'Saves / user data'),
    @('crash dump: names, format, sessions, folder and the newest kept', 'crash_dump_file', 'Core runtime', 'Saves / user data'),
    @('crash dump: upload, resume, failures and older services (scripted service)', 'dump_upload', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('crash dump: the choice on the Bug Report page with keyboard and controller, both languages, every scale', 'dump_page', 'Launcher controls', 'Saves / user data', 'Online protocol', 'Localization pt-BR'),
    @('crash dump counterproof: a crash that writes no dump is caught', 'crash_dump_generation_off_mutant', 'Core runtime', 'Saves / user data'),
    @('crash dump counterproof: a crash without its text report is caught', 'crash_dump_report_lost_mutant', 'Core runtime', 'Saves / user data'),
    @('crash dump counterproof: a second dump for one crash is caught', 'crash_dump_written_twice_mutant', 'Core runtime', 'Saves / user data'),
    @('crash dump counterproof: a failed dump that loses the text report is caught', 'crash_dump_failure_hides_report_mutant', 'Core runtime', 'Saves / user data'),
    @('crash dump counterproof: a failed dump that leaves its file behind is caught', 'crash_dump_partial_left_mutant', 'Core runtime', 'Saves / user data'),
    @('crash dump counterproof: a handled exception taken for a crash is caught', 'crash_dump_handled_as_crash_mutant', 'Core runtime', 'Saves / user data'),
    @('crash dump counterproof: a file that is no minidump is caught', 'crash_dump_file_format_ignored_mutant', 'Core runtime', 'Saves / user data'),
    @('crash dump counterproof: the dump of another session is caught', 'crash_dump_file_other_session_mutant', 'Core runtime', 'Saves / user data'),
    @('crash dump counterproof: a dump that was cut short is caught', 'crash_dump_file_cut_short_accepted_mutant', 'Core runtime', 'Saves / user data'),
    @('crash dump counterproof: a dump over the size limit is caught', 'crash_dump_file_limit_ignored_mutant', 'Core runtime', 'Saves / user data'),
    @('crash dump counterproof: a cleanup that keeps the oldest dumps is caught', 'crash_dump_file_keeps_oldest_mutant', 'Core runtime', 'Saves / user data'),
    @('crash dump counterproof: a dump sent without the player''s choice is caught', 'dump_upload_sent_without_choice_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('crash dump counterproof: a dump sent twice is caught', 'dump_upload_sent_again_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('crash dump counterproof: an upload that changes the file is caught', 'dump_upload_altered_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('crash dump counterproof: an upload without its receipt is caught', 'dump_upload_receipt_dropped_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('crash dump counterproof: an unfinished upload shown as sent is caught', 'dump_upload_incomplete_as_sent_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('crash dump counterproof: a refused dump that loses the report is caught', 'dump_upload_refusal_loses_report_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('crash dump counterproof: an answer to the developer that sends the dump again is caught', 'dump_upload_answer_sends_dump_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('crash dump counterproof: a dump chosen by default is caught', 'dump_page_chosen_by_default_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('crash dump counterproof: a choice restored from the settings is caught', 'dump_page_choice_restored_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('crash dump counterproof: a choice kept for another session is caught', 'dump_page_choice_kept_for_session_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('crash dump counterproof: a choice kept after the report is sent is caught', 'dump_page_choice_kept_after_report_mutant', 'Launcher controls', 'Saves / user data', 'Online protocol'),
    @('online setting', 'online_setting', 'Settings'),
    @('player match', 'player_match', 'Player Match', 'Base013', 'TU023'),
    @('guest ui', 'guest_ui', 'Player Match'),
    @('player match net', 'player_match_net', 'Player Match'),
    @('online menu', 'online_menu', 'Player Match'),
    @('player match lobby', 'player_match_lobby', 'Player Match', 'Frame Zero', 'Multiple fights / matches'),
    # Launcher, controls and display
    @('launcher settings', 'launcher_settings', 'Settings'),
    @('issue 20: CPU Opponent Colors in the launcher (options, old and invalid files, saving, reset, keyboard, controller, scales, pt-BR)', 'cpu_palette_setting', 'Settings', 'Launcher controls', 'Localization pt-BR'),
    @('issue 18: Match End Music Fade in the launcher (default, old and invalid files, saving, reset, keyboard, controller, scales, pt-BR)', 'match_end_fade_setting', 'Settings', 'Launcher controls', 'Localization pt-BR'),
    @('issue 18: the length of the fade under slow, grouped, stalled and irregular updates', 'match_end_fade_timing', 'Core runtime', 'Rollback'),
    @('issue 18 counterproof: a fade that throws away the time of a late update is caught', 'match_end_fade_timing --defect=discards-time', 'Core runtime'),
    @('issue 18 counterproof: a fade that jumps after a late update is caught', 'match_end_fade_timing --defect=one-big-step', 'Core runtime'),
    @('issue 18: the fade follows the rollback depth of the session and leaves it alone', 'match_end_fade_rollback', 'Rollback'),
    @('issue 18 counterproof: a rollback depth capped for the fade is caught', 'match_end_fade_rollback_rollback_capped_mutant --expect=depth', 'Rollback'),
    @('issue 18 counterproof: a fade that ignores a deeper session is caught', 'match_end_fade_rollback_depth_ignored_mutant --expect=wait', 'Rollback'),
    @('keyboard remapping and hotkeys', 'keyboard', 'Launcher controls', 'Local multiplayer', 'Overlays / hotkeys'),
    @('player names', 'player_name', 'Local multiplayer', 'Settings'),
    @('launcher quit', 'launcher_quit', 'Launcher controls'),
    @('launcher visuals (pages, icons, sidebar fit, layout constants)', 'launcher_visual', 'Launcher controls', 'Display / Graphics'),
    @('launcher controller (issue #9: XInput on Windows, SDL on Linux)', 'launcher_gamepad', 'Launcher controls', 'Windows platform paths'),
    @('window placement', 'window_placement', 'Display / Graphics'),
    @('display scaling', 'dpi', 'Display / Graphics'),
    @('window host', 'window_host', 'Display / Graphics', 'Overlays / hotkeys'),
    @('graphics card', 'graphics_adapter', 'Display / Graphics', 'Settings'),
    @('D3D12 transfer short-circuit', 'd3d12_transfer_short_circuit', 'Display / Graphics'),
    @('D3D12 sampler memo', 'd3d12_sampler_memo', 'Display / Graphics'),
    @('shared memory fast path', 'shared_memory_fast_path', 'Display / Graphics'),
    @('GPU draw state memo', 'gpu_draw_state_memo', 'Display / Graphics'),
    @('D3D12 async submission', 'd3d12_async_submission', 'Display / Graphics'),
    @('GPU register wake', 'gpu_register_wake', 'Display / Graphics'),
    @('GPU fence wait', 'gpu_fence_wait', 'Display / Graphics'),
    @('GPU fence wait counterproof: a fence write without its wake is caught', 'gpu_fence_wait_wake_removed_mutant', 'Display / Graphics'),
    @('GPU fence wait counterproof: a wake before the fence is written is caught', 'gpu_fence_wait_wake_before_store_mutant', 'Display / Graphics'),
    @('GPU fence wait counterproof: a shader done fence that is skipped is caught', 'gpu_fence_wait_event_write_shd_ignored_mutant', 'Display / Graphics'),
    @('GPU fence wait counterproof: a wait that sleeps through a wake is caught', 'gpu_fence_wait_waiter_rereads_mutant', 'Display / Graphics'),
    @('GPU fence wait counterproof: a fence wait that shutdown leaves blocked is caught', 'gpu_fence_wait_shutdown_ignored_mutant', 'Display / Graphics'),
    @('SSF2-PNZSUH: the keyboard and the controllers are read without a delay (own players, one player, stalls, hotplug, focus)', 'input_source_latency', 'Core runtime', 'Local multiplayer'),
    @('SSF2-PNZSUH: counterproof: a keyboard that is one read late is caught', 'input_source_latency --defect=keyboard-late', 'Core runtime', 'Local multiplayer'),
    @('SSF2-PNZSUH: counterproof: controllers that are one read late are caught', 'input_source_latency --defect=controllers-late', 'Core runtime', 'Local multiplayer'),
    @('SSF2-PNZSUH: counterproof: a second controller that is late is caught', 'input_source_latency --defect=second-controller-late', 'Core runtime', 'Local multiplayer'),
    @('SSF2-PNZSUH: counterproof: a key that stays held without focus is caught', 'input_source_latency --defect=focus-loss-missed', 'Core runtime', 'Local multiplayer'),
    @('SSF2-PNZSUH: a press waits the agreed frame online at every latency, and nothing stays after the fight', 'online_latency', 'Rollback'),
    @('SSF2-PNZSUH: counterproof: players who see different fights are caught', 'online_latency --defect=peers-diverge', 'Rollback'),
    @('SSF2-PNZSUH: counterproof: an online delay counted twice is caught', 'online_latency_delay_twice_mutant --expect=delay-twice', 'Rollback'),
    @('SSF2-PNZSUH: counterproof: an online delay that grows with the fights is caught', 'online_latency_delay_grows_mutant --expect=delay-grows', 'Rollback'),
    @('SSF2-PNZSUH: counterproof: a new press used by a replay is caught', 'online_latency_new_input_in_replay_mutant --expect=new-input-in-replay', 'Rollback'),
    @('SSF2-PNZSUH: counterproof: a session that goes on after the fight is caught', 'online_latency_online_after_the_fight_mutant --expect=online-after-the-fight', 'Rollback'),
    @('SSF2-PNZSUH: frames reach a simulated display without a queue at 50 to 240 Hz, VSync on and off, under load and stalls', 'present_latency', 'Display / Graphics', 'Hooks and patches'),
    @('SSF2-PNZSUH: counterproof: a queue that is one frame longer is caught', 'present_latency --defect=queue-one-more', 'Display / Graphics', 'Hooks and patches'),
    @('SSF2-PNZSUH: counterproof: a queue without a limit is caught', 'present_latency --defect=unbounded-queue', 'Display / Graphics', 'Hooks and patches'),
    @('SSF2-PNZSUH: counterproof: a second wait for the display is caught', 'present_latency --defect=waits-twice', 'Display / Graphics', 'Hooks and patches'),
    @('SSF2-PNZSUH: counterproof: a delay that follows the refresh rate is caught', 'present_latency --defect=refresh-decides', 'Display / Graphics', 'Hooks and patches'),
    @('SSF2-PNZSUH: counterproof: a presenter that never sleeps is caught', 'present_latency --defect=busy-loop', 'Display / Graphics', 'Hooks and patches'),
    @('SSF2-PNZSUH: counterproof: the present policy without patch 0083', 'present_latency_without_0083', 'Display / Graphics', 'Hooks and patches'),
    @('SSF2-PNZSUH: counterproof: VSync off that still waits for the display is caught', 'present_latency_vsync_off_waits_mutant', 'Display / Graphics', 'Hooks and patches'),
    @('GPU lines: device, swap chain and lost device (synthetic errors)', 'gpu_diagnostics', 'Display / Graphics', 'Core runtime'),
    @('GPU lines counterproof: a lost device without a diagnostic is caught', 'gpu_diagnostics_loss_not_kept_mutant', 'Display / Graphics', 'Core runtime'),
    @('GPU lines counterproof: a later error that replaces the first is caught', 'gpu_diagnostics_last_error_wins_mutant', 'Display / Graphics', 'Core runtime'),
    @('GPU lines counterproof: an error without its number is caught', 'gpu_diagnostics_error_number_lost_mutant', 'Display / Graphics', 'Core runtime'),
    @('GPU lines counterproof: a line for every failed present is caught', 'gpu_diagnostics_every_failure_logged_mutant', 'Display / Graphics', 'Core runtime'),
    @('GPU lines counterproof: a line for every window size is caught', 'gpu_diagnostics_every_size_logged_mutant', 'Display / Graphics', 'Core runtime'),
    @('GPU lines counterproof: a driver text without a limit is caught', 'gpu_diagnostics_driver_text_unbounded_mutant', 'Display / Graphics', 'Core runtime'),
    @('ReXGlue key chords: every key with every held modifier, left and right', 'key_chord', 'Core runtime', 'Launcher controls'),
    @('ReXGlue key chords counterproof: modifiers that are ignored are caught', 'key_chord_modifiers_ignored_mutant', 'Core runtime', 'Launcher controls'),
    @('ReXGlue key chords counterproof: a right modifier that does not count is caught', 'key_chord_right_side_ignored_mutant', 'Core runtime', 'Launcher controls'),
    @('rexglue-0161: the corrected PowerPC instructions: CR logic, rotate, time base and the rounding register, in generated code that runs', 'ppc_instructions', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161: counterproof: the code of the 0.16.0 generator is caught', 'ppc_instructions --defect=generator-0160', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161: counterproof: an inverted mask of mtfsf is caught', 'ppc_instructions --defect=mtfsf-mask-inverted', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161: counterproof: the wrong half of the time base is caught', 'ppc_instructions --defect=mftbu-low-half', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161: counterproof: a wrong CR operation is caught', 'ppc_instructions --defect=cr-operation-wrong', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161: counterproof: a rotation to the other side is caught', 'ppc_instructions --defect=rotates-right', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161: the 64-bit entry of the page table: fields, limits, neighbours, commit, protect and release', 'page_entry', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161: counterproof: the page entry of 0.16.0 is caught', 'page_entry_entry_of_0160_mutant', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161: counterproof: a region field too narrow for the heap is caught', 'page_entry_field_too_narrow_mutant', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161: XamShowKeyboardUI: the default text is read before the call returns (Unicode, limits, cancel, repeated, headless)', 'keyboard_text', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161: counterproof: a default text read when the keyboard closes is caught', 'keyboard_text_text_read_late_mutant', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161: counterproof: a call without a default text that is not seen as one is caught', 'keyboard_text_no_text_ignored_mutant', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161: XamContentCreate: the root name is read before the call returns (async, reused buffer, failures, concurrent)', 'content_root', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161: counterproof: a root name read by the async part is caught', 'content_root_root_read_late_mutant', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161: counterproof: content that cannot be deleted and is created again is caught', 'content_root_undeletable_lost_mutant', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161: counterproof: content left behind when its header fails is caught', 'content_root_header_failure_leaves_content_mutant', 'Core runtime', 'Hooks and patches'),
    # Achievements, saves, updates and the runtime
    @('achievements', 'achievement', 'Achievements'),
    @('achievement metadata (real game files)', 'achievement_metadata', 'Achievements'),
    @('updater', 'update', 'Updates', 'Saves / user data'),
    @('release-050-parity: from v0.4.0 to this version with the updater of this tree (tags, packages, damaged downloads, player files, failed installs)', 'version_update', 'Updates', 'Saves / user data'),
    @('release-050-parity: the updater v0.4.0 shipped is offered this version, downloads it and installs it', 'public_updater', 'Updates', 'Saves / user data'),
    @('release-050-parity counterproof: a tag of two numbers, which v0.4.0 never sees, is caught', 'public_updater --defect=tag_of_two_numbers', 'Updates', 'Saves / user data'),
    @('release-050-parity counterproof: a package name v0.4.0 does not look for is caught', 'public_updater --defect=package_renamed', 'Updates', 'Saves / user data'),
    @('release-050-parity counterproof: versions compared as text are caught', 'version_update_defect --defect=numbers_compared_as_text', 'Updates', 'Saves / user data'),
    @('release-050-parity counterproof: a damaged package that is accepted is caught', 'version_update_defect --defect=damaged_package_accepted', 'Updates', 'Saves / user data'),
    @('release-050-parity counterproof: an update that writes over a player''s file is caught', 'version_update_defect --defect=player_files_replaced', 'Updates', 'Saves / user data'),
    @('release-050-parity counterproof: a failed update that leaves mixed files is caught', 'version_update_defect --defect=failed_update_left_half', 'Updates', 'Saves / user data'),
    @('release-050-parity counterproof: a player''s file removed with the old runtime is caught', 'version_update_defect --defect=player_file_removed', 'Updates', 'Saves / user data'),
    @('release-050-parity counterproof: an older version shown shortened is caught', 'version_update_defect --defect=old_versions_shortened', 'Updates', 'Saves / user data'),
    @('log path', 'log_path', 'Saves / user data'),
    @('guest clock', 'guest_clock', 'Core runtime'),
    @('issue 2: system file dialogs (portal, zenity, kdialog, Windows; order, cancel, failures)', 'file_dialog', 'Core runtime', 'Launcher controls', 'Windows platform paths', 'Linux platform paths'),
    @('issue 2: built-in file browser over real folders (filters, places, Unicode, links)', 'file_browser', 'Launcher controls', 'Windows platform paths'),
    @('issue 2: file picker in the launcher (fallback, installer, controller, keyboard, mouse, scales, pt-BR)', 'file_picker', 'Launcher controls', 'Display / Graphics', 'Localization pt-BR'),
    @('issue 2 counterproof: a cancel that opens another picker is caught', 'file_dialog_cancel_as_failure_mutant', 'Launcher controls'),
    @('issue 2 counterproof: a failure taken for a cancel is caught', 'file_dialog_failure_as_cancel_mutant', 'Launcher controls'),
    @('issue 2 counterproof: a working backend that is skipped is caught', 'file_dialog_backend_ignored_mutant', 'Launcher controls'),
    @('issue 2 counterproof: a Unicode path that is changed is caught', 'file_browser_path_corrupted_mutant', 'Launcher controls'),
    @('issue 2 counterproof: a filter that hides the packages is caught', 'file_browser_wrong_filter_mutant', 'Launcher controls'),
    @('issue 2 counterproof: an incompatible file that is accepted is caught', 'file_browser_incompatible_accepted_mutant', 'Launcher controls'),
    @('issue 2 counterproof: a write while browsing (the AppImage mount) is caught', 'file_browser_writes_in_mount_mutant', 'Launcher controls'),
    @('issue 2 counterproof: an incomplete listing shown as complete is caught', 'file_browser_silent_partial_mutant', 'Launcher controls'),
    @('release-050-parity counterproof: a user folder read in the code page that is lost is caught', 'file_browser_home_in_code_page_mutant', 'Launcher controls', 'Windows platform paths'),
    @('issue 2 counterproof: a launcher without its own picker is caught', 'file_picker_no_fallback_mutant', 'Launcher controls'),
    @('issue 2 counterproof: a selection that never reaches the installer is caught', 'file_picker_never_delivered_mutant', 'Launcher controls'),
    @('issue 2 counterproof: a focus that is lost on closing is caught', 'file_picker_focus_lost_mutant', 'Launcher controls'),
    @('issue 2 counterproof: a controller that cannot confirm is caught', 'file_picker_controller_dead_mutant', 'Launcher controls'),
    @('issue 2 counterproof: a picker opened twice is caught', 'file_picker_opened_twice_mutant', 'Launcher controls'),
    @('diagnostics', 'diagnostics', 'Core runtime'),
    @('crash report', 'crash_report', 'Core runtime'),
    @('active log', 'active_log', 'Core runtime'),
    @('log filter and session log', 'log_filter', 'Core runtime'),
    @('bug report: the graphics lines of a long log', 'report_graphics', 'Core runtime', 'Saves / user data'),
    @('bug report graphics counterproof: lines lost with the start of the log are caught', 'report_graphics_summary_lost_mutant', 'Core runtime', 'Saves / user data'),
    @('bug report graphics counterproof: private data in them is caught', 'report_graphics_summary_not_scrubbed_mutant', 'Core runtime', 'Saves / user data'),
    @('bug report graphics counterproof: lines far from the failure are caught', 'report_graphics_summary_far_from_the_end_mutant', 'Core runtime', 'Saves / user data'),
    @('bug report graphics counterproof: lines repeated in a whole log are caught', 'report_graphics_summary_repeats_mutant', 'Core runtime', 'Saves / user data'),
    @('SSF2-CJUTR7: counterproof: a shortened log that loses the processors and the sound is caught', 'report_graphics_processor_and_sound_lost_mutant', 'Core runtime', 'Saves / user data'),
    @('SSF2-AMZHP5: the fight area from the settings file to the log, a crash report and a bug report', 'arena_log', 'Settings', 'Core runtime', 'Saves / user data'),
    @('SSF2-AMZHP5: counterproof: a start that does not name the fight area is caught', 'arena_log_defect --defect=startup_line_lost', 'Settings', 'Core runtime', 'Saves / user data'),
    @('SSF2-AMZHP5: counterproof: an unknown value logged as Fill 16:9 is caught', 'arena_log_defect --defect=always_on', 'Settings', 'Core runtime', 'Saves / user data'),
    @('SSF2-AMZHP5: counterproof: a fight area deduced from the aspect ratio is caught', 'arena_log_defect --defect=from_the_aspect_ratio', 'Settings', 'Core runtime', 'Saves / user data'),
    @('SSF2-AMZHP5: counterproof: the presentation taken for the aspect ratio is caught', 'arena_log_defect --defect=presentation_for_aspect', 'Settings', 'Core runtime', 'Saves / user data'),
    @('SSF2-AMZHP5: counterproof: the setting logged as what the renderer did is caught', 'arena_log_defect --defect=wish_as_effect', 'Settings', 'Core runtime', 'Saves / user data'),
    @('SSF2-AMZHP5: counterproof: a setting changed while the game runs and logged with its old value is caught', 'arena_log_defect --defect=old_settings_kept', 'Settings', 'Core runtime', 'Saves / user data'),
    @('SSF2-AMZHP5: counterproof: the stage before in the line of the arena is caught', 'arena_log_defect --defect=old_stage_kept', 'Settings', 'Core runtime', 'Saves / user data'),
    @('SSF2-AMZHP5: counterproof: a line with every frame is caught', 'arena_log_defect --defect=line_every_frame', 'Settings', 'Core runtime', 'Saves / user data'),
    @('SSF2-AMZHP5: counterproof: a fight that ended shown as the current one is caught', 'arena_log_defect --defect=never_left', 'Settings', 'Core runtime', 'Saves / user data'),
    @('SSF2-AMZHP5: counterproof: a shortened report without the fight area is caught', 'arena_log_defect --defect=lost_when_shortened', 'Settings', 'Core runtime', 'Saves / user data'),
    @('SSF2-AMZHP5: counterproof: a shortened report with an old arena is caught', 'arena_log_defect --defect=only_the_start_searched', 'Settings', 'Core runtime', 'Saves / user data'),
    @('SSF2-AMZHP5: counterproof: a shortened report without the GPU and the processor is caught', 'arena_log_defect --defect=other_lines_lost', 'Settings', 'Core runtime', 'Saves / user data'),
    @('SSF2-AMZHP5: counterproof: a shortened report that does not know the lines of today''s logger is caught', 'arena_log_defect --defect=new_lines_unread', 'Settings', 'Core runtime', 'Saves / user data'),
    @('SSF2-AMZHP5: counterproof: a preview that is not what is sent is caught', 'arena_log_defect --defect=preview_differs', 'Settings', 'Core runtime', 'Saves / user data'),
    @('SSF2-7365LS: from the Connection test to Online Match in a new process (the PC of the report, settings of 0.4.0, folders with accents and other scripts)', 'online_restart', 'Player Match', 'Settings', 'Direct / Relay', 'Core runtime'),
    @('SSF2-7365LS: counterproof: a relay the Connection test ignores is caught', 'online_restart_defect --defect=relay_ignored', 'Player Match', 'Settings', 'Direct / Relay', 'Core runtime'),
    @('SSF2-7365LS: counterproof: another public port taken for a refusal is caught', 'online_restart_defect --defect=nat_taken_for_refusal', 'Player Match', 'Settings', 'Direct / Relay', 'Core runtime'),
    @('SSF2-7365LS: counterproof: a router without UPnP that blocks online play is caught', 'online_restart_defect --defect=upnp_required', 'Player Match', 'Settings', 'Direct / Relay', 'Core runtime'),
    @('SSF2-7365LS: counterproof: a STUN answer reported as a direct connection is caught', 'online_restart_defect --defect=stun_taken_for_direct', 'Player Match', 'Settings', 'Direct / Relay', 'Core runtime'),
    @('SSF2-7365LS: counterproof: a finished test lost with the restart is caught', 'online_restart_defect --defect=test_not_saved', 'Player Match', 'Settings', 'Direct / Relay', 'Core runtime'),
    @('SSF2-7365LS: counterproof: settings of 0.4.0 lost with the finished test are caught', 'online_restart_defect --defect=old_settings_dropped', 'Player Match', 'Settings', 'Direct / Relay', 'Core runtime'),
    @('SSF2-7365LS: counterproof: a shortened report without how Online Match ended is caught', 'report_log_defect --defect=ending_lost', 'Player Match', 'Core runtime', 'Saves / user data'),
    @('SSF2-9VLGXF: the online service''s notices, the invite prompt and the friend picker over the game (keyboard, controller, both languages, every scale)', 'invite_ui', 'Player Match', 'Online protocol', 'Localization pt-BR'),
    @('SSF2-9VLGXF: counterproof: a prompt that outlives its invite is caught', 'invite_ui_defect --defect=prompt_outlives_invite', 'Player Match', 'Online protocol', 'Localization pt-BR'),
    @('SSF2-9VLGXF: counterproof: notices the game never shows are caught', 'invite_ui_defect --defect=notices_not_shown', 'Player Match', 'Online protocol', 'Localization pt-BR'),
    @('SSF2-9VLGXF: counterproof: a notice said again and again is caught', 'invite_ui_defect --defect=notice_said_again', 'Player Match', 'Online protocol', 'Localization pt-BR'),
    @('SSF2-9VLGXF: counterproof: a notice wider than its place is caught', 'invite_ui_defect --defect=notice_text_cut', 'Player Match', 'Online protocol', 'Localization pt-BR'),
    @('online-instances: each player''s variables, controllers and windows, and normal play without them', 'local_session', 'Launcher controls', 'Player Match', 'Settings', 'Display / Graphics'),
    @('online-instances: counterproof: two players on one controller is caught', 'local_controller_defect --defect=shared_controller', 'Launcher controls', 'Player Match', 'Settings', 'Display / Graphics'),
    @('online-instances: counterproof: a controller taken although the other player holds it is caught', 'local_session_defect --defect=claim_ignored', 'Launcher controls', 'Player Match', 'Settings', 'Display / Graphics'),
    @('online-instances: counterproof: a controller lost with the focus is caught', 'local_controller_defect --defect=lost_in_background', 'Launcher controls', 'Player Match', 'Settings', 'Display / Graphics'),
    @('online-instances: counterproof: a keyboard that plays beside the controller of its player is caught', 'local_controller_defect --defect=keyboard_plays_too', 'Launcher controls', 'Player Match', 'Settings', 'Display / Graphics'),
    @('online-instances: counterproof: a window outside its display is caught', 'local_session_defect --defect=window_off_display', 'Launcher controls', 'Player Match', 'Settings', 'Display / Graphics'),
    @('online-instances: counterproof: a player who moves to another controller while its own is there is caught', 'local_session_defect --defect=moved_to_other', 'Launcher controls', 'Player Match', 'Settings', 'Display / Graphics'),
    @('online-instances: counterproof: one of two controllers that cannot be told apart being taken is caught', 'local_session_defect --defect=alike_taken', 'Launcher controls', 'Player Match', 'Settings', 'Display / Graphics'),
    @('online-instances: counterproof: a game muted when it loses the focus is caught', 'local_session_defect --defect=focus_mutes', 'Launcher controls', 'Player Match', 'Settings', 'Display / Graphics'),
    @('online-instances: counterproof: a normal start taken for a test instance is caught', 'local_session_defect --defect=normal_play_is_local', 'Launcher controls', 'Player Match', 'Settings', 'Display / Graphics'),
    @('online-instances: counterproof: a profile that is not the player''s own being used is caught', 'local_session_defect --defect=wrong_profile_accepted', 'Launcher controls', 'Player Match', 'Settings', 'Display / Graphics'),
    @('online-instances: each player''s controller on the real input driver: two virtual controllers, unplugged, replaced, alike and the keyboard', 'local_controller', 'Launcher controls', 'Player Match', 'Settings', 'Display / Graphics'),
    @('online-instances: counterproof: a game that opens every controller is caught', 'local_controller_defect --defect=filter_lets_all', 'Launcher controls', 'Player Match', 'Settings', 'Display / Graphics'),
    @('online-instances: counterproof: a controller the other player holds that is opened is caught', 'local_controller_defect --defect=held_claim_ignored', 'Launcher controls', 'Player Match', 'Settings', 'Display / Graphics'),
    @('online-instances: counterproof: an unplugged controller that stays is caught', 'local_controller_defect --defect=removal_hidden', 'Launcher controls', 'Player Match', 'Settings', 'Display / Graphics'),
    @('online-instances: counterproof: a closed game that keeps its controller is caught', 'local_controller_defect --defect=claim_kept', 'Launcher controls', 'Player Match', 'Settings', 'Display / Graphics'),
    @('online-instances: the launcher''s updater checks in normal play and is never created in a test instance', 'local_updater', 'Launcher controls', 'Player Match', 'Settings'),
    @('online-instances: counterproof: a test instance that starts the updater is caught', 'local_updater_defect --defect=local_updater_enabled', 'Launcher controls', 'Player Match', 'Settings'),
    @('online-instances: counterproof: normal play without its updater is caught', 'local_updater_defect --defect=normal_updater_disabled', 'Launcher controls', 'Player Match', 'Settings'),
    @('online-instances: two games at once on one PC keep 60 vertical blanks a second each, late wakes and stalls included', 'dual_pacing', 'Display / Graphics', 'Player Match'),
    @('online-instances: counterproof: a blank schedule that drifts with late wakes is caught', 'dual_pacing_schedule_drifts_mutant', 'Display / Graphics', 'Player Match'),
    @('online-instances: counterproof: a stall replayed as a burst is caught', 'dual_pacing_burst_after_stall_mutant', 'Display / Graphics', 'Player Match'),
    @('SSF2-AMZHP5: counterproof: private data in the lines of a shortened report is caught', 'arena_log_defect --defect=not_scrubbed', 'Settings', 'Core runtime', 'Saves / user data'),
    @('SSF2-AMZHP5: counterproof: a crash report without the fight area is caught', 'arena_log_defect --defect=crash_field_lost', 'Settings', 'Core runtime', 'Saves / user data'),
    @('SSF2-AMZHP5: counterproof: a suite that writes every line of the log to its output is caught', 'arena_log_defect --defect=console_flood', 'Settings', 'Core runtime', 'Saves / user data'),
    @('SSF2-EU6TA6: the log a report starts with (sessions of every version, crowded folders, the running log, dumps, shortened reports)', 'report_log', 'Player Match', 'Core runtime', 'Saves / user data'),
    @('SSF2-EU6TA6: counterproof: a game session of today''s runtime taken for the launcher is caught', 'report_log_defect --defect=old_mark_only', 'Player Match', 'Core runtime', 'Saves / user data'),
    @('SSF2-EU6TA6: counterproof: a launcher session taken for the game is caught', 'report_log_defect --defect=everything_is_gameplay', 'Player Match', 'Core runtime', 'Saves / user data'),
    @('SSF2-EU6TA6: counterproof: launcher sessions that push the last game off the list are caught', 'report_log_defect --defect=crowded_out', 'Player Match', 'Core runtime', 'Saves / user data'),
    @('SSF2-EU6TA6: counterproof: a game that ended in the launcher''s own log and is passed over is caught', 'report_log_defect --defect=running_game_ignored', 'Player Match', 'Core runtime', 'Saves / user data'),
    @('SSF2-EU6TA6: counterproof: a log the player chose and the page changes is caught', 'report_log_defect --defect=choice_lost', 'Player Match', 'Core runtime', 'Saves / user data'),
    @('SSF2-EU6TA6: counterproof: a crash dump offered with another log is caught', 'report_log_defect --defect=dump_of_another_log', 'Player Match', 'Core runtime', 'Saves / user data'),
    @('SSF2-EU6TA6: counterproof: a shortened report without the refused Online Match is caught', 'report_log_defect --defect=refusal_lost', 'Player Match', 'Core runtime', 'Saves / user data'),
    @('SSF2-EU6TA6: counterproof: a preview that is not what is sent is caught', 'report_log_defect --defect=preview_differs', 'Player Match', 'Core runtime', 'Saves / user data'),
    @('lifecycle', 'lifecycle', 'Core runtime'),
    @('launcher lifecycle: the launcher process ends, the game goes on (real processes, headless)', 'launcher_lifecycle', 'Core runtime', 'Launcher controls', 'Settings'),
    @('launcher lifecycle: the exit that left the launcher running is caught', 'launcher_lifecycle --defect=old-exit', 'Core runtime', 'Launcher controls'),
    @('launcher lifecycle: a launcher that waits for the game is caught', 'launcher_lifecycle --defect=waits-for-game', 'Core runtime', 'Launcher controls'),
    @('launcher lifecycle: a game that ends early is caught, with its exit code', 'launcher_lifecycle --defect=game-dies', 'Core runtime', 'Launcher controls'),
    @('launcher performance: how often it draws and waits, 60 to 360 Hz, idle, unfocused, minimized, one hour (virtual clock)', 'launcher_loop', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance: renderer choice, first-frame checks, recovery file and arguments', 'launcher_renderer', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance: the real window host (fallbacks, DPI, textures, close; SDL dummy driver)', 'launcher_host', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance: Play, refused starts and the launcher''s place in the start', 'launcher_session', 'Launcher controls', 'Core runtime'),
    @('launcher performance: the player''s settings from the launcher to the game', 'launcher_handover', 'Launcher controls', 'Settings'),
    @('launcher performance: whole starts, driver crashes, hangs and a second launcher (real processes, headless)', 'launcher_process', 'Launcher controls', 'Core runtime'),
    @('launcher performance counterproof: a launcher on the game''s renderer is caught', 'launcher_session_heavy_renderer_mutant', 'Launcher controls', 'Core runtime'),
    @('launcher performance counterproof: Direct3D 11 left out on Windows is caught', 'launcher_renderer_direct3d11_ignored_mutant', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance counterproof: no software fallback is caught', 'launcher_renderer_no_fallback_mutant', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance counterproof: a launcher that needs Vulkan is caught', 'launcher_renderer_vulkan_needed_mutant', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance counterproof: a first frame that was not presented is caught', 'launcher_host_present_ignored_mutant', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance counterproof: a test texture that is not uploaded is caught', 'launcher_host_upload_left_out_mutant', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance counterproof: a window left by a failed attempt is caught', 'launcher_host_attempt_leaked_mutant', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance counterproof: a recovery record that is ignored is caught', 'launcher_renderer_record_ignored_mutant', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance counterproof: a recovery record removed too early is caught', 'launcher_renderer_record_dropped_early_mutant', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance counterproof: a driver crash that comes back at every other start is caught', 'launcher_renderer_crash_loop_mutant', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance counterproof: a launcher without its 60 FPS limit is caught', 'launcher_loop_no_limit_mutant', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance counterproof: a launcher that follows a 240 Hz display is caught', 'launcher_loop_follows_display_mutant', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance counterproof: a launcher that never goes idle is caught', 'launcher_loop_never_idle_mutant', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance counterproof: a launcher that draws while minimized is caught', 'launcher_loop_draws_minimized_mutant', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance counterproof: a wait that burns the processor is caught', 'launcher_loop_busy_wait_mutant', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance counterproof: a first click that is lost is caught', 'launcher_host_first_click_lost_mutant', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance counterproof: a first controller command that is lost is caught', 'launcher_loop_first_command_lost_mutant', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance counterproof: a slow answer after a wait is caught', 'launcher_loop_late_answer_mutant', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance counterproof: frames made up for after a restore are caught', 'launcher_loop_frames_made_up_mutant', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance counterproof: operations that stop while minimized are caught', 'launcher_loop_work_suspended_mutant', 'Launcher controls', 'Core runtime'),
    @('launcher performance counterproof: textures created again every frame are caught', 'launcher_host_textures_every_frame_mutant', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance counterproof: fonts rebuilt without a change of scale are caught', 'launcher_host_fonts_every_frame_mutant', 'Launcher controls', 'Display / Graphics'),
    @('release-050-parity counterproof: a frame drawn while the renderer is replaced is caught', 'launcher_host_redraw_while_replaced_mutant', 'Launcher controls', 'Display / Graphics'),
    @('release-050-parity counterproof: a frame drawn after the last renderer is gone is caught', 'launcher_host_drawn_without_renderer_mutant', 'Launcher controls', 'Display / Graphics'),
    @('release-050-parity counterproof: an event handed over after the last renderer is gone is caught', 'launcher_host_events_without_renderer_mutant', 'Launcher controls', 'Display / Graphics'),
    @('launcher performance counterproof: a launcher that stays after Play is caught', 'launcher_loop_stays_after_play_mutant', 'Launcher controls', 'Core runtime'),
    @('launcher performance counterproof: two games for a repeated Play are caught', 'launcher_session_second_game_mutant', 'Launcher controls', 'Core runtime'),
    @('launcher performance counterproof: a launcher window open during the game is caught', 'launcher_host_open_during_game_mutant', 'Launcher controls', 'Core runtime'),
    @('launcher performance counterproof: settings lost on the way to the game are caught', 'launcher_handover_changes_lost_mutant', 'Launcher controls', 'Settings'),
    @('launcher performance counterproof: a player''s folder that stays locked is caught', 'launcher_session_folder_held_mutant', 'Launcher controls', 'Core runtime'),
    @('launcher performance counterproof: a launcher that closes when the game did not start is caught', 'launcher_session_closed_without_game_mutant', 'Launcher controls', 'Core runtime'),
    @('launcher performance counterproof: a graphics card changed by the launcher is caught', 'launcher_handover_graphics_card_changed_mutant', 'Launcher controls', 'Settings'),
    @('launcher performance counterproof: a game''s frame limit changed by the launcher is caught', 'launcher_handover_frame_limit_changed_mutant', 'Launcher controls', 'Settings'),
    @('release-050-parity: the launcher''s real pages in every window from 1280x720 to 2560x1440 at 225%, by mouse, keyboard and controller, in English and Portuguese', 'launcher_pages', 'Launcher controls', 'Display / Graphics'),
    @('release-050-parity counterproof: pages that do not fit the sidebar at 1920x1080 and 225% is caught', 'launcher_pages --defect=last_pages_cut', 'Launcher controls', 'Display / Graphics'),
    @('release-050-parity counterproof: a page description cut at the side is caught', 'launcher_pages --defect=description_cut', 'Launcher controls', 'Display / Graphics'),
    @('release-050-parity counterproof: a message that runs under the launcher''s buttons is caught', 'launcher_pages --defect=message_under_buttons', 'Launcher controls', 'Display / Graphics'),
    @('release-050-parity counterproof: a wrong start option explained in English to a Portuguese player is caught', 'launcher_handover_messages_always_english_mutant', 'Launcher controls', 'Settings'),
    @('physical heap stress', 'physical_heap_stress!', 'Core runtime'),
    @('title thread shutdown', 'title_thread_shutdown', 'Core runtime'),
    @('dispatch thread shutdown (repeated in child processes)', 'dispatch_shutdown', 'Core runtime'),
    @('runtime modules (load, missing driver, memory, crash text)', 'runtime_modules', 'Core runtime'),
    @('rexglue-0161-log-cleanup: the digest that counts the runtime log by kind of line (1 to 200000 lines, threads, errors anywhere, early end, limits)', 'log_digest', 'Core runtime'),
    @('rexglue-0161-log-cleanup: counterproof: an unexpected warning that is hidden is caught', 'log_digest --defect=unexpected-warning-hidden', 'Core runtime'),
    @('rexglue-0161-log-cleanup: counterproof: an unexpected error that is hidden is caught', 'log_digest --defect=unexpected-error-hidden', 'Core runtime'),
    @('rexglue-0161-log-cleanup: counterproof: a wrong number of warnings is caught', 'log_digest --defect=warning-count-incorrect', 'Core runtime'),
    @('rexglue-0161-log-cleanup: counterproof: an error that loses its text is caught', 'log_digest --defect=diagnostic-context-lost', 'Core runtime'),
    @('rexglue-0161-log-cleanup: counterproof: a run without its summary is caught', 'log_digest --defect=summary-missing', 'Core runtime'),
    @('rexglue-0161-log-cleanup: counterproof: a digest that grows with the log is caught', 'log_digest --defect=log-buffer-unbounded', 'Core runtime'),
    @('rexglue-0161-log-cleanup: guest handles are closed by their owner, once (never opened, half started, repeated, at the same time, reused numbers, references)', 'handle_ownership', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161-log-cleanup: counterproof: closing a handle that was never opened is caught', 'handle_ownership --defect=invalid-handle-close', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161-log-cleanup: counterproof: a handle closed twice is caught', 'handle_ownership --defect=double-handle-close', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161-log-cleanup: counterproof: closing the handle of another object is caught', 'handle_ownership --defect=reused-handle-closed', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161-log-cleanup: counterproof: a handle that stays open is caught', 'handle_ownership --defect=valid-handle-leaked', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161-log-cleanup: counterproof: an object that goes while it is in use is caught', 'handle_ownership --defect=stale-runtime-reference', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161-log-cleanup: counterproof: a failed close without a warning is caught', 'handle_ownership --defect=failed-close-hidden', 'Core runtime', 'Hooks and patches'),
    @('rexglue-0161-log-cleanup: controller mappings: SDL''s own list, the optional file and the player''s own mapping (Unicode, spaces, damaged, missing, unreadable, started again)', 'controller_mappings', 'Core runtime', 'Launcher controls'),
    @('rexglue-0161-log-cleanup: counterproof: a mappings file that is gone is caught', 'controller_mappings --defect=controller-db-missing', 'Core runtime', 'Launcher controls'),
    @('rexglue-0161-log-cleanup: counterproof: a mappings file without mappings is caught', 'controller_mappings --defect=controller-db-invalid', 'Core runtime', 'Launcher controls'),
    @('rexglue-0161-log-cleanup: counterproof: a player''s own mapping that is lost is caught', 'controller_mappings --defect=controller-mapping-lost', 'Core runtime', 'Launcher controls'),
    @('rexglue-0161-log-cleanup: counterproof: a warning about the optional file is caught', 'controller_mappings --defect=optional-file-warned', 'Core runtime', 'Launcher controls'),
    @('rexglue-0161-log-cleanup: counterproof: a file that cannot be read and is not reported is caught', 'controller_mappings --defect=failed-file-hidden', 'Core runtime', 'Launcher controls'),
    @('rexglue-0161-log-cleanup: counterproof: a fixture folder shared with another run is caught', 'controller_mappings --defect=shared-fixture-folder', 'Core runtime', 'Launcher controls'),
    @('rexglue-0161-log-cleanup: counterproof: a warning in the middle of the run is caught', 'dispatch_shutdown --defect=unexpected-warning', 'Core runtime'),
    @('rexglue-0161-log-cleanup: counterproof: an error in the middle of the run is caught', 'dispatch_shutdown --defect=unexpected-error', 'Core runtime'),
    @('rexglue-0161-log-cleanup: counterproof: a runtime that initializes twice is caught', 'dispatch_shutdown --defect=initialized-twice', 'Core runtime'),
    @('rexglue-0161-log-cleanup: counterproof: a runtime that is not unloaded is caught', 'dispatch_shutdown --defect=unload-skipped', 'Core runtime'),
    @('rexglue-0161-log-cleanup: counterproof: resources left in every cycle are caught', 'dispatch_shutdown --defect=handles-left', 'Core runtime'),
    @('rexglue-0161-log-cleanup: counterproof: a line in the report for every start is caught', 'dispatch_shutdown --defect=every-line-reported', 'Core runtime'),
    @('issue 22: stereo output (channels, volume, continuity, device loss)', 'audio_output stereo', 'Core runtime'),
    @('issue 22: 5.1 output (channels, volume, continuity, device loss)', 'audio_output surround', 'Core runtime'),
    @('issue 22: the SDL3 driver plays without a sound card', 'audio_output sdl3', 'Core runtime', 'Hooks and patches'),
    @('issue 22: wrong sides, levels, repeats and gaps are caught', 'audio_output mutations', 'Core runtime'),
    @('issue 22: channels of every SDL backend and output (scripted)', 'audio_driver scripted', 'Core runtime', 'Hooks and patches', 'Windows platform paths', 'Linux platform paths'),
    @('issue 22 counterproof: channels without patch 0079 (scripted)', 'audio_driver_without_0079 scripted', 'Core runtime', 'Hooks and patches'),
    @('SSF2-8DAU7J: the log has the audio output every time it opens', 'audio_driver described', 'Core runtime', 'Hooks and patches', 'Windows platform paths', 'Linux platform paths'),
    @('SSF2-8DAU7J: counterproof: the audio line without patch 0082', 'audio_driver_without_0082 described', 'Core runtime', 'Hooks and patches'),
    @('issue 22: XMA context, every order of title and decoder', 'xma_context', 'Core runtime', 'Hooks and patches'),
    @('issue 22 counterproof: XMA context without patch 0077', 'xma_context_without_0077', 'Core runtime', 'Hooks and patches'),
    @('issue 22: audio worker wakeups, recovery and stop without a device', 'audio_worker', 'Core runtime', 'Hooks and patches'),
    @('issue 22 counterproof: audio worker without patch 0078', 'audio_worker_without_0078', 'Core runtime', 'Hooks and patches'),
    @('audio worker counterproof: a stream that stays open after the stop is caught', 'audio_worker_stream_left_open_mutant', 'Core runtime', 'Hooks and patches'),
    @('SSF2-CJUTR7: counterproof: audio worker without patch 0086', 'audio_worker_without_0086', 'Core runtime', 'Hooks and patches'),
    @('SSF2-CJUTR7: counterproof: a client called while it leaves is caught', 'audio_worker_called_while_leaving_mutant', 'Core runtime', 'Hooks and patches'),
    @('SSF2-CJUTR7: counterproof: a client that waits for its own callback is caught', 'audio_worker_waits_for_itself_mutant', 'Core runtime', 'Hooks and patches'),
    @('SSF2-CJUTR7: counterproof: a frame from a client that is gone, the crash of the report, is caught', 'audio_worker_gone_client_submits_mutant', 'Core runtime', 'Hooks and patches'),
    @('release-050-parity counterproof: one end signal for all audio clients, which leaves a thread waiting, is caught', 'audio_worker_one_signal_for_all_mutant', 'Core runtime', 'Hooks and patches'),
    @('release-050-parity: a crash report names the guest address and thread and nothing else', 'crash_address', 'Core runtime', 'Hooks and patches'),
    @('release-050-parity counterproof: a crash text that runs to the end of its buffer is caught', 'crash_address_whole_buffer_mutant', 'Core runtime', 'Hooks and patches'),
    @('SSF2-CJUTR7: where the runtime puts the threads of the game on 1 to 64 processors, and one warning', 'thread_processor', 'Core runtime', 'Hooks and patches'),
    @('SSF2-CJUTR7: counterproof: a warning with every GPU interrupt, as in 0.4.0, is caught', 'thread_processor_warning_every_call_mutant', 'Core runtime', 'Hooks and patches'),
    @('SSF2-CJUTR7: counterproof: threads bound to processors that do not exist are caught', 'thread_processor_binds_on_few_processors_mutant', 'Core runtime', 'Hooks and patches'),
    @('SSF2-CJUTR7: counterproof: a processor the game cannot read back is caught', 'thread_processor_processor_not_recorded_mutant', 'Core runtime', 'Hooks and patches'),
    @('SSF2-CJUTR7: what the log and a crash report say about the audio engine and the processors', 'audio_progress', 'Core runtime', 'Hooks and patches'),
    @('SSF2-CJUTR7: counterproof: an audio engine that stops without a line is caught', 'audio_progress_stall_unseen_mutant', 'Core runtime', 'Hooks and patches'),
    @('SSF2-CJUTR7: counterproof: a line with every frame is caught', 'audio_progress_line_every_frame_mutant', 'Core runtime', 'Hooks and patches'),
    @('SSF2-CJUTR7: counterproof: a paused game taken for a stall is caught', 'audio_progress_pause_taken_for_stall_mutant', 'Core runtime', 'Hooks and patches'),
    @('SSF2-CJUTR7: counterproof: stalls that fill the log are caught', 'audio_progress_stalls_without_limit_mutant', 'Core runtime', 'Hooks and patches'),
    @('SSF2-CJUTR7: counterproof: processors the game may not use counted as usable are caught', 'audio_progress_processors_all_usable_mutant', 'Core runtime', 'Hooks and patches')
)
# Timing, real sockets, devices, global state or a shared file: these never run beside another step.
$AloneSuites = @(
    'achievement', 'achievement_metadata', 'update', 'crash_report', 'crash_dump', 'lifecycle', 'launcher_lifecycle', 'unsafe_menus', 'unsafe_menus_defect', 'title_thread_shutdown', 'physical_heap_stress',
    'gpu_register_wake', 'gpu_fence_wait', 'input_source_latency', 'd3d12_transfer_short_circuit', 'd3d12_sampler_memo', 'd3d12_async_submission',
    'graphics_adapter', 'window_host', 'window_placement', 'dpi', 'netplay_online_game_socket', 'online_connection', 'relaunch',
    'log_path', 'log_filter', 'active_log', 'diagnostics', 'guest_clock', 'dispatch_shutdown', 'runtime_modules', 'log_digest', 'audio_output',
    'audio_driver', 'audio_worker', 'file_dialog', 'file_picker', 'launcher_host', 'launcher_process',
    'websocket_threads', 'websocket_threads_defect', 'websocket_winhttp', 'websocket_winhttp_defect', 'upnp_socket', 'upnp_socket_defect'
)

$Plan = [Collections.Generic.List[object]]::new()

function Add-Step($Step) {
    foreach ($area in $Step.Areas) {
        if ($Step.Platform -eq 'Windows' -and $Areas -notcontains $area -and $area -ne $CrossArea) { throw "test.ps1: unknown area '$area' for $($Step.Id)" }
    }
    if ($Timeout -and $Step.Stage -notin 'Windows build', 'Linux prepare', 'Linux gate process') { $Step.Timeout = $Timeout }
    $Plan.Add($Step)
}

# ---- Scripts, the online service and the scanner: no build needed ----------------------------------------------

$HasFile = { param($step) if (-not $step.File) { @{ Status = 'NOT RUN'; Detail = "$($step.Data.Tool) not found" } } }
$Scanner = Join-Path $PSScriptRoot 'find-missing-functions.py'

function Add-ScriptStep([string]$Id, [string]$Name, [string[]]$In, [string]$Script, [switch]$Alone) {
    Add-Step (New-ValidationStep -Id $Id -Name $Name -Stage 'Scripts and Worker' -Areas $In -File $Pwsh -Directory $Root -Timeout 900 -Alone:$Alone `
            -Arguments @('-NoProfile', '-NonInteractive', '-File', (Join-Path $PSScriptRoot $Script)) -Data @{ Requires = @() })
}

Add-ScriptStep 'windows/validation_runner' 'validation runner (run folders, statuses, filters, parallel steps, timeouts)' @('Validation runner') 'test-validation.ps1' -Alone

# What the runner does with the output of its steps, over a producer that is built from one source file.
function Add-LogStep([string]$Id, [string]$Name, [string[]]$Arguments, [int]$Limit = 900, [switch]$Alone) {
    $needs = @(if ($Id -ne 'producer') { 'windows/runner_log_producer' })
    Add-Step (New-ValidationStep -Id "windows/runner_log_$Id" -Name "runner output: $Name" -Stage 'Scripts and Worker' -Areas 'Validation runner' -Directory $Root -File $Pwsh `
            -Timeout $Limit -Alone:$Alone -Needs $needs -Data @{ Requires = $needs } `
            -Arguments (@('-NoProfile', '-NonInteractive', '-File', (Join-Path $PSScriptRoot 'test-runner-log.ps1')) + $Arguments))
}
Add-LogStep 'producer' 'build the producer of synthetic logs' @('-Build')
foreach ($case in @(
        @('reference', 'run_088 again, 20 times (15,000 lines, a plan of 1,700 steps, a slow terminal)', 20), @('streams', 'stdout and stderr at the same time, 10 times', 10),
        @('parallel', '1, 2, 4 and 8 loud steps at once, 10 times', 10), @('quick-end', 'a burst and the end right behind it, 10 times', 10),
        @('lines', 'every kind of line, writing and line end', 1), @('unicode', 'characters cut by the blocks', 1), @('last-line', 'the end of the output, exit codes and reports', 1),
        @('volume', '1 KB to 64 MB in bounded memory', 1), @('held-screen', 'a terminal that takes nothing', 1), @('slow-screen', 'a terminal that takes 10 to 250 ms for each text', 1),
        @('slots', 'short steps beside a loud one', 1), @('queue', 'lines the runner acts on', 1), @('limits', 'time limits', 1), @('held-pipe', 'a pipe somebody else holds', 1),
        @('orphans', 'descendants of a step that ran out of time', 1), @('disk', 'logs and reports that cannot be written', 1), @('captures', 'captures of the Linux gate', 1), @('old-session', 'a terminal that ran an earlier runner', 1),
        @('interrupt', 'Ctrl+C in seven situations, three times', 3), @('leaks', 'handles, threads and memory after many runs', 1), @('engine', 'the reading alone', 1))) {
    Add-LogStep $case[0] $case[1] @('-Scenario', $case[0], '-Repeat', "$($case[2])") -Alone:($case[0] -in 'volume', 'leaks')
}
$WindowsPowerShell = "$((Get-Command powershell.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1).Source)"
Add-Step (New-ValidationStep -Id 'windows/runner_log_engine_powershell51' -Name 'runner output: the reading alone, in Windows PowerShell 5.1' -Stage 'Scripts and Worker' `
        -Areas 'Validation runner' -File $WindowsPowerShell -Directory $Root -Timeout 300 -Needs 'windows/runner_log_producer' -Precheck $HasFile `
        -Data @{ Tool = 'powershell.exe'; Requires = @('windows/runner_log_producer') } `
        -Arguments @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $PSScriptRoot 'test-runner-log.ps1'), '-Scenario', 'engine'))
. (Join-Path $PSScriptRoot '_runner_log_defects.ps1')
foreach ($case in $RunnerLogDefects.Values) {
    Add-LogStep "defect_--defect=$($case.Name)" "counterproof: $($case.What) is caught" @('-Defect', $case.Name) -Alone:($case.Scenario -eq 'leaks')
}
if ($LogBenchmark) { Add-LogStep 'benchmark' 'times and memory for each volume, terminal and number of processes' @('-Benchmark') 3600 -Alone }

Add-Step (New-ValidationStep -Id 'windows/codegen_selftest' -Name 'codegen scanner self-test' -Stage 'Scripts and Worker' -Areas 'Core runtime' `
        -File $Python -Arguments @('-I', $Scanner, '--self-test') -Directory $Root -Timeout 900 -Precheck $HasFile -Data @{ Tool = 'python'; Requires = @() })
Add-Step (New-ValidationStep -Id 'windows/codegen_verify' -Name 'codegen scanner verify (TU023 image)' -Stage 'Scripts and Worker' `
        -Areas 'TU023', 'Hooks and patches' -File $Python -Arguments @('-I', $Scanner, '--verify') -Directory $Root -Timeout 900 -Data @{ Requires = @() } -Precheck {
        param($step)
        if (-not $step.File) { return @{ Status = 'NOT RUN'; Detail = 'python not found' } }
        if (-not (Test-Path (Join-Path $Root 'game\analysis\default.image.bin')) -or -not (Test-Path (Join-Path $Root 'out\codegen\tu\raw\sources.cmake'))) {
            return @{ Status = 'NOT RUN'; Detail = 'needs out\codegen\tu\raw and game\analysis\default.image.bin' }
        }
    })
Add-ScriptStep 'windows/guest_code' 'guest symbol prefix (base013_/tu023_)' @('Base013', 'TU023', 'Hooks and patches') 'test-guest-code.ps1'
Add-ScriptStep 'windows/rexglue_runtime' 'ReXGlue SDK rules (version, mixed or incomplete runtime, stock and stale modules, patch series, code generator)' @('Core runtime', 'Packaging structure', 'Hooks and patches') 'test-rexglue-runtime.ps1'
Add-ScriptStep 'windows/rexglue_counterproofs' 'ReXGlue SDK rules counterproofs (old, mixed and stock runtime, fingerprint, module, patches, generator, guest code)' @('Core runtime', 'Packaging structure', 'Hooks and patches') 'test-sdk-counterproofs.ps1'
Add-ScriptStep 'windows/rexglue_0161' 'rexglue-0161: the pinned generator, the game code of both images against 0.16.0, nothing of 0.16.0 accepted, and counterproofs' @('Core runtime', 'Base013', 'TU023', 'Hooks and patches') 'test-rexglue-0161.ps1'
Add-ScriptStep 'windows/release_check' 'release folder check cases' @('Packaging structure', 'Windows platform paths') 'test-release-check.ps1'
foreach ($case in @(
        @('', 'ZIP hash, manifest, sources of the commit, line endings'),
        @('sum_unchecked', 'counterproof: a wrong .sha256 that is accepted is caught'),
        @('manifest_unchecked', 'counterproof: a file that is not the built one is caught'),
        @('line_endings_are_changes', 'counterproof: a clean checkout called changed is caught'),
        @('added_source_unseen', 'counterproof: an uncommitted file nobody reports is caught'),
        @('change_unseen', 'counterproof: a changed source file nobody reports is caught'))) {
    $defect, $title = $case
    Add-Step (New-ValidationStep -Id "windows/package_security$(if ($defect) { "_--defect=$defect" })" -Name "release-050-package-security: $title" `
            -Stage 'Scripts and Worker' -Areas 'Packaging structure' -File $Pwsh -Directory $Root -Timeout 300 -Data @{ Requires = @() } `
            -Arguments (@('-NoProfile', '-NonInteractive', '-File', (Join-Path $PSScriptRoot 'test-package-security.ps1')) + @($defect | Where-Object { $_ })))
}
foreach ($case in @(
        @('', 'publication keeps the earlier package, records and documents name the current packages'),
        @('failure_not_undone', 'counterproof: a failed publication that loses the earlier package is caught'),
        @('cut_short_forgotten', 'counterproof: an earlier package lost after a run that was cut short is caught'),
        @('damaged_copy_published', 'counterproof: a damaged copy that is published is caught'),
        @('old_hash_in_documents', 'counterproof: a document that names an earlier package is caught'),
        @('other_manifest', 'counterproof: the manifest of another package is caught'),
        @('second_package_unseen', 'counterproof: a second package in a folder of dist is caught'))) {
    $defect, $title = $case
    Add-Step (New-ValidationStep -Id "windows/package_integrity$(if ($defect) { "_--defect=$defect" })" -Name "release-050-package-integrity: $title" `
            -Stage 'Scripts and Worker' -Areas 'Packaging structure' -File $Pwsh -Directory $Root -Timeout 300 -Data @{ Requires = @() } `
            -Arguments (@('-NoProfile', '-NonInteractive', '-File', (Join-Path $PSScriptRoot 'test-package-integrity.ps1')) + @($defect | Where-Object { $_ })))
}
Add-ScriptStep 'windows/character_packages_script' 'character packages (list, staging, consumers, release scripts, documents)' @('Packaging structure') 'test-character-packages.ps1'
Add-ScriptStep 'windows/online_instance' 'online instance script' @('Online protocol') 'test-online-instance.ps1'
Add-ScriptStep 'windows/online_instances' 'online-instances: two profiles, the official service, linked and held profiles, and which process is each player''s' @('Player Match', 'Online protocol', 'Saves / user data') 'test-online-instances.ps1'
foreach ($case in @(
        @('localhost_service', 'a game sent to a service of this PC'),
        @('shared_profile', 'two players on one profile'),
        @('identity_copied', 'the online identity of the main folder being copied'),
        @('same_controller', 'one controller given to two players'),
        @('linked_profile', 'a profile that is a link being used'),
        @('main_profile', 'the main user folder being used'),
        @('held_profile_opened', 'a second program on a profile in use'),
        @('other_process_taken', 'a process of someone else being taken for a player'),
        @('both_audible', 'both games heard when one was chosen'),
        @('other_program_selected', '-Stop reaching another program'),
        @('reused_pid_accepted', '-Stop reaching a process that took the id of a closed game'),
        @('player_ignored', 'an open game -Stop leaves alone'),
        @('repeat_has_effect', 'a repeated -Stop that still asks something to close'),
        @('wrong_target', '-Stop asking the wrong process to close'),
        @('forced_although_closed', 'a game that closed being ended by force'),
        @('failure_stops_the_rest', 'one game that cannot be closed leaving the other open'),
        @('left_open_reported_closed', 'a game still open reported as closed'),
        @('temporaries_kept', 'a test that leaves its temporary files behind'),
        @('persistent_as_temporary', 'a lasting file taken for a temporary one'))) {
    $defect, $title = $case
    Add-Step (New-ValidationStep -Id "windows/online_instances_$defect" -Name "online-instances: counterproof: $title is caught" `
            -Stage 'Scripts and Worker' -Areas 'Player Match', 'Online protocol', 'Saves / user data' -File $Pwsh -Directory $Root -Timeout 900 `
            -Arguments @('-NoProfile', '-NonInteractive', '-File', (Join-Path $PSScriptRoot 'test-online-instances.ps1'), '-Defect', $defect) -Data @{ Requires = @() })
}

Add-ScriptStep 'windows/worker_script' 'Worker deploy script (stand-in commands, nothing deployed)' @('Worker') 'test-worker-script.ps1'

function Add-NodeStep([string]$Id, [string]$Name, [string[]]$In, [string[]]$NodeArgs) {
    Add-Step (New-ValidationStep -Id $Id -Name $Name -Stage 'Scripts and Worker' -Areas $In -File $Node -Arguments $NodeArgs -Directory $Lobby `
            -Timeout 900 -Precheck $HasFile -Data @{ Tool = 'node'; Requires = @() })
}

Add-NodeStep 'windows/node_service' 'online service (Worker, Node)' @('Online protocol', 'Direct / Relay', 'Player Match', 'Multiple fights / matches', 'Online parity', 'Worker') @('--test', 'test/*.test.js')
Add-NodeStep 'windows/node_fights' 'fight telemetry (Worker, Node)' @('Fight telemetry', 'Worker', 'Online parity', 'Multiple fights / matches') @('--test', 'test/fights.test.js', 'test/wire.test.js')
Add-NodeStep 'windows/node_recent' 'recent matches (Worker, Node)' @('Recent matches', 'Worker') @('--test', 'test/recent.test.js')
Add-NodeStep 'windows/node_abuse' 'abuse protection (Worker, Node)' @('Abuse protection', 'Worker') @('--test', 'test/abuse.test.js')
Add-NodeStep 'windows/node_analytics' 'character and matchup analytics (Worker, Node)' @('Character analytics', 'Matchup analytics', 'Worker') @('--test', 'test/analytics.test.js')
Add-NodeStep 'windows/node_dashboard' 'dashboard (page and admin API, Node)' @('Dashboard', 'Worker') @('--test', 'test/dashboard.test.js', 'test/admin.test.js')
Add-NodeStep 'windows/node_reports' 'bug reports (protocol, answers, admin Bugs page, migrations, Node)' @('Dashboard', 'Worker', 'Online protocol') @('--test', 'test/incidents.test.js', 'test/report_feedback.test.js', 'test/admin_bugs.test.js', 'test/report_scope.test.js')
Add-NodeStep 'windows/node_report_counterproofs' 'bug report counterproofs (Worker and admin page, Node)' @('Dashboard', 'Worker') @('test/report_counterproofs.mjs')
Add-NodeStep 'windows/node_recovery' 'SSF2-9VLGXF: matches and invites over lost connections, their ends, both client versions and both services (Worker, Node)' @('Player Match', 'Online protocol', 'Online parity', 'Worker') @('--test', 'test/recovery.test.js', 'test/lobby.test.js', 'test/secret.test.js')
Add-NodeStep 'windows/node_recovery_counterproofs' 'SSF2-9VLGXF: counterproofs of the matches and invites of the Worker (Node)' @('Player Match', 'Worker') @('test/recovery_counterproofs.mjs')
Add-NodeStep 'windows/node_next_version' 'release-050-parity: this version beside 0.4.0 on both services (lobby, friends, counts, reports, Node)' @('Worker', 'Online protocol', 'Dashboard') @('--test', 'test/next_version.test.js')
Add-NodeStep 'windows/node_dumps' 'crash dumps (upload, limits, storage, migrations, admin download, Node)' @('Dashboard', 'Worker', 'Online protocol') @('--test', 'test/dumps.test.js')
foreach ($case in @(
        @('', 'a goodbye, the end of a process and the end of its output are told apart'),
        @('goodbye_taken_for_the_end', 'counterproof: a goodbye taken for the end of the game is caught'),
        @('held_output_unseen', 'counterproof: output that something still holds and nobody notices is caught'),
        @('held_output_taken_for_a_hang', 'counterproof: held output taken for a game that hangs is caught'))) {
    $defect, $title = $case
    Add-NodeStep "windows/player_ending$(if ($defect) { "_--defect=$defect" })" "release-050-final-recovery: $title" @('Validation runner', 'Player Match') `
        @(@((Join-Path $Root 'tests\player_ending_tests.mjs')) + @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" }))
}
foreach ($case in @(
        @('', 'a result is used again only while all it rests on is the same'),
        @('libraries_ignored', 'counterproof: a new runtime that keeps old results is caught'),
        @('source_reads_missed', 'counterproof: a source file a suite reads, and nobody counts, is caught'),
        @('names_alone_compared', 'counterproof: other contents under the same name are caught'),
        @('arguments_ignored', 'counterproof: another case of a suite taken for the same one is caught'),
        @('build_folder_taken_for_source', 'counterproof: a build that takes back results it has nothing to do with is caught'),
        @('change_during_run_unseen', 'counterproof: a file that changes while the steps run is caught'))) {
    $defect, $title = $case
    Add-NodeStep "windows/step_keys$(if ($defect) { "_--defect=$defect" })" "release-050-final-recovery: $title" @('Validation runner') `
        @(@((Join-Path $Root 'tests\step_keys_tests.mjs')) + @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" }))
}
Add-NodeStep 'windows/node_dump_counterproofs' 'crash dump counterproofs (Worker and admin page, Node)' @('Dashboard', 'Worker') @('test/dump_counterproofs.mjs')

# mutations.mjs edits sources in place and restores them itself; a killed run cannot, so the runner does.
$SnapshotMutated = {
    param($step)
    $step.Data.Sources = @{}
    foreach ($match in Select-String -LiteralPath (Join-Path $Lobby 'test\mutations.mjs') -Pattern "file:\s*'([^']+)'" -AllMatches) {
        foreach ($group in $match.Matches) {
            $path = Join-Path $Root $group.Groups[1].Value
            if (Test-Path -LiteralPath $path) { $step.Data.Sources[$path] = [IO.File]::ReadAllBytes($path) }
        }
    }
}
$RestoreMutated = {
    param($step, $status)
    if ($status -notin 'TIMEOUT', 'CRASH', 'NOT RUN' -or -not $step.Data.Sources) { return }
    foreach ($path in $step.Data.Sources.Keys) {
        $now = [IO.File]::ReadAllBytes($path)
        if ([Linq.Enumerable]::SequenceEqual([byte[]]$now, [byte[]]$step.Data.Sources[$path])) { continue }
        $kept = Join-Path $script:Run.Directory "mutated-$(Split-Path $path -Leaf)"
        [IO.File]::WriteAllBytes($kept, $now)
        [IO.File]::WriteAllBytes($path, $step.Data.Sources[$path])
        $script:Run.Header.Add("Restored: $path after the interrupted mutation run (mutated copy: $kept)")
    }
}
foreach ($mutation in @(
        @('windows/mutations_node', 'fight telemetry mutations (Worker and dashboard)', 'node', @('Fight telemetry', 'Worker', 'Dashboard', 'Recent matches')),
        @('windows/mutations_cpp', 'fight telemetry mutations (client, C++ compiler)', 'cpp', @('Fight telemetry', 'Base013', 'TU023')))) {
    Add-Step (New-ValidationStep -Id $mutation[0] -Name $mutation[1] -Stage 'Scripts and Worker' -Areas $mutation[3] -File $Node -Alone `
            -Arguments @('test/mutations.mjs', $mutation[2]) -Directory $Lobby -Timeout 1800 -Precheck $HasFile -OnStart $SnapshotMutated `
            -OnStop $RestoreMutated -Data @{ Tool = 'node'; Requires = @() })
}

# ---- Windows build and C++ suites ------------------------------------------------------------------------------

$RuntimeLayout = Get-RuntimeLayout $Config $Root
$BuildData = @{ Requires = @(); Compiled = $false; BadRuntime = $false; Ninja = ''; Ready = @{}; Targets = @('ssf2t_runtime_tests') }

$PrepareBuild = {
    param($step)
    $problems = @(Test-PatchedRuntime $RuntimeLayout)
    if ($problems.Count) { return @{ Status = 'FAIL'; Detail = "tools\rexglue does not hold the patched runtime; run tools\build.ps1 first ($($problems -join '; '))" } }
    if (-not (Test-Path (Join-Path $BuildDir 'build.ninja'))) { return @{ Status = 'FAIL'; Detail = "$BuildDir is not configured; run tools\build.ps1 first" } }
    if (-not (Select-String -Path (Join-Path $BuildDir 'CMakeCache.txt') -SimpleMatch "CMAKE_BUILD_TYPE:STRING=$Config" -Quiet)) {
        return @{ Status = 'FAIL'; Detail = "$BuildDir is not a $Config build (use -Config or -BuildDir)" }
    }
    $savedEnv = [Environment]::GetEnvironmentVariables()
    try {
        $vsRoot = Get-VisualStudioRoot
        $vsDevCmd = Join-Path $vsRoot 'Common7\Tools\VsDevCmd.bat'
        $llvmBin = Join-Path $vsRoot 'VC\Tools\Llvm\x64\bin'
        $cmakeBin = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'
        $ninjaBin = Join-Path $vsRoot 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja'
        foreach ($tool in @($vsDevCmd, (Join-Path $llvmBin 'clang++.exe'), (Join-Path $cmakeBin 'cmake.exe'), (Join-Path $ninjaBin 'ninja.exe'))) {
            if (-not (Test-Path $tool)) { return @{ Status = 'FAIL'; Detail = "Required tool not found: $tool" } }
        }
        $env:PATH = (($env:PATH -split ';') | Where-Object { $_ -and $_ -notmatch '\\msys64\\' }) -join ';'
        $env:PATH = "$env:PATH;$(Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer')"
        foreach ($line in (cmd.exe /c "`"$vsDevCmd`" -arch=x64 -host_arch=x64 -no_logo >nul && set")) {
            if ($line -match '^([^=]+)=(.*)$') { Set-Item -Path "Env:$($Matches[1])" -Value $Matches[2] }
        }
        if (-not $env:VCToolsVersion) { return @{ Status = 'FAIL'; Detail = 'VsDevCmd.bat did not set up the x64 environment' } }
        $env:PATH = "$llvmBin;$cmakeBin;$ninjaBin;$env:PATH"
        $step.Environment = [Environment]::GetEnvironmentVariables()
        $script:Run.Header.Add("Compiler: $((& (Join-Path $llvmBin 'clang++.exe') --version | Select-Object -First 1)), MSVC $env:VCToolsVersion")
    } finally {
        foreach ($name in @([Environment]::GetEnvironmentVariables().Keys)) {
            if (-not $savedEnv.Contains($name)) { Remove-Item "Env:$name" }
        }
        foreach ($name in $savedEnv.Keys) { Set-Item "Env:$name" $savedEnv[$name] }
    }
    $step.File = Join-Path $cmakeBin 'cmake.exe'
    $step.Arguments = @('--build', $BuildDir, '--target') + $step.Data.Targets
    if ($JobsGiven) { $step.Arguments += @('--parallel', "$JobCount") }
    $step.Arguments += @('--', '-k', '0')
    $step.Data.Ninja = Join-Path $ninjaBin 'ninja.exe'
    $step.Data.Compiled = $true
}
$CheckRuntime = {
    param($step, $status)
    if ($status -ne 'PASS') { return }
    $wrong = @(Get-RuntimeDllNames $RuntimeLayout | Where-Object {
            $dll = Join-Path $BuildDir $_
            -not (Test-Path -LiteralPath $dll -PathType Leaf) -or (Get-FileSha256 $dll) -ne (Get-FileSha256 (Join-Path $RuntimeLayout.SdkDir "bin\$_"))
        }) + @(Get-ForeignRuntimeDlls $RuntimeLayout $BuildDir)
    if ($wrong.Count) {
        $step.Data.BadRuntime = $true
        return @{ Status = 'FAIL'; Detail = "$BuildDir does not hold exactly the patched $Config runtime: $($wrong -join ', ')" }
    }
}

# After a failed build ninja says which programs are up to date. Two edges always run and are set apart: the one that
# renews ninja's own file, and the check of the generated code, which then has to pass.
function Test-ProgramReady($Build, [string]$Program) {
    if (-not $Build.Data.Ready.ContainsKey($Program)) {
        $ninja, $manifest, $renewal = $Build.Data.Ninja, (Join-Path $script:Run.Directory 'ready.ninja'), $false
        [IO.File]::WriteAllLines($manifest, [string[]]@(foreach ($line in [IO.File]::ReadLines((Join-Path $BuildDir 'build.ninja'))) {
                    $renewal = $line.StartsWith('build build.ninja') -or ($renewal -and $line.StartsWith(' '))
                    if (-not $renewal) { $line }
                }))
        $pending = @(& $ninja -C $BuildDir -f $manifest -n $Program 2>&1 | ForEach-Object { "$_" })
        $ready = -not $LASTEXITCODE -and -not @($pending | Where-Object { $_ -match '^\[' -and $_ -notmatch '\] Generated game code check$' }).Count
        if ($ready) {
            $null = & $ninja -C $BuildDir -f $manifest $Program 2>&1
            $ready = -not $LASTEXITCODE
        }
        $Build.Data.Ready[$Program] = $ready
    }
    return $Build.Data.Ready[$Program]
}

function Get-BuildBlock([string]$Target) {
    $build = $script:Run.Steps['windows/build']
    if ($build.Status -eq 'PASS') { return }
    if ($build.Data.Compiled -and -not $build.Data.BadRuntime -and (Test-ProgramReady $build "$Target.exe")) { return }
    return @{ Status = 'BLOCKED'; Detail = "windows/build is $($build.Status): $($build.Detail)" }
}

$SuiteReady = {
    param($step)
    $block = Get-BuildBlock $step.Data.Target
    if ($block) { return $block }
    if (-not (Test-Path -LiteralPath $step.File)) { return @{ Status = 'FAIL'; Detail = "$($step.File) was not built" } }
}

function New-SuiteStep([string]$Id, [string]$Name, [string[]]$In, [string]$Target, [string[]]$SuiteArgs = @(), [string]$Stage = 'Windows suites',
    [switch]$Alone, [scriptblock]$Precheck = $SuiteReady, [scriptblock]$OnStart, [scriptblock]$OnStop, [scriptblock]$OnLine, [string]$Lane) {
    New-ValidationStep -Id $Id -Name $Name -Stage $Stage -Areas $In -File (Join-Path $BuildDir "$Target.exe") -Arguments $SuiteArgs `
        -Directory $Root -Alone:$Alone -Lane $Lane -Precheck $Precheck -OnStart $OnStart -OnStop $OnStop -OnLine $OnLine `
        -Data @{ Target = $Target; Requires = @('windows/build'); Targets = @{} }
}

# The global feature parity suite prints one "TARGET <platform>/<build> PASS|FAIL <features>" line per target.
$CollectTargets = { param($line, $step) if ($line -match '^TARGET (\S+) (PASS|FAIL) ') { $step.Data.Targets[$Matches[1]] = $Matches[2] } }
$RequireTargets = {
    param($step, $status)
    if ($status -ne 'PASS') { return }
    $missing = @($TargetAreas.Keys | Where-Object { $step.Data.Targets[$_] -ne 'PASS' })
    if ($missing.Count) { return @{ Status = 'FAIL'; Detail = "a feature is missing on $($missing -join ', ')" } }
}

Add-Step (New-ValidationStep -Id 'windows/build' -Name 'build the C++ suites' -Stage 'Windows build' -Areas 'Core runtime' -File 'cmake' `
        -Directory $Root -Alone -Timeout 3600 -Precheck $PrepareBuild -OnStop $CheckRuntime -Data $BuildData)

foreach ($suite in $Suites) {
    $name, $mode = $suite[1] -split ' ', 2
    $bare = $name.TrimEnd('!')
    $target = if ($name.EndsWith('!')) { "ssf2t_$bare" } else { "ssf2t_${bare}_tests" }
    $hooks = if ($bare -eq 'global_feature_parity') { @{ OnLine = $CollectTargets; OnStop = $RequireTargets } } else { @{} }
    Add-Step (New-SuiteStep -Id "windows/$bare$(if ($mode) { "_$mode" })" -Name $suite[0] -In $suite[2..($suite.Count - 1)] -Target $target `
            -SuiteArgs @($mode | Where-Object { $_ }) -Alone:($AloneSuites -contains $bare) @hooks)
}

# ---- Clipboard, updater and the local lobby --------------------------------------------------------------------

$UpdaterStage = 'Windows updater and online'
Add-Step (New-SuiteStep -Id 'windows/clipboard' -Name 'clipboard (Win32)' -In 'Windows platform paths', 'Online protocol' `
        -Target 'ssf2t_clipboard_tests' -Stage $UpdaterStage -Alone)
Add-Step (New-SuiteStep -Id 'windows/update_helper' -Name 'updater helper' -In 'Updates', 'Windows platform paths', 'Saves / user data' `
        -Target 'ssf2t_update_helper_tests' -Stage $UpdaterStage -Alone)

$ReleaseUpdaterDir = Join-Path $BuildDir 'trg-updater-clang64'
$ReleaseUpdater = Join-Path $ReleaseUpdaterDir 'trg-updater.exe'
Add-Step (New-ValidationStep -Id 'windows/release_updater_build' -Name 'release update helper build (MSYS2 CLANG64, rebuilt when missing or stale)' `
        -Stage $UpdaterStage -Areas 'Updates', 'Packaging structure' -File $Pwsh -Alone -Timeout 1800 -Directory $Root -Data @{ Requires = @() } `
        -Arguments @('-NoProfile', '-NonInteractive', '-File', (Join-Path $PSScriptRoot 'build-updater.ps1'), '-OutDir', $ReleaseUpdaterDir) -Precheck {
        param($step)
        if (-not (Test-Path -LiteralPath $ReleaseUpdater)) { return }
        $sources = @(Get-ChildItem -LiteralPath (Join-Path $Root 'src\updater') -File | Where-Object Extension -in '.cpp', '.h') +
            @(Get-Item -LiteralPath (Join-Path $Root 'CMakeLists.txt'), (Join-Path $PSScriptRoot 'build-updater.ps1'))
        if ((Get-Item -LiteralPath $ReleaseUpdater).LastWriteTimeUtc -ge ($sources | Measure-Object LastWriteTimeUtc -Maximum).Maximum) {
            return @{ Status = 'PASS'; Detail = 'the release helper is current' }
        }
    })
$releaseHelper = New-SuiteStep -Id 'windows/update_helper_release' -Name 'updater helper (release CLANG64 build)' -In 'Updates', 'Packaging structure' `
    -Target 'ssf2t_update_helper_tests' -SuiteArgs @($ReleaseUpdater) -Stage $UpdaterStage -Alone
$releaseHelper.Needs = @('windows/release_updater_build')
$releaseHelper.Data.Requires = @('windows/build', 'windows/release_updater_build')
Add-Step $releaseHelper

$StartLobby = {
    param($step)
    $port = 18000 + (Get-Random -Maximum 2000)
    $log = [IO.Path]::ChangeExtension($step.Log, '.lobby.log')
    $server = Start-Process -FilePath $Node -PassThru -NoNewWindow -RedirectStandardOutput $log -RedirectStandardError "$log.err" `
        -ArgumentList @("`"$(Join-Path $Lobby 'local\server.js')`"", '--host', '127.0.0.1', '--port', "$port", '--db', ':memory:')
    $step.Data.Server = $server
    $listening = $false
    for ($i = 0; $i -lt 100 -and -not $listening -and -not $server.HasExited; $i++) {
        try { ([Net.Sockets.TcpClient]::new('127.0.0.1', $port)).Close(); $listening = $true } catch { Start-Sleep -Milliseconds 100 }
    }
    if (-not $listening) { throw "the local lobby did not start (see $log.err)" }
    return @{ SSF2T_LOBBY_TEST_URL = "ws://127.0.0.1:$port/" }
}
$StopLobby = {
    param($step)
    if ($step.Data.Server -and -not $step.Data.Server.HasExited) { Stop-Process -Id $step.Data.Server.Id -Force -ErrorAction SilentlyContinue }
}
Add-Step (New-SuiteStep -Id 'windows/online_integration' -Name 'online integration (C++ client against the local lobby)' `
        -In 'Online protocol', 'Direct / Relay', 'Player Match', 'Multiple fights / matches' -Target 'ssf2t_online_integration_tests' `
        -Stage $UpdaterStage -Alone -OnStart $StartLobby -OnStop $StopLobby -Precheck {
        param($step)
        if (-not $Node) { return @{ Status = 'NOT RUN'; Detail = 'node not found' } }
        & $SuiteReady $step
    })

# Bug report SSF2-9VLGXF: two services, sockets and sessions with simulated routers, on loopback only.
foreach ($case in @(
        @('', 'two friends from the invite to the fight (every kind of router, the relay, invites, lost connections, rematches)'),
        @('relay_never_chosen', 'counterproof: a match that never falls back to the relay is caught'),
        @('stun_taken_for_path', 'counterproof: a STUN answer taken for a path to the friend is caught'),
        @('only_one_on_relay', 'counterproof: a relay only one of the two players uses is caught'),
        @('old_session_reused', 'counterproof: a new match on the session of the last one is caught'),
        @('peer_leave_ignored', 'counterproof: a friend who left and still holds the player is caught'),
        @('starts_alone', 'counterproof: a fight that starts before the other player is ready is caught'),
        @('inputs_not_sent', 'counterproof: buttons that never reach the friend are caught'),
        @('lobby_not_found_again', 'counterproof: an Online Match lost with its first failed connection is caught'),
        @('declined_invite_stays', 'counterproof: a declined invite that stays is caught'),
        @('invite_used_twice', 'counterproof: an accepted invite that can be used again is caught'),
        @('repeated_invite_kept', 'counterproof: an invite listed twice is caught'),
        @('new_invite_dropped', 'counterproof: an accepted invite lost to another match is caught'),
        @('join_outlives_lobby', 'counterproof: a match that opens after the player left is caught'),
        @('cancelled_match_opens', 'counterproof: a match of a cancelled Online Match is caught'))) {
    $defect, $title = $case
    Add-Step (New-SuiteStep -Id "windows/friend_match$(if ($defect) { "_defect_--defect=$defect" })" -Name "SSF2-9VLGXF: $title" `
            -In 'Player Match', 'Direct / Relay', 'Online protocol', 'Multiple fights / matches' `
            -Target $(if ($defect) { 'ssf2t_friend_match_defect_tests' } else { 'ssf2t_friend_match_tests' }) `
            -SuiteArgs @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" }) `
            -Stage $UpdaterStage -Lane 'friends' -OnStart $StartLobby -OnStop $StopLobby -Precheck {
            param($step)
            if (-not $Node) { return @{ Status = 'NOT RUN'; Detail = 'node not found' } }
            & $SuiteReady $step
        })
}

# The UDP ports of two test instances on one PC (tools/online-instances.ps1).
foreach ($case in @(
        @('', 'two instances take their own ports, a spare one when both are held, and report the one they hold'),
        @('spare_port_off', 'counterproof: an instance left without a port while both usual ones are held is caught'),
        @('normal_takes_spare', 'counterproof: normal play that leaves its two ports is caught'),
        @('wrong_port_told', 'counterproof: a reported port that is not the held one is caught'),
        @('port_shared', 'counterproof: a held port that another program can share is caught'),
        @('port_kept', 'counterproof: a closed game that keeps its UDP port is caught'))) {
    $defect, $title = $case
    $suite = if ($defect) { 'instance_port_defect' } else { 'instance_port' }
    Add-Step (New-SuiteStep -Id "windows/$suite$(if ($defect) { "_--defect=$defect" })" -Name "online-instances: $title" `
            -In 'Player Match', 'Direct / Relay', 'Online protocol' -Target "ssf2t_${suite}_tests" `
            -SuiteArgs @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" }) -Alone)
}

# From one program of a player to the next: real processes with the port's own locks, sockets and controllers.
foreach ($case in @(
        @('', 'a player''s controller, UDP port, profile and logs from the launcher to the game and back, killed, failed and started twice'),
        @('controller_kept', 'counterproof: a program that keeps its controller from the next one is caught'),
        @('does_not_wait', 'counterproof: a program that does not wait for the one before it is caught'),
        @('controller_lost', 'counterproof: a controller lost when the next program does not start is caught'))) {
    $defect, $title = $case
    $suite = if ($defect) { 'local_handover_defect' } else { 'local_handover' }
    Add-Step (New-SuiteStep -Id "windows/$suite$(if ($defect) { "_--defect=$defect" })" -Name "online-instances: $title" `
            -In 'Launcher controls', 'Player Match', 'Core runtime' -Target "ssf2t_${suite}_tests" `
            -SuiteArgs @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" }) -Alone)
}

# The same friends against a lobby whose clock and life the suite controls.
$StartMatchLobby = {
    param($step)
    $port = 20000 + 2 * (Get-Random -Maximum 1000)
    $log = [IO.Path]::ChangeExtension($step.Log, '.lobby.log')
    $server = Start-Process -FilePath $Node -PassThru -NoNewWindow -RedirectStandardOutput $log -RedirectStandardError "$log.err" `
        -ArgumentList @("`"$(Join-Path $Root 'tests\match_lobby.mjs')`"", '--port', "$port", '--control', "$($port + 1)", '--service', $step.Data.Service)
    $step.Data.Server = $server
    $listening = $false
    for ($i = 0; $i -lt 100 -and -not $listening -and -not $server.HasExited; $i++) {
        try { ([Net.Sockets.TcpClient]::new('127.0.0.1', $port + 1)).Close(); $listening = $true } catch { Start-Sleep -Milliseconds 100 }
    }
    if (-not $listening) { throw "the local lobby did not start (see $log.err)" }
    return @{ SSF2T_LOBBY_TEST_URL = "ws://127.0.0.1:$port/"; SSF2T_LOBBY_TEST_CONTROL = "ws://127.0.0.1:$($port + 1)/" }
}
# What the client does alone for a service that recovers nothing.
$ForPublicService = 'invite_lost_on_reconnect', 'busy_is_final', 'accepted_invite_expires'
foreach ($case in @(
        @('', 'invites that cross, come late, twice or too late, a service that stops, and a second lobby at once'),
        @('crossed_invites_lost', 'counterproof: two friends who accept each other at once and never play are caught'),
        @('reserved_match_left', 'counterproof: the match of two crossed invites, left at once, is caught'),
        @('match_opens_twice', 'counterproof: a match that opens twice is caught'),
        @('invite_lost_on_reconnect', 'counterproof: a good invite lost with the connection is caught'),
        @('declined_invite_returns', 'counterproof: a declined invite that returns is caught'),
        @('join_lost_with_connection', 'counterproof: an accepted invite lost with the connection is caught'),
        @('old_lobby_answers', 'counterproof: a lobby the player left that answers for the next one is caught'),
        @('busy_is_final', 'counterproof: a player who stays busy after leaving a lobby is caught'),
        @('seat_never_left', 'counterproof: a match left while the service was away, and never given up, is caught'),
        @('accepted_invite_expires', 'counterproof: an accepted invite that expires is caught'),
        @('expired_invite_accepted', 'counterproof: an expired invite that is accepted is caught'),
        @('old_answer_ends_new_invite', 'counterproof: an old answer that ends a new invite is caught'),
        @('old_event_ends_new_match', 'counterproof: an old event that ends a new match is caught'),
        @('connection_outlives_player', 'counterproof: a connection that outlives its player is caught'),
        @('match_not_recovered', 'counterproof: a match that is not found again after a reconnection is caught'),
        @('run_not_named', 'counterproof: an Online Match lost with the connection of its host is caught'),
        @('closed_room_returns', 'counterproof: a closed Online Match that returns is caught'),
        @('end_not_told', 'counterproof: an invite that ends without a word is caught'),
        @('old_end_told', 'counterproof: the end of an old invite told in a new Online Match is caught'),
        @('', 'the same friends against the public service of 0.4.0', '_0_4_0'))) {
    $defect, $title, $old = $case
    $friends = (New-SuiteStep -Id "windows/friend_invite$old$(if ($defect) { "_defect_--defect=$defect" })" -Name "SSF2-9VLGXF: $title" `
            -In 'Player Match', 'Direct / Relay', 'Online protocol', 'Multiple fights / matches' `
            -Target $(if ($defect) { 'ssf2t_friend_invite_defect_tests' } else { 'ssf2t_friend_invite_tests' }) `
            -SuiteArgs @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" }) `
            -Stage $UpdaterStage -Lane 'friends' -OnStart $StartMatchLobby -OnStop $StopLobby -Precheck {
            param($step)
            if (-not $Node) { return @{ Status = 'NOT RUN'; Detail = 'node not found' } }
            & $SuiteReady $step
        })
    $friends.Data.Service = if ($old -or $defect -in $ForPublicService) { '0.4.0' } else { 'current' }
    Add-Step $friends
}

# Two processes of the recompiled game in one online match, which tests/fight_match.mjs plays and compares.
$PlayersReady = {
    param($step)
    if (-not $Node) { return @{ Status = 'NOT RUN'; Detail = 'node not found' } }
    $block = Get-BuildBlock $step.Data.Target
    if ($block) { return $block }
    if (-not (Test-Path -LiteralPath $step.Data.Player)) { return @{ Status = 'FAIL'; Detail = "$($step.Data.Player) was not built" } }
}
function New-FightMatchStep([string]$Id, [string]$Name, [string[]]$In, [string]$Image, [string[]]$What, [string]$Stage = $UpdaterStage,
    [string]$Target = 'ssf2t_fight_player', [scriptblock]$OnStart) {
    $player = Join-Path $BuildDir "$Target.exe"
    # Each run has its own lobby, ports and folders, in WSL too. A game keeps a processor busy.
    New-ValidationStep -Id $Id -Name "SSF2-9VLGXF: $Name" -Stage $Stage -Areas $In -File $Node -Directory $Root -Weight 2 -Timeout 900 `
        -Arguments (@((Join-Path $Root 'tests\fight_match.mjs'), '--image', $Image, '--player', $player) + $What) `
        -Precheck $PlayersReady -OnStart $OnStart -Data @{ Target = $Target; Player = $player; Requires = @('windows/build'); Targets = @{} }
}
$EveningTitle = 'rematches, an invite declined, one cancelled, a game that dies, and nothing left of any of them'
foreach ($image in 'base013', 'tu023') {
    $buildArea = if ($image -eq 'tu023') { 'TU023' } else { 'Base013' }
    foreach ($case in @(
            @('direct', 'whole matches over UDP: rounds, a knockout, two rematches, back to the lobby, the other player hosts'),
            @('delays', 'the same fight on both sides 1, 4 and 8 frames apart, a guessed knockout taken back'),
            @('rough', 'jitter, lost and repeated datagrams, a connection that stops and returns, and one that does not'),
            @('transports', 'the PC of the report, double and carrier-grade NAT, no answer, no UDP, the relay'),
            @('stability', 'matches one after another, the service stops, a game is killed, games closed at any moment'),
            @('natural', 'a fight nobody interferes with, from full health to a knockout'),
            @('evening', $EveningTitle),
            @('record', 'results guessed eight frames ahead and taken back, and one record of every match'),
            @('resources', 'memory, threads, handles and the rows of the service after many matches'))) {
        $scenario, $title = $case
        Add-Step (New-FightMatchStep -Id "windows/fight_match_${image}_$scenario" -Name "two recompiled games: $title ($image)" `
                -In $buildArea, 'Player Match', 'Direct / Relay', 'Rollback', 'Multiple fights / matches' -Image $image -What '--scenario', $scenario)
    }
}
foreach ($case in @(
        @('one_never_starts', 'a fight that starts for one player alone'),
        @('transport_differs', 'a relay only one of the two games uses'),
        @('relay_ignored', 'a match without a connection that ignores the relay'),
        @('input_lost', 'an input that never reaches the other game'),
        @('input_applied_twice', 'an input that counts twice'),
        @('wrong_state_restored', 'a rollback to the wrong state'),
        @('last_fight_kept', 'a rematch that starts with the state of the last fight'),
        @('last_fight_played_again', 'inputs of the last fight played in the rematch'),
        @('report_differs', 'a winner the service hears wrong'),
        @('session_outlives_match', 'a session that goes on after its match'),
        @('natural_fight_helped', 'a fighter who gets health back'),
        @('predicted_result_kept', 'a guessed result kept in the record after the rollback'),
        @('rollback_buffers_pile_up', 'saved frames kept after their fight'))) {
    $defect, $title = $case
    foreach ($image in 'tu023', 'base013') {
        $buildArea = if ($image -eq 'tu023') { 'TU023' } else { 'Base013' }
        Add-Step (New-FightMatchStep -Id "windows/fight_match_${image}_$defect" -Name "counterproof: $title is caught ($image)" `
                -In $buildArea, 'Player Match', 'Direct / Relay', 'Rollback' -Image $image -What '--defect', $defect -Target 'ssf2t_fight_player_defect')
    }
}

# Two games that play from the lobby to the Results in the game's own menus, with real rollback, and back.
$ResultsTitle = 'from the lobby through the fight and its rollbacks to the Results, the rematch and the next match'
$ResultsDefects = 'results_guess_counted', 'results_for_the_loser', 'results_lobby_blocked', 'results_rematch_keeps_winner', 'results_session_outlives_match'
foreach ($image in 'base013', 'tu023') {
    $buildArea = if ($image -eq 'tu023') { 'TU023' } else { 'Base013' }
    foreach ($case in @(
            @('', 'ssf2t_results_match_player', '--scenario', 'results', "release-050-parity: two recompiled games: $ResultsTitle"),
            @('_defects', 'ssf2t_results_match_player_defect', '--defect', ($ResultsDefects -join ','),
                'release-050-parity counterproof: a guessed result, the wrong winner, a blocked lobby, an old winner and a session left behind are caught'),
            @('_original_moves', 'ssf2t_fight_player_defect', '--defect', 'original_moves,original_moves_violent',
                'release-050-parity counterproof: an extra fighter who plays the moves of the original is caught'))) {
        $suffix, $target, $kind, $what, $title = $case
        $match = New-FightMatchStep -Id "windows/results_match_$image$suffix" -Name '' `
            -In $buildArea, 'Player Match', 'Rollback', 'Multiple fights / matches' -Image $image -What $kind, $what -Target $target
        $match.Name = "$title ($image)"
        if ($suffix) { $match.Needs = @("windows/results_match_$image") }
        Add-Step $match
    }
}

# Evil Ryu and Violent Ken after different histories, and a match that a fault ends.
foreach ($image in 'base013', 'tu023') {
    $buildArea = if ($image -eq 'tu023') { 'TU023' } else { 'Base013' }
    foreach ($case in @(
            @('', '', 'pre-release-stability: Evil Ryu and Violent Ken in the same state whatever a player did before (histories, heaps, sides, styles, frames taken back)'),
            @('_work', '--work', 'pre-release-performance: what Evil Ryu and Violent Ken cost a frame, and no memory kept'),
            @('_addresses_from_heap', '--defect=addresses_from_heap', 'pre-release-stability counterproof: copies wherever the heap has room are caught'),
            @('_taken_memory_overwritten', '--defect=taken_memory_overwritten', 'pre-release-stability counterproof: copies over memory in use are caught'),
            @('_draws_follow_seed', '--defect=draws_follow_seed', 'pre-release-stability counterproof: random draws that follow the seed of the select are caught'),
            @('_trail_in_the_fight', '--defect=trail_in_the_fight', 'pre-release-stability counterproof: a fight that depends on the trail behind a fighter is caught'),
            @('_copy_too_long', '--defect=copy_too_long', 'pre-release-stability counterproof: a write past the copies is caught'),
            @('_rollback_forgets_moves', '--defect=rollback_forgets_moves', 'pre-release-stability counterproof: a rollback without the extra fighters'' moves is caught'),
            @('_memory_grows', '--defect=memory_grows', 'pre-release-performance counterproof: memory kept after every fight is caught'))) {
        $suffix, $mode, $title = $case
        $suite = 'secret_determinism'
        $target = if ($mode -like '--defect=*') { "ssf2t_${suite}_defect_tests" } else { "ssf2t_${suite}_tests" }
        $step = New-SuiteStep -Id "windows/secret_determinism_$image$suffix" -Name "$title ($image)" -In $buildArea, 'Rollback', 'Hooks and patches' `
            -Target $target -SuiteArgs (@($image) + @($mode | Where-Object { $_ })) -Alone:($mode -eq '--work')
        $step.Timeout = 1800
        Add-Step $step
    }
    foreach ($case in @(
            @('', 'pre-release-stability: the record of a match with Evil Ryu and Violent Ken, offline and in a session'),
            @('counted_without_the_game', 'pre-release-stability counterproof: a match counted that the game does not count is caught'),
            @('session_row_left', 'pre-release-stability counterproof: a win of an extra fighter left on his carrier''s row is caught'),
            @('winner_swapped', 'pre-release-stability counterproof: a win recorded for the loser is caught'),
            @('counted_twice', 'pre-release-stability counterproof: a match counted twice is caught'))) {
        $defect, $title = $case
        $suffix = if ($defect) { "_$defect" } else { '' }
        $suite = 'match_record'
        $target = if ($defect) { "ssf2t_${suite}_defect_tests" } else { "ssf2t_${suite}_tests" }
        Add-Step (New-SuiteStep -Id "windows/match_record_$image$suffix" -Name "$title ($image)" -In $buildArea, 'Hooks and patches' `
                -Target $target -SuiteArgs (@($image) + @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" })))
    }
    foreach ($case in @(
            @('', 'pre-release-stability: the buffer of a replaced text table goes back to the game, once'),
            @('original_left', 'pre-release-stability counterproof: a replaced text buffer that is kept is caught'),
            @('unchanged_given_back', 'pre-release-stability counterproof: a text buffer given back while the game reads it is caught'),
            @('copy_given_back', 'pre-release-stability counterproof: the wrong text buffer given back is caught'))) {
        $defect, $title = $case
        $suffix = if ($defect) { "_$defect" } else { '' }
        $suite = 'text_buffer'
        $target = if ($defect) { "ssf2t_${suite}_defect_tests" } else { "ssf2t_${suite}_tests" }
        Add-Step (New-SuiteStep -Id "windows/text_buffer_$image$suffix" -Name "$title ($image)" -In $buildArea, 'Hooks and patches' `
                -Target $target -SuiteArgs (@($image) + @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" })))
    }
    foreach ($case in @(
            @('', '--scenario', 'fault', 'ssf2t_fight_player', 'pre-release-stability: two recompiled games: a fight that breaks ends the match, and the next one plays'),
            @('_defect', '--defect', 'fault_keeps_match', 'ssf2t_fight_player_defect', 'pre-release-stability counterproof: a match kept after its fight broke is caught'))) {
        $suffix, $kind, $what, $target, $title = $case
        $step = New-FightMatchStep -Id "windows/pre_release_fault_$image$suffix" -Name '' -In $buildArea, 'Player Match', 'Rollback' -Image $image -What $kind, $what -Target $target
        $step.Name = "$title ($image)"
        Add-Step $step
    }
    foreach ($case in @(
            @('secrets', '--scenario', 'pre-release-stability: two recompiled games: Evil Ryu, Violent Ken and Akuma in whole matches after different histories'),
            @('endings', '--scenario', 'pre-release-stability: two recompiled games: a win on time, a draw, a double knockout, a super, and the match after them'),
            @('one_sided', '--scenario', 'pre-release-stability: two recompiled games: extra fighters only one player turned on or has'),
            @('refused', '--scenario', 'pre-release-stability: two recompiled games: a fight that cannot start ends for both, and the next match plays'),
            @('refusal_holds', '--defect', 'pre-release-stability counterproof: players held by a refused fight are caught'),
            @('different_start_accepted', '--defect', 'pre-release-stability counterproof: a fight from two different starts is caught'),
            @('time_over_reported_wrong', '--defect', 'pre-release-stability counterproof: a wrong winner after rounds that end on time is caught'),
            @('result_reported_twice', '--defect', 'pre-release-stability counterproof: a result the service hears twice is caught'),
            @('tables_differ', '--defect', 'pre-release-stability counterproof: move tables at another address in one of the games are caught'),
            @('identity_lost', '--defect', 'pre-release-stability counterproof: Evil Ryu reported as Ryu is caught'))) {
        $what, $kind, $title = $case
        $target = if ($kind -eq '--defect') { 'ssf2t_fight_player_defect' } else { 'ssf2t_fight_player' }
        $step = New-FightMatchStep -Id "windows/pre_release_match_${image}_$what" -Name '' -In $buildArea, 'Player Match', 'Rollback' -Image $image -What $kind, $what -Target $target
        $step.Name = "$title ($image)"
        Add-Step $step
    }
}

# The recompiled game code itself, with the port's hooks, against the local lobby; --defect runs reintroduce a
# regression and pass only when the checks catch it.
foreach ($image in 'base013', 'tu023') {
    $buildArea = if ($image -eq 'tu023') { 'TU023' } else { 'Base013' }
    Add-Step (New-SuiteStep -Id "windows/ssf2_9vlgxf_$image" -Name "SSF2-9VLGXF: the game's own lobbies after a failed match and a cancelled join ($image)" `
            -In $buildArea, 'Player Match', 'Direct / Relay', 'Online protocol' -Target 'ssf2t_online_access_tests' `
            -SuiteArgs @($image, '--report=SSF2-9VLGXF') -Stage $UpdaterStage -Alone -OnStart $StartLobby -OnStop $StopLobby -Precheck {
            param($step)
            if (-not $Node) { return @{ Status = 'NOT RUN'; Detail = 'node not found' } }
            & $SuiteReady $step
        })
    foreach ($case in @(
            @('', 'issues 19 and 26: licenses, menus, sign-in, matches and invites on the recompiled game'),
            @('license-from-settings-file', 'issues 19 and 26: the lost license of 0.4.0 is caught'),
            @('trial-always-full', 'issues 19 and 26: an unlocked trial is caught'))) {
        $defect, $title = $case
        Add-Step (New-SuiteStep -Id "windows/online_access_$image$(if ($defect) { "_$defect" })" -Name "$title ($image)" `
                -In $buildArea, 'Player Match', 'Direct / Relay', 'Online protocol', 'Settings' -Target 'ssf2t_online_access_tests' `
                -SuiteArgs (@($image) + @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" })) `
                -Stage $UpdaterStage -Alone -OnStart $StartLobby -OnStop $StopLobby -Precheck {
                param($step)
                if (-not $Node) { return @{ Status = 'NOT RUN'; Detail = 'node not found' } }
                & $SuiteReady $step
            })
    }
    foreach ($case in @(
            @('', 'purchase screen, refusals and invites never trap the player'),
            @('license-from-settings-file', 'the lost license of 0.4.0 is caught'))) {
        $defect, $title = $case
        Add-Step (New-SuiteStep -Id "windows/ssf2_28576y_$image$(if ($defect) { "_$defect" })" -Name "SSF2-28576Y: $title ($image)" `
                -In $buildArea, 'Player Match', 'Direct / Relay', 'Online protocol', 'Settings' -Target 'ssf2t_online_access_tests' `
                -SuiteArgs (@($image, '--report=SSF2-28576Y') + @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" })) `
                -Stage $UpdaterStage -Alone -OnStart $StartLobby -OnStop $StopLobby -Precheck {
                param($step)
                if (-not $Node) { return @{ Status = 'NOT RUN'; Detail = 'node not found' } }
                & $SuiteReady $step
            })
    }
    foreach ($case in @(
            @('menus', "the game's own menus with every button, device, refusal and invite, 600 frames after each dialog"),
            @('purchase-popup-returns', 'a purchase popup that returns is caught'),
            @('popup-returns-later', 'a popup that returns many frames later is caught'),
            @('back-ignored', 'a purchase screen that ignores B is caught'),
            @('error-not-handled', 'an error popup left pending is caught'),
            @('legitimate-error-suppressed', "one of the game's own errors kept from the player is caught"),
            @('held-button-reopens', 'a held button that opens the dialog again is caught'),
            @('refusal-outlives-reconnection', 'a refusal left over after the service is back is caught'),
            @('cancel-blocks-retry', 'a cancelled attempt that blocks the next one is caught'),
            @('refused-invite-stays', 'a refused invite that stays pending is caught'),
            @('new-invite-dropped', 'a new invite lost with the refused one is caught'))) {
        $defect, $title = $case
        Add-Step (New-SuiteStep -Id "windows/ssf2_28576y_${image}_$defect" -Name "SSF2-28576Y: $title ($image)" `
                -In $buildArea, 'Player Match', 'Hooks and patches' -Target 'ssf2t_menu_engine_tests' `
                -SuiteArgs (@($image) + @($defect | Where-Object { $_ -ne 'menus' } | ForEach-Object { "--defect=$_" })))
    }
    foreach ($case in @(
            @('purchase-flows-left', 'purchase flows left in the running menus are caught'),
            @('exit-still-sells', 'an Exit Game that opens the purchase screen is caught'),
            @('marketplace-after-sign-in', 'a Marketplace call after a good sign-in is caught'),
            @('online-error-sells', 'an online error shown as a purchase is caught'))) {
        $defect, $title = $case
        Add-Step (New-SuiteStep -Id "windows/ssf2_3hbc4r_${image}_$defect" -Name "SSF2-3HBC4R: $title ($image)" `
                -In $buildArea, 'Player Match', 'Hooks and patches' -Target 'ssf2t_menu_engine_tests' `
                -SuiteArgs @($image, "--defect=$defect"))
    }
    foreach ($case in @(
            @('menus', 'Y on the way online, the screen that lists what the full game adds, ten visits with each license'),
            @('news-popup-returns', 'a purchase popup after Y on that screen is caught'),
            @('news-returns', 'a Local Match that opens that screen again is caught'),
            @('online-stays-closed', 'an Online Match that stays closed after the service is back is caught'))) {
        $defect, $title = $case
        Add-Step (New-SuiteStep -Id "windows/ssf2_eu6ta6_${image}_$defect" -Name "SSF2-EU6TA6: $title ($image)" `
                -In $buildArea, 'Player Match', 'Hooks and patches' -Target 'ssf2t_menu_engine_tests' `
                -SuiteArgs @($image, $(if ($defect -eq 'menus') { '--report=SSF2-EU6TA6' } else { "--defect=$defect" })))
    }
    foreach ($case in @(
            @('menus', 'why each visit to Online Match ended, ten visits, a lost sign-in, the offer after an allowed sign-in'),
            @('offer-after-sign-in', 'an offer after an allowed sign-in is caught'),
            @('accepted-stays-closed', 'an allowed sign-in that never opens Online Match is caught'),
            @('live-ignored', 'an online service the menus ignore is caught'),
            @('returns-by-itself', 'an Online Match that closes by itself is caught'),
            @('return-reason-lost', 'a return without its reason in the log is caught'))) {
        $defect, $title = $case
        Add-Step (New-SuiteStep -Id "windows/ssf2_7365ls_${image}_$defect" -Name "SSF2-7365LS: $title ($image)" `
                -In $buildArea, 'Player Match', 'Hooks and patches' -Target 'ssf2t_menu_engine_tests' `
                -SuiteArgs @($image, $(if ($defect -eq 'menus') { '--report=SSF2-7365LS' } else { "--defect=$defect" })))
    }
    foreach ($case in @(
            @('menus', 'two players through the lobby, the match, the Results, the lobby and the next match'),
            @('results-ignored', 'a result the game does not count is caught'),
            @('result-twice', 'a result counted twice is caught'),
            @('wrong-winner', 'a result with the wrong winner is caught'),
            @('secret-lost', 'an extra fighter counted as his carrier is caught'),
            @('lobby-not-restored', 'Results that never lead back to the lobby are caught'),
            @('session-kept', 'a session left behind after leaving is caught'),
            @('rematch-keeps-state', 'a rematch that starts with the old winner is caught'),
            @('next-match-blocked', 'a next match that cannot start is caught'))) {
        $defect, $title = $case
        Add-Step (New-SuiteStep -Id "windows/results_lobby_${image}_$defect" -Name "release-050-parity: $title ($image)" `
                -In $buildArea, 'Player Match', 'Hooks and patches' -Target 'ssf2t_menu_engine_tests' `
                -SuiteArgs @($image, $(if ($defect -eq 'menus') { '--report=results' } else { "--defect=$defect" })))
    }
    foreach ($case in @(
            @('matches', 'matches the game fights in its own menus, up to the Results, the lobby and the next match'),
            @('results-ignored', 'a fought match the game does not count is caught'),
            @('wrong-winner', 'a fought match with the wrong winner is caught'),
            @('winner-stays', 'a winner screen that never ends is caught'),
            @('fade-kept', 'a rollback at the end of a match that leaves the fade behind is caught'))) {
        $defect, $title = $case
        $fight = New-SuiteStep -Id "windows/results_fight_${image}_$defect" -Name "release-050-parity: $title ($image)" `
            -In $buildArea, 'Player Match', 'Hooks and patches' -Target 'ssf2t_results_fight_tests' `
            -SuiteArgs @($image, $(if ($defect -eq 'matches') { '--report=fought' } else { "--defect=fought-$defect" }))
        if ($defect -ne 'matches') { $fight.Needs = @("windows/results_fight_${image}_matches") }
        Add-Step $fight
    }
    foreach ($case in @(
            @('no-memory-sells', 'a menu file left as shipped when the guest has no memory is caught'),
            @('unsafe-menu-runs', 'a game that runs on after an unsafe menu file is caught'))) {
        $defect, $title = $case
        Add-Step (New-SuiteStep -Id "windows/ssf2_3hbc4r_${image}_$defect" -Name "SSF2-3HBC4R: $title ($image)" `
                -In $buildArea, 'Player Match', 'Hooks and patches' -Target 'ssf2t_unsafe_menus_defect_tests' -Alone `
                -SuiteArgs @($image, "--defect=$($defect -replace '-', '_')"))
    }
    Add-Step (New-SuiteStep -Id "windows/ssf2_3hbc4r_${image}_license-lost" -Name "SSF2-3HBC4R: a license lost while the game runs is caught ($image)" `
            -In $buildArea, 'Player Match', 'Direct / Relay', 'Online protocol', 'Settings' -Target 'ssf2t_online_access_tests' `
            -SuiteArgs @($image, '--report=SSF2-28576Y', '--defect=license-lost') `
            -Stage $UpdaterStage -Alone -OnStart $StartLobby -OnStop $StopLobby -Precheck {
            param($step)
            if (-not $Node) { return @{ Status = 'NOT RUN'; Detail = 'node not found' } }
            & $SuiteReady $step
        })
    foreach ($case in @(
            @('', "issue 22: the game's sounds, heard (levels, sides, first plays, selection, music, stability)"),
            @('original', "issue 22: the game's own first-play defect is caught"),
            @('volume-before-voice', 'issue 22: a volume set before the voice exists is caught'),
            @('selection-fades', 'issue 22: selection sounds that lose volume round after round are caught'),
            @('stage-frees-fighter', 'issue 22: a stage that frees a loaded fighter''s sounds is caught'))) {
        $defect, $title = $case
        if ($defect -eq 'stage-frees-fighter' -and $image -ne 'base013') { continue }
        Add-Step (New-SuiteStep -Id "windows/sound_voices_$image$(if ($defect) { "_$defect" })" -Name "$title ($image)" `
                -In $buildArea, 'Hooks and patches', 'Core runtime' -Target 'ssf2t_sound_voices_tests' `
                -SuiteArgs (@($image) + @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" })) -Alone)
    }
    foreach ($case in @(
            @('', 'the sounds of both fighters on both sides of the screen, heard (fights, crossings, every fighter, stability)'),
            @('surround', 'a 5.1 output has the fighters on its front left and right'),
            @('real', 'the game''s own recordings from both sides'),
            @('guile', 'the Sonic Boom of both players from both sides'),
            @('left-dropped', 'a left side that is dropped is caught'),
            @('right-dropped', 'a right side that is dropped is caught'),
            @('sides-swapped', 'sides that are swapped are caught'),
            @('pan-inverted', 'a pan that is inverted is caught'),
            @('silent-on-left', 'a fighter who is silent on the left is caught'),
            @('silent-on-right', 'a fighter who is silent on the right is caught'),
            @('pan-from-player', 'a pan that follows the player and not the place is caught'),
            @('old-pan-after-crossing', 'the old side after a crossing is caught'),
            @('first-play-gain', 'a first play without its own sides is caught'),
            @('recreated-voice-without-pan', 'a voice made again without its sides is caught'),
            @('residual-gain', 'the sides of another sound left on a voice are caught'),
            @('fades-from-side-to-side', 'a sound that fades from side to side is caught'),
            @('output-left-dropped', 'an output without the left is caught'),
            @('output-right-dropped', 'an output without the right is caught'),
            @('wrong-matrix', 'an output with a wrong channel matrix is caught'),
            @('not-in-output', 'sounds that never reach the output are caught'),
            @('silent-after-recovery', 'silence after the device returns is caught'))) {
        $what, $title = $case
        $option = if ($what -in '', 'surround', 'real', 'guile') { $what } else { "--defect=$what" }
        Add-Step (New-SuiteStep -Id "windows/ssf2_8dau7j_$image$(if ($what) { "_$what" })" -Name "SSF2-8DAU7J: $title ($image)" `
                -In $buildArea, 'Hooks and patches', 'Core runtime' -Target 'ssf2t_character_pan_tests' `
                -SuiteArgs (@($image) + @($option | Where-Object { $_ })) -Alone)
    }
    foreach ($case in @(
            @('', 'the end of a pass of the game''s mixer, with a thread paused at every point'),
            @('original-barrier', 'the game''s own barrier, which never ends once a thread was paused, is caught'),
            @('leaves-early', 'a thread that does not wait for the other is caught'),
            @('stop-ignored', 'a thread that cannot be stopped while it waits is caught'),
            @('pass-not-counted', 'a pass that is not counted is caught'),
            @('counted-per-meeting', 'every meeting of the threads counted as a pass is caught'))) {
        $defect, $title = $case
        Add-Step (New-SuiteStep -Id "windows/audio_pass_$image$(if ($defect) { "_$defect" })" -Name "SSF2-CJUTR7: $title ($image)" `
                -In $buildArea, 'Hooks and patches', 'Core runtime' -Target 'ssf2t_audio_pass_tests' `
                -SuiteArgs (@($image) + @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" })) -Alone)
    }
    foreach ($case in @(
            @('', 'Character Select with its music and sounds, heard (moves, confirms, every fighter, modes, loading, output, fight, rematch)'),
            @('stress', 'forty selects entered and left with hundreds of moves'),
            @('two-processors', 'two busy processors, and music that goes on'),
            @('leave', 'the game closes its sound while the output plays'),
            @('mixer-stands-still', 'a mixer that stands still while the game goes on is caught'),
            @('wrong-voice', 'the sound of another action is caught'),
            @('voice-lost', 'a sound that never starts is caught'),
            @('played-twice', 'a sound asked for twice is caught'),
            @('sides-swapped', 'a sound on the side of the other player is caught'),
            @('music-restarts', 'music that starts again with a move is caught'),
            @('music-stays', 'music left behind by the select is caught'),
            @('repeated-period', 'a period of sound played twice is caught'),
            @('silence', 'silence while the engine works is caught'),
            @('lost-period', 'a period of sound that never reaches the output is caught'),
            @('passes-per-meeting', 'a mixer count that does not match the periods played is caught'),
            @('cell-changed-at-confirm', 'a fighter other than the one under the cursor is caught'),
            @('drains-unheard', 'an output that takes periods it does not play is caught'))) {
        $what, $title = $case
        $option = if ($what -in '', 'stress', 'two-processors', 'leave') { $what } else { "--defect=$what" }
        Add-Step (New-SuiteStep -Id "windows/ssf2_cjutr7_$image$(if ($what) { "_$what" })" -Name "SSF2-CJUTR7: $title ($image)" `
                -In $buildArea, 'Hooks and patches', 'Core runtime' -Target 'ssf2t_select_audio_tests' `
                -SuiteArgs (@($image) + @($option | Where-Object { $_ })) -Alone)
    }
    foreach ($case in @(
            @('pad1', 'player 1 with controller 1, from XInput to the fighter'),
            @('pad2', 'player 2 with controller 2, from XInput to the fighter'),
            @('keyboard', 'player 2 with the keyboard, from XInput to the fighter'),
            @('normal', 'normal play reads its pads as ReXGlue gives them'),
            @('other_index', 'counterproof: a read of another player''s pad is caught'),
            @('buttons_changed', 'counterproof: a changed pad state is caught'),
            @('return_changed', 'counterproof: a changed answer of XInput is caught'),
            @('writes_past_state', 'counterproof: a write past the pad state is caught'))) {
        $what, $title = $case
        $option = if ($what -in 'pad1', 'pad2', 'keyboard', 'normal') { @($what) } else { @('pad1', "--defect=$what") }
        Add-Step (New-SuiteStep -Id "windows/local_play_${image}_$what" -Name "online-instances: $title ($image)" `
                -In $buildArea, 'Launcher controls', 'Player Match' -Target 'ssf2t_local_play_tests' -SuiteArgs (@($image) + $option) -Alone)
    }
    foreach ($case in @(
            @('', 'a silent game fights on as the heard one, and its mixer and output go on'),
            @('muted-stops-simulation', 'counterproof: a silent game that stands still is caught'),
            @('muted-stops-mixer', 'counterproof: a silent game whose mixer stops is caught'),
            @('muted-output-leaks', 'counterproof: a silent game that is heard is caught'))) {
        $defect, $title = $case
        $option = if ($defect) { "--defect=$defect" } else { 'muted' }
        Add-Step (New-SuiteStep -Id "windows/local_sound_$image$(if ($defect) { "_$defect" })" -Name "online-instances: $title ($image)" `
                -In $buildArea, 'Hooks and patches', 'Core runtime' -Target 'ssf2t_character_pan_tests' -SuiteArgs $image, $option -Alone)
    }
    foreach ($case in @(
            @('', 'pads, fights and the hand-over of a frame on the recompiled game (press to fighter, moves, startup, guards, swap)'),
            @('late-one-frame', 'a pad read one frame late is caught'),
            @('late-two-frames', 'a pad read two frames late is caught'),
            @('previous-state', 'a read that returns the state before is caught'),
            @('poll-after-use', 'a read behind the step that uses it is caught'),
            @('time-lag', 'the game''s own time lag left on is caught'),
            @('lost-press', 'a press of one frame that is lost is caught'),
            @('late-release', 'a release that arrives late is caught'),
            @('player-two-late', 'a delay of player 2 alone is caught'),
            @('stale-after-stall', 'an old state after a slow frame is caught'),
            @('motion-lost', 'a motion that loses a direction is caught'),
            @('startup-changed', 'a move with another startup is caught'),
            @('picture-held', 'a finished picture held for one more vblank is caught'),
            @('waits-twice', 'a second wait for the vblank is caught'),
            @('no-wait', 'a game that no longer waits for the vblank is caught'))) {
        $defect, $title = $case
        Add-Step (New-SuiteStep -Id "windows/ssf2_pnzsuh_$image$(if ($defect) { "_$defect" })" -Name "SSF2-PNZSUH: $title ($image)" `
                -In $buildArea, 'Hooks and patches', 'Core runtime' -Target 'ssf2t_input_latency_tests' `
                -SuiteArgs (@($image) + @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" })))
    }
    foreach ($case in @(
            @('', 'the sixteen stages at every camera position, ten resolutions, supers, and a real fight with rollbacks'),
            @('ground_ends_early', 'the ground of 0.4.0, which ends inside the picture, is caught'),
            @('ground_one_column_short', 'a ground one column short is caught'),
            @('ground_stretched', 'a stretched ground is caught'),
            @('ground_repeats', 'a ground that repeats its last column is caught'),
            @('ground_bends', 'a ground that bends at its old end is caught'),
            @('stage_ends_uncovered', 'a stage that ends before the last column is caught'),
            @('far_layer_ends', 'a sky that ends inside the picture is caught'),
            @('high_sky_ends', 'a sky that ends inside the picture while both fighters are in the air is caught'),
            @('far_layer_drifts', 'a sky too far from its place is caught'),
            @('layers_dropped', 'a layer dropped while it is still visible is caught'),
            @('layer_misplaced', 'a layer in the wrong place is caught'),
            @('window_stretched', 'a stretched picture is caught'),
            @('wrong_way', 'a window that slides the wrong way is caught'),
            @('option_ignored', 'Original that fills as well is caught'),
            @('everywhere', 'a window that slides outside the scene is caught'),
            @('camera_moved', 'a changed camera of the game is caught'),
            @('wish_logged', 'a state that repeats the setting is caught'),
            @('stage_not_logged', 'a state with the wrong stage is caught'),
            @('far_wall_late', 'a wall that arrives late between two old samples of the camera is caught'),
            @('far_layer_jumps', 'a sky that jumps is caught'),
            @('far_layer_bends', 'a sky that changes its speed at once is caught'),
            @('clamp_jumps', 'a window that snaps to the camera limit is caught'),
            @('ground_misaligned', 'a ground whose added part is misaligned is caught'),
            @('super_framed', 'side bars that come back during a super alone are caught'),
            @('super_unslid', 'a window that changes during a super alone is caught'),
            @('hole_moved', 'a hole that moved with the same number of pixels is caught'),
            @('hole_compensated', 'a new hole made up for elsewhere is caught'),
            @('line_across', 'a horizontal line of one pixel is caught'),
            @('line_down', 'a vertical line of one pixel is caught'),
            @('between_positions', 'a hole at a single camera position is caught'),
            @('lower_layer_gone', 'a missing lower layer is caught'),
            @('interior_changed', 'a changed colour inside the original framing is caught'),
            @('fractional_scale', 'a column missing at fractional scales alone is caught'),
            @('transparency_opens', 'transparency taken for a hole is caught'),
            @('black_art_opens', 'black art taken for a hole is caught'),
            @('rollback_incomplete', 'a position a rollback does not take back is caught'))) {
        $defect, $title = $case
        Add-Step (New-SuiteStep -Id "windows/ssf2_amzhp5_$image$(if ($defect) { "_$defect" })" -Name "SSF2-AMZHP5: $title ($image)" `
                -In $buildArea, 'Hooks and patches', 'Display / Graphics' -Target "ssf2t_arena_coverage$(if ($defect) { '_defect' })_tests" `
                -SuiteArgs (@($image) + @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" })))
    }
    if ($image -eq 'tu023') {
        Add-Step (New-SuiteStep -Id 'windows/ssf2_amzhp5_tu023_update_left_out' -Name 'SSF2-AMZHP5: a fix that leaves out the Title Update is caught (tu023)' `
                -In $buildArea, 'Hooks and patches', 'Display / Graphics' -Target 'ssf2t_arena_coverage_defect_tests' `
                -SuiteArgs 'tu023', '--defect=update_left_out')
    }
    foreach ($case in @(
            @('', 'the saves of the game on the real runtime: written, reopened after a restart, read by the other game version'),
            @('root-read-late', 'a save root that is read too late is caught'),
            @('other-title', 'a save in the folder of another title is caught'),
            @('keyboard-read-late', 'a keyboard text that is read too late is caught'))) {
        $defect, $title = $case
        Add-Step (New-SuiteStep -Id "windows/save_content_$image$(if ($defect) { "_$defect" })" -Name "rexglue-0161: $title ($image)" `
                -In $buildArea, 'Hooks and patches', 'Core runtime' -Target 'ssf2t_save_content_tests' `
                -SuiteArgs (@($image) + @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" })))
    }
    foreach ($case in @(
            @('', 'the generated code on the recompiled game (arithmetic bit by bit, kept registers, flush mode, a fight replayed)'),
            @('register-corrupted', 'a call that does not keep a register is caught'),
            @('one-bit-off', 'a floating point result one bit off is caught'),
            @('flush-mode-leaks', 'a flush mode that stays on in the host is caught'),
            @('store-rounds', 'a store that rounds instead of cutting is caught'),
            @('diverges-on-replay', 'a replay that ends in another state is caught'))) {
        $defect, $title = $case
        Add-Step (New-SuiteStep -Id "windows/guest_arithmetic_$image$(if ($defect) { "_$defect" })" -Name "ReXGlue codegen: $title ($image)" `
                -In $buildArea, 'Hooks and patches', 'Core runtime' -Target 'ssf2t_guest_arithmetic_tests' `
                -SuiteArgs (@($image) + @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" })))
    }
    foreach ($case in @(
            @('', 'issue 23: the Character Select on the recompiled game (whole Arcade screen, drawing, cursors, moves, confirming, texts, online)'),
            @('quads-stay', 'issue 23: a grid that does not open is caught'),
            @('p2-stays', 'issue 23: a grid that opens on the side of player 1 alone is caught'),
            @('panels-last', 'issue 23: side panels over the portraits is caught'),
            @('akuma-above-grid', 'issue 23: a second Akuma above the grid is caught'),
            @('extras-beside', 'issue 23: Evil Ryu and Violent Ken beside the grid is caught'),
            @('both-grids', 'issue 23: the old grid drawn with the new one is caught'),
            @('sprites-stay', 'issue 23: Arcade texts left in their old places is caught'),
            @('title-stays', 'issue 23: Arcade''s title over the third row is caught'),
            @('time-up-ryu', 'issue 23: Classic Akuma locking as Ryu when the time ends is caught'),
            @('arcade-left-out', 'issue 23: Arcade left out of the grid is caught'),
            @('arcade-rejected', 'issue 23: the rejected Arcade screen is caught'),
            @('cursor-stays', 'issue 23: cursors left in their old places is caught'),
            @('guest-moves', 'issue 23: a pad that moves on the old grid is caught'),
            @('old-side-route', 'issue 23: the old way to Evil Ryu, past Sagat is caught'),
            @('labels-stay', 'issue 23: names and labels left behind their portraits is caught'),
            @('wrong-fighter', 'issue 23: Violent Ken locking as another fighter is caught'),
            @('aspect-in-state', 'issue 23: a picture shape that reaches the state two peers compare is caught'))) {
        $defect, $title = $case
        Add-Step (New-SuiteStep -Id "windows/select_screen_$image$(if ($defect) { "_$defect" })" -Name "$title ($image)" `
                -In $buildArea, 'Hooks and patches', 'Display / Graphics', 'Local multiplayer', 'Rollback' -Target 'ssf2t_select_screen_tests' `
                -SuiteArgs (@($image) + @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" })))
    }
    foreach ($case in @(
            @('', 'issue 17: CPU opponents in Local Match, fought at every level on the recompiled game (levels, six kinds of player, damage, Evil Ryu and Violent Ken, rematch, Arcade, other modes)'),
            @('ignored', 'issue 17: a CPU level that never reaches the AI is caught'),
            @('overwritten', 'issue 17: a CPU level overwritten after the fight starts is caught'),
            @('same-levels', 'issue 17: eight equal CPU levels are caught'),
            @('first-is-last', 'issue 17: level 1 that plays like level 8 is caught'),
            @('inverted', 'issue 17: levels that go down are caught'),
            @('inactive', 'issue 17: a CPU that does not play is caught'),
            @('nonstop', 'issue 17: a CPU that attacks without a pause is caught'),
            @('human-gets-level', 'issue 17: a level given to a human is caught'),
            @('arcade-leak', 'issue 17: a level that leaks into Arcade is caught'),
            @('online-leak', 'issue 17: a level that leaks into the other modes is caught'),
            @('lost-on-rematch', 'issue 17: a level lost in the rematch is caught'),
            @('stale-level', 'issue 17: a level left over from an earlier match is caught'),
            @('long-waits', 'issue 17: a CPU that stands idle for too long is caught'),
            @('waits-twice', 'issue 17: a wait multiplier applied twice is caught'),
            @('upper-remix', 'issue 17: levels 5 to 8 of Remix that change are caught'),
            @('upper-classic', 'issue 17: levels 5 to 8 of Classic that change are caught'),
            @('akuma-ignores', 'issue 17: a CPU Akuma that ignores the level is caught'),
            @('lost-identity', 'issue 17: Evil Ryu and Violent Ken fighting as Ryu and Ken are caught'),
            @('carrier-boxes', 'issue 17: Evil Ryu and Violent Ken with Ryu''s and Ken''s boxes are caught'),
            @('damage-follows-level', 'issue 17: damage that changes with the AI level is caught'),
            @('blow-damage', 'issue 17: a CPU blow that takes more is caught'),
            @('blow-defence', 'issue 17: a CPU that loses less to a blow is caught'),
            @('previous-first-level', 'issue 17: level 1 left at its previous difficulty is caught'),
            @('every-wait-later', 'issue 17: a level 1 that waits longer for everything is caught'),
            @('every-level-later', 'issue 17: the late reaction on levels above 1 is caught'),
            @('delay-leak', 'issue 17: the late reaction outside Local Match is caught'),
            @('left-difficulty', 'issue 17: the difficulty of a CPU match left for the next mode is caught'),
            @('demonstration-leak', 'issue 17: a level that leaks into the demonstration is caught'),
            @('no-effect-library', 'issue 17: a super finish without the game''s effect library is caught'),
            @('wrong-akuma-table', 'issue 17: a CPU Akuma who plays a table the game does not give him is caught'))) {
        $defect, $title = $case
        Add-Step (New-SuiteStep -Id "windows/versus_cpu_ai_$image$(if ($defect) { "_$defect" })" -Name "$title ($image)" `
                -In $buildArea, 'Hooks and patches', 'Local multiplayer' -Target 'ssf2t_versus_cpu_ai_tests' `
                -SuiteArgs (@($image) + @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" })))
    }
    if ($CpuMatrix) {
        foreach ($style in 'remix', 'classic') {
            $step = New-SuiteStep -Id "windows/versus_cpu_matrix_${image}_$style" -Name "issue 17: every fighter, level and kind of player, $style ($image)" `
                -In $buildArea, 'Local multiplayer' -Target 'ssf2t_versus_cpu_ai_tests' -SuiteArgs $image, "--matrix=$style"
            $step.Timeout = 3600
            Add-Step $step
        }
    }
    foreach ($case in @(
            @('', 'issue 13: Akuma''s four fixes in fights on the recompiled game, Off against On (air fireball, Raging Demon, red fireball, Dragon Punch, damage, safe jumps, CPU, modes, rounds, Classic, online, other fighters)'),
            @('original-box', 'issue 13: the original air fireball box is caught'),
            @('short-front', 'issue 13: a cut at the front of the air fireball is caught'),
            @('tall-box', 'issue 13: a taller air fireball box is caught'),
            @('mirrored-box', 'issue 13: an air fireball box on the wrong side is caught'),
            @('classic-leak', 'issue 13: the corrected box in Classic is caught'),
            @('online-leak', 'issue 13: the fixes in an online match are caught'),
            @('netplay-leak', 'issue 13: the fixes in the developer Netplay Test are caught'),
            @('other-fighter', 'issue 13: a cut on another fighter''s projectile is caught'),
            @('active-when-off', 'issue 13: fixes that play with the option Off are caught'),
            @('demon-locks-jump', 'issue 13: a Raging Demon that stops the jump after blockstun is caught'),
            @('demon-never-grabs', 'issue 13: a Raging Demon that never grabs is caught'),
            @('red-invulnerable', 'issue 13: a red fireball invulnerable on its first frame is caught'),
            @('red-unthrowable', 'issue 13: a red fireball nobody can throw is caught'),
            @('dragon-first-frame', 'issue 13: a Dragon Punch active on its first frame is caught'),
            @('dragon-late', 'issue 13: a Dragon Punch with too much startup is caught'),
            @('dragon-lost-hit', 'issue 13: a Dragon Punch that loses its strong hit is caught'),
            @('dragon-strong-twice', 'issue 13: a Dragon Punch with more damage than the original is caught'),
            @('boss-leak', 'issue 13: the fixes on the Arcade''s own Akuma are caught'),
            @('wrong-akuma-table', 'issue 13: an Akuma who plays a table the game does not give him is caught'),
            @('damage', 'issue 13: a change of damage is caught'),
            @('recovery', 'issue 13: a change of recovery is caught'),
            @('residue', 'issue 13: fixes left over after another match are caught'))) {
        $defect, $title = $case
        Add-Step (New-SuiteStep -Id "windows/akuma_combat_$image$(if ($defect) { "_$defect" })" -Name "$title ($image)" `
                -In $buildArea, 'Hooks and patches' -Target 'ssf2t_akuma_combat_tests' `
                -SuiteArgs (@($image) + @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" })))
    }
    foreach ($case in @(
            @('', 'issue 20: a CPU opponent''s colors on the recompiled game (every fighter, option, side and mode, both screens, mirrors, rounds, rematches, rollback, Evil Ryu and Violent Ken)'),
            @('ignored', 'issue 20: an option that never reaches the game is caught'),
            @('alternative', 'issue 20: another color in place of the original one is caught'),
            @('human-changed', 'issue 20: a change of the player''s color is caught'),
            @('left-ignored', 'issue 20: an option that only reaches player 2''s side is caught'),
            @('two-humans', 'issue 20: the option in a match of two players is caught'),
            @('online', 'issue 20: the option in an online match is caught'),
            @('training', 'issue 20: a change of the color picked in Training is caught'),
            @('demonstration', 'issue 20: the option in the demonstration is caught'),
            @('every-frame', 'issue 20: a color drawn again in every frame is caught'),
            @('between-rounds', 'issue 20: a color that changes between rounds is caught'),
            @('game-random', 'issue 20: a color drawn with the game''s own generator is caught'),
            @('mirror-same', 'issue 20: equal colors in a mirror match are caught'),
            @('invalid-index', 'issue 20: a color the fighter does not have is caught'),
            @('evil-ryu-lost', 'issue 20: an Evil Ryu who looks like Ryu is caught'),
            @('violent-ken-lost', 'issue 20: a Violent Ken who looks like Ken is caught'),
            @('versus-differs', 'issue 20: another color on the VS screen is caught'),
            @('previous-kept', 'issue 20: the color of the previous fight is caught'),
            @('remix-changed', 'issue 20: a change of HD Remix Default is caught'),
            @('index-only', 'issue 20: a color number that never reaches the palettes is caught'),
            @('combat-changed', 'issue 20: a color that changes the fight is caught'),
            @('evil-ryu-classic-lost', 'issue 20: an Evil Ryu in Ryu''s Classic palette is caught'),
            @('violent-ken-classic-lost', 'issue 20: a Violent Ken in Ken''s Classic palette is caught'),
            @('classic-differs', 'issue 20: a right HD palette with a wrong Classic one is caught'),
            @('overwritten', 'issue 20: a palette overwritten after the choice is caught'),
            @('blanka-mapping', 'issue 20: a Blanka without his green skin is caught'),
            @('akuma-mapping', 'issue 20: a number that is not one of Akuma''s is caught'),
            @('frame-not-begun', 'issue 20: a drawing outside a frame of the game is caught'))) {
        $defect, $title = $case
        Add-Step (New-SuiteStep -Id "windows/cpu_palette_$image$(if ($defect) { "_$defect" })" -Name "$title ($image)" `
                -In $buildArea, 'Hooks and patches', 'Local multiplayer', 'Rollback' -Target 'ssf2t_cpu_palette_tests' `
                -SuiteArgs (@($image) + @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" })))
    }
    foreach ($case in @(
            @('', 'issue 18: whole matches of the recompiled game (every way to end, rounds, draws, modes, option Off, rematches, voices, rollback, cuts held, continue and leaving, online sides, the fight itself)'),
            @('first-round', 'issue 18: a fade after the first round is caught'),
            @('any-ko', 'issue 18: a fade after any KO is caught'),
            @('draw-goes-on', 'issue 18: a fade after a draw that leads to another round is caught'),
            @('no-time-over', 'issue 18: no fade when the time decides the match is caught'),
            @('off-ignored', 'issue 18: a fade with the option Off is caught'),
            @('stale-voice', 'issue 18: a fade that follows a voice created later is caught'),
            @('residue', 'issue 18: a state that stays after a rematch is caught'),
            @('training', 'issue 18: a fade in Training is caught'),
            @('speculative', 'issue 18: a fade from a KO a rollback takes back is caught'),
            @('gameplay', 'issue 18: a fade that changes the fight is caught'),
            @('lost-cut', 'issue 18: a cut that is lost when the option is turned off is caught'),
            @('pending-result', 'issue 18: a fade of the menu music by the result before it is caught'),
            @('reused-voice', 'issue 18: a fade that goes on in new music with the same voice is caught'))) {
        $defect, $title = $case
        Add-Step (New-SuiteStep -Id "windows/match_end_fade_$image$(if ($defect) { "_$defect" })" -Name "$title ($image)" `
                -In $buildArea, 'Hooks and patches', 'Local multiplayer', 'Rollback' -Target 'ssf2t_match_end_fade_tests' `
                -SuiteArgs (@($image) + @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" })))
    }
    foreach ($case in @(
            @('', 'issue 18: the end of a match, heard (curve, duration, silence, other sounds, victory and next music, volumes, frame rates, pause, lost device, real music, slow and stalled updates)'),
            @('abrupt-cut', 'issue 18: the abrupt cut of the original is caught'),
            @('no-fade', 'issue 18: a fade that never happens is caught'),
            @('master-volume', 'issue 18: a fade of the whole output is caught'),
            @('effects', 'issue 18: a fade of the effects is caught'),
            @('announcer', 'issue 18: a fade of the announcer is caught'),
            @('victory-music', 'issue 18: a fade of the victory music is caught'),
            @('next-fight', 'issue 18: a fade of the next fight''s music is caught'),
            @('restarts', 'issue 18: a fade that starts again every frame is caught'),
            @('wrong-duration', 'issue 18: a fade of another duration is caught'),
            @('never-silent', 'issue 18: a fade that stops before silence is caught'),
            @('louder', 'issue 18: music that gets louder is caught'),
            @('user-volume', 'issue 18: a change of the player''s volume is caught'),
            @('gain-not-heard', 'issue 18: a gain that never reaches the sound is caught'),
            @('discards-time', 'issue 18: a fade that lags behind slow updates is caught'),
            @('cut-mid-fade', 'issue 18: music cut in the middle of the fade is caught'))) {
        $defect, $title = $case
        Add-Step (New-SuiteStep -Id "windows/match_end_fade_audio_$image$(if ($defect) { "_$defect" })" -Name "$title ($image)" `
                -In $buildArea, 'Hooks and patches', 'Core runtime' -Target 'ssf2t_match_end_fade_audio_tests' `
                -SuiteArgs (@($image) + @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" })) -Alone)
    }
    foreach ($case in @(
            @('', 'issue 18: a fight of the recompiled game and the sound of its end together (win, low health music, time over, draw, option Off)'),
            @('abrupt-cut', 'issue 18: the abrupt cut of the original is heard'),
            @('unheld-cut', 'issue 18: the game''s cut reaching the music is heard'),
            @('voice-left-playing', 'issue 18: a voice left playing after the fade is caught'))) {
        $defect, $title = $case
        Add-Step (New-SuiteStep -Id "windows/match_end_fade_live_$image$(if ($defect) { "_$defect" })" -Name "$title ($image)" `
                -In $buildArea, 'Hooks and patches', 'Core runtime' -Target 'ssf2t_match_end_fade_live_tests' `
                -SuiteArgs (@($image) + @($defect | Where-Object { $_ } | ForEach-Object { "--defect=$_" })) -Alone)
    }
    if ($AkumaMatrix) {
        foreach ($part in 'projectile', 'moves') {
            $step = New-SuiteStep -Id "windows/akuma_matrix_${image}_$part" -Name "issue 13: Akuma against every fighter, $part ($image)" `
                -In $buildArea, 'Hooks and patches' -Target 'ssf2t_akuma_combat_tests' -SuiteArgs $image, "--matrix=$part"
            $step.Timeout = 3600
            Add-Step $step
        }
    }
}

# ---- Linux, inside WSL -----------------------------------------------------------------------------------------

$LinuxInfo = [ordered]@{}
$LinuxAreas = [Collections.Generic.List[string]]::new()
$LinuxResults = [Collections.Generic.List[object]]::new()
$LinuxWork = @{ Ready = @{}; Build = ''; Work = ''; Distro = ''; Root = ''; Error = '' }

function Get-WslDistros {
    $env:WSL_UTF8 = '1'
    $names = @(& wsl.exe --list --quiet 2>$null | ForEach-Object { ("$_" -replace "`0", '').Trim() } | Where-Object { $_ })
    return @($names | Where-Object { $_ -notmatch '^docker-desktop' } | Sort-Object { $_.ToLowerInvariant() })
}

function ConvertTo-WslPath([string]$Distro, [string]$Path) {
    $converted = & wsl.exe -d $Distro --exec wslpath -a $Path
    if ($LASTEXITCODE -or -not $converted) { throw "wslpath could not convert $Path in $Distro" }
    return "$converted".Trim()
}

# SSF2T_WSL_DISTRO, else the shared UbuntuBuild. No other distribution is tried.
function Find-LinuxDistro([bool]$CheckEnvironment) {
    if (-not (Get-Command wsl.exe -ErrorAction SilentlyContinue)) {
        return @{ Error = 'wsl.exe was not found; install WSL (wsl --install) and an Ubuntu 20.04 distro prepared with tools/setup-linux-build-env.sh' }
    }
    $name = if ($env:SSF2T_WSL_DISTRO) { $env:SSF2T_WSL_DISTRO } else { 'UbuntuBuild' }
    if ((Get-WslDistros) -notcontains $name) {
        return @{ Error = "the WSL distribution $name is not installed; set SSF2T_WSL_DISTRO to an Ubuntu 20.04 distro prepared with tools/setup-linux-build-env.sh" }
    }
    try { $wslRoot = ConvertTo-WslPath $name $Root } catch { return @{ Error = "${name}: $_" } }
    if (-not $CheckEnvironment) { return @{ Name = $name; Root = $wslRoot; Error = '' } }
    $output = @(& wsl.exe -d $name --exec bash "$wslRoot/tools/test.sh" --check-environment 2>&1 | ForEach-Object { "$_".Trim() } | Where-Object { $_ })
    if ($LASTEXITCODE -eq 0) { return @{ Name = $name; Root = $wslRoot; Error = '' } }
    return @{ Error = "the WSL distribution $name cannot run the Linux gate (set SSF2T_WSL_DISTRO to choose another). $($output -join ' ')" }
}

function Get-LinuxPlan([string]$Distro, [string]$WslRoot) {
    $matrix = @(if ($CpuMatrix) { '--cpu-matrix' }; if ($AkumaMatrix) { '--akuma-matrix' })
    $output = @(& wsl.exe -d $Distro --exec bash "$WslRoot/tools/test.sh" --list @matrix 2>&1 | ForEach-Object { "$_".Trim() })
    $steps = @($output | Where-Object { $_ -match '^@@STEP ([^|]+)\|([^|]*)\|([^|]*)\|(.+)$' } | ForEach-Object {
            $null = $_ -match '^@@STEP ([^|]+)\|([^|]*)\|([^|]*)\|(.+)$'
            @{ Id = $Matches[1]; Needs = @($Matches[2] -split ',' | Where-Object { $_ }); Areas = @($Matches[3] -split ';' | Where-Object { $_ }); Name = $Matches[4] } })
    if ($LASTEXITCODE -or -not $steps.Count) { throw "tools/test.sh --list failed in ${Distro}: $($output -join ' ')" }
    return $steps
}

function Write-LfFile([string]$Path, [string[]]$Lines) {
    [IO.File]::WriteAllText($Path, (($Lines -join "`n") + "`n"), [Text.UTF8Encoding]::new($false))
}

function Get-LinuxSteps { @($script:Run.Steps.Values | Where-Object External) }

# Windows refuses a command line past 32 K characters: a long list of ids goes in a file of the run.
function Get-LinuxIdArgument([string]$Distro, [string[]]$Ids, [string]$Name) {
    $list = $Ids -join ','
    if ($list.Length -le 8000) { return $list }
    $file = Join-Path $script:Run.Directory $Name
    Write-LfFile $file $list
    return '@' + (ConvertTo-WslPath $Distro $file)
}

# Folds one line of tools/test.sh into the run; the raw output of each step arrives as files in the run folder.
$ReadLinuxLine = {
    param($line)
    if ($line -match '^@@AREA (.+)$') {
        if (-not $LinuxAreas.Contains($Matches[1])) { $LinuxAreas.Add($Matches[1]) }
    } elseif ($line -match '^@@RESULT (PASS|FAIL)\|(.*)\|([^|]*)$') {
        $LinuxResults.Add([pscustomobject]@{ What = $Matches[2]; Areas = @($Matches[3] -split ';' | Where-Object { $_ }); Status = $Matches[1]; Platform = 'Linux' })
    } elseif ($line -match '^@@(BEGIN|END|KEY|REUSED|UNKEY) ') {
        Read-ValidationRemoteLine $script:Run $line 'linux/' (Join-Path $script:Run.Directory 'linux') 'Linux suites'
    } elseif ($line -match '^@@READY (\S+)$') {
        $LinuxWork.Ready[$Matches[1]] = $true
    } elseif ($line -match '^@@BUILD (.+)$') {
        $LinuxWork.Build = $Matches[1].Trim()
    } elseif ($line -match '^@@WORK (.+)$') {
        $LinuxWork.Work = $Matches[1].Trim()
    } elseif ($line -match '^@@ENV ([^=]+)=(.*)$') {
        $LinuxInfo[$Matches[1]] = $Matches[2]
    }
}

# A step of Windows that starts a program of the Linux build.
function Get-LinuxBlock([string[]]$Programs) {
    $unknown = @($Programs | Where-Object { -not $LinuxWork.Ready[$_] })
    if ($unknown.Count) { return @{ Status = 'BLOCKED'; Detail = "the Linux build did not confirm that $($unknown -join ', ') is up to date" } }
}
$MatchReady = {
    param($step)
    $block = & $PlayersReady $step
    if ($block) { return $block }
    Get-LinuxBlock $step.Data.Target
}

$CheckPrepared = {
    param($step, $status)
    if ($status -eq 'PASS' -and (-not $LinuxWork.Build -or -not $LinuxWork.Work)) {
        return @{ Status = 'FAIL'; Detail = "tools/test.sh --prepare did not report a build folder in WSL '$($LinuxWork.Distro)'" }
    }
}

$LinuxPeerSteps = 'wire_peer', 'wire_worker_peer'

function Invoke-LinuxGate($Step) {
    $distro = $LinuxWork.Distro
    $captures = Join-Path $script:Run.Directory 'linux'
    New-Item -ItemType Directory -Force -Path $captures | Out-Null
    $wireExe = Join-Path $BuildDir 'ssf2t_wire_parity_tests.exe'
    $build = $script:Run.Steps['windows/build']
    $peers = $build -and $build.Status -ne 'SKIPPED' -and -not (Get-BuildBlock 'ssf2t_wire_parity_tests') -and (Test-Path -LiteralPath $wireExe)
    if (-not $peers) {
        foreach ($peer in @(Get-LinuxSteps | Where-Object { -not $_.Status -and $_.Data.LinuxId -in $LinuxPeerSteps })) {
            Complete-ValidationStep $script:Run $peer 'BLOCKED' "no Windows wire vectors: windows/build is $($build.Status)"
        }
    }
    $pending = @(Get-LinuxSteps | Where-Object { -not $_.Status } | ForEach-Object { $_.Data.LinuxId })
    $arguments = @('-d', $distro, '--exec', 'bash', "$($LinuxWork.Work)/tools/test.sh", '--build-dir', $LinuxWork.Build,
        '--only', (Get-LinuxIdArgument $distro $pending 'linux-gate-ids.txt'), '--jobs', "$JobCount", '--log-dir', (ConvertTo-WslPath $distro $captures),
        '--emit-vectors', (ConvertTo-WslPath $distro (Join-Path $script:Run.Directory 'linux-vectors.txt')))
    $lines = { param($Of) @(Get-LinuxSteps | Where-Object { -not $_.Status } | ForEach-Object { $value = & $Of $_; if ($null -ne $value) { "$($_.Data.LinuxId)`t$value" } }) }
    foreach ($file in @(
            @('--reuse', 'linux-evidence.txt', @(& $lines { param($remote) if ($script:Run.Resume) { $script:Run.Evidence["$($script:Run.Scope)|$($remote.Id)"].key } })),
            @('--times', 'linux-times.txt', @(& $lines { param($remote) Get-ValidationEstimate $script:Run $remote })))) {
        $path = Join-Path $script:Run.Directory $file[1]
        Write-LfFile $path $file[2]
        $arguments += @($file[0], (ConvertTo-WslPath $distro $path))
    }
    if ($script:Run.Limit) { $arguments += @('--limit', "$([Math]::Max(1, [int]((Get-ValidationTimeLeft $script:Run) - 20)))") }
    if ($script:Timeout) { $arguments += @('--timeout', "$($script:Timeout)") }
    if ($peers) {
        $vectors = Join-Path $script:Run.Directory 'windows-vectors.txt'
        Write-LfFile $vectors @(& $wireExe --print)
        $arguments += @('--peer-vectors', (ConvertTo-WslPath $distro $vectors))
    }
    $Step.Arguments = $arguments
}

$CloseLinuxGate = {
    param($step, $status)
    $reported = @(Get-LinuxSteps | Where-Object Reported).Count
    Close-ValidationRemote $script:Run 'linux/' (Join-Path $script:Run.Directory 'linux') $status
    if ($status -in 'TIMEOUT', 'CRASH', 'NOT RUN') { return }
    if (-not $reported) { return @{ Status = 'FAIL'; Detail = Get-ValidationFailureCause 'tools/test.sh reported no step result' $step.Log } }
    if ($LinuxInfo['build_dir'] -ne $LinuxWork.Build) { return @{ Status = 'FAIL'; Detail = "tools/test.sh --build-dir did not report using $($LinuxWork.Build)" } }
    if ($status -eq 'FAIL' -and @(Get-LinuxSteps | Where-Object { $_.Status -and $_.Status -notin 'PASS', 'SKIPPED' }).Count) {
        return @{ Status = 'PASS'; Detail = 'ran to the end; the failed steps are listed on their own' }
    }
    if ($status -eq 'FAIL') { return @{ Status = 'FAIL'; Detail = Get-ValidationFailureCause 'tools/test.sh failed' $step.Log } }
}

if ($IncludeLinux) {
    $found = Find-LinuxDistro (-not ($List -or $ListIssues))
    $linuxPlan = @()
    if (-not $found.Error) {
        try { $linuxPlan = @(Get-LinuxPlan $found.Name $found.Root) } catch { $found = @{ Error = "$_" } }
    }
    if ($found.Error) {
        $LinuxWork.Error = $found.Error
        Add-Step (New-ValidationStep -Id 'linux/environment' -Name 'Linux validation environment' -Stage 'Linux prepare' -Platform 'Linux' `
                -Areas 'Linux environment', 'Linux test.sh gate' -Data @{ Requires = @() } -Run {
                param($step)
                $step.Verdict = @{ Status = 'FAIL'; Detail = "Linux validation environment is unavailable: $($LinuxWork.Error)" }
            })
    } else {
        $LinuxWork.Distro = $found.Name
        $LinuxWork.Root = $found.Root
        $shell = "$($found.Root)/tools/test.sh"
        Add-Step (New-ValidationStep -Id 'linux/prepare' -Name "Linux work tree in WSL '$($found.Name)' (tools/test.sh --prepare)" -Stage 'Linux prepare' `
                -Platform 'Linux' -Areas 'Linux environment', 'Linux test.sh gate' -File 'wsl.exe' -Distro $found.Name -Alone -Timeout 3600 `
                -Arguments @('-d', $found.Name, '--exec', 'bash', $shell, '--prepare') -OnLine $ReadLinuxLine `
                -OnStop $CheckPrepared -Data @{ Requires = @() })
        Add-Step (New-ValidationStep -Id 'linux/runner_log_interrupt' -Name 'runner output: Ctrl+C while a Linux step prints, three times' -Stage 'Linux prepare' `
                -Platform 'Linux' -Areas 'Linux test.sh gate' -File $Pwsh -Directory $Root -Timeout 300 -Data @{ Requires = @() } `
                -Arguments @('-NoProfile', '-NonInteractive', '-File', (Join-Path $PSScriptRoot 'test-runner-log.ps1'), '-Scenario', 'interrupt-wsl', '-Distro', $found.Name, '-Repeat', '3'))
        Add-Step (New-ValidationStep -Id 'linux/inventory' -Name 'Linux step ids: tools/test.sh accepts every id the gate can send' -Stage 'Linux prepare' `
                -Platform 'Linux' -Areas 'Linux test.sh gate' -File 'wsl.exe' -Distro $found.Name -Timeout 600 `
                -OnStart { param($step)
                    $step.Arguments = @('-d', $LinuxWork.Distro, '--exec', 'bash', "$($LinuxWork.Root)/tools/test.sh", '--check-ids', '--only',
                        (Get-LinuxIdArgument $LinuxWork.Distro @($linuxPlan | ForEach-Object { $_.Id }) 'linux-inventory-ids.txt'))
                } `
                -OnStop { param($step, $status) if ($status -eq 'FAIL') { return @{ Status = 'FAIL'; Detail = Get-ValidationFailureCause 'tools/test.sh rejects step ids' $step.Log } } } `
                -Data @{ Requires = @() })
        Add-Step (New-ValidationStep -Id 'linux/gate' -Name 'Linux gate process (tools/test.sh --build-dir)' -Stage 'Linux gate process' -Platform 'Linux' `
                -Areas 'Linux test.sh gate' -File 'wsl.exe' -Distro $found.Name -Needs 'linux/prepare', 'linux/inventory' -Alone -Timeout 10800 `
                -OnStart { param($step) Invoke-LinuxGate $step } -OnLine $ReadLinuxLine -OnStop $CloseLinuxGate `
                -Data @{ Requires = @('linux/prepare', 'linux/inventory'); After = @('windows/build') })
        foreach ($entry in $linuxPlan) {
            $requires = @('linux/gate') + @($entry.Needs | ForEach-Object { "linux/$_" })
            if ($entry.Id -in $LinuxPeerSteps) { $requires += 'windows/build' }
            Add-Step (New-ValidationStep -Id "linux/$($entry.Id)" -Name $entry.Name -Stage 'Linux suites' -Platform 'Linux' -Areas $entry.Areas -External -Needs 'linux/gate' `
                    -Data @{ Requires = $requires; LinuxId = $entry.Id })
        }
    }
}

# ---- Each platform reads what the other produced ---------------------------------------------------------------

if ($IncludeLinux -and $IncludeWindows) {
    $CrossStage = 'Windows/Linux wire'
    $WireExe = Join-Path $BuildDir 'ssf2t_wire_parity_tests.exe'
    $LinuxVectorsReady = {
        param($step)
        if (-not (Test-Path -LiteralPath (Join-Path $script:Run.Directory 'linux-vectors.txt'))) {
            return @{ Status = 'FAIL'; Detail = 'the Linux build produced no wire vectors for Windows to read' }
        }
        if ($step.Data.Target) { & $SuiteReady $step }
    }
    $reads = New-SuiteStep -Id 'cross/wire_windows_reads_linux' -Name 'Windows reads and reproduces the vectors the Linux build produced' -In $CrossArea `
        -Target 'ssf2t_wire_parity_tests' -Stage $CrossStage -Precheck $LinuxVectorsReady `
        -OnStart { param($step) $step.Arguments = @('--peer', (Join-Path $script:Run.Directory 'linux-vectors.txt')) }
    $reads.Needs = @('linux/wire_vectors')
    $reads.Data.Requires = @('windows/build', 'linux/wire_vectors')
    Add-Step $reads
    Add-Step (New-ValidationStep -Id 'cross/wire_identical' -Name 'Windows and Linux produce byte-identical vectors' -Stage $CrossStage -Areas $CrossArea `
            -Needs 'linux/wire_vectors' -Precheck $LinuxVectorsReady -Data @{ Target = ''; Requires = @('windows/build', 'linux/wire_vectors') } -Run {
            param($step)
            $block = Get-BuildBlock 'ssf2t_wire_parity_tests'
            if ($block) { $step.Verdict = $block; return }
            $windows = @(& $WireExe --print) -join "`n"
            $linux = @(Get-Content -LiteralPath (Join-Path $script:Run.Directory 'linux-vectors.txt')) -join "`n"
            if ($windows -eq $linux) { 'identical' } else { $step.Verdict = @{ Status = 'FAIL'; Detail = 'the vectors differ between Windows and Linux' } }
        })
    Add-Step (New-ValidationStep -Id 'cross/wire_worker_reads_linux' -Name 'Worker reads the vectors the Linux build produced (Node on Windows)' `
            -Stage $CrossStage -Areas $CrossArea, 'Direct / Relay' -File $Node -Arguments @('--test', 'test/wire.test.js') -Directory $Lobby -Timeout 900 `
            -Needs 'linux/wire_vectors' -Data @{ Tool = 'node'; Target = ''; Requires = @('linux/wire_vectors') } `
            -OnStart { param($step) @{ SSF2T_WIRE_VECTORS = (Join-Path $script:Run.Directory 'linux-vectors.txt') } } -Precheck {
            param($step)
            if (-not $Node) { return @{ Status = 'NOT RUN'; Detail = 'node not found' } }
            & $LinuxVectorsReady $step
        })

    # A game on Windows and one on Linux in the same match, on the virtual network between them.
    $PlayWithLinux = {
        param($step)
        $step.Arguments += @('--distro', $LinuxWork.Distro, '--linux-player', "$($LinuxWork.Build)/$($step.Data.Target)",
            '--linux-node', $LinuxInfo['node_path'], '--linux-source', $LinuxWork.Work)
    }
    foreach ($image in 'base013', 'tu023') {
        $digests = New-ValidationStep -Id "cross/secret_determinism_$image" -Name "pre-release-stability: the same fights of Evil Ryu and Violent Ken on Windows and on Linux ($image)" `
            -Stage 'Windows against Linux' -Areas $CrossArea -File $Node -Directory $Root -Timeout 900 -Precheck {
            param($step)
            if (-not $Node) { return @{ Status = 'NOT RUN'; Detail = 'node not found' } }
            foreach ($program in $step.Data.Target, 'ssf2t_secret_determinism_defect_tests') {
                $block = Get-BuildBlock $program
                if (-not $block) { $block = Get-LinuxBlock $program }
                if ($block) { return $block }
            }
        } -OnStart {
            param($step)
            $step.Arguments += @('--distro', $LinuxWork.Distro, '--linux', $LinuxWork.Build)
        } -Arguments @((Join-Path $Root 'tests\fight_digests.mjs'), '--image', $image, '--windows', $BuildDir) `
            -Data @{ Target = 'ssf2t_secret_determinism_tests'; Requires = @('windows/build', "linux/secret_determinism_$image", "linux/secret_determinism_${image}_addresses_from_heap"); Targets = @{} }
        $digests.Needs = @('linux/gate')
        Add-Step $digests
        foreach ($side in 'windows', 'linux') {
            $first, $other = if ($side -eq 'windows') { 'Windows', 'Linux' } else { 'Linux', 'Windows' }
            foreach ($case in @(
                    @('hosts', 'cross', "a real match, $first hosts and $other joins, then the other way"),
                    @('record', 'record', "$first against ${other}: guessed results taken back, one record of every match"),
                    @('evening', 'evening', "$first against ${other}: $EveningTitle"))) {
                $suffix, $scenario, $title = $case
                $match = New-FightMatchStep -Id "cross/fight_match_${image}_${side}_$suffix" -Name "$title ($image)" `
                    -In $CrossArea -Image $image -What '--scenario', $scenario, '--host', $side -Stage 'Windows against Linux' -OnStart $PlayWithLinux
                $match.Needs = @('linux/gate')
                $match.Data.Requires = @('windows/build', "linux/fight_match_${image}_$(if ($scenario -eq 'cross') { 'direct' } else { $scenario })")
                Add-Step $match
            }
            $match = New-FightMatchStep -Id "cross/pre_release_match_${image}_${side}_secrets" -Name '' `
                -In $CrossArea -Image $image -What '--scenario', 'secrets_cross', '--host', $side -Stage 'Windows against Linux' -OnStart $PlayWithLinux
            $match.Name = "pre-release-stability: Evil Ryu and Violent Ken in a match, $first hosts and $other joins ($image)"
            $match.Needs = @('linux/gate')
            $match.Data.Requires = @('windows/build', "linux/pre_release_match_${image}_secrets")
            Add-Step $match
            $match = New-FightMatchStep -Id "cross/results_match_${image}_$side" -Name '' -Target 'ssf2t_results_match_player' `
                -In $CrossArea -Image $image -What '--scenario', 'results_cross', '--host', $side -Stage 'Windows against Linux' -OnStart $PlayWithLinux
            $match.Name = "release-050-parity: $first hosts and $other joins, $ResultsTitle ($image)"
            $match.Needs = @('linux/gate')
            $match.Data.Requires = @('windows/build', "linux/results_match_$image")
            Add-Step $match
        }
        foreach ($case in @(
                @('platform_sends_inputs_swapped', 'inputs Linux sends in another byte order'),
                @('platform_rolls_back_differently', 'a rollback that goes wrong on Linux alone'),
                @('transport_differs', 'a relay only one of the two systems uses'))) {
            $defect, $title = $case
            $match = New-FightMatchStep -Id "cross/fight_match_${image}_$defect" -Name "counterproof between Windows and Linux: $title is caught ($image)" `
                -In $CrossArea -Image $image -What '--defect', $defect, '--host', 'windows' -Stage 'Windows against Linux' `
                -Target 'ssf2t_fight_player_defect' -OnStart $PlayWithLinux
            $match.Needs = @('linux/gate')
            $match.Data.Requires = @('windows/build', "linux/fight_match_${image}_wrong_state_restored")
            Add-Step $match
        }
    }
    foreach ($step in $Plan) { if ($step.Id -match '^cross/(fight|pre_release|results)_match_') { $step.Precheck = $MatchReady } }
}

# ---- Selection -------------------------------------------------------------------------------------------------

function Get-LeftOutReason($Step) {
    if ($Step.Platform -eq 'Windows' -and -not $IncludeWindows) { return "-Platform $Platform" }
    if ($Step.Id -like 'linux/*' -and $Step.Data.LinuxId -in $LinuxPeerSteps -and ($SkipRuntime -or -not $IncludeWindows)) {
        return 'needs the Windows build of the same run'
    }
    if ($SkipRuntime -and $Step.Platform -eq 'Windows' -and $Step.Data.Requires -contains 'windows/build') { return '-SkipRuntime' }
    if ($SkipRuntime -and $Step.Id -in 'windows/build', 'windows/release_updater_build') { return '-SkipRuntime' }
}

$ById = @{}
foreach ($step in $Plan) { $ById[$step.Id] = $step }

$StepIds = @{}
if ($IncludeWindows) { $StepIds['Windows'] = @($Plan | Where-Object Id -like 'windows/*' | ForEach-Object { $_.Id -replace '^windows/', '' }) }
if ($IncludeLinux -and -not $LinuxWork.Error) { $StepIds['Linux'] = @($linuxPlan | ForEach-Object { $_.Id }) }

if ($ListIssues) {
    $all = Resolve-Issues $Registry @($Registry.Issues.Keys | ForEach-Object { [int]$_ }) $StepIds
    foreach ($entry in $all.Issues) {
        $counts = @($StepIds.Keys | Sort-Object -Descending | ForEach-Object { $prefix = "$($_.ToLowerInvariant())/*"; "$_ $(@($entry.Tests -like $prefix).Count)" })
        Write-Host ('#{0,-4} {1,-32} {2}' -f $entry.Number, $entry.Title, ($counts -join ', '))
        $optional = $Registry.Issues["$($entry.Number)"].optional
        if ($optional) { Write-Host "      optional: $optional" }
    }
    foreach ($line in $all.Missing) { Write-Host $line -ForegroundColor Red }
    if ($LinuxWork.Error) { Write-Host "Linux tests cannot be listed: $($LinuxWork.Error)" -ForegroundColor Yellow }
    Stop-ValidationInterrupt
    exit $(if ($all.Missing.Count) { 1 } else { 0 })
}

# The scope of -Issue: the tests of the issues and what they need, whether or not this run can execute all of it.
$IssueList = @()
$IssueScope = $null
$IssueTests = $null
if ($IssueNumbers.Count) {
    $resolved = Resolve-Issues $Registry $IssueNumbers $StepIds
    if ($resolved.Missing.Count) {
        foreach ($line in $resolved.Missing) { Write-Host $line -ForegroundColor Red }
        Stop-ValidationInterrupt
        exit 1
    }
    $IssueList = $resolved.Issues
    $IssueScope = [Collections.Generic.HashSet[string]]::new()
    $IssueTests = [Collections.Generic.HashSet[string]]::new()
    foreach ($entry in $IssueList) {
        if ($LinuxWork.Error -and $ById['linux/environment']) { $entry.Tests = @($entry.Tests) + 'linux/environment' }
        $entry.Steps = @(Get-IssueClosure $entry.Tests $ById)
        if ($SkipLinux -and $Platform -ne 'Windows') { $entry.Steps = @($entry.Steps) + 'linux/gate' }
        $IssueScope.UnionWith([string[]]@($entry.Steps))
        $IssueTests.UnionWith([string[]]@($entry.Tests))
    }
}

$selected = [Collections.Generic.HashSet[string]]::new()
$wanted = [Collections.Generic.Queue[object]]::new()
foreach ($step in $Plan) {
    if ($step.Id -eq 'linux/gate' -or (Get-LeftOutReason $step) -or ($IssueTests -and -not $IssueTests.Contains($step.Id))) { continue }
    if ($step.Id -eq 'linux/environment' -or (Test-ValidationFilter $Filter $step.Id $step.Name)) { $wanted.Enqueue($step) }
}
$matched = @($wanted | Where-Object { $_.Id -ne 'linux/environment' }).Count
if (-not $matched -and ($Filter.Count -or -not $wanted.Count)) {
    Write-Host "No step matches $CommandLine (use -List to see the step ids and names)." -ForegroundColor Red
    if ($LinuxWork.Error) { Write-Host "Linux steps cannot be listed: $($LinuxWork.Error)" -ForegroundColor Yellow }
    Stop-ValidationInterrupt
    exit 1
}
while ($wanted.Count) {
    $step = $wanted.Dequeue()
    if (-not $selected.Add($step.Id)) { continue }
    foreach ($id in $step.Data.Requires) { if ($ById[$id] -and -not (Get-LeftOutReason $ById[$id])) { $wanted.Enqueue($ById[$id]) } }
}

if ($List) {
    $stage = ''
    foreach ($step in $Plan | Where-Object { $selected.Contains($_.Id) }) {
        if ($step.Stage -ne $stage) { $stage = $step.Stage; Write-Host "== $stage" }
        Write-Host ('  {0,-52} {1}' -f $step.Id, $step.Name)
    }
    if ($LinuxWork.Error) { Write-Host "Linux steps cannot be listed: $($LinuxWork.Error)" -ForegroundColor Yellow }
    foreach ($entry in $IssueList) { Write-Host "Issue #$($entry.Number) - $($entry.Title): $($entry.Tests.Count) tests" }
    Write-Host "$($selected.Count) steps"
    $listed = if ([Ssf2tValidationInterrupt2]::Requested) { 1 } else { 0 }
    Stop-ValidationInterrupt
    exit $listed
}

# A partial run compiles only what it runs; the whole selection builds the one aggregate target.
$buildTargets = @(Get-PartialBuildTargets $Plan $selected)
if ($buildTargets.Count) { $BuildData.Targets = $buildTargets }

# ---- Parity summary --------------------------------------------------------------------------------------------

function Get-ParityResults {
    foreach ($step in $script:Run.Steps.Values) {
        $state = if ($step.Status -eq 'PASS') { 'PASS' } elseif ($step.Status -eq 'SKIPPED') { 'NOT RUN' } else { 'FAIL' }
        if (-not $step.External) { [pscustomobject]@{ What = $step.Name; Areas = $step.Areas; Status = $state; Platform = $step.Platform } }
        elseif (-not $step.Reported -and $state -eq 'FAIL') { [pscustomobject]@{ What = $step.Name; Areas = $step.Areas; Status = $state; Platform = 'Linux' } }
        if ($step.Platform -eq 'Windows' -and $step.Id -like 'windows/global_feature_parity*') {
            foreach ($target in $TargetAreas.Keys) {
                $targetState = if ($step.Status -eq 'SKIPPED') { 'NOT RUN' } elseif ($step.Reused -or $step.Data.Targets[$target] -eq 'PASS') { 'PASS' } else { 'FAIL' }
                [pscustomobject]@{ What = "$($step.Name) ($target)"; Areas = @($TargetAreas[$target]); Status = $targetState; Platform = 'Windows' }
            }
        }
    }
    $LinuxResults
}

function Get-AreaLine([string]$Label, [object[]]$Mine, [string]$Suffix = '', [string]$Pass = 'PASS') {
    $failed = @($Mine | Where-Object Status -eq 'FAIL').Count
    $passed = @($Mine | Where-Object Status -eq 'PASS').Count
    $skipped = @($Mine | Where-Object Status -eq 'NOT RUN').Count
    $text = if ($failed) { "FAIL ($failed of $($Mine.Count) checks)" }
    elseif (-not $passed) { 'NOT RUN' }
    elseif ($skipped) { "PASS ($passed checks, $skipped not run)" }
    else { "$Pass ($passed checks)$Suffix" }
    '  {0,-46}{1}' -f $Label, $text
}

$ParityFooter = {
    $results = @(Get-ParityResults)
    $windows = @($Areas | ForEach-Object {
            $area = $_
            Get-AreaLine $(if ($AreaLabels.ContainsKey($area)) { $AreaLabels[$area] } else { $area }) @($results | Where-Object { $_.Platform -eq 'Windows' -and $_.Areas -contains $area }) })
    $linuxOrder = @($LinuxAreas | Where-Object { $_ -ne 'Linux test.sh gate' }) + @('Linux environment', 'Linux test.sh gate' | Where-Object { $_ -eq 'Linux test.sh gate' -or -not $LinuxAreas.Contains($_) })
    $linux = @($linuxOrder | ForEach-Object {
            $area = $_
            $mine = @($results | Where-Object { $_.Platform -eq 'Linux' -and $_.Areas -contains $area })
            if ($mine.Count) { Get-AreaLine $area $mine ' (WSL)' $(if ($area -in 'Linux clipboard runtime', 'Linux test.sh --build-dir') { 'EXECUTED PASS' } else { 'PASS' }) } })
    $both = @(
        Get-AreaLine $CrossArea @($results | Where-Object { $_.Areas -contains $CrossArea })
        Get-AreaLine 'Global feature parity (both platforms)' @($results | Where-Object { $_.Areas -contains 'Global feature parity' -or $_.Areas -contains 'Linux global feature parity' }))
    ''
    'Parity:'
    if ($windows.Count) { 'Windows, executed on Windows'; $windows }
    if ($linux.Count) {
        $where = $LinuxInfo['distro'] ?? $LinuxWork.Distro
        "Linux, executed in WSL$(if ($where) { " ($where)" })"
        $environment = @($LinuxInfo.Keys | Where-Object { $_ -in 'glibc', 'compiler', 'cmake', 'ninja', 'node', 'highest_glibc' } | ForEach-Object { "$_=$($LinuxInfo[$_])" })
        if ($environment.Count) { "  $($environment -join '; ')" }
        $linux
    }
    if ($both.Count) { 'Windows and Linux together'; $both }
    ''
    'MANUAL RUNTIME VALIDATION (not covered by this script; needs the real game, a window, audio, a pad or two machines):'
    '  - rendering, presentation and aspect ratios on screen (D3D12 and Vulkan)'
    '  - physical controllers and keyboard feel in the launcher and in game'
    '  - audio output and the desktop/window-manager integration of the Linux AppImage'
    '  - online play between real peers across NATs (direct UDP and relay)'
}

# Function names of crash addresses, from the symbols of the build that crashed. An ELF module is named with file offsets.
function Invoke-Symbolizer([string]$File, [string[]]$ToolArgs) {
    $info = [Diagnostics.ProcessStartInfo]::new($File)
    foreach ($argument in $ToolArgs) { $info.ArgumentList.Add($argument) }
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardInput = $true
    $info.RedirectStandardOutput = $true
    $process = [Diagnostics.Process]::Start($info)
    try {
        $process.StandardInput.Close()
        $output = $process.StandardOutput.ReadToEndAsync()
        if (-not $process.WaitForExit(30000)) { $process.Kill($true); throw 'no answer within 30 s' }
        return @($output.Result -split "`r?`n")
    } finally { $process.Dispose() }
}

$ResolveSymbols = {
    param($platform, $module, $offsets)
    $addresses = @($offsets)
    if ($platform -eq 'Linux') {
        if (-not $LinuxWork.Build) { return }
        $object = "$($LinuxWork.Build)/$module"
        $segments = @(Invoke-Symbolizer 'wsl.exe' @('-d', $LinuxWork.Distro, '--exec', 'readelf', '-lW', $object) |
                Where-Object { $_ -match '^\s*LOAD\s+(0x\w+)\s+(0x\w+)\s+0x\w+\s+(0x\w+)' } | ForEach-Object { , @([long]$Matches[1], [long]$Matches[2], [long]$Matches[3]) })
        $addresses = @($offsets | ForEach-Object {
                $offset = [long]$_
                $segment = $segments | Where-Object { $offset -ge $_[0] -and $offset -lt $_[0] + $_[2] } | Select-Object -First 1
                '0x{0:x}' -f $(if ($segment) { $offset - $segment[0] + $segment[1] } else { $offset }) })
        $output = Invoke-Symbolizer 'wsl.exe' (@('-d', $LinuxWork.Distro, '--exec', 'llvm-symbolizer-20', '--no-inlines', "--obj=$object") + $addresses)
    } else {
        $output = Invoke-Symbolizer (Join-Path (Get-VisualStudioRoot) 'VC\Tools\Llvm\x64\bin\llvm-symbolizer.exe') (@('--relative-address', '--no-inlines', "--obj=$(Join-Path $BuildDir $module)") + $addresses)
    }
    $names = @{}
    $blocks = @(($output -join "`n").Trim() -split "`n`n")
    for ($index = 0; $index -lt $blocks.Count -and $index -lt $offsets.Count; $index++) {
        $name = ($blocks[$index] -split "`n")[0]
        if ($name -and $name -ne '??') { $names[$offsets[$index]] = $name }
    }
    return $names
}

# ---- What each result rests on (step-keys.mjs) ------------------------------------------------------------------

# Never taken from an earlier run: builds, what makes files for other steps, and scripts whose tools and SDK are not hashed.
$AlwaysRuns = 'windows/build', 'windows/runner_log_producer', 'windows/release_updater_build', 'windows/update_helper_release', 'windows/codegen_verify', 'windows/guest_code',
    'windows/rexglue_*', 'windows/release_check', 'windows/package_security*', 'windows/package_integrity*', 'windows/character_packages_script', 'linux/*', 'cross/wire_*'

function Get-StepKeyRequest($Step) {
    foreach ($pattern in $AlwaysRuns) { if ($Step.Id -like $pattern) { return } }
    if ($Step.Run -or -not $Step.File) { return }
    $programs = @(if ($Step.Data.Player) { $Step.Data.Player } elseif ($Step.Data.Target) { Join-Path $BuildDir "$($Step.Data.Target).exe" })
    if ($Step.Id -like 'cross/secret_determinism_*') { $programs += Join-Path $BuildDir 'ssf2t_secret_determinism_defect_tests.exe' }
    $reads = if (-not $programs.Count) { 'source' } elseif ($Step.File -eq $Node -or $Step.OnStart) { 'source/tests', 'source/server' }
    if ($Step.Id -eq 'windows/mutations_cpp') { $reads = @($reads) + 'built:CMakeCache.txt' }
    $definition = @($Config, (Split-Path $Step.File -Leaf), $Step.Directory, "$($Step.Data.Service)") + $Step.Arguments
    return @{ id = $Step.Id; definition = $definition -join "`n"; programs = $programs; suite = [bool]$programs.Count; reads = @($reads | Where-Object { $_ }) }
}

function Invoke-StepKeys([string[]]$ToolArgs) {
    $output = @(& $Node (Join-Path $PSScriptRoot 'step-keys.mjs') @ToolArgs 2>&1 | ForEach-Object { "$_" })
    if ($LASTEXITCODE) { throw "tools\step-keys.mjs: $($output -join ' ')" }
    return $output
}

# Made twice: before the build for what needs none, and after it for the programs. Without a key a step simply runs.
$StepKeys = @{}
$StepKeyStates = [Collections.Generic.List[string]]::new()
function Add-StepKeys([bool]$Built) {
    $name = if ($Built) { 'keys-built' } else { 'keys-scripts' }
    if ($StepKeyStates -contains $name) { return }
    $StepKeyStates.Add($name)
    $requests = @($script:Run.Steps.Values | Where-Object { -not $_.Status -and [bool]($_.Data.Requires -contains 'windows/build') -eq $Built } | ForEach-Object { Get-StepKeyRequest $_ })
    if (-not $Node -or -not $requests.Count) { return }
    $request = Join-Path $script:Run.Directory "$name-request.json"
    $state = Join-Path $script:Run.Directory "$name.json"
    Write-LfFile $request (ConvertTo-Json @{ root = $Root; build = $BuildDir; libraries = @($BuildDir); steps = $requests } -Depth 5)
    try {
        foreach ($line in Invoke-StepKeys $request, $state) { $id, $key = $line -split "`t", 2; $StepKeys[$id] = $key }
    } catch { $script:Run.Log.WriteLine("No result of this run can be used by -Resume: $($_.Exception.Message)") }
}

# A match between the two systems also rests on what Linux ran.
$KeyOfStep = {
    param($step)
    Add-StepKeys ($step.Data.Requires -contains 'windows/build')
    $key = $StepKeys[$step.Id]
    if (-not $key -or $step.Id -notlike 'cross/*') { return $key }
    $linux = @($step.Data.Requires | Where-Object { $_ -like 'linux/*' } | ForEach-Object { "$($script:Run.Steps[$_].Key)" })
    if (-not $linux.Count -or @($linux | Where-Object { -not $_ }).Count) { return }
    $hash = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes($linux -join "`n"))).ToLowerInvariant()
    return "$key;linux=$($hash.Substring(0, 16))"
}
$ChangedStepKeys = {
    foreach ($name in $StepKeyStates) {
        $state = Join-Path $script:Run.Directory "$name.json"
        if (Test-Path -LiteralPath $state) { Invoke-StepKeys '--changed', $state }
    }
}

if ([Ssf2tValidationInterrupt2]::Requested) {
    Write-Host 'SSF2T VALIDATION INTERRUPTED (before the run started; nothing was executed)' -ForegroundColor Red
    Stop-ValidationInterrupt
    exit 1
}

# ---- Run -------------------------------------------------------------------------------------------------------

$Run = New-Validation (Join-Path $Root 'build\logs\validation') 'SSF2T HD Remix' $CommandLine $JobCount $ShowVerbose `
    $ShowFailures $FailFast
$Run.Symbolizer = $ResolveSymbols
$Run.Footer = if (-not $IssueScope) { $ParityFooter }
$Run.Issues = $IssueList
$Run.Scope = $Config
$Run.Resume = [bool]$Resume
$Run.ResumeCommand = $ResumeCommand
$Run.Limit = 60.0 * $MaxMinutes
$Run.LongFirst = $true
$Run.KeyOf = $KeyOfStep
$Run.ChangedKeys = $ChangedStepKeys
$finished = $false
try {
    $commit = "$(& git -C $Root rev-parse --short HEAD 2>$null)"
    $Run.Commit = $commit
    $changes = @(& git -C $Root status --porcelain 2>$null).Count
    $Run.Header.Add("Windows:  $([Environment]::OSVersion.VersionString), PowerShell $($PSVersionTable.PSVersion), $([Environment]::ProcessorCount) logical processors, $JobCount job(s)")
    $Run.Header.Add("Project:  commit $commit ($changes uncommitted path(s)), $Config, build folder $BuildDir")
    if ($Node) { $Run.Header.Add("Node:     $(& $Node --version) ($Node)") }
    foreach ($line in $Run.Header) { $Run.Log.WriteLine($line) }
    # Steps outside the issues of this run are not part of it; those inside it that are left out count against it.
    $steps = @($Plan | Where-Object { -not $IssueScope -or $IssueScope.Contains($_.Id) })
    foreach ($step in $steps) { Add-ValidationStep $Run $step }
    foreach ($step in $steps) {
        if ($selected.Contains($step.Id)) { continue }
        $reason = Get-LeftOutReason $step
        Complete-ValidationStep $Run $step 'SKIPPED' "left out by $(if ($reason) { $reason } else { '-Filter' })"
    }
    if (-not $IncludeLinux -and (-not $IssueScope -or $IssueScope.Contains('linux/gate'))) {
        $gate = New-ValidationStep -Id 'linux/gate' -Name 'Linux gate' -Stage 'Linux gate process' -Platform 'Linux' -Data @{ Requires = @() }
        Add-ValidationStep $Run $gate
        Complete-ValidationStep $Run $gate 'SKIPPED' "left out by $(if ($SkipLinux) { '-SkipLinux' } else { "-Platform $Platform" })"
    }
    Invoke-ValidationSteps $Run $steps
    $finished = $true
} catch {
    $Run.Error = "$($_.Exception.Message) $($_.ScriptStackTrace)"
    $Run.Log.WriteLine("Runner error: $($Run.Error)")
    $finished = $true
} finally {
    $code = Complete-Validation $Run -Interrupted:(-not $finished)
    Stop-ValidationInterrupt
    # A pipeline that was stopped all the same never gets past this block.
    if (-not $finished) { exit $code }
}
exit $code
