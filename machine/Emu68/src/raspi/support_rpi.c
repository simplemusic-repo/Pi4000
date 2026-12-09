/*
    Copyright © 2019 Michal Schulz <michal.schulz@gmx.de>
    https://github.com/michalsc

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

#include <stdint.h>
#include <stdarg.h>

#include "devicetree.h"
#include "support_rpi.h"
#include "mmu.h"
#include "tlsf.h"
#include "spinlock.h"

#ifdef PISTORM_ANY_MODEL
#include "ps_protocol.h"
#endif

static int serial_up = 0;
/* Pi4000: UART0 goes to the Bluetooth radio (bm_bt.c); messages stay in the log */
void emu68_serial_off(void) { serial_up = 0; }

#define ARM_PERIIOBASE ((intptr_t)io_base)

#ifdef PISTORM_ANY_MODEL

uint8_t *q_buffer;
volatile uint64_t q_head;
volatile uint64_t q_tail;
spinlock_t q_lock;
#define Q_SIZE (16*1024*1024)

void q_push(uint8_t data)
{
    spinlock_acquire(&q_lock);

    while(q_tail + Q_SIZE <= q_head)
        __asm__ volatile("yield");

    q_buffer[q_head & (Q_SIZE - 1)] = data;
    __sync_add_and_fetch(&q_head, 1);

    spinlock_release(&q_lock);
}

uint8_t q_pop()
{
    while (q_tail == q_head) {
        __asm__ volatile("wfe");
    }

    uint8_t data = q_buffer[q_tail & (Q_SIZE - 1)];
    __sync_add_and_fetch(&q_tail, 1);
    return data;
}

int redirect = 0;
int fast_serial = 0;

void putByte(void *io_base, char chr)
{
    (void)io_base;

    if (redirect)
    {
        if (chr == '\n')
            q_push('\r');
        q_push(chr);
    }
    else
    {
        if (fast_serial) {
            if (chr == '\n')
                fastSerial_putByte('\r');
            fastSerial_putByte(chr);
        }
        else {
            if (chr == '\n')
                bitbang_putByte('\r');
            bitbang_putByte(chr);
        }
    }
}

void serial_writer()
{
    redirect = 1;

    if (fast_serial) {
        while(1) {
            fastSerial_putByte(q_pop());
        }
    }
    else {
        while(1) {
            bitbang_putByte(q_pop());
        }
    }
}

#else

static inline void waitSerOUT(void *io_base)
{
    while(1)
    {
       if ((rd32le(PL011_0_BASE + PL011_FR) & PL011_FR_TXFF) == 0) break;
    }
}

static inline void putByte(void *io_base, char chr)
{
    if (serial_up)
    {
        waitSerOUT(io_base);

        if (chr == '\n')
        {
            wr32le(PL011_0_BASE + PL011_DR, '\r');
            waitSerOUT(io_base);
        }
        wr32le(PL011_0_BASE + PL011_DR, (uint8_t)chr);
        waitSerOUT(io_base);
    }
}

#endif

#undef ARM_PERIIOBASE
#define ARM_PERIIOBASE 0xf2000000

volatile unsigned char print_lock = 0;

/* Pi4000: everything printed is also kept for amiga/log.txt (bm_log.c) -
   the first 64 KB since boot, then the last 64 KB. Under print_lock. */
char bm_klog_head[65536], bm_klog_tail[65536];
volatile uint32_t bm_klog_head_n, bm_klog_tail_n;
static void putByteLog(void *io_base, char chr)
{
    if (bm_klog_head_n < sizeof bm_klog_head) bm_klog_head[bm_klog_head_n++] = chr;
    else { bm_klog_tail[bm_klog_tail_n & 65535u] = chr; bm_klog_tail_n++; }
    putByte(io_base, chr);
}

void __printf_chk(int, const char *restrict format, ...)
{
    va_list v;
    va_start(v, format);

    while (__atomic_test_and_set(&print_lock, __ATOMIC_ACQUIRE))
        __asm__ volatile("yield");

    vkprintf_pc(putByteLog, (void *)ARM_PERIIOBASE, format, v);

    __atomic_clear(&print_lock, __ATOMIC_RELEASE);

    va_end(v);
}

void kprintf(const char * restrict format, ...)
{
    va_list v;
    va_start(v, format);

    while(__atomic_test_and_set(&print_lock, __ATOMIC_ACQUIRE)) __asm__ volatile("yield");

    vkprintf_pc(putByteLog, (void*)ARM_PERIIOBASE, format, v);

    __atomic_clear(&print_lock, __ATOMIC_RELEASE);

    va_end(v);
}

