#!/bin/sh
# Pi4000: uaegfx.card (tools/bmhd/rtg.c) on Musashi. Needs git, gcc, m68k-linux-gnu-*.
set -e
here=$(cd "$(dirname "$0")" && pwd)
bm=$here/../../bmhd
w=${TMPDIR:-/tmp}/pi4000-m68k
mkdir -p "$w"
[ -d "$w/musashi" ] || git clone -q --depth 1 https://github.com/kstenerud/Musashi "$w/musashi"
if [ ! -f "$w/musashi/m68kops.c" ]; then (cd "$w/musashi" && gcc -o m68kmake m68kmake.c && ./m68kmake . m68k_in.c >/dev/null); fi
(cd "$bm" && ./build.sh >/dev/null 2>&1)
sed 's/^\(\s*\)\. = 0;/\1. = 0x100000;/' "$bm/bmhd.ld" > "$w/bench.ld"
m68k-linux-gnu-ld -q -T "$w/bench.ld" -o "$w/bmhd.elf" "$bm/build/stubs.o" "$bm/build/bmhd.o" "$bm/build/rtg_stubs.o" "$bm/build/rtg.o" "$bm/build/net_stubs.o" "$bm/build/net.o" "$bm/build/ahi_stubs.o" "$bm/build/ahi.o" "$bm/build/bsdsock_stubs.o" "$bm/build/bsdsock.o" "$bm/build/odfs.o" 2>/dev/null
m68k-linux-gnu-objcopy -O binary "$w/bmhd.elf" "$w/bmhd.bin"
m68k-linux-gnu-nm "$w/bmhd.elf" > "$w/bmhd.sym"
M=$w/musashi
gcc -O1 -w -DM68K_ILLG_HAS_CALLBACK=M68K_OPT_ON -I"$M" -o "$w/rtg_bench" "$here/rtg_bench.c" \
    "$M/m68kcpu.c" "$M/m68kops.c" "$M/m68kdasm.c" "$M/softfloat/softfloat.c" -lm
"$w/rtg_bench" "$w/bmhd.bin" "$w/bmhd.sym"
