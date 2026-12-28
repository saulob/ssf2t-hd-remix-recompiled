#!/usr/bin/env bash
# Builds the ReXGlue libraries of one configuration from the pinned source with this project's patches and installs them,
# with the SDK headers the patches change, into an extracted linux-amd64 SDK folder. patches/rexglue-sdk/baseline.env
# names the version, commit, libraries and hashes. Build on Ubuntu 20.04: the libraries must not need a glibc newer than
# MAX_GLIBC.
#
#   tools/build-patched-rexruntime.sh SDK_DIR [WORK_DIR] [--config CONFIG]   build and install (network needed the first time)
#   tools/build-patched-rexruntime.sh --check SDK_DIR [--config CONFIG] [--staged DIR]   verify only
#   tools/build-patched-rexruntime.sh --list                print the patches applied here, in order
#   tools/build-patched-rexruntime.sh --files [--config CONFIG]   print the libraries and headers a patched install holds
#   tools/build-patched-rexruntime.sh --clean-staged DIR [--config CONFIG]   remove the libraries of other configurations
#                                                           and of ReXGlue 0.10 from a CMake build folder
#   tools/build-patched-rexruntime.sh --record SDK_DIR [--config CONFIG]   write the record of the installed files (the last
#                                                           step of an install; the tests use it on fixtures)
#
# CONFIG is Debug, RelWithDebInfo or Release (default). Every configuration needs the patched build, because the program
# compiles against the patched headers. --check verifies the libraries in SDK_DIR and, with --staged, that DIR holds
# exactly the SDK's libraries of CONFIG. WORK_DIR holds the fetched source and its build (default: tools/rexglue-stack.sh,
# rexglue_sdk_source). Needs git, clang-20, clang++-20, GCC 13's libstdc++, cmake 3.25+, ninja and binutils.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# shellcheck source=rexglue-stack.sh
. "$ROOT/tools/rexglue-stack.sh"
PATCH_DIR="$ROOT/patches/rexglue-sdk"
BASELINE="$PATCH_DIR/baseline.env"
# How the patched files are built; part of the record, so changing them invalidates the installed files.
CC=clang-20
CXX=clang++-20
BUILD_FLAGS=-march=x86-64-v2
LINK_RPATH='$ORIGIN:$ORIGIN/../lib'
MAX_GLIBC=2.31
# The stock package pins the program to these C++ headers; libraries built with others would not match it.
LIBSTDCXX_RELEASE=13
GCC_INSTALL_DIR="/usr/lib/gcc/x86_64-linux-gnu/$LIBSTDCXX_RELEASE"
SYSTEM_NEEDED=' libc.so.6 libm.so.6 libdl.so.2 libpthread.so.0 librt.so.1 libstdc++.so.6 libgcc_s.so.1 ld-linux-x86-64.so.2 libX11.so.6 libX11-xcb.so.1 libxcb.so.1 libwayland-client.so.0 '
# The modules the host loads by name export this.
PROVIDER_ENTRY_POINT=ReXCreateInterface

fail() { echo "ERROR: $*" >&2; exit 1; }
sha() { sha256sum "$1" | cut -d' ' -f1; }
text_sha() { sha256sum | cut -d' ' -f1; }
baseline() { rexglue_baseline "$BASELINE" "$1"; }
[ -f "$BASELINE" ] || fail "missing $BASELINE"
SDK_VERSION="$(baseline SDK_VERSION)"
SDK_TAG="$(baseline SDK_TAG)"
SDK_COMMIT="$(baseline SDK_COMMIT)"
SDK_REPO="$(baseline SDK_REPO)"
[ -n "$SDK_VERSION" ] && [ -n "$SDK_TAG" ] && [ -n "$SDK_COMMIT" ] && [ -n "$SDK_REPO" ] || fail "$BASELINE lacks the SDK pin"

