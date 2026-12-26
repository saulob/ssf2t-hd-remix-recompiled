#!/usr/bin/env bash
# The Linux half of tools/test-rexglue-runtime.ps1: checks the rules of tools/rexglue-stack.sh,
# tools/build-patched-rexruntime.sh, tools/check-guest-code.sh and tools/check-elf-abi.sh on a small fixture repository
# in a scratch folder. Nothing is downloaded, and only two one-line libraries are built. Needs clang++-20, readelf and
# python3.
set -uo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "${WORK:?}"' EXIT
fail() { echo "ERROR: $*" >&2; exit 1; }
# shellcheck source=linux-work.sh
. "$REPO/tools/linux-work.sh"
unset SSF2T_SDK_SOURCE UB_PROJECT_CACHE

checks=0
failures=0
bad() { echo "  FAIL $1"; [ -z "${2:-}" ] || sed 's/^/    /' <<<"$2"; failures=$((failures + 1)); }
accepts() {  # what command...
  local what="$1" output
  shift
  checks=$((checks + 1))
  output="$("$@" 2>&1)" || bad "$what" "$output"
}
refuses() {  # what expected-text command...
  local what="$1" want="$2" output status
  shift 2
  checks=$((checks + 1))
  output="$("$@" 2>&1)"
  status=$?
  if [ "$status" = 0 ]; then bad "$what (it was accepted)" "$output"
  elif ! grep -qE -- "$want" <<<"$output"; then bad "$what (expected /$want/)" "$output"; fi
}
is() {  # what got want
  checks=$((checks + 1))
  [ "$2" = "$3" ] || bad "$1" "got: $2
want: $3"
}

# ---- Fixture: a repository with the real tools, a three-patch series and a baseline that hashes the fixture's files -------

ROOT="$WORK/repo"
STOCK="$WORK/stock/linux-amd64"
PATCHES="$ROOT/patches/rexglue-sdk"
BASELINE="$PATCHES/baseline.env"
REAL_BASELINE="$REPO/patches/rexglue-sdk/baseline.env"
VERSION="$(rexglue_baseline "$REAL_BASELINE" SDK_VERSION)"
COMMIT="$(rexglue_baseline "$REAL_BASELINE" SDK_COMMIT)"
PATCHED="$ROOT/tools/build-patched-rexruntime.sh"
SDK="$ROOT/tools/rexglue/$VERSION/linux-amd64"

write() { mkdir -p "$(dirname "$1")" && printf '%s\n' "$2" >"$1"; }
identity() {  # SDK_DIR PACKAGE [CONFIG] [HEADER]
  write "$1/lib/cmake/rexglue/rexglueConfigVersion.cmake" "set(PACKAGE_VERSION \"$2\")"
  write "$1/lib/cmake/rexglue/rexglueConfig.cmake" "set(REXGLUE_VERSION_STRING \"${3:-$2}\")"
  write "$1/include/rex/version.h" "#define REXGLUE_VERSION_STRING \"${4:-$2}\""
}
fixture_patch() {  # NAME HEADER
  write "$PATCHES/$1" "diff --git a/$2 b/$2
--- a/$2
+++ b/$2
@@ -1 +1 @@
-a
+b"
}

mkdir -p "$ROOT/tools" "$PATCHES"
cp "$REPO"/tools/{rexglue-stack,build-patched-rexruntime,check-guest-code}.sh "$ROOT/tools/"
while IFS= read -r line; do
  if [[ "$line" =~ ^SHA256_(lib/[^=]*\.(so(\.0)?|a))= ]]; then
    leaf="${BASH_REMATCH[1]}"
    write "$STOCK/$leaf" "stock $leaf"
    line="SHA256_$leaf=$(sha256sum "$STOCK/$leaf" | cut -d' ' -f1 | tr 'a-f' 'A-F')"
  fi
  printf '%s\n' "$line"
done < <(tr -d '\r' <"$REAL_BASELINE") >"$BASELINE"
identity "$STOCK" "$VERSION"
write "$STOCK/include/rex/common.h" stock
ZIP="$WORK/sdk.zip"
(cd "$WORK/stock" && python3 -I -m zipfile -c "$ZIP" linux-amd64) || fail "python3 cannot write the fixture archive"
sed -i "s/^SDK_LINUX_ZIP_SHA256=.*/SDK_LINUX_ZIP_SHA256=$(sha256sum "$ZIP" | cut -d' ' -f1 | tr 'a-f' 'A-F')/" "$BASELINE"
fixture_patch 0001-common.patch include/rex/common.h
fixture_patch 0002-windows-only.windows.patch include/rex/windows_only.h
fixture_patch 0003-linux-only.linux.patch include/rex/linux_only.h

