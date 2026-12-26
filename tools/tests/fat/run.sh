#!/usr/bin/env bash
# v1.69: the card's file system under random use, exFAT (as Pi4000 makes it) and FAT32
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); top=$(cd "$here/../../.." && pwd)
w=$(mktemp -d); trap 'rm -rf "$w"' EXIT
gcc -O1 -g -w -fsanitize=address,undefined -DBM_FAT_HOST_TEST -I"$top/machine/arm" -I"$here/../stub" -o "$w/t" \
    "$here/stress.c" "$here/../sd_file.c" "$top/machine/arm/bm_fat.c"
for seed in ${SEEDS:-1 2 3 4 5 6 7 8 9 10}; do
    rm -f "$w/i.img" "$w/p.img"; truncate -s 24G "$w/i.img"; truncate -s 24575M "$w/p.img"
    parted -s "$w/i.img" mklabel msdos mkpart primary ntfs 1MiB 100% 2>/dev/null
    mkfs.exfat -c 128K "$w/p.img" >/dev/null
    dd if="$w/p.img" of="$w/i.img" bs=1M seek=1 count=40 conv=notrunc status=none
    "$w/t" "$w/i.img" "$seed" "${N:-5000}" >/dev/null
    python3 -I "$here/check.py" "$w/i.img" 1048576 | sed "s/^/exFAT $seed: /"
done
for seed in 1 2 3; do
    rm -f "$w/i.img" "$w/p.img"; truncate -s 3G "$w/i.img"
    parted -s "$w/i.img" mklabel msdos mkpart primary fat32 1MiB 100% 2>/dev/null
    mkfs.fat -F 32 -s 8 --offset 2048 "$w/i.img" >/dev/null
    "$w/t" "$w/i.img" "$seed" 2500 >/dev/null
    dd if="$w/i.img" of="$w/p.img" bs=1M skip=1 conv=sparse status=none
    fsck.fat -n "$w/p.img" > "$w/fsck" || { cat "$w/fsck"; echo "FAIL FAT32 $seed"; exit 1; }
    echo "FAT32 $seed: $(tail -1 "$w/fsck" | sed 's/.*: //')"
done
echo "PASS card file system"
