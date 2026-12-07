#!/usr/bin/env bash
# BM-Amiga: Fertiges SD-Image erstellen.
#
# Partitionslayout:
#   Partition 1: FAT32  256 MB   BMAMIGA-BOO  — Pi-Firmware, Emu68, Kickstart initramfs
#   Partition 2: FAT32  256 MB   BM-AMIGA     — amiga/rom|adf|config|hdf|hdd/
#                                               (PC-lesbar, kein AmigaOS-Zugriff)
#   Partition 3: 0x76   Rest     (leer)        — Emu68 Virtual: AmigaOS sieht dies als
#                                               SCSI-Festplatte (brcm-emmc.device)
#
# AmigaOS formatiert Partition 3 beim ersten Start selbst als AmigaDOS-Datenträger.
# Partition 2 ist NUR vom PC aus lesbar — AmigaOS kann FAT32 nicht nativ lesen.
#
# Verwendung:
#   scripts/make-image.sh                    # Standard: 2 GB
#   SIZE_MB=4096 scripts/make-image.sh       # 4 GB Image
#   SIZE_MB=8192 scripts/make-image.sh       # 8 GB Image
#   SIZE_MB=0    scripts/make-image.sh       # Boot-only (keine Data/HDD-Partitionen)
#
# Benötigt (als root oder mit sudo): parted, mtools, mkfs.fat, losetup
#   sudo apt install parted mtools dosfstools

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

VERSION=$(git -C "$REPO_ROOT" describe --always --dirty 2>/dev/null || echo "dev")
OUT="$REPO_ROOT/work/out"
SIZE_MB=${SIZE_MB:-2048}

IMG="$OUT/bm-amiga-${SIZE_MB}mb-$VERSION.img"

BOOT_MB=256
DATA_MB=256    # FAT32-Daten-Partition (PC-lesbar)
# Partition 3 bekommt den Rest

FW=${FW:-$REPO_ROOT/work/firmware}
KERNEL=${KERNEL:-$REPO_ROOT/work/build/Emu68-pi3.img}
KERNEL4=${KERNEL4:-$REPO_ROOT/work/build/Emu68-pi4.img}
INITRAMFS=${INITRAMFS:-$REPO_ROOT/work/build/initramfs}

# Farben
RED='\033[0;31m'; GRN='\033[0;32m'; YLW='\033[1;33m'; NC='\033[0m'
info()  { echo -e "${GRN}→${NC} $*"; }
warn()  { echo -e "${YLW}⚠${NC} $*"; }
error() { echo -e "${RED}✗${NC} $*" >&2; exit 1; }

HDD_MB=$(( SIZE_MB - BOOT_MB - DATA_MB ))

echo "========================================"
echo " BM-Amiga SD-Image Builder"
printf " Version : %s\n" "$VERSION"
printf " Größe   : %d MB gesamt\n" "$SIZE_MB"
printf " Part 1  : %d MB FAT32 (Boot)\n" "$BOOT_MB"
if [[ $SIZE_MB -gt $BOOT_MB ]]; then
    printf " Part 2  : %d MB FAT32 (Daten, PC-lesbar)\n" "$DATA_MB"
fi
if [[ $HDD_MB -gt 0 ]]; then
    printf " Part 3  : %d MB Typ-0x76 (AmigaOS HDD)\n" "$HDD_MB"
fi
printf " Ausgabe : %s\n" "$IMG"
echo "========================================"
echo ""

# --- Voraussetzungen prüfen ---
for cmd in parted mformat mcopy mmd mkfs.fat; do
    command -v "$cmd" &>/dev/null || error "$cmd fehlt. sudo apt install parted mtools dosfstools"
done

[[ -f "$FW/start.elf" ]] || error "$FW/start.elf fehlt → zuerst: scripts/setup.sh"
[[ -f "$FW/fixup.dat"  ]] || error "$FW/fixup.dat fehlt → zuerst: scripts/setup.sh"
[[ -f "$KERNEL"        ]] || error "$KERNEL fehlt → zuerst: PI=3 scripts/build-kernel.sh"
[[ -f "$KERNEL4"       ]] || error "$KERNEL4 fehlt → zuerst: PI=4 scripts/build-kernel.sh"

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
# Sektor-Rechnungen (parted in MiB):
BOOT_END=$(( BOOT_MB + 1 ))   # 1 MiB Puffer am Anfang
DATA_END=$(( BOOT_END + DATA_MB ))

if [[ $SIZE_MB -le $BOOT_MB ]]; then
    # Nur Boot-Partition
    info "Partitioniere: FAT32 Boot-only (${SIZE_MB} MB)..."
    parted -s "$IMG" \
        mklabel msdos \
        mkpart primary fat32   1MiB   100% \
        set 1 boot on
elif [[ $HDD_MB -le 0 ]]; then
    # Boot + Data, kein HDD
    info "Partitioniere: FAT32 Boot + FAT32 Data..."
    parted -s "$IMG" \
        mklabel msdos \
        mkpart primary fat32   1MiB          ${BOOT_END}MiB \
        mkpart primary fat32   ${BOOT_END}MiB 100%          \
        set 1 boot on
