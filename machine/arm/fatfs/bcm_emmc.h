/* bcm_emmc.h — Minimal BCM2711 eMMC/SD block-layer for Emu68-AGA ARM64 bare-metal.
 *
 * Covers BCM2835-compatible SDHCI at ARM_PERIIOBASE + 0x300000 (Pi3)
 * and BCM2711 EMMC2 at ARM_PERIIOBASE + 0x340000 (Pi4/CM4).
 *
 * Usage:
 *   if (bcm_emmc_init() == 0) {
 *       uint8_t buf[512];
 *       bcm_emmc_read_block(0, buf);  // read LBA 0
 *   }
 *
 * This code runs AFTER the Pi bootloader has already initialised the SD
 * controller; we merely re-use the same hardware state and issue CMD17/18.
 * No clock negotiation or voltage-switching is attempted.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 BM-Amiga project contributors.
 */
#ifndef BCM_EMMC_H
#define BCM_EMMC_H

#include <stdint.h>

/* Returns 0 on success. */
int bcm_emmc_init(void);

/* Read one 512-byte sector from LBA `lba` into `buf`.
 * Returns 0 on success, -1 on error. */
int bcm_emmc_read_block(uint32_t lba, uint8_t *buf);

/* Read `count` consecutive sectors starting at `lba`.
 * Returns 0 on success. */
int bcm_emmc_read_blocks(uint32_t lba, uint32_t count, uint8_t *buf);

#endif /* BCM_EMMC_H */