install_runtime() {  # CONFIG: what a patched build leaves in the SDK folder
  local leaf
  for leaf in $(bash "$PATCHED" --files --config "$1"); do write "$SDK/$leaf" "patched $leaf"; done
  bash "$PATCHED" --record "$SDK" --config "$1"
}
check() { bash "$PATCHED" --check "$SDK" --config "${1:-Release}" "${@:2}"; }

# ---- The real baseline and series --------------------------------------------------------------------------------------

for config in Debug RelWithDebInfo Release; do
  names="$(rexglue_staged_names "$REAL_BASELINE" "$config")"
  suffix="$(rexglue_suffix "$config")"
  is "$config: no library is listed twice" "$(sort <<<"$names" | uniq -d)" ""
  for name in "librexkernel$suffix.so" "librexgpu-xenos-vulkan$suffix.so" "librexhid-sdl3$suffix.so" "libSDL3$suffix.so.0"; do
    accepts "$config: $name is part of the runtime" grep -qxF "$name" <<<"$names"
  done
  is "$config: no ReXGlue 0.10 or D3D12 library is part of the runtime" "$(grep -E 'rexruntime|rexgpu-xenos(d|rd)?\.so|d3d12' <<<"$names")" ""
  for name in $names; do
    is "$config: baseline.env has the stock hash of $name" "$(rexglue_baseline "$REAL_BASELINE" "SHA256_lib/$name" | grep -cE '^[0-9A-F]{64}$')" 1
  done
done
is "TracyClient is not part of a Release" "$(rexglue_staged_names "$REAL_BASELINE" Release | grep -c Tracy)" 0
series="$(bash "$REPO/tools/build-patched-rexruntime.sh" --list)"
is "the series skips the Windows patches and nothing else" "$series" \
  "$(cd "$REPO/patches/rexglue-sdk" && printf '%s\n' *.patch | grep -v '\.windows\.patch$' | LC_ALL=C sort)"
is "docs/rexglue-runtime-patch.md counts the Linux patches" "$(wc -l <<<"$series")" \
  "$(sed -nE 's/.*There are [0-9]+: [0-9]+ apply on Windows and ([0-9]+) on Linux\..*/\1/p' "$REPO/docs/rexglue-runtime-patch.md" | tr -d '\r')"

# ---- Series rules ------------------------------------------------------------------------------------------------------

is "the Linux series is filtered and ordered" "$(bash "$PATCHED" --list | tr '\n' ' ')" "0001-common.patch 0003-linux-only.linux.patch "
is "the installed headers are the ones this platform's patches change" "$(bash "$PATCHED" --files | grep '^include/' | tr '\n' ' ')" \
  "include/rex/common.h include/rex/linux_only.h "
fixture_patch 0003-duplicate.patch include/rex/x.h
refuses "two patches with one number are refused" "share the number 0003" bash "$PATCHED" --list
rm -f "$PATCHES/0003-duplicate.patch"
fixture_patch 0004-name.macos.patch include/rex/x.h
refuses "an unknown platform suffix is refused" "is not named NNNN-name" bash "$PATCHED" --list
rm -f "$PATCHES/0004-name.macos.patch"
refuses "an unknown configuration is refused" "unknown configuration" bash "$PATCHED" --files --config Profile

# ---- SDK folder --------------------------------------------------------------------------------------------------------

refuses "a missing SDK folder is reported" "is not in" check
prepare() ( rexglue_prepare_sdk "$ROOT" "$BASELINE" "$1" )
cp "$ZIP" "$WORK/other.zip" && printf x >>"$WORK/other.zip"
refuses "an archive with another hash is refused" "does not match its pinned SHA-256" prepare "$WORK/other.zip"
accepts "the SDK is extracted from the pinned archive" prepare "$ZIP"
is "the SDK folder is named after its version" "$(rexglue_sdk_dir "$ROOT" "$BASELINE")" "$SDK"
is "no half-extracted folder is left" "$(find "$ROOT/tools/rexglue" -name '.extract-*' | wc -l)" 0
identity_case() {  # what expected versions...
  identity "$SDK" "${@:3}"
  refuses "$1 is refused" "$2" check
  refuses "$1 stops the preparation" "$2" prepare "$ZIP"
  identity "$SDK" "$VERSION"
}
identity_case "an SDK of another release" "wrong ReXGlue version: .* holds 0\.10\.0" 0.10.0
identity_case "the SDK of the release before" "wrong ReXGlue version: .* holds 0\.15\.0" 0.15.0
identity_case "a 0.15 header beside the pinned package" "mixed ReXGlue versions" "$VERSION" "$VERSION" 0.15.0
identity_case "a 0.15 package file beside the pinned headers" "mixed ReXGlue versions" 0.15.0 "$VERSION" "$VERSION"
identity_case "a 0.10 header beside the pinned package" "mixed ReXGlue versions" "$VERSION" "$VERSION" 0.10.0
identity_case "a 0.10 package file beside the pinned headers" "mixed ReXGlue versions" 0.10.0 "$VERSION" "$VERSION"
for name in librexruntime.so librexgpu-xenos.so; do
  write "$SDK/lib/$name" old
  refuses "$name in the SDK is refused" "$name belongs to ReXGlue 0\.10" check
  rm -f "$SDK/lib/$name"
