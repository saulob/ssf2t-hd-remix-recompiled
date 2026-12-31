#!/usr/bin/env bash
# The headless parity gate on Linux. tools/test.ps1 runs it inside WSL (UbuntuBuild: Ubuntu 20.04, glibc 2.31) and folds its results
# into the one Windows+Linux parity summary; it also works on its own on a Linux machine. Nothing opens a window, plays
# audio or starts the game: it compiles the real production sources, builds and runs the C++ suites, runs the Worker
# and a local lobby (also behind TLS), stages and scans a fixture AppDir, runs a fixture AppImage in extract-and-run
# mode, and inspects the built binaries. A check that cannot run fails; nothing is reported NOT RUN.
#
#   tools/test.sh                         --prepare, then --build-dir on the folder it prepared
#   tools/test.sh --prepare               sync this checkout into ~/ssf2t-linux-build (SSF2T_WORK, else UB_WORK), install the patched
#                                         runtime, configure out/build/parity there, and print @@BUILD <folder>
#   tools/test.sh --build-dir DIR         build the test targets in a configured folder (the sources are the ones its
#                                         CMakeCache names) and run everything
#   tools/test.sh --emit-vectors FILE     also write the wire vectors this Linux build produces
#   tools/test.sh --peer-vectors FILE     also check them, and the Worker, against vectors another platform printed
#   tools/test.sh --check-environment     only check that this machine can run the gate (Ubuntu 20.04, glibc 2.31, tools)
#   tools/test.sh --list                  print the step ids and names, run nothing
#   tools/test.sh --cpu-matrix            also offer the issue 17 matrix, which is not part of the gate
#   tools/test.sh --akuma-matrix          the same for the issue 13 matrix
#   tools/test.sh --check-ids --only ID,ID  only say whether every id is a step, run nothing; @FILE reads the ids from FILE
#   tools/test.sh --filter PATTERN        only the steps whose id or name matches (repeatable; * and ? are wildcards),
#                                         with what they need; --only ID,ID takes exact ids
#   tools/test.sh --jobs N                steps run at once (default 1, at most UB_JOBS under ub-run)
#   tools/test.sh --timeout SECONDS       limit of every test step
#   tools/test.sh --times FILE            seconds the steps took before ("id<TAB>seconds"): the long ones start first
#   tools/test.sh --limit SECONDS         start no step that would not end in time and stop at the limit; those steps are PENDING
#                                         or CANCELLED, and the run does not pass
#   tools/test.sh --reuse FILE            earlier results ("id<TAB>key"): a step whose key is still the same is not run again
#   tools/test.sh --log-dir DIR           keep each step's stdout and stderr in DIR/<id>.out and .err, not on the terminal
#
# The real game images in game/analysis are read in place (never copied). The patched ReXGlue runtime is built on the
# first run (git and network needed once), as are Node.js and the AppImage runtime when the machine has none.
set -uo pipefail
[[ -z ${UB_RUN_ID:-} && " $* " != *" --check-environment "* && " $* " != *" --list "* && " $* " != *" --check-ids "* && -x /opt/ubuntu-build/bin/ub-run ]] && exec /opt/ubuntu-build/bin/ub-run --project ssf2t --config test -- bash "$0" "$@"

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${SSF2T_WORK:-${UB_WORK:-$HOME/ssf2t-linux-build}}"
BUILD_DIR=""
EMIT_VECTORS=""
PEER_VECTORS=""
CHECK_ENVIRONMENT=0
PREPARE=0
LIST=0
CHECK_IDS=0
ONLY=""
FILTERS=()
CPU_MATRIX=0
AKUMA_MATRIX=0
JOBS=1
TIMEOUT=""
LOG_DIR=""
TIMES=""
LIMIT=""
REUSE=""
ORIGINAL=("$@")
# A name of tools/issues.json stands for its patterns; anything else is a pattern itself.
add_filter() {
  local expanded
  expanded="$(python3 -I -c 'import json, sys
for name in json.load(open(sys.argv[1], encoding="utf-8"))["filters"].get(sys.argv[2], [sys.argv[2]]): print(name)' \
    "$(dirname "${BASH_SOURCE[0]}")/issues.json" "$1")" || { echo "tools/issues.json could not be read" >&2; exit 2; }
  [[ $1 != issue-17-matrix ]] || CPU_MATRIX=1
  [[ $1 != issue-13-matrix ]] || AKUMA_MATRIX=1
  local -a names
  mapfile -t names <<<"$expanded"
  FILTERS+=("${names[@]}")
}
while [ $# -gt 0 ]; do
  case "$1" in
    --check-environment) CHECK_ENVIRONMENT=1 ;;
    --prepare) PREPARE=1 ;;
    --build-dir) [ $# -ge 2 ] || { echo "--build-dir needs a folder" >&2; exit 2; }; BUILD_DIR="$(realpath "$2")"; shift ;;
    --emit-vectors) [ $# -ge 2 ] || { echo "--emit-vectors needs a file" >&2; exit 2; }; EMIT_VECTORS="$(realpath -m "$2")"; shift ;;
    --peer-vectors) [ $# -ge 2 ] || { echo "--peer-vectors needs a file" >&2; exit 2; }; PEER_VECTORS="$(realpath "$2")"; shift ;;
    --list) LIST=1 ;;
    --cpu-matrix) CPU_MATRIX=1 ;;
    --akuma-matrix) AKUMA_MATRIX=1 ;;
    --check-ids) CHECK_IDS=1 ;;
    --only) [ $# -ge 2 ] || { echo "--only needs step ids" >&2; exit 2; }; ONLY="$2"; shift
      [[ $ONLY != @* ]] || ONLY="$(tr -d '\r' <"${ONLY#@}")" ;;
    --filter) [ $# -ge 2 ] || { echo "--filter needs a pattern" >&2; exit 2; }
      add_filter "$2"
      shift ;;
    --jobs) [[ ${2:-} =~ ^[1-9][0-9]?$ ]] || { echo "--jobs needs a number" >&2; exit 2; }; JOBS="$2"; shift ;;
    --timeout) [[ ${2:-} =~ ^[1-9][0-9]*$ ]] || { echo "--timeout needs seconds" >&2; exit 2; }; TIMEOUT="$2"; shift ;;
    --times) [ -f "${2:-}" ] || { echo "--times needs a file" >&2; exit 2; }; TIMES="$(realpath "$2")"; shift ;;
    --reuse) [ -f "${2:-}" ] || { echo "--reuse needs a file" >&2; exit 2; }; REUSE="$(realpath "$2")"; shift ;;
    --limit) [[ ${2:-} =~ ^[1-9][0-9]*$ ]] || { echo "--limit needs seconds" >&2; exit 2; }; LIMIT="$2"; shift ;;
    --log-dir) [ $# -ge 2 ] || { echo "--log-dir needs a folder" >&2; exit 2; }; LOG_DIR="$(realpath -m "$2")"; shift ;;
    *) echo "Unknown option: $1" >&2; exit 2 ;;
  esac
  shift
done

[ -z "${UB_JOBS:-}" ] || [ "$JOBS" -le "$UB_JOBS" ] || JOBS="$UB_JOBS"

[ "$(uname -s)" = Linux ] || { echo "ERROR: runs on Linux only (tools/test.ps1 is the Windows script)" >&2; exit 1; }

declare -A PIDS=()
TMP="$(mktemp -d)"
kill_step() {  # pid signal
  kill "-$2" -- "-$1" 2>/dev/null || kill "-$2" "$1" 2>/dev/null
}
cleanup() {
  local pid id
  for pid in "${PIDS[@]}"; do kill_step "$pid" KILL; done
  for id in "${!PIDS[@]}"; do publish_output "$id"; done
  rm -rf "$TMP"
}
trap cleanup EXIT
trap 'exit 143' INT TERM HUP

RESULTS=()  # "status|what|area;area;..."
fail() { echo "ERROR: $*" >&2; exit 1; }
. "$ROOT/tools/linux-policy.sh"
. "$ROOT/tools/linux-work.sh"

A_ENV="Linux environment"
A_PROD="Linux production compile paths"
A_B13="Linux Base013"
A_TU="Linux TU023"
A_PAIR="Linux Base013/TU023 pairs"
A_HOOK="Linux hooks and patches"
A_GFP="Linux global feature parity"
A_T_B13="Linux/Base013 feature set"
A_T_TU="Linux/TU023 feature set"
A_PLAT="Linux platform paths"
A_WS="Linux WebSocket/OpenSSL"
A_NET="Linux online protocol"
A_RELAY="Linux Direct/Relay"
A_PM="Linux Player Match"
A_RB="Linux Rollback"
A_FZ="Linux Frame Zero"
A_MULTI="Linux multiple fights/matches"
A_WORKER="Linux Worker and local lobby"
A_WIRE="Linux wire vectors"
A_CTRL="Linux launcher controller"
A_SET="Linux settings"
A_KEYS="Linux keyboard/hotkeys"
A_DISP="Linux display"
A_GPU="Linux graphics adapter"
A_ACH="Linux achievements"
A_CLIP="Linux clipboard runtime"
A_BDIR="Linux test.sh --build-dir"
A_CRASH="Linux crash reporting"
A_DATA="Linux user data/AppImage paths"
A_UPD="Linux self-updater"
A_PKG="Linux packaging policy"
A_GLIBC="Linux GLIBC <= 2.31"
A_RPATH="Linux RPATH/RUNPATH"
A_DEPS="Linux dynamic dependencies"
A_CORE="Linux core runtime"
A_LOC="Linux localization pt-BR"
A_FIGHT="Linux fight telemetry"
A_DASH="Linux dashboard"
A_RECENT="Linux recent matches"
A_ABUSE="Linux abuse protection"
A_CHARS="Linux character analytics"
A_MATCHUPS="Linux matchup analytics"
A_GATE="Linux test.sh gate"
AREAS=("$A_ENV" "$A_BDIR" "$A_PROD" "$A_B13" "$A_TU" "$A_PAIR" "$A_HOOK" "$A_GFP" "$A_T_B13" "$A_T_TU" "$A_PLAT" "$A_WS" "$A_NET"
  "$A_RELAY" "$A_PM" "$A_RB" "$A_FZ" "$A_MULTI" "$A_WORKER" "$A_WIRE" "$A_CTRL" "$A_SET" "$A_KEYS" "$A_DISP" "$A_GPU"
  "$A_ACH" "$A_CLIP" "$A_CRASH" "$A_DATA" "$A_UPD" "$A_PKG" "$A_GLIBC" "$A_RPATH" "$A_DEPS" "$A_CORE" "$A_LOC" "$A_FIGHT" "$A_DASH" "$A_RECENT" "$A_ABUSE" "$A_CHARS" "$A_MATCHUPS" "$A_GATE")
TARGETS=("linux/base013|$A_T_B13" "linux/tu023|$A_T_TU")

A_CROSS="Windows/Linux wire compatibility"
[ -z "$BUILD_DIR" ] || [ "$LIST" = 1 ] || for area in "${AREAS[@]}"; do echo "@@AREA $area"; done

record() {  # status what areas
  RESULTS+=("$1|$2|$3")
  echo "@@RESULT $1|$2|$3"
  [ "$1" = FAIL ] && echo "PARITY FAIL: $2 (${3//;/, })"
  return 0
}

# A step that names its own results writes them here; they reach record() when it ends.
step_record() { echo "$1|$2|$3" >>"$REC"; }

# ---- Steps -------------------------------------------------------------------------------------------------------

STEP_IDS=()
declare -A S_WHAT=() S_AREAS=() S_LIMIT=() S_ALONE=() S_NEEDS=() S_EXE=() S_CMD=() STATUS=() T0=()

step() {  # id what areas limit alone needs exes command...   (needs: "x" must pass, "~x" only has to end first)
  local id="$1"
  STEP_IDS+=("$id")
  S_WHAT[$id]="$2"
  S_AREAS[$id]="$3"
  S_LIMIT[$id]="$4"
  S_ALONE[$id]="$5"
  S_NEEDS[$id]="$6"
  S_EXE[$id]="$7"
  shift 7
  S_CMD[$id]="$(printf '%q ' "$@")"
}

