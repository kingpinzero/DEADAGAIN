#!/bin/sh
# Regenerates runtime/jit_syms.inc: the runtime symbols referenced by the
# generated code of one or more CMake build dirs (normal, non-JIT builds).
#   tools/jit_syms.sh <build dir> [<build dir> ...] > runtime/jit_syms.inc
tmp=$(mktemp -d)
for b in "$@"; do
  nm "$b"/CMakeFiles/PrayForDeath.dir/gen/game_*.o | awk 'NF==3 && $2 ~ /[TDRBC]/ {print $3}' | sort -u > "$tmp/d"
  nm "$b"/CMakeFiles/PrayForDeath.dir/gen/game_*.o | awk '$1=="U"{print $2}' | sort -u > "$tmp/u"
  comm -23 "$tmp/u" "$tmp/d"
done | sort -u > "$tmp/need"
nm "$1"/CMakeFiles/PrayForDeath.dir/runtime/*.o | awk 'NF==3{print $3, $2}' | sort -u > "$tmp/defs"
echo "/* jit_syms.inc - runtime symbols the generated code uses (PRAY.EXE 1.0 and 1.1),"
echo "   handed to libtcc by jit.c. Regenerate with tools/jit_syms.sh after adding a"
echo "   runtime function or variable that the generated code calls. */"
while read s; do
  t=$(awk -v s="$s" '$1==s{print $2; exit}' "$tmp/defs")
  case $t in T) echo "FN($s)";; *) echo "DATA($s)";; esac
done < "$tmp/need"
rm -rf "$tmp"
