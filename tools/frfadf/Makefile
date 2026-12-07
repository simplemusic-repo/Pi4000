## FRFADF — m68k AmigaOS cross-compiler build
## Requires: m68k-amigaos-gcc (Bebbo toolchain) in PATH or at /opt/amiga/bin
## Usage:   make
##          make clean

CC      = m68k-amigaos-gcc
CFLAGS  = -O2 -noixemul -Wall
TARGET  = FRFADF

all: $(TARGET)

$(TARGET): frfadf.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGET)

.PHONY: all clean
