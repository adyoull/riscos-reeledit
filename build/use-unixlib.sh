#!/bin/bash
# Build with a UnixLib release newer than riscos-crossdev's toolchain has.
# Makes out/toolchain: riscos-crossdev's toolchain (hard links), with the
# release's libunixlib.a (and its headers, if given) in place of the
# toolchain's. Then build with RISCOS_TOOLCHAIN set to it.
#
# Usage: build/use-unixlib.sh LIBUNIXLIB.A [INCLUDE_DIR]
#        export RISCOS_TOOLCHAIN=$PWD/out/toolchain
#        build/build-riscos.sh
#
# The library's data sections are aligned on the way (build/align-data.py:
# riscos-unixlib 5.0.3.10 and 5.0.3.11 lack the alignment riscos-crossdev
# 1.13 adds; 5.0.3.12 has it, and then nothing changes),
# and crossdev's check-data-align.py must pass. crt0.o stays the
# toolchain's, which 1.13 has aligned.
# Part of riscos-reeledit. GPL version 2 or later.
set -euo pipefail
LIB=$(realpath "$1")
INC=${2:+$(realpath "$2")}
TOP=$(cd "$(dirname "$0")/.." && pwd)
unset RISCOS_TOOLCHAIN
. "$TOP/build/env.sh"
T=$OUT/toolchain
rm -rf "$T" && mkdir -p "$OUT"
cp -al "$RISCOS_TOOLCHAIN" "$T"
U=$T/arm-riscos-gnueabihf
W=$OUT/toolchain.tmp
rm -rf "$W" && mkdir -p "$W"
members=$("$T/bin/arm-riscos-gnueabihf-ar" t "$LIB")
(cd "$W" && "$T/bin/arm-riscos-gnueabihf-ar" x "$LIB" && python3 "$TOP/build/align-data.py" *.o)
rm "$U/lib/libunixlib.a"
cp "$LIB" "$U/lib/libunixlib.a"
# (replace only the members align-data.py changed, keeping the order)
changed=$(cd "$W" && for o in *.o; do cmp -s "$o" <("$T/bin/arm-riscos-gnueabihf-ar" p "$LIB" "$o") || echo "$o"; done)
[ -z "$changed" ] || (cd "$W" && "$T/bin/arm-riscos-gnueabihf-ar" r "$U/lib/libunixlib.a" $changed)
rm -rf "$W"
[ "$("$T/bin/arm-riscos-gnueabihf-ar" t "$U/lib/libunixlib.a")" = "$members" ] || { echo "use-unixlib: the members moved" >&2; exit 1; }
python3 "$RCD_DIR/checks/check-data-align.py" "$U/lib/libunixlib.a" "$U/lib/crt0.o"
if [ -n "$INC" ]; then
  for h in "$INC"/*.h; do rm -f "$U/include/$(basename "$h")"; cp "$h" "$U/include/"; done
fi
echo "UnixLib $(sha256sum < "$LIB" | cut -c1-16) in $T; now: export RISCOS_TOOLCHAIN=$T"
