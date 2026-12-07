#!/usr/bin/env bash
# BM-Amiga: Emu68 Kernel bauen.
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
OUT_IMG="$BUILD_DIR/Emu68.img"

DEBUG="${1:-${DEBUG:-0}}"
BUILD_TYPE="Release"
[[ "$DEBUG" == "1" || "$DEBUG" == "DEBUG" ]] && BUILD_TYPE="Debug"

mkdir -p "$BUILD_DIR"

echo "BM-Amiga: Baue Emu68 AGA-STORM ($BUILD_TYPE)..."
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

CMAKE_BUILD="$BUILD_DIR/cmake-build"
mkdir -p "$CMAKE_BUILD"

# CMake konfigurieren
# AGA_PISTORM    = virtueller AGA-Chipsatz (Emu68-AGA-STORM)
# FRF_VIRTUAL_AGA= Disk-/OSD-Integration + FAT32-Daten-Partition-Scanner
cmake -S "$SRC_DIR" -B "$CMAKE_BUILD" \
    -DCMAKE_TOOLCHAIN_FILE="$SRC_DIR/aarch64-toolchain.cmake" \
    -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
    -DTARGET_RPI=3 \
    -DAGA_PISTORM="$SRC_DIR" \
    -DFRF_VIRTUAL_AGA=ON \
    2>&1 | tail -5

# Bauen
cmake --build "$CMAKE_BUILD" --parallel "$(nproc)" 2>&1

# Suche nach Ausgabe-Image
BUILT=""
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

if [[ -z "$BUILT" ]]; then
    # Allgemeinere Suche
    BUILT=$(find "$CMAKE_BUILD" -name "Emu68.img" 2>/dev/null | head -1 || true)
fi

if [[ -z "$BUILT" ]]; then
    echo "FEHLER: Emu68.img nach dem Build nicht gefunden." >&2
    echo "  Überprüfe die CMake-Ausgabe in $CMAKE_BUILD" >&2
    exit 1
fi

cp "$BUILT" "$OUT_IMG"
SIZE=$(stat -c %s "$OUT_IMG")
echo ""
echo "Fertig: $OUT_IMG ($(( SIZE / 1024 )) KB)"
echo "Nächster Schritt: scripts/build-initramfs.sh && scripts/make-image.sh"