void vkprintf(const char * restrict format, va_list args)
{
    while(__atomic_test_and_set(&print_lock, __ATOMIC_ACQUIRE)) __asm__ volatile("yield");

    vkprintf_pc(putByteLog, (void*)ARM_PERIIOBASE, format, args);

    __atomic_clear(&print_lock, __ATOMIC_RELEASE);
}

/* status register flags */

#define MBOX_TX_FULL (1UL << 31)
#define MBOX_RX_EMPTY (1UL << 30)
#define MBOX_CHANMASK 0xF

/* VideoCore tags used. */

#define VCTAG_GET_ARM_MEMORY     0x00010005
#define VCTAG_GET_CLOCK_RATE     0x00030002

#define VCCLOCK_PIXEL            9

/*----------------------------------------------------------------------------*/

static uint32_t mbox_recv(uint32_t channel)
{
	volatile uint32_t *mbox_read = (uint32_t*)(ARM_PERIIOBASE + 0xB880);
	volatile uint32_t *mbox_status = (uint32_t*)(ARM_PERIIOBASE + 0xB898);
	uint32_t response, status;

	do
	{
		do
		{
			status = LE32(*mbox_status);
			dsb();
		}
		while (status & MBOX_RX_EMPTY);

		dmb();
		response = LE32(*mbox_read);
		dmb();
	}
	while ((response & MBOX_CHANMASK) != channel);

	return (response & ~MBOX_CHANMASK);
}

/*----------------------------------------------------------------------------*/

static void mbox_send(uint32_t channel, uint32_t data)
{
	volatile uint32_t *mbox_write = (uint32_t*)(ARM_PERIIOBASE + 0xB8A0);
	volatile uint32_t *mbox_status = (uint32_t*)(ARM_PERIIOBASE + 0xB898);
	uint32_t status;

	data &= ~MBOX_CHANMASK;
	data |= channel & MBOX_CHANMASK;

	do
	{
		status = LE32(*mbox_status);
		dsb();
	}
	while (status & MBOX_TX_FULL);

	dmb();
	*mbox_write = LE32(data);
}

//uint32_t FBReq[128] __attribute__((aligned(16)));
uint32_t *FBReq = (uint32_t *)0xffffff9000001000;

/* Report physical Pi model, not the optional fallback device-tree model.
 * Firmware property tag 0x00010002 (GET_BOARD_REVISION). Only queried during
 * single-core early boot, before the USB thread is allowed to use mailbox. */
static uint32_t frf_get_board_revision_nl(void)
{
    FBReq[0] = LE32(7u * 4u);
    FBReq[1] = 0;
    FBReq[2] = LE32(0x00010002u);
    FBReq[3] = LE32(4u);
    FBReq[4] = 0;
    FBReq[5] = 0;
    FBReq[6] = 0;
    arm_flush_cache((intptr_t)FBReq, 28);
    mbox_send(8, mmu_virt2phys((intptr_t)FBReq));
    mbox_recv(8);
    arm_dcache_invalidate((intptr_t)FBReq, 28);
    if ((LE32(FBReq[1]) & 0x80000000u) == 0 ||
        (LE32(FBReq[4]) & 0x80000000u) == 0)
        return 0;
    return LE32(FBReq[5]);
}

static uint32_t get_clock_rate_nl(uint32_t clock_id)
{
    FBReq[0] = LE32(4*8);       // Length
    FBReq[1] = 0;               // Request
    FBReq[2] = LE32(0x00030002);// GetClockRate
    FBReq[3] = LE32(8);
    FBReq[4] = 0;
    FBReq[5] = LE32(clock_id);
    FBReq[6] = 0;
    FBReq[7] = 0;

    arm_flush_cache((intptr_t)FBReq, 32);
    mbox_send(8, mmu_virt2phys((intptr_t)FBReq));
    mbox_recv(8);
    arm_dcache_invalidate((intptr_t)FBReq, 32);   /* Pi4000: else a core with a
                                                    stale cache line reads the 0 it wrote */

    return LE32(FBReq[6]);
}

/* AGA-STORM: brzina na kojoj sat stvarno radi, koju mjeri firmware.
   GET_CLOCK_RATE odgovara brzinom koju je ARM zatražio, pa sat koji je
   firmware sam postavio - HDMI state machine pod Emu68 - čita 0
   tamo dok radi (aga_hdmi.c). */
