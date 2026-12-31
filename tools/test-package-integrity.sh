#!/usr/bin/env bash
# Checks how sources reach the Linux build, how a finished package reaches its folder, and that a runtime, a download or a
# key nobody reviewed is not used, and that no CMake helper is called before it is defined. Nothing is configured, built,
# downloaded, packaged or started.
#
#   tools/test-package-integrity.sh [--defect=NAME]    with a defect, exactly the cases it breaks must fail
#   tools/test-package-integrity.sh --list-defects     print "name|what is caught"
set -uo pipefail
umask 022

DEFECTS="modes_copied|a source that arrives as a program
scripts_left_plain|a script that cannot be run
older_file_unseen|an older source the build does not see
failure_not_undone|a failed publication that loses the earlier package
cut_short_forgotten|an earlier package lost after a run that was cut short
damaged_copy_placed|a damaged copy that reaches the release folder
inside_dist|a test build inside dist
unreviewed_used|a runtime nobody reviewed that is started
damaged_cache_kept|a damaged download that stays in the shared cache
second_key_accepted|a key file with a key nobody expects
late_cmake_helper|a CMake helper that is called before it is defined"
if [ "${1:-}" = --list-defects ]; then echo "$DEFECTS"; exit 0; fi

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEFECT="${1:-}"
DEFECT="${DEFECT#--defect=}"
fail() { echo "ERROR: $*" >&2; exit 1; }
for tool in rsync git sha256sum realpath cmake; do command -v "$tool" >/dev/null || fail "$tool not found"; done
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

TREE="$WORK/tree/tools"
mkdir -p "$TREE"
for script in linux-work.sh rexglue-stack.sh package-publish.sh build-appimage-runtime.sh setup-linux-build-env.sh; do
  cp "$ROOT/tools/$script" "$TREE/" || fail "missing $script"
done
cp -r "$ROOT/cmake" "$WORK/tree/" && tr -d '\r' <"$ROOT/CMakeLists.txt" >"$WORK/tree/CMakeLists.txt" || fail "missing CMakeLists.txt"

mutate() {  # file text replacement
  local file="$TREE/$1" text rest
  text="$(cat "$file")"
  rest="${text#*"$2"}"
  if [ "$rest" = "$text" ] || [ "${rest#*"$2"}" != "$rest" ]; then fail "the defect $DEFECT does not apply"; fi
  printf '%s\n' "${text%%"$2"*}$3$rest" >"$file"
}

BROKEN=()  # the cases the defect must break
case "$DEFECT" in
  '') ;;
  modes_copied) mutate linux-work.sh ' --chmod=D755,F644' ''
    BROKEN=('sources that are no programs' 'the launcher patches without a warning') ;;
  scripts_left_plain) mutate linux-work.sh '[ ! -f "$script" ] || chmod 755 "$script"' :
    BROKEN=('scripts that can be run') ;;
  older_file_unseen) mutate linux-work.sh '--checksum --no-times --delete' '--delete'
    BROKEN=('an older source put back') ;;
  failure_not_undone) mutate package-publish.sh '  restore_package "$hold" || return 1
  echo' '  echo'
    BROKEN=('a publication that fails halfway') ;;
  cut_short_forgotten) mutate package-publish.sh '  restore_package "$hold" || return 1
  rm -rf' '  rm -rf'
    BROKEN=('a publication after one that was cut short') ;;
  damaged_copy_placed) mutate package-publish.sh 'diff -rq "$from/$name" "$to/$name" >&2 || return 1' :
    BROKEN=('a damaged copy') ;;
  inside_dist) mutate package-publish.sh '[[ ${out,,}/ != "${dist,,}"/* ]]' true
    BROKEN=('dist/rebuild' 'dist in other letters') ;;
  unreviewed_used) mutate build-appimage-runtime.sh '[ "$actual" = "$RUNTIME_SHA256" ] ||' 'true ||'
    BROKEN=('a runtime nobody reviewed') ;;
  damaged_cache_kept) mutate linux-work.sh '&& ! has_sum "$kept" "$2" || return 0' '&& [ ! -f "$kept" ] || return 0'
    BROKEN=('a damaged entry of the shared cache') ;;
  second_key_accepted) mutate setup-linux-build-env.sh 'keys == 1 && ' ''
    BROKEN=('a key file with a second key') ;;
  late_cmake_helper)
    awk '/^function\(ssf2t_defective_source / { held = 1 }
      held { late = late $0 "\n"; if (/^endfunction\(/) held = 0; next }
      { print }
      END { printf "%s", late }' "$WORK/tree/CMakeLists.txt" >"$WORK/late" || fail "the defect $DEFECT does not apply"
    ! cmp -s "$WORK/late" "$WORK/tree/CMakeLists.txt" || fail "the defect $DEFECT does not apply"
    mv "$WORK/late" "$WORK/tree/CMakeLists.txt"
    BROKEN=('CMake helpers defined before their first call') ;;
  *) fail "unknown defect $DEFECT" ;;
