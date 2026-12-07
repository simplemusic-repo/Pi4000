/* mbr.c — MBR partition scanner.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 BM-Amiga project contributors.
 */

#include "mbr.h"
#include "bcm_emmc.h"
#include <string.h>

/* MBR partition table is at offset 0x1BE in LBA 0. */
#define MBR_PART_OFFSET 0x1BE
#define MBR_SIGNATURE   0xAA55

static mbr_part_t cached[4];
static int        mbr_valid = 0;

int mbr_read(mbr_part_t out[4])
{
    uint8_t buf[512];
    if (bcm_emmc_read_block(0, buf) != 0) return -1;

    uint16_t sig;
    memcpy(&sig, buf + 510, 2);
    if (sig != MBR_SIGNATURE) return -1;

    memcpy(out, buf + MBR_PART_OFFSET, 4 * sizeof(mbr_part_t));
    return 0;
}

static int ensure(void)
{
    if (!mbr_valid) {
        if (mbr_read(cached) != 0) return 0;
        mbr_valid = 1;
    }
    return 1;
}

uint32_t mbr_part_lba(int index)
{
    if (index < 1 || index > 4) return 0;
    if (!ensure()) return 0;
    return cached[index - 1].lba_start;
}

uint8_t mbr_part_type(int index)
{
    if (index < 1 || index > 4) return 0;
    if (!ensure()) return 0;
    return cached[index - 1].type;
}

uint32_t mbr_find_fat32(void)
{
    if (!ensure()) return 0;
    for (int i = 0; i < 4; i++) {
        uint8_t t = cached[i].type;
        if (t == PART_TYPE_FAT32 || t == PART_TYPE_FAT32_LBA)
            return cached[i].lba_start;
    }
    /* Fall back: FAT16 */
    for (int i = 0; i < 4; i++) {
        uint8_t t = cached[i].type;
        if (t == PART_TYPE_FAT16 || t == PART_TYPE_FAT16B)
            return cached[i].lba_start;
    }
    return 0;
}

/* Find the Nth FAT32/FAT16 partition (n=1 → first, n=2 → second, etc.).
 * Returns LBA start, or 0 if not found.                                      */
uint32_t mbr_find_fat32_nth(int n)
{
    if (!ensure()) return 0;
    int found = 0;
    for (int i = 0; i < 4; i++) {
        uint8_t t = cached[i].type;
        if (t == PART_TYPE_FAT32 || t == PART_TYPE_FAT32_LBA ||
            t == PART_TYPE_FAT16 || t == PART_TYPE_FAT16B) {
            found++;
            if (found == n) return cached[i].lba_start;
        }
    }
    return 0;
}
