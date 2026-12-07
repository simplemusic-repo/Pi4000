/* bcm_emmc.c — Minimal BCM2711 eMMC/SD block driver for Emu68-AGA ARM64.
 *
 * We re-use the SD controller state left by the Pi bootloader and issue
 * raw CMD17/CMD18 (single/multi-block read) over the SDHCI register set.
 *
 * Both BCM2835-SDHCI (Pi 3, offset 0x300000) and BCM2711 EMMC2
 * (Pi 4 / CM4, offset 0x340000) are supported; the right controller is
 * selected at runtime by reading ARM_PERIIOBASE from the Emu68 device tree.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 BM-Amiga project contributors.
 */

#include "bcm_emmc.h"
/* Standard headers before support.h: support.h defines __used__ which
 * clashes with glibc cdefs.h's __has_attribute(__used__) check. */
#include <stddef.h>
#include <support.h>        /* kprintf, ARM_PERIIOBASE                        */
#include <devicetree.h>     /* dt_find_node, dt_get_property                  */

/* ── SDHCI register offsets (32-bit words) ─────────────────────────────── */
#define SDHCI_ARG2          0x00
#define SDHCI_BLKSIZECNT    0x04
#define SDHCI_ARG1          0x08
#define SDHCI_CMDTM        0x0C
#define SDHCI_RESP0         0x10
#define SDHCI_RESP1         0x14
#define SDHCI_RESP2         0x18
#define SDHCI_RESP3         0x1C
#define SDHCI_DATA          0x20
#define SDHCI_STATUS        0x24
#define SDHCI_CONTROL0      0x28
#define SDHCI_CONTROL1      0x2C
#define SDHCI_INTERRUPT     0x30
#define SDHCI_IRPT_MASK     0x34
#define SDHCI_IRPT_EN       0x38
#define SDHCI_CONTROL2      0x3C
#define SDHCI_SLOTISR_VER   0xFC

/* CMDTM flags */
#define CMD_INDEX_SHIFT     24
#define CMD_RESP_48         (2 << 16)
#define CMD_RESP_136        (1 << 16)
#define CMD_RESP_BUSY       (3 << 16)
#define CMD_ISDATA          (1 << 21)
#define CMD_READ            (1 << 4)
#define CMD_MULTIBLK        (1 << 5)
#define CMD_BLKCNT_EN       (1 << 1)
#define CMD_AUTO_CMD12      (1 << 2)

/* STATUS flags */
#define STATUS_CMD_INHIBIT  (1 << 0)
#define STATUS_DAT_INHIBIT  (1 << 1)
#define STATUS_READ_AVAIL   (1 << 11)

/* INTERRUPT flags */
#define INT_CMD_DONE        (1 << 0)
#define INT_DATA_DONE       (1 << 1)
#define INT_READ_READY      (1 << 5)
#define INT_ERROR           (1 << 15)
#define INT_CTO_ERR         (1 << 16)
#define INT_DTO_ERR         (1 << 20)

#define SDHCI_TIMEOUT       100000u   /* spin iterations before giving up     */

/* ── Peripheral base detection ─────────────────────────────────────────── */
/* ARM_PERIIOBASE is defined as ((intptr_t)io_base) in support_rpi.c but
   that extern is only available inside raspi compilation units.  We read
   the value that Emu68 stored in the device tree instead.                    */

static volatile uint32_t *sdhci;   /* mapped SDHCI base                       */
static int card_hc;                /* 1 = SDHC/SDXC (address in blocks)       */

static inline uint32_t rd(uint32_t off)
{
    return __atomic_load_n(sdhci + (off >> 2), __ATOMIC_RELAXED);
}
static inline void wr(uint32_t off, uint32_t val)
{
    __atomic_store_n(sdhci + (off >> 2), val, __ATOMIC_RELAXED);
}

/* ── Helpers ────────────────────────────────────────────────────────────── */
static int wait_clear(uint32_t reg, uint32_t mask)
{
    for (unsigned i = 0; i < SDHCI_TIMEOUT; i++)
        if (!(rd(reg) & mask)) return 0;
    return -1;
}

static int wait_set(uint32_t reg, uint32_t mask)
{
    for (unsigned i = 0; i < SDHCI_TIMEOUT; i++)
        if (rd(reg) & mask) return 0;
    return -1;
}

static int send_cmd(uint32_t cmd, uint32_t arg)
{
    if (wait_clear(SDHCI_STATUS, STATUS_CMD_INHIBIT))
        return -1;
    wr(SDHCI_INTERRUPT, 0xFFFFFFFFu);   /* clear pending interrupts            */
    wr(SDHCI_ARG1, arg);
    wr(SDHCI_CMDTM, cmd);
    if (wait_set(SDHCI_INTERRUPT, INT_CMD_DONE | INT_ERROR))
        return -1;
    if (rd(SDHCI_INTERRUPT) & INT_ERROR)
        return -1;
    return 0;
}

