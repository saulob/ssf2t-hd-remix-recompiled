#!/usr/bin/env bash
# The normal Linux build. Extracts the ReXGlue SDK patches/rexglue-sdk/baseline.env pins when it is not there, makes sure
# it holds the libraries and headers built from this branch's patches (tools/build-patched-rexruntime.sh: git and network
# access the first time), then configures and builds the matching preset into out/build/<preset>.
#
#   tools/build.sh                  linux-amd64-release
#   tools/build.sh relwithdebinfo   linux-amd64-relwithdebinfo (or debug)
#
# Needs generated/base and generated/tu (tools/codegen.ps1 on Windows).
set -euo pipefail
[[ -z ${UB_RUN_ID:-} && -x /opt/ubuntu-build/bin/ub-run ]] && exec /opt/ubuntu-build/bin/ub-run --project ssf2t --config "${1:-release}" -- bash "$0" "$@"

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
fail() { echo "ERROR: $*" >&2; exit 1; }
. "$ROOT/tools/linux-work.sh"

case "${1:-release}" in
  release) CONFIG=Release ;;
  relwithdebinfo) CONFIG=RelWithDebInfo ;;
  debug) CONFIG=Debug ;;
  *) fail "usage: $0 [release|relwithdebinfo|debug]" ;;
esac
PRESET="linux-amd64-${1:-release}"
BUILD="$ROOT/out/build/$PRESET"
[ "$(uname -s)" = Linux ] || fail "builds on Linux only"
bash "$ROOT/tools/check-guest-code.sh" "$ROOT" || fail "generated/base and generated/tu are not current (run tools/codegen.ps1 on Windows first)"

ensure_sdk "$ROOT" "$ROOT" "$CONFIG"
PATCHED="$ROOT/tools/build-patched-rexruntime.sh"
bash "$PATCHED" --clean-staged "$BUILD" --config "$CONFIG"

cd "$ROOT"
FRESH=()
if cache_names_other_sdk "$BUILD" "$SDK"; then
  echo "== $BUILD was configured for another ReXGlue SDK; configuring it again"
  FRESH=(--fresh)
fi
cmake --preset "$PRESET" ${FRESH[@]+"${FRESH[@]}"}
cmake --build --preset "$PRESET"
bash "$PATCHED" --check "$SDK" --config "$CONFIG" --staged "$BUILD"
mapfile -t LIBS < <(rexglue_staged_names "$ROOT/patches/rexglue-sdk/baseline.env" "$CONFIG" | sed "s|^|$BUILD/|")
bash "$ROOT/tools/check-elf-abi.sh" "$BUILD/ssf2t_hd_remix" "${LIBS[@]}" ||
  fail "the program and the ReXGlue libraries were built with different C++ library headers"
echo "Built out/build/$PRESET/ssf2t_hd_remix"