esac

. "$TREE/linux-work.sh"
. "$TREE/package-publish.sh"
eval "$(sed -n '/^install_runtime() {/,/^}/p' "$TREE/build-appimage-runtime.sh")"
eval "$(sed -n '/^only_key() {/,/^}/p' "$TREE/setup-linux-build-env.sh")"

CASES=0
FAILED=()
accepted() {  # name command...
  local name="$1" said
  shift
  CASES=$((CASES + 1))
  if said="$( ("$@") 2>&1 )"; then echo "  ok: $name"; else echo "  FAIL: $name: $said"; FAILED+=("$name"); fi
}

echo "== Sources from a Windows drive"
DRIVE="$WORK/drive"
COPY="$WORK/copy"
mkdir -p "$DRIVE/tools" "$DRIVE/src" "$DRIVE/packaging" "$DRIVE/third_party" "$DRIVE/patches"
cp -r "$ROOT/third_party/trg-launcher" "$DRIVE/third_party/" && cp -r "$ROOT/patches/trg-launcher" "$DRIVE/patches/" &&
  cp -r "$ROOT/packaging/linux" "$DRIVE/packaging/" && cp "$ROOT/tools/check-guest-code.sh" "$DRIVE/tools/" || fail "the sources could not be copied"
printf 'one\n' >"$DRIVE/src/a.cpp"
printf 'same\n' >"$DRIVE/src/b.cpp"
printf 'gone\n' >"$DRIVE/src/c.cpp"
chmod -R 777 "$DRIVE"
SOURCE_FILES=(tools/check-guest-code.sh)
SOURCE_FOLDERS=(src packaging third_party/trg-launcher patches/trg-launcher)
sync() { sync_release_sources "$DRIVE" "$COPY"; }

no_programs() {
  local found
  sync || return 1
  found="$(find "$COPY" \( -type f -perm /111 ! -path "$COPY/tools/*.sh" ! -path "$COPY/packaging/linux/AppRun" \) -o \( -type d ! -perm 755 \))"
  [ -z "$found" ] || { echo "$found" | head -5; return 1; }
}
accepted 'sources that are no programs' no_programs
runnable() { [ -x "$COPY/tools/check-guest-code.sh" ] && [ -x "$COPY/packaging/linux/AppRun" ]; }
accepted 'scripts that can be run' runnable
patched() {
  local patch said
  cp -rp "$COPY/third_party/trg-launcher" "$WORK/patched" || return 1
  for patch in "$COPY"/patches/trg-launcher/*.patch; do
    said="$(GIT_CEILING_DIRECTORIES="$WORK" git -C "$WORK/patched" apply "$patch" 2>&1)" || { echo "$patch: $said"; return 1; }
    [[ $said != *"has type"* ]] || { echo "${patch##*/}: $said" | head -3; return 1; }
  done
}
accepted 'the launcher patches without a warning' patched

older_source() {
  touch "$WORK/a.o"
  sleep 0.1
  printf 'two\n' >"$DRIVE/src/a.cpp"
  touch -d '2001-01-01' "$DRIVE/src/a.cpp"
  sync && [ "$(cat "$COPY/src/a.cpp")" = two ] && [ "$COPY/src/a.cpp" -nt "$WORK/a.o" ]
}
accepted 'an older source put back' older_source
unchanged_source() {
  local before
  before="$(stat -c %y "$COPY/src/b.cpp")"
  sync && [ "$(stat -c %y "$COPY/src/b.cpp")" = "$before" ]
}
accepted 'an unchanged source keeps its date' unchanged_source
removed_source() { rm "$DRIVE/src/c.cpp" && sync && [ ! -e "$COPY/src/c.cpp" ]; }
accepted 'a removed source is gone' removed_source

