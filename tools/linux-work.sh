#!/usr/bin/env bash
# The Linux work tree that tools/test.sh and tools/package-linux.sh build in, on the Linux filesystem (a Windows drive
# under /mnt is slow and its files all look executable). Source it after defining fail(); nothing runs until a function is called.
#
#   sync_sources ROOT WORK    copy the repository into WORK (the game files stay in ROOT and are linked)
#   ensure_sdk ROOT WORK [CONFIG]     sets SDK to the pinned ReXGlue SDK extracted in WORK, with the libraries and headers
#                             of CONFIG (Release) built from the patches
#   ensure_node WORK          sets NODE to a Node.js that has node:sqlite (the local lobby needs it)
#   ensure_appimage_tools ROOT WORK   sets APPIMAGETOOL and APPIMAGE_RUNTIME (pinned appimagetool, patched runtime)

# shellcheck source=rexglue-stack.sh
. "$(dirname "${BASH_SOURCE[0]}")/rexglue-stack.sh"

APPIMAGETOOL_VERSION=1.9.1
APPIMAGETOOL_SHA256=ed4ce84f0d9caff66f50bcca6ff6f35aae54ce8135408b3fa33abfc3cb384eb0
NODE_VERSION=24.18.1
NODE_SHA256=d6c664df3f3f61458e8c277585571328522d705166723a7c7823a9253a4d15a0

sync_sources() {
  local root="$1" work="$2"
  command -v rsync >/dev/null || fail "rsync not found"
  mkdir -p "$work"
  rsync -a --delete --exclude .git --exclude node_modules --exclude /.claude \
    --exclude /out --exclude /AppDir --exclude /rexglue-sdk-src --exclude /appimage-runtime \
    --exclude /tools/rexglue --exclude /tools/appimage --exclude /tools/node \
    --exclude /game --exclude /dist --exclude /build --exclude /build-release "$root/" "$work/"
  # A Windows checkout has CRLF sources; the TRG patches are applied with git apply and need matching endings.
  find "$work/third_party/trg-launcher" "$work/patches/trg-launcher" -type f \
    \( -name '*.patch' -o -name '*.h' -o -name '*.cpp' -o -name '*.c' -o -name '*.txt' -o -name '*.cmake' \) \
    -exec sed -i 's/\r$//' {} +
  # Fixtures stay where they are: the real game images are read in place, never copied.
  [ -L "$work/game" ] || rm -rf "$work/game"
  ln -sfn "$root/game" "$work/game"
}

# The SDK of a CMake build folder is a cache entry, so a folder configured for another one keeps using it.
cache_names_other_sdk() {  # build_dir sdk_dir
  local cache="$1/CMakeCache.txt" named
  [ -f "$cache" ] || return 1
  named="$(sed -n 's/^rexglue_DIR:[A-Z]*=//p' "$cache")"
  [ -n "$named" ] && [ "$(realpath -m -- "$named")" != "$(realpath -m -- "$2/lib/cmake/rexglue")" ]
}

ensure_sdk() {
  local root="$1" work="$2" config="${3:-Release}" baseline="$1/patches/rexglue-sdk/baseline.env" patched="$2/tools/build-patched-rexruntime.sh"
  SDK="$(rexglue_sdk_dir "$work" "$baseline")"
  rexglue_prepare_sdk "$work" "$baseline" "$root/tools/rexglue/rexglue-sdk-$(rexglue_baseline "$baseline" SDK_VERSION)-linux-amd64.zip"
  if ! bash "$patched" --check "$SDK" --config "$config" >/dev/null 2>&1; then
    echo "== Building the patched ReXGlue runtime (needs git and network the first time)"
    bash "$patched" "$SDK" --config "$config" || fail "the patched ReXGlue runtime could not be built"
  fi
  bash "$patched" --check "$SDK" --config "$config" || fail "the patched ReXGlue runtime check failed"
}

has_sqlite_node() {  # node
  "$1" -e "require('node:sqlite')" >/dev/null 2>&1
}