# The patches in the order they are applied: NNNN-name.patch applies everywhere, NNNN-name.windows.patch only on
# Windows and NNNN-name.linux.patch only here. Sorted by name; the numbers are unique, so the order is unambiguous.
PATCHES=()
collect_patches() {
  local file name number
  local -A numbers=()
  local -a names=()
  for file in "$PATCH_DIR"/*; do
    name="${file##*/}"
    [ "$name" != baseline.env ] || continue
    [[ "$name" =~ ^([0-9]{4})-[a-z0-9]+(-[a-z0-9]+)*(\.(windows|linux))?\.patch$ ]] ||
      fail "patches/rexglue-sdk/$name is not named NNNN-name[.windows|.linux].patch"
    number="${BASH_REMATCH[1]}"
    [ -z "${numbers[$number]:-}" ] ||
      fail "patches/rexglue-sdk/$name and ${numbers[$number]} share the number $number"
    numbers[$number]="$name"
    case "$name" in *.windows.patch) ;; *) names+=("$name") ;; esac
  done
  [ "${#names[@]}" -gt 0 ] || fail "no patches in patches/rexglue-sdk"
  mapfile -t PATCHES < <(printf '%s\n' "${names[@]}" | LC_ALL=C sort)
}
collect_patches

is_patched_lib() {  # leaf: a patched build must change this library
  local module suffix
  suffix="$(rexglue_suffix "$CONFIG")"
  for module in $(baseline SDK_LINUX_PATCHED_MODULES | tr ',' ' '); do [ "lib/lib$module$suffix.so" != "$1" ] || return 0; done
  return 1
}
runtime_libs() {  # the libraries of CONFIG, as paths in the SDK folder
  local static suffix
  suffix="$(rexglue_suffix "$CONFIG")"
  rexglue_staged_names "$BASELINE" "$CONFIG" | sed 's|^|lib/|'
  for static in $(baseline SDK_LINUX_STATIC_LIBS | tr ',' ' '); do echo "lib/lib$static$suffix.a"; done
}
build_targets() { echo "$(baseline SDK_LINUX_MODULES),$(baseline SDK_LINUX_STATIC_LIBS)" | tr ',' '\n' | sed 's/^SDL3$/SDL3-shared/'; }
runtime_headers() {  # the SDK headers the patches add or change
  (cd "$PATCH_DIR" && sed -n 's|^diff --git a/\(include/rex/[^ ]*\) b/.*|\1|p' "${PATCHES[@]}") | LC_ALL=C sort -u
}
stock_sha() { baseline "SHA256_$1" | tr 'A-F' 'a-f'; }
stamp_file() { echo "$1/rexruntime-patch-$CONFIG.txt"; }

runtime_inputs() {  # everything the installed files are built from, as name=value lines
  grep -v '^#' "$BASELINE" | tr -d '\r' | sed '/^$/d; s/^/baseline./' | LC_ALL=C sort
  echo "platform=linux"
  echo "config=$CONFIG"
  echo "compiler=$("$CXX" --version | sed -n 1p)"
  echo "build.flags=$BUILD_FLAGS"
  echo "build.rpath=$LINK_RPATH"
  echo "build.max_glibc=$MAX_GLIBC"
  echo "build.libstdcxx=$LIBSTDCXX_RELEASE"
  echo "build.targets=$(build_targets | tr '\n' ',')"
  (cd "$PATCH_DIR" && sha256sum "${PATCHES[@]}") | sed 's/^\([0-9a-f]*\) [ *]\(.*\)$/patch.\2=\1/'
}

write_stamp() {  # SDK_DIR
  local inputs leaf
  inputs="$(runtime_inputs)"
  {
    echo "inputs_sha256=$(text_sha <<<"$inputs")"
    sed 's/^/input /' <<<"$inputs"
    for leaf in $(runtime_libs) $(runtime_headers); do echo "file $(sha "$1/$leaf")  $leaf"; done
  } >"$(stamp_file "$1")"
}

# The stock archive holds the other names of SDL3 as copies, and CMake links the versioned one.
sdl3_name() { echo "libSDL3$(rexglue_suffix "$CONFIG").so.0"; }
sdl3_aliases() {  # SDK_DIR
  local suffix path
  suffix="$(rexglue_suffix "$CONFIG")"
  for path in "$1/lib/libSDL3$suffix.so" "$1/lib/libSDL3$suffix.so.0".*; do
    if [ -e "$path" ] || [ -L "$path" ]; then echo "$path"; fi
  done
}

