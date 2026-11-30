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
# Bundle Node so the local lobby also works on a Mac without developer tools.
node_version=v22.23.5
node_release="node-$node_version-darwin-arm64"
node_sha=e7131995759b61a0170b646010d2ad35a5d37b4cb0d471f3e8317eac6f742f3d
cache="$root/out/downloads"
archive="$cache/$node_release.tar.gz"
mkdir -p "$cache" "$candidate/Contents/Helpers" "$resources/lobby"
if [[ ! -f "$archive" ]] || [[ "$(shasum -a 256 "$archive" | cut -d ' ' -f1)" != "$node_sha" ]]; then
  curl --fail --location --retry 3 "https://nodejs.org/dist/$node_version/$node_release.tar.gz" -o "$stage/node.tar.gz"
  echo "$node_sha  $stage/node.tar.gz" | shasum -a 256 --check --status
  mv "$stage/node.tar.gz" "$archive"
fi
tar -xzf "$archive" -C "$stage" "$node_release/bin/node" "$node_release/LICENSE"
mv "$stage/$node_release/bin/node" "$candidate/Contents/Helpers/node"
mv "$stage/$node_release/LICENSE" "$resources/lobby/NODE-LICENSE"
cp -R "$root/server/ssf2t-lobby/"{package.json,src,local} "$resources/lobby/"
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