in_lobby() { cd "$SRC/server/ssf2t-lobby" && "$NODE" "$@"; }
online_instances() { bash "$SRC/tools/test-online-instances.sh" "$TMP/online-instances-$BASHPID" "$@"; }
suite_run() { local exe="$1"; shift; "$BUILD/$exe" "$@"; }
runtime_check() { bash "$SRC/tools/build-patched-rexruntime.sh" --check "$SDK"; }
codegen_selftest() { python3 -I "$SRC/tools/find-missing-functions.py" --self-test; }
guest_code() { bash "$SRC/tools/check-guest-code.sh" "$SRC"; }
scripts_parse() {
  local script
  for script in "$SRC"/tools/*.sh; do bash -n "$script" || return 1; done
  sh -n "$SRC/packaging/linux/AppRun"
}
rexglue_stack() { bash "$SRC/tools/test-rexglue-stack.sh"; }
rexglue_counterproofs() { bash "$SRC/tools/test-sdk-counterproofs.sh"; }
rexglue_0161() { bash "$SRC/tools/test-rexglue-0161.sh"; }
package_security() { bash "$SRC/tools/test-package-security.sh" "$APPDIR_FIXTURE" "$@"; }
package_integrity() { bash "$SRC/tools/test-package-integrity.sh" "$@"; }
appimage_pins() { bash "$SRC/tools/test-appimage-release.sh" "$SRC"; }

runner_log() { bash "$ROOT/tools/test-runner-log.sh" "$@"; }

gate_self_test() {
  local BUILD="$TMP" REFUSED="" DETAIL="" file id state expected case now seconds starts
  local -A READY=() STATUS=() S_EXE=([probe]=ssf2t_never_built) S_NEEDS=([short]='' [long]='' [alone]='' [after]='~first' [first]='')
  local -A S_ALONE=([short]=0 [long]=0 [alone]=1 [after]=0 [first]=1) S_TIME=([short]=2 [long]=90 [alone]=300) WANTED=([short]=1 [long]=1 [alone]=1 [after]=1 [first]=1)
  local SELECTED=(short alone after long first)
  order_steps
  [ "${SELECTED[*]}" = "first long short after alone" ] || { echo "the steps start as ${SELECTED[*]}"; return 1; }
  for case in "|90|900|yes" "100|90|11|no" "100|90|9|yes" "100|100||no" "100|40||yes"; do
    IFS='|' read -r LIMIT_AT now seconds expected <<<"$case"
    S_TIME[probe]="$seconds" starts=no
    ! fits probe "$now" || starts=yes
    [ "$starts" = "$expected" ] || { echo "with limit|now|seconds of $case, the step starts: $starts"; return 1; }
  done
  for state in FAIL:BLOCKED PASS:FAIL; do
    STATUS[build_suites]="${state%:*}" expected="${state#*:}"
    if exe_ready probe || [ "$REFUSED" != "$expected" ]; then
      echo "a missing suite after a build that is ${state%:*} is '$REFUSED', not $expected"; return 1
    fi
  done

  # A failed build, with the two edges of the real one that always run.
  BUILD="$(mktemp -d)"
  printf '%s\n' 'rule copy' '  command = cp $in $out' 'rule broken' '  command = false' 'rule check' '  command = test -f checked' \
    '  description = Generated game code check' 'build check: check' 'build good: copy source || check' 'build bad: broken source' >"$BUILD/edges.ninja"
  { cat "$BUILD/edges.ninja"; printf '%s\n' 'rule renew' '  command = true' '  generator = 1' 'build force: phony' 'build build.ninja: renew force'; } >"$BUILD/build.ninja"
  touch "$BUILD/source" "$BUILD/checked"
  ninja -C "$BUILD" -f edges.ninja good >/dev/null || { echo "the small build failed"; return 1; }
  ! ninja -C "$BUILD" -n good | grep -q 'no work to do' || { echo "the small build has no edge that always runs"; return 1; }
  STATUS[build_suites]=FAIL
  for state in "good:yes:" "bad:no:" "good:no:checked" "good:no:source"; do
    IFS=: read -r id expected file <<<"$state"
    READY=() starts=no
    case "$file" in
      checked) rm "$BUILD/checked" ;;
      source) touch "$BUILD/checked"; touch -d '1 hour' "$BUILD/source" ;;
    esac
    ! program_ready "$id" || starts=yes
    [ "$starts" = "$expected" ] || { echo "after a failed build, with $state the program is ready: $starts"; return 1; }
  done
}

production_check() {
  local count
  if ! cmake --build "$BUILD" --target ssf2t_linux_production_check || [ ! -x "$BUILD/ssf2t_linux_production_check" ]; then
    step_record FAIL "production sources do not compile on Linux" "$A_PROD"
    return 1
  fi
  count="$(ninja -C "$BUILD" -t commands ssf2t_linux_production_check | grep -c 'CMakeFiles/ssf2t_linux_production_check[.]dir/.*[.]o ')"
  step_record PASS "production sources compile and link on Linux ($count source files, no game images)" "$A_PROD"
}

build_suites() { cmake --build "$BUILD" --target "${BUILD_TARGETS[@]}" -- -k 0; }

wait_for_port() {  # port
  for _ in $(seq 100); do
    (exec 3<>"/dev/tcp/127.0.0.1/$1") 2>/dev/null && return 0
    sleep 0.1
  done
  return 1
}

start_lobby() {  # port log
  "$NODE" "$SRC/server/ssf2t-lobby/local/server.js" --host 127.0.0.1 --port "$1" --db :memory: >"$2" 2>&1 &
  SERVERS+=("$!")
  trap 'kill "${SERVERS[@]}" 2>/dev/null' EXIT
  wait_for_port "$1" || { echo "the local lobby did not start:"; cat "$2"; return 1; }
}

with_lobby() {  # executable args...
  local port exe="$1"
  shift
  RANDOM=$BASHPID
  SERVERS=()
  port=$((18000 + RANDOM % 2000))
  start_lobby "$port" "$TMP/lobby-$BASHPID.log" || return 1
  SSF2T_LOBBY_TEST_URL="ws://127.0.0.1:$port/" "$BUILD/$exe" "$@"
}

lobby_integration() { with_lobby ssf2t_online_integration_tests; }

with_match_lobby() {  # service, executable args...; a lobby whose clock and life the suite controls
  local port service="$1" exe="$2"
  shift 2
  RANDOM=$BASHPID
  port=$((24000 + 2 * (RANDOM % 1000)))
  "$NODE" "$SRC/tests/match_lobby.mjs" --port "$port" --control $((port + 1)) --service "$service" >"$TMP/match-lobby-$BASHPID.log" 2>&1 &
  SERVERS=("$!")
  trap 'kill "${SERVERS[@]}" 2>/dev/null' EXIT
  wait_for_port $((port + 1)) || { echo "the local lobby did not start:"; cat "$TMP/match-lobby-$BASHPID.log"; return 1; }
  SSF2T_LOBBY_TEST_URL="ws://127.0.0.1:$port/" SSF2T_LOBBY_TEST_CONTROL="ws://127.0.0.1:$((port + 1))/" "$BUILD/$exe" "$@"
}

step_keys() { "$NODE" "$SRC/tests/step_keys_tests.mjs" "$@"; }
player_ending() { "$NODE" "$SRC/tests/player_ending_tests.mjs" "$@"; }

fight_match() {  # player args...
  local player="$BUILD/$1"
  shift
  "$NODE" "$SRC/tests/fight_match.mjs" --player "$player" "$@"
}

tls_front() {  # name; sets TLS_PORT and TLS_CERT
  local lobby_port
  RANDOM=$BASHPID
  SERVERS=()
  TLS_CERT="$TMP/$1.cert.pem"
  openssl req -x509 -newkey rsa:2048 -nodes -keyout "$TMP/$1.key.pem" -out "$TLS_CERT" -days 2 -subj "/CN=localhost" \
    -addext "subjectAltName=DNS:localhost" >/dev/null 2>&1
  [ -s "$TLS_CERT" ] || { echo "the test certificate could not be created"; return 1; }
  TLS_PORT=$((20000 + RANDOM % 2000))
  lobby_port=$((22000 + RANDOM % 2000))
  start_lobby "$lobby_port" "$TMP/$1.lobby.log" || return 1
  "$NODE" "$SRC/tests/tls_front.mjs" "$TMP/$1.key.pem" "$TLS_CERT" "$lobby_port" "$TLS_PORT" >"$TMP/$1.tls.log" 2>&1 &
  SERVERS+=("$!")
  wait_for_port "$TLS_PORT" || { echo "the TLS front did not start:"; cat "$TMP/$1.tls.log"; return 1; }
}

websocket_tls() {  # exe args...
  tls_front websocket || return 1
  SSF2T_TLS_TEST_URL="wss://localhost:$TLS_PORT/" SSF2T_TLS_TEST_CA="$TLS_CERT" "$BUILD/$1" "${@:2}"
}

integration_tls() {
  tls_front integration || return 1
  SSL_CERT_FILE="$TLS_CERT" SSL_CERT_DIR=/nonexistent SSF2T_LOBBY_TEST_URL="wss://localhost:$TLS_PORT/" \
    "$BUILD/ssf2t_online_integration_tests"
}

wire_vectors() {
  "$BUILD/ssf2t_wire_parity_tests" --print >"$VECTORS" || return
  [ -z "$EMIT_VECTORS" ] || cp "$VECTORS" "$EMIT_VECTORS"
}
wire_worker() { SSF2T_WIRE_VECTORS="$VECTORS" in_lobby --test test/wire.test.js; }
wire_peer() {
  [ -n "$PEER_VECTORS" ] || { echo "no Windows vectors were provided (--peer-vectors)"; return 1; }
  "$BUILD/ssf2t_wire_parity_tests" --peer "$PEER_VECTORS"
}
wire_worker_peer() {
  [ -n "$PEER_VECTORS" ] || { echo "no Windows vectors were provided (--peer-vectors)"; return 1; }
  SSF2T_WIRE_VECTORS="$PEER_VECTORS" in_lobby --test test/wire.test.js
}

# ---- Environment -------------------------------------------------------------------------------------------------

environment_problems() {
  local problems="" tool glibc version
  glibc="$(getconf GNU_LIBC_VERSION 2>/dev/null | cut -d' ' -f2)"
  version="$(. /etc/os-release 2>/dev/null && echo "${NAME:-} ${VERSION_ID:-}")"
  [ "$glibc" = "$MAX_GLIBC" ] || problems="$problems glibc is '$glibc', the baseline machine has $MAX_GLIBC (Ubuntu 20.04);"
  [ "$version" = "Ubuntu 20.04" ] || problems="$problems this is '$version', not Ubuntu 20.04;"
  for tool in clang-20 clang++-20 cmake ninja rsync readelf ldd openssl patchelf python3 unzip sha256sum curl objcopy tar unshare; do
    command -v "$tool" >/dev/null || problems="$problems $tool is not installed (tools/setup-linux-build-env.sh prepares a machine);"
  done
  echo "$problems"
}

if [ "$LIST$CHECK_IDS" = 00 ]; then  # --list and --check-ids run nothing
PROBLEMS="$(environment_problems)"
if [ "$CHECK_ENVIRONMENT" = 1 ]; then
  [ -z "$PROBLEMS" ] && exit 0
  echo "$PROBLEMS"
  exit 1
fi
echo "== Linux validation environment"
echo "@@ENV distro=$(. /etc/os-release && echo "$PRETTY_NAME")"
echo "@@ENV glibc=$(getconf GNU_LIBC_VERSION 2>/dev/null | cut -d' ' -f2)"
echo "@@ENV compiler=$(clang++-20 --version 2>/dev/null | sed -n 1p)"
echo "@@ENV cmake=$(cmake --version 2>/dev/null | sed -n 1p)"
echo "@@ENV ninja=$(ninja --version 2>/dev/null)"
if [ -n "$PROBLEMS" ]; then
  record FAIL "Linux validation environment is unavailable:$PROBLEMS" "$A_ENV;$A_GATE"
  echo "PARITY FAIL: Linux validation environment is unavailable:$PROBLEMS"
  exit 1
fi
[ -z "$BUILD_DIR" ] || record PASS "Linux validation environment (glibc $MAX_GLIBC, $(. /etc/os-release && echo "$PRETTY_NAME"))" "$A_ENV"

# ---- Work tree, runtime, build ----------------------------------------------------------------------------------

if [ -z "$BUILD_DIR" ]; then
  echo "== Source -> $WORK"
  sync_sources "$ROOT" "$WORK" || fail "cannot copy the sources to $WORK"
  echo "== ReXGlue SDK and patched runtime"
  ensure_sdk "$ROOT" "$WORK"
  echo "== Configure"
  bash "$WORK/tools/build-patched-rexruntime.sh" --clean-staged "$WORK/out/build/parity" --config Release || fail "cannot clean $WORK/out/build/parity"
  SDK_SOURCE="$(rexglue_sdk_source "$WORK" "$WORK/patches/rexglue-sdk/baseline.env")" || fail "no folder for the ReXGlue source"
  FRESH=()
  ! cache_names_other_sdk "$WORK/out/build/parity" "$SDK" || FRESH=(--fresh)
  (cd "$WORK" && cmake ${FRESH[@]+"${FRESH[@]}"} -S . -B "$WORK/out/build/parity" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-20     -DCMAKE_CXX_COMPILER=clang++-20 -DSSF2T_TITLE_UPDATE_IMAGE=ON \
    "-DSSF2T_SDK_SOURCE_DIR=$SDK_SOURCE" >/dev/null) || fail "cmake could not configure $WORK"
  echo "@@WORK $WORK"
  echo "@@BUILD $WORK/out/build/parity"
  [ "$PREPARE" = 1 ] && exit 0
  rm -rf "$TMP"
  exec bash "$WORK/tools/test.sh" --build-dir "$WORK/out/build/parity" "${ORIGINAL[@]}"
fi
fi

# what | executable and arguments | areas
SUITES=(
  "guest parity: counterparts in source|ssf2t_guest_parity_tests source|$A_B13;$A_TU;$A_PAIR;$A_HOOK"
  "guest parity: address pairs on the real images|ssf2t_guest_parity_tests pairs|$A_PAIR;$A_HOOK"
  "guest parity: Base013 fingerprints on the real image|ssf2t_guest_parity_tests base013|$A_B13;$A_HOOK"
  "guest parity: TU023 fingerprints on the real image|ssf2t_guest_parity_tests tu023|$A_TU;$A_HOOK"
  "release-050-parity: every hook and guest address is the same code or data in both images|ssf2t_hook_equivalence_tests --case=all|$A_B13;$A_TU;$A_PAIR;$A_HOOK"
  "release-050-parity counterproof: a hook without its Base013 side is caught|ssf2t_hook_equivalence_tests --defect=missing_base|$A_B13;$A_TU;$A_PAIR;$A_HOOK"
  "release-050-parity counterproof: a hook without its TU023 side is caught|ssf2t_hook_equivalence_tests --defect=missing_tu|$A_B13;$A_TU;$A_PAIR;$A_HOOK"
  "release-050-parity counterproof: an address that is wrong in one image is caught|ssf2t_hook_equivalence_tests --defect=shifted_address|$A_B13;$A_TU;$A_PAIR;$A_HOOK"
  "release-050-parity counterproof: a hook on another function is caught|ssf2t_hook_equivalence_tests --defect=other_function|$A_B13;$A_TU;$A_PAIR;$A_HOOK"
  "release-050-parity counterproof: a hook on a function with the same code but another purpose is caught|ssf2t_hook_equivalence_tests --defect=twin_function|$A_B13;$A_TU;$A_PAIR;$A_HOOK"
  "release-050-parity counterproof: a wrong return site is caught|ssf2t_hook_equivalence_tests --defect=shifted_site|$A_B13;$A_TU;$A_PAIR;$A_HOOK"
  "release-050-parity counterproof: a wrong data address is caught|ssf2t_hook_equivalence_tests --defect=shifted_data|$A_B13;$A_TU;$A_PAIR;$A_HOOK"
  "release-050-parity counterproof: the HUD name hook on its twin function is caught|ssf2t_hook_equivalence_tests --defect=name_twin|$A_B13;$A_TU;$A_PAIR;$A_HOOK"
  "release-050-parity counterproof: the connection status hook on another network function is caught|ssf2t_hook_equivalence_tests --defect=status_twin|$A_B13;$A_TU;$A_PAIR;$A_HOOK"
  "release-050-parity counterproof: a shifted connection status hook is caught|ssf2t_hook_equivalence_tests --defect=status_shifted|$A_B13;$A_TU;$A_PAIR;$A_HOOK"
  "release-050-parity counterproof: a hook moved to the same wrong function in both images is caught|ssf2t_hook_equivalence_tests --defect=role_moved_in_both|$A_B13;$A_TU;$A_PAIR;$A_HOOK"
  "global feature parity: source (every build and platform)|ssf2t_global_feature_parity_tests static|$A_GFP;$A_B13;$A_TU;$A_HOOK;$A_PLAT"
  "global feature parity: real images|ssf2t_global_feature_parity_tests images|$A_GFP;$A_B13;$A_TU;$A_HOOK"
  "guest build (both images in one program)|ssf2t_guest_build_tests|$A_B13;$A_TU"
  "game files|ssf2t_game_files_tests|$A_B13;$A_TU"
  "game files, base-only build|ssf2t_game_files_base_only_tests|$A_B13"
  "menu text|ssf2t_menu_text_tests|$A_HOOK;$A_PM"
  "localization pt-BR: registration, tables, placeholders, encoding (source)|ssf2t_localization_tests source|$A_LOC;$A_SET;$A_PLAT"
  "localization pt-BR: real game string tables and fonts|ssf2t_localization_tests game|$A_LOC;$A_B13;$A_TU;$A_HOOK"
  "localization pt-BR: runtime literals of both guest images and their reachability|ssf2t_localization_tests runtime|$A_LOC;$A_B13;$A_TU;$A_HOOK"
  "fight area|ssf2t_fight_area_tests|$A_HOOK;$A_DISP"
  "infinite time|ssf2t_infinite_time_tests|$A_HOOK;$A_KEYS;$A_SET"
  "wire bytes (tests/wire-vectors.txt)|ssf2t_wire_parity_tests|$A_WIRE;$A_NET;$A_RELAY"
  "platform parity|ssf2t_platform_parity_tests|$A_PLAT;$A_PKG;$A_CTRL"
  "user data|ssf2t_user_data_tests|$A_DATA"
  "relaunch|ssf2t_relaunch_tests|$A_DATA;$A_PLAT"
  "AppImage paths and the Linux self-updater (real folders)|ssf2t_linux_appimage_tests|$A_DATA;$A_UPD"
  "release-050-package-integrity counterproof: a part of an update left beside the AppImage is caught|ssf2t_linux_appimage_defect_tests --defect=partial_update_left|$A_UPD"
  "release-050-package-integrity counterproof: a new program that takes libraries from the old mount is caught|ssf2t_linux_appimage_defect_tests --defect=old_mount_kept|$A_UPD"
  "release-050-package-integrity counterproof: an update folder other users can open is caught|ssf2t_linux_appimage_defect_tests --defect=open_update_folder|$A_UPD"
  "clipboard (src/clipboard_sdl.cpp on SDL's offscreen video driver)|ssf2t_clipboard_sdl_tests|$A_CLIP;$A_NET"
  "release-050-parity: the graphics error message closes by controller, keyboard, mouse and window, without a renderer (SDL dummy driver)|ssf2t_notice_window_tests|$A_CTRL;$A_DISP"
  "release-050-parity counterproof: a message only a mouse can close is caught|ssf2t_notice_window_defect_tests --defect=no_controller|$A_CTRL;$A_DISP"
  "release-050-parity counterproof: a controller connected later that is ignored is caught|ssf2t_notice_window_defect_tests --defect=late_controller_ignored|$A_CTRL;$A_DISP"
  "release-050-parity counterproof: a button held since before that closes the message is caught|ssf2t_notice_window_defect_tests --defect=held_button_closes|$A_CTRL;$A_DISP"
  "release-050-parity counterproof: another window whose close ends the message is caught|ssf2t_notice_window_defect_tests --defect=any_window_closes|$A_CTRL;$A_DISP"
  "netplay packets|ssf2t_netplay_packet_tests|$A_NET;$A_RB"
  "pre-release-stability: a closed Akuma online, his portrait beside Evil Ryu, game folders with names of any language|ssf2t_select_safety_tests|$A_B13;$A_TU;$A_HOOK"
  "pre-release-stability counterproof: an Akuma nobody agreed on in reach online is caught|ssf2t_select_safety_defect_tests --defect=closed_akuma_reachable|$A_B13;$A_TU;$A_HOOK"
  "pre-release-stability counterproof: the guest's own way to a closed Akuma is caught|ssf2t_select_safety_defect_tests --defect=guest_grid_left_open|$A_B13;$A_TU;$A_HOOK"
  "pre-release-stability counterproof: an Akuma who loses his palette beside Evil Ryu is caught|ssf2t_select_safety_defect_tests --defect=akuma_palette_lent|$A_B13;$A_TU;$A_HOOK"
  "pre-release-stability counterproof: a file name of another language that stops the port is caught|ssf2t_select_safety_defect_tests --defect=names_need_code_page|$A_B13;$A_TU;$A_HOOK"
  "release-050-final-recovery counterproof: copies of the suite in one folder are caught|ssf2t_select_safety_defect_tests --defect=folder_shared|$A_B13;$A_TU;$A_GATE"
  "pre-release-stability: an online fight starts from one state on both sides, or ends for both in a limited time|ssf2t_fight_start_tests|$A_RB;$A_FZ;$A_PM"
  "pre-release-stability counterproof: a refused fight that holds both players is caught|ssf2t_fight_start_defect_tests --defect=refusal_never_ends|$A_RB;$A_FZ;$A_PM"
  "pre-release-stability counterproof: a player left waiting for an answer is caught|ssf2t_fight_start_defect_tests --defect=no_answer_never_ends|$A_RB;$A_FZ;$A_PM"
  "pre-release-stability counterproof: a slow start cut short is caught|ssf2t_fight_start_defect_tests --defect=stage_time_carried|$A_RB;$A_FZ;$A_PM"
  "pre-release-stability counterproof: a fight from two different states is caught|ssf2t_fight_start_defect_tests --defect=different_state_accepted|$A_RB;$A_FZ;$A_PM"
  "pre-release-stability counterproof: a match given up because its host was busy is caught|ssf2t_fight_start_defect_tests --defect=busy_host_given_up|$A_RB;$A_FZ;$A_PM"
  "post-040-review counterproof: a joiner left to run alone after a late or busy host is caught|ssf2t_fight_start_defect_tests --defect=held_start_dropped|$A_RB;$A_FZ;$A_PM"
  "pre-release-stability: the sound cut held at the end of a match, with threads that meet at chosen points|ssf2t_fade_cut_tests|$A_B13;$A_TU;$A_HOOK"
  "pre-release-stability counterproof: a held cut read after its lock is caught|ssf2t_fade_cut_tests --defect=cut_read_after_unlock|$A_B13;$A_TU;$A_HOOK"
  "pre-release-stability counterproof: a lock held while the game runs its sounds is caught|ssf2t_fade_cut_tests --defect=lock_over_the_game|$A_B13;$A_TU;$A_HOOK"
  "pre-release-stability counterproof: a cut of the last match in the next one is caught|ssf2t_fade_cut_tests --defect=cut_outlives_its_music|$A_B13;$A_TU;$A_HOOK"
  "pre-release-stability counterproof: a held cut that is lost is caught|ssf2t_fade_cut_tests --defect=cut_lost_without_music|$A_B13;$A_TU;$A_HOOK"
  "pre-release-stability: the extra fighters are not offered without the memory of their moves|ssf2t_ultra_offer_tests|$A_B13;$A_TU;$A_HOOK"
  "pre-release-stability counterproof: extra fighters offered without that memory are caught|ssf2t_ultra_offer_defect_tests --defect=offered_without_memory|$A_B13;$A_TU;$A_HOOK"
  "pre-release-performance: frames played again, saved states and lines written on good and bad links|ssf2t_rollback_work_tests|$A_RB"
  "pre-release-performance counterproof: a line for every frame taken back is caught|ssf2t_rollback_work_defect_tests --defect=every_rollback_logged|$A_RB"
  "netplay rollback|ssf2t_netplay_rollback_tests|$A_RB"
  "netplay session|ssf2t_netplay_session_tests|$A_RB;$A_FZ;$A_MULTI"
  "netplay guest|ssf2t_netplay_guest_tests|$A_RB;$A_FZ;$A_B13;$A_TU"
  "fight telemetry (reporter, guest reads on both images, queue, wire)|ssf2t_fight_telemetry_tests|$A_FIGHT;$A_B13;$A_TU;$A_NET;$A_RELAY;$A_MULTI;$A_HOOK"
  "netplay input|ssf2t_netplay_input_tests|$A_RB"
  "netplay state|ssf2t_netplay_state_tests|$A_RB;$A_FZ"
  "netplay online game socket (UDP loopback)|ssf2t_netplay_online_game_socket_tests|$A_RELAY;$A_NET"
  "netplay setting|ssf2t_netplay_setting_tests|$A_SET"
  "online protocol|ssf2t_online_protocol_tests|$A_NET"
  "online identity|ssf2t_online_identity_tests|$A_NET;$A_DATA"
  "release-050-package-integrity counterproof: an identity other users can read is caught|ssf2t_online_identity_defect_tests --defect=open_identity_kept|$A_NET;$A_DATA"
  "online service (Find Match, Create Match, Invite, friends)|ssf2t_online_service_tests|$A_NET;$A_RELAY;$A_PM;$A_MULTI"
  "post-040-review counterproof: a match left as the link fell and never left again is caught|ssf2t_online_service_defect_tests --defect=leave_not_resent|$A_NET;$A_PM"
  "post-040-review counterproof: a room closed as the link fell and left open is caught|ssf2t_online_service_defect_tests --defect=cancel_not_resent|$A_NET;$A_PM"
  "post-040-review counterproof: a refused invite that still reserves the seat is caught|ssf2t_online_service_defect_tests --defect=failed_invite_kept|$A_NET;$A_PM"
  "release-050-parity counterproof: a refused sign-in that is tried again every second is caught|ssf2t_online_service_defect_tests --defect=refused_sign_in_hammers|$A_NET;$A_PM"
  "release-050-parity counterproof: a room whose answer was lost and that stays open is caught|ssf2t_online_service_defect_tests --defect=unanswered_room_kept|$A_NET;$A_PM"
  "release-050-parity counterproof: a room that stays open when Online is turned off is caught|ssf2t_online_service_defect_tests --defect=unanswered_room_kept_when_off|$A_NET;$A_PM"
  "release-050-parity: one WebSocket stream used by several threads (waiting reader, close, stuck send, lost and silent service)|ssf2t_websocket_threads_tests|$A_WS;$A_NET;$A_RELAY"
  "release-050-parity counterproof: two TLS calls at once on one stream is caught|ssf2t_websocket_threads_defect_tests --defect=tls_calls_overlap|$A_WS;$A_NET;$A_RELAY"
  "release-050-parity counterproof: a TLS write to a lost service that raises SIGPIPE is caught|ssf2t_websocket_threads_defect_tests --defect=pipe_signal|$A_WS;$A_NET;$A_RELAY"
  "release-050-parity counterproof: a stream that goes on after half a message is caught|ssf2t_websocket_threads_defect_tests --defect=half_message_kept|$A_WS;$A_NET;$A_RELAY"
  "release-050-parity: UPnP against a router that hangs up, refuses, stays silent or cuts its answer|ssf2t_upnp_socket_tests|$A_NET;$A_RELAY"
  "release-050-parity counterproof: a router that hangs up and raises SIGPIPE is caught|ssf2t_upnp_socket_defect_tests --defect=router_hangup_signal|$A_NET;$A_RELAY"
  "release-050-parity counterproof: a UPnP answer cut off in its head is caught|ssf2t_upnp_socket_defect_tests --defect=truncated_head|$A_NET;$A_RELAY"
  "release-050-parity counterproof: a UPnP description that is cut off is caught|ssf2t_upnp_socket_defect_tests --defect=truncated_description|$A_NET;$A_RELAY"
  "secret characters (negotiation rule, select gating, rollback host state, validation)|ssf2t_secret_select_tests|$A_NET;$A_RB;$A_B13;$A_TU;$A_MULTI"
  "violent ken (identity, navigation, negotiation, moves, gameplay package)|ssf2t_violent_ken_tests|$A_NET;$A_RB;$A_B13;$A_TU;$A_MULTI"
  "local join select (defender keeps Ultra cell, guest join path on both images)|ssf2t_local_join_select_tests|$A_B13;$A_TU"
  "evil ryu moves (recognizers, ground, render state)|ssf2t_evil_ryu_moves_tests|$A_B13;$A_TU"
  "debug hotkeys removed (F1, F4-F8 dispatch gone, real inputs wired)|ssf2t_debug_hotkeys_removed_tests|$A_B13;$A_TU"
  "console removed (Backtick bind, key reservation, logging kept)|ssf2t_console_removed_tests|$A_KEYS"
  "skip intro (setting, launcher row, gameflow patch, hooks of both builds)|ssf2t_skip_intro_tests|$A_B13;$A_TU;$A_HOOK;$A_SET"
  "game license and online access (issues 19 and 26, both builds)|ssf2t_game_license_tests|$A_B13;$A_TU;$A_PM;$A_SET"
  "issues 19 and 26 mutation: removing the license fix is caught|ssf2t_game_license_fix_removed_mutant_tests|$A_B13;$A_TU;$A_SET"
  "issues 19 and 26 mutation: unlocking the trial is caught|ssf2t_game_license_trial_unlocked_mutant_tests|$A_B13;$A_TU;$A_SET"
  "issues 19 and 26 mutation: ignoring Online play off is caught|ssf2t_player_match_online_off_mutant_tests|$A_B13;$A_TU;$A_PM"
  "issues 19 and 26 mutation: ignoring the license record is caught|ssf2t_game_license_record_ignored_mutant_tests|$A_B13;$A_TU;$A_SET"
  "issues 19 and 26 mutation: installing a trial package is caught|ssf2t_game_files_trial_package_mutant_tests|$A_B13;$A_TU"
  "SSF2-3HBC4R: the purchase flows leave the game's own menu files, and nothing else does|ssf2t_purchase_menus_tests|$A_B13;$A_TU;$A_HOOK;$A_PM"
  "SSF2-3HBC4R counterproof: purchase flows left in the menus are caught|ssf2t_purchase_menus_defect_tests --defect=flows_left|$A_B13;$A_TU;$A_HOOK;$A_PM"
  "SSF2-3HBC4R counterproof: a menu that is never shown is caught|ssf2t_purchase_menus_defect_tests --defect=menu_not_shown|$A_B13;$A_TU;$A_HOOK;$A_PM"
  "SSF2-3HBC4R counterproof: a menu file edited by half is caught|ssf2t_purchase_menus_defect_tests --defect=half_edited|$A_B13;$A_TU;$A_HOOK;$A_PM"
  "SSF2-3HBC4R counterproof: a Network Smoothing row that does nothing is caught|ssf2t_purchase_menus_defect_tests --defect=smoothing_left|$A_B13;$A_TU;$A_HOOK;$A_PM"
  "SSF2-3HBC4R counterproof: a menu file of another layout left as it was is caught|ssf2t_purchase_menus_defect_tests --defect=offers_left|$A_B13;$A_TU;$A_HOOK;$A_PM"
  "SSF2-3HBC4R counterproof: a menu file of another layout that traps the player is caught|ssf2t_purchase_menus_defect_tests --defect=dead_end|$A_B13;$A_TU;$A_HOOK;$A_PM"
  "SSF2-3HBC4R counterproof: a menu file that starts on an offer and runs is caught|ssf2t_purchase_menus_defect_tests --defect=starts_on_an_offer|$A_B13;$A_TU;$A_HOOK;$A_PM"
  "SSF2-3HBC4R counterproof: a menu file that loses its Exit Game and runs is caught|ssf2t_purchase_menus_defect_tests --defect=exit_game_lost|$A_B13;$A_TU;$A_HOOK;$A_PM"
  "SSF2-3HBC4R counterproof: an unlicensed install that starts is caught|ssf2t_game_license_defect_tests --defect=refusal_ignored|$A_B13;$A_TU;$A_SET"
  "SSF2-3HBC4R counterproof: an unlicensed install shown as ready is caught|ssf2t_game_files_defect_tests --defect=unlicensed_accepted|$A_B13;$A_TU;$A_SET"
  "SSF2-3HBC4R counterproof: a license lost with the Title Update is caught|ssf2t_game_files_defect_tests --defect=update_removal_drops_license|$A_B13;$A_TU;$A_SET"
  "SSF2-3HBC4R counterproof: a trial's license record written another way and missed is caught|ssf2t_game_files_defect_tests --defect=trial_record_missed|$A_B13;$A_TU;$A_SET"
  "SSF2-3HBC4R: menus without guest memory and the end of the game an unsafe menu causes (headless processes, English and pt-BR)|ssf2t_unsafe_menus_tests|$A_B13;$A_TU;$A_HOOK;$A_PM"
  "SSF2-3HBC4R counterproof: a menu text written past the guest's own buffer is caught|ssf2t_unsafe_menus_defect_tests --defect=in_place_overflow|$A_B13;$A_TU;$A_HOOK"
  "SSF2-3HBC4R: the Play page for every state of the install (keyboard, controller, scales, pt-BR)|ssf2t_play_page_tests|$A_CTRL;$A_SET;$A_LOC"
  "akuma bug fixes (setting, Remix frame patches on both builds, Classic and online safety, rejection)|ssf2t_akuma_bug_fixes_tests|$A_B13;$A_TU;$A_HOOK;$A_SET"
  "versus cpu (opponent model, lobby patches, guest AI path on both images, hooks)|ssf2t_versus_cpu_tests|$A_B13;$A_TU;$A_HOOK"
  "character moves page, winner quotes and legacy text lines|ssf2t_character_moves_tests|$A_B13;$A_TU"
  "roster cells (Akuma and Ultra cells inside the native roster pass: lifetime, fade order, geometry, plan)|ssf2t_roster_cells_tests|$A_B13;$A_TU;$A_HOOK"
  "ultra endings (Evil Ryu and Violent Ken: package, text, routing, patches, guest switch)|ssf2t_ultra_ending_tests|$A_B13;$A_TU;$A_HOOK"
  "character packages (table, consumers, required sets, fixture validation)|ssf2t_character_packages_tests|$A_PKG;$A_B13;$A_TU"
  "issue 23: the 7x3 Character Select grid (layout, approved picture, moves, offers, picture formats, both images)|ssf2t_select_grid_tests|$A_B13;$A_TU;$A_HOOK"
  "issue 23 mutation: an Ultra column over player 2's portrait is caught|ssf2t_select_grid_ultra_over_p2_mutant_tests|$A_B13;$A_TU"
  "issue 23 mutation: Akuma above the grid, over the map is caught|ssf2t_select_grid_akuma_over_map_mutant_tests|$A_B13;$A_TU"
  "issue 23 mutation: a fighter with two cells is caught|ssf2t_select_grid_duplicate_cell_mutant_tests|$A_B13;$A_TU"
  "issue 23 mutation: a fourth column out of place is caught|ssf2t_select_grid_fourth_column_shifted_mutant_tests|$A_B13;$A_TU"
  "issue 23 mutation: player 1's portrait moved too far is caught|ssf2t_select_grid_p1_portrait_too_far_mutant_tests|$A_B13;$A_TU"
  "issue 23 mutation: a defect on the side of player 2 alone is caught|ssf2t_select_grid_p2_left_behind_mutant_tests|$A_B13;$A_TU"
  "issue 23 mutation: a cursor outside its cell is caught|ssf2t_select_grid_cursor_off_cell_mutant_tests|$A_B13;$A_TU"
  "issue 23 mutation: Evil Ryu and Violent Ken swapped is caught|ssf2t_select_grid_ultra_cells_swapped_mutant_tests|$A_B13;$A_TU"
  "issue 23 mutation: a fighter no move reaches is caught|ssf2t_select_grid_fighter_unreachable_mutant_tests|$A_B13;$A_TU"
  "issue 23 mutation: the old way in from the right side is caught|ssf2t_select_grid_old_side_route_mutant_tests|$A_B13;$A_TU"
  "issue 23 mutation: a cell that confirms another fighter is caught|ssf2t_select_grid_wrong_fighter_mutant_tests|$A_B13;$A_TU"
  "issue 23 mutation: a closed cell that can be selected is caught|ssf2t_select_grid_closed_cell_selectable_mutant_tests|$A_B13;$A_TU"
  "issue 23 mutation: Arcade left on its old 2x8 grid is caught|ssf2t_select_grid_arcade_left_out_mutant_tests|$A_B13;$A_TU"
  "issue 23 mutation: Arcade's title over the third row is caught|ssf2t_select_grid_arcade_title_stays_mutant_tests|$A_B13;$A_TU"
  "violent ken audio (package, Ken event map, side routing, announcer)|ssf2t_violent_ken_audio_tests|$A_B13;$A_TU"
  "akuma setting|ssf2t_akuma_setting_tests|$A_SET;$A_B13;$A_TU"
  "fighter identity|ssf2t_fighter_identity_tests|$A_B13;$A_TU"
  "rollback counterproof: a crash, a hang, a cut trace or another failure proves nothing|ssf2t_rollback_verdict_tests|$A_B13;$A_TU;$A_RB"
  "release-050-parity: only the exact failures of two whole walks count as a detection|ssf2t_defect_verdict_tests|$A_B13;$A_TU;$A_RB"
  "ultra navigation|ssf2t_ultra_navigation_tests|$A_B13;$A_TU"
  "ultra portraits|ssf2t_ultra_portraits_tests|$A_B13;$A_TU"
  "ultra select presentation|ssf2t_ultra_select_presentation_tests|$A_B13;$A_TU"
  "evil ryu actions|ssf2t_evil_ryu_actions_tests|$A_B13;$A_TU"
  "evil ryu assets|ssf2t_evil_ryu_assets_tests|$A_B13;$A_TU"
  "evil ryu audio|ssf2t_evil_ryu_audio_tests|$A_B13;$A_TU"
  "evil ryu fingerprint|ssf2t_evil_ryu_fingerprint_tests|$A_B13;$A_TU"
  "evil ryu HUD|ssf2t_evil_ryu_hud_tests|$A_B13;$A_TU"
  "evil ryu palette|ssf2t_evil_ryu_palette_tests|$A_B13;$A_TU"
  "evil ryu results|ssf2t_evil_ryu_results_tests|$A_B13;$A_TU"
  "online rendezvous (STUN, UDP punch, relay selection)|ssf2t_online_rendezvous_tests|$A_RELAY;$A_NET"
  "online connection test|ssf2t_online_connection_tests|$A_NET;$A_RELAY"
  "friend code field|ssf2t_friend_field_tests|$A_NET"
  "bug report: log privacy scrubber|ssf2t_log_scrubber_tests|$A_NET;$A_DATA"
  "post-040-review counterproof: an earlier online name left in a shared log is caught|ssf2t_log_scrubber_defect_tests --defect=earlier_name_kept|$A_NET;$A_DATA"
  "bug report: logs, preview, tickets, My reports, service calls|ssf2t_bug_report_tests|$A_NET;$A_DATA;$A_SET"
  "bug report feedback: My reports, answers, 0.4.0 files, logs (scripted service)|ssf2t_report_tracker_tests|$A_CTRL;$A_DATA;$A_NET"
  "bug report feedback: the page with keyboard and controller, both languages, every scale|ssf2t_report_page_tests|$A_CTRL;$A_DATA;$A_NET;$A_LOC"
  "bug report feedback counterproof: an open test request that is not shown is caught|ssf2t_report_tracker_request_invisible_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "bug report feedback counterproof: a new message without its mark is caught|ssf2t_report_tracker_reply_unmarked_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "bug report feedback counterproof: opening one report marking every report as read is caught|ssf2t_report_tracker_opening_marks_all_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "bug report feedback counterproof: a status change taken for a message is caught|ssf2t_report_tracker_status_as_reply_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "bug report feedback counterproof: reports of 0.4.0 lost on loading is caught|ssf2t_report_tracker_old_file_dropped_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "bug report feedback counterproof: a file on which 0.4.0 loses a report is caught|ssf2t_report_tracker_old_launcher_loses_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "release-050-parity counterproof: a newer report status read behind the older one is caught|ssf2t_report_tracker_current_status_ignored_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "bug report feedback counterproof: an answer lost after a restart is caught|ssf2t_report_tracker_answer_forgotten_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "bug report feedback counterproof: a network failure taken for a removed report is caught|ssf2t_report_tracker_failure_as_removed_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "bug report feedback counterproof: a crash named on another session's log is caught|ssf2t_report_tracker_crash_of_another_log_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "bug report feedback counterproof: a request on every frame is caught|ssf2t_report_tracker_asks_every_frame_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "bug report feedback counterproof: a check that blocks the launcher is caught|ssf2t_report_tracker_check_blocks_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "bug report feedback counterproof: an answer sent twice is caught|ssf2t_report_tracker_answers_twice_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "bug report feedback counterproof: a page without the test question is caught|ssf2t_report_page_question_hidden_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "bug report feedback counterproof: a row without New reply is caught|ssf2t_report_page_row_unmarked_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "bug report feedback counterproof: a report sent without Send is caught|ssf2t_report_page_sent_by_itself_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "bug report feedback counterproof: an old service that keeps the page from opening is caught|ssf2t_report_page_old_service_blocks_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "crash dump: the text report for every kind of crash and no dump file, in child processes|ssf2t_crash_dump_tests|$A_CORE;$A_CRASH"
  "crash dump: names, format, sessions, folder and the newest kept|ssf2t_crash_dump_file_tests|$A_CORE;$A_DATA"
  "crash dump: upload, resume, failures and older services (scripted service)|ssf2t_dump_upload_tests|$A_CTRL;$A_DATA;$A_NET"
  "crash dump: the choice on the Bug Report page with keyboard and controller, both languages, every scale|ssf2t_dump_page_tests|$A_CTRL;$A_DATA;$A_NET;$A_LOC"
  "crash dump counterproof: a crash without its text report is caught|ssf2t_crash_dump_report_lost_mutant_tests|$A_CORE;$A_CRASH"
  "crash dump counterproof: a file that is no minidump is caught|ssf2t_crash_dump_file_format_ignored_mutant_tests|$A_CORE;$A_DATA"
  "crash dump counterproof: the dump of another session is caught|ssf2t_crash_dump_file_other_session_mutant_tests|$A_CORE;$A_DATA"
  "crash dump counterproof: a dump that was cut short is caught|ssf2t_crash_dump_file_cut_short_accepted_mutant_tests|$A_CORE;$A_DATA"
  "crash dump counterproof: a dump over the size limit is caught|ssf2t_crash_dump_file_limit_ignored_mutant_tests|$A_CORE;$A_DATA"
  "crash dump counterproof: a cleanup that keeps the oldest dumps is caught|ssf2t_crash_dump_file_keeps_oldest_mutant_tests|$A_CORE;$A_DATA"
  "crash dump counterproof: a dump sent without the player's choice is caught|ssf2t_dump_upload_sent_without_choice_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "crash dump counterproof: a dump sent twice is caught|ssf2t_dump_upload_sent_again_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "crash dump counterproof: an upload that changes the file is caught|ssf2t_dump_upload_altered_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "crash dump counterproof: an upload without its receipt is caught|ssf2t_dump_upload_receipt_dropped_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "crash dump counterproof: an unfinished upload shown as sent is caught|ssf2t_dump_upload_incomplete_as_sent_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "crash dump counterproof: a refused dump that loses the report is caught|ssf2t_dump_upload_refusal_loses_report_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "crash dump counterproof: an answer to the developer that sends the dump again is caught|ssf2t_dump_upload_answer_sends_dump_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "crash dump counterproof: a dump chosen by default is caught|ssf2t_dump_page_chosen_by_default_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "crash dump counterproof: a choice restored from the settings is caught|ssf2t_dump_page_choice_restored_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "crash dump counterproof: a choice kept for another session is caught|ssf2t_dump_page_choice_kept_for_session_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "crash dump counterproof: a choice kept after the report is sent is caught|ssf2t_dump_page_choice_kept_after_report_mutant_tests|$A_CTRL;$A_DATA;$A_NET"
  "online setting|ssf2t_online_setting_tests|$A_SET"
  "player match|ssf2t_player_match_tests|$A_PM;$A_B13;$A_TU"
  "guest ui|ssf2t_guest_ui_tests|$A_PM"
  "player match net|ssf2t_player_match_net_tests|$A_PM"
  "online menu|ssf2t_online_menu_tests|$A_PM"
  "player match lobby|ssf2t_player_match_lobby_tests|$A_PM;$A_FZ;$A_MULTI"
  "launcher settings|ssf2t_launcher_settings_tests|$A_SET"
  "issue 20: CPU Opponent Colors in the launcher (options, old and invalid files, saving, reset, keyboard, controller, scales, pt-BR)|ssf2t_cpu_palette_setting_tests|$A_SET;$A_CTRL;$A_LOC"
  "issue 18: Match End Music Fade in the launcher (default, old and invalid files, saving, reset, keyboard, controller, scales, pt-BR)|ssf2t_match_end_fade_setting_tests|$A_SET;$A_CTRL;$A_LOC"
  "issue 18: the length of the fade under slow, grouped, stalled and irregular updates|ssf2t_match_end_fade_timing_tests|$A_CORE;$A_RB"
  "issue 18 counterproof: a fade that throws away the time of a late update is caught|ssf2t_match_end_fade_timing_tests --defect=discards-time|$A_CORE"
  "issue 18 counterproof: a fade that jumps after a late update is caught|ssf2t_match_end_fade_timing_tests --defect=one-big-step|$A_CORE"
  "issue 18: the fade follows the rollback depth of the session and leaves it alone|ssf2t_match_end_fade_rollback_tests|$A_RB"
  "issue 18 counterproof: a rollback depth capped for the fade is caught|ssf2t_match_end_fade_rollback_rollback_capped_mutant_tests --expect=depth|$A_RB"
  "issue 18 counterproof: a fade that ignores a deeper session is caught|ssf2t_match_end_fade_rollback_depth_ignored_mutant_tests --expect=wait|$A_RB"
  "keyboard remapping and hotkeys|ssf2t_keyboard_tests|$A_KEYS;$A_CTRL"
  "player names|ssf2t_player_name_tests|$A_SET"
  "launcher quit|ssf2t_launcher_quit_tests|$A_CTRL"
  "launcher visuals (pages, icons, sidebar fit, layout constants)|ssf2t_launcher_visual_tests|$A_CTRL;$A_DISP"
  "launcher controller (issue #9: XInput on Windows, SDL on Linux)|ssf2t_launcher_gamepad_tests|$A_CTRL;$A_PLAT"
  "window placement|ssf2t_window_placement_tests|$A_DISP"
  "display scaling|ssf2t_dpi_tests|$A_DISP"
  "window host|ssf2t_window_host_tests|$A_DISP;$A_KEYS"
  "graphics card (Vulkan enumeration through a stand-in driver)|ssf2t_graphics_adapter_tests|$A_GPU;$A_SET"
  "D3D12 transfer short-circuit|ssf2t_d3d12_transfer_short_circuit_tests|$A_DISP"
  "D3D12 sampler memo|ssf2t_d3d12_sampler_memo_tests|$A_DISP"
  "shared memory fast path|ssf2t_shared_memory_fast_path_tests|$A_DISP"
  "GPU draw state memo|ssf2t_gpu_draw_state_memo_tests|$A_DISP"
  "D3D12 async submission|ssf2t_d3d12_async_submission_tests|$A_DISP"
  "GPU register wake|ssf2t_gpu_register_wake_tests|$A_DISP"
  "GPU fence wait|ssf2t_gpu_fence_wait_tests|$A_DISP"
  "GPU fence wait counterproof: a fence write without its wake is caught|ssf2t_gpu_fence_wait_wake_removed_mutant_tests|$A_DISP"
  "GPU fence wait counterproof: a wake before the fence is written is caught|ssf2t_gpu_fence_wait_wake_before_store_mutant_tests|$A_DISP"
  "GPU fence wait counterproof: a shader done fence that is skipped is caught|ssf2t_gpu_fence_wait_event_write_shd_ignored_mutant_tests|$A_DISP"
  "GPU fence wait counterproof: a wait that sleeps through a wake is caught|ssf2t_gpu_fence_wait_waiter_rereads_mutant_tests|$A_DISP"
  "GPU fence wait counterproof: a fence wait that shutdown leaves blocked is caught|ssf2t_gpu_fence_wait_shutdown_ignored_mutant_tests|$A_DISP"
  "SSF2-PNZSUH: the keyboard and the controllers are read without a delay (own players, one player, stalls, hotplug, focus)|ssf2t_input_source_latency_tests|$A_CORE;$A_KEYS"
  "SSF2-PNZSUH: counterproof: a keyboard that is one read late is caught|ssf2t_input_source_latency_tests --defect=keyboard-late|$A_CORE;$A_KEYS"
  "SSF2-PNZSUH: counterproof: controllers that are one read late are caught|ssf2t_input_source_latency_tests --defect=controllers-late|$A_CORE;$A_KEYS"
  "SSF2-PNZSUH: counterproof: a second controller that is late is caught|ssf2t_input_source_latency_tests --defect=second-controller-late|$A_CORE;$A_KEYS"
  "SSF2-PNZSUH: counterproof: a key that stays held without focus is caught|ssf2t_input_source_latency_tests --defect=focus-loss-missed|$A_CORE;$A_KEYS"
  "SSF2-PNZSUH: a press waits the agreed frame online at every latency, and nothing stays after the fight|ssf2t_online_latency_tests|$A_RB"
  "SSF2-PNZSUH: counterproof: players who see different fights are caught|ssf2t_online_latency_tests --defect=peers-diverge|$A_RB"
  "SSF2-PNZSUH: counterproof: an online delay counted twice is caught|ssf2t_online_latency_delay_twice_mutant_tests --expect=delay-twice|$A_RB"
  "SSF2-PNZSUH: counterproof: an online delay that grows with the fights is caught|ssf2t_online_latency_delay_grows_mutant_tests --expect=delay-grows|$A_RB"
  "SSF2-PNZSUH: counterproof: a new press used by a replay is caught|ssf2t_online_latency_new_input_in_replay_mutant_tests --expect=new-input-in-replay|$A_RB"
  "SSF2-PNZSUH: counterproof: a session that goes on after the fight is caught|ssf2t_online_latency_online_after_the_fight_mutant_tests --expect=online-after-the-fight|$A_RB"
  "SSF2-PNZSUH: frames reach a simulated display without a queue at 50 to 240 Hz, VSync on and off, under load and stalls|ssf2t_present_latency_tests|$A_DISP;$A_HOOK"
  "SSF2-PNZSUH: counterproof: a queue that is one frame longer is caught|ssf2t_present_latency_tests --defect=queue-one-more|$A_DISP;$A_HOOK"
  "SSF2-PNZSUH: counterproof: a queue without a limit is caught|ssf2t_present_latency_tests --defect=unbounded-queue|$A_DISP;$A_HOOK"
  "SSF2-PNZSUH: counterproof: a second wait for the display is caught|ssf2t_present_latency_tests --defect=waits-twice|$A_DISP;$A_HOOK"
  "SSF2-PNZSUH: counterproof: a delay that follows the refresh rate is caught|ssf2t_present_latency_tests --defect=refresh-decides|$A_DISP;$A_HOOK"
  "SSF2-PNZSUH: counterproof: a presenter that never sleeps is caught|ssf2t_present_latency_tests --defect=busy-loop|$A_DISP;$A_HOOK"
  "SSF2-PNZSUH: counterproof: the present policy without patch 0083|ssf2t_present_latency_without_0083_tests|$A_DISP;$A_HOOK"
  "SSF2-PNZSUH: counterproof: VSync off that still waits for the display is caught|ssf2t_present_latency_vsync_off_waits_mutant_tests|$A_DISP;$A_HOOK"
  "GPU lines: device, swap chain and lost device (synthetic errors)|ssf2t_gpu_diagnostics_tests|$A_DISP;$A_CORE"
  "GPU lines counterproof: a lost device without a diagnostic is caught|ssf2t_gpu_diagnostics_loss_not_kept_mutant_tests|$A_DISP;$A_CORE"
  "GPU lines counterproof: a later error that replaces the first is caught|ssf2t_gpu_diagnostics_last_error_wins_mutant_tests|$A_DISP;$A_CORE"
  "GPU lines counterproof: an error without its number is caught|ssf2t_gpu_diagnostics_error_number_lost_mutant_tests|$A_DISP;$A_CORE"
  "GPU lines counterproof: a line for every failed present is caught|ssf2t_gpu_diagnostics_every_failure_logged_mutant_tests|$A_DISP;$A_CORE"
  "GPU lines counterproof: a line for every window size is caught|ssf2t_gpu_diagnostics_every_size_logged_mutant_tests|$A_DISP;$A_CORE"
  "GPU lines counterproof: a driver text without a limit is caught|ssf2t_gpu_diagnostics_driver_text_unbounded_mutant_tests|$A_DISP;$A_CORE"
  "ReXGlue key chords: every key with every held modifier, left and right|ssf2t_key_chord_tests|$A_CORE;$A_KEYS"
  "ReXGlue key chords counterproof: modifiers that are ignored are caught|ssf2t_key_chord_modifiers_ignored_mutant_tests|$A_CORE;$A_KEYS"
  "ReXGlue key chords counterproof: a right modifier that does not count is caught|ssf2t_key_chord_right_side_ignored_mutant_tests|$A_CORE;$A_KEYS"
  "rexglue-0161: the corrected PowerPC instructions: CR logic, rotate, time base and the rounding register, in generated code that runs|ssf2t_ppc_instructions_tests|$A_CORE;$A_HOOK"
  "rexglue-0161: counterproof: the code of the 0.16.0 generator is caught|ssf2t_ppc_instructions_tests --defect=generator-0160|$A_CORE;$A_HOOK"
  "rexglue-0161: counterproof: an inverted mask of mtfsf is caught|ssf2t_ppc_instructions_tests --defect=mtfsf-mask-inverted|$A_CORE;$A_HOOK"
  "rexglue-0161: counterproof: the wrong half of the time base is caught|ssf2t_ppc_instructions_tests --defect=mftbu-low-half|$A_CORE;$A_HOOK"
  "rexglue-0161: counterproof: a wrong CR operation is caught|ssf2t_ppc_instructions_tests --defect=cr-operation-wrong|$A_CORE;$A_HOOK"
  "rexglue-0161: counterproof: a rotation to the other side is caught|ssf2t_ppc_instructions_tests --defect=rotates-right|$A_CORE;$A_HOOK"
  "rexglue-0161: the 64-bit entry of the page table: fields, limits, neighbours, commit, protect and release|ssf2t_page_entry_tests|$A_CORE;$A_HOOK"
  "rexglue-0161: counterproof: the page entry of 0.16.0 is caught|ssf2t_page_entry_entry_of_0160_mutant_tests|$A_CORE;$A_HOOK"
  "rexglue-0161: counterproof: a region field too narrow for the heap is caught|ssf2t_page_entry_field_too_narrow_mutant_tests|$A_CORE;$A_HOOK"
  "rexglue-0161: XamShowKeyboardUI: the default text is read before the call returns (Unicode, limits, cancel, repeated, headless)|ssf2t_keyboard_text_tests|$A_CORE;$A_HOOK"
  "rexglue-0161: counterproof: a default text read when the keyboard closes is caught|ssf2t_keyboard_text_text_read_late_mutant_tests|$A_CORE;$A_HOOK"
  "rexglue-0161: counterproof: a call without a default text that is not seen as one is caught|ssf2t_keyboard_text_no_text_ignored_mutant_tests|$A_CORE;$A_HOOK"
  "rexglue-0161: XamContentCreate: the root name is read before the call returns (async, reused buffer, failures, concurrent)|ssf2t_content_root_tests|$A_CORE;$A_HOOK"
  "rexglue-0161: counterproof: a root name read by the async part is caught|ssf2t_content_root_root_read_late_mutant_tests|$A_CORE;$A_HOOK"
  "rexglue-0161: counterproof: content that cannot be deleted and is created again is caught|ssf2t_content_root_undeletable_lost_mutant_tests|$A_CORE;$A_HOOK"
  "rexglue-0161: counterproof: content left behind when its header fails is caught|ssf2t_content_root_header_failure_leaves_content_mutant_tests|$A_CORE;$A_HOOK"
  "achievements|ssf2t_achievement_tests|$A_ACH"
  "achievement metadata (real game files)|ssf2t_achievement_metadata_tests|$A_ACH"
  "updater (release JSON, ZIP, staging, rollback, AppImage target)|ssf2t_update_tests|$A_UPD;$A_DATA"
  "release-050-parity: from v0.4.0 to this version with the updater of this tree (tags, packages, damaged downloads, player files, failed installs)|ssf2t_version_update_tests|$A_UPD;$A_DATA"
  "release-050-parity: the updater v0.4.0 shipped is offered this version, downloads it and installs it|ssf2t_public_updater_tests|$A_UPD;$A_DATA"
  "release-050-parity counterproof: a tag of two numbers, which v0.4.0 never sees, is caught|ssf2t_public_updater_tests --defect=tag_of_two_numbers|$A_UPD;$A_DATA"
  "release-050-parity counterproof: a package name v0.4.0 does not look for is caught|ssf2t_public_updater_tests --defect=package_renamed|$A_UPD;$A_DATA"
  "release-050-parity counterproof: versions compared as text are caught|ssf2t_version_update_defect_tests --defect=numbers_compared_as_text|$A_UPD;$A_DATA"
  "release-050-parity counterproof: a damaged package that is accepted is caught|ssf2t_version_update_defect_tests --defect=damaged_package_accepted|$A_UPD;$A_DATA"
  "release-050-parity counterproof: an update that writes over a player's file is caught|ssf2t_version_update_defect_tests --defect=player_files_replaced|$A_UPD;$A_DATA"
  "release-050-parity counterproof: a failed update that leaves mixed files is caught|ssf2t_version_update_defect_tests --defect=failed_update_left_half|$A_UPD;$A_DATA"
  "release-050-parity counterproof: a player's file removed with the old runtime is caught|ssf2t_version_update_defect_tests --defect=player_file_removed|$A_UPD;$A_DATA"
  "release-050-parity counterproof: an older version shown shortened is caught|ssf2t_version_update_defect_tests --defect=old_versions_shortened|$A_UPD;$A_DATA"
  "log path|ssf2t_log_path_tests|$A_DATA"
  "guest clock|ssf2t_guest_clock_tests|$A_CORE"
  "issue 2: system file dialogs (real portal bus, zenity and kdialog stand-ins; order, cancel, failures)|ssf2t_file_dialog_tests|$A_CORE;$A_CTRL;$A_PLAT"
  "issue 2: built-in file browser over real folders (filters, places, Unicode, links)|ssf2t_file_browser_tests|$A_CTRL;$A_PLAT"
  "issue 2: file picker in the launcher (fallback, installer, controller, keyboard, mouse, scales, pt-BR)|ssf2t_file_picker_tests|$A_CTRL;$A_DISP;$A_LOC"
  "issue 2 counterproof: a cancel that opens another picker is caught|ssf2t_file_dialog_cancel_as_failure_mutant_tests|$A_CTRL"
  "issue 2 counterproof: a failure taken for a cancel is caught|ssf2t_file_dialog_failure_as_cancel_mutant_tests|$A_CTRL"
  "issue 2 counterproof: a working backend that is skipped is caught|ssf2t_file_dialog_backend_ignored_mutant_tests|$A_CTRL"
  "issue 2 counterproof: a Unicode path that is changed is caught|ssf2t_file_browser_path_corrupted_mutant_tests|$A_CTRL"
  "issue 2 counterproof: a filter that hides the packages is caught|ssf2t_file_browser_wrong_filter_mutant_tests|$A_CTRL"
  "issue 2 counterproof: an incompatible file that is accepted is caught|ssf2t_file_browser_incompatible_accepted_mutant_tests|$A_CTRL"
  "issue 2 counterproof: a write while browsing (the AppImage mount) is caught|ssf2t_file_browser_writes_in_mount_mutant_tests|$A_CTRL"
  "issue 2 counterproof: an incomplete listing shown as complete is caught|ssf2t_file_browser_silent_partial_mutant_tests|$A_CTRL"
  "issue 2 counterproof: a launcher without its own picker is caught|ssf2t_file_picker_no_fallback_mutant_tests|$A_CTRL"
  "issue 2 counterproof: a selection that never reaches the installer is caught|ssf2t_file_picker_never_delivered_mutant_tests|$A_CTRL"
  "issue 2 counterproof: a focus that is lost on closing is caught|ssf2t_file_picker_focus_lost_mutant_tests|$A_CTRL"
  "issue 2 counterproof: a controller that cannot confirm is caught|ssf2t_file_picker_controller_dead_mutant_tests|$A_CTRL"
  "issue 2 counterproof: a picker opened twice is caught|ssf2t_file_picker_opened_twice_mutant_tests|$A_CTRL"
  "diagnostics|ssf2t_diagnostics_tests|$A_CORE"
  "crash report (SIGSEGV, SIGABRT, hard exit and normal exit in child processes)|ssf2t_crash_report_tests|$A_CRASH"
  "active log|ssf2t_active_log_tests|$A_CORE"
  "log filter and session log|ssf2t_log_filter_tests|$A_CORE;$A_CRASH"
  "bug report: the graphics lines of a long log|ssf2t_report_graphics_tests|$A_CORE;$A_CRASH"
  "bug report graphics counterproof: lines lost with the start of the log are caught|ssf2t_report_graphics_summary_lost_mutant_tests|$A_CORE;$A_CRASH"
  "bug report graphics counterproof: private data in them is caught|ssf2t_report_graphics_summary_not_scrubbed_mutant_tests|$A_CORE;$A_CRASH"
  "bug report graphics counterproof: lines far from the failure are caught|ssf2t_report_graphics_summary_far_from_the_end_mutant_tests|$A_CORE;$A_CRASH"
  "bug report graphics counterproof: lines repeated in a whole log are caught|ssf2t_report_graphics_summary_repeats_mutant_tests|$A_CORE;$A_CRASH"
  "SSF2-CJUTR7: counterproof: a shortened log that loses the processors and the sound is caught|ssf2t_report_graphics_processor_and_sound_lost_mutant_tests|$A_CORE;$A_CRASH"
  "SSF2-AMZHP5: the fight area from the settings file to the log, a crash report and a bug report|ssf2t_arena_log_tests|$A_SET;$A_CORE;$A_CRASH"
  "SSF2-AMZHP5: counterproof: a start that does not name the fight area is caught|ssf2t_arena_log_defect_tests --defect=startup_line_lost|$A_SET;$A_CORE;$A_CRASH"
  "SSF2-AMZHP5: counterproof: an unknown value logged as Fill 16:9 is caught|ssf2t_arena_log_defect_tests --defect=always_on|$A_SET;$A_CORE;$A_CRASH"
  "SSF2-AMZHP5: counterproof: a fight area deduced from the aspect ratio is caught|ssf2t_arena_log_defect_tests --defect=from_the_aspect_ratio|$A_SET;$A_CORE;$A_CRASH"
  "SSF2-AMZHP5: counterproof: the presentation taken for the aspect ratio is caught|ssf2t_arena_log_defect_tests --defect=presentation_for_aspect|$A_SET;$A_CORE;$A_CRASH"
  "SSF2-AMZHP5: counterproof: the setting logged as what the renderer did is caught|ssf2t_arena_log_defect_tests --defect=wish_as_effect|$A_SET;$A_CORE;$A_CRASH"
  "SSF2-AMZHP5: counterproof: a setting changed while the game runs and logged with its old value is caught|ssf2t_arena_log_defect_tests --defect=old_settings_kept|$A_SET;$A_CORE;$A_CRASH"
  "SSF2-AMZHP5: counterproof: the stage before in the line of the arena is caught|ssf2t_arena_log_defect_tests --defect=old_stage_kept|$A_SET;$A_CORE;$A_CRASH"
  "SSF2-AMZHP5: counterproof: a line with every frame is caught|ssf2t_arena_log_defect_tests --defect=line_every_frame|$A_SET;$A_CORE;$A_CRASH"
  "SSF2-AMZHP5: counterproof: a fight that ended shown as the current one is caught|ssf2t_arena_log_defect_tests --defect=never_left|$A_SET;$A_CORE;$A_CRASH"
  "SSF2-AMZHP5: counterproof: a shortened report without the fight area is caught|ssf2t_arena_log_defect_tests --defect=lost_when_shortened|$A_SET;$A_CORE;$A_CRASH"
  "SSF2-AMZHP5: counterproof: a shortened report with an old arena is caught|ssf2t_arena_log_defect_tests --defect=only_the_start_searched|$A_SET;$A_CORE;$A_CRASH"
  "SSF2-AMZHP5: counterproof: a shortened report without the GPU and the processor is caught|ssf2t_arena_log_defect_tests --defect=other_lines_lost|$A_SET;$A_CORE;$A_CRASH"
  "SSF2-AMZHP5: counterproof: a shortened report that does not know the lines of today's logger is caught|ssf2t_arena_log_defect_tests --defect=new_lines_unread|$A_SET;$A_CORE;$A_CRASH"
  "SSF2-AMZHP5: counterproof: a preview that is not what is sent is caught|ssf2t_arena_log_defect_tests --defect=preview_differs|$A_SET;$A_CORE;$A_CRASH"
  "SSF2-7365LS: from the Connection test to Online Match in a new process (the PC of the report, settings of 0.4.0, folders with accents and other scripts)|ssf2t_online_restart_tests|$A_PM;$A_SET;$A_RELAY;$A_CORE"
  "SSF2-7365LS: counterproof: a relay the Connection test ignores is caught|ssf2t_online_restart_defect_tests --defect=relay_ignored|$A_PM;$A_SET;$A_RELAY;$A_CORE"
  "SSF2-7365LS: counterproof: another public port taken for a refusal is caught|ssf2t_online_restart_defect_tests --defect=nat_taken_for_refusal|$A_PM;$A_SET;$A_RELAY;$A_CORE"
  "SSF2-7365LS: counterproof: a router without UPnP that blocks online play is caught|ssf2t_online_restart_defect_tests --defect=upnp_required|$A_PM;$A_SET;$A_RELAY;$A_CORE"
  "SSF2-7365LS: counterproof: a STUN answer reported as a direct connection is caught|ssf2t_online_restart_defect_tests --defect=stun_taken_for_direct|$A_PM;$A_SET;$A_RELAY;$A_CORE"
  "SSF2-7365LS: counterproof: a finished test lost with the restart is caught|ssf2t_online_restart_defect_tests --defect=test_not_saved|$A_PM;$A_SET;$A_RELAY;$A_CORE"
  "SSF2-7365LS: counterproof: settings of 0.4.0 lost with the finished test are caught|ssf2t_online_restart_defect_tests --defect=old_settings_dropped|$A_PM;$A_SET;$A_RELAY;$A_CORE"
  "SSF2-7365LS: counterproof: a shortened report without how Online Match ended is caught|ssf2t_report_log_defect_tests --defect=ending_lost|$A_PM;$A_CORE;$A_CRASH"
  "SSF2-9VLGXF: the online service's notices, the invite prompt and the friend picker over the game (keyboard, controller, both languages, every scale)|ssf2t_invite_ui_tests|$A_PM;$A_NET;$A_LOC"
  "SSF2-9VLGXF: counterproof: a prompt that outlives its invite is caught|ssf2t_invite_ui_defect_tests --defect=prompt_outlives_invite|$A_PM;$A_NET;$A_LOC"
  "SSF2-9VLGXF: counterproof: notices the game never shows are caught|ssf2t_invite_ui_defect_tests --defect=notices_not_shown|$A_PM;$A_NET;$A_LOC"
  "SSF2-9VLGXF: counterproof: a notice said again and again is caught|ssf2t_invite_ui_defect_tests --defect=notice_said_again|$A_PM;$A_NET;$A_LOC"
  "SSF2-9VLGXF: counterproof: a notice wider than its place is caught|ssf2t_invite_ui_defect_tests --defect=notice_text_cut|$A_PM;$A_NET;$A_LOC"
  "online-instances: each player's variables, controllers and windows, and normal play without them|ssf2t_local_session_tests|$A_CTRL;$A_PM;$A_SET;$A_DISP"
  "online-instances: counterproof: two players on one controller is caught|ssf2t_local_controller_defect_tests --defect=shared_controller|$A_CTRL;$A_PM;$A_SET;$A_DISP"
  "online-instances: counterproof: a controller taken although the other player holds it is caught|ssf2t_local_session_defect_tests --defect=claim_ignored|$A_CTRL;$A_PM;$A_SET;$A_DISP"
  "online-instances: counterproof: a controller lost with the focus is caught|ssf2t_local_controller_defect_tests --defect=lost_in_background|$A_CTRL;$A_PM;$A_SET;$A_DISP"
  "online-instances: counterproof: a keyboard that plays beside the controller of its player is caught|ssf2t_local_controller_defect_tests --defect=keyboard_plays_too|$A_CTRL;$A_PM;$A_SET;$A_DISP"
  "online-instances: counterproof: a window outside its display is caught|ssf2t_local_session_defect_tests --defect=window_off_display|$A_CTRL;$A_PM;$A_SET;$A_DISP"
  "online-instances: counterproof: a player who moves to another controller while its own is there is caught|ssf2t_local_session_defect_tests --defect=moved_to_other|$A_CTRL;$A_PM;$A_SET;$A_DISP"
  "online-instances: counterproof: one of two controllers that cannot be told apart being taken is caught|ssf2t_local_session_defect_tests --defect=alike_taken|$A_CTRL;$A_PM;$A_SET;$A_DISP"
  "online-instances: counterproof: a game muted when it loses the focus is caught|ssf2t_local_session_defect_tests --defect=focus_mutes|$A_CTRL;$A_PM;$A_SET;$A_DISP"
  "online-instances: counterproof: a normal start taken for a test instance is caught|ssf2t_local_session_defect_tests --defect=normal_play_is_local|$A_CTRL;$A_PM;$A_SET;$A_DISP"
  "online-instances: counterproof: a profile that is not the player's own being used is caught|ssf2t_local_session_defect_tests --defect=wrong_profile_accepted|$A_CTRL;$A_PM;$A_SET;$A_DISP"
  "online-instances: each player's controller on the real input driver: two virtual controllers, unplugged, replaced, alike and the keyboard|ssf2t_local_controller_tests|$A_CTRL;$A_PM;$A_SET;$A_DISP"
  "online-instances: counterproof: a game that opens every controller is caught|ssf2t_local_controller_defect_tests --defect=filter_lets_all|$A_CTRL;$A_PM;$A_SET;$A_DISP"
  "online-instances: counterproof: a controller the other player holds that is opened is caught|ssf2t_local_controller_defect_tests --defect=held_claim_ignored|$A_CTRL;$A_PM;$A_SET;$A_DISP"
  "online-instances: counterproof: an unplugged controller that stays is caught|ssf2t_local_controller_defect_tests --defect=removal_hidden|$A_CTRL;$A_PM;$A_SET;$A_DISP"
  "online-instances: counterproof: a closed game that keeps its controller is caught|ssf2t_local_controller_defect_tests --defect=claim_kept|$A_CTRL;$A_PM;$A_SET;$A_DISP"
  "online-instances: the launcher's updater checks in normal play and is never created in a test instance|ssf2t_local_updater_tests|$A_CTRL;$A_PM;$A_SET"
  "online-instances: counterproof: a test instance that starts the updater is caught|ssf2t_local_updater_defect_tests --defect=local_updater_enabled|$A_CTRL;$A_PM;$A_SET"
  "online-instances: counterproof: normal play without its updater is caught|ssf2t_local_updater_defect_tests --defect=normal_updater_disabled|$A_CTRL;$A_PM;$A_SET"
  "online-instances: two games at once on one PC keep 60 vertical blanks a second each, late wakes and stalls included|ssf2t_dual_pacing_tests|$A_DISP;$A_PM"
  "online-instances: counterproof: a blank schedule that drifts with late wakes is caught|ssf2t_dual_pacing_schedule_drifts_mutant_tests|$A_DISP;$A_PM"
  "online-instances: counterproof: a stall replayed as a burst is caught|ssf2t_dual_pacing_burst_after_stall_mutant_tests|$A_DISP;$A_PM"
  "SSF2-AMZHP5: counterproof: private data in the lines of a shortened report is caught|ssf2t_arena_log_defect_tests --defect=not_scrubbed|$A_SET;$A_CORE;$A_CRASH"
  "SSF2-AMZHP5: counterproof: a crash report without the fight area is caught|ssf2t_arena_log_defect_tests --defect=crash_field_lost|$A_SET;$A_CORE;$A_CRASH"
  "SSF2-AMZHP5: counterproof: a suite that writes every line of the log to its output is caught|ssf2t_arena_log_defect_tests --defect=console_flood|$A_SET;$A_CORE;$A_CRASH"
  "SSF2-EU6TA6: the log a report starts with (sessions of every version, crowded folders, the running log, dumps, shortened reports)|ssf2t_report_log_tests|$A_PM;$A_CORE;$A_CRASH"
  "SSF2-EU6TA6: counterproof: a game session of today's runtime taken for the launcher is caught|ssf2t_report_log_defect_tests --defect=old_mark_only|$A_PM;$A_CORE;$A_CRASH"
  "SSF2-EU6TA6: counterproof: a launcher session taken for the game is caught|ssf2t_report_log_defect_tests --defect=everything_is_gameplay|$A_PM;$A_CORE;$A_CRASH"
  "SSF2-EU6TA6: counterproof: launcher sessions that push the last game off the list are caught|ssf2t_report_log_defect_tests --defect=crowded_out|$A_PM;$A_CORE;$A_CRASH"
  "SSF2-EU6TA6: counterproof: a game that ended in the launcher's own log and is passed over is caught|ssf2t_report_log_defect_tests --defect=running_game_ignored|$A_PM;$A_CORE;$A_CRASH"
  "SSF2-EU6TA6: counterproof: a log the player chose and the page changes is caught|ssf2t_report_log_defect_tests --defect=choice_lost|$A_PM;$A_CORE;$A_CRASH"
  "SSF2-EU6TA6: counterproof: a crash dump offered with another log is caught|ssf2t_report_log_defect_tests --defect=dump_of_another_log|$A_PM;$A_CORE;$A_CRASH"
  "SSF2-EU6TA6: counterproof: a shortened report without the refused Online Match is caught|ssf2t_report_log_defect_tests --defect=refusal_lost|$A_PM;$A_CORE;$A_CRASH"
  "SSF2-EU6TA6: counterproof: a preview that is not what is sent is caught|ssf2t_report_log_defect_tests --defect=preview_differs|$A_PM;$A_CORE;$A_CRASH"
  "lifecycle|ssf2t_lifecycle_tests|$A_CORE"
  "launcher lifecycle: the launcher process ends, the game goes on (real processes, headless)|ssf2t_launcher_lifecycle_tests|$A_CORE;$A_SET"
  "launcher lifecycle: the old exit ends the process here, no library code runs|ssf2t_launcher_lifecycle_tests --defect=old-exit|$A_CORE"
  "launcher lifecycle: a launcher that waits for the game is caught|ssf2t_launcher_lifecycle_tests --defect=waits-for-game|$A_CORE"
  "launcher lifecycle: a game that ends early is caught, with its exit code|ssf2t_launcher_lifecycle_tests --defect=game-dies|$A_CORE"
  "launcher performance: how often it draws and waits, 60 to 360 Hz, idle, unfocused, minimized, one hour (virtual clock)|ssf2t_launcher_loop_tests|$A_CTRL;$A_DISP"
  "launcher performance: renderer choice, first-frame checks, recovery file and arguments|ssf2t_launcher_renderer_tests|$A_CTRL;$A_DISP"
  "launcher performance: the real window host (fallbacks, DPI, textures, close; SDL dummy driver)|ssf2t_launcher_host_tests|$A_CTRL;$A_DISP"
  "launcher performance: Play, refused starts and the launcher's place in the start|ssf2t_launcher_session_tests|$A_CTRL;$A_CORE"
  "launcher performance: the player's settings from the launcher to the game|ssf2t_launcher_handover_tests|$A_CTRL;$A_SET"
  "launcher performance: whole starts, driver crashes, hangs and a second launcher (real processes, headless)|ssf2t_launcher_process_tests|$A_CTRL;$A_CORE"
  "launcher performance counterproof: a launcher on the game's renderer is caught|ssf2t_launcher_session_heavy_renderer_mutant_tests|$A_CTRL;$A_CORE"
  "launcher performance counterproof: Direct3D 11 left out on Windows is caught|ssf2t_launcher_renderer_direct3d11_ignored_mutant_tests|$A_CTRL;$A_DISP"
  "launcher performance counterproof: no software fallback is caught|ssf2t_launcher_renderer_no_fallback_mutant_tests|$A_CTRL;$A_DISP"
  "launcher performance counterproof: a launcher that needs Vulkan is caught|ssf2t_launcher_renderer_vulkan_needed_mutant_tests|$A_CTRL;$A_DISP"
  "launcher performance counterproof: a first frame that was not presented is caught|ssf2t_launcher_host_present_ignored_mutant_tests|$A_CTRL;$A_DISP"
  "launcher performance counterproof: a test texture that is not uploaded is caught|ssf2t_launcher_host_upload_left_out_mutant_tests|$A_CTRL;$A_DISP"
  "launcher performance counterproof: a window left by a failed attempt is caught|ssf2t_launcher_host_attempt_leaked_mutant_tests|$A_CTRL;$A_DISP"
  "launcher performance counterproof: a recovery record that is ignored is caught|ssf2t_launcher_renderer_record_ignored_mutant_tests|$A_CTRL;$A_DISP"
  "launcher performance counterproof: a recovery record removed too early is caught|ssf2t_launcher_renderer_record_dropped_early_mutant_tests|$A_CTRL;$A_DISP"
  "launcher performance counterproof: a driver crash that comes back at every other start is caught|ssf2t_launcher_renderer_crash_loop_mutant_tests|$A_CTRL;$A_DISP"
  "launcher performance counterproof: a launcher without its 60 FPS limit is caught|ssf2t_launcher_loop_no_limit_mutant_tests|$A_CTRL;$A_DISP"
  "launcher performance counterproof: a launcher that follows a 240 Hz display is caught|ssf2t_launcher_loop_follows_display_mutant_tests|$A_CTRL;$A_DISP"
  "launcher performance counterproof: a launcher that never goes idle is caught|ssf2t_launcher_loop_never_idle_mutant_tests|$A_CTRL;$A_DISP"
  "launcher performance counterproof: a launcher that draws while minimized is caught|ssf2t_launcher_loop_draws_minimized_mutant_tests|$A_CTRL;$A_DISP"
  "launcher performance counterproof: a wait that burns the processor is caught|ssf2t_launcher_loop_busy_wait_mutant_tests|$A_CTRL;$A_DISP"
  "launcher performance counterproof: a first click that is lost is caught|ssf2t_launcher_host_first_click_lost_mutant_tests|$A_CTRL;$A_DISP"
  "launcher performance counterproof: a first controller command that is lost is caught|ssf2t_launcher_loop_first_command_lost_mutant_tests|$A_CTRL;$A_DISP"
  "launcher performance counterproof: a slow answer after a wait is caught|ssf2t_launcher_loop_late_answer_mutant_tests|$A_CTRL;$A_DISP"
  "launcher performance counterproof: frames made up for after a restore are caught|ssf2t_launcher_loop_frames_made_up_mutant_tests|$A_CTRL;$A_DISP"
  "launcher performance counterproof: operations that stop while minimized are caught|ssf2t_launcher_loop_work_suspended_mutant_tests|$A_CTRL;$A_CORE"
  "launcher performance counterproof: textures created again every frame are caught|ssf2t_launcher_host_textures_every_frame_mutant_tests|$A_CTRL;$A_DISP"
  "launcher performance counterproof: fonts rebuilt without a change of scale are caught|ssf2t_launcher_host_fonts_every_frame_mutant_tests|$A_CTRL;$A_DISP"
  "release-050-parity counterproof: a frame drawn while the renderer is replaced is caught|ssf2t_launcher_host_redraw_while_replaced_mutant_tests|$A_CTRL;$A_DISP"
  "release-050-parity counterproof: a frame drawn after the last renderer is gone is caught|ssf2t_launcher_host_drawn_without_renderer_mutant_tests|$A_CTRL;$A_DISP"
  "release-050-parity counterproof: an event handed over after the last renderer is gone is caught|ssf2t_launcher_host_events_without_renderer_mutant_tests|$A_CTRL;$A_DISP"
  "launcher performance counterproof: a launcher that stays after Play is caught|ssf2t_launcher_loop_stays_after_play_mutant_tests|$A_CTRL;$A_CORE"
  "launcher performance counterproof: two games for a repeated Play are caught|ssf2t_launcher_session_second_game_mutant_tests|$A_CTRL;$A_CORE"
  "launcher performance counterproof: a launcher window open during the game is caught|ssf2t_launcher_host_open_during_game_mutant_tests|$A_CTRL;$A_CORE"
  "launcher performance counterproof: settings lost on the way to the game are caught|ssf2t_launcher_handover_changes_lost_mutant_tests|$A_CTRL;$A_SET"
  "launcher performance counterproof: a player's folder that stays locked is caught|ssf2t_launcher_session_folder_held_mutant_tests|$A_CTRL;$A_CORE"
  "launcher performance counterproof: a launcher that closes when the game did not start is caught|ssf2t_launcher_session_closed_without_game_mutant_tests|$A_CTRL;$A_CORE"
  "launcher performance counterproof: a graphics card changed by the launcher is caught|ssf2t_launcher_handover_graphics_card_changed_mutant_tests|$A_CTRL;$A_SET"
  "launcher performance counterproof: a game's frame limit changed by the launcher is caught|ssf2t_launcher_handover_frame_limit_changed_mutant_tests|$A_CTRL;$A_SET"
  "release-050-parity: the launcher's real pages in every window from 1280x720 to 2560x1440 at 225%, by mouse, keyboard and controller, in English and Portuguese|ssf2t_launcher_pages_tests|$A_CTRL;$A_DISP"
  "release-050-parity counterproof: pages that do not fit the sidebar at 1920x1080 and 225% is caught|ssf2t_launcher_pages_tests --defect=last_pages_cut|$A_CTRL;$A_DISP"
  "release-050-parity counterproof: a page description cut at the side is caught|ssf2t_launcher_pages_tests --defect=description_cut|$A_CTRL;$A_DISP"
  "release-050-parity counterproof: a message that runs under the launcher's buttons is caught|ssf2t_launcher_pages_tests --defect=message_under_buttons|$A_CTRL;$A_DISP"
  "release-050-parity counterproof: a wrong start option explained in English to a Portuguese player is caught|ssf2t_launcher_handover_messages_always_english_mutant_tests|$A_CTRL;$A_SET"
  "physical heap stress|ssf2t_physical_heap_stress|$A_CORE"
  "title thread shutdown|ssf2t_title_thread_shutdown_tests|$A_CORE"
  "dispatch thread shutdown (repeated in child processes)|ssf2t_dispatch_shutdown_tests|$A_CORE"
  "runtime modules (load, missing driver, memory, crash text)|ssf2t_runtime_modules_tests|$A_CORE"
  "rexglue-0161-log-cleanup: the digest that counts the runtime log by kind of line (1 to 200000 lines, threads, errors anywhere, early end, limits)|ssf2t_log_digest_tests|$A_CORE"
  "rexglue-0161-log-cleanup: counterproof: an unexpected warning that is hidden is caught|ssf2t_log_digest_tests --defect=unexpected-warning-hidden|$A_CORE"
  "rexglue-0161-log-cleanup: counterproof: an unexpected error that is hidden is caught|ssf2t_log_digest_tests --defect=unexpected-error-hidden|$A_CORE"
  "rexglue-0161-log-cleanup: counterproof: a wrong number of warnings is caught|ssf2t_log_digest_tests --defect=warning-count-incorrect|$A_CORE"
  "rexglue-0161-log-cleanup: counterproof: an error that loses its text is caught|ssf2t_log_digest_tests --defect=diagnostic-context-lost|$A_CORE"
  "rexglue-0161-log-cleanup: counterproof: a run without its summary is caught|ssf2t_log_digest_tests --defect=summary-missing|$A_CORE"
  "rexglue-0161-log-cleanup: counterproof: a digest that grows with the log is caught|ssf2t_log_digest_tests --defect=log-buffer-unbounded|$A_CORE"
  "rexglue-0161-log-cleanup: guest handles are closed by their owner, once (never opened, half started, repeated, at the same time, reused numbers, references)|ssf2t_handle_ownership_tests|$A_CORE;$A_HOOK"
  "rexglue-0161-log-cleanup: counterproof: closing a handle that was never opened is caught|ssf2t_handle_ownership_tests --defect=invalid-handle-close|$A_CORE;$A_HOOK"
  "rexglue-0161-log-cleanup: counterproof: a handle closed twice is caught|ssf2t_handle_ownership_tests --defect=double-handle-close|$A_CORE;$A_HOOK"
  "rexglue-0161-log-cleanup: counterproof: closing the handle of another object is caught|ssf2t_handle_ownership_tests --defect=reused-handle-closed|$A_CORE;$A_HOOK"
  "rexglue-0161-log-cleanup: counterproof: a handle that stays open is caught|ssf2t_handle_ownership_tests --defect=valid-handle-leaked|$A_CORE;$A_HOOK"
  "rexglue-0161-log-cleanup: counterproof: an object that goes while it is in use is caught|ssf2t_handle_ownership_tests --defect=stale-runtime-reference|$A_CORE;$A_HOOK"
  "rexglue-0161-log-cleanup: counterproof: a failed close without a warning is caught|ssf2t_handle_ownership_tests --defect=failed-close-hidden|$A_CORE;$A_HOOK"
  "rexglue-0161-log-cleanup: controller mappings: SDL's own list, the optional file and the player's own mapping (Unicode, spaces, damaged, missing, unreadable, started again)|ssf2t_controller_mappings_tests|$A_CORE;$A_CTRL"
  "rexglue-0161-log-cleanup: counterproof: a mappings file that is gone is caught|ssf2t_controller_mappings_tests --defect=controller-db-missing|$A_CORE;$A_CTRL"
  "rexglue-0161-log-cleanup: counterproof: a mappings file without mappings is caught|ssf2t_controller_mappings_tests --defect=controller-db-invalid|$A_CORE;$A_CTRL"
  "rexglue-0161-log-cleanup: counterproof: a player's own mapping that is lost is caught|ssf2t_controller_mappings_tests --defect=controller-mapping-lost|$A_CORE;$A_CTRL"
  "rexglue-0161-log-cleanup: counterproof: a warning about the optional file is caught|ssf2t_controller_mappings_tests --defect=optional-file-warned|$A_CORE;$A_CTRL"
  "rexglue-0161-log-cleanup: counterproof: a file that cannot be read and is not reported is caught|ssf2t_controller_mappings_tests --defect=failed-file-hidden|$A_CORE;$A_CTRL"
  "rexglue-0161-log-cleanup: counterproof: a fixture folder shared with another run is caught|ssf2t_controller_mappings_tests --defect=shared-fixture-folder|$A_CORE;$A_CTRL"
  "rexglue-0161-log-cleanup: counterproof: a warning in the middle of the run is caught|ssf2t_dispatch_shutdown_tests --defect=unexpected-warning|$A_CORE"
  "rexglue-0161-log-cleanup: counterproof: an error in the middle of the run is caught|ssf2t_dispatch_shutdown_tests --defect=unexpected-error|$A_CORE"
  "rexglue-0161-log-cleanup: counterproof: a runtime that initializes twice is caught|ssf2t_dispatch_shutdown_tests --defect=initialized-twice|$A_CORE"
  "rexglue-0161-log-cleanup: counterproof: a runtime that is not unloaded is caught|ssf2t_dispatch_shutdown_tests --defect=unload-skipped|$A_CORE"
  "rexglue-0161-log-cleanup: counterproof: resources left in every cycle are caught|ssf2t_dispatch_shutdown_tests --defect=handles-left|$A_CORE"
  "rexglue-0161-log-cleanup: counterproof: a line in the report for every start is caught|ssf2t_dispatch_shutdown_tests --defect=every-line-reported|$A_CORE"
  "issue 22: stereo output (channels, volume, continuity, device loss)|ssf2t_audio_output_tests stereo|$A_CORE"
  "issue 22: 5.1 output (channels, volume, continuity, device loss)|ssf2t_audio_output_tests surround|$A_CORE"
  "issue 22: the SDL3 driver plays without a sound card|ssf2t_audio_output_tests sdl3|$A_CORE;$A_HOOK"
  "issue 22: wrong sides, levels, repeats and gaps are caught|ssf2t_audio_output_tests mutations|$A_CORE"
  "issue 22: channels of every SDL backend and output (scripted)|ssf2t_audio_driver_tests scripted|$A_CORE;$A_HOOK;$A_PLAT"
  "issue 22: channels on the real ALSA backend, stereo and 5.1 null outputs|ssf2t_audio_driver_tests alsa|$A_CORE;$A_PLAT"
  "issue 22: channels on a real PulseAudio server with null outputs|ssf2t_audio_driver_tests pulse|$A_CORE;$A_PLAT"
  "issue 22 counterproof: channels without patch 0079 (scripted)|ssf2t_audio_driver_without_0079_tests scripted|$A_CORE;$A_HOOK"
  "issue 22 counterproof: PulseAudio stereo without patch 0079|ssf2t_audio_driver_without_0079_tests pulse|$A_CORE;$A_PLAT"
  "SSF2-8DAU7J: the log has the audio output every time it opens|ssf2t_audio_driver_tests described|$A_CORE;$A_HOOK;$A_PLAT"
  "SSF2-8DAU7J: counterproof: the audio line without patch 0082|ssf2t_audio_driver_without_0082_tests described|$A_CORE;$A_HOOK"
  "issue 22: XMA context, every order of title and decoder|ssf2t_xma_context_tests|$A_CORE;$A_HOOK"
  "issue 22 counterproof: XMA context without patch 0077|ssf2t_xma_context_without_0077_tests|$A_CORE;$A_HOOK"
  "issue 22: audio worker wakeups, recovery and stop without a device|ssf2t_audio_worker_tests|$A_CORE;$A_HOOK"
  "issue 22 counterproof: audio worker without patch 0078|ssf2t_audio_worker_without_0078_tests|$A_CORE;$A_HOOK"
  "audio worker counterproof: a stream that stays open after the stop is caught|ssf2t_audio_worker_stream_left_open_mutant_tests|$A_CORE;$A_HOOK"
  "SSF2-CJUTR7: counterproof: audio worker without patch 0086|ssf2t_audio_worker_without_0086_tests|$A_CORE;$A_HOOK"
  "SSF2-CJUTR7: counterproof: a client called while it leaves is caught|ssf2t_audio_worker_called_while_leaving_mutant_tests|$A_CORE;$A_HOOK"
  "SSF2-CJUTR7: counterproof: a client that waits for its own callback is caught|ssf2t_audio_worker_waits_for_itself_mutant_tests|$A_CORE;$A_HOOK"
  "SSF2-CJUTR7: counterproof: a frame from a client that is gone, the crash of the report, is caught|ssf2t_audio_worker_gone_client_submits_mutant_tests|$A_CORE;$A_HOOK"
  "release-050-parity counterproof: one end signal for all audio clients, which leaves a thread waiting, is caught|ssf2t_audio_worker_one_signal_for_all_mutant_tests|$A_CORE;$A_HOOK"
  "release-050-parity: a crash report names the guest address and thread and nothing else|ssf2t_crash_address_tests|$A_CORE;$A_HOOK"
  "release-050-parity counterproof: the crash text without patch 0080 is caught|ssf2t_crash_address_without_0080_tests|$A_CORE;$A_HOOK"
  "release-050-parity counterproof: a crash text that runs to the end of its buffer is caught|ssf2t_crash_address_whole_buffer_mutant_tests|$A_CORE;$A_HOOK"
  "SSF2-CJUTR7: where the runtime puts the threads of the game on 1 to 64 processors, and one warning|ssf2t_thread_processor_tests|$A_CORE;$A_HOOK"
  "SSF2-CJUTR7: counterproof: a warning with every GPU interrupt, as in 0.4.0, is caught|ssf2t_thread_processor_warning_every_call_mutant_tests|$A_CORE;$A_HOOK"
  "SSF2-CJUTR7: counterproof: threads bound to processors that do not exist are caught|ssf2t_thread_processor_binds_on_few_processors_mutant_tests|$A_CORE;$A_HOOK"
  "SSF2-CJUTR7: counterproof: a processor the game cannot read back is caught|ssf2t_thread_processor_processor_not_recorded_mutant_tests|$A_CORE;$A_HOOK"
  "SSF2-CJUTR7: what the log and a crash report say about the audio engine and the processors|ssf2t_audio_progress_tests|$A_CORE;$A_HOOK"
  "SSF2-CJUTR7: counterproof: an audio engine that stops without a line is caught|ssf2t_audio_progress_stall_unseen_mutant_tests|$A_CORE;$A_HOOK"
  "SSF2-CJUTR7: counterproof: a line with every frame is caught|ssf2t_audio_progress_line_every_frame_mutant_tests|$A_CORE;$A_HOOK"
  "SSF2-CJUTR7: counterproof: a paused game taken for a stall is caught|ssf2t_audio_progress_pause_taken_for_stall_mutant_tests|$A_CORE;$A_HOOK"
  "SSF2-CJUTR7: counterproof: stalls that fill the log are caught|ssf2t_audio_progress_stalls_without_limit_mutant_tests|$A_CORE;$A_HOOK"
  "SSF2-CJUTR7: counterproof: processors the game may not use counted as usable are caught|ssf2t_audio_progress_processors_all_usable_mutant_tests|$A_CORE;$A_HOOK"
)
# Timing, real sockets, devices, global state or a shared file: these never run beside another step.
ALONE_SUITES=' unsafe_menus unsafe_menus_defect achievement achievement_metadata update linux_appimage linux_appimage_defect clipboard_sdl crash_report crash_dump lifecycle title_thread_shutdown
 physical_heap_stress gpu_register_wake gpu_fence_wait input_source_latency d3d12_transfer_short_circuit d3d12_sampler_memo d3d12_async_submission
 graphics_adapter window_host window_placement dpi netplay_online_game_socket online_connection relaunch launcher_lifecycle log_path log_filter
 active_log diagnostics guest_clock dispatch_shutdown runtime_modules log_digest audio_output audio_driver audio_worker file_dialog file_picker
 launcher_host launcher_process notice_window notice_window_defect websocket_threads websocket_threads_defect upnp_socket upnp_socket_defect '
ALONE_SUITES="${ALONE_SUITES//$'\n'/ }"

inspect_binaries() {
  local file label failures=0 highest="" glibc local_hits path libs
  mapfile -t libs < <(sed "s|^|$SDK/lib/|" <<<"$RUNTIME_LIBS")
  echo "== Shipped runtime libraries and the production link"
  for file in "${libs[@]}" "$BUILD/ssf2t_linux_production_check"; do
    [ -f "$file" ] || { echo "PARITY FAIL: missing $file"; failures=$((failures + 1)); continue; }
    check_elf_file "$(basename "$file")" "$file" ' libX11.so.6 libX11-xcb.so.1 libxcb.so.1 libwayland-client.so.0 ' ||
      failures=$((failures + $?))
  done
  echo "== Every test program (GLIBC versions)"
  for file in "$BUILD"/ssf2t_*; do
    [ -f "$file" ] && [ -x "$file" ] && [ "$(head -c 4 "$file")" = $'\x7fELF' ] || continue
    glibc="$(readelf -V -W "$file" 2>/dev/null | elf_glibc_text)"
    check_elf_glibc "$(basename "$file")" "$glibc" || failures=$((failures + 1))
    [ -n "$glibc" ] && highest="$(printf '%s\n%s\n' "$highest" "$glibc" | sort -V | tail -1)"
  done
  for file in "${libs[@]}" "$BUILD/ssf2t_linux_production_check"; do
    glibc="$(readelf -V -W "$file" 2>/dev/null | elf_glibc_text)"
    [ -n "$glibc" ] && highest="$(printf '%s\n%s\n' "$highest" "$glibc" | sort -V | tail -1)"
  done
  echo "@ENV|highest_glibc=GLIBC_$highest|" >>"$REC"
  echo "  highest GLIBC symbol version required by any Linux binary built or shipped here: GLIBC_$highest (baseline GLIBC_$MAX_GLIBC)"
  echo "== C++ data symbols shared by the program and the runtime libraries"
  bash "$SRC/tools/check-elf-abi.sh" "$BUILD/ssf2t_linux_production_check" "${libs[@]}" ||
    { echo "PARITY FAIL: Linux binary uses other C++ library headers than the ReXGlue libraries"; failures=$((failures + 1)); }
  echo "== Local paths in the production link"
  for path in "$ROOT" "$WORK" "$HOME" 'S:\' "/mnt/s/"; do
    if grep -qaF -- "$path" "$BUILD/ssf2t_linux_production_check"; then
      echo "PARITY FAIL: the production link contains the local path $path"
      failures=$((failures + 1))
    fi
  done
  return $failures
}
binaries_check() {
  local log="$TMP/binaries.log"
  inspect_binaries 2>&1 | tee "$log"
  local failures=${PIPESTATUS[0]}
  if [ "$(grep -c 'requires GLIBC' "$log")" = 0 ] && [ "$PROD_OK" = 1 ]; then step_record PASS "no Linux binary needs a glibc newer than $MAX_GLIBC ($(grep -o 'GLIBC_[0-9.]*  *(baseline' "$log" | head -1 | sed 's/ (baseline//'))" "$A_GLIBC"
  else step_record FAIL "a Linux binary needs a glibc newer than $MAX_GLIBC, or none could be inspected" "$A_GLIBC"; fi
  if ! grep -q 'PARITY FAIL: Linux RPATH/RUNPATH' "$log" && [ "$PROD_OK" = 1 ]; then
    step_record PASS "RPATH/RUNPATH of the production link and the shipped runtime libraries is \$ORIGIN only" "$A_RPATH"
  else step_record FAIL "RPATH/RUNPATH leaks a path or could not be inspected" "$A_RPATH"; fi
  if ! grep -q 'PARITY FAIL: Linux binary\|contains the local path' "$log" && [ "$PROD_OK" = 1 ]; then
    step_record PASS "dynamic dependencies of the production link and the shipped runtime libraries are as intended (no libssl, no RenderDoc, no layers, no local paths)" "$A_DEPS"
  else step_record FAIL "unexpected dynamic dependencies or local paths in a Linux binary" "$A_DEPS"; fi
  if [ "$failures" != 0 ]; then
    echo "  ($failures binary check(s) failed)"
    grep -q "^FAIL|" "$REC" || step_record FAIL "binary inspection found $failures problem(s)" "$A_DEPS"
  fi
  [ "$failures" = 0 ] && [ "$PROD_OK" = 1 ]
}

# ---- Packaging: a fixture AppDir staged and scanned by the release policy, then run as an AppImage ---------------------

package_fixture() {
  local fix="$TMP/package" bin="$TMP/package/bin" appdir="$TMP/package/AppDir" id package
  rm -rf "$fix"
  mkdir -p "$bin/assets/launcher"
  policy_init "$SRC"
  id="$APP_ID"
  cat >"$fix/stub.c" <<STUB
#include <libgen.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
static const char* const kApplicationId = "$id";
int main(int argc, char** argv) {
  const char* image = getenv("APPIMAGE");
  const char* appdir = getenv("APPDIR");
  char exe[4096] = {0};
  if (readlink("/proc/self/exe", exe, sizeof exe - 1) < 0) exe[0] = 0;
  printf("STUB id=%s appimage=%s appdir=%s exe=%s argc=%d\n", kApplicationId, image ? image : "", appdir ? appdir : "", exe, argc);
  if (image) {
    char copy[4096];
    snprintf(copy, sizeof copy, "%s", image);
    char folder[4096];
    snprintf(folder, sizeof folder, "%s/user_data", dirname(copy));
    mkdir(folder, 0755);
    char file[4200];
    snprintf(file, sizeof file, "%s/stub.txt", folder);
    FILE* out = fopen(file, "w");
    if (out) { fprintf(out, "%s\n", appdir ? appdir : ""); fclose(out); }
  }
  return argc > 1 && strcmp(argv[1], "--exit7") == 0 ? 7 : 0;
}
STUB
  printf 'void ssf2t_stub_library(void) {}\n' >"$fix/lib.c"
  clang-20 -O1 -g -Wl,-rpath,'$ORIGIN' "$fix/stub.c" -o "$bin/$BIN_NAME" || return 1
  clang-20 -shared -fPIC -O1 -Wl,-rpath,'$ORIGIN' "$fix/lib.c" -o "$fix/lib.so" || return 1
  for package in $RUNTIME_LIBS; do cp "$fix/lib.so" "$bin/$package"; done
  cp "$SRC/config/ssf2t_hd_remix.toml" "$bin/$BIN_NAME.toml"
  cp "$SRC/assets/launcher/header-art.png" "$bin/assets/launcher/header-art.png"
  cp "$SRC/assets/launcher/sponsor-heart.png" "$bin/assets/launcher/sponsor-heart.png"
  mkdir -p "$bin/assets/characters"
  for package in $CHARACTER_PACKAGES; do printf 'placeholder' >"$bin/assets/characters/$package"; done
  stage_appdir "$appdir" "$bin" "$fix/symbols" "$SRC"
}
APPDIR_FIXTURE="$TMP/package/AppDir"
appdir_policy() { policy_init "$SRC"; scan_appdir "$APPDIR_FIXTURE" "fixture AppDir" "$ROOT" "$WORK" "$HOME"; }

forbidden_case() {  # description reason-the-scan-must-give setup-command (run inside a copy of the AppDir)
  local copy="$TMP/forbidden" report
  rm -rf "$copy"
  cp -a "$APPDIR_FIXTURE" "$copy"
  ( cd "$copy" && eval "$3" ) >/dev/null 2>&1
  report="$( ( scan_appdir "$copy" "fixture AppDir" "$ROOT" "$WORK" "$HOME" ) 2>&1 )"
  case "$report" in
    *"$2"*) ;;
    *) echo "PARITY FAIL: the release policy does not reject $1 for the right reason (expected '$2')"; return 1 ;;
  esac
}

# Each case adds one forbidden thing to a copy of the clean AppDir; the scan must name that rule, not only notice an unlisted file.
forbidden_policy() {
  policy_init "$SRC"
  local failed=0 name="forbidden name" type="forbidden file type" layer="RenderDoc, Tracy or Vulkan layer file"
  forbidden_case "default.xex" "$name" "touch usr/bin/default.xex" || failed=1
  forbidden_case "a title update default.xexp" "$name" "touch usr/bin/default.xexp" || failed=1
  forbidden_case "game data" "$name" "mkdir usr/bin/game && touch usr/bin/game/x" || failed=1
  forbidden_case "content" "$name" "mkdir usr/bin/content" || failed=1
  forbidden_case "a SystemUpdate folder" "$name" "mkdir 'usr/bin/\$SystemUpdate'" || failed=1
  forbidden_case "user_data" "$name" "mkdir usr/bin/user_data" || failed=1
  forbidden_case "a settings.toml leftover" "$name" "touch usr/bin/settings.toml" || failed=1
  forbidden_case "saves" "$type" "touch usr/bin/save.sav" || failed=1
  forbidden_case "logs" "$type" "touch usr/bin/ssf2t.log" || failed=1
  forbidden_case "an ISO image" "$type" "touch usr/bin/game.iso" || failed=1
  forbidden_case "an Xbox executable file" "$type" "touch usr/bin/image.xex" || failed=1
  forbidden_case "a RenderDoc capture" "$type" "touch usr/bin/capture.rdc" || failed=1
  forbidden_case "a git file" "$type" "touch usr/bin/.gitignore" || failed=1
  forbidden_case "an .orig leftover" "$type" "touch usr/bin/a.orig" || failed=1
  forbidden_case "a .rej leftover" "$type" "touch usr/bin/a.rej" || failed=1
  forbidden_case "a temporary file" "$type" "touch usr/bin/a.tmp" || failed=1
  forbidden_case "an editor backup" "$type" "touch 'usr/bin/a~'" || failed=1
  forbidden_case "a debug symbol file" "$type" "touch usr/bin/program.debug" || failed=1
  forbidden_case "TracyClient" "$layer" "touch usr/bin/TracyClient.so" || failed=1
  forbidden_case "a RenderDoc library" "$layer" "touch usr/bin/librenderdoc.so" || failed=1
  forbidden_case "a Vulkan layer manifest" "$layer" "touch usr/bin/VkLayer_test.json" || failed=1
  forbidden_case "an Xbox 360 package" "Xbox 360 package or executable" "printf 'LIVE0000' > usr/bin/package.bin" || failed=1
  forbidden_case "an Xbox 360 executable" "Xbox 360 package or executable" "printf 'XEX20000' > usr/bin/image.bin" || failed=1
  forbidden_case "a Windows binary" "Windows binary" "printf 'MZ000000' > usr/bin/tool.bin" || failed=1
  forbidden_case "a missing character package" "unexpected AppDir contents" "rm usr/bin/assets/characters/ultra_portraits.bin" || failed=1
forbidden_case "an unknown character package" "unexpected AppDir contents" "touch usr/bin/assets/characters/other.bin" || failed=1
forbidden_case "a package outside its folder" "unexpected AppDir contents" "cp usr/bin/assets/characters/ultra_portraits.bin usr/bin/" || failed=1
forbidden_case "DEBUG_SAULO diagnostics" "DEBUG_SAULO in file" "echo DEBUG_SAULO >> usr/share/doc/$BIN_NAME/LICENSE" || failed=1
  forbidden_case "a local path inside a file" "local path in file" "echo '$ROOT' >> usr/share/doc/$BIN_NAME/LICENSE" || failed=1
  forbidden_case "a symbolic link" "symbolic link" "ln -s usr/bin/$BIN_NAME link" || failed=1
  forbidden_case "an unlisted file" "unexpected AppDir contents" "touch usr/bin/extra.bin" || failed=1
  forbidden_case "an absolute RUNPATH on the program" "RPATH/RUNPATH" "patchelf --set-rpath /opt/lib usr/bin/$BIN_NAME" || failed=1
  forbidden_case "a build folder as RUNPATH of the runtime" "RPATH/RUNPATH" "patchelf --set-rpath '\$ORIGIN:$WORK/tools/rexglue/lib' usr/bin/librexkernel.so" || failed=1
  forbidden_case "the ReXGlue 0.10 runtime" "unexpected AppDir contents" "touch usr/bin/librexruntime.so" || failed=1
  forbidden_case "a missing ReXGlue library" "unexpected AppDir contents" "rm usr/bin/librexkernel.so" || failed=1
  forbidden_case "another configuration's ReXGlue library" "unexpected AppDir contents" "touch usr/bin/librexkerneld.so" || failed=1
  forbidden_case "a program without an \$ORIGIN RUNPATH" "RPATH/RUNPATH" "patchelf --remove-rpath usr/bin/$BIN_NAME" || failed=1
  forbidden_case "a desktop file naming another window class" "StartupWMClass" "sed -i 's/^StartupWMClass=.*/StartupWMClass=other/' $APP_ID.desktop" || failed=1
  return $failed
}
appimage_fixture() {
  local out="$TMP/appimage" image failed=0 output status
  policy_init "$SRC"
  rm -rf "$out"
  mkdir -p "$out"
  ensure_appimage_tools "$SRC" "$WORK" || return 1
  image="$out/SSF2THDRemix-v0.0.0-x86_64.AppImage"
  ARCH=x86_64 "$APPIMAGETOOL" --appimage-extract-and-run --no-appstream --runtime-file "$APPIMAGE_RUNTIME" \
    "$APPDIR_FIXTURE" "$image" >/dev/null 2>&1 || { echo "PARITY FAIL: appimagetool could not build the fixture AppImage"; return 1; }
  chmod 755 "$image"
  bash "$SRC/tools/build-appimage-runtime.sh" --check-image "$image" || { echo "PARITY FAIL: the fixture AppImage does not start with the reviewed runtime"; failed=1; }
  cp "$image" "$image.tampered"
  printf 'X' | dd of="$image.tampered" bs=1 seek=5000 conv=notrunc 2>/dev/null
  if bash "$SRC/tools/build-appimage-runtime.sh" --check-image "$image.tampered" >/dev/null 2>&1; then
    echo "PARITY FAIL: an AppImage with an altered runtime was accepted"; failed=1
  fi
  rm -f "$image.tampered"
  bash "$SRC/tools/build-appimage-runtime.sh" --check "$image" || { echo "PARITY FAIL: the fixture AppImage does not carry the pinned runtime"; failed=1; }

  echo "-- extract-and-run"
  output="$(cd "$out" && APPIMAGE_EXTRACT_AND_RUN=1 "$image" one two 2>&1)"; status=$?
  echo "$output" | sed 's/^/   /'
  [ "$status" = 0 ] || { echo "PARITY FAIL: extract-and-run exited $status"; failed=1; }
  case "$output" in *"appimage=$image "*) ;; *) echo "PARITY FAIL: extract-and-run does not expose the original AppImage path"; failed=1 ;; esac
  case "$output" in *"appdir=${TMPDIR:-/tmp}/appimage_extracted_"*) ;; *) echo "PARITY FAIL: extract-and-run did not run from an extracted folder"; failed=1 ;; esac
  [ -f "$out/user_data/stub.txt" ] || { echo "PARITY FAIL: user data was not written beside the AppImage"; failed=1; }
  extracted="$(echo "$output" | sed -n 's/.* appdir=\([^ ]*\) .*/\1/p' | head -1)"
  [ -n "$extracted" ] && [ ! -e "$extracted" ] || { echo "PARITY FAIL: the extracted folder ${extracted:-?} was left behind"; failed=1; }
  rm -rf "$out/user_data"

  echo "-- exit status is passed through"
  (cd "$out" && APPIMAGE_EXTRACT_AND_RUN=1 "$image" --exit7 >/dev/null 2>&1); status=$?
  [ "$status" = 7 ] || { echo "PARITY FAIL: the program's exit status 7 became $status"; failed=1; }
  rm -rf "$out/user_data"

  echo "-- FUSE unavailable: the runtime falls back to extract-and-run"
  # /dev/fuse is replaced inside a private mount namespace, so the kernel refuses the mount as it does where FUSE is missing.
  output="$(cd "$out" && unshare -m bash -c 'mount --bind /dev/null /dev/fuse && exec "$0" fallback' "$image" 2>&1)"; status=$?
  echo "$output" | sed 's/^/   /'
  [ "$status" = 0 ] || { echo "PARITY FAIL: the AppImage did not start without FUSE (exit $status)"; failed=1; }
  case "$output" in *"argc=2"*) ;; *) echo "PARITY FAIL: the program did not run without FUSE"; failed=1 ;; esac
  case "$output" in *"appdir=${TMPDIR:-/tmp}/appimage_extracted_"*) ;; *) echo "PARITY FAIL: without FUSE the program did not run from an extracted folder"; failed=1 ;; esac
  [ -f "$out/user_data/stub.txt" ] || { echo "PARITY FAIL: user data was not written beside the AppImage without FUSE"; failed=1; }
  rm -rf "$out/user_data"
  return $failed
}
# ---- The plan ------------------------------------------------------------------------------------------------------------