done

# ---- Installed runtime -------------------------------------------------------------------------------------------------

for config in Debug RelWithDebInfo Release; do
  refuses "$config: a stock SDK is refused" "rexruntime-patch-$config\.txt is missing" check "$config"
  refuses "$config: stock libraries are named" "librexkernel$(rexglue_suffix "$config")\.so is the stock ReXGlue release file" check "$config"
  install_runtime "$config"
  accepts "$config: a complete patched runtime is accepted" check "$config"
done
accepts "each configuration has its own record" check Debug
for leaf in lib/librexkernel.so lib/librexgpu-xenos-vulkan.so lib/libSDL3.so.0 lib/libtlsf.a include/rex/common.h; do
  mv "$SDK/$leaf" "$WORK/kept"
  refuses "a runtime without $leaf is incomplete" "missing: $leaf" check
  write "$SDK/$leaf" other
  refuses "another build's $leaf is refused" "$leaf does not match the patched build" check
  mv "$WORK/kept" "$SDK/$leaf"
done
cp "$STOCK/lib/librexkernel.so" "$SDK/lib/librexkernel.so"
refuses "one stock library in a patched runtime is refused" "librexkernel\.so is the stock ReXGlue release file" check
install_runtime Release
write "$SDK/lib/libSDL3.so" stock
refuses "a stale SDL3 alias is refused" "libSDL3\.so is not the rebuilt libSDL3\.so\.0" check
ln -sf libSDL3.so.0 "$SDK/lib/libSDL3.so"
accepts "an SDL3 link to the rebuilt library is accepted" check
echo >>"$PATCHES/0001-common.patch"
refuses "an edited patch makes the runtime stale" "other inputs .*patch\.0001-common\.patch" check
fixture_patch 0001-common.patch include/rex/common.h
echo >>"$PATCHES/0002-windows-only.windows.patch"
accepts "a Windows patch leaves the Linux runtime current" check
fixture_patch 0004-new.linux.patch include/rex/common.h
refuses "a new patch makes the runtime stale" "patch\.0004-new\.linux\.patch" check
rm -f "$PATCHES/0004-new.linux.patch"
cp "$SDK/rexruntime-patch-Release.txt" "$WORK/record"
sed -i 's/^input platform=linux/input platform=windows/' "$SDK/rexruntime-patch-Release.txt"
refuses "an edited record is refused" "is damaged" check
cp "$WORK/record" "$SDK/rexruntime-patch-Release.txt"
accepts "the restored record is accepted" check

# ---- Build folder ------------------------------------------------------------------------------------------------------

BUILD="$ROOT/out/build/release"
mkdir -p "$BUILD"
for name in $(rexglue_staged_names "$BASELINE" Release); do cp "$SDK/lib/$name" "$BUILD/"; done
accepts "a complete build folder is accepted" check Release --staged "$BUILD"
rm -f "$BUILD/librexui-sdl3.so"
refuses "a missing library is reported" "librexui-sdl3\.so is not next to the program" check Release --staged "$BUILD"
write "$BUILD/librexui-sdl3.so" stale
refuses "a stale library is reported" "librexui-sdl3\.so next to the program is not the one" check Release --staged "$BUILD"
cp "$SDK/lib/librexui-sdl3.so" "$BUILD/"
for name in librexruntime.so librexgpu-xenos.so librexkernelrd.so libSDL3d.so.0 libTracyClient.so libmine.so; do write "$BUILD/$name" x; done
refuses "0.10 beside the pinned runtime is reported" "librexruntime\.so .* does not belong to the Release runtime" check Release --staged "$BUILD"
refuses "another configuration's library is reported" "librexkernelrd\.so .* does not belong to the Release runtime" check Release --staged "$BUILD"
refuses "a folder without a CMake cache is left alone" "is not a CMake build folder" bash "$PATCHED" --clean-staged "$BUILD" --config Release
accepts "nothing was removed from it" test -f "$BUILD/librexruntime.so"
write "$BUILD/CMakeCache.txt" "rexglue_DIR:PATH=$SDK/lib/cmake/rexglue"
accepts "a build folder is cleaned" bash "$PATCHED" --clean-staged "$BUILD" --config Release
accepts "the cleaned build folder is accepted" check Release --staged "$BUILD"
accepts "an unrelated library is kept" test -f "$BUILD/libmine.so"
accepts "cleaning a folder that does not exist is not an error" bash "$PATCHED" --clean-staged "$ROOT/out/none" --config Release
checks=$((checks + 2))
! cache_names_other_sdk "$BUILD" "$SDK" || bad "a build configured for the pinned SDK is kept"
write "$BUILD/CMakeCache.txt" "rexglue_DIR:PATH=$ROOT/tools/rexglue/linux-amd64/lib/cmake/rexglue"
cache_names_other_sdk "$BUILD" "$SDK" || bad "a build configured for the 0.10 folder is noticed"

