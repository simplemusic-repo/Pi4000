#!/usr/bin/env bash
# BM-Amiga: Fertiges SD-Image erstellen.
#
# Partitionslayout:
#   Partition 1: FAT32  256 MB  BMAMIGA-BOO  — Pi-Firmware, Emu68, initramfs
#   Partition 2: exFAT  Rest    BM-AMIGA     — amiga/rom/, amiga/adf/, amiga/hdf/,
#                                              amiga/hdd/, amiga/config/
#
# Verwendung:
#   scripts/make-image.sh                    # Standard: 2 GB (256 MB Boot + ~1750 MB Daten)
#   SIZE_MB=4096 scripts/make-image.sh       # 4 GB Image
#   SIZE_MB=8192 scripts/make-image.sh       # 8 GB Image
#   SIZE_MB=256  scripts/make-image.sh       # 256 MB Boot-only (kein exFAT-Data)
#
# Benötigt (als root oder mit sudo): parted, mtools, mkfs.exfat, losetup
#   sudo apt install parted mtools dosfstools exfatprogs

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

VERSION=$(git -C "$REPO_ROOT" describe --always --dirty 2>/dev/null || echo "dev")
OUT="$REPO_ROOT/work/out"
IMG="$OUT/bm-amiga-${SIZE_MB:-2048}mb-$VERSION.img"

# Größe: Standard 2048 MB (256 Boot + ~1750 Daten)
SIZE_MB=${SIZE_MB:-2048}
BOOT_MB=256

FW=${FW:-$REPO_ROOT/work/firmware}
KERNEL=${KERNEL:-$REPO_ROOT/work/build/Emu68.img}
INITRAMFS=${INITRAMFS:-$REPO_ROOT/work/build/initramfs}

# Farben
RED='\033[0;31m'; GRN='\033[0;32m'; YLW='\033[1;33m'; NC='\033[0m'
info()  { echo -e "${GRN}→${NC} $*"; }
warn()  { echo -e "${YLW}⚠${NC} $*"; }
error() { echo -e "${RED}✗${NC} $*" >&2; exit 1; }

echo "========================================"
echo " BM-Amiga SD-Image Builder"
printf " Version : %s\n" "$VERSION"
printf " Größe   : %d MB\n" "$SIZE_MB"
if [[ $SIZE_MB -gt $BOOT_MB ]]; then
    printf " Boot    : %d MB FAT32\n" "$BOOT_MB"
    printf " Daten   : %d MB exFAT\n" "$(( SIZE_MB - BOOT_MB ))"
else
    printf " Layout  : %d MB FAT32 (Boot-only)\n" "$SIZE_MB"
fi
printf " Ausgabe : %s\n" "$IMG"
echo "========================================"
echo ""

# --- Voraussetzungen prüfen ---
for cmd in parted mformat mcopy mmd mkfs.fat; do
    command -v "$cmd" &>/dev/null || error "$cmd fehlt. sudo apt install parted mtools dosfstools"
done

HAVE_EXFAT=0
if command -v mkfs.exfat &>/dev/null; then
    HAVE_EXFAT=1
else
    [[ $SIZE_MB -gt $BOOT_MB ]] && error "mkfs.exfat fehlt. sudo apt install exfatprogs"
fi

[[ -f "$FW/start.elf" ]] || error "$FW/start.elf fehlt → zuerst: scripts/setup.sh"
[[ -f "$FW/fixup.dat"  ]] || error "$FW/fixup.dat fehlt → zuerst: scripts/setup.sh"
[[ -f "$KERNEL"        ]] || error "$KERNEL fehlt → zuerst: scripts/build-kernel.sh"

# initramfs automatisch erstellen
if [[ ! -f "$INITRAMFS" ]]; then
    info "Erstelle initramfs..."
    bash "$SCRIPT_DIR/build-initramfs.sh"
fi
[[ -f "$INITRAMFS" ]] || error "initramfs konnte nicht erstellt werden"

mkdir -p "$OUT"
rm -f "$IMG"

# --- Image-Datei anlegen ---
info "Lege ${SIZE_MB} MB Image an..."
truncate -s "${SIZE_MB}M" "$IMG"

