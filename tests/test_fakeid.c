/* Pi4000: F11 > System > Compatibility. The real frf_fakeid.c: what AmigaOS
 * reads of the card, and that it is only there when it is switched on.
 * SPDX-License-Identifier: GPL-2.0-only */
#include <stdio.h>
#include <stdint.h>
#include "../machine/Emu68/include/boards.h"
#define kprintf(...) ((void)0)
#include "frf_fakeid_host.c"
uint32_t bm_boot_fakeid;

/* a byte of the ExpansionRom as expansion.library puts it together: two
   nibbles, inverted except for er_Type */
static unsigned er(int i)
{
    const uint16_t *r = fake_board.rom_file;
    unsigned v = (r[i * 2] >> 12) << 4 | r[i * 2 + 1] >> 12;
    return i ? ~v & 0xffu : v;
}
int main(void)
{
    int bad = 0;
    unsigned manuf = er(4) << 8 | er(5), prod = er(1);
    printf("type %02x, manufacturer %u, product %u, flags %02x\n", er(0), manuf, prod, er(2));
    bad += (er(0) & 0xc0) != 0xc0;                      /* Zorro II */
    bad += (er(0) & 0x30) != 0;                         /* neither memory nor a ROM */
    bad += (er(0) & 7) != 1 || fake_board.rom_size != 65536;
    bad += fake_board.is_z3 != 0;
    bad += manuf != 2011;                               /* what DetectUAE asks for */
    static const uint8_t uae[] = { 1, 2, 3, 81, 82, 83, 96 };   /* WinUAE's own cards */
    for (unsigned i = 0; i < sizeof uae; i++) bad += prod == uae[i];
    bad += er(3) || er(10) || er(11) || er(12) || er(13) || er(14) || er(15);
    static const struct { uint32_t set, on; } t[] = { { 0, 0 }, { 1, 1 }, { 2, 0 }, { 0, 0 } };
    for (unsigned i = 0; i < 4; i++) {
        bm_boot_fakeid = t[i].set;
        bm_fakeid_init();
        bad += fake_board.enabled != t[i].on;
    }
    bad += fake_board_ref != &fake_board;
    printf("%s\n", bad ? "FAILED" : "ok");
    return bad != 0;
}