NODE_AREAS="$A_WORKER;$A_NET;$A_RELAY;$A_PM;$A_MULTI"
step runtime_check "patched ReXGlue runtime in the build folder's SDK" "$A_BDIR;$A_ENV" 900 0 "" "" runtime_check
step production "production sources compile and link on Linux" "$A_PROD" 3600 1 "" "" production_check
step build_suites "build the C++ suites" "$A_CORE" 3600 1 "" "" build_suites
step policy_self_test "policy self-test (GLIBC, RUNPATH, dependencies)" "$A_GLIBC;$A_RPATH;$A_DEPS;$A_PKG" 900 0 "" "" policy_self_test
step codegen_selftest "codegen scanner self-test" "$A_CORE" 900 0 "" "" codegen_selftest
step guest_code "generated guest code matches config/guest" "$A_B13;$A_TU" 900 0 "" "" guest_code
step rexglue_stack "ReXGlue SDK rules (version, mixed or incomplete runtime, stock and stale libraries, patch series, guest images)" "$A_BDIR;$A_PKG;$A_B13;$A_TU" 900 0 "" "" rexglue_stack
step rexglue_0161 "rexglue-0161: nothing of 0.16.0 (SDK, headers, source, game code) is accepted, and counterproofs" "$A_CORE;$A_B13;$A_TU;$A_HOOK" 900 0 "" "" rexglue_0161
step rexglue_counterproofs "ReXGlue SDK rules counterproofs (old, mixed and stock runtime, fingerprint, library, patches, guest code)" "$A_BDIR;$A_PKG;$A_HOOK" 900 0 "" "" rexglue_counterproofs
step runner_log_producer "runner output: build the producer of synthetic logs" "$A_GATE" 300 0 "" "" runner_log --compile "$TMP/log_producer"
step runner_log "runner output: every byte in the log folder, the copy while a step runs, limits, a stopped run, a folder that cannot be written" "$A_GATE" 600 0 \
  "runner_log_producer" "" runner_log "$TMP/log_producer"