static uint32_t get_clock_rate_measured_nl(uint32_t clock_id)
{
    FBReq[0] = LE32(4*8);       // Duljina
    FBReq[1] = 0;               // Zahtjev
    FBReq[2] = LE32(0x00030047);// GetClockRateMeasured
    FBReq[3] = LE32(8);
    FBReq[4] = 0;
    FBReq[5] = LE32(clock_id);
    FBReq[6] = 0;
    FBReq[7] = 0;

    arm_flush_cache((intptr_t)FBReq, 32);
    mbox_send(8, mmu_virt2phys((intptr_t)FBReq));
    mbox_recv(8);
    arm_dcache_invalidate((intptr_t)FBReq, 32);

    return LE32(FBReq[6]);
}

/* AGA-STORM: jedan blok EDID-a ekrana od 128 bajtova kako ga je firmware pročitao
   (GET_EDID_BLOCK), za sample rateove koje ekran prihvaća (aga_hdmi.c).
   0 kad je stigao, -1 kad ga nema. */
static int get_edid_block_nl(uint32_t block, uint8_t *out)
{
    FBReq[0] = LE32(4*40);      // Duljina
    FBReq[1] = 0;               // Zahtjev
    FBReq[2] = LE32(0x00030020);// GetEDIDBlock
    FBReq[3] = LE32(136);       // broj bloka, njegov status, 128 bajtova
    FBReq[4] = 0;
    FBReq[5] = LE32(block);
    for (int i = 6; i < 40; i++) FBReq[i] = 0;

    arm_flush_cache((intptr_t)FBReq, 160);
    mbox_send(8, mmu_virt2phys((intptr_t)FBReq));
    mbox_recv(8);
    arm_dcache_invalidate((intptr_t)FBReq, 160);

    if (LE32(FBReq[1]) != 0x80000000 || LE32(FBReq[5]) != block || FBReq[6] != 0)
        return -1;
    const uint8_t *b = (const uint8_t *)&FBReq[7];   /* bajtovi kako ih je firmware zapisao */
    for (int i = 0; i < 128; i++) out[i] = b[i];
    return 0;
}

static uint32_t get_max_clock_rate_nl(uint32_t clock_id)
{
    FBReq[0] = LE32(4*8);       // Length
    FBReq[1] = 0;               // Request
    FBReq[2] = LE32(0x00030004);// GetMaxClockRate
    FBReq[3] = LE32(8);
    FBReq[4] = 0;
    FBReq[5] = LE32(clock_id);
    FBReq[6] = 0;
    FBReq[7] = 0;

    arm_flush_cache((intptr_t)FBReq, 32);
    mbox_send(8, mmu_virt2phys((intptr_t)FBReq));
    mbox_recv(8);
    arm_dcache_invalidate((intptr_t)FBReq, 32);   /* Pi4000: else a core with a
                                                    stale cache line reads the 0 it wrote */

    return LE32(FBReq[6]);
}

static uint32_t get_min_clock_rate_nl(uint32_t clock_id)
{
    FBReq[0] = LE32(4*8);       // Length
    FBReq[1] = 0;               // Request
    FBReq[2] = LE32(0x00030007);// GetClockRate
    FBReq[3] = LE32(8);
    FBReq[4] = 0;
    FBReq[5] = LE32(clock_id);
    FBReq[6] = 0;
    FBReq[7] = 0;

    arm_flush_cache((intptr_t)FBReq, 32);
    mbox_send(8, mmu_virt2phys((intptr_t)FBReq));
    mbox_recv(8);
    arm_dcache_invalidate((intptr_t)FBReq, 32);   /* Pi4000: else a core with a
                                                    stale cache line reads the 0 it wrote */

    return LE32(FBReq[6]);
}

static uint32_t set_clock_rate_nl(uint32_t clock_id, uint32_t speed)
{
    FBReq[0] = LE32(4*9);       // Length
    FBReq[1] = 0;               // Request
    FBReq[2] = LE32(0x00038002);// SetClockRate
    FBReq[3] = LE32(12);
    FBReq[4] = 0;
    FBReq[5] = LE32(clock_id);
    FBReq[6] = LE32(speed);
    FBReq[7] = 0;
    FBReq[8] = 0;

    arm_flush_cache((intptr_t)FBReq, 36);
    mbox_send(8, mmu_virt2phys((intptr_t)FBReq));
    mbox_recv(8);
    arm_dcache_invalidate((intptr_t)FBReq, 36);   /* Pi4000: else a core with a
                                                    stale cache line reads the 0 it wrote */

    return LE32(FBReq[6]);
}

