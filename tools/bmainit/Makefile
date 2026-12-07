# BMAInit - M68k AmigaOS Build
CC     = m68k-amigaos-gcc
CFLAGS = -O2 -noixemul -Wall -Wextra -fomit-frame-pointer
TARGET = BMAInit

all: $(TARGET)

$(TARGET): bmainit.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGET)

.PHONY: all clean
