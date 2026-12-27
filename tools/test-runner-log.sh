#!/usr/bin/env bash
# Tests what tools/test.sh does with the output of its steps: where it is printed, that every byte reaches the log
# folder, limits, a stopped run and failures. The real tools/test.sh runs over a stand-in source tree whose steps are
# tests/log_producer.cpp; what the producer prints is the same every time, so a capture is compared byte by byte.
#
#   tools/test-runner-log.sh --compile FILE              compiles the producer
#   tools/test-runner-log.sh PRODUCER [SCENARIO...]      runs the scenarios (all without a name)
#   tools/test-runner-log.sh PRODUCER --defect=NAME      the scenario of a defect passes with the real tools/test.sh and
#                                                        fails exactly its declared checks with the defect in a copy
#   tools/test-runner-log.sh --list-defects
#   tools/test-runner-log.sh --benchmark DIR             time and rate of each volume, with DIR as the log folder
set -uo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SCENARIOS=(output follow stopped limits unwritable)

compile() { clang++-20 -std=c++17 -O2 -Wall -Wextra -Werror -pthread "$ROOT/tests/log_producer.cpp" -o "$1"; }

# name|scenario|what|checks that must fail, separated by ;
DEFECTS=(
  "shared-folder|output|steps print straight into the log folder|steps print to the Linux disk"
  "last-part-lost|output|what a step printed since the last copy is lost|two streams: stdout is whole;two streams: stderr is whole;a failing step: stdout is whole;8 MB: stdout is whole;a silent step: its stdout is its command alone;the end of the output: it is there"
  "stderr-lost|output|stderr is not copied|two streams: stderr is whole"
  "part-doubled|follow|every copy starts from the beginning|a followed step: stdout is whole"
  "not-followed|follow|nothing is copied while a step runs|the log folder follows a running step"
  "exit-code-masked|output|the exit code of the last program in a pipe is taken|a failing step: it is FAIL with its exit code;a crashed step: it is CRASH"
  "timeout-ignored|limits|a step has no limit|a step that hangs: it is TIMEOUT;a step that hangs: no process is left"
  "descendant-left|limits|only the step itself is stopped|a step that hangs: no process is left"
  "lost-when-stopped|stopped|a stopped run does not copy what its steps printed|a stopped run: what was printed is kept"
  "copy-failure-passes|unwritable|a copy that failed does not matter|a log that cannot be written: the step does not pass"
)

if [ "${1:-}" = --list-defects ]; then
  for entry in "${DEFECTS[@]}"; do echo "$entry"; done
  exit 0
fi
if [ "${1:-}" = --compile ]; then compile "$2"; exit; fi

WORK="$(mktemp -d)"
RUNNER="$ROOT/tools/test.sh"
FAILED=()
CHECKS=0
trap 'rm -rf "$WORK"' EXIT

check() {  # what ok(0/1) why
  CHECKS=$((CHECKS + 1))
  [ "$2" = 0 ] || return 0
  echo "FAIL: $1${3:+ - $3}"
  FAILED+=("$1")
}
holds() { if "$@" >/dev/null 2>&1; then echo 1; else echo 0; fi; }

# The steps the stand-in tree can fill: id, script it runs.
declare -A SLOT=([guest_code]=check-guest-code.sh [appimage_pins]=test-appimage-release.sh [rexglue_stack]=test-rexglue-stack.sh
  [rexglue_counterproofs]=test-sdk-counterproofs.sh)

new_tree() {
  TREE="$WORK/$1"
  LOGS="${2:-$TREE/logs}"
  rm -rf "$TREE"
  mkdir -p "$TREE/src/tools" "$TREE/src/packaging/linux" "$TREE/src/server/ssf2t-lobby" "$TREE/build" "$TREE/bin" "$TREE/tmp" "$LOGS"
  touch "$TREE/src/CMakeLists.txt" "$TREE/build/build.ninja"
  echo "CMAKE_HOME_DIRECTORY:INTERNAL=$TREE/src" >"$TREE/build/CMakeCache.txt"
  printf '#!/usr/bin/env bash\n[ "$1" != --version ] || echo v0-stand-in\nexit 0\n' >"$TREE/bin/node"
  chmod +x "$TREE/bin/node"
}
slot() { echo "$2" >"$TREE/src/tools/${SLOT[$1]}"; }  # id script

