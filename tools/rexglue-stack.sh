#!/usr/bin/env bash
# Sourced by the Linux tools: the ReXGlue release pinned by patches/rexglue-sdk/baseline.env, the libraries of a
# configuration, where the SDK and its source live, and the SDK download. The Windows tools read the same file
# (tools/rexruntime-patch.ps1). Nothing runs until a function is called.

# rexglue_baseline FILE KEY: the keys may contain slashes, so the file is read, not sourced.
rexglue_baseline() { sed -n "s|^$2=||p" "$1" | tr -d '\r'; }

rexglue_suffix() {  # CONFIG
  case "$1" in
    Debug) echo d ;;
    RelWithDebInfo) echo rd ;;
    Release) echo "" ;;
    *) echo "ERROR: unknown configuration '$1'" >&2; return 1 ;;
  esac
}

# rexglue_staged_names FILE CONFIG: the shared libraries that sit next to the program, SDL3 under its soname.
rexglue_staged_names() {
  local suffix module omits=,
  suffix="$(rexglue_suffix "$2")" || return 1
  [ "$2" != Release ] || omits=",$(rexglue_baseline "$1" SDK_RELEASE_OMITS),"
  for module in $(rexglue_baseline "$1" SDK_LINUX_MODULES | tr ',' ' '); do
    case "$omits" in *",$module,"*) continue ;; esac
    if [ "$module" = SDL3 ]; then echo "libSDL3$suffix.so.0"; else echo "lib$module$suffix.so"; fi
  done
}

# rexglue_foreign_names FILE CONFIG: the libraries that must not sit next to a program of CONFIG: the other
# configurations' and the ones of ReXGlue 0.10, which 0.15 replaced with one library per module.
rexglue_foreign_names() {
  local expected other name suffix
  expected=" $(rexglue_staged_names "$1" "$2" | tr '\n' ' ')" || return 1
  for other in Debug RelWithDebInfo Release; do
    for name in $(rexglue_staged_names "$1" "$other"); do
      case "$expected" in *" $name "*) ;; *) echo "$name" ;; esac
    done
  done
  for suffix in "" d rd; do echo "librexruntime$suffix.so"; echo "librexgpu-xenos$suffix.so"; done
}

# rexglue_sdk_dir BASE FILE: the folder of the pinned SDK under BASE (the repository or the Linux work tree).
rexglue_sdk_dir() { echo "$1/tools/rexglue/$(rexglue_baseline "$2" SDK_VERSION)/linux-amd64"; }

rexglue_stated_version() {  # FILE PREFIX SUFFIX: the version between the two in a line of the file
  [ -f "$1" ] || return 0
  tr -d '\r' <"$1" | sed -n "s/^$2 \"\(.*\)\"$3\$/\1/p" | head -n 1
}

# rexglue_sdk_problems SDK_DIR FILE: one line per reason the folder is not the pinned SDK; nothing when it is.
rexglue_sdk_problems() {
  local sdk="$1" want package config header versions name
  want="$(rexglue_baseline "$2" SDK_VERSION)"
  [ -d "$sdk/lib/cmake/rexglue" ] || { echo "ReXGlue $want is not in $sdk"; return 0; }
  package="$(rexglue_stated_version "$sdk/lib/cmake/rexglue/rexglueConfigVersion.cmake" 'set(PACKAGE_VERSION' ')')"
  config="$(rexglue_stated_version "$sdk/lib/cmake/rexglue/rexglueConfig.cmake" 'set(REXGLUE_VERSION_STRING' ')')"
  header="$(rexglue_stated_version "$sdk/include/rex/version.h" '#define REXGLUE_VERSION_STRING' '')"
  [ -n "$package" ] || echo "lib/cmake/rexglue/rexglueConfigVersion.cmake does not state a ReXGlue version"
  [ -n "$config" ] || echo "lib/cmake/rexglue/rexglueConfig.cmake does not state a ReXGlue version"
  [ -n "$header" ] || echo "include/rex/version.h does not state a ReXGlue version"
  versions="$(printf '%s\n' "$package" "$config" "$header" | sed '/^$/d' | sort -u)"
  if [ "$(wc -l <<<"$versions")" -gt 1 ]; then
    echo "mixed ReXGlue versions in $sdk: package $package, config $config, headers $header"
  elif [ -n "$versions" ] && [ "$versions" != "$want" ]; then
    echo "wrong ReXGlue version: $sdk holds $versions; patches/rexglue-sdk pins $want"
  fi
  for name in librexruntime librexgpu-xenos; do
    [ ! -e "$sdk/lib/$name.so" ] || echo "lib/$name.so belongs to ReXGlue 0.10; $want has no such library"
  done
}