else
    # Boot + Data + AmigaOS HDD (Typ 0x76)
    info "Partitioniere: FAT32 Boot + FAT32 Data + Emu68-Virtual (0x76) HDD..."
    parted -s "$IMG" \
        mklabel msdos \
        mkpart primary fat32   1MiB            ${BOOT_END}MiB  \
        mkpart primary fat32   ${BOOT_END}MiB  ${DATA_END}MiB  \
        mkpart primary         ${DATA_END}MiB  100%            \
        set 1 boot on

    # Partition 3 auf Typ 0x76 setzen (Emu68 Virtual — AmigaOS HDD)
    # parted kennt diesen Typ nicht direkt, deshalb sfdisk oder python:
    info "Setze Partition 3 auf Typ 0x76 (Emu68 Virtual)..."
    if command -v sfdisk &>/dev/null; then
        # sfdisk: lies aktuelle Partition-Tabelle, ändere Typ von P3
        sfdisk --part-type "$IMG" 3 76 2>/dev/null || {
            # Fallback: python mit struct
            python3 -c "
import struct, sys
f = open('$IMG', 'r+b')
# MBR Partition-Einträge starten bei Offset 446 (0x1BE)
# Eintrag 3 ist bei 446 + 2*16 = 478 (0x1DE)
# Typ-Byte ist bei Offset 4 im 16-Byte-Eintrag → 478 + 4 = 482 (0x1E2)
f.seek(0x1E2)
f.write(bytes([0x76]))
f.close()
print('Partition 3 Typ auf 0x76 gesetzt')
"
        }
    else
        python3 -c "
import struct, sys
f = open('$IMG', 'r+b')
# Partition-Tabelle im MBR: 4 Einträge à 16 Byte ab Offset 446 (0x1BE)
# Eintrag 3 (0-indiziert: Index 2) → Offset 446 + 2*16 = 478
# Typ-Byte ist Offset 4 im Eintrag → 478 + 4 = 482
f.seek(482)
f.write(bytes([0x76]))
f.close()
print('Partition 3 Typ auf 0x76 gesetzt')
"
    fi
fi

# --- Boot-Partition formatieren (mtools, kein Mount nötig) ---
BOOT_OFFSET_B=$(( 1 * 1024 * 1024 ))              # 1 MiB Start
BOOT_SECTORS=$(( (BOOT_MB - 1) * 1024 * 2 ))      # Sektoren à 512 Byte
P1="$IMG@@${BOOT_OFFSET_B}"

info "Formatiere Boot-Partition (FAT32)..."
mformat -i "$P1" -F -T "$BOOT_SECTORS" -v "BMAMIGA-BOO" -h 255 -s 63 ::

# --- Pi Firmware kopieren ---
info "Kopiere Pi-Firmware..."
for f in bootcode.bin start.elf fixup.dat; do
    [[ -f "$FW/$f" ]] && mcopy -i "$P1" "$FW/$f" :: || warn "$f nicht gefunden"
done
for f in start4.elf fixup4.dat start4cd.elf fixup4cd.dat LICENCE.broadcom COPYING.linux \
         bcm2710-rpi-3-b.dtb bcm2710-rpi-3-b-plus.dtb \
         bcm2710-rpi-zero-2-w.dtb \
         bcm2711-rpi-4-b.dtb bcm2711-rpi-400.dtb bcm2711-rpi-cm4.dtb; do
    [[ -f "$FW/$f" ]] && mcopy -i "$P1" "$FW/$f" :: 2>/dev/null || true
done
if [[ -d "$FW/overlays" ]]; then
    mmd -i "$P1" ::overlays 2>/dev/null || true
    for dtbo in "$FW/overlays/"*.dtbo; do
        [[ -f "$dtbo" ]] && mcopy -i "$P1" "$dtbo" ::overlays/ 2>/dev/null || true
    done
fi

# --- Boot-Konfiguration ---
info "Schreibe Boot-Konfiguration..."
mcopy -i "$P1" "$REPO_ROOT/image/config.txt" ::
# floppy.txt (include-Datei von config.txt)
if [[ -f "$REPO_ROOT/image/floppy.txt" ]]; then
    mcopy -i "$P1" "$REPO_ROOT/image/floppy.txt" ::floppy.txt
fi

cat > "$OUT/cmdline.txt" <<'EOF'
dwc_otg.fiq_fix_enable=1 dwc_otg.speed=1
EOF
printf '\n' >> "$OUT/cmdline.txt"
mcopy -i "$P1" "$OUT/cmdline.txt" ::cmdline.txt

# --- Emu68 Kernel + initramfs ---
info "Kopiere Emu68 Kernel..."
# Der Pi-Bootloader wählt über [pi3]/[pi4] in config.txt den passenden Kernel
mcopy -i "$P1" "$KERNEL"  ::kernel-pi3.img
mcopy -i "$P1" "$KERNEL4" ::kernel-pi4.img
info "Kopiere initramfs..."
mcopy -i "$P1" "$INITRAMFS" ::initramfs

