#!/usr/bin/env bash
# Host test: first start on a card image with only the boot partition
set -euo pipefail
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
gcc -O1 -g -Wall -Wextra -DBM_FAT_HOST_TEST -I../../machine/arm -o "$T/t" mkfs_test.c sd_file.c ../../machine/arm/bm_fat.c ../../machine/arm/bm_mkfs.c
SIZE=${1:-2G}
IMG="$T/sd.img"
truncate -s "$SIZE" "$IMG"
parted -s "$IMG" mklabel msdos mkpart primary fat32 4MiB 260MiB 2>/dev/null
mkfs.fat -F 32 --offset 8192 "$IMG" $(( (260-4)*1024 )) >/dev/null
P="-i $IMG@@$((8192*512))"
mmd $P ::pi4000 ::pi4000/daten ::pi4000/daten/amiga ::pi4000/daten/amiga/rom ::pi4000/daten/amiga/hdf ::pi4000/daten/amiga/hdd ::pi4000/daten/amiga/hdd/RTG
mcopy $P ../../image/roms/aros-rom.bin ../../image/roms/aros-ext.bin ::pi4000/daten/amiga/rom/
mcopy $P ../../image/rtg/VideoCore.card ../../image/rtg/LIESMICH.txt ::pi4000/daten/amiga/hdd/RTG/
"$T/t" "$IMG" ${2:-}
parted -s "$IMG" unit s print | tail -4
START=$(parted -s -m "$IMG" unit s print | awk -F: '$1==2{print $2}' | tr -d s)
dd if="$IMG" of="$T/p2.img" bs=512 skip="$START" status=none conv=sparse
fsck.exfat -n "$T/p2.img"
dump.exfat "$T/p2.img" 2>/dev/null | head -20 || true
cmp <(dd if="$IMG" bs=512 skip=$((START)) count=1 status=none | head -c 11 | tail -c 8) <(printf 'EXFAT   ') && echo "VBR ok"
