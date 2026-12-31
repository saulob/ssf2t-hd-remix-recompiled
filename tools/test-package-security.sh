#!/usr/bin/env bash
# Checks that tools/package-verify.sh and tools/linux-policy.sh accept a good AppImage and refuse every altered one, over
# packages made here from the fixture AppDir of tools/test.sh. The real package is not needed and no package may be started.
#
#   tools/test-package-security.sh APPDIR [--defect=NAME]    with a defect, exactly the cases it breaks must fail
#   tools/test-package-security.sh --list-defects            print "name|what is caught"
set -uo pipefail
umask 022

DEFECTS="package_started|a check that starts the package
runtime_unchecked|a runtime nobody compared
truncated_unseen|a truncated AppImage that is accepted
sum_unchecked|a wrong .sha256 that is accepted
manifest_unchecked|a file that is not the built one
line_endings_are_changes|a clean Windows checkout called changed
binary_taken_for_text|a changed binary file taken for other line endings
change_unseen|a changed source file nobody reports
added_source_unseen|an uncommitted file nobody reports
permissions_unchecked|unsafe permissions
dependency_unchecked|an unexpected library
local_path_unseen|a path of the build machine
secret_unseen|a secret in a file
empty_folder_unseen|a leftover folder
staging_kept|files of an earlier build in the staging folder
image_shared|a case that damages the image later cases copy"
if [ "${1:-}" = --list-defects ]; then echo "$DEFECTS"; exit 0; fi

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
FIXTURE="${1:?usage: $0 APPDIR [--defect=NAME]}"
DEFECT="${2:-}"
DEFECT="${DEFECT#--defect=}"
fail() { echo "ERROR: $*" >&2; exit 1; }
[ -d "$FIXTURE" ] || fail "missing $FIXTURE"
for tool in clang-20 mksquashfs unsquashfs objcopy readelf patchelf strip git; do command -v "$tool" >/dev/null || fail "$tool not found"; done
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

TREE="$WORK/tree"
mkdir -p "$TREE/tools"
cp "$ROOT/tools/linux-policy.sh" "$ROOT/tools/package-verify.sh" "$ROOT/tools/rexglue-stack.sh" "$TREE/tools/"
ln -s "$ROOT/patches" "$TREE/patches"

mutate() {  # file text replacement
  local file="$TREE/tools/$1" text rest
  text="$(cat "$file")"
  rest="${text#*"$2"}"
  if [ "$rest" = "$text" ] || [ "${rest#*"$2"}" != "$rest" ]; then fail "the defect $DEFECT does not apply"; fi
  printf '%s\n' "${text%%"$2"*}$3$rest" >"$file"
}

BROKEN=()  # the cases the defect must break
case "$DEFECT" in
  '') ;;
  package_started) mutate package-verify.sh '  local offset
  offset="$(LC_ALL=C readelf -h' '  local offset
  "$1" --appimage-offset >/dev/null 2>&1
  offset="$(LC_ALL=C readelf -h'
    BROKEN=('nothing in a package is started') ;;
  runtime_unchecked) mutate package-verify.sh '[ "$actual" = "$pinned" ]' true
    BROKEN=('another runtime') ;;
  truncated_unseen) mutate package-verify.sh '[ $((offset + used)) -le "$size" ]' true
    BROKEN=('a truncated AppImage') ;;
  sum_unchecked) mutate package-verify.sh '[ "$(cat "$sums")" = "$(sha256sum <"$1" | cut -d'"' '"' -f1)  $(basename "$1")" ]' true
    BROKEN=('a hash of another file') ;;
  manifest_unchecked) mutate package-verify.sh 'diff <(sed '"'1,/^components\$/d'"' "$1") <(component_lines "$3") >&2' true
    BROKEN=('a manifest with another component' 'a package that differs from its manifest') ;;
  line_endings_are_changes) mutate package-verify.sh 'cmp -s <(sed '"'s/\\r\$//'"' "$1") <(sed '"'s/\\r\$//'"' "$2")' 'false'
    BROKEN=('a Windows checkout of the commit') ;;
  binary_taken_for_text) mutate package-verify.sh 'LC_ALL=C grep -qI . "$1" && LC_ALL=C grep -qI . "$2" && ' ''
    BROKEN=('a changed binary source') ;;
  change_unseen) mutate package-verify.sh 'elif ! same_source "$committed/$file" "$built/$file"; then' 'elif false; then'
    BROKEN=('a changed source' 'a changed binary source') ;;
  added_source_unseen) mutate package-verify.sh '[[ $file =~ $ignored ]] ||' 'true ||'
    BROKEN=('a source that is not in the commit') ;;
  permissions_unchecked) mutate linux-policy.sh '[ "$mode" = "$wanted" ]' true
    BROKEN=('a world-writable file' 'an executable data file' 'a setuid program') ;;
  dependency_unchecked) mutate linux-policy.sh 'problem "$f needs $lib, neither' ': "$f needs $lib, neither'
    BROKEN=('a library nobody provides') ;;
  local_path_unseen) mutate linux-policy.sh 'grep -qaE -e "$LOCAL_PATH_PATTERN" "$item"' false
    BROKEN=('a folder of a build machine' 'a Windows user folder') ;;
  secret_unseen) mutate linux-policy.sh 'grep -qaE -e "$SECRET_PATTERN" "$item"' false
    BROKEN=('an access token' 'a private key') ;;
  empty_folder_unseen) mutate linux-policy.sh '-mindepth 1 -type d -empty' '-mindepth 1 -type d -empty -false'
    BROKEN=('an empty folder left behind') ;;
  staging_kept) mutate linux-policy.sh 'rm -rf "$appdir" "$symbols"' :
    BROKEN=('staging over an earlier build') ;;
  image_shared) BROKEN=('a truncated AppImage' 'something else behind the runtime' 'data behind the file system'
    'a broken file system' 'the packages and the fixture as they were made') ;;
  *) fail "unknown defect $DEFECT" ;;
