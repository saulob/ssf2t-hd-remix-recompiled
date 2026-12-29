#!/usr/bin/env bash
# Opens two copies of the game on this PC to test online play between them. Each has its own profile, controller, UDP
# port and window; both use the official online service. docs/online-instances.md explains it.
#   ./tools/online-instances.sh [-Players 2] [-Player 1|2] [-Controller1 keyboard|pad1..pad4] [-Controller2 ...]
#     [-Audio Player1|Player2|Both|Muted] [-Status] [-Stop] [-DryRun]
#     [-Executable FILE] [-GameData FOLDER] [-InstanceRoot FOLDER] [-CopyFrom FOLDER]
#     [-ProcessAdapter FILE]  (tests: replaces some of the process operations below)
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
players=2 player=0 controller1=pad1 controller2=pad2 audio=Player1 status=0 stop=0 dry=0
executable="$root/out/build/linux-amd64-release/ssf2t_hd_remix"
game_data="$root/game/extracted"
instances="$root/build/online-instances"
copy_from=""
adapter=""

fail() { echo "$*" >&2; exit 1; }
while [ $# -gt 0 ]; do
  case "$1" in
    -Status) status=1; shift; continue ;;
    -Stop) stop=1; shift; continue ;;
    -DryRun) dry=1; shift; continue ;;
  esac
  [ $# -ge 2 ] || fail "$1 needs a value"
  case "$1" in
    -Players) players="$2" ;;
    -Player) player="$2" ;;
    -Controller1) controller1="$2" ;;
    -Controller2) controller2="$2" ;;
    -Audio) audio="$2" ;;
    -Executable) executable="$2" ;;
    -GameData) game_data="$2" ;;
    -InstanceRoot) instances="$2" ;;
    -CopyFrom) copy_from="$2" ;;
    -ProcessAdapter) adapter="$2" ;;
    *) fail "Unknown option $1" ;;
  esac
  shift 2
done
[ "$players" = 2 ] || fail "-Players is 2"
[[ "$player" =~ ^[012]$ ]] || fail "-Player is 1 or 2"
for one in "$controller1" "$controller2"; do
  [[ "$one" =~ ^(keyboard|pad[1-4])$ ]] || fail "A controller is keyboard or pad1 to pad4"
done
[[ "$audio" =~ ^(Player1|Player2|Both|Muted)$ ]] || fail "-Audio is Player1, Player2, Both or Muted"

executable="$(realpath -m "$executable")"
game_data="$(realpath -m "$game_data")"
instances="$(realpath -ms "$instances")"
copy_from="$(realpath -m "${copy_from:-$(dirname "$executable")/user_data}")"

# In src/local_session.h too: a program without it gives no player its own controller, window or name.
marker='ssf2t-online-instance/1'
# Window placement, the online choice, the cheats and the logging choice stay with the main folder.
own_keys='^[[:space:]]*(ssf2t|hcu)_(launcher_(x|y|width|height|maximized|fullscreen)|online_(enabled|name|ping_display|connection_test)|infinite_time|enable_akuma|enable_ultra_fighters)[[:space:]]*=|^[[:space:]]*(detailed_logging|fullscreen)[[:space:]]*='

