#!/usr/bin/env bash
# BM-Amiga: SD-Image erstellen — FAT32 Boot-Partition + exFAT Daten-Partition.
#
# Erste-Start-Verhalten: die Datenpartition wird beim ersten Start vom Kernel
# angelegt (cmdline.txt: datapart=exfat) und die amiga/-Ordner dorthin
# verschoben.
#
# LAYOUT=exfat (Standard): 256 MB Boot-only, Datenpartition beim ersten Start.
# LAYOUT=fat32: 1 GB einzige FAT32-Partition, wächst beim ersten Start.
#
# Benötigt: parted, mtools (mformat, mcopy, mmd).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

VERSION=$(git -C "$REPO_ROOT" describe --always --dirty 2>/dev/null || echo dev)
OUT="$REPO_ROOT/work/out"
IMG="$OUT/bm-amiga-$VERSION.img"

LAYOUT=${LAYOUT:-exfat}
if [[ $LAYOUT == exfat ]]; then SIZE_MB=${SIZE_MB:-256}; else SIZE_MB=${SIZE_MB:-1024}; fi

FW=${FW:-$REPO_ROOT/work/firmware}
KERNEL=${KERNEL:-$REPO_ROOT/work/build/Emu68.img}
INITRAMFS=${INITRAMFS:-$REPO_ROOT/work/build/initramfs}

# Prüfen ob Firmware vorhanden
for f in bootcode.bin start.elf fixup.dat; do
    [[ -f $FW/$f ]] || { echo "Fehler: $FW/$f fehlt (scripts/setup.sh ausführen)"; exit 1; }
done
[[ -f $KERNEL ]] || { echo "Fehler: $KERNEL fehlt (Emu68 erst bauen)"; exit 1; }

# initramfs (ROM + optionale Boot-ADF) vorbereiten falls noch nicht vorhanden
if [[ ! -f $INITRAMFS ]]; then
    echo "Erstelle initramfs (ROM ohne Boot-ADF)..."
    bash "$SCRIPT_DIR/build-initramfs.sh"
fi

mkdir -p "$OUT"
rm -f "$IMG"
truncate -s "${SIZE_MB}M" "$IMG"    # sparse
parted -s "$IMG" mklabel msdos mkpart primary fat32 1MiB 100% set 1 boot on

P="$IMG@@1M"
if [[ $LAYOUT == exfat ]]; then
    # Boot-only; Datenpartition wird beim ersten Start als exFAT angelegt
    mformat -i "$P" -F -v BMAMIGA-BOOT ::
elif (( SIZE_MB >= 1024 )); then
    # 8 KB Cluster, FAT groß genug für 256 GB — Partition wächst beim ersten Start
    mformat -i "$P" -F -c 16 -L 262145 -H 2048 -v BMAMIGA ::
else
    mformat -i "$P" -F -v BMAMIGA ::
fi

# Pi-Firmware: Pi 3 / Zero 2 W (start.elf), Pi 4 / 400 (start4.elf)
mcopy -i "$P" "$FW/bootcode.bin" "$FW/start.elf" "$FW/fixup.dat" "$FW/LICENCE.broadcom" ::
for f in start4.elf fixup4.dat COPYING.linux \
         bcm2710-rpi-zero-2-w.dtb \
         bcm2711-rpi-4-b.dtb bcm2711-rpi-400.dtb bcm2711-rpi-cm4.dtb \
         bcm2712-rpi-5-b.dtb bcm2712d0-rpi-5-b.dtb; do
    [[ -f $FW/$f ]] && mcopy -i "$P" "$FW/$f" ::
done
if [[ -f $FW/overlays/bcm2712d0.dtbo ]]; then
    mmd -i "$P" ::overlays
    mcopy -i "$P" "$FW/overlays/bcm2712d0.dtbo" ::overlays/
fi

# Boot-Konfiguration
mcopy -i "$P" "$REPO_ROOT/image/config.txt" ::
if [[ $LAYOUT == exfat ]]; then
    printf '%s datapart=exfat\n' "$(tr -d '\r\n' < "$REPO_ROOT/image/cmdline.txt")" > "$OUT/cmdline.txt"
    mcopy -i "$P" "$OUT/cmdline.txt" ::cmdline.txt
else
    mcopy -i "$P" "$REPO_ROOT/image/cmdline.txt" ::
fi

# Emu68 Kernel — config.txt erwartet kernel=Emu68.img
mcopy -i "$P" "$KERNEL" ::Emu68.img

# initramfs — Kickstart ROM (+ optionale Boot-ADF), config.txt: initramfs initramfs
mcopy -i "$P" "$INITRAMFS" ::initramfs

# Amiga-Datenordner: rom, adf, hdf, hdd, config
# (beim exFAT-Layout werden diese beim ersten Start auf die Datenpartition verschoben)
mmd -i "$P" \
    ::amiga \
    ::amiga/rom \
    ::amiga/adf \
    ::amiga/hdf \
    ::amiga/hdd \
    ::amiga/config

# Standard-Konfig (falls vorhanden)
if [[ -d $REPO_ROOT/image/config ]]; then
    mcopy -i "$P" "$REPO_ROOT"/image/config/*.cfg ::amiga/config/ 2>/dev/null || true
fi

# bm-amiga.ini — minimale Startkonfiguration
printf 'adf_slots=4\r\nlang=de\r\n' > "$OUT/bm-amiga.ini"
mcopy -i "$P" "$OUT/bm-amiga.ini" ::amiga/bm-amiga.ini

mdir -i "$P" -/ ::
echo ""
echo "Image erstellt: $IMG"
