#!/usr/bin/env bash
# Builds the Linux x86_64 Release and packages dist/SSF2THDRemix-v<version>-x86_64.AppImage.
# Local only: nothing is published, tagged or uploaded. Run on Linux or WSL.
#
#   tools/package-linux.sh            incremental Release build, then package
#   tools/package-linux.sh --clean    clean Release build first
#   tools/package-linux.sh --out-dir DIR    write the AppImage, its .sha256 and the symbols to DIR instead of dist (test builds)
#   tools/package-linux.sh --verify-only FILE    check an existing AppImage against its .sha256, the reviewed runtime, the
#                             release policy and its .manifest; only reads it, nothing in it is started
#   tools/package-linux.sh --write-manifest FILE COMMIT    verify an AppImage made before manifests existed against the build
#                             folder it came from and against COMMIT, and write its .manifest
#
# A package in dist is only made from a commit: a source file that differs from HEAD in more than line endings stops the
# build. With --out-dir it goes on and says so. The .manifest names the commit, the runtime and every file with its SHA-256.
#
# The program's debug information goes to <out dir>/SSF2THDRemix-v<version>-x86_64-symbols/, which is not packaged.
#
# Needs clang-20, clang++-20, lld-20, cmake 3.25+, ninja, rsync, git, wget or curl, unzip or python3, binutils and the
# GCC 13+ C++ runtime. Release builds are made on Ubuntu 20.04 (tools/setup-linux-build-env.sh prepares one): the AppImage
# needs the build machine's glibc.
# The ReXGlue libraries are built from source with the project's patches
# (tools/build-patched-rexruntime.sh) the first time and whenever the patches change, which also needs network
# access and the packages tools/setup-linux-build-env.sh installs.
# The AppImage runtime (the part that mounts the AppImage before AppRun runs) is built from the pinned AppImage/type2-runtime
# source with the project's patch (tools/build-appimage-runtime.sh): that needs root or sudo, network access the first time,
# and is skipped while the pins and patches are unchanged.
# Needs generated/base and generated/tu from tools/codegen.ps1 (Windows); the freshness check (tools/check-guest-code.sh)
# reads only config/guest, and no game file is needed or packaged. assets/characters must hold the packages
# src/character/character_packages.h names.
set -euo pipefail
[[ -z ${UB_RUN_ID:-} && -x /opt/ubuntu-build/bin/ub-run ]] && exec /opt/ubuntu-build/bin/ub-run --project ssf2t --config release -- bash "$0" "$@"

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# On the Linux filesystem: much faster than a Windows drive under /mnt, and case-sensitive.
WORK="${SSF2T_WORK:-${UB_WORK:-$HOME/ssf2t-linux-build}}"
PRESET=linux-amd64-release
BIN="$WORK/out/build/$PRESET"
APPDIR="$WORK/AppDir"

BASELINE="$ROOT/patches/rexglue-sdk/baseline.env"

CLEAN=0
VERIFY_ONLY=""
MANIFEST_COMMIT=""
OUT_DIR="$ROOT/dist"
while [ $# -gt 0 ]; do
  case "$1" in
    --clean) CLEAN=1 ;;
    --out-dir) [ $# -ge 2 ] || { echo "--out-dir needs a folder" >&2; exit 2; }; OUT_DIR="$(realpath -m "$2")"; shift ;;
    --verify-only) [ $# -ge 2 ] || { echo "--verify-only needs a file" >&2; exit 2; }; VERIFY_ONLY="$(realpath "$2")"; shift ;;
    --write-manifest) [ $# -ge 3 ] || { echo "--write-manifest needs a file and a commit" >&2; exit 2; }
      VERIFY_ONLY="$(realpath "$2")"; MANIFEST_COMMIT="$3"; shift 2 ;;
    *) echo "Unknown option: $1" >&2; exit 2 ;;
  esac
  shift
done

fail() { echo "ERROR: $*" >&2; exit 1; }
. "$ROOT/tools/linux-policy.sh"
. "$ROOT/tools/linux-work.sh"
. "$ROOT/tools/package-verify.sh"
. "$ROOT/patches/appimage-runtime/baseline.env"
umask 022