# --- Partitionstabelle (MBR) ---
if [[ $SIZE_MB -gt $BOOT_MB ]]; then
    info "Partitioniere: FAT32 (${BOOT_MB} MB) + exFAT ($(( SIZE_MB - BOOT_MB )) MB)..."
    parted -s "$IMG" \
        mklabel msdos \
        mkpart primary fat32   1MiB   ${BOOT_MB}MiB \
        mkpart primary         ${BOOT_MB}MiB  100%  \
        set 1 boot on
else
    info "Partitioniere: FAT32 (${SIZE_MB} MB, Boot-only)..."
    parted -s "$IMG" \
        mklabel msdos \
        mkpart primary fat32   1MiB   100% \
        set 1 boot on
fi

# --- Boot-Partition formatieren ---
BOOT_OFFSET=$(( 1 * 1024 * 1024 ))              # 1 MiB Start
BOOT_SECTORS=$(( (BOOT_MB - 1) * 1024 * 2 ))    # Sektoren à 512 Byte
P="$IMG@@${BOOT_OFFSET}"

info "Formatiere Boot-Partition (FAT32)..."
mformat -i "$P" -F -T "$BOOT_SECTORS" -v "BMAMIGA-BOO" -h 255 -s 63 ::

# --- Pi Firmware kopieren ---
info "Kopiere Pi-Firmware..."
for f in bootcode.bin start.elf fixup.dat; do
    [[ -f "$FW/$f" ]] && mcopy -i "$P" "$FW/$f" :: || warn "$f nicht gefunden"
done
for f in start4.elf fixup4.dat start4cd.elf fixup4cd.dat LICENCE.broadcom COPYING.linux \
         bcm2710-rpi-3-b.dtb bcm2710-rpi-3-b-plus.dtb \
         bcm2710-rpi-zero-2-w.dtb \
         bcm2711-rpi-4-b.dtb bcm2711-rpi-400.dtb bcm2711-rpi-cm4.dtb; do
    [[ -f "$FW/$f" ]] && mcopy -i "$P" "$FW/$f" :: 2>/dev/null || true
done
if [[ -d "$FW/overlays" ]]; then
    mmd -i "$P" ::overlays 2>/dev/null || true
    for dtbo in "$FW/overlays/"*.dtbo; do
        [[ -f "$dtbo" ]] && mcopy -i "$P" "$dtbo" ::overlays/ 2>/dev/null || true
    done
fi

# --- Boot-Konfiguration ---
info "Schreibe Boot-Konfiguration..."
mcopy -i "$P" "$REPO_ROOT/image/config.txt" ::

# cmdline.txt
{
    tr -d '\r\n' < "$REPO_ROOT/image/cmdline.txt"
    [[ $SIZE_MB -gt $BOOT_MB ]] && printf ' datapart=exfat'
    printf '\n'
} > "$OUT/cmdline.txt"
mcopy -i "$P" "$OUT/cmdline.txt" ::cmdline.txt

# --- Emu68 Kernel + initramfs ---
KERN_SIZE=$(stat -c %s "$KERNEL" | numfmt --to=iec 2>/dev/null || stat -c %s "$KERNEL")
INIT_SIZE=$(stat -c %s "$INITRAMFS" | numfmt --to=iec 2>/dev/null || stat -c %s "$INITRAMFS")
info "Kopiere Emu68 Kernel (${KERN_SIZE}B)..."
mcopy -i "$P" "$KERNEL" ::Emu68.img
info "Kopiere initramfs (${INIT_SIZE}B)..."
mcopy -i "$P" "$INITRAMFS" ::initramfs

