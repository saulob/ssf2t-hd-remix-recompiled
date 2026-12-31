#!/usr/bin/env bash
# Checks of a finished AppImage, and of the sources it was built from, for tools/package-linux.sh, tools/build-appimage-runtime.sh
# and tools/test-package-security.sh. They only read: neither the AppImage nor anything in it is started.
# Source it after defining fail(); nothing runs until a function is called.

# The SquashFS starts where the runtime's ELF ends: its section header table comes last.
appimage_offset() {  # image
  local offset
  offset="$(LC_ALL=C readelf -h -W "$1" 2>/dev/null | awk -F: '/Start of section headers/ {start = $2 + 0}
    /Size of section headers/ {size = $2 + 0} /Number of section headers/ {count = $2 + 0} END {print start + size * count}')"
  if [ "${offset:-0}" -le 0 ] || [ "$offset" -ge "$(stat -c %s "$1")" ]; then
    echo "no runtime in front of a file system: $1" >&2
    return 1
  fi
  echo "$offset"
}

# appimagetool writes the MD5 of the AppImage into the runtime's .digest_md5 section; every other byte in front of the
# SquashFS must be the reviewed runtime's.
check_image_runtime() {  # image runtime_sha256
  local image="$1" pinned="$2" offset prefix start size actual
  offset="$(appimage_offset "$image")" || return 1
  prefix="$(mktemp)"
  head -c "$offset" "$image" >"$prefix"
  read -r start size < <(LC_ALL=C readelf -S -W "$image" 2>/dev/null |
    awk '{sub(/^ *\[ *[0-9]+\] */, "")} $1 == ".digest_md5" {print $4, $5}') || true
  if [ -n "${size:-}" ] && [ $((16#$start + 16#$size)) -le "$offset" ]; then
    dd if=/dev/zero of="$prefix" bs=1 seek=$((16#$start)) count=$((16#$size)) conv=notrunc status=none
  fi
  actual="$(sha256sum "$prefix" | cut -d' ' -f1)"
  rm -f "$prefix"
  [ "$actual" = "$pinned" ] || { echo "the runtime of $image is not the reviewed one ($actual, not $pinned)" >&2; return 1; }
}

check_image_filesystem() {  # image
  local image="$1" offset size used
  offset="$(appimage_offset "$image")" || return 1
  size="$(stat -c %s "$image")"
  [ "$(dd if="$image" bs=1 skip="$offset" count=4 status=none | od -An -tx1 | tr -d ' \n')" = 68737173 ] ||
    { echo "no SquashFS behind the runtime of $image" >&2; return 1; }
  used="$(od -An -t u8 -j $((offset + 40)) -N 8 "$image" | tr -d ' ')"
  [ $((offset + used)) -le "$size" ] || { echo "$image is truncated" >&2; return 1; }
  if [ $((size - offset - used)) -ge 4096 ] || [ "$(tail -c +$((offset + used + 1)) "$image" | tr -d '\0' | wc -c)" != 0 ]; then
    echo "$image holds data behind its file system" >&2
    return 1
  fi
}

# "<name>.sha256" is the file the updater reads.
check_image_sum() {  # image
  local sums="${1%.AppImage}.sha256"
  [ -f "$sums" ] || { echo "missing $sums" >&2; return 1; }
  [ "$(cat "$sums")" = "$(sha256sum <"$1" | cut -d' ' -f1)  $(basename "$1")" ] || { echo "$sums does not match $1" >&2; return 1; }
}

extract_image() {  # image folder
  local offset errors
  offset="$(appimage_offset "$1")" || return 1
  if ! errors="$(unsquashfs -no-progress -processors 2 -offset "$offset" -dest "$2" "$1" 2>&1 >/dev/null)" || [ -n "$errors" ]; then
    echo "the file system of $1 cannot be read: $errors" >&2
    return 1
  fi
}

# One line per file: SHA-256, permissions and path.
component_lines() {  # folder
  local file
  (cd "$1" && find . ! -type d -printf '%P\n' | LC_ALL=C sort | while IFS= read -r file; do
    if [ -L "$file" ]; then echo "link $(readlink "$file") $file"
    else echo "$(sha256sum <"$file" | cut -d' ' -f1) $(stat -c %a "$file") $file"; fi
  done)
}

same_components() {  # expected_folder actual_folder
  diff <(component_lines "$1") <(component_lines "$2") >&2 || { echo "the files differ from those of $1" >&2; return 1; }
}

write_manifest() {  # manifest image folder commit runtime_sha256
  {
    echo "package $(basename "$2")"
    echo "sha256 $(sha256sum <"$2" | cut -d' ' -f1)"
    echo "source $4"
    echo "runtime $5"
    echo "components"
    component_lines "$3"
  } >"$1"
}

check_manifest() {  # manifest image folder
  local head
  head="$(printf 'package %s\nsha256 %s' "$(basename "$2")" "$(sha256sum <"$2" | cut -d' ' -f1)")"
  [ "$(sed -n 1,2p "$1")" = "$head" ] || { echo "$1 is the manifest of another package" >&2; return 1; }
  diff <(sed '1,/^components$/d' "$1") <(component_lines "$3") >&2 || { echo "the package differs from the manifest $1" >&2; return 1; }
}

# A Windows checkout has CRLF where the commit has LF; in a binary file that is a change.
same_source() {  # committed built
  ! cmp -s "$1" "$2" || return 0
  LC_ALL=C grep -qI . "$1" && LC_ALL=C grep -qI . "$2" && cmp -s <(sed 's/\r$//' "$1") <(sed 's/\r$//' "$2")
}

# Compares contents, not permissions: a Windows drive shows every file as executable, and staging sets the modes itself.
source_changes() {  # committed built ignored_regex paths...
  local committed="$1" built="$2" ignored="$3" file bad=0
  shift 3
  while IFS= read -r file; do
    if [ ! -e "$committed/$file" ]; then
      [[ $file =~ $ignored ]] || { echo "  not in the commit: $file"; bad=1; }
    elif [ ! -e "$built/$file" ]; then echo "  missing: $file"; bad=1
    elif ! same_source "$committed/$file" "$built/$file"; then echo "  changed: $file"; bad=1; fi
  done < <({ (cd "$committed" && find "$@" ! -type d); (cd "$built" && find "$@" ! -type d); } 2>/dev/null | LC_ALL=C sort -u)
  return $bad
}

check_build_source() {  # repository built commit ignored_regex paths...
  local repository="$1" built="$2" commit="$3" ignored="$4" committed status=0
  shift 4
  committed="$(mktemp -d)"
  if git -C "$repository" -c core.autocrlf=false archive "$commit" "$@" | tar -x -C "$committed"; then
    source_changes "$committed" "$built" "$ignored" "$@" >&2 || status=1
  else
    echo "the files of commit $commit cannot be read" >&2
    status=1
  fi
  rm -rf "$committed"
  return $status
}

# Leaves the contents in FOLDER. Needs tools/linux-policy.sh after policy_init.
verify_image() {  # image folder runtime_sha256 local_paths...
  local image="$1" folder="$2" runtime="$3"
  shift 3
  check_image_runtime "$image" "$runtime" || fail "$image does not start with the reviewed runtime"
  check_image_filesystem "$image" || fail "$image is damaged"
  extract_image "$image" "$folder" || fail "$image is damaged"
  scan_appdir "$folder" "extracted AppImage" "$@"
  check_character_packages "$folder/usr/bin/assets/characters" "$CHARACTER_TABLE" || fail "the AppImage does not hold the character packages"
}
