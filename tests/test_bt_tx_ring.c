/* ABM-BT 0.0.8: the UART send ring of the real bm_bt.c. The UART is a piece of
 * memory at its own address; its flags are set by hand.
 * SPDX-License-Identifier: GPL-2.0-only */
#define _GNU_SOURCE
#include <sys/mman.h>
#include <stdint.h>
static uint64_t now_ms(void);
static int tx(const uint8_t *b, int n);
#include "bm_bt_host.c"
#include <assert.h>
#include <stdio.h>

static uint64_t ms = 100000;
static uint64_t now_ms(void) { return ms; }
volatile int bm_pad_port1, bm_gpio_joy_mode;
uint32_t bm_pad_setup(uint32_t k, int kind, int first, uint32_t raw, uint16_t *j) { return raw; }
uint32_t bm_pad_map(uint32_t raw, int f, int *u, int *a) { *u = *a = 0; return raw; }
void aga_virtual_joy_set(int p, uint16_t j, int f) { }
void aga_virtual_pad_buttons(int p, uint32_t b) { }
void aga_virtual_pad_auto(int p, int h) { }
void bm_log_ev(int a, int b, int c, uint32_t d) { }
static char card[2048];
static unsigned cardn;
static int write_fail;
int bm_fat_find(const char *p, bm_file_t *f) { f->size = cardn; f->is_dir = 0; return !cardn; }
int bm_fat_rewrite(bm_file_t *f, const void *d, uint32_t n) {
    if (write_fail) return -1;
    assert(n < sizeof card); memcpy(card, d, n); card[n] = 0; cardn = n; return 0;
}
int bm_fat_create(const char *d, const char *n, int s, bm_file_t *f) { f->size = 0; f->is_dir = 0; return 0; }
int bm_fat_read(const bm_file_t *f, void *d, uint32_t n) {
    assert(n <= cardn); memcpy(d, card, n); return n;
}
int bm_dat_dir(void) { return 0; }
void emu68_serial_off(void) { }
int aga_fw_gpio_out(uint32_t g, uint32_t v) { return 0; }
int aga_fw_gpio_set(uint32_t g, uint32_t v) { return 0; }
uint32_t aga_fw_clock(uint32_t c) { return 0; }


static int tx(const uint8_t *b, int n) { return 0; }
int main(void)
{
    volatile uint8_t *m=mmap((void *)0xf2201000ul,4096,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED,-1,0);
    if ((void *)m==MAP_FAILED) { puts("no memory at that address: skipped"); return 0; }
    volatile uint32_t *dr=(uint32_t *)(m+U_DR), *fr=(uint32_t *)(m+U_FR);
    uint8_t p[260], out[20000], in[20000]; int no=0, ni=0;
    st=ST_READY;
    *fr=FR_TXFF; assert(!tx_real((uint8_t[]){1,2,3},3) && txr_w-txr_r==3);     /* full: nothing waits, nothing is lost */
    in[ni++]=1; in[ni++]=2; in[ni++]=3;
    for (int k=0;k<60;k++) {                                                   /* one byte a call; around the ring's end */
        for (int i=0;i<260;i++) in[ni++]=p[i]=(uint8_t)(i*7+k);
        *fr=FR_TXFF; assert(!tx_real(p,260));
        *fr=0; while (txr_r!=txr_w) { tx_drain(); out[no++]=(uint8_t)*dr; }
    }
    assert(no==ni && !memcmp(in,out,(size_t)ni));
    *fr=FR_TXFF; assert(!tx_real(p,260));                                      /* empty FIFO: 16 at once, no more */
    uint32_t r=txr_r; *fr=FR_TXFE; tx_drain(); assert(txr_r-r==16 && *dr==p[15]);
    *fr=0; txr_r=txr_w;
    puts("Bluetooth UART send ring: ok");
    return 0;
}