while IFS='|' read -r name _ what _; do
  step "runner_log_defect_--defect=$name" "runner output: counterproof: $what is caught" "$A_GATE" 300 0 "runner_log_producer" "" runner_log "$TMP/log_producer" "--defect=$name"
done < <(bash "$ROOT/tools/test-runner-log.sh" --list-defects)
step scripts_parse "Linux scripts parse (tools/*.sh, AppRun)" "$A_PKG" 900 0 "" "" scripts_parse
step gate_self_test "gate self-test: a suite a failed build left out is BLOCKED, the order of the steps, what still fits in the time" "$A_GATE" 900 0 "" "" gate_self_test
step appimage_pins "AppImage release pins (runtime source, patch and SHA-256, appimagetool, --runtime-file, wrong inputs refused)" "$A_PKG" 900 0 "" "" appimage_pins
step node_service "online service (Worker, Node)" "$NODE_AREAS" 900 0 "" "" in_lobby --test 'test/*.test.js'
step node_fights "fight telemetry (Worker, Node)" "$A_FIGHT;$A_WORKER;$A_NET;$A_MULTI" 900 0 "" "" in_lobby --test test/fights.test.js test/wire.test.js
step node_recent "recent matches (Worker, Node)" "$A_RECENT;$A_WORKER" 900 0 "" "" in_lobby --test test/recent.test.js
step node_abuse "abuse protection (Worker, Node)" "$A_ABUSE;$A_WORKER" 900 0 "" "" in_lobby --test test/abuse.test.js
step node_analytics "character and matchup analytics (Worker, Node)" "$A_CHARS;$A_MATCHUPS;$A_WORKER" 900 0 "" "" in_lobby --test test/analytics.test.js
step node_dashboard "dashboard (page and admin API, Node)" "$A_DASH;$A_WORKER" 900 0 "" "" in_lobby --test test/dashboard.test.js test/admin.test.js
step node_reports "bug reports (protocol, answers, admin Bugs page, migrations, Node)" "$A_DASH;$A_WORKER;$A_NET" 900 0 "" "" in_lobby --test test/incidents.test.js test/report_feedback.test.js test/admin_bugs.test.js test/report_scope.test.js
step node_report_counterproofs "bug report counterproofs (Worker and admin page, Node)" "$A_DASH;$A_WORKER" 900 0 "" "" in_lobby test/report_counterproofs.mjs
step node_next_version "release-050-parity: this version beside 0.4.0 on both services (lobby, friends, counts, reports, Node)" "$A_DASH;$A_WORKER;$A_NET" 900 0 "" "" in_lobby --test test/next_version.test.js
step node_dumps "crash dumps (upload, limits, storage, migrations, admin download, Node)" "$A_DASH;$A_WORKER;$A_NET" 900 0 "" "" in_lobby --test test/dumps.test.js
for case in "|a goodbye, the end of a process and the end of its output are told apart" \
  "goodbye_taken_for_the_end|counterproof: a goodbye taken for the end of the game is caught" \
  "held_output_unseen|counterproof: output that something still holds and nobody notices is caught" \
  "held_output_taken_for_a_hang|counterproof: held output taken for a game that hangs is caught"; do
  defect="${case%%|*}"
  step "player_ending${defect:+_--defect=$defect}" "release-050-final-recovery: ${case#*|}" "$A_GATE;$A_PM" 900 0 "" "" player_ending ${defect:+"--defect=$defect"}
