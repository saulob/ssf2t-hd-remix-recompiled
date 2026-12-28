#!/usr/bin/env bash
# The Linux half of tools/test-rexglue-0161.ps1: nothing of ReXGlue 0.16.0 (SDK, headers, source tree, game code) is taken
# for the pinned release. Each rule is also checked with the rule gone. Works on copies in a scratch folder.
set -uo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "${WORK:?}"' EXIT
fail() { echo "ERROR: $*" >&2; exit 1; }
BEFORE=0.16.0

write() { mkdir -p "$(dirname "$1")" && printf '%s\n' "$2" >"$1"; }
header() { write "$1/include/rex/version.h" "#define REXGLUE_VERSION_STRING \"$2\""; }
sdk() {  # FOLDER PACKAGE HEADER
  write "$1/lib/cmake/rexglue/rexglueConfigVersion.cmake" "set(PACKAGE_VERSION \"$2\")"
  write "$1/lib/cmake/rexglue/rexglueConfig.cmake" "set(REXGLUE_VERSION_STRING \"$2\")"
  header "$1" "$3"
}

copy_of_tools() {  # ROOT
  mkdir -p "$1/tools" "$1/patches/rexglue-sdk" "$1/config" "$1/generated/base"
  cp "$REPO"/tools/{rexglue-stack,check-guest-code}.sh "$1/tools/"
  cp "$REPO/patches/rexglue-sdk/baseline.env" "$1/patches/rexglue-sdk/"
  cp -r "$REPO/config/guest" "$1/config/"
  local file
  for file in ssf2t_hd_remix_{pch,init,funcs}.h ssf2t_hd_remix_{init,register}.cpp ssf2t_hd_remix_funcs.0.h ssf2t_hd_remix_recomp.0.cpp; do
    write "$1/generated/base/$file" fixture
  done
  write "$1/generated/base/sources.cmake" "ssf2t_hd_remix_recomp.0.cpp"
}

guest_stamp() {  # ROOT VERSION COMMIT CODEGEN: the record codegen leaves for the base image
  local config="$1/config/guest/base" file sums=()
  for file in manifest.template overrides discovered-functions; do
    sums+=("$(tr -d '\r' <"$config/$file.toml" | sha256sum | cut -d' ' -f1)")
  done
  write "$1/generated/base/ssf2t-guest.stamp" "sdk=$2
sdk-commit=$3
codegen=$4
prefix=base013_
xex=6e1c2f9ed7d1102a311a5f5626563527eda5f85b2fbe8db8405b866ded3f31ee
xexp=none
manifest=${sums[0]}
overrides=${sums[1]}
discovered=${sums[2]}"
}

# failed_rules ROOT: the names of the checks that fail with the tools of ROOT.
failed_rules() (
  root="$1"
  baseline="$root/patches/rexglue-sdk/baseline.env"
  # shellcheck source=rexglue-stack.sh
  . "$root/tools/rexglue-stack.sh"
  version="$(rexglue_baseline "$baseline" SDK_VERSION)"
  commit="$(rexglue_baseline "$baseline" SDK_COMMIT)"
  accepts() { local what="$1"; shift; ("$@") >/dev/null 2>&1 || echo "$what"; }
  refuses() {  # what expected-text command...
    local what="$1" want="$2" output
    shift 2
    if output="$( ("$@") 2>&1)" || ! grep -qE -- "$want" <<<"$output"; then echo "$what"; fi
  }
  problems() { local found; found="$(rexglue_sdk_problems "$root/sdk" "$baseline")"; [ -z "$found" ] || { echo "$found"; return 1; }; }
  source_version() { rexglue_check_source_version "$baseline" "$root/build"; }
  guest_code() { bash "$root/tools/check-guest-code.sh" "$root"; }

  sdk "$root/sdk" "$version" "$version"
  accepts "the pinned SDK is accepted" problems
  sdk "$root/sdk" "$BEFORE" "$BEFORE"
  refuses "the SDK of 0.16.0 is refused" "wrong ReXGlue version: .* holds 0\.16\.0" problems
  sdk "$root/sdk" "$version" "$BEFORE"
  refuses "headers of 0.16.0 beside newer libraries are refused" "mixed ReXGlue versions" problems

  refuses "a source that was not configured is refused" "configured as no version" source_version
  header "$root/build" "$version"
  accepts "the source of the pinned release is accepted" source_version
  header "$root/build" "$version.0-dev.unknown"
  refuses "a source without its tag is refused" "configured as $version\.0-dev" source_version
  header "$root/build" "$BEFORE"
  refuses "the source of 0.16.0 is refused" "configured as 0\.16\.0" source_version

  generator="$(for leaf in $(rexglue_baseline "$baseline" SDK_WINDOWS_CODEGEN_MODULES | tr ',' '\n' | sed 's|.*|bin/&.dll|') bin/rexglue.exe; do
    echo "$leaf $(rexglue_baseline "$baseline" "SHA256_$leaf" | tr 'A-F' 'a-f')"
  done)"
  generator="$(printf '%s' "$generator" | sha256sum | cut -d' ' -f1)"
  guest_stamp "$root" "$version" "$commit" "$generator"
  accepts "game code of the pinned generator is accepted" guest_code
  guest_stamp "$root" "$BEFORE" f46d2b821c3339c5c00bf5f486ef08365a8a5042 c9935476dccebb4956909c18ab6a3cb4b8a8601bccabab91cfd086bb63a121b3
  refuses "game code of the 0.16.0 generator is refused" "generated/base was not generated for the current sources: codegen sdk sdk-commit" guest_code
)

checks=0
failures=0
is() {  # what got want
  checks=$((checks + 1))
  [ "$2" = "$3" ] && return
  failures=$((failures + 1))
  printf '  FAIL %s\n    failed: %s\n    expected: %s\n' "$1" "$2" "$3"
}

defect() {  # what file rule gone expected...
  local root="$WORK/defect-$checks" file rule="$3" gone="$4" text
  copy_of_tools "$root"
  file="$root/tools/$2"
  text="$(<"$file")"
  if [[ "$text" != *"$rule"* ]]; then is "$2 has the rule of the counterproof '$1'" "" "$rule"; return; fi
  printf '%s\n' "${text/"$rule"/"$gone"}" >"$file"
  is "counterproof: $1" "$(failed_rules "$root")" "$(printf '%s\n' "${@:5}")"
}

copy_of_tools "$WORK/healthy"
is "the rules hold" "$(failed_rules "$WORK/healthy")" ""
[ "$failures" = 0 ] || exit 1
defect "an old SDK is accepted" rexglue-stack.sh '[ "$versions" != "$want" ]' 'false' "the SDK of 0.16.0 is refused"
defect "an SDK of two versions is accepted" rexglue-stack.sh '[ "$(wc -l <<<"$versions")" -gt 1 ]' 'false' "headers of 0.16.0 beside newer libraries are refused"
defect "a source of any version is accepted" rexglue-stack.sh '[ "$stated" = "$wanted" ]' 'true' \
  "a source that was not configured is refused" "a source without its tag is refused" "the source of 0.16.0 is refused"
defect "old game code is accepted" check-guest-code.sh '[ "$actual" = "$expected" ]' 'true' "game code of the 0.16.0 generator is refused"

if [ "$failures" != 0 ]; then echo "ReXGlue 0.16.1: $failures of $checks checks failed"; exit 1; fi
echo "ReXGlue 0.16.1: the rules hold and $((checks - 1)) counterproofs were caught"
