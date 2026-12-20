#!/usr/bin/env bash
# Pi4000: the Pi 500 kernel with AROS in QEMU, without a Pi (docs/PI500.md).
#
#   scripts/test-pi500-amiga-qemu.sh [folder]      default: work/out
#
# QEMU has no Pi 500. This runs a variant of the kernel (PI500_QEMU) on its
# Pi 4 ("raspi4b"), from the real test card image. Needs qemu-system-arm, the
# card (scripts/build-pi500-amiga.sh) and the firmware files.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
B="$ROOT/work/build"; OUT="${1:-$ROOT/work/out}"; CARD="$ROOT/work/out/Pi500-amiga-test.img"
DTB="$ROOT/work/firmware/bcm2711-rpi-4-b.dtb"
for f in "$CARD" "$DTB" "$B/initramfs"; do
    [[ -f "$f" ]] || { echo "ERROR: $f is missing" >&2; exit 1; }
done
echo "Building the QEMU variant of the kernel ..."
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
PI=500-qemu bash "$ROOT/scripts/build-kernel.sh" > "$T/log" 2>&1 || { tail -30 "$T/log" >&2; exit 1; }

# the picture a Pi 500's firmware would name in the device tree
cp "$DTB" "$T/board.dtb"
N=/chosen/framebuffer@3a000000
fdtput -c "$T/board.dtb" $N
fdtput -t s "$T/board.dtb" $N format r5g6b5
fdtput -t x "$T/board.dtb" $N reg 0 3a000000 3f4800
fdtput -t x "$T/board.dtb" $N width 780
fdtput -t x "$T/board.dtb" $N height 438
fdtput -t x "$T/board.dtb" $N stride f00
cp --sparse=always "$CARD" "$T/card.img"      # QEMU wants a power of two
truncate -s 1G "$T/card.img"

cat <<TEXT

Running for about a minute and a half. No window opens. Expected:
  - every line below says "ok", and PASSED at the end
  - pi500-amiga-qemu-text.png: white start messages on black
  - pi500-amiga-qemu.png: the blue welcome window of a new card
    (two blue eyes above the word AROS if the card was built with EXFAT_MB=512)
Not tested here: the Pi 500's own display, SD and core start hardware.

TEXT
rc=0
python3 "$ROOT/tools/pi500_qemu.py" "$B/Emu68-pi500-qemu.img" "$B/cmake-build-pi500-qemu/Emu68.elf" \
    "$B/initramfs" "$T/board.dtb" "$T/card.img" "$OUT" || rc=$?
echo "Pictures and log: $OUT"
exit $rc
