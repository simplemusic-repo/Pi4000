#!/usr/bin/env bash
# Pi4000: Fertiges SD-Image erstellen.
#
# Partitionslayout:
#   Partition 1: FAT32  256 MB   PI4000-BOOT  — Pi-Firmware, Emu68, Kickstart initramfs
#   Partition 2: exFAT  Rest     PI4000       — legt der Kernel beim ersten Start an
#                (amiga/rom|adf|config|hdf|hdd/ aus pi4000/daten der Boot-Partition)
#
# Der Amiga hat KEINEN direkten Zugriff auf die SD-Karte: nur der Kernel liest
# und schreibt sie und gibt dem Amiga ADFs (und künftig HDFs / Ordner) weiter.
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

# Versionsname: Pi4000v0.17, Pi4000v0.18 ... aus der Datei VERSION
VERSION=$(cat "$REPO_ROOT/VERSION" 2>/dev/null || echo "0.00")
OUT="$REPO_ROOT/work/out"
SIZE_MB=${SIZE_MB:-256}   # nur die Boot-Partition: die Datenpartition (exFAT) legt Pi4000 beim ersten Start selbst an

IMG="$OUT/Pi4000v${VERSION}.img"
# Testphase: gleich eine exFAT-Datenpartition (PI4000) mit allen Ordnern und
# amiga/log.txt ins Image. EXFAT_MB=0 = wie für Nutzer: Pi4000 legt sie beim
# ersten Start selbst an (aus pi4000/daten).
EXFAT_MB=${EXFAT_MB:-1024}

BOOT_MB=256
DATA_MB=$(( SIZE_MB - BOOT_MB - 1 ))   # FAT32-Daten-Partition: der Rest

FW=${FW:-$REPO_ROOT/work/firmware}
KERNEL=${KERNEL:-$REPO_ROOT/work/build/Emu68-pi3.img}
KERNEL4=${KERNEL4:-$REPO_ROOT/work/build/Emu68-pi4.img}
INITRAMFS=${INITRAMFS:-$REPO_ROOT/work/build/initramfs}

# Farben
RED='\033[0;31m'; GRN='\033[0;32m'; YLW='\033[1;33m'; NC='\033[0m'
info()  { echo -e "${GRN}→${NC} $*"; }
warn()  { echo -e "${YLW}⚠${NC} $*"; }
error() { echo -e "${RED}✗${NC} $*" >&2; exit 1; }

HDD_MB=0   # keine Amiga-Partition (0x76) mehr

echo "========================================"
echo " Pi4000 SD-Image Builder"
printf " Version : %s\n" "$VERSION"
printf " Größe   : %d MB gesamt\n" "$SIZE_MB"
printf " Part 1  : %d MB FAT32 (Boot)\n" "$BOOT_MB"
if [[ $SIZE_MB -gt $BOOT_MB ]]; then
    printf " Part 2  : %d MB FAT32 (Daten, PC-lesbar)\n" "$DATA_MB"
else
    printf " Part 2  : exFAT (Daten) - legt Pi4000 beim ersten Start an\n"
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
if true; then   # immer neu: AROS oder das übergebene ROM
    info "Erstelle initramfs..."
    bash "$SCRIPT_DIR/build-initramfs.sh"
fi
[[ -f "$INITRAMFS" ]] || error "initramfs konnte nicht erstellt werden"

mkdir -p "$OUT"
rm -f "$IMG"

# --- Image-Datei anlegen ---
if [[ $EXFAT_MB -gt 0 && $SIZE_MB -le $BOOT_MB ]]; then
    info "Lege $(( 260 + EXFAT_MB )) MB Image an (Boot + ${EXFAT_MB} MB exFAT)..."
    truncate -s "$(( 260 + EXFAT_MB ))M" "$IMG"
else
    EXFAT_MB=0
    info "Lege ${SIZE_MB} MB Image an..."
    truncate -s "${SIZE_MB}M" "$IMG"
fi

# --- Partitionstabelle (MBR) ---
# Sektor-Rechnungen (parted in MiB):
BOOT_END=$(( BOOT_MB + 1 ))   # 1 MiB Puffer am Anfang
DATA_END=$(( BOOT_END + DATA_MB ))

if [[ $EXFAT_MB -gt 0 ]]; then
    info "Partitioniere: FAT32 Boot + exFAT Daten (${EXFAT_MB} MB)..."
    parted -s "$IMG" \
        mklabel msdos \
        mkpart primary fat32   1MiB   256MiB \
        mkpart primary fat32   260MiB 100% \
        set 1 boot on
    printf '\x07' | dd of="$IMG" bs=1 seek=$(( 446 + 16 + 4 )) conv=notrunc status=none   # Typ 0x07: exFAT
elif [[ $SIZE_MB -le $BOOT_MB ]]; then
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
mformat -i "$P1" -F -T "$BOOT_SECTORS" -v "PI4000-BOOT" -h 255 -s 63 ::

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

