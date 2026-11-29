#!/usr/bin/env bash
# Build the Release runtime and Vulkan GPU plugin on Apple silicon.
#   tools/build-patched-rexruntime-macos.sh [SDK_DIR]
#   tools/build-patched-rexruntime-macos.sh --check [SDK_DIR] [--config Release] [--staged DIR]
set -euo pipefail
export LC_ALL=C
root="$(cd "$(dirname "$0")/.." && pwd)"
patch_dir=patches/rexglue-sdk
script=tools/build-patched-rexruntime-macos.sh
work="$root/out/mac-runtime"
src="$work/src"
export PATH="$root/out/mac-tools/bin:$PATH"
# shellcheck source=patches/rexglue-sdk/baseline.env
. "$root/$patch_dir/baseline.env"

fail() { echo "ERROR: $*" >&2; exit 1; }
check=false
if [[ "${1:-}" == --check ]]; then check=true; shift; fi
sdk="$root/tools/rexglue/mac-arm64"
if [[ $# -gt 0 && "$1" != --* ]]; then sdk="$1"; shift; fi
staged=""
while (($#)); do
  case "$1" in
    --config) $check && [[ "${2:-}" == Release ]] || fail "Only --check --config Release is supported";;
    --staged) $check && [[ -d "${2:-}" ]] || fail "--staged needs an existing directory"; staged="$2";;
    *) fail "Unexpected argument $1";;
  esac
  shift 2
done
[[ "$sdk" == /* ]] || sdk="$PWD/$sdk"
[[ -z "$staged" || "$staged" == /* ]] || staged="$PWD/$staged"
cd "$root"

patches=()
for file in "$patch_dir"/*.patch; do
  case "${file##*/}" in
    *.windows.patch) continue;;
    *-vulkan-*.linux.patch|*-spirv-*.linux.patch) ;;
    *.linux.patch) continue;;
  esac
  patches+=("$file")
