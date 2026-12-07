#!/usr/bin/env bash
# BM-Amiga: initramfs-Paket erstellen.
#
# Kombiniert ein Kickstart-ROM (256 KB oder 512 KB) mit einer optionalen
# Boot-ADF (901120 Bytes DD oder 1802240 Bytes HD) zu einer einzelnen
# Datei, die als initramfs an den Pi-Kernel übergeben wird.
#
# start.c erkennt das Paket anhand der Größe:
#   ROM allein     : 262144 (256 KB Kick 1.3) oder 524288 (512 KB Kick 3.1)
#   ROM + DD-ADF   : ROM-Größe + 901120
#   ROM + HD-ADF   : ROM-Größe + 1802240
#
# Verwendung:
#   build-initramfs.sh ROM [ADF]
#   build-initramfs.sh                  # nutzt work/amiga/rom/kick31.rom
#
# Ausgabe: work/build/initramfs (wird von image/config.txt als initramfs geladen)
#
# Benötigt: cat, stat

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
BUILD_DIR="$REPO_ROOT/work/build"
ROM_DIR="$REPO_ROOT/work/amiga/rom"
OUT="$BUILD_DIR/initramfs"

mkdir -p "$BUILD_DIR"

# --- ROM wählen ---
if [[ $# -ge 1 ]]; then
    ROM="$1"
else
    # Bevorzuge Kick 3.1 (512 KB), Fallback auf Kick 1.3 (256 KB)
    if [[ -f "$ROM_DIR/kick31.rom" ]]; then
        ROM="$ROM_DIR/kick31.rom"
    elif [[ -f "$ROM_DIR/kick13.rom" ]]; then
        ROM="$ROM_DIR/kick13.rom"
    else
        echo "FEHLER: Kein ROM in $ROM_DIR gefunden." >&2
        echo "        Lege kick31.rom (512 KB) oder kick13.rom (256 KB) dort ab." >&2
        exit 1
    fi
fi

ROM_SIZE=$(stat -c %s "$ROM")
if [[ $ROM_SIZE != 262144 && $ROM_SIZE != 524288 ]]; then
    echo "FEHLER: ROM muss 262144 Bytes (256 KB) oder 524288 Bytes (512 KB) groß sein." >&2
    echo "        Gefunden: $ROM ($ROM_SIZE Bytes)" >&2
    exit 1
fi
echo "ROM : $ROM ($((ROM_SIZE / 1024)) KB)"

# --- ADF wählen (optional) ---
if [[ $# -ge 2 ]]; then
    ADF="$2"
    ADF_SIZE=$(stat -c %s "$ADF")
    if [[ $ADF_SIZE != 901120 && $ADF_SIZE != 1802240 ]]; then
        echo "FEHLER: ADF muss 901120 Bytes (DD) oder 1802240 Bytes (HD) groß sein." >&2
        exit 1
    fi
    echo "ADF : $ADF ($((ADF_SIZE / 1024)) KB)"
    cat "$ROM" "$ADF" > "$OUT"
    TOTAL=$(( ROM_SIZE + ADF_SIZE ))
else
    cp "$ROM" "$OUT"
    TOTAL=$ROM_SIZE
    echo "ADF : (kein Boot-ADF — reiner ROM-Start)"
fi

echo "OUT : $OUT ($((TOTAL / 1024)) KB)"

# --- config.txt aktualisieren ---
CONFIG="$REPO_ROOT/image/config.txt"
INITRAMFS_LINE="initramfs initramfs"

if [[ -f "$CONFIG" ]]; then
    # Prüfe ob die Zeile schon existiert
    if grep -q "^initramfs " "$CONFIG"; then
        echo "config.txt: initramfs-Zeile bereits vorhanden — keine Änderung."
    else
        # Füge vor der ersten [pi*]-Sektion oder am Ende ein
        if grep -q "^\[pi" "$CONFIG"; then
            sed -i "/^\[pi/i $INITRAMFS_LINE" "$CONFIG"
        else
            echo "$INITRAMFS_LINE" >> "$CONFIG"
        fi
        echo "config.txt: initramfs-Zeile hinzugefügt."
    fi
else
    echo "WARNUNG: $CONFIG nicht gefunden — initramfs manuell in config.txt eintragen:" >&2
    echo "  $INITRAMFS_LINE" >&2
fi

echo "Fertig. Initramfs bereit für das SD-Image."
