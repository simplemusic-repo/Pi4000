/* bm_sd.h — BM-Amiga: SD card access from the ARM side (Pi 3 SDHOST).
 *
 * Used only at times when the Amiga side does not touch the card:
 *   - at boot, before the 68k starts (settings, Kickstart, ADFs)
 *   - from the OSD, while the 68k is paused, immediately before a Pi reboot
 * The Amiga's brcm-sdhc.device re-initialises the card itself when it starts,
 * so whatever state is left here does not matter to it.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef BM_SD_H
#define BM_SD_H

#include <stdint.h>

/* Reset the controller and identify the card. 0 = ready, <0 = error.
 * Safe to call again (e.g. before writing from the OSD). */
int bm_sd_init(void);

/* 512-byte sectors. 0 = ok, <0 = error. */
int bm_sd_read(uint32_t lba, uint32_t count, void *buf);
int bm_sd_write(uint32_t lba, uint32_t count, const void *buf);

/* While the Amiga runs, its brcm-sdhc.device owns the card (selected, in
 * transfer state, its own clock and bus width). Shared mode reads without
 * touching that: no re-init, single-block reads only (no RCA needed), only
 * when the controller is idle, registers restored afterwards. The 68k must
 * be paused (OSD open). Writes are refused in shared mode. */
void bm_sd_set_shared(int on);

/* Full Pi reset through the PM watchdog. Does not return. */
void bm_pi_reboot(void) __attribute__((noreturn));

#endif