VERSION="$(sed -nE 's/^[[:space:]]*project\([[:space:]]*ssf2t_hd_remix[[:space:]]+VERSION[[:space:]]+([0-9]+\.[0-9]+\.[0-9]+).*/\1/p' "$ROOT/CMakeLists.txt")"
[ -n "$VERSION" ] || fail "project VERSION not found in CMakeLists.txt"
policy_init "$ROOT"
NAME="SSF2THDRemix-v$VERSION-x86_64"

SOURCE_FILES=(CMakeLists.txt CMakePresets.json LICENSE tools/build-patched-rexruntime.sh tools/rexglue-stack.sh tools/check-guest-code.sh)
SOURCE_FOLDERS=(assets cmake config src packaging patches/rexglue-sdk patches/trg-launcher
  third_party/trg-launcher third_party/imgui-backends third_party/nanosvg third_party/tomlplusplus)
# Files git ignores: the character packages have a check of their own, and no build reads a note for tools.
NOT_COMMITTED='^assets/characters/[a-z0-9_]+\.bin$|(^|/)CLAUDE\.md$'

build_source_is() {  # commit
  check_build_source "$ROOT" "$WORK" "$1" "$NOT_COMMITTED" "${SOURCE_FILES[@]}" "${SOURCE_FOLDERS[@]}"
}

# The shipped libraries are the built ones with their symbol tables stripped (the debug sections stay out of the AppImage).
holds_built_libraries() {  # dir
  local lib stripped
  stripped="$(mktemp)"
  for lib in $RUNTIME_LIBS; do
    strip --strip-unneeded -o "$stripped" "$BIN/$lib"
    cmp -s "$stripped" "$1/$lib" || { rm -f "$stripped"; return 1; }
  done
  rm -f "$stripped"
}

holds_built_program() {  # dir
  local again status=0
  again="$(mktemp -d)"
  objcopy --only-keep-debug "$BIN/$BIN_NAME" "$again/$BIN_NAME.debug"
  objcopy --strip-debug --add-gnu-debuglink="$again/$BIN_NAME.debug" "$BIN/$BIN_NAME" "$again/$BIN_NAME"
  cmp -s "$again/$BIN_NAME" "$1/$BIN_NAME" || status=1
  rm -rf "$again"
  return $status
}

is_the_build() {  # folder
  same_components "$APPDIR" "$1" || fail "the AppImage does not hold the staged files"
  holds_built_libraries "$1/usr/bin" || fail "the AppImage does not hold the built runtime"
  holds_built_program "$1/usr/bin" || fail "the AppImage does not hold the built program"
}

if [ -n "$VERIFY_ONLY" ]; then
  [ -f "$VERIFY_ONLY" ] || fail "missing $VERIFY_ONLY"
  [ "$(basename "$VERIFY_ONLY")" = "$NAME.AppImage" ] || fail "$VERIFY_ONLY is not the package of version $VERSION ($NAME.AppImage)"
  command -v unsquashfs >/dev/null || fail "unsquashfs not found (squashfs-tools)"
  TMP="$(mktemp -d)"
  trap 'rm -rf "$TMP"' EXIT
  MANIFEST="${VERIFY_ONLY%.AppImage}.manifest"
  check_image_sum "$VERIFY_ONLY" || fail "$VERIFY_ONLY is not the published file"
  verify_image "$VERIFY_ONLY" "$TMP/AppDir" "$RUNTIME_SHA256" "$ROOT" "$WORK" "$HOME"
  if [ -n "$MANIFEST_COMMIT" ]; then
    COMMIT="$(git -C "$ROOT" rev-parse --verify "$MANIFEST_COMMIT^{commit}")" || fail "unknown commit $MANIFEST_COMMIT"
    build_source_is "$COMMIT" || fail "the build folder does not hold the sources of $MANIFEST_COMMIT"
    bash "$ROOT/tools/check-guest-code.sh" "$WORK" --all || fail "the build folder does not hold the current game code"
    is_the_build "$TMP/AppDir"
    write_manifest "$MANIFEST" "$VERIFY_ONLY" "$TMP/AppDir" "$COMMIT" "$RUNTIME_SHA256"
  fi
  if [ -f "$MANIFEST" ]; then
    check_manifest "$MANIFEST" "$VERIFY_ONLY" "$TMP/AppDir" || fail "$VERIFY_ONLY is not the package that was built"
    echo "  manifest: $MANIFEST ($(sed -n 's/^source /source /p' "$MANIFEST"))"
  else
    echo "  no manifest beside it"
  fi
  echo "Verified $VERIFY_ONLY (read only, nothing in it was started)"
  exit 0