# --- Daten: eigene Partition (SIZE_MB > BOOT_MB, alt) oder - normal -
#     als Startdateien in pi4000/daten der Boot-Partition; daraus füllt der
#     Kernel beim ersten Start die neue exFAT-Datenpartition ---
if true; then
    if [[ $SIZE_MB -gt $BOOT_MB ]]; then
        DATA_OFFSET_B=$(( (BOOT_MB + 1) * 1024 * 1024 ))
        DATA_SECTORS=$(( (DATA_MB - 1) * 1024 * 2 ))
        D="$IMG@@${DATA_OFFSET_B}"; R="::"
        info "Formatiere Daten-Partition (FAT32, ${DATA_MB} MB)..."
        mformat -i "$D" -F -T "$DATA_SECTORS" -v "PI4000" -h 255 -s 63 ::
    else
        D="$P1"; R="::pi4000/daten"
        info "Startdateien für die Datenpartition nach pi4000/daten..."
        mmd -i "$D" ::pi4000 ::pi4000/daten
    fi
    mmd -i "$D" "$R/amiga" 2>/dev/null || true
    for subdir in rom adf config hdf hdd startbild; do
        mmd -i "$D" "$R/amiga/$subdir" 2>/dev/null || true
    done
    # Kurze Hinweise in jedem Ordner (wie bei BMCA)
    TMPI=$(mktemp -d)
    printf 'Kickstart-ROMs, benannt als kick13.rom, kick20.rom, kick30.rom, kick31.rom ...\r\nAROS (frei, schon dabei): aros-rom.bin + aros-ext.bin\r\nOhne eigenes ROM startet AROS.\r\n' > "$TMPI/rom.txt"
    printf 'Disketten-Images (.adf)\r\n' > "$TMPI/adf.txt"
    printf 'A4000.uae: die Einstellungen des Amiga (68040, AGA).\r\nEine eigene WinUAE-/Amiberry-Config kann unter diesem Namen hierher.\r\n' > "$TMPI/config.txt"
    printf 'Festplatten-Images (.hdf)\r\n' > "$TMPI/hdf.txt"
    printf 'Ordner, die der Amiga als Festplatte sieht: hier einen Ordner anlegen.\r\n' > "$TMPI/hdd.txt"
    printf 'Eigenes Startbild: start.png oder start.jpg hier ablegen.\r\nEs ersetzt beim Start das eingebaute Bild und wird passend\r\nauf den Bildschirm skaliert (ohne Verzerren). Bild loeschen = wieder\r\ndas eingebaute Startbild. Hoechstens 16 Megapixel.\r\n' > "$TMPI/startbild.txt"
    for subdir in rom adf config hdf hdd startbild; do
        mcopy -i "$D" "$TMPI/$subdir.txt" "$R/amiga/$subdir/_info.txt" 2>/dev/null || true
    done
    rm -rf "$TMPI"

    # AROS (frei, AROS Public License) als Kickstart; eigene ROMs legt der
    # Nutzer selbst in amiga/rom ab. Keine Commodore-ROMs im Image.
    for rom in "$REPO_ROOT/image/roms/aros-ext.bin" "$REPO_ROOT/image/roms/aros-rom.bin"; do
        mcopy -i "$D" "$rom" "$R/amiga/rom/"
        info "  ROM: $(basename "$rom")"
    done

    # RTG: Anleitung und Einrichte-Skript fuer die eingebaute uaegfx-Karte als
    # Ordner-Laufwerk RTG: (amiga/hdd/RTG)
    mmd -i "$D" "$R/amiga/hdd/RTG" 2>/dev/null || true
    for f in "$REPO_ROOT/image/rtg/"*; do
        mcopy -i "$D" "$f" "$R/amiga/hdd/RTG/"
    done
    info "  RTG: LIESMICH.txt + RTG-Einrichten in amiga/hdd/RTG"

    # AROS als Startsystem: das AROS-68k-System (Nightly, passend zum
    # AROS-ROM in image/roms) als Ordner-Laufwerk amiga/hdd/AROS. Liegt nicht
    # im Repo (120 MB): AROS_SYS zeigt auf das ausgepackte System.
    AROS_SYS=${AROS_SYS:-$REPO_ROOT/work/aros-system}
    if [[ -f "$AROS_SYS/AROS.boot" ]]; then
        mmd -i "$D" "$R/amiga/hdd/AROS" 2>/dev/null || true
        mcopy -s -i "$D" "$AROS_SYS"/* "$R/amiga/hdd/AROS/"
        # Wanderer erbt den Stapel der Boot-Shell (8 KB). Beim Oeffnen des
        # RTG-Bildschirms reicht das nicht: der abgetrennte Wanderer-Prozess
        # laeuft unter sein Stapelende und zerstoert den gespeicherten Zustand
        # des Prozesses darunter. Darum vor dem Start mehr Stapel (128 KB).
        TSS=$(mktemp)
        sed 's/^If EXISTS "WANDERER:Wanderer"/Stack 131072\n&/' "$AROS_SYS/S/Startup-Sequence" > "$TSS"
        grep -q '^Stack 131072' "$TSS" || error "AROS Startup-Sequence: Wanderer-Start nicht gefunden"
        mcopy -o -i "$D" "$TSS" "$R/amiga/hdd/AROS/S/Startup-Sequence"
        rm -f "$TSS"
        info "  AROS: System in amiga/hdd/AROS ($(du -sh "$AROS_SYS" | cut -f1))"
    else
        warn "AROS-System fehlt ($AROS_SYS) - Image ohne amiga/hdd/AROS"
    fi

    # Spiele: leeres Ordner-Laufwerk amiga/hdd/Spiele (DH1:, Datentraeger
    # Spiele:) - der Nutzer legt seine eigenen Spiele hinein
    mmd -i "$D" "$R/amiga/hdd/Spiele" 2>/dev/null || true
    TSP=$(mktemp -d)
    printf '%s\r\n' \
        "Spiele - das zweite Laufwerk des Pi4000" \
        "" \
        "Alles, was in diesem Ordner (amiga/hdd/Spiele) liegt, sieht der Amiga" \
        "als Laufwerk DH1: mit dem Namen Spiele:." \
        "" \
        "Eigene Amiga-Spiele (ausgepackt, z. B. WHDLoad-Installationen oder" \
        "Programme mit .info-Symbol) einfach am PC hierher kopieren." \
        "Das Laufwerk erscheint nach dem naechsten Start auf der Workbench." \
        > "$TSP/LIESMICH.txt"
    mcopy -o -i "$D" "$TSP/LIESMICH.txt" "$R/amiga/hdd/Spiele/"
    rm -rf "$TSP"
    info "  Spiele: leeres Laufwerk amiga/hdd/Spiele (DH1:)"

    # Keine Disketten im Image: ADFs (und HDFs) legt der Nutzer selbst in
    # amiga/adf bzw. amiga/hdf ab und wählt sie über F12 / die .uae aus.

    # Die Konfiguration des Amiga (A4000.uae) und Menü-Einstellungen
    for cfg in "$REPO_ROOT/image/config/"*.uae; do
        [[ -f "$cfg" ]] && mcopy -i "$D" "$cfg" "$R/amiga/config/"
    done
    mcopy -i "$D" "$REPO_ROOT/image/bm-amiga.ini" "$R/amiga/bm-amiga.ini"

    # Bluetooth: Patch-Firmware fuer den Funkchip des Pi (Cypress/Broadcom,
    # Lizenz liegt daneben), aus RPi-Distro/bluez-firmware
    mmd -i "$D" "$R/amiga/bt" 2>/dev/null || true
    for f in "$REPO_ROOT/image/bt/"*; do
        mcopy -i "$D" "$f" "$R/amiga/bt/"
    done
    info "  Bluetooth: Firmware in amiga/bt"

    info "Daten fertig."
fi

# --- Testphase: die exFAT-Datenpartition gleich mit Inhalt ---
if [[ $EXFAT_MB -gt 0 ]]; then
    command -v mkfs.exfat &>/dev/null || error "mkfs.exfat fehlt. sudo apt install exfatprogs"
    info "Formatiere Datenpartition (exFAT, ${EXFAT_MB} MB) und fülle sie..."
    TX=$(mktemp -d)
    truncate -s "${EXFAT_MB}M" "$TX/p2.img"
    mkfs.exfat -q -L PI4000 "$TX/p2.img" >/dev/null
    dd if="$TX/p2.img" of="$IMG" bs=1M seek=260 conv=notrunc,sparse status=none
    mcopy -s -i "$P1" ::pi4000/daten/amiga "$TX/"
    : > "$TX/amiga/log.txt"                           # Protokoll an
    gcc -O1 -w -DBM_FAT_HOST_TEST -o "$TX/exfat_put" "$REPO_ROOT/tools/exfat_put.c" \
        "$REPO_ROOT/tools/tests/sd_file.c" "$REPO_ROOT/machine/arm/bm_fat.c"
    mkdir "$TX/root"; mv "$TX/amiga" "$TX/root/"
    "$TX/exfat_put" "$IMG" 2 "$TX/root" >/dev/null || error "exFAT füllen fehlgeschlagen"
    rm -rf "$TX"
    info "  exFAT PI4000: amiga/... und amiga/log.txt"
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
echo " ROMs ablegen:  Laufwerk PI4000 → amiga/rom/ (z. B. kick31.rom), sonst startet AROS"
echo " ADFs ablegen:  Laufwerk PI4000 → amiga/adf/*.adf"
echo " Tasten:        F11 Einstellungen, F12 Disketten"