run_gate() {  # ids options...
  local ids="$1"
  shift
  UB_RUN_ID=runner-log-test TMPDIR="$TREE/tmp" PATH="$TREE/bin:$PATH" bash "$RUNNER" --build-dir "$TREE/build" --only "$ids" --log-dir "$LOGS" "$@" >"$TREE/said" 2>&1
}
result() { sed -n "s/^@@END $1|\([^|]*\)|\([^|]*\)|.*/\1 \2/p" "$TREE/said"; }

# A capture starts with the line that names the command.
same_out() { cmp <(tail -n +2 "$LOGS/$1.out") "$2"; }

test_output() {
  local lines="--id=a --lines=20000 --stderr-every=3 --unicode --line-bytes=250" fails="--id=b --lines=9000 --fail=the-last-line-of-all --no-final-newline --exit=3" big="--id=c --bytes=8388608"
  new_tree output
  slot guest_code "exec '$PRODUCER' $lines"
  slot appimage_pins "'$PRODUCER' $fails; exit \$?"
  slot rexglue_stack "exec '$PRODUCER' $big"
  slot rexglue_counterproofs "kill -SEGV \$\$"
  echo 'import os; print(os.readlink("/proc/self/fd/1")); print(os.readlink("/proc/self/fd/2"))' >"$TREE/src/tools/find-missing-functions.py"
  for id in guest_code rexglue_stack; do for stream in out err; do seq 900000 >"$LOGS/$id.$stream"; done; done
  "$PRODUCER" $lines >"$TREE/a.out" 2>"$TREE/a.err"
  "$PRODUCER" $fails >"$TREE/b.out" 2>/dev/null
  "$PRODUCER" $big >"$TREE/c.out"
  run_gate guest_code,appimage_pins,rexglue_stack,rexglue_counterproofs,codegen_selftest,gate_self_test --jobs 4
  check "two streams: the step passes" "$(holds [ "$(result guest_code)" = "PASS 0" ])" "$(result guest_code)"
  check "two streams: stdout is whole" "$(holds same_out guest_code "$TREE/a.out")"
  check "two streams: stderr is whole" "$(holds cmp "$LOGS/guest_code.err" "$TREE/a.err")"
  check "a failing step: it is FAIL with its exit code" "$(holds [ "$(result appimage_pins)" = "FAIL 3" ])" "$(result appimage_pins)"
  check "a failing step: stdout is whole" "$(holds same_out appimage_pins "$TREE/b.out")"
  check "the end of the output: it is there" "$(holds grep -q the-last-line-of-all "$LOGS/appimage_pins.out")"
  check "8 MB: stdout is whole" "$(holds same_out rexglue_stack "$TREE/c.out")"
  check "a crashed step: it is CRASH" "$(holds [ "$(result rexglue_counterproofs)" = "CRASH 139" ])" "$(result rexglue_counterproofs)"
  check "a silent step: its stdout is its command alone" "$(holds [ "$(wc -l <"$LOGS/gate_self_test.out" 2>/dev/null)" = 1 ])"
  check "steps print to the Linux disk" "$(if grep -qF "$LOGS/" <(tail -n +2 "$LOGS/codegen_selftest.out"); then echo 0; else echo 1; fi)"
  check "nothing is left in the temporary folder" "$(holds [ -z "$(ls -A "$TREE/tmp")" ])"
}

test_follow() {
  local gate size seen=0
  new_tree follow
  slot guest_code "exec '$PRODUCER' --id=a --lines=9000 --burst=1000 --pause=1000"
  "$PRODUCER" --id=a --lines=9000 >"$TREE/a.out"
  run_gate guest_code &
  gate=$!
  while kill -0 "$gate" 2>/dev/null; do
    size="$(stat -c %s "$LOGS/guest_code.out" 2>/dev/null || echo 0)"
    if [ "$size" -gt 100000 ] && ! grep -q '^@@END guest_code' "$TREE/said"; then seen=1; fi
    sleep 0.2
  done
  wait "$gate"
  check "the log folder follows a running step" "$seen"
  check "a followed step: stdout is whole" "$(holds same_out guest_code "$TREE/a.out")"
}

left_behind() { local pid; while read -r pid; do ! kill -0 "$pid" 2>/dev/null || { echo "$pid"; kill -KILL "$pid"; }; done <"$1"; }
children="--child=\"--hang=40 --pid=PIDS\" --orphan=\"--hang=40 --pid=PIDS\" --pid=PIDS"

