#!/usr/bin/env bash
# Pi4000: the Pi 500's USB driver in QEMU, without a Pi (docs/PI500.md).
#
#   scripts/test-pi500-usb-qemu.sh [folder for the log]      default: work/out
#
# The driver alone, on a board with two USB 3 controllers: a keyboard on the
# first, a mouse behind a hub on the second, a second mouse plugged in later.
# Needs qemu-system-arm and gcc-aarch64-linux-gnu.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"; OUT="${1:-$ROOT/work/out}"; mkdir -p "$OUT"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
mkdir "$T/inc"
echo 'void kprintf(const char *f, ...);' > "$T/inc/support.h"
echo '#include <stddef.h>
void *memset(void *, int, size_t); void *memcpy(void *, const void *, size_t);' > "$T/inc/string.h"
echo '#define AGA_FB_RESERVE 0
#define BM_XHCI_DMA_SIZE (2u << 20)' > "$T/inc/aga_glue.h"
touch "$T/inc/devicetree.h" "$T/inc/mmu.h" "$T/inc/A64.h"
# bm_xhci.c takes "aga_glue.h" from its own folder first: work on copies
mkdir -p "$T/machine/arm" "$T/tests/pi500_usb"
cp "$ROOT"/machine/arm/{bm_xhci.c,pi500_xhci.h,pi500.h,bm_mouse.h} "$T/machine/arm/"
cp "$ROOT/tests/pi500_usb/test.c" "$T/tests/pi500_usb/"
aarch64-linux-gnu-gcc -mbig-endian -O2 -Wall -Wno-unused-function -ffreestanding -fno-builtin -nostdlib -static -no-pie \
    -fno-pic -fno-stack-protector -mgeneral-regs-only -mstrict-align -mno-outline-atomics -Wl,-EB,--build-id=none,-Ttext=0x40080000,--section-start=.start=0x40080000,-Ttext=0x40081000 \
    -DPI500_BOOT_TEXT=1 -I"$T/inc" -I"$ROOT/machine/Emu68/src/frf_usb/native" \
    "$T/tests/pi500_usb/test.c" "$ROOT/machine/Emu68/src/frf_usb/native/frf_native_keyboard.c" -o "$T/test.elf"
aarch64-linux-gnu-objcopy -O binary "$T/test.elf" "$T/test.bin"
python3 "$ROOT/tools/pi500_usb_qemu.py" "$T/test.bin" "$OUT/pi500-usb-qemu-log.txt"
