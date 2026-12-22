#!/bin/sh
# Builds WaitNet (Amiga Shell command, 68020+) into image/hdd/tools/waitnet.
# Needs: m68k-linux-gnu-gcc, python3.
set -e
cd "$(dirname "$0")"
CC=m68k-linux-gnu-gcc
FLAGS="-m68020 -Os -fno-pic -fno-pie -ffreestanding -fno-builtin -nostdlib -fomit-frame-pointer -Wall -Wextra -fno-asynchronous-unwind-tables"
mkdir -p build
$CC $FLAGS -c start.S -o build/start.o
$CC $FLAGS -c waitnet.c -o build/waitnet.o
m68k-linux-gnu-ld -q -T waitnet.ld -o build/waitnet.elf build/start.o build/waitnet.o
mkdir -p ../../image/hdd/tools/waitnet
python3 ../bmhd/elf2hunk.py build/waitnet.elf ../../image/hdd/tools/waitnet/WaitNet
ls -l ../../image/hdd/tools/waitnet/WaitNet