test_limits() {
  local pids alive
  new_tree limits
  pids="$TREE/pids"
  slot guest_code "exec '$PRODUCER' --id=a --lines=30000 --hang=12 ${children//PIDS/$pids}"
  "$PRODUCER" --id=a --lines=30000 >"$TREE/a.out"
  run_gate guest_code --timeout 3
  check "a step that hangs: it is TIMEOUT" "$(holds [ "$(result guest_code)" = "TIMEOUT " ])" "$(result guest_code)"
  check "a step that hangs: stdout is whole" "$(holds same_out guest_code "$TREE/a.out")"
  alive="$(left_behind "$pids")"
  check "a step that hangs: no process is left" "$(holds [ -z "$alive" -a "$(wc -l <"$pids")" = 3 ])" "$alive"
}

test_stopped() {
  local gate pids alive code size
  new_tree stopped
  pids="$TREE/pids"
  slot guest_code "exec '$PRODUCER' --id=a --lines=30000 --hang=40 ${children//PIDS/$pids}"
  slot rexglue_stack "exec '$PRODUCER' --id=b --seconds=40 --burst=500 --pause=20 --pid='$pids'"
  "$PRODUCER" --id=a --lines=30000 >"$TREE/a.out"
  run_gate guest_code,rexglue_stack --jobs 2 &
  gate=$!
  for _ in $(seq 100); do [ "$(cat "$pids" 2>/dev/null | wc -l)" != 4 ] || break; sleep 0.1; done
  sleep 1
  kill -TERM "$(pgrep -P "$gate" -f "$RUNNER" || echo "$gate")"
  wait "$gate"
  code=$?
  size="$(stat -c %s "$LOGS/rexglue_stack.out" 2>/dev/null || echo 0)"
  check "a stopped run: it does not pass" "$(holds [ "$code" = 143 ])" "exit code $code"
  check "a stopped run: what was printed is kept" "$(holds [ "$(holds same_out guest_code "$TREE/a.out")" = 1 -a "$size" -gt 20000 ])" "$size bytes of the step that printed"
  alive="$(left_behind "$pids")"
  check "a stopped run: no process is left" "$(holds [ -z "$alive" -a "$(wc -l <"$pids")" = 4 ])" "$alive"
  check "a stopped run: nothing is left in the temporary folder" "$(holds [ -z "$(ls -A "$TREE/tmp")" ])"
}

test_unwritable() {
  new_tree unwritable
  slot guest_code "exec '$PRODUCER' --id=a --lines=50"
  slot rexglue_stack "exec '$PRODUCER' --id=b --lines=50"
  "$PRODUCER" --id=b --lines=50 >"$TREE/b.out"
  mkdir "$LOGS/guest_code.out"
  run_gate guest_code,rexglue_stack
  check "a log that cannot be written: the step does not pass" "$(holds [ "$(result guest_code)" = "FAIL 0" ])" "$(result guest_code)"
  check "a log that cannot be written: the reason is given" "$(holds grep -q '^@@END guest_code|.*its output could not be copied' "$TREE/said")"
  check "a log that cannot be written: the next step is whole" "$(holds [ "$(result rexglue_stack)" = "PASS 0" -a "$(holds same_out rexglue_stack "$TREE/b.out")" = 1 ])"
}

run_scenario() { echo "== $1"; "test_$1"; }

# Replaces a text that must be in the copy so many times.
edit() {  # old new [count]
  python3 -I - "$RUNNER" "$1" "$2" "${3:-1}" <<'PY'
import sys
path, old, new, count = sys.argv[1:]
text = open(path, encoding='utf-8', newline='').read()
if text.count(old) != int(count): sys.exit('the text to replace is %d times in tools/test.sh, not %s: %s' % (text.count(old), count, old))
open(path, 'w', encoding='utf-8', newline='').write(text.replace(old, new))
PY
}

mutate() {
  local compare='[ "$(stat -c %s "$from")" = "$(stat -c %s "$to" 2>/dev/null)" ] || cp -T -- "$from" "$to" 2>/dev/null || return 1'
  # The copy made every 3 seconds would sometimes save what these defects lose.
  local often='$((SECONDS - published)) -ge 3 ]' never='$((SECONDS - published)) -ge 3000 ]'
  case "$1" in
    shared-folder) edit 'step_output() { echo "$TMP/$1.$2"; }' 'step_output() { echo "$LOG_DIR/$1.$2"; }' && edit '    [ "$size" -gt "$sent" ] || continue' '    continue' ;;
    last-part-lost) edit '  publish_output "$1" 2>/dev/null
