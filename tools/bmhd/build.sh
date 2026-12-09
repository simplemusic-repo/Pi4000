#!/bin/sh
# Builds bmhd.device (68k) and writes it into the Emu68 ROM board sources.
# Needs: m68k-linux-gnu-gcc (Debian/Ubuntu: gcc-m68k-linux-gnu).
set -e
cd "$(dirname "$0")"
CC=m68k-linux-gnu-gcc
FLAGS="-m68020 -Os -fno-pic -fno-pie -ffreestanding -fno-builtin -nostdlib -fomit-frame-pointer -Wall -Wextra -fno-asynchronous-unwind-tables"
mkdir -p build
$CC $FLAGS -c stubs.S -o build/stubs.o
$CC $FLAGS -c bmhd.c -o build/bmhd.o
$CC $FLAGS -c rtg_stubs.S -o build/rtg_stubs.o
$CC $FLAGS -O2 -fno-strict-aliasing -fno-tree-loop-distribute-patterns -c rtg.c -o build/rtg.o
m68k-linux-gnu-ld -q -T bmhd.ld -o build/bmhd.elf build/stubs.o build/bmhd.o build/rtg_stubs.o build/rtg.o
python3 elf2hunk.py build/bmhd.elf build/bmhd.device ../../machine/Emu68/src/boards/bmhd.device.h bmhd_device
