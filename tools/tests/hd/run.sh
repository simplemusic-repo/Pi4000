#!/bin/sh
# Pi4000 v1.51: SCSI commands on the hard disks (HD_SCSICMD) and the log
# lines for an RDB's partitions - bmhd.device (68k, Musashi) against a disk
# in RAM (issue #23). Needs: gcc, m68k-linux-gnu-*, git.
set -e
here=$(cd "$(dirname "$0")" && pwd)
top=$here/../../..
w=${TMPDIR:-/tmp}/pi4000-hd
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
M=$m/musashi
gcc -O1 -g -w -DM68K_ILLG_HAS_CALLBACK=M68K_OPT_ON -I"$M" -I"$here/../stub" -I"$top/machine/arm" -o "$w/hd_bench" \
    "$here/hd_bench.c" "$M/m68kcpu.c" "$M/m68kops.c" "$M/m68kdasm.c" "$M/softfloat/softfloat.c" -lm
"$w/hd_bench" "$w/bmhd.bin" "$w/bmhd.sym"