' '' && edit "$compare" ':' && edit "$often" "$never" ;;
    stderr-lost) edit 'for stream in out err; do' 'for stream in out; do' 2 ;;
    part-doubled) edit '    SENT[$1.$stream]="$size"
' '' && edit "$compare" ':' ;;
    not-followed) edit 'for id in "${!PIDS[@]}"; do publish_output "$id" 2>/dev/null; done' ':' ;;
    exit-code-masked) edit 'eval "${S_CMD[$id]}" )' 'set +o pipefail; eval "${S_CMD[$id]}" | tee )' ;;
    timeout-ignored) edit 'elif [ "$elapsed" -ge "$limit" ]; then' 'elif false; then' ;;
    descendant-left) edit 'kill "-$2" -- "-$1" 2>/dev/null || kill' 'kill' ;;
    lost-when-stopped) edit '  for id in "${!PIDS[@]}"; do publish_output "$id"; done
' '' && edit "$often" "$never" ;;
    copy-failure-passes) edit '    [ "$status" != PASS ] || status=FAIL
' '' ;;
    *) echo "there is no defect $1" >&2; return 1 ;;
  esac
}

test_defect() {
  local entry name scenario what expected got healthy
  for entry in "${DEFECTS[@]}"; do [ "${entry%%|*}" != "$1" ] || break; done
  IFS='|' read -r name scenario what expected <<<"$entry"
  [ "$name" = "$1" ] || { echo "there is no defect $1" >&2; exit 1; }
  echo "defect $name: $what; scenario $scenario"
  mkdir -p "$WORK/copy/tools"
  cp "$ROOT"/tools/*.sh "$ROOT/tools/issues.json" "$WORK/copy/tools/"
  RUNNER="$WORK/copy/tools/test.sh"
  run_scenario "$scenario"
  [ "${#FAILED[@]}" = 0 ] || { echo "FAIL: the healthy runner fails ${#FAILED[@]} checks"; exit 1; }
  healthy="$CHECKS"
  mutate "$name" || exit 1
  bash -n "$RUNNER" || { echo "FAIL: the defect is no valid script"; exit 1; }
  run_scenario "$scenario" >"$WORK/broken"
  grep -q '^@@BEGIN ' "$TREE/said" || { echo "FAIL: the runner with the defect ran no step: that is no detection"; exit 1; }
  got="$(printf '%s\n' "${FAILED[@]}" | sort)"
  expected="$(tr ';' '\n' <<<"$expected" | sort)"
  if [ "$got" != "$expected" ]; then
    echo "FAIL: not exactly the expected checks failed"
    diff <(echo "$expected") <(echo "$got")
    exit 1
  fi
  echo "the healthy runner passed $healthy checks; the defect failed the $(wc -l <<<"$expected") expected"
}

benchmark() {
  local bytes start
  PRODUCER="$WORK/log_producer"
  compile "$PRODUCER" || exit 1
  for bytes in 1048576 4194304 16777216 67108864; do
    new_tree "benchmark" "$1"
    slot guest_code "exec '$PRODUCER' --id=a --bytes=$bytes"
    start="$(date +%s%N)"
    run_gate guest_code
    echo "F tools/test.sh: $((bytes / 1048576)) MB, $(result guest_code), $((($(date +%s%N) - start) / 1000000)) ms from start to end, log folder $LOGS"
  done
}

if [ "${1:-}" = --benchmark ]; then benchmark "$2"; exit; fi
PRODUCER="$(realpath "$1")"
shift
[ -x "$PRODUCER" ] || { echo "$PRODUCER is not there" >&2; exit 1; }
case "${1:-}" in
  --defect=*) test_defect "${1#--defect=}"; exit ;;
esac
[ $# -gt 0 ] || set -- "${SCENARIOS[@]}"
for scenario in "$@"; do run_scenario "$scenario"; done
echo "runner output on Linux: $CHECKS checks, ${#FAILED[@]} failures"
[ "${#FAILED[@]}" = 0 ]