ensure_node() {
  local work="$1" dir="$1/tools/node/$NODE_VERSION" tar
  NODE=""
  if command -v node >/dev/null && [ "$(head -c 2 "$(command -v node)")" != MZ ] && has_sqlite_node node; then
    NODE=node
    return 0
  fi
  if [ ! -x "$dir/bin/node" ]; then
    mkdir -p "$dir"
    tar="$work/tools/node/node-v$NODE_VERSION-linux-x64.tar.xz"
    if [ ! -f "$tar" ] || ! echo "$NODE_SHA256  $tar" | sha256sum -c --status -; then
      rm -f "$tar"
      if [[ -n ${UB_DL_CACHE:-} && -f ${UB_DL_CACHE:-}/$NODE_SHA256 ]] && echo "$NODE_SHA256  $UB_DL_CACHE/$NODE_SHA256" | sha256sum -c --status -; then
        cp -p "$UB_DL_CACHE/$NODE_SHA256" "$tar"
      else
        curl -fsSL -o "$tar" "https://nodejs.org/dist/v$NODE_VERSION/node-v$NODE_VERSION-linux-x64.tar.xz" ||
          fail "Node.js $NODE_VERSION could not be downloaded (the local lobby needs Node 22 or newer with node:sqlite)"
      fi
    fi
    echo "$NODE_SHA256  $tar" | sha256sum -c --status - || fail "$tar does not match its pinned SHA-256"
    if [[ -n ${UB_DL_CACHE:-} && ! -f ${UB_DL_CACHE:-}/$NODE_SHA256 ]]; then
      { mkdir -p "$UB_DL_CACHE" && cp -p "$tar" "$UB_DL_CACHE/$NODE_SHA256.part.$$" && mv -f "$UB_DL_CACHE/$NODE_SHA256.part.$$" "$UB_DL_CACHE/$NODE_SHA256"; } || true
    fi
    tar -xJf "$tar" -C "$dir" --strip-components=1 || fail "cannot extract $tar"
  fi
  has_sqlite_node "$dir/bin/node" || fail "$dir/bin/node has no node:sqlite"
  NODE="$dir/bin/node"
}

download() {  # url file sha256
  if [ ! -f "$2" ] || ! echo "$3  $2" | sha256sum -c --status -; then
    rm -f "$2"
    if [[ -n ${UB_DL_CACHE:-} && -f ${UB_DL_CACHE:-}/$3 ]] && echo "$3  $UB_DL_CACHE/$3" | sha256sum -c --status -; then cp -p "$UB_DL_CACHE/$3" "$2"
    elif command -v wget >/dev/null; then wget -q -O "$2" "$1"; else curl -fsSL -o "$2" "$1"; fi
  fi
  echo "$3  $2" | sha256sum -c --status - || fail "$2 does not match its pinned SHA-256"
  if [[ -n ${UB_DL_CACHE:-} && ! -f ${UB_DL_CACHE:-}/$3 ]]; then
    { mkdir -p "$UB_DL_CACHE" && cp -p "$2" "$UB_DL_CACHE/$3.part.$$" && mv -f "$UB_DL_CACHE/$3.part.$$" "$UB_DL_CACHE/$3"; } || true
  fi
}

ensure_appimage_tools() {
  local root="$1" work="$2" tools="$2/tools/appimage"
  mkdir -p "$tools"
  APPIMAGETOOL="$tools/appimagetool-$APPIMAGETOOL_VERSION-x86_64.AppImage"
  APPIMAGE_RUNTIME="$tools/runtime-ssf2t-x86_64"
  download "https://github.com/AppImage/appimagetool/releases/download/$APPIMAGETOOL_VERSION/appimagetool-x86_64.AppImage" \
    "$APPIMAGETOOL" "$APPIMAGETOOL_SHA256"
  bash "$root/tools/build-appimage-runtime.sh" "$APPIMAGE_RUNTIME" "$work/appimage-runtime" ||
    fail "the patched AppImage runtime could not be built (tools/build-appimage-runtime.sh needs root and network the first time)"
  chmod +x "$APPIMAGETOOL"
}
