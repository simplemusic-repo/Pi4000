/* Pi4000: the USB stick's board over many Amiga resets. The real
 * frf_usb_mass_board.c: its memory is used again, but never the block that the
 * USB code on core 1 may still be writing to, and errors lose nothing.
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../machine/Emu68/include/boards.h"
#define kprintf(...) ((void)0)
#define MMU_ACCESS 0
#define MMU_ISHARE 0
#define MMU_ALLOW_EL0 1
#define MMU_ATTR_UNCACHED 0
void *tlsf;
static int blocks, no_mem, no_phys;
static uintptr_t seen;                                  /* what the Amiga sees */
static void *tlsf_malloc_aligned(void *t, uintptr_t n, uintptr_t a)
{ (void)t; if (no_mem) return 0; blocks++; return aligned_alloc(a, n); }
static void tlsf_free(void *t, void *p) { (void)t; blocks--; free(p); }
static uintptr_t mmu_virt2phys(uintptr_t v) { return no_phys ? (uintptr_t)-1 : v; }
static void mmu_map(uintptr_t p, uintptr_t v, uintptr_t n, uint32_t lo, uint32_t hi)
{ (void)v; (void)n; (void)hi; if (lo & MMU_ALLOW_EL0) seen = p; }
static void arm_flush_cache(uintptr_t a, uint32_t n) { (void)a; (void)n; }
#include "frf_usb_mass_board_host.c"

static int bad;
#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); bad++; } } while (0)
static volatile struct frf_um_shared *start(void)
{
    frf_um_board.map(&frf_um_board);
    return frf_um_host;
}
static int clean(volatile struct frf_um_shared *s)
{
    return s->magic == FRF_UM_MAGIC && s->state == FRF_UM_IDLE && !s->sequence && !s->data[0] && seen == (uintptr_t)s;
}
int main(void)
{
    volatile struct frf_um_shared *was, *now;
    /* errors at the very first start */
    no_mem = 1; CHECK(!start()); no_mem = 0;
    no_phys = 1; CHECK(!start()); CHECK(blocks == 0); no_phys = 0;
    was = start(); CHECK(was && clean(was));
    /* an error at the second: the block in use stays, and is not the next one */
    no_mem = 1; CHECK(start() == was); no_mem = 0;
    no_phys = 1; CHECK(start() == was); CHECK(blocks == 1); no_phys = 0;
    for (int i = 0; i < 100; i++) {
        /* a reset in the middle of a transfer */
        was->state = i % 3 ? FRF_UM_BUSY : FRF_UM_REQ; was->sequence = 77; was->data[0] = 1;
        now = start();
        CHECK(now != was); CHECK(clean(now));
        was->data[0] = 2; was->state = FRF_UM_DONE;     /* core 1, late */
        CHECK(clean(now));
        if (i % 2) was->state = FRF_UM_BUSY;            /* or never finished */
        was = now;
    }
    CHECK(blocks == 2);
    printf("100 Amiga resets, %d blocks: %s\n", blocks, bad ? "FAILED" : "ok");
    return bad != 0;
}
