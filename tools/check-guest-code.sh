#!/usr/bin/env bash
# Check generated images against config/guest without reading the game files.
# Exit status: 0 current, 2 stale or unverifiable.
#
#   bash tools/check-guest-code.sh [ROOT] [--all | --base-dir DIR]
# generated/tu is checked when present; --all (releases) requires it.
set -euo pipefail

ROOT="$(cd "${1:-$(dirname "$0")/..}" && pwd)"
REQUIRE_ALL=false
[ "${2:-}" = --all ] && REQUIRE_ALL=true
SDK_VERSION=0.10.0
XEX_SHA256=6e1c2f9ed7d1102a311a5f5626563527eda5f85b2fbe8db8405b866ded3f31ee
XEXP_SHA256=a2e8e66b482c5d3a0d3a5d3f67a3cecb7a12ce1f6189196694fd3e765910606c

stale() { echo "Guest code: stale ($*)" >&2; exit 2; }

# Line endings are ignored, as in tools/guest-code.ps1.
if command -v sha256sum >/dev/null; then hash=(sha256sum); else hash=(shasum -a 256); fi
sha() { tr -d '\r' < "$1" | "${hash[@]}" | cut -d' ' -f1; }

check_image() {
  local image="$1" prefix="$2" xexp="$3"
  local out="${4:-$ROOT/generated/$image}" config="$ROOT/config/guest/$image"
  [ -f "$out/sources.cmake" ] || stale "generated/$image is missing"
  [ -f "$out/ssf2t-guest.stamp" ] || stale "generated/$image has no successful codegen record"
  local expected
  expected="sdk=$SDK_VERSION
prefix=$prefix
xex=$XEX_SHA256
xexp=$xexp
manifest=$(sha "$config/manifest.template.toml")
overrides=$(sha "$config/overrides.toml")
discovered=$(sha "$config/discovered-functions.toml")
prefix-rules=1246a04f97ec39b9f24d6e7743831556a2f9b47b2e6fbc574948c65c48cd8381"
  local actual
  actual="$(tr -d '\r' < "$out/ssf2t-guest.stamp")"
  [ "$actual" = "$expected" ] || stale "generated/$image does not match config/guest/$image"
  local fixed
  for fixed in ssf2t_hd_remix_pch.h ssf2t_hd_remix_init.h ssf2t_hd_remix_funcs.h ssf2t_hd_remix_init.cpp ssf2t_hd_remix_register.cpp; do
    [ -s "$out/$fixed" ] || stale "generated/$image/$fixed is missing or empty"
  done
  local source part
  local sources=("$out"/*.cpp)
  local parts=("$out"/*_recomp.*.cpp)
  [ -f "${parts[0]}" ] || stale "generated/$image has no recompiled sources"
  diff -q <(printf '%s\n' "${sources[@]##*/}" | sort) \
    <(sed 's/#.*//' "$out/sources.cmake" | grep -o '\${CMAKE_CURRENT_LIST_DIR}/[A-Za-z0-9_.]*\.cpp' | sed 's|.*/||' | sort) >/dev/null ||
    stale "generated/$image/sources.cmake does not list the generated sources"
  for source in "${parts[@]}"; do
    [ -s "$source" ] || stale "$source is empty"
    part="${source##*/}"
    part="${part/_recomp./_funcs.}"
    [ -s "$out/${part%.cpp}.h" ] || stale "generated/$image/${part%.cpp}.h is missing or empty"
  done
}

if [ "${2:-}" = --base-dir ]; then
  check_image base base013_ none "${3:?missing base directory}"
  exit 0
fi
check_image base base013_ none
if [ -f "$ROOT/generated/tu/ssf2t-guest.stamp" ] || $REQUIRE_ALL; then check_image tu tu023_ "$XEXP_SHA256"; fi
echo "Guest code: current"