done
for case in "|a result is used again only while all it rests on is the same" \
  "libraries_ignored|counterproof: a new runtime that keeps old results is caught" \
  "source_reads_missed|counterproof: a source file a suite reads, and nobody counts, is caught" \
  "names_alone_compared|counterproof: other contents under the same name are caught" \
  "arguments_ignored|counterproof: another case of a suite taken for the same one is caught" \
  "build_folder_taken_for_source|counterproof: a build that takes back results it has nothing to do with is caught" \
  "change_during_run_unseen|counterproof: a file that changes while the steps run is caught"; do
  defect="${case%%|*}"
  step "step_keys${defect:+_--defect=$defect}" "release-050-final-recovery: ${case#*|}" "$A_GATE" 900 0 "" "" step_keys ${defect:+"--defect=$defect"}
done
step node_dump_counterproofs "crash dump counterproofs (Worker and admin page, Node)" "$A_DASH;$A_WORKER" 900 0 "" "" in_lobby test/dump_counterproofs.mjs
step online_instances "online-instances: two profiles, the official service, linked and held profiles" "$A_PM;$A_NET;$A_DATA" 600 1 "" "" online_instances
for case in "localhost_service|a game sent to a service of this PC" \
  "shared_profile|two players on one profile" \
  "identity_copied|the online identity of the main folder being copied" \
  "same_controller|one controller given to two players" \
  "linked_profile|a profile that is a link being used" \
  "main_profile|the main user folder being used" \
  "held_profile_opened|a second program on a profile in use" \
  "both_audible|both games heard when one was chosen" \
  "other_process_taken|a process of someone else being taken for a player" \
  "other_program_selected|-Stop reaching another program" \
  "reused_pid_accepted|-Stop reaching a process that took the id of a closed game" \
  "player_ignored|an open game -Stop leaves alone" \
  "repeat_has_effect|a repeated -Stop that still asks something to close" \
  "wrong_target|-Stop asking the wrong process to close" \
  "forced_although_closed|a game that closed being ended by force" \
  "failure_stops_the_rest|one game that cannot be closed leaving the other open" \
  "left_open_reported_closed|a game still open reported as closed" \
  "temporaries_kept|a test that leaves its temporary files behind" \
  "persistent_as_temporary|a lasting file taken for a temporary one"; do
  step "online_instances_${case%%|*}" "online-instances: counterproof: ${case#*|} is caught" "$A_PM;$A_NET;$A_DATA" 600 1 "" "" \
    online_instances --defect "${case%%|*}"