# --- Daten-Partition (exFAT) ---
if [[ $SIZE_MB -gt $BOOT_MB && $HAVE_EXFAT -eq 1 ]]; then
    DATA_OFFSET=$(( BOOT_MB * 1024 * 1024 ))
    DATA_SIZE=$(( (SIZE_MB - BOOT_MB) * 1024 * 1024 ))

    info "Formatiere Daten-Partition (exFAT, $(( DATA_SIZE / 1024 / 1024 )) MB)..."

    TMPDEV=""
    MNTPT=""
    cleanup() {
        [[ -n "$MNTPT" ]] && { umount "$MNTPT" 2>/dev/null || true; rmdir "$MNTPT" 2>/dev/null || true; }
        [[ -n "$TMPDEV" ]] && losetup -d "$TMPDEV" 2>/dev/null || true
    }
    trap cleanup EXIT

    TMPDEV=$(losetup --find --show --offset "$DATA_OFFSET" --sizelimit "$DATA_SIZE" "$IMG")
    mkfs.exfat -n "BM-AMIGA" "$TMPDEV" >/dev/null

    MNTPT=$(mktemp -d)
    # exFAT mounten: erst Kernel-Modul, dann FUSE-Fallback
    if ! mount -t exfat "$TMPDEV" "$MNTPT" 2>/dev/null; then
        if command -v mount.exfat-fuse &>/dev/null; then
            mount.exfat-fuse "$TMPDEV" "$MNTPT"
        elif command -v mount.exfat &>/dev/null; then
            mount.exfat "$TMPDEV" "$MNTPT"
        else
            error "Kann exFAT nicht mounten. Bitte exfat-fuse installieren: sudo apt install exfat-fuse"
        fi
    fi

    info "Erstelle Verzeichnisstruktur auf Daten-Partition..."
    mkdir -p "$MNTPT/amiga/rom" "$MNTPT/amiga/adf" "$MNTPT/amiga/hdf" \
             "$MNTPT/amiga/hdd" "$MNTPT/amiga/config"

    # ROMs kopieren (Kick31 für Test, bei Release weglassen)
    ROM_COPIED=0
    for rom in "$REPO_ROOT/work/amiga/rom/"kick31.rom "$REPO_ROOT/work/amiga/rom/"kick13.rom; do
        if [[ -f "$rom" ]]; then
            cp "$rom" "$MNTPT/amiga/rom/"
            info "  ROM: $(basename "$rom")"
            ROM_COPIED=1
        fi
    done
    [[ $ROM_COPIED -eq 0 ]] && warn "Keine ROM-Dateien in work/amiga/rom/ — bitte manuell ablegen"

    # ADFs kopieren
    ADF_COUNT=0
    for adf in "$REPO_ROOT/work/amiga/adf/"*.adf; do
        if [[ -f "$adf" ]]; then
            cp "$adf" "$MNTPT/amiga/adf/"
            info "  ADF: $(basename "$adf")"
            ADF_COUNT=$(( ADF_COUNT + 1 ))
        fi
    done
    [[ $ADF_COUNT -eq 0 ]] && warn "Keine ADF-Dateien in work/amiga/adf/ — bitte manuell ablegen"

    umount "$MNTPT"; MNTPT=""
    losetup -d "$TMPDEV"; TMPDEV=""
    trap - EXIT

elif [[ $SIZE_MB -gt $BOOT_MB ]]; then
    warn "mkfs.exfat nicht verfügbar — Daten-Partition wird NICHT formatiert"
    warn "Bitte manuell: sudo mkfs.exfat -n BM-AMIGA /dev/sdX2"
fi

# --- Fertig ---
IMGSIZE=$(stat -c %s "$IMG")
echo ""
echo "========================================"
echo " Image fertig!"
printf " Datei  : %s\n" "$IMG"
printf " Größe  : %d MB\n" "$(( IMGSIZE / 1024 / 1024 ))"
echo "========================================"
echo ""
echo " Auf SD-Karte schreiben:"
echo "   Linux : sudo dd if=$IMG of=/dev/sdX bs=4M status=progress"
echo "   macOS : sudo dd if=$IMG of=/dev/rdiskN bs=4m"
echo "   Windows: balenaEtcher"
echo ""
if [[ $SIZE_MB -gt $BOOT_MB ]]; then
    echo " ROMs:  DATA:amiga/rom/kick31.rom (oder kick13.rom)"
    echo " ADFs:  DATA:amiga/adf/*.adf"
    echo " OSD:   Ctrl+Alt+F12"
fi