check_runtime() {  # SDK_DIR: prints the problems found; the status is 1 when there are any
  local sdk="$1" stamp problems leaf actual inputs old alias line
  local -A recorded=()
  problems="$(rexglue_sdk_problems "$sdk" "$BASELINE")"
  if [ -n "$problems" ]; then sed 's/^/  /' <<<"$problems" >&2; return 1; fi
  command -v "$CXX" >/dev/null || { echo "  $CXX not found" >&2; return 1; }
  problems=0
  problem() { echo "  $*" >&2; problems=1; }
  stamp="$(stamp_file "$sdk")"
  if [ -f "$stamp" ]; then
    inputs="$(runtime_inputs)"
    old="$(sed -n 's/^input //p' "$stamp")"
    while read -r line actual leaf; do [ "$line" != file ] || recorded[$leaf]="$actual"; done <"$stamp"
    if [ "$(sed -n 's/^inputs_sha256=//p' "$stamp")" != "$(text_sha <<<"$old")" ]; then problem "${stamp##*/} is damaged"
    elif [ "$old" != "$inputs" ]; then
      problem "libraries were built from other inputs than the current ones ($(diff <(echo "$old") <(echo "$inputs") | sed -n 's/^[<>] \([^=]*\)=.*/\1/p' | sort -u | sed -n 1,6p | tr '\n' ' '))"
    fi
  else
    problem "${stamp##*/} is missing: the $CONFIG libraries are not built from patches/rexglue-sdk yet"
  fi
  for leaf in $(runtime_libs) $(runtime_headers); do
    [ -f "$sdk/$leaf" ] || { problem "missing: $leaf"; continue; }
    actual="$(sha "$sdk/$leaf")"
    if is_patched_lib "$leaf" && [ "$actual" = "$(stock_sha "$leaf")" ]; then problem "$leaf is the stock ReXGlue release file"; continue; fi
    [ -f "$stamp" ] || continue
    if [ -z "${recorded[$leaf]:-}" ]; then problem "$leaf is not in ${stamp##*/}"
    elif [ "${recorded[$leaf]}" != "$actual" ]; then problem "$leaf does not match the patched build"; fi
  done
  [ ! -f "$stamp" ] || for alias in $(sdl3_aliases "$sdk"); do
    cmp -s "$sdk/lib/$(sdl3_name)" "$alias" || problem "${alias#"$sdk"/} is not the rebuilt $(sdl3_name)"
  done
  return "$problems"
}

check_staged() {  # SDK_DIR DIR
  local name problems=0
  for name in $(rexglue_staged_names "$BASELINE" "$CONFIG"); do
    if [ ! -f "$2/$name" ]; then
      echo "  $name is not next to the program in $2" >&2
      problems=1
    elif ! cmp -s "$1/lib/$name" "$2/$name"; then
      echo "  $name next to the program is not the one in $1" >&2
      problems=1
    fi
  done
  for name in $(rexglue_foreign_names "$BASELINE" "$CONFIG"); do
    [ ! -e "$2/$name" ] || { echo "  $name in $2 does not belong to the $CONFIG runtime" >&2; problems=1; }
  done
  return "$problems"
}

CONFIG=Release
MODE=build
case "${1:-}" in
  --list) printf '%s\n' "${PATCHES[@]}"; exit 0 ;;
  --files | --check | --record | --clean-staged) MODE="${1#--}"; shift ;;
esac
STAGED=""
ARGS=()
while [ $# -gt 0 ]; do
  case "$1" in
    --config) [ $# -ge 2 ] || fail "--config needs a configuration"; CONFIG="$2"; shift ;;
    --staged) [ $# -ge 2 ] || fail "--staged needs a folder"; STAGED="$2"; shift ;;
    -*) fail "unexpected argument $1" ;;
    *) ARGS+=("$1") ;;
  esac
  shift