esac

. "$TREE/tools/linux-policy.sh"
. "$TREE/tools/package-verify.sh"
policy_init "$ROOT"
CHARACTER_TABLE="$WORK/packages.h"
for package in $CHARACTER_PACKAGES; do
  file="$FIXTURE/usr/bin/assets/characters/$package"
  printf '    {"%s", %s, "%s", PackageOwner::kBoth, PackageNeed::kRequired},\n' "$package" "$(wc -c <"$file")" "$(sha256sum <"$file" | cut -d' ' -f1)"
done >"$CHARACTER_TABLE"

# ---- The packages: a stand-in runtime that leaves a mark when something starts it, and the fixture behind it ----

MARK="$WORK/started"
cat >"$WORK/runtime.c" <<STUB
#include <stdio.h>
const char text[] = "stand-in runtime";
int main(void) { FILE* out = fopen("$MARK", "w"); if (out) fclose(out); return text[0] == 0; }
STUB
head -c 16 /dev/zero >"$WORK/zero"
clang-20 -O1 "$WORK/runtime.c" -o "$WORK/plain" &&
  objcopy --add-section .digest_md5="$WORK/zero" "$WORK/plain" "$WORK/runtime" || fail "the stand-in runtime could not be built"
RUNTIME="$(sha256sum <"$WORK/runtime" | cut -d' ' -f1)"
DIGEST_AT=$((16#$(readelf -S -W "$WORK/runtime" | sed -n 's/.*\.digest_md5 *[A-Z]* *[0-9a-f]* *\([0-9a-f]*\) .*/\1/p')))
"$WORK/runtime"
[ -f "$MARK" ] || fail "the stand-in runtime leaves no mark"
rm "$MARK"
FILE_NAME=SSF2THDRemix-v0.0.0-x86_64.AppImage

put() { printf "$3" | dd of="$1" bs=1 seek="$2" conv=notrunc status=none; }  # file offset text
seal() { (cd "$(dirname "$1")" && sha256sum "$FILE_NAME" >"${FILE_NAME%.AppImage}.sha256"); }

IMAGES=0
make_image() {  # appdir; sets IMAGE
  IMAGES=$((IMAGES + 1))
  IMAGE="$WORK/image$IMAGES/$FILE_NAME"
  mkdir "$WORK/image$IMAGES" || fail "no folder for the package $IMAGES"
  mksquashfs "$1" "$WORK/filesystem" -noappend -root-owned -no-progress >/dev/null || fail "mksquashfs failed"
  cat "$WORK/runtime" "$WORK/filesystem" >"$IMAGE"
  chmod 755 "$IMAGE"
  put "$IMAGE" "$DIGEST_AT" 'appimagetool-md5'
  seal "$IMAGE"
}
altered_appdir() {  # shell commands run inside a copy; sets IMAGE
  rm -rf "$WORK/altered"
  cp -a "$FIXTURE" "$WORK/altered"
  (cd "$WORK/altered" && eval "$1") >/dev/null 2>&1 || fail "the fixture could not be altered: $1"
  make_image "$WORK/altered"
}

# ---- The cases -------------------------------------------------------------------------------------------------------

CASES=0
FAILED=()
accepted() {  # name command...
  local name="$1" said
  shift
  CASES=$((CASES + 1))
  if said="$( ("$@") 2>&1 )"; then echo "  ok: $name accepted"; else echo "  FAIL: $name was refused: $said"; FAILED+=("$name"); fi
}
refused() {  # name reason command...
  local name="$1" reason="$2" said status
  shift 2
  CASES=$((CASES + 1))
  said="$( ("$@") 2>&1 )"
  status=$?
  if [ "$status" != 0 ] && [[ $said == *"$reason"* ]]; then echo "  ok: $name refused"
  else echo "  FAIL: $name was not refused with '$reason' (status $status): $said"; FAILED+=("$name"); fi
}
verify() { rm -rf "$WORK/out"; verify_image "$1" "$WORK/out" "$RUNTIME" "$ROOT"; }
refused_appdir() { altered_appdir "$3"; refused "$1" "$2" verify "$IMAGE"; }  # name reason commands

make_image "$FIXTURE"
GOOD="$IMAGE"
accepted 'a good AppImage' verify "$GOOD"
accepted 'the hash of the AppImage' check_image_sum "$GOOD"
made_state() { sha256sum "$GOOD" "${GOOD%.AppImage}.sha256" "$WORK/runtime" && component_lines "$FIXTURE"; }
MADE="$(made_state)" || fail "the fixture cannot be read"
# Every case alters a copy of its own: a write into $GOOD would reach all later copies.
damaged() {  # name; sets IMAGE
  IMAGE="$WORK/damaged/$1/$FILE_NAME"
  mkdir -p "$WORK/damaged" && mkdir "$WORK/damaged/$1" && cp -p "$GOOD" "$IMAGE" || fail "no copy for the case $1"
}

echo "== The file"
START="$(appimage_offset "$GOOD")"
damaged runtime
[ "$DEFECT" != image_shared ] || IMAGE="$GOOD"
put "$IMAGE" "$(grep -abo 'stand-in runtime' "$IMAGE" | head -1 | cut -d: -f1)" 'X'
refused 'another runtime' 'is not the reviewed one' verify "$IMAGE"
damaged short; truncate -s -5000 "$IMAGE"
refused 'a truncated AppImage' 'is truncated' verify "$IMAGE"
damaged magic; put "$IMAGE" "$START" 'xxxx'
refused 'something else behind the runtime' 'no SquashFS' verify "$IMAGE"
damaged tail; printf 'added' >>"$IMAGE"
refused 'data behind the file system' 'holds data behind its file system' verify "$IMAGE"
damaged inodes; put "$IMAGE" $((START + $(od -An -t u8 -j $((START + 64)) -N 8 "$IMAGE" | tr -d ' '))) '\377\377\377\377\377\377\377\377'
refused 'a broken file system' 'cannot be read' verify "$IMAGE"
damaged sum; printf '%064d  %s\n' 0 "$FILE_NAME" >"${IMAGE%.AppImage}.sha256"
refused 'a hash of another file' 'does not match' check_image_sum "$IMAGE"
damaged nosum
refused 'a missing hash' 'missing' check_image_sum "$IMAGE"

echo "== The contents"
PROGRAM="usr/bin/$BIN_NAME"
DATA="usr/share/doc/$BIN_NAME/LICENSE"
refused_appdir 'a library nobody provides' 'neither packaged nor a library of the system' "patchelf --add-needed libforeign.so.1 $PROGRAM"
refused_appdir 'a missing library' 'unexpected AppDir contents' "rm usr/bin/librexkernel.so"
refused_appdir 'a module of an earlier ReXGlue' 'unexpected AppDir contents' "cp usr/bin/librexkernel.so usr/bin/librexruntime.so"
refused_appdir 'an added script' 'unexpected AppDir contents' "echo '#!/bin/sh' >usr/bin/run.sh"
refused_appdir 'a link out of the package' 'symbolic link' "ln -s /etc/passwd usr/bin/link"
refused_appdir 'a world-writable file' 'unsafe permissions (666' "chmod 666 $DATA"
refused_appdir 'an executable data file' 'unsafe permissions (755' "chmod 755 $DATA"
refused_appdir 'a setuid program' 'unsafe permissions (4755' "chmod 4755 $PROGRAM"
refused_appdir 'an empty folder left behind' 'empty folder' "mkdir usr/lib/old"
refused_appdir 'debug sections' 'holds debug sections' "objcopy --add-section .debug_info='$WORK/zero' usr/bin/librexkernel.so && chmod 644 usr/bin/librexkernel.so"
refused_appdir 'a folder of a build machine' 'local path in file' "echo 'x /home/someone/ssf2t/a.cpp' >>$DATA"
refused_appdir 'a Windows user folder' 'local path in file' "echo 'x C:\\Users\\someone\\a.cpp' >>$DATA"
refused_appdir 'an access token' 'secret or token in file' "printf 'ghp_%036d' 0 >>$DATA"
refused_appdir 'a private key' 'secret or token in file' "printf -- '-----BEGIN RSA %s-----' 'PRIVATE KEY' >>$DATA"
refused_appdir 'an altered character package' 'character package differs' "printf x >>usr/bin/assets/characters/ultra_portraits.bin"

echo "== The build it came from"
CONTENTS="$WORK/contents"
extract_image "$GOOD" "$CONTENTS" || fail "the good AppImage could not be read"
accepted 'the staged files' same_components "$FIXTURE" "$CONTENTS"
write_manifest "$WORK/good.manifest" "$GOOD" "$CONTENTS" commit "$RUNTIME"
accepted 'the manifest of the package' check_manifest "$WORK/good.manifest" "$GOOD" "$CONTENTS"
sed "s/^[0-9a-f]\{64\} \(755 AppRun\)/$RUNTIME \1/" "$WORK/good.manifest" >"$WORK/other.manifest"
refused 'a manifest with another component' 'differs from the manifest' check_manifest "$WORK/other.manifest" "$GOOD" "$CONTENTS"
refused 'the manifest of another package' 'manifest of another package' check_manifest "$WORK/good.manifest" "$WORK/damaged/tail/$FILE_NAME" "$CONTENTS"
printf ' ' >>"$CONTENTS/AppRun"
refused 'a file altered after staging' 'the files differ' same_components "$FIXTURE" "$CONTENTS"
refused 'a package that differs from its manifest' 'differs from the manifest' check_manifest "$WORK/good.manifest" "$GOOD" "$CONTENTS"

staged_again() {
  local folder="$WORK/again"
  mkdir -p "$folder/AppDir/usr/bin" "$folder/symbols"
  touch "$folder/AppDir/usr/bin/librexold.so" "$folder/symbols/old.debug"
  stage_appdir "$folder/AppDir" "$(dirname "$FIXTURE")/bin" "$folder/symbols" "$ROOT"
  [ ! -e "$folder/AppDir/usr/bin/librexold.so" ] && [ ! -e "$folder/symbols/old.debug" ]
}
accepted 'staging over an earlier build' staged_again

echo "== The sources"
REPOSITORY="$WORK/repository"
mkdir -p "$REPOSITORY/src" "$REPOSITORY/docs"
printf 'int a;\nint b;\n' >"$REPOSITORY/src/a.cpp"
printf 'x\0y\r\nz' >"$REPOSITORY/src/art.bin"
echo notes >"$REPOSITORY/docs/notes.md"
(cd "$REPOSITORY" && git init -q . && git -c core.autocrlf=false add . &&
  git -c user.name=test -c user.email=test@example.invalid -c commit.gpgsign=false commit -qm test) || fail "the fixture repository could not be made"
BUILT="$WORK/built"
source_of() {  # shell commands that change the built copy
  rm -rf "$BUILT"
  mkdir "$BUILT"
  cp -r "$REPOSITORY/src" "$REPOSITORY/docs" "$BUILT/"
  (cd "$BUILT" && eval "$1") || fail "the built copy could not be changed"
  check_build_source "$REPOSITORY" "$BUILT" HEAD '^src/ignored\.bin$' src
}
accepted 'the files of the commit' source_of :
accepted 'a Windows checkout of the commit' source_of "sed -i 's/\$/\r/' src/a.cpp && chmod 777 src/a.cpp src/art.bin"
accepted 'a file with a check of its own' source_of "touch src/ignored.bin"
accepted 'changed release notes' source_of "echo more >>docs/notes.md"
refused 'a changed source' 'changed: src/a.cpp' source_of "echo 'int c;' >>src/a.cpp"
refused 'a changed binary source' 'changed: src/art.bin' source_of "printf 'x\0y\nz' >src/art.bin"
refused 'a source that is not in the commit' 'not in the commit: src/added.cpp' source_of "touch src/added.cpp"
refused 'a missing source' 'missing: src/a.cpp' source_of "rm src/a.cpp"

nothing_started() { [ ! -e "$MARK" ]; }
accepted 'nothing in a package is started' nothing_started
as_made() { [ "$(made_state)" = "$MADE" ]; }
accepted 'the packages and the fixture as they were made' as_made

if [ -n "$DEFECT" ]; then
  if [ "$(printf '%s\n' "${FAILED[@]:-}" | sort)" = "$(printf '%s\n' "${BROKEN[@]}" | sort)" ]; then echo "the defect is detected"; exit 0; fi
  echo "FAIL: the defect was not detected exactly; it must break: ${BROKEN[*]}"
  exit 1
fi
echo "$CASES cases, ${#FAILED[@]} failures"
[ "${#FAILED[@]}" = 0 ]
