/* SPDX-License-Identifier: MIT
 * One atomic word shared by F11, the disk service and chip7_wait.
 * Bit 0 is the live mode. A menu change discards the Shell restore point. */
#ifndef BM_CHIP_SPEED_H
#define BM_CHIP_SPEED_H
#define CHIP_FAST 1u
#define CHIP_SAVED 2u
#define CHIP_WAS_FAST 4u
extern unsigned bm_chip_state;

static inline unsigned bm_chip_read(void)
{
    return __atomic_load_n(&bm_chip_state, __ATOMIC_RELAXED);
}

static inline unsigned bm_chip_toggle(void)
{
    unsigned old = bm_chip_read(), next;
    do {
        next = (old ^ CHIP_FAST) & CHIP_FAST;
    } while (!__atomic_compare_exchange_n(&bm_chip_state, &old, next, 0,
                                         __ATOMIC_RELAXED, __ATOMIC_RELAXED));
    return next;
}

/* Return to the first saved mode unless F11 has taken over. */
static inline void bm_chip_command(int restore, int fast)
{
    unsigned old = bm_chip_read(), next;
    if (restore) {
        if (!(old & CHIP_SAVED)) return;
        next = !!(old & CHIP_WAS_FAST);
    } else {
        unsigned saved = old & ~CHIP_FAST;
        if (!saved) saved = CHIP_SAVED | ((old & CHIP_FAST) ? CHIP_WAS_FAST : 0);
        next = saved | (fast ? CHIP_FAST : 0);
    }
    /* Only F11 can race this single command producer. Let the menu win. */
    __atomic_compare_exchange_n(&bm_chip_state, &old, next, 0,
                                __ATOMIC_RELAXED, __ATOMIC_RELAXED);
}
#endif
