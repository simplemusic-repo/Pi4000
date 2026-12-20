#!/usr/bin/env bash
# Pi4000: the card for the Raspberry Pi 500 (docs/PI500.md):
# the real kernel with AROS -> work/out/Pi500-amiga-test.img
#
# make-image.sh makes the card as for the other Pis: only the boot partition,
# Pi4000 makes the data partition on the first start (EXFAT_MB=512: right away,
# 512 MB large, with the log switched on);
# then the boot files are replaced by the Pi 500's. Needs the Pi 500 kernel
# (PI=500 scripts/build-kernel.sh) and the firmware files of scripts/setup.sh.

set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
B="$ROOT/work/build"; FW="$ROOT/work/firmware"; OUT="$ROOT/work/out"
K="$B/Emu68-pi500.img"; IMG="$OUT/Pi500-amiga-test.img"
for f in "$K" "$FW/bcm2712-rpi-500.dtb" "$FW/overlays/bcm2712d0.dtbo"; do
    [[ -f "$f" ]] || { echo "ERROR: $f is missing" >&2; exit 1; }
done

# make-image.sh always writes the release's file name: put a release image
# that is already there aside
REL="$OUT/Pi4000v$(cat "$ROOT/VERSION").img"
W=$(mktemp -d); KEEP=
back() { if [[ -n "$KEEP" ]]; then mv -f "$KEEP" "$REL"; fi; rm -rf "$W"; }
trap back EXIT
if [[ -f "$REL" ]]; then mv "$REL" "$REL.keep"; KEEP="$REL.keep"; fi
EXFAT_MB="${EXFAT_MB:-0}" WITH_LOG=1 KERNEL="$K" KERNEL4="$K" bash "$ROOT/scripts/make-image.sh" > "$W/log" \
    || { cat "$W/log" >&2; exit 1; }
mv -f "$REL" "$IMG"

# the "fb" node off, or the firmware sets up no picture (build-pi500.sh)
DTB="$W/bcm2712-rpi-500.dtb"
cp "$FW/bcm2712-rpi-500.dtb" "$DTB"
fdtput -t s "$DTB" "$(fdtget -t s "$DTB" /__symbols__ fb)" status disabled

P="$IMG@@1M"
mdeltree -i "$P" ::overlays
mdel -i "$P" '::*.elf' '::fixup*.dat' ::bootcode.bin '::bcm27*.dtb' '::kernel-pi*.img' \
    ::config.txt ::cmdline.txt ::floppy.txt
mcopy -i "$P" "$ROOT/image/pi500/config-amiga.txt" ::config.txt
mcopy -i "$P" "$K" ::kernel-pi500.img
mcopy -i "$P" "$DTB" ::
mmd -i "$P" ::overlays
mcopy -i "$P" "$FW/overlays/bcm2712d0.dtbo" ::overlays/
mdir -b -i "$P" ::
echo "Done: $IMG"
