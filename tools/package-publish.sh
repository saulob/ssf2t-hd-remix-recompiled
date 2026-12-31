#!/usr/bin/env bash
# Puts a finished package in its folder for tools/package-linux.sh. The package that was there comes back when anything
# fails. Source it after defining fail(); nothing runs until a function is called.

# Test builds stay out of dist and of every folder below it.
check_out_dir() {  # root out_dir
  local dist out
  dist="$(realpath -m "$1/dist")"
  out="$(realpath -m "$2")"
  [ "${out,,}" != "${dist,,}" ] || return 0
  [[ ${out,,}/ != "${dist,,}"/* ]] || fail "$2 is inside dist, which holds only the release itself: use dist or a folder outside it"
}

restore_package() {  # hold
  local kept to
  [ -f "$1/to" ] && to="$(cat "$1/to")" || return 0
  for kept in "$1"/old/*; do
    [ -e "$kept" ] || continue
    rm -rf "$to/${kept##*/}" && mv "$kept" "$to/${kept##*/}" || { echo "$kept could not be put back in $to" >&2; return 1; }
  done
}

same_files() {  # from to names...
  local from="$1" to="$2" name
  shift 2
  for name in "$@"; do diff -rq "$from/$name" "$to/$name" >&2 || return 1; done
}

place_files() {  # hold to names...
  local hold="$1" to="$2" name
  shift 2
  for name in "$@"; do
    [ ! -e "$to/$name" ] || mv "$to/$name" "$hold/old/$name" || return 1
    touch "$hold/placed/$name"
    mv "$hold/new/$name" "$to/$name" || return 1
  done
}

# HOLD keeps the earlier files until the new ones are compared in TO; a run that was cut short is undone by the next one.
publish_package() {  # from to hold names...
  local from="$1" to="$2" hold="$3" placed
  shift 3
  restore_package "$hold" || return 1
  rm -rf "$hold"
  mkdir -p "$to" "$hold/new" "$hold/old" "$hold/placed" && echo "$to" >"$hold/to" || return 1
  if ! (cd "$from" && cp -r -- "$@" "$hold/new/") || ! same_files "$from" "$hold/new" "$@"; then
    echo "the package could not be copied; $to was not changed" >&2
    return 1
  fi
  if place_files "$hold" "$to" "$@" && same_files "$from" "$to" "$@"; then
    rm -f "$hold/to" && rm -rf "$hold"
    return 0
  fi
  for placed in "$hold"/placed/*; do [ ! -e "$placed" ] || rm -rf "$to/${placed##*/}"; done
  restore_package "$hold" || return 1
  echo "the package could not be published; $to holds the earlier one" >&2
  return 1
}