done
step mutations_node "fight telemetry mutations (Worker and dashboard)" "$A_FIGHT;$A_WORKER;$A_DASH;$A_RECENT" 1800 1 "" "" in_lobby test/mutations.mjs node

ALL_SUITE_IDS=()
for suite in "${SUITES[@]}"; do
  IFS='|' read -r what command areas <<<"$suite"
  read -r -a argv <<<"$command"
  bare="${argv[0]#ssf2t_}"
  bare="${bare%_tests}"
  id="$bare${argv[1]:+_${argv[1]}}"
  alone=0
  [[ "$ALONE_SUITES" != *" $bare "* ]] || alone=1
  ALL_SUITE_IDS+=("$id")
  step "$id" "$what" "$areas" 600 "$alone" "~build_suites" "${argv[0]}" suite_run "${argv[@]}"
done

INTEGRATION_AREAS="$A_NET;$A_RELAY;$A_PM;$A_MULTI;$A_WORKER"
TLS_AREAS="$A_WS;$A_NET"
step online_integration "online integration (C++ client against the local lobby)" "$INTEGRATION_AREAS" 600 1 "~build_suites" ssf2t_online_integration_tests lobby_integration
for case in "|two friends from the invite to the fight (every kind of router, the relay, invites, lost connections, rematches)" \
  "relay_never_chosen|counterproof: a match that never falls back to the relay is caught" \
  "stun_taken_for_path|counterproof: a STUN answer taken for a path to the friend is caught" \
  "only_one_on_relay|counterproof: a relay only one of the two players uses is caught" \
  "old_session_reused|counterproof: a new match on the session of the last one is caught" \
  "peer_leave_ignored|counterproof: a friend who left and still holds the player is caught" \
  "starts_alone|counterproof: a fight that starts before the other player is ready is caught" \
  "inputs_not_sent|counterproof: buttons that never reach the friend are caught" \
  "lobby_not_found_again|counterproof: an Online Match lost with its first failed connection is caught" \
  "declined_invite_stays|counterproof: a declined invite that stays is caught" \
  "invite_used_twice|counterproof: an accepted invite that can be used again is caught" \
  "repeated_invite_kept|counterproof: an invite listed twice is caught" \
  "new_invite_dropped|counterproof: an accepted invite lost to another match is caught" \
  "join_outlives_lobby|counterproof: a match that opens after the player left is caught" \
  "cancelled_match_opens|counterproof: a match of a cancelled Online Match is caught"; do
  defect="${case%%|*}"
  suite=friend_match
  [ -z "$defect" ] || suite=friend_match_defect
  step "$suite${defect:+_--defect=$defect}" "SSF2-9VLGXF: ${case#*|}" "$INTEGRATION_AREAS" 600 1 "~build_suites" \
    "ssf2t_${suite}_tests" with_lobby "ssf2t_${suite}_tests" ${defect:+"--defect=$defect"}
done
step local_handover "online-instances: a player's controller, UDP port, profile and logs from the launcher to the game and back, killed, failed and started twice" \
  "$A_CTRL;$A_PM;$A_CORE" 600 1 "~build_suites" ssf2t_local_handover_tests suite_run ssf2t_local_handover_tests
for case in "controller_kept|a program that keeps its controller from the next one" \
  "does_not_wait|a program that does not wait for the one before it" \
  "controller_lost|a controller lost when the next program does not start"; do
  step "local_handover_defect_--defect=${case%%|*}" "online-instances: counterproof: ${case#*|} is caught" "$A_CTRL;$A_PM;$A_CORE" 600 1 \
    "~build_suites" ssf2t_local_handover_defect_tests suite_run ssf2t_local_handover_defect_tests "--defect=${case%%|*}"
done
step instance_port "online-instances: two instances take their own ports, a spare one when both are held, and report the one they hold" \
  "$INTEGRATION_AREAS" 600 1 "~build_suites" ssf2t_instance_port_tests suite_run ssf2t_instance_port_tests
for case in "spare_port_off|an instance left without a port while both usual ones are held" \
  "normal_takes_spare|normal play that leaves its two ports" \
  "wrong_port_told|a reported port that is not the held one" \
  "port_kept|a closed game that keeps its UDP port"; do
  step "instance_port_defect_--defect=${case%%|*}" "online-instances: counterproof: ${case#*|} is caught" "$INTEGRATION_AREAS" 600 1 \
    "~build_suites" ssf2t_instance_port_defect_tests suite_run ssf2t_instance_port_defect_tests "--defect=${case%%|*}"
done
for case in "|invites that cross, come late, twice or too late, a service that stops, and a second lobby at once" \
  "crossed_invites_lost|counterproof: two friends who accept each other at once and never play are caught" \
  "reserved_match_left|counterproof: the match of two crossed invites, left at once, is caught" \
  "match_opens_twice|counterproof: a match that opens twice is caught" \
  "invite_lost_on_reconnect|counterproof: a good invite lost with the connection is caught" \
  "declined_invite_returns|counterproof: a declined invite that returns is caught" \
  "join_lost_with_connection|counterproof: an accepted invite lost with the connection is caught" \
  "old_lobby_answers|counterproof: a lobby the player left that answers for the next one is caught" \
  "busy_is_final|counterproof: a player who stays busy after leaving a lobby is caught" \
  "seat_never_left|counterproof: a match left while the service was away, and never given up, is caught" \
  "accepted_invite_expires|counterproof: an accepted invite that expires is caught" \
  "expired_invite_accepted|counterproof: an expired invite that is accepted is caught" \
  "old_answer_ends_new_invite|counterproof: an old answer that ends a new invite is caught" \
  "old_event_ends_new_match|counterproof: an old event that ends a new match is caught" \
  "connection_outlives_player|counterproof: a connection that outlives its player is caught" \
  "match_not_recovered|counterproof: a match that is not found again after a reconnection is caught" \
  "run_not_named|counterproof: an Online Match lost with the connection of its host is caught" \
  "closed_room_returns|counterproof: a closed Online Match that returns is caught" \
  "end_not_told|counterproof: an invite that ends without a word is caught" \
  "old_end_told|counterproof: the end of an old invite told in a new Online Match is caught"; do
  defect="${case%%|*}"
  suite=friend_invite
  service=current
  [[ " invite_lost_on_reconnect busy_is_final accepted_invite_expires " != *" $defect "* ]] || service=0.4.0
  [ -z "$defect" ] || suite=friend_invite_defect
  step "$suite${defect:+_--defect=$defect}" "SSF2-9VLGXF: ${case#*|}" "$INTEGRATION_AREAS" 600 1 "~build_suites" \
    "ssf2t_${suite}_tests" with_match_lobby "$service" "ssf2t_${suite}_tests" ${defect:+"--defect=$defect"}
done
step friend_invite_0_4_0 "SSF2-9VLGXF: the same friends against the public service of 0.4.0" "$INTEGRATION_AREAS" 600 1 "~build_suites" \
  ssf2t_friend_invite_tests with_match_lobby 0.4.0 ssf2t_friend_invite_tests
for image in base013 tu023; do
  build_area="$A_B13"
  [ "$image" = base013 ] || build_area="$A_TU"
  for case in "direct|whole matches over UDP: rounds, a knockout, two rematches, back to the lobby, the other player hosts" \
    "delays|the same fight on both sides 1, 4 and 8 frames apart, a guessed knockout taken back" \
    "rough|jitter, lost and repeated datagrams, a connection that stops and returns, and one that does not" \
    "transports|the PC of the report, double and carrier-grade NAT, no answer, no UDP, the relay" \
    "stability|matches one after another, the service stops, a game is killed, games closed at any moment" \
    "natural|a fight nobody interferes with, from full health to a knockout" \
    "evening|rematches, an invite declined, one cancelled, a game that dies, and nothing left of any of them" \
    "record|results guessed eight frames ahead and taken back, and one record of every match" \
    "resources|memory, threads, handles and the rows of the service after many matches"; do
    step "fight_match_${image}_${case%%|*}" "SSF2-9VLGXF: two recompiled games: ${case#*|} ($image)" \
      "$build_area;$A_PM;$A_RELAY;$A_RB;$A_MULTI" 900 0 "~build_suites" ssf2t_fight_player \
      fight_match ssf2t_fight_player --image "$image" --scenario "${case%%|*}"
  done
done
for case in "one_never_starts|a fight that starts for one player alone" \
  "transport_differs|a relay only one of the two games uses" \
  "relay_ignored|a match without a connection that ignores the relay" \
  "input_lost|an input that never reaches the other game" \
  "input_applied_twice|an input that counts twice" \
  "wrong_state_restored|a rollback to the wrong state" \
  "last_fight_kept|a rematch that starts with the state of the last fight" \
  "last_fight_played_again|inputs of the last fight played in the rematch" \
  "report_differs|a winner the service hears wrong" \
  "session_outlives_match|a session that goes on after its match" \
  "natural_fight_helped|a fighter who gets health back" \
  "predicted_result_kept|a guessed result kept in the record after the rollback" \
  "rollback_buffers_pile_up|saved frames kept after their fight"; do
  for image in base013 tu023; do
    build_area="$A_B13"
    [ "$image" = base013 ] || build_area="$A_TU"
    step "fight_match_${image}_${case%%|*}" "SSF2-9VLGXF: counterproof: ${case#*|} is caught ($image)" "$build_area;$A_PM;$A_RELAY;$A_RB" 900 0 \
      "~build_suites" ssf2t_fight_player_defect fight_match ssf2t_fight_player_defect --image "$image" --defect "${case%%|*}"
  done
done
for image in base013 tu023; do
  build_area="$A_B13"
  [ "$image" = base013 ] || build_area="$A_TU"
  for case in "|pre-release-stability: Evil Ryu and Violent Ken in the same state whatever a player did before (histories, heaps, sides, styles, frames taken back)" \
    "work|pre-release-performance: what Evil Ryu and Violent Ken cost a frame, and no memory kept" \
    "addresses_from_heap|pre-release-stability counterproof: copies wherever the heap has room are caught" \
    "taken_memory_overwritten|pre-release-stability counterproof: copies over memory in use are caught" \
    "draws_follow_seed|pre-release-stability counterproof: random draws that follow the seed of the select are caught" \
    "trail_in_the_fight|pre-release-stability counterproof: a fight that depends on the trail behind a fighter is caught" \
    "copy_too_long|pre-release-stability counterproof: a write past the copies is caught" \
    "rollback_forgets_moves|pre-release-stability counterproof: a rollback without the extra fighters' moves is caught" \
    "memory_grows|pre-release-performance counterproof: memory kept after every fight is caught"; do
    mode="${case%%|*}"
    alone=0 target=ssf2t_secret_determinism_defect_tests option="--defect=$mode"
    case "$mode" in
      "") target=ssf2t_secret_determinism_tests option="" ;;
      work) target=ssf2t_secret_determinism_tests option=--work alone=1 ;;
    esac
    step "secret_determinism_$image${mode:+_$mode}" "${case#*|} ($image)" "$build_area;$A_RB;$A_HOOK" 1800 "$alone" \
      "~build_suites" "$target" suite_run "$target" "$image" ${option:+"$option"}
  done
  for case in "|pre-release-stability: the record of a match with Evil Ryu and Violent Ken, offline and in a session" \
    "counted_without_the_game|pre-release-stability counterproof: a match counted that the game does not count is caught" \
    "session_row_left|pre-release-stability counterproof: a win of an extra fighter left on his carrier's row is caught" \
    "winner_swapped|pre-release-stability counterproof: a win recorded for the loser is caught" \
    "counted_twice|pre-release-stability counterproof: a match counted twice is caught"; do
    defect="${case%%|*}"
    target=ssf2t_match_record_tests
    [ -z "$defect" ] || target=ssf2t_match_record_defect_tests
    step "match_record_$image${defect:+_$defect}" "${case#*|} ($image)" "$build_area;$A_HOOK" 300 0 \
      "~build_suites" "$target" suite_run "$target" "$image" ${defect:+"--defect=$defect"}
  done
  for case in "|pre-release-stability: the buffer of a replaced text table goes back to the game, once" \
    "original_left|pre-release-stability counterproof: a replaced text buffer that is kept is caught" \
    "unchanged_given_back|pre-release-stability counterproof: a text buffer given back while the game reads it is caught" \
    "copy_given_back|pre-release-stability counterproof: the wrong text buffer given back is caught"; do
    defect="${case%%|*}"
    target=ssf2t_text_buffer_tests
    [ -z "$defect" ] || target=ssf2t_text_buffer_defect_tests
    step "text_buffer_$image${defect:+_$defect}" "${case#*|} ($image)" "$build_area;$A_HOOK" 300 0 \
      "~build_suites" "$target" suite_run "$target" "$image" ${defect:+"--defect=$defect"}
  done
  RESULTS_TITLE='from the lobby through the fight and its rollbacks to the Results, the rematch and the next match'
  RESULTS_DEFECTS=results_guess_counted,results_for_the_loser,results_lobby_blocked,results_rematch_keeps_winner,results_session_outlives_match
  for case in "|ssf2t_results_match_player|--scenario|results|release-050-parity: two recompiled games: $RESULTS_TITLE" \
    "_defects|ssf2t_results_match_player_defect|--defect|$RESULTS_DEFECTS|release-050-parity counterproof: a guessed result, the wrong winner, a blocked lobby, an old winner and a session left behind are caught" \
    "_original_moves|ssf2t_fight_player_defect|--defect|original_moves,original_moves_violent|release-050-parity counterproof: an extra fighter who plays the moves of the original is caught"; do
    IFS='|' read -r suffix target kind what title <<< "$case"
    needs="~build_suites${suffix:+,results_match_$image}"
    step "results_match_$image$suffix" "$title ($image)" "$build_area;$A_PM;$A_RB;$A_MULTI" 900 0 "$needs" "$target" \
      fight_match "$target" --image "$image" "$kind" "$what"
  done
  step "pre_release_fault_$image" "pre-release-stability: two recompiled games: a fight that breaks ends the match, and the next one plays ($image)" \
    "$build_area;$A_PM;$A_RB" 900 0 "~build_suites" ssf2t_fight_player fight_match ssf2t_fight_player --image "$image" --scenario fault
  step "pre_release_fault_${image}_defect" "pre-release-stability counterproof: a match kept after its fight broke is caught ($image)" \
    "$build_area;$A_PM;$A_RB" 900 0 "~build_suites" ssf2t_fight_player_defect \
    fight_match ssf2t_fight_player_defect --image "$image" --defect fault_keeps_match
  for case in "secrets|--scenario|pre-release-stability: two recompiled games: Evil Ryu, Violent Ken and Akuma in whole matches after different histories" \
    "endings|--scenario|pre-release-stability: two recompiled games: a win on time, a draw, a double knockout, a super, and the match after them" \
    "one_sided|--scenario|pre-release-stability: two recompiled games: extra fighters only one player turned on or has" \
    "refused|--scenario|pre-release-stability: two recompiled games: a fight that cannot start ends for both, and the next match plays" \
    "refusal_holds|--defect|pre-release-stability counterproof: players held by a refused fight are caught" \
    "different_start_accepted|--defect|pre-release-stability counterproof: a fight from two different starts is caught" \
    "time_over_reported_wrong|--defect|pre-release-stability counterproof: a wrong winner after rounds that end on time is caught" \
    "result_reported_twice|--defect|pre-release-stability counterproof: a result the service hears twice is caught" \
    "tables_differ|--defect|pre-release-stability counterproof: move tables at another address in one of the games are caught" \
    "identity_lost|--defect|pre-release-stability counterproof: Evil Ryu reported as Ryu is caught"; do
    IFS='|' read -r what kind title <<< "$case"
    target=ssf2t_fight_player
    [ "$kind" = --scenario ] || target=ssf2t_fight_player_defect
    step "pre_release_match_${image}_$what" "$title ($image)" "$build_area;$A_PM;$A_RB" 900 0 "~build_suites" "$target" \
      fight_match "$target" --image "$image" "$kind" "$what"
  done
