/* bm_mkfs.h — Pi4000: making the data partition on the first start.
 * SPDX-License-Identifier: MIT
 */
#ifndef BM_MKFS_H
#define BM_MKFS_H
#include <stdint.h>

/* Format sectors start .. start+len-1 of the card as exFAT. 0 = ok. */
int bm_mkfs_exfat(uint32_t start, uint32_t len, const char *label, uint32_t serial);

/* No data partition yet: make it (MBR entry 2, exFAT "PI4000", the starter
   files from the boot partition's pi4000/daten). 0 = partition 2 mounted. */
int bm_mkfs_first_start(void);

#endif