# rexglue_check_source_version BASELINE BUILD_TREE: a configured SDK source takes its version from the git tag, not from its
# files, so one without the tag builds libraries that give themselves another version. Needs fail().
rexglue_check_source_version() {
  local wanted stated
  wanted="$(rexglue_baseline "$1" SDK_VERSION)"
  stated="$(rexglue_stated_version "$2/include/rex/version.h" '#define REXGLUE_VERSION_STRING' '')"
  [ "$stated" = "$wanted" ] ||
    fail "the ReXGlue source is configured as ${stated:-no version}, not $wanted: its checkout has no tag $(rexglue_baseline "$1" SDK_TAG). Remove the source folder to fetch it again"
}

# rexglue_sdk_source ROOT FILE [EXPLICIT]: the folder of the ReXGlue source: EXPLICIT, else SSF2T_SDK_SOURCE, else
# rexglue-sdk-<version>-<commit> in the build runner's project cache (UB_PROJECT_CACHE), else ROOT/out/<name>-linux. It is
# never the folder the Windows tools use, because the two platforms apply different patches.
rexglue_sdk_source() {
  local path name commit
  commit="$(rexglue_baseline "$2" SDK_COMMIT)"
  name="rexglue-sdk-$(rexglue_baseline "$2" SDK_VERSION)-${commit:0:12}"
  path="${3:-${SSF2T_SDK_SOURCE:-}}"
  if [ -z "$path" ]; then
    if [ -n "${UB_PROJECT_CACHE:-}" ]; then path="$UB_PROJECT_CACHE/$name"; else path="$1/out/$name-linux"; fi
  fi
  path="$(realpath -m -- "$path")"
  case "$(realpath -m -- "$1")/" in
    "${path%/}"/*) echo "ERROR: the ReXGlue source folder '$path' is the repository or one of its ancestors" >&2; return 1 ;;
  esac
  case "$path/" in
    */.git/* | */.claude/*) echo "ERROR: the ReXGlue source folder '$path' is not allowed" >&2; return 1 ;;
  esac
  echo "$path"
}

# rexglue_prepare_sdk BASE FILE [ZIP]: extracts the pinned SDK into its own folder under BASE when it is not there. ZIP is
# a local copy of the release archive; without one it is downloaded beside the folder. Either way its SHA-256 must be the
# pinned one. Needs download() and fail() (tools/linux-work.sh).
rexglue_prepare_sdk() {
  local base="$1" file="$2" zip="${3:-}" version sha sdk store staging problems
  version="$(rexglue_baseline "$file" SDK_VERSION)"
  sha="$(rexglue_baseline "$file" SDK_LINUX_ZIP_SHA256 | tr 'A-F' 'a-f')"
  sdk="$(rexglue_sdk_dir "$base" "$file")"
  store="$base/tools/rexglue"
  if [ ! -d "$sdk/lib/cmake/rexglue" ]; then
    [ ! -e "$sdk" ] || fail "$sdk exists but is not a ReXGlue SDK; remove it and run this again"
    mkdir -p "$(dirname "$sdk")"
    if [ -z "$zip" ] || [ ! -f "$zip" ]; then
      zip="$store/rexglue-sdk-$version-linux-amd64.zip"
      download "https://github.com/rexglue/rexglue-sdk/releases/download/$(rexglue_baseline "$file" SDK_TAG)/rexglue-sdk-$version-linux-amd64.zip" "$zip" "$sha"
    fi
    echo "$sha  $zip" | sha256sum -c --status - || fail "$zip does not match its pinned SHA-256"
    staging="$(mktemp -d "$(dirname "$sdk")/.extract-XXXXXX")" || fail "cannot create a folder beside $sdk"
    if command -v unzip >/dev/null; then unzip -q "$zip" -d "$staging" || fail "cannot extract $zip"
    else python3 -I -c 'import sys, zipfile; zipfile.ZipFile(sys.argv[1]).extractall(sys.argv[2])' "$zip" "$staging" || fail "cannot extract $zip"; fi
    mv -- "$staging/linux-amd64" "$sdk"
    rmdir -- "$staging"
  fi
  problems="$(rexglue_sdk_problems "$sdk" "$file")"
  [ -z "$problems" ] || fail "$problems (remove $sdk to extract it again)"
}
