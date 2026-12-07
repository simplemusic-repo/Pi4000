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

/* Early ROM pre-load — call BEFORE the initramfs ROM is mapped.
 *
 * Mounts the FAT32 data partition, reads amiga/rom/active.txt (if present)
 * to find the user-selected ROM filename, then loads that ROM file into a
 * tlsf-allocated buffer.
 *
 * If active.txt is absent or the named file is missing, falls back to the
 * first kick*.rom / aros.rom found in amiga/rom/ (priority: kick31.rom >
 * kick20.rom > kick13.rom > aros.rom > any other *.rom).
 *
 * On success:
 *   *out_rom  → pointer to ROM bytes in ARM heap (caller must NOT free;
 *               the buffer is kept for the lifetime of the boot process)
 *   *out_size → ROM size in bytes (262144, 524288, 1048576 or 2097152)
 *   returns 1
 *
 * On failure (no data partition, no ROM file, unsupported size):
 *   returns 0, *out_rom / *out_size unchanged.
 *
 * Also scans for all available ROMs and stores the list internally so the
 * OSD can query it with frf_data_part_rom_list().                           */
int frf_data_part_preload_rom(void **out_rom, uint32_t *out_size);

/* ROM list (populated by frf_data_part_preload_rom or frf_data_part_scan).
 *
 * frf_data_part_rom_count() — number of ROMs found in amiga/rom/
 * frf_data_part_rom_name(i) — filename of ROM i (e.g. "kick31.rom")
 * frf_data_part_rom_active()— index of the currently active ROM (-1 = default initramfs ROM)
 * frf_data_part_rom_select(i)—write amiga/rom/active.txt with ROM i's name  */
int         frf_data_part_rom_count(void);
const char *frf_data_part_rom_name(int i);
int         frf_data_part_rom_active(void);
int         frf_data_part_rom_select(int i);

#endif /* FRF_DATA_PART_H */