done
rexglue_suffix "$CONFIG" >/dev/null || exit 1

if [ "$MODE" = files ]; then
  runtime_libs
  runtime_headers
  exit 0
fi

SDK="${ARGS[0]:-}"
[ -n "$SDK" ] || fail "usage: $0 [--check | --record | --clean-staged] DIR [WORK_DIR] [--config CONFIG] [--staged DIR]"

if [ "$MODE" = clean-staged ]; then
  [ -d "$SDK" ] || exit 0
  DIR="$(realpath -e -- "$SDK")"
  for name in $(rexglue_foreign_names "$BASELINE" "$CONFIG"); do
    [ -e "$DIR/$name" ] || [ -L "$DIR/$name" ] || continue
    [ -f "$DIR/CMakeCache.txt" ] || fail "refusing to remove runtime libraries: $DIR is not a CMake build folder"
    [ ! -d "$DIR/$name" ] || fail "refusing to remove $DIR/$name, which is a folder"
    rm -f -- "${DIR:?}/${name:?}"
    echo "Removed $name, which does not belong to the $CONFIG runtime"
  done
  exit 0
fi

if [ "$MODE" = check ]; then
  problems=0
  check_runtime "$SDK" || problems=1
  if [ -n "$STAGED" ]; then check_staged "$SDK" "$STAGED" || problems=1; fi
  [ "$problems" = 0 ] ||
    fail "$SDK or the build folder does not hold this branch's ReXGlue runtime ($CONFIG); run tools/build.sh, or tools/build-patched-rexruntime.sh $SDK --config $CONFIG"
  echo "ReXGlue patches: current (ReXGlue $SDK_VERSION $CONFIG, ${#PATCHES[@]} patches, fingerprint $(sed -n 's/^inputs_sha256=//p' "$(stamp_file "$SDK")" | cut -c1-12))"
  exit 0
fi

if [ "$MODE" = record ]; then
  write_stamp "$SDK"
  exit 0
fi

problems="$(rexglue_sdk_problems "$SDK" "$BASELINE")"
[ -z "$problems" ] || fail "$problems"
for tool in git "$CC" "$CXX" cmake ninja sha256sum readelf nm; do
  command -v "$tool" >/dev/null || fail "$tool not found"
done
[ -f "$GCC_INSTALL_DIR/crtbeginS.o" ] && [ -d "/usr/include/c++/$LIBSTDCXX_RELEASE" ] ||
  fail "GCC $LIBSTDCXX_RELEASE's C++ library is not installed: tools/setup-linux-build-env.sh installs g++-$LIBSTDCXX_RELEASE and libstdc++-$LIBSTDCXX_RELEASE-dev"
SRC="$(rexglue_sdk_source "$ROOT" "$BASELINE" "${ARGS[1]:-}")" || exit 1

if check_runtime "$SDK" 2>/dev/null; then
  echo "ReXGlue patches: current ($CONFIG, ${#PATCHES[@]} patches); nothing to build"
  exit 0
fi

# ---- Source ----------------------------------------------------------------------------------------------------------

# Records the applied patches and the content they produced, so a patched tree is left alone and its objects stay valid.
SERIES_FILE="$SRC/out/ssf2t-patch-series.linux.stamp"
changed_files() {  # the files of SRC and its submodules that differ from the pinned commit, outside out/
  local folder file
  { echo "$SRC"; git -C "$SRC" submodule foreach --quiet --recursive 'echo "$toplevel/$sm_path"' 2>/dev/null; } |
    while IFS= read -r folder; do
      git -C "$folder" ls-files -m -d -o --exclude-standard -z 2>/dev/null | while IFS= read -r -d '' file; do
        case "$file" in out/*) continue ;; esac
        # git lists a changed submodule as a modified file; its own files are listed in its folder.
        if [ -f "$folder/$file" ]; then echo "$folder/$file $(sha "$folder/$file")"
        elif [ ! -e "$folder/$file" ]; then echo "$folder/$file deleted"; fi
      done
    done | LC_ALL=C sort
}
moved_submodules() {
  local status
  status="$(git -C "$SRC" submodule status --recursive 2>/dev/null)" || { echo "the submodules cannot be read"; return 0; }
  sed -nE 's/^[-+U][^ ]+ ([^ ]+).*/\1/p' <<<"$status"
}
series_state() {
  { echo "$SDK_COMMIT"; (cd "$PATCH_DIR" && sha256sum "${PATCHES[@]}"); changed_files; moved_submodules; } | text_sha
}