/* ── Init ───────────────────────────────────────────────────────────────── */
int bcm_emmc_init(void)
{
    /* Determine which controller to use.
       The Emu68 device tree has /emu68/brcm-emmc enabled on Pi4/CM4.
       On Pi3 there is no brcm-emmc node, only brcm-sdhc.                     */
    uintptr_t periph_base;
    of_node_t *n;

    /* Try to get peripheral base from DT; fall back to Pi4 address.          */
    n = dt_find_node("/emu68");
    if (n) {
        of_property_t *p = dt_find_property(n, "peripheral-base");
        if (p && p->op_length == 4)
            periph_base = __builtin_bswap32(*(uint32_t *)p->op_value);
        else
            periph_base = 0xf2000000uL;   /* default: Pi4 mapped address      */
    } else {
        periph_base = 0xf2000000uL;
    }

    /* BCM2711 EMMC2 at offset 0x340000; BCM2835-compat SDHCI at 0x300000.
       If /emu68/brcm-emmc node exists and is enabled → use EMMC2.           */
    of_node_t *emmc_node = dt_find_node("/emu68/brcm-emmc");
    uint32_t sd_offset;
    if (emmc_node) {
        of_property_t *sp = dt_find_property(emmc_node, "status");
        int enabled = (!sp || strncmp((char *)sp->op_value, "disabled", 8));
        sd_offset = enabled ? 0x340000u : 0x300000u;
    } else {
        sd_offset = 0x300000u;   /* Pi3: BCM2835-compat SDHCI                 */
    }

    sdhci = (volatile uint32_t *)(periph_base + sd_offset);

    kprintf("[EMMC] Probe at 0x%08lx\n", (unsigned long)(periph_base + sd_offset));

    /* Confirm controller present — slot/version register should be non-zero. */
    uint32_t ver = rd(SDHCI_SLOTISR_VER);
    if (ver == 0 || ver == 0xFFFFFFFFu) {
        kprintf("[EMMC] Controller not present (ver=0x%08x)\n", ver);
        return -1;
    }

    /* The Pi bootloader already performed card identification.
       We only need to know whether this is an SDHC card (block addressing).  */

    /* Send CMD55 + ACMD41 to check OCR and determine HC status.
       If the bootloader left the card in transfer state this may need
       a CMD0 (GO_IDLE_STATE) first — we try both.                            */

    /* CMD8: SEND_IF_COND — Pi bootloader will have done this but let's
       re-send to bring card back to known state.                              */
    send_cmd((8u << CMD_INDEX_SHIFT) | CMD_RESP_48, 0x1AAu);

    /* ACMD41: SD_SEND_OP_COND with HCS bit */
    for (int retry = 0; retry < 500; retry++) {
        if (send_cmd((55u << CMD_INDEX_SHIFT) | CMD_RESP_48, 0)) break;
        uint32_t r = rd(SDHCI_RESP0);
        if (send_cmd((41u << CMD_INDEX_SHIFT) | CMD_RESP_48,
                     0x50FF8000u)) continue;
        r = rd(SDHCI_RESP0);
        if (r & (1u << 31)) {
            card_hc = (r >> 30) & 1;   /* CCS bit */
            kprintf("[EMMC] Card ready, HC=%d\n", card_hc);
            return 0;
        }
    }

    /* If ACMD41 didn't work the card may already be in transfer state
       (which is fine — the bootloader left it there).  Assume SDHC.         */
    kprintf("[EMMC] Card assumed SDHC (bootloader init)\n");
    card_hc = 1;
    return 0;
}

/* ── Block read ─────────────────────────────────────────────────────────── */
int bcm_emmc_read_blocks(uint32_t lba, uint32_t count, uint8_t *buf)
{
    if (!sdhci || count == 0) return -1;

    uint32_t addr = card_hc ? lba : (lba * 512u);

    if (wait_clear(SDHCI_STATUS, STATUS_CMD_INHIBIT | STATUS_DAT_INHIBIT))
        return -1;

    wr(SDHCI_INTERRUPT, 0xFFFFFFFFu);
    wr(SDHCI_BLKSIZECNT, (count << 16) | 512u);

    uint32_t cmd_flags = CMD_RESP_48 | CMD_ISDATA | CMD_READ;
    uint32_t cmd_idx;
    if (count > 1) {
        cmd_idx  = 18u;   /* CMD18 READ_MULTIPLE_BLOCK */
        cmd_flags |= CMD_MULTIBLK | CMD_BLKCNT_EN | CMD_AUTO_CMD12;
    } else {
        cmd_idx  = 17u;   /* CMD17 READ_SINGLE_BLOCK */
    }

    wr(SDHCI_ARG1, addr);
    wr(SDHCI_CMDTM, (cmd_idx << CMD_INDEX_SHIFT) | cmd_flags);

    uint32_t *dst = (uint32_t *)(void *)buf;
    for (uint32_t b = 0; b < count; b++) {
        /* Wait for read-data-available interrupt */
        if (wait_set(SDHCI_INTERRUPT, INT_READ_READY | INT_ERROR | INT_DATA_DONE))
            return -1;
        if (rd(SDHCI_INTERRUPT) & INT_ERROR)
            return -1;
        wr(SDHCI_INTERRUPT, INT_READ_READY);

        for (int w = 0; w < 128; w++)   /* 128 × 4 bytes = 512 bytes          */
            *dst++ = rd(SDHCI_DATA);
    }

    /* Wait for data-done */
    if (wait_set(SDHCI_INTERRUPT, INT_DATA_DONE | INT_ERROR))
        return -1;
    wr(SDHCI_INTERRUPT, 0xFFFFFFFFu);

    return 0;
}

int bcm_emmc_read_block(uint32_t lba, uint8_t *buf)
{
    return bcm_emmc_read_blocks(lba, 1, buf);
}
