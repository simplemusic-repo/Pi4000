## bmaadfload — BM-Amiga ADF directory scanner
## Requires: m68k-amigaos-gcc (Bebbo toolchain) in PATH or at /opt/amiga/bin
## Usage:   make
##          make clean

CC      = m68k-amigaos-gcc
CFLAGS  = -O2 -noixemul -Wall
TARGET  = BMAadfload

all: $(TARGET)

$(TARGET): bmaadfload.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGET)

.PHONY: all clean