static void get_vc_memory_nl(void **base, uint32_t *size)
{
    FBReq[0] = LE32(4*8);
    FBReq[1] = 0;
    FBReq[2] = LE32(0x00010006);
    FBReq[3] = LE32(8);
    FBReq[4] = 0;
    FBReq[5] = 0;
    FBReq[6] = 0;
    FBReq[7] = 0;

    arm_flush_cache((intptr_t)FBReq, 32);
    mbox_send(8, mmu_virt2phys((intptr_t)FBReq));
    mbox_recv(8);

    if (base) {
        *base = (void *)(intptr_t)LE32(FBReq[5]);
    }

    if (size) {
        *size = LE32(FBReq[6]);
    }
}

static struct Size get_display_size_nl()
{
    struct Size sz;

    FBReq[0] = LE32(4*8);
    FBReq[1] = 0;
    FBReq[2] = LE32(0x00040003);
    FBReq[3] = LE32(8);
    FBReq[4] = 0;
    FBReq[5] = 0;
    FBReq[6] = 0;
    FBReq[7] = 0;

    arm_flush_cache((intptr_t)FBReq, 32);
    mbox_send(8, mmu_virt2phys((intptr_t)FBReq));
    mbox_recv(8);

    sz.width = LE32(FBReq[5]);
    sz.height = LE32(FBReq[6]);

    return sz;
}

static uint32_t enable_unicam_domain_nl()
{
    FBReq[0] = LE32(4 * 8);      // Length
    FBReq[1] = 0;                // Request
    FBReq[2] = LE32(0x00038030); // SetClockRate
    FBReq[3] = LE32(8);
    FBReq[4] = 0;
    FBReq[5] = LE32(14); // unicam1
    FBReq[6] = LE32(1);
    FBReq[7] = 0;

    arm_flush_cache((intptr_t)FBReq, 32);
    mbox_send(8, mmu_virt2phys((intptr_t)FBReq));
    mbox_recv(8);

    return LE32(FBReq[6]);
}

static void init_display_nl(struct Size dimensions, void **framebuffer, uint32_t *pitch)
{
    int c = 1;
    int pos_buffer_base = 0;
    int pos_buffer_pitch = 0;

    FBReq[c++] = 0;                 // Request
    FBReq[c++] = LE32(0x48003);     // SET_RESOLUTION
    FBReq[c++] = LE32(8);
    FBReq[c++] = 0;
    FBReq[c++] = LE32(dimensions.width);
    FBReq[c++] = LE32(dimensions.height);

    FBReq[c++] = LE32(0x48004);          // Virtual resolution: duplicate physical size...
    FBReq[c++] = LE32(8);
    FBReq[c++] = 0;
    FBReq[c++] = LE32(dimensions.width);
    FBReq[c++] = LE32(dimensions.height);

    FBReq[c++] = LE32(0x48005);   // Set depth
    FBReq[c++] = LE32(4);
    FBReq[c++] = LE32(0);
    FBReq[c++] = LE32(16);

    FBReq[c++] = LE32(0x40001); // Allocate buffer
    FBReq[c++] = LE32(8);
    FBReq[c++] = LE32(0);
    pos_buffer_base = c;
    FBReq[c++] = LE32(64);
    FBReq[c++] = LE32(0);

    FBReq[c++] = LE32(0x40008); // Get pitch
    FBReq[c++] = LE32(4);
    FBReq[c++] = LE32(0);
    pos_buffer_pitch = c;
    FBReq[c++] = LE32(0);

    FBReq[c++] = 0;

    FBReq[0] = LE32(c << 2);

    arm_flush_cache((intptr_t)FBReq, c * 4);
    mbox_send(8, mmu_virt2phys((intptr_t)FBReq));
    mbox_recv(8);
    arm_dcache_invalidate((intptr_t)FBReq, c*4);

    uint32_t _base = LE32(FBReq[pos_buffer_base]);
    uint32_t _pitch = LE32(FBReq[pos_buffer_pitch]);

    if ((_base & 0xc0000000) == 0x40000000)
    {
        // Cached buffer
    }
    else if ((_base & 0xc0000000) == 0xc0000000)
    {
        // Uncached buffer
    }
    _base &= ~0xc0000000;

    if (framebuffer)
        *framebuffer = (void*)(intptr_t)_base;

    if (pitch)
        *pitch = _pitch;
}