# ---- Source folder -----------------------------------------------------------------------------------------------------

name="rexglue-sdk-$VERSION-${COMMIT:0:12}"
is "the source folder is named after the version and commit" "$(rexglue_sdk_source "$ROOT" "$BASELINE")" "$ROOT/out/$name-linux"
is "the build runner's cache is used when there is one" "$(UB_PROJECT_CACHE="$WORK/cache" rexglue_sdk_source "$ROOT" "$BASELINE")" "$WORK/cache/$name"
is "SSF2T_SDK_SOURCE names another folder" "$(SSF2T_SDK_SOURCE="$WORK/source" rexglue_sdk_source "$ROOT" "$BASELINE")" "$WORK/source"
refuses "the repository is refused as a source folder" "the repository or one of its ancestors" rexglue_sdk_source "$ROOT" "$BASELINE" "$ROOT"
refuses "an ancestor is refused as a source folder" "the repository or one of its ancestors" rexglue_sdk_source "$ROOT" "$BASELINE" "$WORK"

# ---- Patching the source: a one-commit tree in place of ReXGlue, and a cmake that stops the build right after ----------

# With a library missing the runtime is never current, so every run below reaches the source.
TREE="$WORK/tree"
cp "$BASELINE" "$WORK/baseline"
mv "$SDK/lib/librexkernel.so" "$WORK/kept"
write "$TREE/include/rex/common.h" a
write "$TREE/include/rex/linux_only.h" a
git -C "$TREE" init -q
git -C "$TREE" add .
git -C "$TREE" -c user.name=test -c user.email=test@localhost -c commit.gpgsign=false commit -qm fixture || fail "git cannot make the fixture tree"
sed -i "s/^SDK_COMMIT=.*/SDK_COMMIT=$(git -C "$TREE" rev-parse HEAD)/" "$BASELINE"
write "$WORK/bin/cmake" '#!/bin/sh
echo "stopped before the build"
exit 1'
chmod +x "$WORK/bin/cmake"
patch_tree() { PATH="$WORK/bin:$PATH" bash "$PATCHED" "$SDK" "$TREE" --config Release 2>&1 | sed -n 's/^== \(Patch \|The ReXGlue source already\).*/\1/p'; }
tree_text() { cat "$TREE/include/rex/common.h" "$TREE/include/rex/linux_only.h" | tr '\n' ' '; }
is "a clean source is patched" "$(patch_tree)$(tree_text)" "Patch b b "
is "a patched source is left alone" "$(patch_tree)$(tree_text)" "The ReXGlue source alreadyb b "
git -C "$TREE" checkout -q -- include/rex/linux_only.h
is "a source that lost one patched file is patched again" "$(patch_tree)$(tree_text)" "Patch b b "
echo incomplete >"$TREE/out/ssf2t-patch-series.linux.stamp"
is "a source whose patching was interrupted is patched again" "$(patch_tree)$(tree_text)" "Patch b b "
echo >>"$PATCHES/0001-common.patch"
is "a source patched with another series is patched again" "$(patch_tree)$(tree_text)" "Patch b b "
fixture_patch 0001-common.patch include/rex/common.h
rm -f "$TREE/out/ssf2t-patch-series.linux.stamp"
refuses "a source with changes of its own is left alone" "was not prepared by this script" bash "$PATCHED" "$SDK" "$TREE" --config Release
cp "$WORK/baseline" "$BASELINE"
mv "$WORK/kept" "$SDK/lib/librexkernel.so"

# ---- Guest images ------------------------------------------------------------------------------------------------------

