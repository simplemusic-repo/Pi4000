/* frf_data_part.h — BM-Amiga FAT32 data-partition scanner.
 *
 * At boot the ARM scans the second FAT32 partition (the "BM-AMIGA" data
 * partition, PC-readable) and:
 *   1. Loads up to FRF_ADF_PRELOAD ADFs from amiga/adf/ into the internal
 *      ADF swap slots (dsk_slot[]) so the OSD can offer them without any
 *      AmigaOS-side tooling.
 *   2. Finds and returns the path to the Kickstart ROM in amiga/rom/ so
 *      start.c can override the initramfs-embedded ROM (future feature).
 *   3. Copies amiga/config/ files into ARM-accessible buffers.
 *
 * The scan is intentionally limited: it reads only the minimum needed to
 * populate the swap slots.  Large ADFs (1.76 MB HD) are pre-read in full;
 * DD ADFs (880 KB) likewise.  Total RAM budget: 4 × 1.76 MB = ~7 MB.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 BM-Amiga project contributors.
 */
#ifndef FRF_DATA_PART_H
#define FRF_DATA_PART_H

#include <stdint.h>

/* Maximum ADFs pre-loaded into swap slots at boot.
 * Must be ≤ DSK_SLOTS (defined in aga_glue.c).                             */
#define FRF_ADF_PRELOAD  4

/* Scan the data partition and populate internal ADF swap slots.
 *
 * Call once during ARM init, after memory management is live.
 * Returns the number of ADFs loaded (0..FRF_ADF_PRELOAD).
 *
 * On success the first ADF is auto-inserted into DF0 if no boot-ADF was
 * already supplied via the initramfs.                                        */
int frf_data_part_scan(void);

/* Returns 1 if the data partition was found and mounted successfully.        */
int frf_data_part_ready(void);

#endif /* FRF_DATA_PART_H */