#define PL011_ICR_FLAGS (PL011_ICR_RXIC|PL011_ICR_TXIC|PL011_ICR_RTIC|PL011_ICR_FEIC|PL011_ICR_PEIC|PL011_ICR_BEIC|PL011_ICR_OEIC|PL011_ICR_RIMIC|PL011_ICR_CTSMIC|PL011_ICR_DSRMIC|PL011_ICR_DCDMIC)

#define DEF_BAUD 115200

#define PL011_DIVCLOCK(baud, clock)     ((clock * 4) / baud)
#define PL011_BAUDINT(baud, clock)      ((PL011_DIVCLOCK(baud, clock) & 0xFFFFFFC0) >> 6)
#define PL011_BAUDFRAC(baud, clock)     ((PL011_DIVCLOCK(baud, clock) & 0x0000003F) >> 0)

#define GPIO_BASE                                       (ARM_PERIIOBASE + 0x200000)
#define GPFSEL1                                         (GPIO_BASE + 0x4)
#define GPPUD                                           (GPIO_BASE + 0x94)
#define GPPUDCLK0                                       (GPIO_BASE + 0x98)

#ifdef PISTORM_ANY_MODEL

void setup_serial()
{
    of_node_t *e = NULL;
    int async = 0;

    serial_up = 1;

    e = dt_find_node("/chosen");
    if (e)
    {
        of_property_t * prop = dt_find_property(e, "bootargs");
        if (prop)
        {
            if (strstr(prop->op_value, "fast_serial")) {
                fast_serial = 1;
                fastSerial_init();
            }
            else
                fast_serial = 0;
            
            if (strstr(prop->op_value, "async_log")) {
                async = 1;
            }
        }
    }

    if (async) {
        q_buffer = tlsf_malloc(tlsf, Q_SIZE);
        q_head = 0;
        q_tail = 0;
    }
}

#else

void setup_serial()
{
    unsigned int        uartvar;
    unsigned const int uartbaud = 115200;
    unsigned int uartclock;
    unsigned int uartdivint;
    unsigned int uartdivfrac;

    uartclock = get_clock_rate(2);

    wr32le(PL011_0_BASE + PL011_CR, 0);

    uartvar = rd32le(GPFSEL1);
    uartvar &= ~(7<<12);                        // TX on GPIO14
    uartvar |= 4<<12;                           // alt0
    uartvar &= ~(7<<15);                        // RX on GPIO15
    uartvar |= 4<<15;                           // alt0
    wr32le(GPFSEL1, uartvar);

    /* Disable pull-ups and pull-downs on rs232 lines */
    wr32le(GPPUD, 0);

    for (uartvar = 0; uartvar < 150; uartvar++) __asm__ volatile ("nop");

    wr32le(GPPUDCLK0, (1 << 14)|(1 << 15));

    for (uartvar = 0; uartvar < 150; uartvar++) __asm__ volatile ("nop");

    wr32le(GPPUDCLK0, 0);

    wr32le(PL011_0_BASE + PL011_ICR, PL011_ICR_FLAGS);
    uartdivint = PL011_BAUDINT(uartbaud, uartclock);
    wr32le(PL011_0_BASE + PL011_IBRD, uartdivint);
    uartdivfrac = PL011_BAUDFRAC(uartbaud, uartclock);
    wr32le(PL011_0_BASE + PL011_FBRD, uartdivfrac);
    wr32le(PL011_0_BASE + PL011_LCRH, PL011_LCRH_WLEN8|PL011_LCRH_FEN);           // 8N1, Fifo enabled
    wr32le(PL011_0_BASE + PL011_CR, PL011_CR_UARTEN|PL011_CR_TXE|PL011_CR_RXE);   // enable the uart, tx and rx

    for (uartvar = 0; uartvar < 150; uartvar++) __asm__ volatile ("nop");

    serial_up = 1;
}

#endif

/* Pi4000: one mailbox user at a time, on every core - aga_hvs.c takes the
   same lock. mbox_recv takes any answer on channel 8, so two cores asking
   at once read each other's answers (Pi 4: the USB chip's firmware call
   timed out, the VL805 stayed without its code). */
