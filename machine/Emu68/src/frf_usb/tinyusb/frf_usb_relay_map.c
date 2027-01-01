/* Pi4000: where the Amiga sees the memory it shares with frf_usb_relay.c.
 * On core 0, at every Amiga reset, from bm_hd_map().
 *
 * SPDX-License-Identifier: MIT */
#include <stdint.h>
#include <string.h>
#include <support.h>
#include <tlsf.h>
#include <mmu.h>
#include "bm_usbpass.h"
#include "frf_usb_relay.h"

extern volatile uint32_t bm_usb_own_want;            /* bm_cfg.c */

#define SIZE ((uint32_t)((sizeof(struct usbp_shared) + 4095u) & ~4095u))
_Static_assert(SIZE <= 0x200000u, "the hard disk page comes behind it");

/* The 68k's address of a new block at map_base + off, 0: usbamiga= names no
   socket, or no memory. Three blocks: core 1 may still have transfers in the one
   from before the reset, and know of a second one that was never used. */
uint32_t bm_usb_pass_map(uint32_t map_base, uint32_t off)
{
    static struct usbp_shared *mine[3];
    int i = 0;
    if (!bm_usb_own_want) return 0;
    while (i < 3 && mine[i] && frf_usb_relay_uses(mine[i])) i++;
    if (i == 3) return 0;                            /* cannot be */
    if (!mine[i]) {
        void *mem = tlsf_malloc_aligned(tlsf, SIZE, 4096);
        if (!mem) { kprintf("[USB-RELAY] no memory for the Amiga's requests\n"); return 0; }
        const uintptr_t phys = mmu_virt2phys((uintptr_t)mem);
        if (phys == (uintptr_t)-1) { tlsf_free(tlsf, mem); return 0; }
        arm_flush_cache((uintptr_t)mem, SIZE);
        mmu_map(phys, (uintptr_t)mem, SIZE, MMU_ACCESS | MMU_ISHARE | MMU_ATTR_UNCACHED, 0);
        mine[i] = mem;
    }
    mmu_map(mmu_virt2phys((uintptr_t)mine[i]), map_base + off, SIZE, MMU_ACCESS | MMU_ISHARE | MMU_ALLOW_EL0 | MMU_ATTR_UNCACHED, 0);
    __asm__ volatile("dsb ish; isb" ::: "memory");
    memset(mine[i], 0, SIZE);
    frf_usb_relay_attach(mine[i]);
    kprintf("[USB-RELAY] block %d for the Amiga at %08x, %d KB\n", i, map_base + off, SIZE >> 10);
    return map_base + off;
}