fi

echo "Super Street Fighter II Turbo HD Remix PC port $VERSION - Linux AppImage (local only)"
COMMIT="$(git -C "$ROOT" rev-parse HEAD 2>/dev/null || true)"
TEST_BUILD=0
[ "$(realpath -m "$OUT_DIR")" = "$(realpath -m "$ROOT/dist")" ] || TEST_BUILD=1
[ -n "$COMMIT" ] || [ "$TEST_BUILD" = 1 ] || fail "a release needs the git repository it is built from"

echo "== Tools"
for tool in clang-20 clang++-20 ld.lld-20 cmake ninja rsync sha256sum objcopy strip readelf objdump unsquashfs git tar; do
  command -v "$tool" >/dev/null || fail "$tool not found"
done
command -v wget >/dev/null || command -v curl >/dev/null || fail "wget or curl not found"
command -v unzip >/dev/null || command -v python3 >/dev/null || fail "unzip or python3 not found"
clang++-20 --version | sed -n 1p
cmake --version | sed -n 1p
HOST_GLIBC="$(getconf GNU_LIBC_VERSION | cut -d' ' -f2)"
echo "glibc $HOST_GLIBC"
[ "$(printf '%s\n' "$MAX_GLIBC" "$HOST_GLIBC" | sort -V | tail -1)" = "$MAX_GLIBC" ] ||
  fail "this machine has glibc $HOST_GLIBC; release builds need Ubuntu 20.04 (glibc $MAX_GLIBC), see tools/setup-linux-build-env.sh"

echo "== Inputs"
[ -f "$ROOT/third_party/trg-launcher/CMakeLists.txt" ] || fail "third_party/trg-launcher is empty"
check_character_packages "$ROOT/assets/characters" "$CHARACTER_TABLE" ||
  fail "assets/characters does not hold the packages src/character/character_packages.h names"
bash "$ROOT/tools/check-guest-code.sh" "$ROOT" --all || fail "generated/base and generated/tu are not current (run tools/codegen.ps1 on Windows first)"

echo "== Source -> $WORK"
mkdir -p "$WORK/third_party" "$WORK/tools"
for f in "${SOURCE_FILES[@]}"; do
  rsync -a "$ROOT/$f" "$WORK/$f"
done
for d in "${SOURCE_FOLDERS[@]}" tests generated; do
  mkdir -p "$WORK/$d"
  rsync -a --delete --exclude .git "$ROOT/$d/" "$WORK/$d/"
done
# A Windows checkout has CRLF sources; the TRG patches are applied with git apply and need matching endings.
find "$WORK/third_party/trg-launcher" "$WORK/patches/trg-launcher" -type f \
  \( -name '*.patch' -o -name '*.h' -o -name '*.cpp' -o -name '*.c' -o -name '*.txt' -o -name '*.cmake' \) \
  -exec sed -i 's/\r$//' {} +

SOURCE="${COMMIT:-unknown}"
if [ -z "$COMMIT" ] || ! build_source_is "$COMMIT"; then
  [ "$TEST_BUILD" = 1 ] || fail "the sources differ from commit ${COMMIT:0:7}: commit them, or use --out-dir for a test build"
  SOURCE="$SOURCE plus uncommitted changes"
fi
echo "Source: $SOURCE"

echo "== ReXGlue SDK $(rexglue_baseline "$BASELINE" SDK_VERSION) and patched libraries"
ensure_sdk "$ROOT" "$WORK" Release
PATCHED="$WORK/tools/build-patched-rexruntime.sh"

