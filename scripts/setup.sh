#!/usr/bin/env bash
# BM-Amiga: Raspberry Pi Firmware herunterladen.
#
# Lädt die benötigten Pi-Firmware-Dateien (bootcode.bin, start*.elf, fixup*.dat,
# overlays/) aus dem offiziellen Raspberry Pi Firmware-Repository in
# work/firmware/.
#
# Benötigt: curl oder wget, git (optional für vollständigen Clone)
#
# Verwendung:
#   scripts/setup.sh            # lädt aktuelle Firmware
#   scripts/setup.sh --git      # vollständiger git-Clone (langsamer, vollständig)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
FW_DIR="$REPO_ROOT/work/firmware"
FW_URL="https://github.com/raspberrypi/firmware/raw/master/boot"

mkdir -p "$FW_DIR"

# Prüfe ob Git-Clone gewünscht
if [[ "${1:-}" == "--git" ]]; then
    echo "Klone Raspberry Pi Firmware via git (sparse checkout)..."
    if [[ -d "$REPO_ROOT/work/firmware-git/.git" ]]; then
        git -C "$REPO_ROOT/work/firmware-git" pull
    else
        git clone --depth=1 --filter=blob:none --sparse \
            https://github.com/raspberrypi/firmware.git \
            "$REPO_ROOT/work/firmware-git"
        git -C "$REPO_ROOT/work/firmware-git" sparse-checkout set boot
    fi
    rsync -a --exclude="*.img" "$REPO_ROOT/work/firmware-git/boot/" "$FW_DIR/"
    echo "Firmware bereit in $FW_DIR"
    exit 0
fi

# Einzelne Dateien herunterladen (schneller)
# Download-Funktion: curl oder wget
dl() {
    local url="$1" dest="$2"
    if command -v curl &>/dev/null; then
        curl -fsSL --retry 3 -o "$dest" "$url"
    elif command -v wget &>/dev/null; then
        wget -qO "$dest" "$url"
    else
        echo "FEHLER: curl oder wget benötigt." >&2
        exit 1
    fi
}

echo "Lade Raspberry Pi Firmware nach $FW_DIR ..."

# Kern-Bootdateien für Pi 3, Pi 4, Pi Zero 2 W
FW_FILES=(
    bootcode.bin
    fixup.dat
    fixup_cd.dat
    fixup_x.dat
    fixup4.dat
    fixup4cd.dat
    fixup4x.dat
    start.elf
    start_cd.elf
    start_x.elf
    start4.elf
    start4cd.elf
    start4x.elf
    bcm2710-rpi-3-b.dtb
    bcm2710-rpi-3-b-plus.dtb
    bcm2710-rpi-zero-2-w.dtb
    bcm2711-rpi-4-b.dtb
    bcm2711-rpi-400.dtb
)

TOTAL=${#FW_FILES[@]}
N=0
for f in "${FW_FILES[@]}"; do
    N=$(( N + 1 ))
    dest="$FW_DIR/$f"
    if [[ -f "$dest" ]]; then
        echo "  [$N/$TOTAL] $f (vorhanden, übersprungen)"
        continue
    fi
    echo "  [$N/$TOTAL] $f ..."
    dl "$FW_URL/$f" "$dest" || { echo "    WARNUNG: $f nicht verfügbar — übersprungen" >&2; rm -f "$dest"; }
done

# Overlays-Verzeichnis
mkdir -p "$FW_DIR/overlays"
# Lade nur das minimale Overlay das für AGA-STORM nötig ist
# (overlay-Liste kann später erweitert werden)
for ov in overlay_map.dtb; do
    dest="$FW_DIR/overlays/$ov"
    if [[ ! -f "$dest" ]]; then
        echo "  overlays/$ov ..."
        dl "$FW_URL/overlays/$ov" "$dest" \
            || { echo "    WARNUNG: overlays/$ov nicht verfügbar" >&2; rm -f "$dest"; }
    fi
done

echo ""
echo "Firmware bereit in $FW_DIR"
echo "Nächster Schritt: scripts/build-initramfs.sh && scripts/make-image.sh"
