/* bm_sd.h — BM-Amiga: SD card access from the ARM side (Pi 3 SDHOST).
 *
 * Users: settings, Kickstart and floppies (boot, OSD) and the hardfiles the
 * Amiga reads and writes through bm_hd (core 2). Calls are serialised.
 * The Amiga has no SD card driver of its own (the brcm-sdhc/emmc devices are
 * left out of the Emu68 ROM): the card belongs to the kernel alone.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef BM_SD_H
#define BM_SD_H

#include <stdint.h>

/* Reset the controller and identify the card. 0 = ready, <0 = error.
 * Safe to call again (e.g. before writing from the OSD). */
int bm_sd_init(void);

/* The card's size in 512-byte sectors (from its CSD), 0 = unknown. */
uint32_t bm_sd_sectors(void);

/* 512-byte sectors. 0 = ok, <0 = error. */
int bm_sd_read(uint32_t lba, uint32_t count, void *buf);
int bm_sd_write(uint32_t lba, uint32_t count, const void *buf);

/* Obsolete, kept for old callers: does nothing any more. */
void bm_sd_set_shared(int on);

/* Full Pi reset through the PM watchdog. Does not return. */
void bm_pi_reboot(void) __attribute__((noreturn));

#endif
