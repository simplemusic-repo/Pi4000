#!/usr/bin/env bash
# Host test of folder drives: a Mac-like tree on exFAT, browsed like Workbench.
#   run_hd_test.sh MANIFEST UAE [macify]
set -euo pipefail
cd "$(dirname "$0")"
T=${HDT:-$(mktemp -d)}
sed 's/__asm__ volatile(/ASMSTUB(/' ../../machine/arm/bm_hd.c > "$T/bm_hd_host.c"
gcc -O1 -g -w -DBM_FAT_HOST_TEST -DASMSTUB\(...\)='((void)0)' -Istub -I../../machine/arm -o "$T/t" \
    hd_test.c sd_file.c ../../machine/arm/bm_fat.c "$T/bm_hd_host.c"
IMG="$T/sd.img"
truncate -s 300M "$IMG"
parted -s "$IMG" mklabel msdos mkpart primary fat32 1MiB 100%
parted -s "$IMG" set 1 lba on; printf '\x07' | dd of="$IMG" bs=1 seek=450 conv=notrunc status=none
dd if=/dev/zero of="$T/p.img" bs=1M count=299 status=none
mkfs.exfat -q "$T/p.img" >/dev/null; dd if="$T/p.img" of="$IMG" bs=1M seek=1 conv=notrunc status=none
printf 'D\t0\tamiga\nD\t0\tamiga/hdd\nD\t0\tamiga/hdd/RTG\nF\t25400\tamiga/hdd/RTG/VideoCore.card\nF\t2065\tamiga/hdd/RTG/LIESMICH.txt\nD\t0\tamiga/hdd/Games\n' > "$T/base.txt"
"$T/t" fill "$IMG" "$T/base.txt" ""
"$T/t" fill "$IMG" "$1" "amiga/hdd/Games"
if [[ "${3:-}" == macify ]]; then python3 macify.py "$IMG" 2048; fi
timeout 120 "$T/t" walk "$IMG" "$2"
if [[ -n "${HD_WRITE:-}" ]]; then dd if="$IMG" of="$T/p.img" bs=1M skip=1 status=none; fsck.exfat -n "$T/p.img" | tail -2; fi