echo "== Publication"
NAMES=(p.AppImage p.sha256 p.manifest p-symbols)
package() {  # folder text
  mkdir -p "$1/p-symbols"
  for name in p.AppImage p.sha256 p.manifest p-symbols/p.debug; do echo "$2 $name" >"$1/$name"; done
}
holds() {  # folder text
  for name in p.AppImage p.sha256 p.manifest p-symbols/p.debug; do
    [ "$(cat "$1/$name" 2>/dev/null)" = "$2 $name" ] || { echo "$1/$name is not the $2 one"; return 1; }
  done
}
prepare() {  # case; sets AT
  AT="$WORK/publish/$1"
  package "$AT/made" new
  package "$AT/dist" old
  echo other >"$AT/dist/other.AppImage"
}
publish() { publish_package "$AT/made" "$AT/dist" "$AT/hold" "${NAMES[@]}"; }
refused_and_kept() { ! publish && holds "$AT/dist" old; }

published() { prepare good; publish && holds "$AT/dist" new && [ ! -e "$AT/hold" ] && [ "$(cat "$AT/dist/other.AppImage")" = other ]; }
accepted 'a package takes the place of the earlier one' published
first_package() { prepare first; rm -r "$AT/dist"; publish && holds "$AT/dist" new; }
accepted 'the first package' first_package
missing_file() { prepare missing; rm "$AT/made/p.manifest"; refused_and_kept; }
accepted 'an incomplete package' missing_file
damaged_copy() {
  prepare damaged
  cp() { command cp "$@" && echo damaged >"$AT/hold/new/p.AppImage"; }
  refused_and_kept
}
accepted 'a damaged copy' damaged_copy
fails_halfway() {
  prepare halfway
  rm "$AT/dist/p.sha256"
  mv() { [[ $1 != */new/p.manifest ]] && command mv "$@"; }
  ! publish && [ ! -e "$AT/dist/p.sha256" ] && echo 'old p.sha256' >"$AT/dist/p.sha256" && holds "$AT/dist" old
}
accepted 'a publication that fails halfway' fails_halfway
cut_short() {
  prepare cut
  (mv() { [[ $1 != */new/p.manifest ]] || exit 9; command mv "$@"; }; publish)
  [ $? = 9 ] || { echo "the run was not cut short"; return 1; }
  rm "$AT/made/p.manifest"
  refused_and_kept
}
accepted 'a publication after one that was cut short' cut_short

dist_itself() { check_out_dir "$WORK" "$WORK/dist" && check_out_dir "$WORK" "$WORK/distribution"; }
accepted 'dist itself and a folder outside it' dist_itself
inside() { ! (check_out_dir "$WORK" "$1"); }
accepted 'dist/rebuild' inside "$WORK/dist/rebuild"
accepted 'dist in other letters' inside "$WORK/DIST/Rebuild"
packager_refuses() {
  local said
  said="$(UB_RUN_ID=test SSF2T_WORK="$WORK/none" timeout 20 bash "$ROOT/tools/package-linux.sh" --out-dir "$ROOT/dist/rebuild" 2>&1)" && return 1
  [[ $said == *"is inside dist"* ]] || { echo "$said"; return 1; }
}
accepted 'the packager refuses a folder inside dist' packager_refuses

