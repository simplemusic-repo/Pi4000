#!/usr/bin/env bash
# Host test of the FAT writer: image with partition 1 = FAT32 (or exFAT with "exfat")
set -euo pipefail
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
gcc -O1 -g -Wall -Wextra -DBM_FAT_HOST_TEST -o "$T/t" fat_test.c sd_file.c ../../machine/arm/bm_fat.c
IMG="$T/sd.img"
truncate -s 300M "$IMG"
parted -s "$IMG" mklabel msdos mkpart primary fat32 1MiB 100%
OFF=$((2048*512))
if [[ "${1:-fat32}" == exfat ]]; then
  parted -s "$IMG" set 1 lba on; printf '\x07' | dd of="$IMG" bs=1 seek=450 conv=notrunc status=none
  LOOP="$T/p.img"; dd if=/dev/zero of="$LOOP" bs=1M count=299 status=none
  mkfs.exfat -q "$LOOP" >/dev/null; dd if="$LOOP" of="$IMG" bs=1M seek=1 conv=notrunc status=none
else
  mkfs.fat -F 32 -S 512 -s 8 --offset 2048 "$IMG" >/dev/null
fi
"$T/t" "$IMG"
set +o pipefail
if [[ "${1:-fat32}" == exfat ]]; then
  dd if="$IMG" of="$T/p.img" bs=1M skip=1 status=none; fsck.exfat -n "$T/p.img"
  mkdir -p "$T/m"; if mount.exfat-fuse -o ro "$T/p.img" "$T/m" 2>/dev/null; then ls -la "$T/m/amiga/hdd/Work" | head -6; cat "$T/m/amiga/hdd/Work/hello world.TXT"; ls "$T/m/amiga/hdd/Work" | wc -l; cp "$T/m/amiga/hdd/Other/Moved/Gross.bin" "$T/g.bin"; umount "$T/m"; else echo "no fuse mount"; fi
else
  dd if="$IMG" of="$T/p.img" bs=1M skip=1 status=none; fsck.fat -n -v "$T/p.img" | tail -3
  mdir -i "$T/p.img" ::amiga/hdd/Work | head -8; mtype -i "$T/p.img" "::amiga/hdd/Work/hello world.TXT"
  mdir -i "$T/p.img" ::amiga/hdd/Other/Moved
  mcopy -n -i "$T/p.img" "::amiga/hdd/Other/Moved/Gross.bin" "$T/g.bin"; ls -la "$T/g.bin"
fi
if [[ -f "$T/g.bin" ]]; then
python3 - "$T/g.bin" <<'P'
import sys
d=open(sys.argv[1],'rb').read()
exp=bytes(((i*7+(i>>9))&255) for i in range(3*1024*1024+777))
print("content", "OK" if d==exp else "WRONG")
P
fi
