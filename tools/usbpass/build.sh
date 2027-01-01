#!/bin/sh
# Builds pi4000usb.device (68020+) into image/hdd/tools/usb.
# Needs: m68k-linux-gnu-gcc and python3 like tools/bmhd, or an Amiga gcc
# (m68k-amigaos-gcc), which writes the Amiga's file format by itself.
# DEFS=-DTRACE: every request goes to log.txt; -DTRACE=2: only those that fail.
set -e
cd "$(dirname "$0")"
FLAGS="-m68020 -Os -ffreestanding -fno-builtin -nostdlib -fomit-frame-pointer -Wall -Wextra -fno-asynchronous-unwind-tables -fno-strict-aliasing -fno-tree-loop-distribute-patterns $DEFS"
OUT=../../image/hdd/tools/usb
mkdir -p build $OUT
if command -v m68k-linux-gnu-gcc >/dev/null; then
    CC="m68k-linux-gnu-gcc $FLAGS -fno-pic -fno-pie"
    $CC -c stubs.S -o build/stubs.o
    $CC -c pi4000usb.c -o build/pi4000usb.o
    m68k-linux-gnu-ld -q -T ../waitnet/waitnet.ld -o build/pi4000usb.elf build/stubs.o build/pi4000usb.o
    python3 ../bmhd/elf2hunk.py build/pi4000usb.elf $OUT/pi4000usb.device
else
    m68k-amigaos-gcc $FLAGS -fno-leading-underscore -s -o $OUT/pi4000usb.device stubs.S pi4000usb.c
fi
ls -l $OUT/pi4000usb.device
