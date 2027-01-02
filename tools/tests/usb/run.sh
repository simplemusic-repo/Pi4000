#!/bin/sh
# Pi4000 v1.57: USB sticks on the PC - the Bulk-Only Transport against a
# simulated stick, and the drive USB0: against FAT32 / exFAT stick images.
# Needs: gcc, mkfs.vfat, mkfs.exfat, mtools, parted.
set -e
here=$(cd "$(dirname "$0")" && pwd)
top=$here/../../..
A=$top/machine/arm
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
gcc -O1 -Wall -Wextra -o "$T/msc" "$here/msc_test.c" "$A/bm_msc.c"
"$T/msc"
sed 's/__asm__ volatile(/ASMSTUB(/' "$A/bm_hd.c" > "$T/bm_hd_host.c"
sed 's/__asm__ volatile(/ASMSTUB(/' "$A/bm_cd.c" > "$T/bm_cd_host.c"
gcc -O1 -g -w -DBM_FAT_HOST_TEST -DASMSTUB\(...\)='((void)0)' -I"$top/tools/tests/stub" -I"$A" -o "$T/u" \
    "$here/usbd_test.c" "$top/tools/tests/sd_file.c" "$A/bm_fat.c" "$A/bm_fat_usb.c" "$T/bm_hd_host.c" "$T/bm_cd_host.c" "$top/tools/tests/stub/no_chd.c"
# the card, with a CD image (sector n is full of bytes n), and three sticks
dd if=/dev/zero of="$T/c.img" bs=1M count=63 status=none
mkfs.vfat -F 32 "$T/c.img" >/dev/null
python3 -c "import sys; sys.stdout.buffer.write(b''.join(bytes([i])*2048 for i in range(100)))" > "$T/test.iso"
mmd -i "$T/c.img" ::amiga ::amiga/iso
mcopy -i "$T/c.img" "$T/test.iso" ::amiga/iso/test.iso
truncate -s 64M "$T/sd.img"
parted -s "$T/sd.img" mklabel msdos mkpart primary fat32 1MiB 100%
dd if="$T/c.img" of="$T/sd.img" bs=1M seek=1 conv=notrunc status=none
dd if=/dev/zero of="$T/fat32.img" bs=1M count=64 status=none
mkfs.vfat -F 32 -n MYSTICK "$T/fat32.img" >/dev/null           # no partition table
printf 'Hello from the stick\n' > "$T/readme.txt"
head -c 300000 /dev/urandom > "$T/game.lha"
mmd -i "$T/fat32.img" ::Games
mcopy -i "$T/fat32.img" "$T/readme.txt" ::readme.txt
mcopy -i "$T/fat32.img" "$T/game.lha" ::Games/game.lha
truncate -s 128M "$T/exfat.img"
parted -s "$T/exfat.img" mklabel msdos mkpart primary 1MiB 100%
printf '\007' | dd of="$T/exfat.img" bs=1 seek=450 conv=notrunc status=none
dd if=/dev/zero of="$T/p.img" bs=1M count=127 status=none
mkfs.exfat -q -L EXSTICK "$T/p.img" >/dev/null
dd if="$T/p.img" of="$T/exfat.img" bs=1M seek=1 conv=notrunc status=none
truncate -s 16M "$T/empty.img"
"$T/u" "$T/sd.img" "$T/fat32.img" "$T/exfat.img" "$T/empty.img" "$T/game.lha"
# v2.05: hard disks, CDs and floppies on the stick, with the real menu code
sed 's/__asm__ volatile(/ASMSTUB(/g' "$A/bm_cfg.c" > "$T/bm_cfg_host.c"
gcc -O1 -g -w -fsanitize=address,undefined -fno-sanitize-recover=undefined -DBM_CFG_HOST_TEST -DBM_FAT_HOST_TEST -DASMSTUB\(...\)='((void)0)' \
    -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$top/tools/tests/stub" -I"$A" -I"$T" -o "$T/h" "$here/usbhd_test.c" "$A/bm_inflate.c" \
    "$top/tools/tests/sd_file.c" "$A/bm_fat.c" "$A/bm_fat_usb.c" "$T/bm_hd_host.c" "$T/bm_cd_host.c" "$top/tools/tests/stub/no_chd.c" $EXTRA
mmd -i "$T/c.img" ::amiga/config ::amiga/hdf ::amiga/hdd ::amiga/hdd/Folder ::amiga/adf
python3 - "$T" <<'P'
import sys
t = sys.argv[1]
open(t + "/Card.hdf", "wb").write(b"\xca" * (1 << 20)); open(t + "/Card.adf", "wb").write(b"\xcb" * 901120); open(t + "/A4000.uae", "w").write("chipset=aga\n")
P
mcopy -i "$T/c.img" "$T/Card.hdf" ::amiga/hdf/; mcopy -i "$T/c.img" "$T/Card.adf" ::amiga/adf/; mcopy -i "$T/c.img" "$T/A4000.uae" ::amiga/config/
mmove -i "$T/c.img" ::amiga/iso/test.iso ::amiga/iso/card.iso
dd if="$T/c.img" of="$T/sd.img" bs=1M seek=1 conv=notrunc status=none
for n in 1 2; do
    dd if=/dev/zero of="$T/f$n.img" bs=1M count=64 status=none; mkfs.vfat -F 32 -n STICK "$T/f$n.img" >/dev/null
    dd if=/dev/zero of="$T/x$n.img" bs=1M count=64 status=none; mkfs.exfat -q -L STICK "$T/x$n.img" >/dev/null
done
ASAN_OPTIONS=detect_leaks=0 "$T/h" "$T/sd.img" "$T/f1.img" "$T/f2.img" "$T/x1.img" "$T/x2.img" | grep -v '^\['