done
for image in base013 tu023; do
  build_area="$A_B13"
  [ "$image" = base013 ] || build_area="$A_TU"
  step "ssf2_9vlgxf_$image" "SSF2-9VLGXF: the game's own lobbies after a failed match and a cancelled join ($image)" \
    "$build_area;$A_PM;$A_NET;$A_RELAY" 600 1 "~build_suites" ssf2t_online_access_tests \
    with_lobby ssf2t_online_access_tests "$image" --report=SSF2-9VLGXF
  for case in "|licenses, menus, sign-in, matches and invites on the recompiled game" \
    "license-from-settings-file|the lost license of 0.4.0 is caught" "trial-always-full|an unlocked trial is caught"; do
    defect="${case%%|*}"
    step "online_access_$image${defect:+_$defect}" "issues 19 and 26: ${case#*|} ($image)" \
      "$build_area;$A_PM;$A_NET;$A_RELAY;$A_SET" 600 1 "~build_suites" ssf2t_online_access_tests \
      with_lobby ssf2t_online_access_tests "$image" ${defect:+"--defect=$defect"}
  done
  for case in "|purchase screen, refusals and invites never trap the player" \
    "license-from-settings-file|the lost license of 0.4.0 is caught"; do
    defect="${case%%|*}"
    step "ssf2_28576y_$image${defect:+_$defect}" "SSF2-28576Y: ${case#*|} ($image)" \
      "$build_area;$A_PM;$A_NET;$A_RELAY;$A_SET" 600 1 "~build_suites" ssf2t_online_access_tests \
      with_lobby ssf2t_online_access_tests "$image" --report=SSF2-28576Y ${defect:+"--defect=$defect"}
  done
  for case in "menus|the game's own menus with every button, device, refusal and invite, 600 frames after each dialog" \
    "purchase-popup-returns|a purchase popup that returns is caught" \
    "popup-returns-later|a popup that returns many frames later is caught" \
    "back-ignored|a purchase screen that ignores B is caught" \
    "error-not-handled|an error popup left pending is caught" \
    "legitimate-error-suppressed|one of the game's own errors kept from the player is caught" \
    "held-button-reopens|a held button that opens the dialog again is caught" \
    "refusal-outlives-reconnection|a refusal left over after the service is back is caught" \
    "cancel-blocks-retry|a cancelled attempt that blocks the next one is caught" \
    "refused-invite-stays|a refused invite that stays pending is caught" \
    "new-invite-dropped|a new invite lost with the refused one is caught"; do
    defect="${case%%|*}"
    step "ssf2_28576y_${image}_$defect" "SSF2-28576Y: ${case#*|} ($image)" "$build_area;$A_PM;$A_HOOK" 600 0 \
      "~build_suites" ssf2t_menu_engine_tests suite_run ssf2t_menu_engine_tests "$image" $([ "$defect" = menus ] || echo "--defect=$defect")
  done
  for case in "purchase-flows-left|purchase flows left in the running menus are caught" \
    "exit-still-sells|an Exit Game that opens the purchase screen is caught" \
    "marketplace-after-sign-in|a Marketplace call after a good sign-in is caught" \
    "online-error-sells|an online error shown as a purchase is caught"; do
    defect="${case%%|*}"
    step "ssf2_3hbc4r_${image}_$defect" "SSF2-3HBC4R: ${case#*|} ($image)" "$build_area;$A_PM;$A_HOOK" 600 0 \
      "~build_suites" ssf2t_menu_engine_tests suite_run ssf2t_menu_engine_tests "$image" "--defect=$defect"
  done
  for case in "menus|Y on the way online, the screen that lists what the full game adds, ten visits with each license" \
    "news-popup-returns|a purchase popup after Y on that screen is caught" \
    "news-returns|a Local Match that opens that screen again is caught" \
    "online-stays-closed|an Online Match that stays closed after the service is back is caught"; do
    defect="${case%%|*}"
    option="--defect=$defect"
    [ "$defect" != menus ] || option="--report=SSF2-EU6TA6"
    step "ssf2_eu6ta6_${image}_$defect" "SSF2-EU6TA6: ${case#*|} ($image)" "$build_area;$A_PM;$A_HOOK" 600 0 \
      "~build_suites" ssf2t_menu_engine_tests suite_run ssf2t_menu_engine_tests "$image" "$option"
  done
  for case in "menus|why each visit to Online Match ended, ten visits, a lost sign-in, the offer after an allowed sign-in" \
    "offer-after-sign-in|an offer after an allowed sign-in is caught" \
    "accepted-stays-closed|an allowed sign-in that never opens Online Match is caught" \
    "live-ignored|an online service the menus ignore is caught" \
    "returns-by-itself|an Online Match that closes by itself is caught" \
    "return-reason-lost|a return without its reason in the log is caught"; do
    defect="${case%%|*}"
    option="--defect=$defect"
    [ "$defect" != menus ] || option="--report=SSF2-7365LS"
    step "ssf2_7365ls_${image}_$defect" "SSF2-7365LS: ${case#*|} ($image)" "$build_area;$A_PM;$A_HOOK" 600 0 \
      "~build_suites" ssf2t_menu_engine_tests suite_run ssf2t_menu_engine_tests "$image" "$option"
  done
  for case in "menus|two players through the lobby, the match, the Results, the lobby and the next match" \
    "results-ignored|a result the game does not count is caught" \
    "result-twice|a result counted twice is caught" \
    "wrong-winner|a result with the wrong winner is caught" \
    "secret-lost|an extra fighter counted as his carrier is caught" \
    "lobby-not-restored|Results that never lead back to the lobby are caught" \
    "session-kept|a session left behind after leaving is caught" \
    "rematch-keeps-state|a rematch that starts with the old winner is caught" \
    "next-match-blocked|a next match that cannot start is caught"; do
    defect="${case%%|*}"
    option="--defect=$defect"
    [ "$defect" != menus ] || option="--report=results"
    step "results_lobby_${image}_$defect" "release-050-parity: ${case#*|} ($image)" "$build_area;$A_PM;$A_HOOK" 600 0 \
      "~build_suites" ssf2t_menu_engine_tests suite_run ssf2t_menu_engine_tests "$image" "$option"
  done
  for case in "matches|matches the game fights in its own menus, up to the Results, the lobby and the next match" \
    "results-ignored|a fought match the game does not count is caught" \
    "wrong-winner|a fought match with the wrong winner is caught" \
    "winner-stays|a winner screen that never ends is caught" \
    "fade-kept|a rollback at the end of a match that leaves the fade behind is caught"; do
    defect="${case%%|*}"
    option="--defect=fought-$defect"
    needs="~build_suites,results_fight_${image}_matches"
    [ "$defect" != matches ] || { option="--report=fought"; needs="~build_suites"; }
    step "results_fight_${image}_$defect" "release-050-parity: ${case#*|} ($image)" "$build_area;$A_PM;$A_HOOK" 600 0 \
      "$needs" ssf2t_results_fight_tests suite_run ssf2t_results_fight_tests "$image" "$option"
  done
  for case in "no-memory-sells|a menu file left as shipped when the guest has no memory is caught" \
    "unsafe-menu-runs|a game that runs on after an unsafe menu file is caught"; do
    defect="${case%%|*}"
    step "ssf2_3hbc4r_${image}_$defect" "SSF2-3HBC4R: ${case#*|} ($image)" "$build_area;$A_PM;$A_HOOK" 600 1 \
      "~build_suites" ssf2t_unsafe_menus_defect_tests suite_run ssf2t_unsafe_menus_defect_tests "$image" "--defect=${defect//-/_}"
  done
  step "ssf2_3hbc4r_${image}_license-lost" "SSF2-3HBC4R: a license lost while the game runs is caught ($image)" \
    "$build_area;$A_PM;$A_NET;$A_RELAY;$A_SET" 600 1 "~build_suites" ssf2t_online_access_tests \
    with_lobby ssf2t_online_access_tests "$image" --report=SSF2-28576Y --defect=license-lost
  for case in "|the game's sounds, heard (levels, sides, first plays, selection, music, stability)" \
    "original|the game's own first-play defect is caught" "volume-before-voice|a volume set before the voice exists is caught" \
    "selection-fades|selection sounds that lose volume round after round are caught" \
    "stage-frees-fighter|a stage that frees a loaded fighter's sounds is caught"; do
    defect="${case%%|*}"
    [ "$image/$defect" != tu023/stage-frees-fighter ] || continue
    step "sound_voices_$image${defect:+_$defect}" "issue 22: ${case#*|} ($image)" "$build_area;$A_HOOK;$A_CORE" 600 1 \
      "~build_suites" ssf2t_sound_voices_tests suite_run ssf2t_sound_voices_tests "$image" ${defect:+"--defect=$defect"}
  done
  for case in "|the sounds of both fighters on both sides of the screen, heard (fights, crossings, every fighter, stability)" \
    "surround|a 5.1 output has the fighters on its front left and right" \
    "real|the game's own recordings from both sides" \
    "guile|the Sonic Boom of both players from both sides" \
    "left-dropped|a left side that is dropped is caught" \
    "right-dropped|a right side that is dropped is caught" \
    "sides-swapped|sides that are swapped are caught" \
    "pan-inverted|a pan that is inverted is caught" \
    "silent-on-left|a fighter who is silent on the left is caught" \
    "silent-on-right|a fighter who is silent on the right is caught" \
    "pan-from-player|a pan that follows the player and not the place is caught" \
    "old-pan-after-crossing|the old side after a crossing is caught" \
    "first-play-gain|a first play without its own sides is caught" \
    "recreated-voice-without-pan|a voice made again without its sides is caught" \
    "residual-gain|the sides of another sound left on a voice are caught" \
    "fades-from-side-to-side|a sound that fades from side to side is caught" \
    "output-left-dropped|an output without the left is caught" \
    "output-right-dropped|an output without the right is caught" \
    "wrong-matrix|an output with a wrong channel matrix is caught" \
    "not-in-output|sounds that never reach the output are caught" \
    "silent-after-recovery|silence after the device returns is caught"; do
    what="${case%%|*}"
    case "$what" in '' | surround | real | guile) option="$what" ;; *) option="--defect=$what" ;; esac
    step "ssf2_8dau7j_$image${what:+_$what}" "SSF2-8DAU7J: ${case#*|} ($image)" "$build_area;$A_HOOK;$A_CORE" 600 1 \
      "~build_suites" ssf2t_character_pan_tests suite_run ssf2t_character_pan_tests "$image" ${option:+"$option"}
  done
  for case in "|the end of a pass of the game's mixer, with a thread paused at every point" \
    "original-barrier|the game's own barrier, which never ends once a thread was paused, is caught" \
    "leaves-early|a thread that does not wait for the other is caught" \
    "stop-ignored|a thread that cannot be stopped while it waits is caught" \
    "pass-not-counted|a pass that is not counted is caught" \
    "counted-per-meeting|every meeting of the threads counted as a pass is caught"; do
    defect="${case%%|*}"
    step "audio_pass_$image${defect:+_$defect}" "SSF2-CJUTR7: ${case#*|} ($image)" "$build_area;$A_HOOK;$A_CORE" 600 1 \
      "~build_suites" ssf2t_audio_pass_tests suite_run ssf2t_audio_pass_tests "$image" ${defect:+"--defect=$defect"}
  done
  for case in "|Character Select with its music and sounds, heard (moves, confirms, every fighter, modes, loading, output, fight, rematch)" \
    "stress|forty selects entered and left with hundreds of moves" \
    "two-processors|two busy processors, and music that goes on" \
    "leave|the game closes its sound while the output plays" \
    "mixer-stands-still|a mixer that stands still while the game goes on is caught" \
    "wrong-voice|the sound of another action is caught" \
    "voice-lost|a sound that never starts is caught" \
    "played-twice|a sound asked for twice is caught" \
    "sides-swapped|a sound on the side of the other player is caught" \
    "music-restarts|music that starts again with a move is caught" \
    "music-stays|music left behind by the select is caught" \
    "repeated-period|a period of sound played twice is caught" \
    "silence|silence while the engine works is caught" \
    "lost-period|a period of sound that never reaches the output is caught" \
    "passes-per-meeting|a mixer count that does not match the periods played is caught" \
    "cell-changed-at-confirm|a fighter other than the one under the cursor is caught" \
    "drains-unheard|an output that takes periods it does not play is caught"; do
    what="${case%%|*}"
    case "$what" in '' | stress | two-processors | leave) option="$what" ;; *) option="--defect=$what" ;; esac
    step "ssf2_cjutr7_$image${what:+_$what}" "SSF2-CJUTR7: ${case#*|} ($image)" "$build_area;$A_HOOK;$A_CORE" 600 1 \
      "~build_suites" ssf2t_select_audio_tests suite_run ssf2t_select_audio_tests "$image" ${option:+"$option"}
  done
  for case in "pad1|player 1 with controller 1, from XInput to the fighter" \
    "pad2|player 2 with controller 2, from XInput to the fighter" \
    "keyboard|player 2 with the keyboard, from XInput to the fighter" \
    "normal|normal play reads its pads as ReXGlue gives them" \
    "other_index|counterproof: a read of another player's pad is caught" \
    "buttons_changed|counterproof: a changed pad state is caught" \
    "return_changed|counterproof: a changed answer of XInput is caught" \
    "writes_past_state|counterproof: a write past the pad state is caught"; do
    what="${case%%|*}"
    case "$what" in pad1 | pad2 | keyboard | normal) options=("$what") ;; *) options=(pad1 "--defect=$what") ;; esac
    step "local_play_${image}_$what" "online-instances: ${case#*|} ($image)" "$build_area;$A_CTRL;$A_PM" 600 1 \
      "~build_suites" ssf2t_local_play_tests suite_run ssf2t_local_play_tests "$image" "${options[@]}"
  done
  for case in "|a silent game fights on as the heard one, and its mixer and output go on" \
    "muted-stops-simulation|counterproof: a silent game that stands still is caught" \
    "muted-stops-mixer|counterproof: a silent game whose mixer stops is caught" \
    "muted-output-leaks|counterproof: a silent game that is heard is caught"; do
    defect="${case%%|*}"
    option="${defect:+--defect=$defect}"
    step "local_sound_$image${defect:+_$defect}" "online-instances: ${case#*|} ($image)" "$build_area;$A_HOOK;$A_CORE" 600 1 \
      "~build_suites" ssf2t_character_pan_tests suite_run ssf2t_character_pan_tests "$image" "${option:-muted}"
  done
  for case in "|pads, fights and the hand-over of a frame on the recompiled game (press to fighter, moves, startup, guards, swap)" \
    "late-one-frame|a pad read one frame late is caught" \
    "late-two-frames|a pad read two frames late is caught" \
    "previous-state|a read that returns the state before is caught" \
    "poll-after-use|a read behind the step that uses it is caught" \
    "time-lag|the game's own time lag left on is caught" \
    "lost-press|a press of one frame that is lost is caught" \
    "late-release|a release that arrives late is caught" \
    "player-two-late|a delay of player 2 alone is caught" \
    "stale-after-stall|an old state after a slow frame is caught" \
    "motion-lost|a motion that loses a direction is caught" \
    "startup-changed|a move with another startup is caught" \
    "picture-held|a finished picture held for one more vblank is caught" \
    "waits-twice|a second wait for the vblank is caught" \
    "no-wait|a game that no longer waits for the vblank is caught"; do
    defect="${case%%|*}"
    step "ssf2_pnzsuh_$image${defect:+_$defect}" "SSF2-PNZSUH: ${case#*|} ($image)" "$build_area;$A_HOOK;$A_CORE" 600 0 \
      "~build_suites" ssf2t_input_latency_tests suite_run ssf2t_input_latency_tests "$image" ${defect:+"--defect=$defect"}
  done
  for case in "|the sixteen stages at every camera position, ten resolutions, supers, and a real fight with rollbacks" \
    "ground_ends_early|the ground of 0.4.0, which ends inside the picture, is caught" \
    "ground_one_column_short|a ground one column short is caught" \
    "ground_stretched|a stretched ground is caught" \
    "ground_repeats|a ground that repeats its last column is caught" \
    "ground_bends|a ground that bends at its old end is caught" \
    "stage_ends_uncovered|a stage that ends before the last column is caught" \
    "far_layer_ends|a sky that ends inside the picture is caught" \
    "high_sky_ends|a sky that ends inside the picture while both fighters are in the air is caught" \
    "far_layer_drifts|a sky too far from its place is caught" \
    "layers_dropped|a layer dropped while it is still visible is caught" \
    "layer_misplaced|a layer in the wrong place is caught" \
    "window_stretched|a stretched picture is caught" \
    "wrong_way|a window that slides the wrong way is caught" \
    "option_ignored|Original that fills as well is caught" \
    "everywhere|a window that slides outside the scene is caught" \
    "camera_moved|a changed camera of the game is caught" \
    "wish_logged|a state that repeats the setting is caught" \
    "stage_not_logged|a state with the wrong stage is caught" \
    "far_wall_late|a wall that arrives late between two old samples of the camera is caught" \
    "far_layer_jumps|a sky that jumps is caught" \
    "far_layer_bends|a sky that changes its speed at once is caught" \
    "clamp_jumps|a window that snaps to the camera limit is caught" \
    "ground_misaligned|a ground whose added part is misaligned is caught" \
    "super_framed|side bars that come back during a super alone are caught" \
    "super_unslid|a window that changes during a super alone is caught" \
    "hole_moved|a hole that moved with the same number of pixels is caught" \
    "hole_compensated|a new hole made up for elsewhere is caught" \
    "line_across|a horizontal line of one pixel is caught" \
    "line_down|a vertical line of one pixel is caught" \
    "between_positions|a hole at a single camera position is caught" \
    "lower_layer_gone|a missing lower layer is caught" \
    "interior_changed|a changed colour inside the original framing is caught" \
    "fractional_scale|a column missing at fractional scales alone is caught" \
    "transparency_opens|transparency taken for a hole is caught" \
    "black_art_opens|black art taken for a hole is caught" \
    "rollback_incomplete|a position a rollback does not take back is caught"; do
    defect="${case%%|*}"
    suite="ssf2t_arena_coverage${defect:+_defect}_tests"
    step "ssf2_amzhp5_$image${defect:+_$defect}" "SSF2-AMZHP5: ${case#*|} ($image)" "$build_area;$A_HOOK;$A_DISP" 600 0 \
      "~build_suites" "$suite" suite_run "$suite" "$image" ${defect:+"--defect=$defect"}
  done
  if [ "$image" = tu023 ]; then
    step ssf2_amzhp5_tu023_update_left_out "SSF2-AMZHP5: a fix that leaves out the Title Update is caught (tu023)" "$build_area;$A_HOOK;$A_DISP" 600 0 \
      "~build_suites" ssf2t_arena_coverage_defect_tests suite_run ssf2t_arena_coverage_defect_tests tu023 --defect=update_left_out
  fi
  for case in "|the saves of the game on the real runtime: written, reopened after a restart, read by the other game version" \
    "root-read-late|a save root that is read too late is caught" \
    "other-title|a save in the folder of another title is caught" \
    "keyboard-read-late|a keyboard text that is read too late is caught"; do
    defect="${case%%|*}"
    step "save_content_$image${defect:+_$defect}" "rexglue-0161: ${case#*|} ($image)" "$build_area;$A_HOOK;$A_CORE" 600 0 \
      "~build_suites" ssf2t_save_content_tests suite_run ssf2t_save_content_tests "$image" ${defect:+"--defect=$defect"}
  done
  for case in "|the generated code on the recompiled game (arithmetic bit by bit, kept registers, flush mode, a fight replayed)" \
    "register-corrupted|a call that does not keep a register is caught" \
    "one-bit-off|a floating point result one bit off is caught" \
    "flush-mode-leaks|a flush mode that stays on in the host is caught" \
    "store-rounds|a store that rounds instead of cutting is caught" \
    "diverges-on-replay|a replay that ends in another state is caught"; do
    defect="${case%%|*}"
    step "guest_arithmetic_$image${defect:+_$defect}" "ReXGlue codegen: ${case#*|} ($image)" "$build_area;$A_HOOK;$A_CORE" 600 0 \
      "~build_suites" ssf2t_guest_arithmetic_tests suite_run ssf2t_guest_arithmetic_tests "$image" ${defect:+"--defect=$defect"}
  done
  for case in "|the Character Select on the recompiled game (whole Arcade screen, drawing, cursors, moves, confirming, texts, online)" \
    "quads-stay|a grid that does not open is caught" \
    "p2-stays|a grid that opens on the side of player 1 alone is caught" \
    "panels-last|side panels over the portraits is caught" \
    "akuma-above-grid|a second Akuma above the grid is caught" \
    "extras-beside|Evil Ryu and Violent Ken beside the grid is caught" \
    "both-grids|the old grid drawn with the new one is caught" \
    "sprites-stay|Arcade texts left in their old places is caught" \
    "title-stays|Arcade's title over the third row is caught" \
    "time-up-ryu|Classic Akuma locking as Ryu when the time ends is caught" \
    "arcade-left-out|Arcade left out of the grid is caught" \
    "arcade-rejected|the rejected Arcade screen is caught" \
    "cursor-stays|cursors left in their old places is caught" \
    "guest-moves|a pad that moves on the old grid is caught" \
    "old-side-route|the old way to Evil Ryu, past Sagat is caught" \
    "labels-stay|names and labels left behind their portraits is caught" \
    "wrong-fighter|Violent Ken locking as another fighter is caught" \
    "aspect-in-state|a picture shape that reaches the state two peers compare is caught"; do
    defect="${case%%|*}"
    step "select_screen_$image${defect:+_$defect}" "issue 23: ${case#*|} ($image)" "$build_area;$A_HOOK;$A_RB" 600 0 \
      "~build_suites" ssf2t_select_screen_tests suite_run ssf2t_select_screen_tests "$image" ${defect:+"--defect=$defect"}
  done
  for case in "|CPU opponents in Local Match, fought at every level on the recompiled game (levels, six kinds of player, damage, Evil Ryu and Violent Ken, rematch, Arcade, other modes)" \
    "ignored|a CPU level that never reaches the AI is caught" \
    "overwritten|a CPU level overwritten after the fight starts is caught" \
    "same-levels|eight equal CPU levels are caught" \
    "first-is-last|level 1 that plays like level 8 is caught" \
    "inverted|levels that go down are caught" \
    "inactive|a CPU that does not play is caught" \
    "nonstop|a CPU that attacks without a pause is caught" \
    "human-gets-level|a level given to a human is caught" \
    "arcade-leak|a level that leaks into Arcade is caught" \
    "online-leak|a level that leaks into the other modes is caught" \
    "lost-on-rematch|a level lost in the rematch is caught" \
    "stale-level|a level left over from an earlier match is caught" \
    "long-waits|a CPU that stands idle for too long is caught" \
    "waits-twice|a wait multiplier applied twice is caught" \
    "upper-remix|levels 5 to 8 of Remix that change are caught" \
    "upper-classic|levels 5 to 8 of Classic that change are caught" \
    "akuma-ignores|a CPU Akuma that ignores the level is caught" \
    "lost-identity|Evil Ryu and Violent Ken fighting as Ryu and Ken are caught" \
    "carrier-boxes|Evil Ryu and Violent Ken with Ryu's and Ken's boxes are caught" \
    "damage-follows-level|damage that changes with the AI level is caught" \
    "blow-damage|a CPU blow that takes more is caught" \
    "blow-defence|a CPU that loses less to a blow is caught" \
    "previous-first-level|level 1 left at its previous difficulty is caught" \
    "every-wait-later|a level 1 that waits longer for everything is caught" \
    "every-level-later|the late reaction on levels above 1 is caught" \
    "delay-leak|the late reaction outside Local Match is caught" \
    "left-difficulty|the difficulty of a CPU match left for the next mode is caught" \
    "demonstration-leak|a level that leaks into the demonstration is caught" \
    "no-effect-library|a super finish without the game's effect library is caught" \
    "wrong-akuma-table|a CPU Akuma who plays a table the game does not give him is caught"; do
    defect="${case%%|*}"
    step "versus_cpu_ai_$image${defect:+_$defect}" "issue 17: ${case#*|} ($image)" "$build_area;$A_HOOK" 600 0 \
      "~build_suites" ssf2t_versus_cpu_ai_tests suite_run ssf2t_versus_cpu_ai_tests "$image" ${defect:+"--defect=$defect"}
  done
  if [ "$CPU_MATRIX" = 1 ] || [[ $ONLY == *versus_cpu_matrix* ]]; then
    for style in remix classic; do
      step "versus_cpu_matrix_${image}_$style" "issue 17: every fighter, level and kind of player, $style ($image)" "$build_area" 3600 0 \
        "~build_suites" ssf2t_versus_cpu_ai_tests suite_run ssf2t_versus_cpu_ai_tests "$image" "--matrix=$style"
    done
  fi
  for case in "|Akuma's four fixes in fights on the recompiled game, Off against On (air fireball, Raging Demon, red fireball, Dragon Punch, damage, safe jumps, CPU, modes, rounds, Classic, online, other fighters)" \
    "original-box|the original air fireball box is caught" \
    "short-front|a cut at the front of the air fireball is caught" \
    "tall-box|a taller air fireball box is caught" \
    "mirrored-box|an air fireball box on the wrong side is caught" \
    "classic-leak|the corrected box in Classic is caught" \
    "online-leak|the fixes in an online match are caught" \
    "netplay-leak|the fixes in the developer Netplay Test are caught" \
    "other-fighter|a cut on another fighter's projectile is caught" \
    "active-when-off|fixes that play with the option Off are caught" \
    "demon-locks-jump|a Raging Demon that stops the jump after blockstun is caught" \
    "demon-never-grabs|a Raging Demon that never grabs is caught" \
    "red-invulnerable|a red fireball invulnerable on its first frame is caught" \
    "red-unthrowable|a red fireball nobody can throw is caught" \
    "dragon-first-frame|a Dragon Punch active on its first frame is caught" \
    "dragon-late|a Dragon Punch with too much startup is caught" \
    "dragon-lost-hit|a Dragon Punch that loses its strong hit is caught" \
    "dragon-strong-twice|a Dragon Punch with more damage than the original is caught" \
    "boss-leak|the fixes on the Arcade's own Akuma are caught" \
    "wrong-akuma-table|an Akuma who plays a table the game does not give him is caught" \
    "damage|a change of damage is caught" \
    "recovery|a change of recovery is caught" \
    "residue|fixes left over after another match are caught"; do
    defect="${case%%|*}"
    step "akuma_combat_$image${defect:+_$defect}" "issue 13: ${case#*|} ($image)" "$build_area;$A_HOOK" 600 0 \
      "~build_suites" ssf2t_akuma_combat_tests suite_run ssf2t_akuma_combat_tests "$image" ${defect:+"--defect=$defect"}
  done
  for case in "|a CPU opponent's colors on the recompiled game (every fighter, option, side and mode, both screens, mirrors, rounds, rematches, rollback, Evil Ryu and Violent Ken)" \
    "ignored|an option that never reaches the game is caught" \
    "alternative|another color in place of the original one is caught" \
    "human-changed|a change of the player's color is caught" \
    "left-ignored|an option that only reaches player 2's side is caught" \
    "two-humans|the option in a match of two players is caught" \
    "online|the option in an online match is caught" \
    "training|a change of the color picked in Training is caught" \
    "demonstration|the option in the demonstration is caught" \
    "every-frame|a color drawn again in every frame is caught" \
    "between-rounds|a color that changes between rounds is caught" \
    "game-random|a color drawn with the game's own generator is caught" \
    "mirror-same|equal colors in a mirror match are caught" \
    "invalid-index|a color the fighter does not have is caught" \
    "evil-ryu-lost|an Evil Ryu who looks like Ryu is caught" \
    "violent-ken-lost|a Violent Ken who looks like Ken is caught" \
    "versus-differs|another color on the VS screen is caught" \
    "previous-kept|the color of the previous fight is caught" \
    "remix-changed|a change of HD Remix Default is caught" \
    "index-only|a color number that never reaches the palettes is caught" \
    "combat-changed|a color that changes the fight is caught" \
    "evil-ryu-classic-lost|an Evil Ryu in Ryu's Classic palette is caught" \
    "violent-ken-classic-lost|a Violent Ken in Ken's Classic palette is caught" \
    "classic-differs|a right HD palette with a wrong Classic one is caught" \
    "overwritten|a palette overwritten after the choice is caught" \
    "blanka-mapping|a Blanka without his green skin is caught" \
    "akuma-mapping|a number that is not one of Akuma's is caught" \
    "frame-not-begun|a drawing outside a frame of the game is caught"; do
    defect="${case%%|*}"
    step "cpu_palette_$image${defect:+_$defect}" "issue 20: ${case#*|} ($image)" "$build_area;$A_HOOK;$A_RB" 600 0 \
      "~build_suites" ssf2t_cpu_palette_tests suite_run ssf2t_cpu_palette_tests "$image" ${defect:+"--defect=$defect"}
  done
  for case in "|whole matches of the recompiled game (every way to end, rounds, draws, modes, option Off, rematches, voices, rollback, cuts held, continue and leaving, online sides, the fight itself)" \
    "first-round|a fade after the first round is caught" \
    "any-ko|a fade after any KO is caught" \
    "draw-goes-on|a fade after a draw that leads to another round is caught" \
    "no-time-over|no fade when the time decides the match is caught" \
    "off-ignored|a fade with the option Off is caught" \
    "stale-voice|a fade that follows a voice created later is caught" \
    "residue|a state that stays after a rematch is caught" \
    "training|a fade in Training is caught" \
    "speculative|a fade from a KO a rollback takes back is caught" \
    "gameplay|a fade that changes the fight is caught" \
    "lost-cut|a cut that is lost when the option is turned off is caught" \
    "pending-result|a fade of the menu music by the result before it is caught" \
    "reused-voice|a fade that goes on in new music with the same voice is caught"; do
    defect="${case%%|*}"
    step "match_end_fade_$image${defect:+_$defect}" "issue 18: ${case#*|} ($image)" "$build_area;$A_HOOK;$A_RB" 600 0 \
      "~build_suites" ssf2t_match_end_fade_tests suite_run ssf2t_match_end_fade_tests "$image" ${defect:+"--defect=$defect"}
  done
  for case in "|the end of a match, heard (curve, duration, silence, other sounds, victory and next music, volumes, frame rates, pause, lost device, real music, slow and stalled updates)" \
    "abrupt-cut|the abrupt cut of the original is caught" \
    "no-fade|a fade that never happens is caught" \
    "master-volume|a fade of the whole output is caught" \
    "effects|a fade of the effects is caught" \
    "announcer|a fade of the announcer is caught" \
    "victory-music|a fade of the victory music is caught" \
    "next-fight|a fade of the next fight's music is caught" \
    "restarts|a fade that starts again every frame is caught" \
    "wrong-duration|a fade of another duration is caught" \
    "never-silent|a fade that stops before silence is caught" \
    "louder|music that gets louder is caught" \
    "user-volume|a change of the player's volume is caught" \
    "gain-not-heard|a gain that never reaches the sound is caught" \
    "discards-time|a fade that lags behind slow updates is caught" \
    "cut-mid-fade|music cut in the middle of the fade is caught"; do
    defect="${case%%|*}"
    step "match_end_fade_audio_$image${defect:+_$defect}" "issue 18: ${case#*|} ($image)" "$build_area;$A_HOOK;$A_CORE" 600 1 \
      "~build_suites" ssf2t_match_end_fade_audio_tests suite_run ssf2t_match_end_fade_audio_tests "$image" ${defect:+"--defect=$defect"}
  done
  for case in "|a fight of the recompiled game and the sound of its end together (win, low health music, time over, draw, option Off)" \
    "abrupt-cut|the abrupt cut of the original is heard" \
    "unheld-cut|the game's cut reaching the music is heard" \
    "voice-left-playing|a voice left playing after the fade is caught"; do
    defect="${case%%|*}"
    step "match_end_fade_live_$image${defect:+_$defect}" "issue 18: ${case#*|} ($image)" "$build_area;$A_HOOK;$A_CORE" 600 1 \
      "~build_suites" ssf2t_match_end_fade_live_tests suite_run ssf2t_match_end_fade_live_tests "$image" ${defect:+"--defect=$defect"}
  done
  if [ "$AKUMA_MATRIX" = 1 ] || [[ $ONLY == *akuma_matrix* ]]; then
    for part in projectile moves; do
      step "akuma_matrix_${image}_$part" "issue 13: Akuma against every fighter, $part ($image)" "$build_area;$A_HOOK" 3600 0 \
        "~build_suites" ssf2t_akuma_combat_tests suite_run ssf2t_akuma_combat_tests "$image" "--matrix=$part"
    done
  fi