echo "== Runtime, downloads and keys"
runtime() {  # file mark; a stand-in that leaves a mark when it is started
  mkdir -p "$(dirname "$1")"
  printf '#!/bin/sh\ntouch "%s"\n' "$2" >"$1"
  chmod 755 "$1"
  echo manifest >"$1.manifest"
}
check_runtime() { "$1"; }
unreviewed_runtime() {
  local at="$WORK/unreviewed"
  runtime "$at/built/runtime" "$at/started"
  echo current >"$at/runtime"
  RUNTIME_SHA256="$(echo another | sha256sum | cut -d' ' -f1)"
  ! (install_runtime "$at/built/runtime" "$at/runtime") && [ ! -e "$at/started" ] && [ "$(cat "$at/runtime")" = current ]
}
accepted 'a runtime nobody reviewed' unreviewed_runtime
reviewed_runtime() {
  local at="$WORK/reviewed"
  runtime "$at/built/runtime" "$at/started"
  RUNTIME_SHA256="$(sha256sum <"$at/built/runtime" | cut -d' ' -f1)"
  install_runtime "$at/built/runtime" "$at/runtime" && [ -x "$at/runtime" ] && [ -f "$at/runtime.manifest" ]
}
accepted 'the reviewed runtime' reviewed_runtime

wget() { command cp "$WORK/served" "$3"; }  # -q -O file url
damaged_cache() {
  local sha
  echo tool >"$WORK/served"
  sha="$(sha256sum <"$WORK/served" | cut -d' ' -f1)"
  UB_DL_CACHE="$WORK/cache"
  mkdir -p "$UB_DL_CACHE"
  echo damaged >"$UB_DL_CACHE/$sha"
  download "https://example.invalid/tool" "$WORK/tool" "$sha" && cmp "$WORK/served" "$WORK/tool" && cmp "$WORK/served" "$UB_DL_CACHE/$sha"
}
accepted 'a damaged entry of the shared cache' damaged_cache

WANTED=AAAA0000AAAA0000AAAA0000AAAA0000AAAA0000
OTHER=BBBB1111BBBB1111BBBB1111BBBB1111BBBB1111
key() { printf 'pub:-:4096:1:0:0:::-:\nfpr:::::::::%s:\nuid:-::::0::0::name:\nsub:-:4096:1:0:0:::\nfpr:::::::::%s:\n' "$1" "$2"; }
one_key() { key "$WANTED" "$OTHER" | only_key "$WANTED"; }
accepted 'the expected key' one_key
second_key() { ! { key "$OTHER" "$OTHER"; key "$WANTED" "$OTHER"; } | only_key "$WANTED"; }
accepted 'a key file with a second key' second_key
other_key() { ! key "$OTHER" "$WANTED" | only_key "$WANTED"; }
accepted 'another key with the expected one below it' other_key

echo "== Build description"
# The project's commands in file order with everything else removed, so that CMake resolves them as configure does.
command_stubs() {  # file
  local line
  while IFS= read -r line || [ -n "$line" ]; do
    line="${line%$'\r'}"
    if [[ $line =~ ^[[:space:]]*include\(.*(cmake/[A-Za-z0-9_]+\.cmake) ]]; then
      command_stubs "$WORK/tree/${BASH_REMATCH[1]}"
    elif [[ $line =~ ^[[:space:]]*(function|macro)[[:space:]]*\([[:space:]]*([A-Za-z0-9_]+) ]]; then
      echo "function(${BASH_REMATCH[2]})"
    elif [[ $line =~ ^[[:space:]]*end(function|macro)[[:space:]]*\( ]]; then
      echo "endfunction()"
    elif [[ $line =~ ^[[:space:]]*(ssf2t_[A-Za-z0-9_]+)[[:space:]]*\( ]]; then
      echo "${BASH_REMATCH[1]}()"
    fi
  done <"$1"
}
helpers_in_order() {
  command_stubs "$WORK/tree/CMakeLists.txt" >"$WORK/stubs.cmake"
  grep -qx 'ssf2t_defective_source()' "$WORK/stubs.cmake" || { echo "the helpers were not read"; return 1; }
  cmake -P "$WORK/stubs.cmake"
}
accepted 'CMake helpers defined before their first call' helpers_in_order

if [ -n "$DEFECT" ]; then
  if [ "$(printf '%s\n' "${FAILED[@]:-}" | sort)" = "$(printf '%s\n' "${BROKEN[@]}" | sort)" ]; then echo "the defect is detected"; exit 0; fi
  echo "FAIL: the defect was not detected exactly; it must break: ${BROKEN[*]}"
  exit 1
fi
echo "$CASES cases, ${#FAILED[@]} failures"
[ "${#FAILED[@]}" = 0 ]
