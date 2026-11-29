#!/usr/bin/env bash
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
build="$root/out/build/mac-arm64-release"
bundle="$build/SSF2T HD Remix.app"
stage="$(mktemp -d "$build/.ssf2t-app.XXXXXX")"
trap 'rm -rf "$stage"' EXIT
candidate="$stage/SSF2T HD Remix.app"
executable_dir="$candidate/Contents/MacOS"
resources="$candidate/Contents/Resources"
mkdir -p "$executable_dir" "$resources"

cp "$build/macos-Info.plist" "$candidate/Contents/Info.plist"
cp "$build/ssf2t_hd_remix" \
  "$build/librexruntime.dylib" "$build/librexgpu-xenos.dylib" "$executable_dir"
cp "$build/ssf2t_hd_remix.toml" "$resources"
ditto "$build/assets/launcher" "$resources/assets/launcher"
ditto "$build/vulkan" "$resources/vulkan"
# Preserve the executable-relative paths while sealing the files as resources.
for resource in ssf2t_hd_remix.toml assets vulkan; do
  ln -s "../Resources/$resource" "$executable_dir/$resource"
done
codesign --sign - "$candidate"
codesign --verify --deep --strict "$candidate"

if [[ -d "$root/game/extracted" && ! -e "$build/game" && ! -L "$build/game" ]]; then
  ln -s ../../../game/extracted "$build/game"
fi

if [[ -d "$bundle" ]]; then
  mv "$bundle" "$stage/previous.app"
fi
if ! mv "$candidate" "$bundle"; then
  if [[ -d "$stage/previous.app" ]] && ! mv "$stage/previous.app" "$bundle"; then
    trap - EXIT
    echo "The previous app remains at $stage/previous.app" >&2
  fi
  exit 1
fi
echo "Packaged $bundle"