done
step online_websocket_tls "WebSocket over TLS: libssl loaded at run time, system certificate configuration honoured, bad certificates refused" "$TLS_AREAS" 600 1 "~build_suites" ssf2t_online_websocket_tls_tests websocket_tls ssf2t_online_websocket_tls_tests
step online_websocket_tls_pipe_signal "release-050-parity counterproof: a lost service that ends the program is caught" "$TLS_AREAS" 600 1 "~build_suites" ssf2t_online_websocket_tls_defect_tests websocket_tls ssf2t_online_websocket_tls_defect_tests --defect=pipe_signal
step online_integration_tls "online integration over wss:// (C++ client, system OpenSSL, local lobby behind TLS)" "$TLS_AREAS;$A_RELAY;$A_PM" 600 1 "~build_suites" ssf2t_online_integration_tests integration_tls
step wire_vectors "wire vectors this Linux build produces" "$A_WIRE" 600 0 "~build_suites" ssf2t_wire_parity_tests wire_vectors
step wire_worker "Worker reads the vectors this Linux build produced" "$A_WIRE;$A_WORKER;$A_RELAY" 900 0 "wire_vectors" "" wire_worker
step wire_peer "Linux reads and reproduces the vectors the Windows build produced" "$A_WIRE;$A_NET;$A_RELAY;$A_CROSS" 600 0 "~build_suites" ssf2t_wire_parity_tests wire_peer
step wire_worker_peer "Worker reads the vectors the Windows build produced" "$A_WIRE;$A_WORKER;$A_RELAY;$A_CROSS" 900 0 "" "" wire_worker_peer
step binaries "Linux binaries: GLIBC versions, RUNPATH, dependencies, local paths" "$A_GLIBC;$A_RPATH;$A_DEPS" 900 0 "~production,~build_suites" "" binaries_check
step package_fixture "fixture AppDir staged by the packaging script's own staging function" "$A_PKG" 900 0 "" "" package_fixture
step appdir_policy "release policy accepts the staged fixture AppDir (layout, licenses, README, desktop file, icons, AppRun, RUNPATH, glibc, no local paths)" "$A_PKG;$A_GLIBC;$A_RPATH" 900 0 "package_fixture" "" appdir_policy
step forbidden_policy "release policy rejects every forbidden kind of content, absolute RUNPATH and local path" "$A_PKG;$A_RPATH" 900 0 "package_fixture" "" forbidden_policy
step appimage_fixture "fixture AppImage: pinned runtime, extract-and-run, original AppImage path, external user_data, FUSE fallback" "$A_PKG;$A_DATA" 1800 1 "package_fixture" "" appimage_fixture
step package_security "release-050-package-security: AppImage read without starting it: runtime, hash, manifest, contents, permissions, secrets, sources of the commit" "$A_PKG;$A_DEPS" 600 0 "package_fixture" "" package_security
while IFS='|' read -r name what; do
  step "package_security_--defect=$name" "release-050-package-security: counterproof: $what is caught" "$A_PKG" 600 0 "package_fixture,package_security" "" package_security "--defect=$name"
done < <(bash "$ROOT/tools/test-package-security.sh" --list-defects)
step package_integrity "release-050-package-integrity: file modes and dates of the copied sources, launcher patches, publication, runtime, download cache, keys, CMake helper order" "$A_PKG" 300 0 "" "" package_integrity
while IFS='|' read -r name what; do
  step "package_integrity_--defect=$name" "release-050-package-integrity: counterproof: $what is caught" "$A_PKG" 300 0 "package_integrity" "" package_integrity "--defect=$name"
done < <(bash "$ROOT/tools/test-package-integrity.sh" --list-defects)

# ---- Selection -------------------------------------------------------------------------------------------------------

matches() {  # id
  local pattern wildcard
  for pattern in "${FILTERS[@]}"; do
    wildcard=0
    [[ "$pattern" != *[*?]* ]] || wildcard=1
    shopt -s nocasematch
    if [ "$wildcard" = 1 ]; then
      [[ "linux/$1" == $pattern || "$1" == $pattern || "${S_WHAT[$1]}" == $pattern ]] && { shopt -u nocasematch; return 0; }
    else
      [[ "$1" == *"$pattern"* || "${S_WHAT[$1]}" == *"$pattern"* ]] && { shopt -u nocasematch; return 0; }
    fi
    shopt -u nocasematch
  done
  return 1
}

# Without the Windows vectors a run of its own has no peer steps; --only still knows them.
offered() { [ "$LIST" = 1 ] || [ -n "$PEER_VECTORS" ] || [[ $1 != wire_peer && $1 != wire_worker_peer ]]; }

declare -A WANTED=()
want() {  # id and what it needs
  local need
  [ -z "${WANTED[$1]:-}" ] || return 0
  WANTED[$1]=1
  for need in ${S_NEEDS[$1]//,/ }; do
    [ -z "${S_CMD[${need#\~}]:-}" ] || want "${need#\~}"
  done
}
PARTIAL=0
if [ -n "$ONLY" ]; then
  unknown=""
  for id in ${ONLY//,/ }; do
    if [ -n "${S_CMD[$id]:-}" ]; then want "$id"; else unknown+=" $id"; echo "Unknown step id: $id" >&2; fi
  done
  [ -z "$unknown" ] || exit 2
elif [ "${#FILTERS[@]}" -gt 0 ]; then
  for id in "${STEP_IDS[@]}"; do if offered "$id" && matches "$id"; then want "$id"; fi; done
  [ "${#WANTED[@]}" -gt 0 ] || { echo "No step matches the filter (--list shows the ids and names)" >&2; exit 2; }
else
  for id in "${STEP_IDS[@]}"; do if offered "$id"; then WANTED[$id]=1; fi; done
fi
SELECTED=()
for id in "${STEP_IDS[@]}"; do
  if [ -n "${WANTED[$id]:-}" ]; then SELECTED+=("$id"); elif offered "$id"; then PARTIAL=1; fi
done

if [ "$CHECK_IDS" = 1 ]; then
  [ -n "$ONLY" ] || { echo "--check-ids needs --only" >&2; exit 2; }
  echo "@@IDS ${#SELECTED[@]}"
  exit 0
fi

if [ "$LIST" = 1 ]; then
  for id in "${SELECTED[@]}"; do echo "@@STEP $id|${S_NEEDS[$id]//\~/}|${S_AREAS[$id]}|${S_WHAT[$id]}"; done
  exit 0
fi

BUILD_TARGETS=(ssf2t_runtime_tests)
partial_targets=()
skipped_suites=0
for id in "${ALL_SUITE_IDS[@]}"; do [ -n "${WANTED[$id]:-}" ] || skipped_suites=1; done
if [ "$skipped_suites" = 1 ]; then
  for id in "${SELECTED[@]}"; do partial_targets+=(${S_EXE[$id]}); done
  [ "${#partial_targets[@]}" = 0 ] || mapfile -t BUILD_TARGETS < <(printf '%s\n' "${partial_targets[@]}" | sort -u)
fi

# ---- Run ---------------------------------------------------------------------------------------------------------------

BUILD="$BUILD_DIR"
[ -f "$BUILD/build.ninja" ] || fail "$BUILD is not a configured build folder"
SRC="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$BUILD/CMakeCache.txt")"
[ -f "$SRC/CMakeLists.txt" ] || fail "$BUILD names the source folder '$SRC', which has no CMakeLists.txt"
WORK="$SRC"
SDK="$(rexglue_sdk_dir "$SRC" "$SRC/patches/rexglue-sdk/baseline.env")"
echo "@@ENV build_dir=$BUILD"
echo "@@ENV source_dir=$SRC"
record PASS "tools/test.sh --build-dir used the configured build folder $BUILD (sources $SRC)" "$A_BDIR"
ensure_node "$WORK"
echo "@@ENV node=$($NODE --version 2>/dev/null)"
echo "@@ENV node_path=$(command -v "$NODE")"
VECTORS="$TMP/linux-vectors.txt"
PROD_OK=0
[ -z "$LOG_DIR" ] || mkdir -p "$LOG_DIR"
DONE=0
UNFINISHED=0
STARTED=0
LIMIT_AT="${LIMIT:+$((SECONDS + LIMIT))}"
declare -A READY=() REUSED=() EARLIER=() KEYS=() S_TIME=()
[ -z "$TIMES" ] || while IFS=$'\t' read -r id seconds; do [ -z "$id" ] || S_TIME[$id]="${seconds%.*}"; done <"$TIMES"
[ -z "$REUSE" ] || while IFS=$'\t' read -r id key; do [ -z "$id" ] || EARLIER[$id]="$key"; done <"$REUSE"

# What others wait for, then the longest, then what needs the machine for itself.
order_steps() {
  local id need rank index=0
  local -A needed=()
  for id in "${SELECTED[@]}"; do for need in ${S_NEEDS[$id]//,/ }; do needed[${need#\~}]=1; done; done
  mapfile -t SELECTED < <(for id in "${SELECTED[@]}"; do
    rank=1
    [ "${S_ALONE[$id]}" != 1 ] || rank=2
    [ -z "${needed[$id]:-}" ] || rank=0
    [ "$rank" = 1 ] && need="${S_TIME[$id]:-0}" || need=0
    index=$((index + 1))
    echo "$rank $need $index $id"
  done | sort -k1,1n -k2,2nr -k3,3n | cut -d' ' -f4)
}

fits() {  # id now
  [ -z "$LIMIT_AT" ] || { [ "$2" -lt "$LIMIT_AT" ] && [ $(($2 + ${S_TIME[$1]:-0})) -le "$LIMIT_AT" ]; }
}

# ---- Earlier results: what each step rests on (step-keys.mjs) ----------------------------------------------------------

# A step that builds something or makes files for another one always runs, and so does one that uses the SDK or the system.
keyed() {  # id
  case "$1" in
    wire_*|binaries|runner_log_producer) return 1 ;;
    node_*|player_ending*|step_keys*|online_instances*|runner_log*|mutations_node|codegen_selftest|scripts_parse) return 0 ;;
    *) [ -n "${S_EXE[$1]}" ] ;;
  esac
}

make_keys() {
  local id reads
  [ "${KEYS_MADE:-0}" = 0 ] || return 0
  KEYS_MADE=1
  [ -n "$REUSE" ] || return 0
  for id in "${SELECTED[@]}"; do
    keyed "$id" || continue
    reads=source
    if [ -n "${S_EXE[$id]}" ]; then
      reads=""
      [[ ${S_CMD[$id]} == 'suite_run '* ]] || reads=source/tests,source/server,source/tools
    fi
    printf '%s\t%s\t%s\t%s\n' "$id" "${S_EXE[$id]}" "$reads" "${S_CMD[$id]//$TMP/TMP}"
  done >"$TMP/key-steps"
  "$NODE" -e '
    const [root, build, sdk, steps, to] = process.argv.slice(1);
    const { readFileSync, writeFileSync } = require("node:fs");
    const list = (text, by) => text.split(by).filter(Boolean);
    writeFileSync(to, JSON.stringify({ root, build, libraries: [build, `${sdk}/lib`], steps: list(readFileSync(steps, "utf8"), "\n").map((line) => {
      const [id, exes, reads, definition] = line.split("\t");
      const programs = list(exes, " ").map((exe) => `${build}/${exe}`);
      return { id, definition, programs, suite: programs.length > 0, reads: list(reads, ",") };
    }) }));' "$SRC" "$BUILD" "$SDK" "$TMP/key-steps" "$TMP/key-request.json" &&
    "$NODE" "$SRC/tools/step-keys.mjs" "$TMP/key-request.json" "$TMP/key-state.json" >"$TMP/keys" ||
    { echo "No result of this run can be used again: tools/step-keys.mjs failed"; return 0; }
  while IFS=$'\t' read -r id key; do
    KEYS[$id]="$key"
    echo "@@KEY $id $key"
  done <"$TMP/keys"
}

reuse() {  # id
  [ -n "${KEYS[$1]:-}" ] && [ "${EARLIER[$1]:-}" = "${KEYS[$1]}" ] || return 1
  REUSED[$1]=1
  echo "@@REUSED $1"
  finish "$1" PASS "" 0 "an earlier result still holds"
}

# A file that changed while the steps ran: what they proved is not about the new one.
forget_changed() {
  local id
  [ -f "$TMP/key-state.json" ] || return 0
  "$NODE" "$SRC/tools/step-keys.mjs" --changed "$TMP/key-state.json" >"$TMP/changed" || printf '%s\n' "${!KEYS[@]}" >"$TMP/changed"
  while read -r id; do echo "@@UNKEY $id"; done <"$TMP/changed"
}

step_output() { echo "$TMP/$1.$2"; }  # id stream

# Steps print to the Linux disk: a folder under /mnt takes hundreds of times longer for each write. What is new goes to
# the log folder in large blocks, every few seconds and when the step ends.
declare -A SENT=()
publish_output() {  # id
  local stream from to size sent
  [ -n "$LOG_DIR" ] || return 0
  for stream in out err; do
    from="$(step_output "$1" "$stream")" to="$LOG_DIR/$1.$stream"
    [ -f "$from" ] || continue
    size="$(stat -c %s "$from")" sent="${SENT[$1.$stream]:-0}"
    [ "$size" -gt "$sent" ] || continue
    dd if="$from" of="$to" bs=1M iflag=skip_bytes,count_bytes skip="$sent" count="$((size - sent))" oflag=append conv=notrunc status=none || return 1
    SENT[$1.$stream]="$size"
  done
}

# After the last part the log folder must hold every byte; a copy that went wrong is made once more as a whole.
output_kept() {  # id
  local stream from to
  [ -n "$LOG_DIR" ] || return 0
  publish_output "$1" 2>/dev/null
  for stream in out err; do
    from="$(step_output "$1" "$stream")" to="$LOG_DIR/$1.$stream"
    [ -f "$from" ] || continue
    [ "$(stat -c %s "$from")" = "$(stat -c %s "$to" 2>/dev/null)" ] || cp -T -- "$from" "$to" 2>/dev/null || return 1
  done
}

finish() {  # id status code seconds detail
  local id="$1" status="$2" code="$3" seconds="$4" detail="$5" out err kind what areas entry target area own=0
  out="$(step_output "$id" out)"
  err="$(step_output "$id" err)"
  if ! output_kept "$id"; then
    [ "$status" != PASS ] || status=FAIL
    detail="${detail:+$detail; }its output could not be copied to $LOG_DIR"
  fi
  STATUS[$id]="$status"
  DONE=$((DONE + 1))
  [ "$id" != production ] || [ "$status" != PASS ] || PROD_OK=1
  if [ -z "$LOG_DIR" ]; then
    echo "== ${S_WHAT[$id]}"
    cat "$out" "$err" 2>/dev/null | sed 's/^@@/ @@/'
    echo "-- $status (${seconds} s) [$DONE/${#SELECTED[@]}]"
  fi
  if [ -s "$TMP/$id.rec" ]; then
    while IFS='|' read -r kind what areas; do
      if [ "$kind" = @ENV ]; then echo "@@ENV $what"; else record "$kind" "$what" "$areas"; own=1; fi
    done <"$TMP/$id.rec"
  fi
  if [[ $detail == PENDING:* || $detail == CANCELLED:* ]]; then
    UNFINISHED=$((UNFINISHED + 1))
  elif [ "$own" = 0 ] || [[ $status != PASS && $status != FAIL ]]; then
    case "$status" in
      PASS) record PASS "${S_WHAT[$id]}" "${S_AREAS[$id]}" ;;
      'NOT RUN') record FAIL "${S_WHAT[$id]} (its fixture is missing)" "${S_AREAS[$id]}" ;;
      FAIL) record FAIL "${S_WHAT[$id]}${detail:+ ($detail)}" "${S_AREAS[$id]}" ;;
      *) record FAIL "${S_WHAT[$id]} ($status${detail:+: $detail})" "${S_AREAS[$id]}" ;;
    esac
  fi
  if [[ $id == global_feature_parity_* && $detail != PENDING:* && $detail != CANCELLED:* ]]; then
    for entry in "${TARGETS[@]}"; do
      target="${entry%%|*}"
      area="${entry#*|}"
      if [ -n "${REUSED[$id]:-}" ] || grep -q "^TARGET $target PASS " "$out" 2>/dev/null; then record PASS "${S_WHAT[$id]} ($area)" "$area"
      else record FAIL "${S_WHAT[$id]} ($area)" "$area"; fi
    done
  fi
  echo "@@END $id|$status|$code|$seconds|$detail"
}

command_line() {  # id
  local command="${S_CMD[$1]% }"
  case "$command" in
    'suite_run '*) echo "> $BUILD/${command#suite_run }" ;;
    'in_lobby '*) echo "> (cd $SRC/server/ssf2t-lobby && $NODE ${command#in_lobby })" ;;
    *) echo "> $command (function of tools/test.sh)" ;;
  esac
}

start() {  # id
  local id="$1" out err
  out="$(step_output "$id" out)"
  err="$(step_output "$id" err)"
  echo "@@BEGIN $id"
  T0[$id]=$SECONDS
  STARTED=$((STARTED + 1))
  mkdir -p "$TMP/t$STARTED"  # suites name their files in the temporary folder as they like
  [ -z "$LOG_DIR" ] || rm -f -- "$LOG_DIR/$id.out" "$LOG_DIR/$id.err"
  [ -z "$LOG_DIR" ] || : >"$LOG_DIR/$id.err"
  command_line "$id" >"$out"
  set -m
  ( set +m; export TMPDIR="$TMP/t$STARTED"; REC="$TMP/$id.rec"; eval "${S_CMD[$id]}" ) >>"$out" 2>"$err" </dev/null &
  PIDS[$id]=$!
  set +m
}

# After a failed build ninja says which programs are up to date. Two edges always run and are set apart: the one that
# renews ninja's own file, and the check of the generated code, which then has to pass.
program_ready() {  # exe
  local pending manifest
  [ "${STATUS[build_suites]:-PASS}" != PASS ] || return 0
  if [ -z "${READY[$1]:-}" ]; then
    READY[$1]=no
    manifest="$(mktemp)"
    awk '/^build build\.ninja/ { skip = 1; next } skip && /^ / { next } { skip = 0; print }' "$BUILD/build.ninja" >"$manifest" 2>/dev/null
    if pending="$(ninja -C "$BUILD" -f "$manifest" -n "$1" 2>/dev/null)" &&
      [ "$(grep '^\[' <<<"$pending" | grep -cv '\] Generated game code check$')" = 0 ] &&
      ninja -C "$BUILD" -f "$manifest" "$1" >/dev/null 2>&1; then READY[$1]=yes; fi
    rm -f "$manifest"
  fi
  [ "${READY[$1]}" = yes ]
}

# The programs a match against Windows may use.
tell_ready() {
  local id exe
  local -A told=()
  [ -n "${STATUS[build_suites]:-}" ] || return 0
  for id in "${SELECTED[@]}"; do
    for exe in ${S_EXE[$id]}; do
      [ -z "${told[$exe]:-}" ] || continue
      told[$exe]=1
      if program_ready "$exe" && [ -x "$BUILD/$exe" ]; then echo "@@READY $exe"; fi
    done
  done
}

exe_ready() {  # id; sets REFUSED and DETAIL
  local exe
  for exe in ${S_EXE[$1]}; do
    if ! program_ready "$exe"; then
      REFUSED=BLOCKED; DETAIL="build_suites failed and $exe is not up to date"; return 1
    fi
    if [ ! -x "$BUILD/$exe" ]; then REFUSED=FAIL; DETAIL="$exe was not built"; return 1; fi
  done
}

run_steps() {
  local -A LEFT_OUT=()
  local queue=("${SELECTED[@]}") index id need name waiting broken alone_running other limit elapsed code status published=0
  while [ "${#queue[@]}" -gt 0 ] || [ "${#PIDS[@]}" -gt 0 ]; do
    index=0
    while [ "$index" -lt "${#queue[@]}" ]; do
      id="${queue[$index]}"
      waiting=0 broken=""
      for need in ${S_NEEDS[$id]//,/ }; do
        name="${need#\~}"
        [ -n "${WANTED[$name]:-}" ] || continue
        if [ -z "${STATUS[$name]:-}" ]; then waiting=1
        elif [ "$need" = "$name" ] && [ "${STATUS[$name]}" != PASS ]; then broken="$name"; fi
      done
      if [ -n "$broken" ]; then
        queue=("${queue[@]:0:$index}" "${queue[@]:$((index + 1))}")
        if [ -n "${LEFT_OUT[$broken]:-}" ]; then
          LEFT_OUT[$id]=1
          finish "$id" 'NOT RUN' "" 0 "PENDING: it needs $broken, which has not run"
          continue
        fi
        finish "$id" BLOCKED "" 0 "blocked by $broken (${STATUS[$broken]})"
        continue
      fi
      if [ "$waiting" = 1 ]; then index=$((index + 1)); continue; fi
      if [ "$id" != production ] && [ "$id" != build_suites ]; then
        [ -n "${WANTED[build_suites]:-}" ] && [ -z "${STATUS[build_suites]:-}" ] || make_keys
        if [ -n "${KEYS[$id]:-}" ] && exe_ready "$id" && reuse "$id"; then
          queue=("${queue[@]:0:$index}" "${queue[@]:$((index + 1))}")
          continue
        fi
        if ! fits "$id" "$SECONDS"; then
          queue=("${queue[@]:0:$index}" "${queue[@]:$((index + 1))}")
          LEFT_OUT[$id]=1
          finish "$id" 'NOT RUN' "" 0 "PENDING: it would not end within the time that was left"
          continue
        fi
      fi
      if [ "${#PIDS[@]}" -gt 0 ]; then
        alone_running=0
        for other in "${!PIDS[@]}"; do [ "${S_ALONE[$other]}" != 1 ] || alone_running=1; done
        if [ "${S_ALONE[$id]}" = 1 ] || [ "$alone_running" = 1 ] || [ "${#PIDS[@]}" -ge "$JOBS" ]; then break; fi
      fi
      queue=("${queue[@]:0:$index}" "${queue[@]:$((index + 1))}")
      if exe_ready "$id"; then start "$id"; else finish "$id" "$REFUSED" "" 0 "$DETAIL"; fi
    done
    if [ "${#PIDS[@]}" = 0 ]; then
      for id in "${queue[@]}"; do finish "$id" BLOCKED "" 0 "the steps it needs never ran"; done
      return
    fi
    sleep 0.2
    if [ $((SECONDS - published)) -ge 3 ]; then
      for id in "${!PIDS[@]}"; do publish_output "$id" 2>/dev/null; done
      published=$SECONDS
    fi
    for id in "${!PIDS[@]}"; do
      elapsed=$((SECONDS - T0[$id]))
      limit="${S_LIMIT[$id]}"
      [ -z "$TIMEOUT" ] || [ "$id" = production ] || [ "$id" = build_suites ] || limit="$TIMEOUT"
      if ! kill -0 "${PIDS[$id]}" 2>/dev/null; then
        wait "${PIDS[$id]}"
        code=$?
        unset "PIDS[$id]"
        if [ "$code" = 0 ]; then status=PASS
        elif [ "$code" = 77 ]; then status='NOT RUN'
        elif [ "$code" -ge 128 ]; then status=CRASH
        else status=FAIL; fi
        finish "$id" "$status" "$code" "$elapsed" ""
      elif [ "$elapsed" -ge "$limit" ]; then
        kill_step "${PIDS[$id]}" TERM
        sleep 1
        kill_step "${PIDS[$id]}" KILL
        wait "${PIDS[$id]}" 2>/dev/null
        unset "PIDS[$id]"
        finish "$id" TIMEOUT "" "$elapsed" "no result within $limit s"
      elif [ -n "$LIMIT_AT" ] && [ "$SECONDS" -ge "$LIMIT_AT" ]; then
        kill_step "${PIDS[$id]}" TERM
        sleep 0.2
        kill_step "${PIDS[$id]}" KILL
        wait "${PIDS[$id]}" 2>/dev/null
        unset "PIDS[$id]"
        LEFT_OUT[$id]=1
        finish "$id" 'NOT RUN' "" "$elapsed" "CANCELLED: the time limit of the run was reached"
      fi
    done
  done
}

# The full paths of what --log-dir kept. A single failed step adds its own two files.
print_log_paths() {
  local id broken=()
  [ -n "$LOG_DIR" ] || return 0
  echo "Logs: $LOG_DIR"
  for id in "${!STATUS[@]}"; do
    case "${STATUS[$id]}" in FAIL|CRASH|TIMEOUT) broken+=("$id") ;; esac
  done
  [ "${#broken[@]}" = 1 ] || return 0
  echo "Failed suite log: $LOG_DIR/${broken[0]}.out"
  echo "Failed suite errors: $LOG_DIR/${broken[0]}.err"
}

[ -z "$TIMES" ] || order_steps
run_steps
tell_ready
forget_changed

# ---- Summary -----------------------------------------------------------------------------------------------------------

FAILED=0
for result in "${RESULTS[@]}"; do
  IFS='|' read -r status _ _ <<<"$result"
  [ "$status" = PASS ] || FAILED=$((FAILED + 1))
done
[ "$UNFINISHED" = 0 ] || PARTIAL=1
if [ "$FAILED" != 0 ]; then record FAIL "$FAILED Linux check(s) failed" "$A_GATE"
elif [ "$PARTIAL" = 1 ]; then record PASS "every selected Linux check passed" "$A_GATE"
else record PASS "every Linux check passed" "$A_GATE"; fi
[ "$UNFINISHED" = 0 ] || echo "$UNFINISHED step(s) have no result: the time limit was reached (--limit)"

echo
echo "Linux parity ($(. /etc/os-release && echo "$PRETTY_NAME"), glibc $(getconf GNU_LIBC_VERSION | cut -d' ' -f2)):"
echo
for area in "${AREAS[@]}"; do
  pass=0 fail=0
  for result in "${RESULTS[@]}"; do
    IFS='|' read -r status _ areas <<<"$result"
    case ";$areas;" in *";$area;"*) ;; *) continue ;; esac
    [ "$status" = PASS ] && pass=$((pass + 1)) || fail=$((fail + 1))
  done
  if [ "$fail" -gt 0 ]; then text="FAIL ($fail of $((pass + fail)) checks)"
  elif [ "$pass" != 0 ]; then text="PASS ($pass checks)"
  elif [ "$PARTIAL" = 1 ]; then continue
  else text="FAIL (no check ran)"
  fi
  printf '  %-34s%s\n' "$area" "$text"
done
echo
for result in "${RESULTS[@]}"; do
  IFS='|' read -r status what _ <<<"$result"
  [ "$status" = PASS ] || echo "  PARITY FAIL: $what"
done
print_log_paths
[ "$FAILED$UNFINISHED" = 00 ] || exit 1
if [ "$PARTIAL" = 1 ]; then echo "The selected Linux checks passed (partial run)."; else echo "All Linux parity checks passed."; fi
