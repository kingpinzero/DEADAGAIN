#!/bin/sh
# Compares the C recompiler with the Python one: the generated files must be
# byte-identical.   check.sh <PRAY.EXE> <capstone include dir> <libcapstone.a>
set -e
here=$(cd "$(dirname "$0")" && pwd); tmp=$(mktemp -d)
cc -O2 -I"$2" "$here/recomp.c" "$3" -o "$tmp/recomp"
"$tmp/recomp" "$1" "$tmp/c" "$here/../../symbols" > /dev/null
python3 "$here/../recomp.py" "$1" "$tmp/py" > /dev/null
diff -r "$tmp/py" "$tmp/c" && echo "identical"
rm -rf "$tmp"
