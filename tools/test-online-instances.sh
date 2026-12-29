#!/usr/bin/env bash
# Checks tools/online-instances.sh without starting the game. -Stop and -Status run against a process table kept in
# memory, then against stand-in shells that end when they are signaled; no process is ever ended by force. The files the
# run makes in the given new folder are removed one by one, only its own. --defect NAME puts one defect into a copy of the
# script (or of the cleanup) and passes only when a check catches it.
#   tools/test-online-instances.sh <new folder> [--defect NAME]
set -uo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
work="$(realpath -m "${1:?a new folder for the test}")"
defect=""
if [ "${2:-}" = --defect ]; then defect="${3:?a defect}"; fi
[ ! -e "$work" ] || { echo "$work already exists"; exit 2; }
main="$work/main" instances="$work/instances é"
user1="$instances/player1/user_data" user2="$instances/player2/user_data"
script="$here/online-instances.sh"

checks=0
declare -A failed=()
check() { # name, command...
  local name="$1"
  shift
  checks=$((checks + 1))
  if ! "$@" && [ -z "${failed[$name]:-}" ]; then
    failed[$name]=1
    echo "  $([ -n "$defect" ] && echo caught || echo FAIL) $name: $*"
    [ -z "${out:-}" ] || sed 's/^/    | /' <<< "$out"
  fi
}

