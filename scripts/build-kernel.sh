#!/usr/bin/env bash
# Pi4000: Emu68 Kernel bauen.
#
# Baut das Emu68-AGA-STORM Kernel-Image (Emu68.img) aus dem Quellcode
# in machine/ und legt die Ausgabe in work/build/Emu68.img ab.
#
# Voraussetzungen:
#   - aarch64-linux-gnu-gcc (AArch64 Cross-Compiler)
#   - cmake >= 3.13
#   - make
#
# Verwendung:
#   scripts/build-kernel.sh [DEBUG]
#   DEBUG=1 scripts/build-kernel.sh

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
BUILD_DIR="$REPO_ROOT/work/build"
SRC_DIR="$REPO_ROOT/machine"
# 3 = Pi 3/3+/Zero 2 W, 4 = Pi 4/400/CM4; ohne PI: beide (sonst veraltet einer im Image)
if [[ -z "${PI:-}" ]]; then
    PI=3 "$0" "$@" && PI=4 "$0" "$@"
    exit $?
fi
OUT_IMG="$BUILD_DIR/Emu68-pi$PI.img"

DEBUG="${1:-${DEBUG:-0}}"
BUILD_TYPE="Release"
[[ "$DEBUG" == "1" || "$DEBUG" == "DEBUG" ]] && BUILD_TYPE="Debug"

mkdir -p "$BUILD_DIR"

echo "Pi4000: Baue Emu68 AGA-STORM ($BUILD_TYPE)..."
echo "  Quelle : $SRC_DIR"
echo "  Ausgabe: $BUILD_DIR"
echo ""

# Prüfe Cross-Compiler
if ! command -v aarch64-linux-gnu-gcc &>/dev/null; then
    echo "FEHLER: aarch64-linux-gnu-gcc nicht gefunden." >&2
    echo "  Ubuntu/Debian: sudo apt install gcc-aarch64-linux-gnu" >&2
    exit 1
fi

if ! command -v cmake &>/dev/null; then
    echo "FEHLER: cmake nicht gefunden." >&2
    echo "  Ubuntu/Debian: sudo apt install cmake" >&2
    exit 1
fi

CMAKE_BUILD="$BUILD_DIR/cmake-build-pi$PI"
if [[ "$PI" == "3" ]]; then
    AGA_PI3=ON; DIST=ON
    # TinyUSB über den DWC2-Controller des Pi 3 (Tastatur, Maus, Pads, Sticks)
    USB_OPTS="-DFRF_USB_HOST=ON -DFRF_USB_NATIVE_DWC2=ON -DFRF_USB_TINYUSB=ON -DFRF_TINYUSB_MSC_WRITE=ON"
else
    AGA_PI3=OFF; DIST=OFF
    # Pi 4: USB-A hängt am VL805 (xHCI über PCIe) — dafür gibt es noch keinen
    # Treiber. Der Kernel bootet, USB-Eingabe fehlt.
    USB_OPTS="-DFRF_USB_HOST=OFF -DFRF_USB_NATIVE_DWC2=OFF -DFRF_USB_TINYUSB=OFF -DFRF_TINYUSB_MSC_WRITE=OFF"
fi
echo "  Ziel   : Raspberry Pi $PI (AGA_PI3=$AGA_PI3)"
mkdir -p "$CMAKE_BUILD"

# CMake konfigurieren — Optionen wie docs/BUILD_1.123-1P.md.
# AGA_PI3=ON: Pi-3-Kernel (VideoCore IV). AGA_PI3=OFF: Pi-4-Kernel.
# Beide nacheinander: PI=3 scripts/build-kernel.sh && PI=4 scripts/build-kernel.sh
# AGA_PISTORM    = virtueller AGA-Chipsatz (Emu68-AGA-STORM)
# FRF_VIRTUAL_AGA= Disk-/OSD-Integration + FAT32-Daten-Partition-Scanner
cmake -S "$SRC_DIR/Emu68" -B "$CMAKE_BUILD" \
    -DCMAKE_TOOLCHAIN_FILE="$SRC_DIR/Emu68/toolchains/aarch64-linux-gnu-13.cmake" \
    -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
    -DVARIANT=pistorm-classic \
    -DAGA_PI3=$AGA_PI3 \
    -DAGA_PISTORM="$SRC_DIR" \
    -DFRF_VIRTUAL_AGA=ON \
    $USB_OPTS \
    -DFRF_DISTRIBUTION_BUILD=$DIST \
    -DFRF_RTG_HANDOFF=ON \
    -DFRF_SNAP_DEV_CAPTURE=ON \
    -DAGA_DIAG=OFF \
    -DAGA_PROBES=OFF \
    -DFRF_USB_DIAG_HOLD=OFF \
    -DEMU68_SKIP_PPC_ROM=ON \
    -DEMU68_SKIP_FIRMWARE=ON \
    2>&1 | tail -5

# Standard-Modelle (image/config/*.uae) in den Kernel einbetten
python3 "$REPO_ROOT/scripts/gen-default-cfg.py"

# Bauen
cmake --build "$CMAKE_BUILD" --parallel "$(nproc)" 2>&1

# Suche nach Ausgabe-Image (unkomprimiert oder gzip)
BUILT=""
BUILT_GZ=""
for candidate in \
    "$CMAKE_BUILD/Emu68.img" \
    "$CMAKE_BUILD/Emu68/Emu68.img" \
    "$CMAKE_BUILD/out/Emu68.img"
do
    if [[ -f "$candidate" ]]; then
        BUILT="$candidate"
        break
    fi
done
for candidate_gz in \
    "$CMAKE_BUILD/Emu68.img.gz" \
    "$CMAKE_BUILD/Emu68/Emu68.img.gz" \
    "$CMAKE_BUILD/out/Emu68.img.gz"
do
    if [[ -f "$candidate_gz" ]]; then
        BUILT_GZ="$candidate_gz"
        break
    fi
done

if [[ -z "$BUILT" ]]; then
    # Allgemeinere Suche
    BUILT=$(find "$CMAKE_BUILD" -name "Emu68.img" 2>/dev/null | head -1 || true)
fi
if [[ -z "$BUILT_GZ" ]]; then
    BUILT_GZ=$(find "$CMAKE_BUILD" -name "Emu68.img.gz" 2>/dev/null | head -1 || true)
fi

if [[ -n "$BUILT" ]]; then
    cp "$BUILT" "$OUT_IMG"
elif [[ -n "$BUILT_GZ" ]]; then
    # Das Build-System liefert nur .gz — entpacken
    gunzip -c "$BUILT_GZ" > "$OUT_IMG"
else
    echo "FEHLER: Emu68.img (oder .img.gz) nach dem Build nicht gefunden." >&2
    echo "  Überprüfe die CMake-Ausgabe in $CMAKE_BUILD" >&2
    exit 1
fi

SIZE=$(stat -c %s "$OUT_IMG")
echo ""
echo "Fertig: $OUT_IMG ($(( SIZE / 1024 )) KB)"
echo "Nächster Schritt: scripts/build-initramfs.sh && scripts/make-image.sh"