if [ ! -d "$SRC/.git" ]; then
  [ ! -e "$SRC" ] || [ -z "$(ls -A "$SRC")" ] || fail "$SRC is not empty and is not a git checkout; nothing was changed"
  echo "== Fetching ReXGlue $SDK_TAG from $SDK_REPO (network) into $SRC"
  mkdir -p "$(dirname "$SRC")"
  git clone --branch "$SDK_TAG" --depth 1 --recurse-submodules --shallow-submodules --jobs 8 "$SDK_REPO" "$SRC"
fi
COMMIT="$(git -C "$SRC" rev-parse HEAD)"
[ "$COMMIT" = "$SDK_COMMIT" ] || fail "$SRC is at $COMMIT; expected $SDK_TAG $SDK_COMMIT. Nothing was changed"

if [ -f "$SERIES_FILE" ] && [ "$(cat "$SERIES_FILE")" = "$(series_state)" ]; then
  echo "== The ReXGlue source already has the ${#PATCHES[@]} patches applied"
else
  # The reset discards changes, so it only runs on a tree this script prepared before.
  if [ ! -f "$SERIES_FILE" ] && [ -n "$(changed_files)$(moved_submodules)" ]; then
    fail "$SRC has local changes and was not prepared by this script; nothing was changed. Move or remove it"
  fi
  echo "== Patch (${#PATCHES[@]} patches)"
  mkdir -p "$SRC/out"
  echo incomplete >"$SERIES_FILE"
  git -C "$SRC" checkout -- .
  # Some patches change files of the SDL3 submodule, which the checkout above does not reset.
  git -C "$SRC" submodule --quiet update --init --recursive --force --depth 1
  git -C "$SRC" submodule foreach --quiet --recursive 'git clean -fdq'
  git -C "$SRC" clean -fdq -e out
  [ -z "$(moved_submodules)" ] || fail "$SRC does not hold the submodules ReXGlue $SDK_TAG pins: $(moved_submodules | tr '\n' ' ')"
  for name in "${PATCHES[@]}"; do
    git -C "$SRC" apply --check "$PATCH_DIR/$name" || fail "$name no longer applies to ReXGlue $SDK_TAG"
    git -C "$SRC" apply "$PATCH_DIR/$name"
  done
  series_state >"$SERIES_FILE"
fi

# ---- Build -----------------------------------------------------------------------------------------------------------

echo "== Build the ReXGlue runtime ($CONFIG)"
# -ffile-prefix-map keeps the build folder out of the libraries' log strings; the RUNPATH is the stock libraries'
# instead of the build folder and the empty entries CMake would add.
FLAGS="$BUILD_FLAGS -ffile-prefix-map=$SRC=."
mapfile -t TARGETS < <(build_targets)
(
  cd "$SRC"
  cmake --preset linux-amd64 "-DCMAKE_C_COMPILER=$CC" "-DCMAKE_CXX_COMPILER=$CXX" \
    "-DCMAKE_C_FLAGS=$FLAGS" "-DCMAKE_CXX_FLAGS=$FLAGS" -DCMAKE_SKIP_RPATH=ON -DREXGLUE_BUILD_TESTS=OFF \
    "-DREXGLUE_GCC_INSTALL_DIR=$GCC_INSTALL_DIR" -DCMAKE_EXE_LINKER_FLAGS=-pthread \
    "-DCMAKE_SHARED_LINKER_FLAGS=-pthread -Wl,-rpath,'$LINK_RPATH'" >/dev/null
  rexglue_check_source_version "$BASELINE" out/build/linux-amd64
  cmake --build out/build/linux-amd64 --config "$CONFIG" --target "${TARGETS[@]}" --parallel
)
grep -q "^set(REXGLUE_LIBSTDCXX_RELEASE \"$LIBSTDCXX_RELEASE\")" "$SRC/out/build/linux-amd64/rexglueConfig.cmake" ||
  fail "the ReXGlue build did not use libstdc++ $LIBSTDCXX_RELEASE"