# Deletes only the named files and then the named folders, one at a time and never through a link. Kept as text so that
# a counterproof can change it.
cleanup="$(cat <<'CLEANUP'
owned() { # path
  local full parent
  full="$(realpath -ms "$1")"
  case "$full" in "$work"/*) ;; *) return 1 ;; esac
  parent="$(dirname "$full")"
  while [ "${#parent}" -gt "${#work}" ]; do
    [ ! -L "$parent" ] || return 1
    parent="$(dirname "$parent")"
  done
}
remove_files() { # names inside the run folder
  local name
  for name in "$@"; do
    if owned "$work/$name"; then rm -f -- "$work/$name"; fi
  done
}
remove_folders() { # names inside the run folder, deepest first
  local name
  for name in "$@"; do
    owned "$work/$name" || continue
    if [ -L "$work/$name" ]; then rm -f -- "$work/$name"; elif [ -d "$work/$name" ]; then rmdir -- "$work/$name" 2>/dev/null; fi
  done
  if [ -d "$work" ]; then rmdir -- "$work" 2>/dev/null; fi
}
CLEANUP
)"
unchanged_cleanup="$cleanup"

# Caught by the process table alone: these runs make no profiles.
in_memory=' other_process_taken other_program_selected reused_pid_accepted player_ignored repeat_has_effect wrong_target forced_although_closed failure_stops_the_rest left_open_reported_closed '

replacement=""
if [ -n "$defect" ]; then
  target=script
  case "$defect" in
    localhost_service) old='environment=(-u SSF2T_LOBBY ' new='environment=("SSF2T_LOBBY=ws://127.0.0.1:1/" ' expected=official ;;
    shared_profile) old='"--user_data_root=$folder/user_data")' new='"--user_data_root=$instances/player1/user_data")' expected=separate ;;
    identity_copied) old='mkdir -p "$folder/user_data" "$folder/logs"' new='mkdir -p "$folder/user_data" "$folder/logs"; cp "$copy_from/online_identity.ini" "$folder/user_data/"' expected=identity ;;
    same_controller) old='[ "$controller1" != "$controller2" ] ||' new='true ||' expected=controllers ;;
    linked_profile) old='[ ! -L "$path" ] ||' new='true ||' expected=linked ;;
    main_profile) old='real="$(realpath -m "$folder/user_data")"' new='real=/nowhere' expected=main ;;
    held_profile_opened) old=' || is_held "$number"' new='' expected=held ;;
    both_audible) old='muted=1; fi' new='muted=; fi' expected=audio ;;
    other_process_taken) old='[ "$argument" = "--user_data_root=$instances/player$2/user_data" ] && return 0' new='return 0' expected=others ;;
    other_program_selected) old='[ "$(process_executable "$1")" = "$executable" ] || return 1' new='true' expected=programs ;;
    reused_pid_accepted) old='is_player_process "$1" "$3" && [ "$(process_started "$1")" = "$2" ]' new='is_player_process "$1" "$3"' expected=reused ;;
    player_ignored) old='is_same "$pid" "$started" "$1" || continue' new='is_same "$pid" "$started" "$1" && [ "$1" != 1 ] || continue' expected=closed ;;
    repeat_has_effect) old='found="$(player_processes "$1")"' new='found="$(player_processes "$1")"; [ -n "$found" ] || request_close 4194305' expected=repeat ;;
    wrong_target) old='if ! request_close "$pid"; then' new='if ! request_close "$((pid + 4194304))"; then' expected=targets ;;
    forced_although_closed) old='if is_same "$pid" "$started" "$1"; then force_close' new='if true; then force_close' expected=forced ;;
    failure_stops_the_rest) old='echo "Player $1: process $pid could not be closed"' new='echo "Player $1: process $pid could not be closed"; exit 1' expected=partial ;;
    left_open_reported_closed) old='then left+=("$pid"); fi' new='then :; fi' expected=report ;;
    temporaries_kept) target=cleanup old='then rm -f -- "$work/$name"; fi' new='then :; fi' expected=temporaries ;;
    persistent_as_temporary) target=cleanup old='case "$full" in "$work"/*) ;; *) return 1 ;; esac' new=':' expected=persistent ;;
    *) echo "no such defect: $defect"; exit 2 ;;
  esac
  if [ "$target" = cleanup ]; then text="$cleanup"; else text="$(cat "$script")"; fi
  rest="${text#*"$old"}"
  if [[ "$text" != *"$old"* || "$rest" == *"$old"* ]]; then echo "the text must be there once: $old"; exit 2; fi
  if [ "$target" = cleanup ]; then cleanup="${text/"$old"/"$new"}"; else replacement="${text/"$old"/"$new"}"; fi
fi
eval "$cleanup"

mkdir -p "$work"
if [ -n "$replacement" ]; then
  script="$work/online-instances.sh"
  printf '%s\n' "$replacement" > "$script"
fi

# ---- -Stop and -Status on a process table in memory: nothing is read from or written to the profiles.

cat > "$work/table.sh" <<'TABLE'
# The process operations on a table in memory. FAKE_PLAYERS is "pid:player ...". A process asked to close ends while it is
# waited for; FAKE_IGNORES stay open when asked, FAKE_STAYS also when forced, FAKE_REFUSES cannot be asked, and
# FAKE_CHANGE alters process 11 or 12 between being found and being closed.
declare -A fake_program=() fake_argument=() fake_begun=() fake_gone=() fake_asked=()
fake_order=()
entry() { fake_order+=("$1"); fake_program[$1]="$2"; fake_argument[$1]="$3"; fake_begun[$1]="$4"; }
# Processes that are nobody's, some of them very close to a player's.
fake_user="$instances/player1/user_data"
entry 901 /elsewhere/ssf2t_hd_remix "--user_data_root=$fake_user" 1
entry 902 "${executable}2" "--user_data_root=$fake_user" 1
entry 903 "$executable" "--user_data_root=$copy_from" 1
entry 904 "$executable" "--user_data_root=${fake_user}2" 1
entry 905 "$executable" "--other_root=$fake_user" 1
entry 906 "$executable" "" 1
entry 907 "" "--user_data_root=$fake_user" 1
entry 908 "$executable" "--user_data_root=$fake_user" ""
entry 909 /usr/bin/nano "--user_data_root=$instances/player2/user_data" 1
for record in ${FAKE_PLAYERS:-}; do
  entry "${record%:*}" "$executable" "--user_data_root=$instances/player${record#*:}/user_data" 100
done

has_word() { [[ " $1 " == *" $2 "* ]]; }
alive() { [ -z "${fake_gone[$1]:-}" ] && [ -n "${fake_program[$1]+x}" ]; }
list_processes() { local pid; for pid in "${fake_order[@]}"; do if alive "$pid"; then echo "$pid"; fi; done; }
process_executable() { alive "$1" && [ -n "${fake_program[$1]}" ] && echo "${fake_program[$1]}"; }
process_arguments() { alive "$1" && [ -n "${fake_argument[$1]}" ] && printf '%s\0' program "${fake_argument[$1]}"; }
process_started() { alive "$1" && echo "${fake_begun[$1]}"; }
request_close() {
  if has_word "${FAKE_REFUSES:-}" "$1"; then return 1; fi
  echo "asked $1"
  fake_asked[$1]=1
  if [ "$1" = 11 ]; then
    case "${FAKE_CHANGE:-}" in
      reused_before) fake_begun[12]=200 ;;
      ended_before) fake_gone[12]=1 ;;
    esac
  fi
}
force_close() {
  echo "forced $1"
  if ! has_word "${FAKE_STAYS:-}" "$1"; then fake_gone[$1]=1; fi
}
pause() {
  local pid
  for pid in "${!fake_asked[@]}"; do
    if [ "${FAKE_CHANGE:-}" = reused_after ] && [ "$pid" = 11 ]; then fake_begun[$pid]=200
    elif ! has_word "${FAKE_IGNORES:-} ${FAKE_STAYS:-}" "$pid"; then fake_gone[$pid]=1; fi
  done
}
TABLE

nowhere="$work/no instances"
table() { # players, ignores, stays, refuses, change, options...
  local players="$1" ignores="$2" stays="$3" refuses="$4" change="$5"
  shift 5
  out="$(FAKE_PLAYERS="$players" FAKE_IGNORES="$ignores" FAKE_STAYS="$stays" FAKE_REFUSES="$refuses" FAKE_CHANGE="$change" \
    bash "$script" -InstanceRoot "$nowhere" -CopyFrom "$work/no main" -Executable "$work/program" -ProcessAdapter "$work/table.sh" "$@" 2>&1)"
  code=$?
}
ids() { sed -n "s/^$1 //p" <<< "$out" | sort -n | tr '\n' ' '; }
says() { grep -qF -- "$1" <<< "$out"; }
no_bystander() { ! grep -qE '^(asked|forced) 90' <<< "$out"; }

stop_in_memory() {
  table '11:1 22:2' '' '' '' '' -Status
  check others says 'Player 1: running (process 11)'
  check others says 'Player 2: running (process 22)'
  check targets [ -z "$(ids asked)" ]

  table '11:1 22:2' '' '' '' '' -Stop
  check closed [ "$code" = 0 ]
  check closed says 'Player 1: closed'
  check closed says 'Player 2: closed'
  check targets [ "$(ids asked)" = '11 22 ' ]
  check programs no_bystander
  check forced [ -z "$(ids forced)" ]

  table '' '' '' '' '' -Stop
  check repeat [ "$code" = 0 ]
  check repeat [ -z "$(ids asked)$(ids forced)" ]
  check repeat says 'Player 1: not running'
  check repeat says 'Player 2: not running'

  table '22:2' '' '' '' '' -Stop
  check closed [ "$code" = 0 ]
  check targets [ "$(ids asked)" = '22 ' ]
  check closed says 'Player 1: not running'

  table '11:1 22:2' '' '' '' '' -Stop -Player 2
  check targets [ "$(ids asked)" = '22 ' ]

  table '11:1 12:1 22:2' '' '' '' ended_before -Stop
  check reused [ "$(ids asked)" = '11 22 ' ]
  table '11:1 12:1 22:2' '' '' '' reused_before -Stop
  check reused [ "$(ids asked)" = '11 22 ' ]
  check reused [ -z "$(ids forced)" ]
  table '11:1 22:2' 11 '' '' reused_after -Stop
  check reused [ -z "$(ids forced)" ]

  table '11:1 22:2' 11 '' '' '' -Stop
  check forced [ "$code" = 0 ]
  check forced [ "$(ids forced)" = '11 ' ]

  table '11:1 22:2' '' '' 11 '' -Stop
  check partial [ "$(ids asked)" = '22 ' ]
  check partial says 'Player 2: closed'
  check report [ "$code" != 0 ]
  check report says 'Player 1: still open (process 11)'

  table '11:1 22:2' '' 11 '' '' -Stop
  check report [ "$code" != 0 ]
  check report says 'Player 1: still open'
  check report says 'Player 2: closed'

  check persists [ ! -e "$nowhere" ]
  out=""
}

# ---- Profiles on disk; the "game" is a headless script that records what it was given.

run() { # options...
  : > "$work/started-1"
  : > "$work/started-2"
  out="$(SSF2T_LOBBY=ws://127.0.0.1:1/ bash "$script" -InstanceRoot "$instances" -CopyFrom "$main" -GameData "$work/game data" -Executable "$work/program" "$@" 2>&1)"
}
# The stand-in runs on its own, so its record is waited for.
started() { local tries; for ((tries = 0; tries < 50; ++tries)); do [ -s "$work/started-$1" ] && return 0; sleep 0.1; done; return 1; }
not_started() { sleep 0.3; [ ! -s "$work/started-$1" ]; }
has() { grep -qxF -- "$2" "$1" 2>/dev/null; }
lacks() { [ -f "$1" ] && ! grep -qE -- "$2" "$1"; }
refused() { ! run "$@"; }
absent() { [ ! -e "$1" ]; }

profiles() {
  mkdir -p "$main" "$work/foreign" "$work/linked/player1" "$work/broken"
  printf '%s\n' 'resolution_scale = 2' 'ssf2t_online_name = "Main"' 'ssf2t_online_enabled = true' \
    'ssf2t_online_connection_test = "udp 7001,7002"' 'ssf2t_launcher_x = 5' 'fullscreen = true' '[video]' 'vsync = true' > "$main/settings.toml"
  echo 'token=secret' > "$main/online_identity.ini"
  cat > "$work/program" <<'PROGRAM'
#!/usr/bin/env bash
# ssf2t-online-instance/1
{
  printf '%s\n' "input=$SSF2T_LOCAL_INPUT" "mute=$SSF2T_LOCAL_MUTE" "logs=$SSF2T_LOCAL_LOGS" "lobby=${SSF2T_LOBBY:-}"
  printf '%s\n' "$@"
} > "$(dirname "$0")/record-$SSF2T_LOCAL_PLAYER.new"
mv "$(dirname "$0")/record-$SSF2T_LOCAL_PLAYER.new" "$(dirname "$0")/started-$SSF2T_LOCAL_PLAYER"
PROGRAM
  chmod +x "$work/program"
  echo 'a build without test instances' > "$work/old"
  chmod +x "$work/old"

  run
  check two started 1
  check two started 2
  check official has "$work/started-1" 'lobby='
  check official has "$work/started-2" 'lobby='
  check separate has "$work/started-1" "--user_data_root=$user1"
  check separate has "$work/started-2" "--user_data_root=$user2"
  check separate has "$work/started-2" "logs=$instances/player2/logs"
  check controllers has "$work/started-1" 'input=pad1'
  check controllers has "$work/started-2" 'input=pad2'
  check audio has "$work/started-1" 'mute='
  check audio has "$work/started-2" 'mute=1'
  check identity absent "$user1/online_identity.ini"
  check identity absent "$user2/online_identity.ini"
  check settings has "$user2/settings.toml" 'ssf2t_online_name = "Player-2"'
  check settings has "$user2/settings.toml" 'resolution_scale = 2'
  check settings has "$user2/settings.toml" 'fullscreen = false'
  check settings lacks "$user2/settings.toml" 'online_enabled|connection_test|launcher_x|Main|fullscreen = true'

  echo 'ssf2t_online_enabled = true' >> "$user1/settings.toml"
  echo 'token=kept' > "$user1/online_identity.ini"
  run -Controller1 keyboard -Controller2 pad1 -Audio Both
  check persists has "$user1/settings.toml" 'ssf2t_online_enabled = true'
  check persists has "$user1/online_identity.ini" 'token=kept'
  check controllers started 2
  check controllers has "$work/started-1" 'input=keyboard'
  check controllers has "$work/started-2" 'input=pad1'
  check audio has "$work/started-2" 'mute='
  run -Audio Muted -Player 2
  check audio started 2
  check audio has "$work/started-2" 'mute=1'
  check two not_started 1

  check controllers refused -Controller1 pad1 -Controller2 pad1
  check main refused -CopyFrom "$user1" -DryRun
  check 'old build' refused -Executable "$work/old"

  echo 'not a folder' > "$work/broken/player2"
  check start refused -InstanceRoot "$work/broken"
  check start started 1
  check start not_started 2

  echo 'someone else' > "$work/foreign/keep.txt"
  ln -s "$work/foreign" "$work/linked/player1/user_data"
  check linked refused -InstanceRoot "$work/linked" -DryRun
  check linked [ "$(ls -A "$work/foreign")" = keep.txt ]
  check main has "$main/online_identity.ini" 'token=secret'

  exec 9> "$user1/online_instance.lock"
  flock -n 9
  run
  check held not_started 1
  check held started 2
  exec 9>&-
  out=""
}

# Real listing, identification and waiting; the request to close is a file the stand-in ends on. Nothing is forced: a
# stand-in that is never signaled ends by itself.
stand_ins() {
  cat > "$work/standin" <<'STANDIN'
# signal, lock, ready, then the profile argument that identifies it
if [ -n "$2" ]; then exec 8> "$2"; flock -n 8 || exit 4; fi
: > "$3"
for ((tries = 0; tries < 300; ++tries)); do
  [ -e "$1" ] && exit 0
  sleep 0.1
done
exit 3
STANDIN
  cat > "$work/cooperative.sh" <<'ADAPTER'
request_close() {
  echo "asked $1"
  if [ "$1" = "$PID_1" ]; then : > "$RUN/stop-1"; fi
  if [ "$1" = "$PID_2" ]; then : > "$RUN/stop-2"; fi
}
force_close() { echo "forced $1"; }
ADAPTER
  local shell one two other tries
  shell="$(readlink "/proc/$$/exe")"
  "$shell" "$work/standin" "$work/stop-1" "$user1/online_instance.lock" "$work/ready-1" "--user_data_root=$user1" &
  one=$!
  "$shell" "$work/standin" "$work/stop-2" "$user2/online_instance.lock" "$work/ready-2" "--user_data_root=$user2" &
  two=$!
  "$shell" "$work/standin" "$work/stop-3" "" "$work/ready-3" "--user_data_root=$work/no build/user_data" &
  other=$!
  for ((tries = 0; tries < 100; ++tries)); do
    [ -e "$work/ready-1" ] && [ -e "$work/ready-2" ] && [ -e "$work/ready-3" ] && break
    sleep 0.1
  done
  echo 'progress' > "$user1/save.bin"

  out="$(bash "$script" -InstanceRoot "$instances" -Executable "$shell" -Status 2>&1)"
  check others says "Player 1: running (process $one)"
  check others says "Player 2: running (process $two)"
  out="$(PID_1=$one PID_2=$two RUN="$work" bash "$script" -InstanceRoot "$instances" -Executable "$shell" -ProcessAdapter "$work/cooperative.sh" -Stop 2>&1)"
  code=$?
  check closed [ "$code" = 0 ]
  check closed says 'Player 1: closed'
  check closed says 'Player 2: closed'
  check forced [ -z "$(ids forced)" ]
  check others [ -n "$(readlink "/proc/$other/exe")" ]
  : > "$work/stop-1"
  : > "$work/stop-2"
  : > "$work/stop-3"
  wait "$one"
  check closed [ $? = 0 ]
  wait "$two"
  check closed [ $? = 0 ]
  wait "$other"
  check released flock -n "$user1/online_instance.lock" true
  check released flock -n "$user2/online_instance.lock" true
  check persists has "$user1/online_identity.ini" 'token=kept'
  check persists has "$user1/save.bin" 'progress'
  out=""
}

files=(table.sh online-instances.sh program old standin cooperative.sh started-1 started-2 record-1.new record-2.new
  ready-1 ready-2 ready-3 stop-1 stop-2 stop-3 main/settings.toml main/online_identity.ini broken/player2
  broken/player1/user_data/settings.toml
  broken/player1/user_data/online_identity.ini foreign/settings.toml linked/player2/user_data/settings.toml)
folders=()
for number in 1 2; do
  for name in settings.toml online_identity.ini online_instance.lock save.bin; do
    files+=("instances é/player$number/user_data/$name")
  done
  folders+=("instances é/player$number/user_data" "instances é/player$number/logs" "instances é/player$number")
done
folders+=('instances é' main broken/player1/user_data broken/player1/logs broken/player1 broken linked/player1/user_data
  linked/player1/logs linked/player1 linked/player2/user_data linked/player2/logs linked/player2 linked foreign)

stop_in_memory
if [[ "$in_memory" != *" $defect "* ]]; then
  profiles
  [ -n "$defect" ] || stand_ins

  # What may be deleted, decided without deleting anything.
  for path in "$here/../build/user_data/settings.toml" "$(dirname "$work")/someone.txt" "$work-other/file" "$work"; do
    check persistent eval '! owned "$path"'
  done
  check persistent eval '! owned "$work/linked/player1/user_data/keep.txt"'
  check temporaries owned "$work/program"
  remove_files linked/player1/user_data/keep.txt
  check persistent [ -f "$work/foreign/keep.txt" ]
  files+=(foreign/keep.txt)
fi
remove_files "${files[@]}"
remove_folders "${folders[@]}"
check temporaries [ ! -e "$work" ]
# After a counterproof of the cleanup, the unchanged one still removes what the run made.
if [ -e "$work" ]; then
  eval "$unchanged_cleanup"
  remove_files "${files[@]}"
  remove_folders "${folders[@]}"
fi

echo "online instances script: $checks checks, ${#failed[@]} failed"
if [ -n "$defect" ]; then
  [ -n "${failed[$expected]:-}" ] && exit 0
  echo "the defect $defect was not caught"
  exit 1
fi
[ "${#failed[@]}" = 0 ]
