/* frf_fakeid.c - Pi4000: a Zorro II card that is nothing but a name plate, so
 * that Amiga software takes Pi4000 for another system. Off as shipped:
 * F11 -> System -> Compatibility, "identify=uae" in amiga/dat/bm-amiga.ini.
 *
 * UAE: programs such as DetectUAE (Coffin) call FindConfigDev() for
 * manufacturer 2011, "special ID for test cards", which all of UAE's own cards
 * carry. The product number is one WinUAE does not use: nobody shall look for
 * UAE's drives or its graphics card behind this one.
 *
 * It takes 64 KB of the Zorro II I/O space and has no memory there: reading
 * gives $FF, as with an empty slot.
 * SPDX-License-Identifier: MIT */
#include <stdint.h>
#include <boards.h>
#include <support.h>

#define FAKE_BYTES   65536u
#define UAE_MANUF    2011u
#define UAE_PRODUCT  200u

#define AC_NIB(n) ((uint16_t)(((n) & 0x0fu) << 12))
#define AC_DIR(b) AC_NIB((b) >> 4), AC_NIB(b)
#define AC_INV(b) AC_NIB((~(b)) >> 4), AC_NIB(~(b))

static const uint16_t uae_rom[32] = {
    AC_DIR(0xC1),                           /* Zorro II, no memory for the system's list, no ROM, 64 KB */
    AC_INV(UAE_PRODUCT),
    AC_INV(0x00),
    AC_INV(0x00),
    AC_INV(UAE_MANUF >> 8), AC_INV(UAE_MANUF & 0xff),
    AC_INV(0x00), AC_INV(0x00), AC_INV(0x00), AC_INV(0x01),
    AC_INV(0x00), AC_INV(0x00), AC_INV(0x00), AC_INV(0x00),
    AC_INV(0x00), AC_INV(0x00)
};

static void fake_map(struct ExpansionBoard *board)
{
    kprintf("[BOARD] Compatibility: UAE, card %d/%d at %08x\n", UAE_MANUF, UAE_PRODUCT, board->map_base);
}

static struct ExpansionBoard fake_board = { uae_rom, FAKE_BYTES, 0, 0, 0, fake_map };
static void * __attribute__((used, section(".boards.z2"))) fake_board_ref = &fake_board;

/* before the Amiga is switched on (start.c) */
void bm_fakeid_init(void)
{
    extern uint32_t bm_boot_fakeid;         /* bm_cfg.c: 0 off, 1 UAE */
    fake_board.enabled = bm_boot_fakeid == 1;
}