# --- Daten-Partition (FAT32, PC-lesbar) ---
if [[ $SIZE_MB -gt $BOOT_MB ]]; then
    DATA_OFFSET_B=$(( (BOOT_MB + 1) * 1024 * 1024 ))
    DATA_SIZE_B=$(( DATA_MB * 1024 * 1024 ))
    DATA_SECTORS=$(( (DATA_MB - 1) * 1024 * 2 ))
    P2="$IMG@@${DATA_OFFSET_B}"

    info "Formatiere Daten-Partition (FAT32, ${DATA_MB} MB)..."
    mformat -i "$P2" -F -T "$DATA_SECTORS" -v "BM-AMIGA" -h 255 -s 63 ::

    info "Erstelle Verzeichnisstruktur auf Daten-Partition..."
    mmd -i "$P2" ::amiga 2>/dev/null || true
    for subdir in rom adf config hdf hdd; do
        mmd -i "$P2" "::amiga/$subdir" 2>/dev/null || true
    done
    # Kurze Hinweise in jedem Ordner (wie bei BMCA)
    TMPI=$(mktemp -d)
    printf 'Kickstart-ROMs, benannt als kick13.rom, kick20.rom, kick30.rom, kick31.rom ...\r\nAROS: aros.rom\r\n' > "$TMPI/rom.txt"
    printf 'Disketten-Images (.adf)\r\n' > "$TMPI/adf.txt"
    printf 'Amiga-Modelle als .uae (A500, A1200, A3000, A4000).\r\nEigene .uae (z. B. aus WinUAE/Amiberry) einfach dazulegen.\r\n' > "$TMPI/config.txt"
    printf 'Festplatten-Images (.hdf)\r\n' > "$TMPI/hdf.txt"
    printf 'Ordner, die der Amiga als Festplatte sieht: hier einen Ordner anlegen.\r\n' > "$TMPI/hdd.txt"
    for subdir in rom adf config hdf hdd; do
        mcopy -i "$P2" "$TMPI/$subdir.txt" "::amiga/$subdir/_info.txt" 2>/dev/null || true
    done
    rm -rf "$TMPI"

    # ROMs kopieren (Kick31 für Test — bei Release weglassen!)
    ROM_COPIED=0
    for rom in "$REPO_ROOT/work/amiga/rom/kick31.rom" \
               "$REPO_ROOT/work/amiga/rom/kick13.rom"; do
        if [[ -f "$rom" ]]; then
            mcopy -i "$P2" "$rom" "::amiga/rom/"
            info "  ROM: $(basename "$rom")"
            ROM_COPIED=1
        fi
    done
    [[ $ROM_COPIED -eq 0 ]] && warn "Keine ROM-Dateien in work/amiga/rom/ — bitte manuell in BM-AMIGA/amiga/rom/ ablegen"

    # ADFs kopieren
    ADF_COUNT=0
    if [[ -d "$REPO_ROOT/work/amiga/adf" ]]; then
        for adf in "$REPO_ROOT/work/amiga/adf/"*.adf; do
            if [[ -f "$adf" ]]; then
                mcopy -i "$P2" "$adf" "::amiga/adf/"
                info "  ADF: $(basename "$adf")"
                ADF_COUNT=$(( ADF_COUNT + 1 ))
            fi
        done
    fi
    [[ $ADF_COUNT -eq 0 ]] && warn "Keine ADF-Dateien in work/amiga/adf/ — bitte manuell ablegen"

    # Amiga-Modelle (.uae wie bei BMCA) und gewähltes Modell
    for cfg in "$REPO_ROOT/image/config/"*.uae; do
        [[ -f "$cfg" ]] && mcopy -i "$P2" "$cfg" "::amiga/config/"
    done
    mcopy -i "$P2" "$REPO_ROOT/image/bm-amiga.ini" "::amiga/bm-amiga.ini"

    info "Daten-Partition (FAT32) fertig."
fi

# --- Partition-3-Info (AmigaOS HDD) ---
if [[ $HDD_MB -gt 0 ]]; then
    info "AmigaOS HDD-Partition (Typ 0x76, ${HDD_MB} MB) angelegt."
    info "AmigaOS formatiert diese Partition beim ersten Start automatisch."
    info "In HDToolBox: 'DH0' mit FFS oder SFS formatieren."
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
echo " Nach dem ersten Start (AmigaOS):"
echo "   HDToolBox → 'DH0' (Partition 3) als AmigaDOS formatieren"
echo ""
echo " ROMs ablegen:  Laufwerk BM-AMIGA → amiga/rom/kick31.rom"
echo " ADFs ablegen:  Laufwerk BM-AMIGA → amiga/adf/*.adf"
echo " Tasten:        F11 Einstellungen, F12 Disketten, Shift+F12 Amiga-Modell"
