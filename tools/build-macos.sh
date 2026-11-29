#!/usr/bin/env bash
set -euo pipefail

root="$(cd "$(dirname "$0")/.." && pwd)"
sdk="$root/tools/rexglue/mac-arm64"
runtime="$root/tools/build-patched-rexruntime-macos.sh"
preset=mac-arm64-release
build="$root/out/build/$preset"

fail() { echo "ERROR: $*" >&2; exit 1; }

launch=false
case "${1:-}" in
  '') ;;
  --launch) launch=true; shift ;;
  *) fail "Usage: $0 [--launch [game arguments]]" ;;
esac

[[ "$(uname -s)" == Darwin && "$(uname -m)" == arm64 ]] || fail "Run from a native Apple silicon shell"
export PATH="$root/out/mac-tools/bin:$PATH"
command -v cmake >/dev/null || fail "CMake is required"
command -v ninja >/dev/null || fail "Ninja is required"

bash "$root/tools/check-guest-code.sh" "$root" --base-dir "$root/generated/base" ||
  fail "Import the base game, then run python3 tools/codegen-base.py"
if ! bash "$runtime" --check "$sdk"; then
  bash "$runtime" "$sdk"
fi

cd "$root"
cmake --preset "$preset"
cmake --build --preset "$preset" --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-4}"
echo "Built $build/ssf2t_hd_remix"

if $launch; then
  exec "$build/ssf2t_hd_remix" "--game_data_root=$root/game/extracted" "$@"
fi

bash "$root/tools/package-macos.sh"
