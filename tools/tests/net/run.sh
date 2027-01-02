#!/bin/sh
# Pi4000 v1.43: the Amiga's network end to end - uaenet.device (68k, Musashi)
# against the kernel router bm_anet.c. Needs gcc, m68k-linux-gnu-*, git.
set -e
here=$(cd "$(dirname "$0")" && pwd)
top=$here/../../..
w=${TMPDIR:-/tmp}/pi4000-net
rm -rf "$w"; mkdir -p "$w"
m=${TMPDIR:-/tmp}/pi4000-m68k
mkdir -p "$m"
[ -d "$m/musashi" ] || git clone -q --depth 1 https://github.com/kstenerud/Musashi "$m/musashi"
if [ ! -f "$m/musashi/m68kops.c" ]; then (cd "$m/musashi" && gcc -o m68kmake m68kmake.c && ./m68kmake . m68k_in.c >/dev/null); fi
(cd "$top/tools/bmhd" && ./build.sh >/dev/null 2>&1)
sed 's/^\(\s*\)\. = 0;/\1. = 0x100000;/' "$top/tools/bmhd/bmhd.ld" > "$w/bench.ld"
b=$top/tools/bmhd/build
m68k-linux-gnu-ld -q -T "$w/bench.ld" -o "$w/bmhd.elf" "$b/stubs.o" "$b/bmhd.o" "$b/rtg_stubs.o" "$b/rtg.o" "$b/net_stubs.o" "$b/net.o" "$b/ahi_stubs.o" "$b/ahi.o" "$b/bsdsock_stubs.o" "$b/bsdsock.o" "$b/odfs.o" 2>/dev/null
m68k-linux-gnu-objcopy -O binary "$w/bmhd.elf" "$w/bmhd.bin"
m68k-linux-gnu-nm "$w/bmhd.elf" > "$w/bmhd.sym"
sed 's/__asm__ volatile(/ASMSTUB(/' "$top/machine/arm/bm_anet.c" > "$w/bm_anet_host.c"
M=$m/musashi
gcc -O1 -g -w -DBM_ANET_HOST_TEST -DASMSTUB\(...\)='((void)0)' -DM68K_ILLG_HAS_CALLBACK=M68K_OPT_ON \
    -I"$M" -I"$here" -I"$top/machine/arm" -o "$w/net_bench" \
    "$here/net_bench.c" "$w/bm_anet_host.c" \
    "$M/m68kcpu.c" "$M/m68kops.c" "$M/m68kdasm.c" "$M/softfloat/softfloat.c" -lm
"$w/net_bench" "$w/bmhd.bin" "$w/bmhd.sym"