highest_glibc() {  # FILE: the newest glibc version the file requires, empty if none
  { readelf -V -W "$1" | grep -oE 'Name: GLIBC_[0-9]+(\.[0-9]+)*' || true; } | sed 's/^Name: GLIBC_//' | sort -V | tail -1
}
built_file() { echo "$SRC/out/linux-amd64/$CONFIG/$(basename "$1")"; }
ALLOWED="$SYSTEM_NEEDED$(rexglue_staged_names "$BASELINE" "$CONFIG" | tr '\n' ' ')"
for leaf in $(runtime_libs); do
  BUILT="$(built_file "$leaf")"
  name="$(basename "$leaf")"
  [ -f "$BUILT" ] || fail "ReXGlue build output is missing $BUILT"
  ! is_patched_lib "$leaf" || [ "$(sha "$BUILT")" != "$(stock_sha "$leaf")" ] || fail "$name came out identical to the stock release; the patches were not built in"
  case "$leaf" in *.a) continue ;; esac
  # Debug information names the source folder; only the Release files are packaged.
  if [ "$CONFIG" = Release ]; then
    for path in "$SRC" "$SDK" "$ROOT"; do
      ! grep -qaF "$path" "$BUILT" || fail "$name embeds a local folder ($path)"
    done
  fi
  GLIBC="$(highest_glibc "$BUILT")"
  [ "$(printf '%s\n%s\n' "${GLIBC:-0}" "$MAX_GLIBC" | sort -V | tail -1)" = "$MAX_GLIBC" ] ||
    fail "$name needs GLIBC_$GLIBC; the baseline is glibc $MAX_GLIBC (build on Ubuntu 20.04)"
  DYNAMIC="$(readelf -d "$BUILT" 2>/dev/null)"
  grep -qF "[$LINK_RPATH]" <<<"$DYNAMIC" || fail "$name does not have the RUNPATH $LINK_RPATH"
  for needed in $(sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' <<<"$DYNAMIC"); do
    case "$ALLOWED" in *" $needed "*) ;; *) fail "$name needs $needed, which is neither a ReXGlue library nor an expected system library" ;; esac
  done
  case "$name" in
    librex*-*)
      EXPORTS="$(nm -D --defined-only "$BUILT" | awk '{print $3}')"
      grep -qx "$PROVIDER_ENTRY_POINT" <<<"$EXPORTS" || fail "$name does not export $PROVIDER_ENTRY_POINT" ;;
  esac
  echo "  $name: GLIBC_${GLIBC:-none}"
done
for leaf in $(runtime_headers); do [ -f "$SRC/$leaf" ] || fail "the patched source has no $leaf"; done

# ---- Install ---------------------------------------------------------------------------------------------------------

STAMP="$(stamp_file "$SDK")"
[ ! -f "$STAMP" ] || rm -f -- "${STAMP:?}"
install_file() {  # SOURCE TARGET: an identical file keeps its time, so nothing that depends on it is rebuilt
  if [ -f "$2" ] && [ ! -L "$2" ] && cmp -s "$1" "$2"; then return 0; fi
  mkdir -p "$(dirname "$2")"
  cp --remove-destination "$1" "$2"
}
for leaf in $(runtime_libs); do install_file "$(built_file "$leaf")" "$SDK/$leaf"; done
for alias in $(sdl3_aliases "$SDK"); do ln -sf "$(sdl3_name)" "$alias"; done
for leaf in $(runtime_headers); do install_file "$SRC/$leaf" "$SDK/$leaf"; done
write_stamp "$SDK"
check_runtime "$SDK" || fail "the installed libraries failed their own check"
echo "Patched ReXGlue runtime installed ($CONFIG, ${#PATCHES[@]} patches)"