lower_sha() { tr -d '\r' <"$1" | sha256sum | cut -d' ' -f1; }
codegen_lines() {
  local leaf
  for leaf in $(rexglue_baseline "$BASELINE" SDK_WINDOWS_CODEGEN_MODULES | tr ',' '\n' | sed 's|.*|bin/&.dll|') bin/rexglue.exe; do
    echo "$leaf $(rexglue_baseline "$BASELINE" "SHA256_$leaf" | tr 'A-F' 'a-f')"
  done
}
guest_image() {  # IMAGE PREFIX XEXP
  local out="$ROOT/generated/$1" config="$ROOT/config/guest/$1" file
  for file in manifest.template.toml overrides.toml discovered-functions.toml; do write "$config/$file" "# $1 $file"; done
  for file in pch.h init.h funcs.h init.cpp register.cpp recomp.0.cpp funcs.0.h; do write "$out/ssf2t_hd_remix_$file" "// $2"; done
  write "$out/sources.cmake" 'set(GENERATED_SOURCES ${CMAKE_CURRENT_LIST_DIR}/ssf2t_hd_remix_init.cpp ${CMAKE_CURRENT_LIST_DIR}/ssf2t_hd_remix_recomp.0.cpp)'
  write "$out/ssf2t-guest.stamp" "sdk=$VERSION
sdk-commit=$COMMIT
codegen=$(printf '%s' "$(codegen_lines)" | sha256sum | cut -d' ' -f1)
prefix=$2
xex=6e1c2f9ed7d1102a311a5f5626563527eda5f85b2fbe8db8405b866ded3f31ee
xexp=$3
manifest=$(lower_sha "$config/manifest.template.toml")
overrides=$(lower_sha "$config/overrides.toml")
discovered=$(lower_sha "$config/discovered-functions.toml")
prefix-rules=0"
}
guest_code() { bash "$ROOT/tools/check-guest-code.sh" "$ROOT" "$@"; }
refuses "missing guest code is reported" "generated/base is missing" guest_code
guest_image base base013_ none
accepts "a base-only build is accepted" guest_code
refuses "a release needs both images" "generated/tu is missing" guest_code --all
guest_image tu tu023_ a2e8e66b482c5d3a0d3a5d3f67a3cecb7a12ce1f6189196694fd3e765910606c
accepts "both images are accepted" guest_code --all
stamp_case() {  # what expected image sed-expression
  local stamp="$ROOT/generated/$3/ssf2t-guest.stamp"
  cp "$stamp" "$WORK/stamp"
  sed -i "$4" "$stamp"
  refuses "$1" "$2" guest_code
  cp "$WORK/stamp" "$stamp"
}
for image in base tu; do
  stamp_case "$image: code generated by another ReXGlue is stale" "generated/$image was not generated .* sdk " "$image" 's/^sdk=.*/sdk=0.15.0/'
  stamp_case "$image: code of another generator is stale" "generated/$image was not generated .* codegen " "$image" 's/^codegen=.*/codegen=0/'
  stamp_case "$image: a stamp of an older format is stale" "generated/$image was not generated" "$image" '/^sdk-commit=/d'
done
cp "$ROOT/generated/tu/ssf2t-guest.stamp" "$ROOT/generated/base/ssf2t-guest.stamp"
refuses "the Title Update image is refused in place of the base image" "generated/base was not generated .* prefix xexp" guest_code
guest_image base base013_ none
rm -f "$ROOT/generated/tu/ssf2t_hd_remix_funcs.0.h"
refuses "an incomplete image is refused" "generated/tu/ssf2t_hd_remix_recomp.0 declarations are missing" guest_code

# ---- C++ library headers -----------------------------------------------------------------------------------------------

abi() { bash "$REPO/tools/check-elf-abi.sh" "$@"; }
for size in 4 8; do
  echo "extern \"C\" { __attribute__((weak)) char ssf2t_table[$size] = {1}; }" >"$WORK/abi$size.cpp"
  clang++-20 -shared -fPIC -o "$WORK/libabi$size.so" "$WORK/abi$size.cpp" || bad "clang++-20 could not build the ABI fixture"
done
cp "$WORK/libabi4.so" "$WORK/libabi4b.so"
accepts "modules built with the same headers are accepted" abi "$WORK/libabi4.so" "$WORK/libabi4b.so"
refuses "modules built with different headers are refused" "ssf2t_table" abi "$WORK/libabi4.so" "$WORK/libabi8.so"
refuses "a file that is not ELF is an error" "is not an ELF file" abi "$BASELINE"

if [ "$failures" != 0 ]; then echo "$failures of $checks checks failed"; exit 1; fi
echo "ReXGlue SDK rules (Linux): $checks checks passed"