# A link or the main user folder would give two players one profile, or a player the profile of normal play.
assert_own_folders() {
  local folder="$instances/player$1" path real
  for path in "$instances" "$folder" "$folder/user_data" "$folder/logs"; do
    [ ! -L "$path" ] || fail "$path is a link to another folder. Remove the link; nothing was changed."
  done
  real="$(realpath -m "$folder/user_data")"
  case "$real/" in "$copy_from"/*) fail "Player $1 would use the main user folder $copy_from. Choose another -InstanceRoot." ;; esac
  case "$copy_from/" in "$real"/*) fail "Player $1 would use the main user folder $copy_from. Choose another -InstanceRoot." ;; esac
}

# The game holds this file while it uses the profile.
is_held() {
  local lock="$instances/player$1/user_data/online_instance.lock"
  [ -e "$lock" ] && ! flock -n "$lock" true
}

# The process operations -Status and -Stop use.
list_processes() {
  local entry
  for entry in /proc/[0-9]*; do echo "${entry#/proc/}"; done
}
process_executable() { readlink "/proc/$1/exe" 2>/dev/null; }
process_arguments() { cat "/proc/$1/cmdline" 2>/dev/null; }
# When it started, in clock ticks since boot: an id is given to another program after its process ends.
process_started() {
  local line fields
  line="$(cat "/proc/$1/stat" 2>/dev/null)" || return 1
  read -ra fields <<< "${line##*) }"
  echo "${fields[19]:-}"
}
request_close() { kill -TERM "$1"; }
force_close() { kill -KILL "$1"; }
pause() { sleep 0.1; }
# shellcheck disable=SC1090
if [ -n "$adapter" ]; then . "$adapter"; fi

# This program on this profile. A process whose program or arguments cannot be read is nobody's.
is_player_process() { # pid player
  [ "$(process_executable "$1")" = "$executable" ] || return 1
  local argument
  while IFS= read -r -d '' argument; do
    [ "$argument" = "--user_data_root=$instances/player$2/user_data" ] && return 0
  done < <(process_arguments "$1")
  return 1
}

is_same() { # pid started player
  is_player_process "$1" "$3" && [ "$(process_started "$1")" = "$2" ]
}

player_processes() { # player; prints "pid started"
  local pid started
  for pid in $(list_processes); do
    is_player_process "$pid" "$1" || continue
    started="$(process_started "$pid")" || continue
    if [ -n "$started" ]; then echo "$pid $started"; fi
  done
}

# Asked to close first and ended only if it stays, each time only while it is still the process that was found.
# Fails when the player is still open.
stop_player() {
  local record pid started tries found left=()
  found="$(player_processes "$1")"
  while read -r pid started; do
    [ -n "$pid" ] && is_same "$pid" "$started" "$1" || continue
    if ! request_close "$pid"; then
      echo "Player $1: process $pid could not be closed"
    else
      for ((tries = 0; tries < 80; ++tries)); do
        is_same "$pid" "$started" "$1" || break
        pause
      done
      if is_same "$pid" "$started" "$1"; then force_close "$pid" || echo "Player $1: process $pid could not be ended"; fi
    fi
  done <<< "$found"
  while read -r pid started; do
    if [ -n "$pid" ] && is_same "$pid" "$started" "$1"; then left+=("$pid"); fi
  done <<< "$found"
  if [ "${#left[@]}" -gt 0 ]; then
    echo "Player $1: still open (process ${left[*]})"
    return 1
  fi
  echo "Player $1: $([ -n "$found" ] && echo closed || echo 'not running')"
}

initialize_profile() {
  local folder="$instances/player$1" settings name
  mkdir -p "$folder/user_data" "$folder/logs"
  settings="$folder/user_data/settings.toml"
  name="ssf2t_online_name = \"Player-$1\""
  if [ ! -e "$settings" ]; then
    {
      # Top-level keys go first: a table header ends them.
      printf '%s\nfullscreen = false\n' "$name"
      if [ -f "$copy_from/settings.toml" ]; then grep -vE "$own_keys" "$copy_from/settings.toml" || true; fi
    } > "$settings"
  elif ! grep -qE '^[[:space:]]*ssf2t_online_name[[:space:]]*=' "$settings"; then
    { printf '%s\n' "$name"; cat "$settings"; } > "$settings.new"
    mv "$settings.new" "$settings"
  fi
}

if [ "$player" = 0 ]; then wanted=(1 2); else wanted=("$player"); fi

if [ "$status" = 1 ]; then
  for number in "${wanted[@]}"; do
    running="$(player_processes "$number" | cut -d' ' -f1 | tr '\n' ' ')"
    echo "Player $number: $([ -n "$running" ] && echo "running (process ${running% })" || echo 'not running')"
    echo "  profile: $instances/player$number/user_data"
    echo "  logs:    $instances/player$number/logs"
  done
  exit 0
fi
if [ "$stop" = 1 ]; then
  open=0
  for number in "${wanted[@]}"; do stop_player "$number" || open=1; done
  exit "$open"
fi

[ "$player" != 0 ] || [ "$controller1" != "$controller2" ] || fail "Both players have $controller1. Give each its own controller."
for number in "${wanted[@]}"; do assert_own_folders "$number"; done
if [ "$dry" = 0 ]; then
  [ -x "$executable" ] || fail "Not built yet: $executable"
  grep -q -a -F "$marker" "$executable" || fail "$executable was built before the test instances. Build the game again."
fi

for number in "${wanted[@]}"; do
  if [ -n "$(player_processes "$number")" ] || is_held "$number"; then
    echo "Player $number is already open; it is left as it is."
    continue
  fi
  initialize_profile "$number"
  folder="$instances/player$number"
  if [ "$number" = 1 ]; then controller="$controller1"; else controller="$controller2"; fi
  muted=""
  if [ "$audio" != Both ] && [ "$audio" != "Player$number" ]; then muted=1; fi
  arguments=("--game_data_root=$game_data" "--user_data_root=$folder/user_data")

  echo "Player $number"
  echo "  profile:    $folder/user_data"
  echo "  logs:       $folder/logs"
  echo "  controller: $controller"
  echo "  sound:      $([ -n "$muted" ] && echo off || echo on)"
  echo "  service:    official"
  # SSF2T_LOBBY is cleared: the test instances use the official service.
  environment=(-u SSF2T_LOBBY "SSF2T_LOCAL_PLAYER=$number" "SSF2T_LOCAL_INPUT=$controller" "SSF2T_LOCAL_MUTE=$muted"
    "SSF2T_LOCAL_LOGS=$folder/logs")
  if [ "$dry" = 1 ]; then
    echo "  would run:  $executable ${arguments[*]}"
  else
    (cd "$(dirname "$executable")" && env "${environment[@]}" nohup "$executable" "${arguments[@]}" >/dev/null 2>&1 &)
  fi
done