volatile int bm_mbox_busy;
static void mbox_lock(void) { while (__atomic_test_and_set(&bm_mbox_busy, __ATOMIC_ACQUIRE)) __asm__ volatile("yield"); }
static void mbox_unlock(void) { __atomic_clear(&bm_mbox_busy, __ATOMIC_RELEASE); }
uint32_t frf_get_board_revision(void) { mbox_lock(); uint32_t r = frf_get_board_revision_nl(); mbox_unlock(); return r; }
uint32_t get_clock_rate(uint32_t clock_id) { mbox_lock(); uint32_t r = get_clock_rate_nl(clock_id); mbox_unlock(); return r; }
uint32_t get_clock_rate_measured(uint32_t clock_id) { mbox_lock(); uint32_t r = get_clock_rate_measured_nl(clock_id); mbox_unlock(); return r; }
int get_edid_block(uint32_t block, uint8_t *out) { mbox_lock(); int r = get_edid_block_nl(block, out); mbox_unlock(); return r; }
uint32_t get_max_clock_rate(uint32_t clock_id) { mbox_lock(); uint32_t r = get_max_clock_rate_nl(clock_id); mbox_unlock(); return r; }
uint32_t get_min_clock_rate(uint32_t clock_id) { mbox_lock(); uint32_t r = get_min_clock_rate_nl(clock_id); mbox_unlock(); return r; }
uint32_t set_clock_rate(uint32_t clock_id, uint32_t speed) { mbox_lock(); uint32_t r = set_clock_rate_nl(clock_id, speed); mbox_unlock(); return r; }
void get_vc_memory(void **base, uint32_t *size) { mbox_lock(); get_vc_memory_nl(base, size); mbox_unlock(); }
struct Size get_display_size(void) { mbox_lock(); struct Size r = get_display_size_nl(); mbox_unlock(); return r; }
uint32_t enable_unicam_domain(void) { mbox_lock(); uint32_t r = enable_unicam_domain_nl(); mbox_unlock(); return r; }
void init_display(struct Size dimensions, void **framebuffer, uint32_t *pitch) { mbox_lock(); init_display_nl(dimensions, framebuffer, pitch); mbox_unlock(); }

/* Pi4000: a whole property request through the proven path above - Emu68's
   own FBReq page (phys 0x1000, which the firmware answers on every Pi),
   under the one lock, with a timeout instead of waiting for ever.
   buf: the request (little-endian words), copied in and the answer back.
   Returns 0 when the firmware answered with success, -1 when not, -2 on
   timeout. wait 0: give up at once when another user holds the mailbox. */
int frf_mbox_property(uint32_t *buf, uint32_t bytes, int wait, uint32_t timeout_ms)
{
    if (bytes > 128 * 4 || (bytes & 3)) return -1;
    if (wait) mbox_lock();
    else if (__atomic_test_and_set(&bm_mbox_busy, __ATOMIC_ACQUIRE)) return -1;
    volatile uint32_t *mbox_read = (uint32_t*)(ARM_PERIIOBASE + 0xB880);
    volatile uint32_t *mbox_status = (uint32_t*)(ARM_PERIIOBASE + 0xB898);
    int rc = -2;
    for (uint32_t i = 0; i < bytes / 4; i++) FBReq[i] = buf[i];
    arm_flush_cache((intptr_t)FBReq, bytes);
    uint32_t addr = (uint32_t)mmu_virt2phys((intptr_t)FBReq);
    /* stale answers (a request that timed out earlier) out of the way */
    for (int n = 0; n < 8 && !(LE32(*mbox_status) & MBOX_RX_EMPTY); n++) { dmb(); (void)LE32(*mbox_read); dmb(); }
    uint64_t f, t0, t;
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(f));
    __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(t0));
    uint64_t end = t0 + f * timeout_ms / 1000;
    mbox_send(8, addr);
    for (;;) {
        uint32_t st;
        do {
            st = LE32(*mbox_status); dsb();
            __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r"(t));
            if (t > end) goto out;
        } while (st & MBOX_RX_EMPTY);
        dmb();
        uint32_t r = LE32(*mbox_read);
        dmb();
        if ((r & MBOX_CHANMASK) == 8 && (r & ~MBOX_CHANMASK) == (addr & ~MBOX_CHANMASK)) break;
    }
    arm_dcache_invalidate((intptr_t)FBReq, bytes);
    for (uint32_t i = 0; i < bytes / 4; i++) buf[i] = FBReq[i];
    rc = (LE32(buf[1]) == 0x80000000u) ? 0 : -1;
out:
    mbox_unlock();
    return rc;
}

