#!/usr/bin/env bash
# Fails when ELF modules that run in one process export the same weak or unique data symbol (a C++ vtable, typeinfo or
# inline variable) with different sizes. The dynamic linker binds every module to one copy, so the others then use a
# layout they were not compiled for: the executable's std::format sink vtable from one libstdc++ release and the
# ReXGlue libraries' from another crash at the first "{}" log line.
#
#   tools/check-elf-abi.sh FILE...    exit 0 when consistent, 1 on a mismatch, 2 on a usage or input error
set -euo pipefail

[ $# -gt 0 ] || { echo "usage: $0 ELF_FILE..." >&2; exit 2; }
command -v readelf >/dev/null || { echo "ERROR: readelf not found" >&2; exit 2; }
for file in "$@"; do
  [ -f "$file" ] || { echo "ERROR: $file does not exist" >&2; exit 2; }
  [ "$(head -c 4 "$file" | tr -d '\0')" = "$(printf '\177ELF')" ] || { echo "ERROR: $file is not an ELF file" >&2; exit 2; }
done

table="$(
  for file in "$@"; do
    readelf --dyn-syms -W "$file" | awk -v module="$(basename "$file")" '
      $4 == "OBJECT" && ($5 == "WEAK" || $5 == "UNIQUE") && $7 != "UND" {
        name = $8; sub(/@.*/, "", name); print name, $3, module
      }'
  done
)"

report="$(awk '
  { key = $1; size = $2
    if (!(key in first)) { first[key] = size; where[key] = $3 " " size; order[++count] = key }
    else if (size != first[key] && !(key in bad)) { bad[key] = where[key] ", " $3 " " size; ++mismatches }
    else if (key in bad && index(bad[key], $3 " ") == 0) { bad[key] = bad[key] ", " $3 " " size }
    ++defs[key] }
  END {
    shared = 0
    for (i = 1; i <= count; ++i) if (defs[order[i]] > 1) ++shared
    print "shared", shared, mismatches + 0
    for (i = 1; i <= count; ++i) if (order[i] in bad) print order[i], bad[order[i]]
  }' <<< "$table")"

read -r _ shared mismatches <<< "$(head -n 1 <<< "$report")"
if [ "$mismatches" -gt 0 ]; then
  echo "ERROR: $mismatches data symbol(s) have different sizes across the modules (mixed C++ library headers):" >&2
  tail -n +2 <<< "$report" | while read -r name rest; do
    pretty="$name"
    command -v c++filt >/dev/null && pretty="$(c++filt "$name")"
    echo "  $pretty: $rest" >&2
  done
  exit 1
fi
echo "ELF ABI consistent: $# module(s), $shared data symbol(s) defined in more than one"