echo "== Build ($PRESET)"
[ "$CLEAN" = 1 ] && rm -rf "$BIN"
bash "$PATCHED" --clean-staged "$BIN" --config Release
FRESH=()
! cache_names_other_sdk "$BIN" "$SDK" || FRESH=(--fresh)
(cd "$WORK" && cmake --preset "$PRESET" ${FRESH[@]+"${FRESH[@]}"} -DSSF2T_TITLE_UPDATE_IMAGE=ON >/dev/null && cmake --build --preset "$PRESET")
for f in $BIN_NAME $RUNTIME_LIBS $BIN_NAME.toml assets/launcher/header-art.png assets/launcher/sponsor-heart.png; do
  [ -f "$BIN/$f" ] || fail "build output is missing $f"
done
bash "$PATCHED" --check "$SDK" --config Release --staged "$BIN" || fail "the build folder does not hold the patched ReXGlue libraries"

echo "== AppDir"
# Everything is made in $WORK and replaces what is in the output folder only after the last check.
MADE="$WORK/package"
rm -rf "$MADE"
mkdir -p "$MADE"
stage_appdir "$APPDIR" "$BIN" "$MADE/$NAME-symbols" "$WORK"
bash "$ROOT/tools/check-elf-abi.sh" "$APPDIR/usr/bin/$BIN_NAME" $(sed "s|^|$APPDIR/usr/bin/|" <<<"$RUNTIME_LIBS") ||
  fail "the program and the ReXGlue libraries were built with different C++ library headers"
holds_built_libraries "$APPDIR/usr/bin" || fail "the AppDir does not hold the patched ReXGlue libraries"

echo "== Release check"
scan_appdir "$APPDIR" AppDir "$ROOT" "$WORK" "$HOME"
check_character_packages "$APPDIR/usr/bin/assets/characters" "$CHARACTER_TABLE" || fail "the AppDir does not hold the character packages"

echo "== AppImage"
ensure_appimage_tools "$ROOT" "$WORK"
TOOL="$APPIMAGETOOL"
RUNTIME="$APPIMAGE_RUNTIME"
IMAGE="$MADE/$NAME.AppImage"
ARCH=x86_64 "$TOOL" --appimage-extract-and-run --no-appstream --runtime-file "$RUNTIME" "$APPDIR" "$IMAGE" >/dev/null
chmod 755 "$IMAGE"
bash "$ROOT/tools/build-appimage-runtime.sh" --check-image "$IMAGE"

echo "== Final AppImage check"
VERIFY="$(mktemp -d)"
trap 'rm -rf "$VERIFY"' EXIT
verify_image "$IMAGE" "$VERIFY/AppDir" "$RUNTIME_SHA256" "$ROOT" "$WORK" "$HOME"
is_the_build "$VERIFY/AppDir"
(cd "$MADE" && sha256sum "$NAME.AppImage" > "$NAME.sha256")
write_manifest "$MADE/$NAME.manifest" "$IMAGE" "$VERIFY/AppDir" "$SOURCE" "$RUNTIME_SHA256"

OUT="$OUT_DIR/$NAME.AppImage"
SYMBOLS="$OUT_DIR/$NAME-symbols"
mkdir -p "$OUT_DIR"
rm -rf "$SYMBOLS"
cp -r "$MADE/$NAME-symbols" "$SYMBOLS"
for file in AppImage sha256 manifest; do cp "$MADE/$NAME.$file" "$OUT_DIR/$NAME.$file"; done
check_image_sum "$OUT" || fail "$OUT is not the file that was checked"

echo
echo "===================================================="
echo " APPIMAGE READY (nothing was published)"
echo "===================================================="
echo "  AppImage: $OUT ($(du -h "$OUT" | cut -f1))"
echo "  SHA-256:  $(cut -d' ' -f1 "$OUT_DIR/$NAME.sha256")"
echo "  Manifest: $OUT_DIR/$NAME.manifest"
echo "  Symbols:  $SYMBOLS (not in the AppImage)"
echo "  Source:   $SOURCE"
echo "  Contents:"
echo "$EXPECTED" | sed 's/^/    /'
