#!/bin/sh
# Pi4000 v1.42: the CD drive end to end - bmhd.device (68k, Musashi) against
# bm_cd.c + bm_fat.c on a FAT32 card image with test discs.
# Needs: gcc, m68k-linux-gnu-*, mtools, parted, mkfs.fat, python3 + pycdlib, git.
set -e
here=$(cd "$(dirname "$0")" && pwd)
top=$here/../../..
w=${TMPDIR:-/tmp}/pi4000-cd
rm -rf "$w"; mkdir -p "$w/discs"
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
python3 "$here/mkdiscs.py" "$w/discs" >/dev/null
# the card: MBR, one FAT32 partition, amiga/iso with the discs
truncate -s 120M "$w/sd.img"
parted -s "$w/sd.img" mklabel msdos mkpart primary fat32 1MiB 100%
dd if=/dev/zero of="$w/p.img" bs=1M count=119 status=none
mkfs.fat -F 32 "$w/p.img" >/dev/null
mmd -i "$w/p.img" ::amiga ::amiga/iso ::amiga/iso/Raw ::amiga/iso/Mixed ::amiga/iso/Music
mcopy -i "$w/p.img" "$w/discs/test.iso" "$w/discs/xa.bin" "$w/discs/plain.bin" ::amiga/iso/
mcopy -i "$w/p.img" "$w/discs/Raw/raw.bin" "$w/discs/Raw/raw.cue" ::amiga/iso/Raw/
mcopy -i "$w/p.img" "$w/discs/Mixed/data.bin" "$w/discs/Mixed/audio.bin" "$w/discs/Mixed/mixed.cue" ::amiga/iso/Mixed/
mcopy -i "$w/p.img" "$w/discs/Music/music.bin" "$w/discs/Music/music.cue" ::amiga/iso/Music/
dd if="$w/p.img" of="$w/sd.img" bs=1M seek=1 conv=notrunc status=none
sed 's/__asm__ volatile(/ASMSTUB(/' "$top/machine/arm/bm_cd.c" > "$w/bm_cd_host.c"
# v2.05: .chd - libchdr as the kernel has it
L=$top/machine/arm/ext/libchdr
mkdir -p "$w/chd"
for f in "$top/machine/arm/bm_chd.c" "$L"/src/*.c "$L/deps/lzma-26.02/src/LzmaDec.c" "$L/deps/zstd-1.6.0/zstddeclib.c" "$top/machine/arm/bm_inflate.c"; do
    gcc -O2 -w -DBM_CHD_HOST_TEST -DDR_FLAC_NO_SIMD -DZSTD_DISABLE_ASM=1 -include "$top/machine/arm/bm_chd_port.h" -c -o "$w/chd/$(basename "$f" .c).o" "$f"
done
M=$m/musashi
gcc -O1 -g -w -DODFS_FILE="\"$top/image/hdd/tools/cd-rom/L/ODFileSystem020\"" -DBM_FAT_HOST_TEST -DCDDA_TEST_CLOCK -DASMSTUB\(...\)='((void)0)' -DM68K_ILLG_HAS_CALLBACK=M68K_OPT_ON \
    -I"$M" -I"$here/../stub" -I"$top/machine/arm" -o "$w/cd_bench" \
    "$here/cd_bench.c" "$w/bm_cd_host.c" "$w"/chd/*.o "$here/../sd_file.c" "$top/machine/arm/bm_fat.c" \
    "$M/m68kcpu.c" "$M/m68kops.c" "$M/m68kdasm.c" "$M/softfloat/softfloat.c" -lm
"$w/cd_bench" "$w/sd.img" "$w/bmhd.bin" "$w/bmhd.sym" "$w/discs/test.iso" "$w/discs"
# v1.68: the same drive with two real threads, core 2 and core 3
gcc -O1 -g -w -fsanitize=address,undefined -fno-sanitize-recover=undefined -DBM_FAT_HOST_TEST -DCDDA_TEST_CLOCK -DASMSTUB\(...\)='((void)0)' \
    -I"$here/../stub" -I"$top/machine/arm" -o "$w/race" "$here/race.c" "$w/bm_cd_host.c" "$w"/chd/*.o "$here/../sd_file.c" "$top/machine/arm/bm_fat.c" -lm -lpthread
ASAN_OPTIONS=detect_leaks=0 "$w/race" "$w/sd.img" | grep -v '^\[BM-'