done
patches+=("$patch_dir"/macos/*.patch)
libs=(librexruntime.dylib librexgpu-xenos.dylib)
stamp="$sdk/rexruntime-patch.txt"
fingerprint="$(shasum -a 256 "$script" "$patch_dir/baseline.env" "${patches[@]}" | shasum -a 256 | cut -d' ' -f1)"

manifest() {
  echo "sdk_commit=$SDK_COMMIT"
  echo "inputs_sha256=$fingerprint"
  (cd "$sdk/lib" && shasum -a 256 "${libs[@]}")
}
current() {
  [[ -f "$stamp" && -f "$sdk/lib/${libs[0]}" && -f "$sdk/lib/${libs[1]}" ]] &&
    manifest | cmp -s "$stamp" -
}
if current; then
  if [[ -n "$staged" ]]; then
    for lib in "${libs[@]}"; do
      cmp -s "$sdk/lib/$lib" "$staged/$lib" || fail "$staged/$lib differs from the patched Release library"
    done
  fi
  echo "ReXGlue $SDK_VERSION patched Release libraries are current."
  exit 0
fi
$check && fail "Missing or outdated patched libraries. Run $script '$sdk'."

[[ "$(uname -sm)" == "Darwin arm64" ]] || fail "Use a native Apple silicon shell"
mkdir -p "$work"
shlock -p "$$" -f "$work/build.lock" || fail "Another process is building in $work"
scratch="$(mktemp -d "$work/tmp.XXXXXX")"
trap 'rm -rf "$scratch"; rm -f "$work/build.lock"' EXIT
if [[ ! -d "$sdk" ]]; then
  archive="rexglue-sdk-$SDK_VERSION-mac-arm64.zip"
  if ! echo "$SDK_MAC_ARM64_ZIP_SHA256  $work/$archive" | shasum -a 256 -c - >/dev/null 2>&1; then
    curl -fL --retry 3 -o "$scratch/$archive" "${SDK_REPO%.git}/releases/download/$SDK_TAG/$archive"
    echo "$SDK_MAC_ARM64_ZIP_SHA256  $scratch/$archive" | shasum -a 256 -c -
    mv "$scratch/$archive" "$work/$archive"
  fi
  unzip -q "$work/$archive" -d "$scratch"
  mkdir -p "$(dirname "$sdk")"
  mv "$scratch/mac-arm64" "$sdk"
fi
sdk="$(cd "$sdk" && pwd)"
(
  cd "$sdk"
  printf '%s  %s\n' "$SDK_MAC_ARM64_TOOL_SHA256" bin/rexglue \
    "$SDK_MAC_ARM64_LOADER_SHA256" lib/libvulkan.1.dylib \
    "$SDK_MAC_ARM64_MOLTENVK_SHA256" lib/libMoltenVK.dylib | shasum -a 256 -c -
)

if [[ ! -d "$src/.git" ]]; then
  git clone --branch "$SDK_TAG" --depth 1 "$SDK_REPO" "$scratch/src"
  mv "$scratch/src" "$src"
fi
[[ "$(git -C "$src" rev-parse HEAD)" == "$SDK_COMMIT" ]] || fail "Unexpected ReXGlue commit in $src"
# The script owns this checkout. Restore tracked files and remove files added by previous patches.
git -C "$src" reset --hard "$SDK_COMMIT"
git -C "$src" clean -fd -- include src tests cmake
git -C "$src" submodule update --init --depth 1 --jobs 6
for file in "${patches[@]}"; do git -C "$src" apply "$root/$file"; done

SOURCE_DATE_EPOCH="$(git -C "$src" show -s --format=%ct HEAD)"
export SOURCE_DATE_EPOCH
flags="-march=armv8-a -ffile-prefix-map=\"$src\"=."
cmake --preset mac-arm64 -S "$src" -DCMAKE_BUILD_WITH_INSTALL_RPATH=ON \
  "-DCMAKE_C_FLAGS=$flags" "-DCMAKE_CXX_FLAGS=$flags" \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=13.3 "-DREXGLUE_MAC_SDK=$sdk"
cmake --build "$src/out/build/mac-arm64" --config Release --target rexruntime rexgpu-xenos --parallel 6

for lib in "${libs[@]}"; do
  built="$src/out/mac-arm64/Release/$lib"
  [[ "$(lipo -archs "$built")" == arm64 ]] || fail "$built must contain arm64"
  cp "$built" "$scratch/$lib"
done
# Exercise dyld and the Vulkan factory in a clean directory with the staged SDK dependency.
ln -s "$sdk/lib/libTracyClient.dylib" "$scratch/libTracyClient.dylib"
python3 - "$scratch" <<'PY'
import ctypes
from pathlib import Path
import sys

folder = Path(sys.argv[1])
runtime = ctypes.CDLL(str(folder / "librexruntime.dylib"))
plugin = ctypes.CDLL(str(folder / "librexgpu-xenos.dylib"))

class GpuCreateInfo(ctypes.Structure):
    _fields_ = [("struct_size", ctypes.c_uint32), ("backend", ctypes.c_char_p)]

version = plugin.rex_gpu_abi_version()
if version != 1:
    sys.exit(f"Unexpected GPU plugin ABI {version}")
plugin.rex_gpu_create.argtypes = [ctypes.c_uint32, ctypes.POINTER(GpuCreateInfo)]
plugin.rex_gpu_create.restype = ctypes.c_void_p
info = GpuCreateInfo(ctypes.sizeof(GpuCreateInfo), b"vulkan")
if not plugin.rex_gpu_create(version, ctypes.byref(info)):
    sys.exit("The Xenos plugin could not create its Vulkan graphics system")
print(f"Loaded runtime and created Xenos Vulkan graphics system with ABI {version}.")
PY
rm -f "$stamp"
for lib in "${libs[@]}"; do
  cp "$scratch/$lib" "$sdk/lib/$lib.new"
  mv -f "$sdk/lib/$lib.new" "$sdk/lib/$lib"
done
manifest > "$stamp.new"
mv "$stamp.new" "$stamp"
current || fail "Installed libraries do not match $stamp"
echo "Installed patched Release libraries in $sdk/lib."
