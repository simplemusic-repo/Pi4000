/* mbr.h — MBR partition table scanner for Emu68-AGA.
 *
 * Finds FAT16/FAT32 and exFAT partitions on a raw SD/eMMC device.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 BM-Amiga project contributors.
 */
#ifndef MBR_H
#define MBR_H

#include <stdint.h>

#define PART_TYPE_FAT16        0x06
#define PART_TYPE_FAT16B       0x0E
#define PART_TYPE_FAT32        0x0B
#define PART_TYPE_FAT32_LBA    0x0C
#define PART_TYPE_EXFAT        0x07   /* also NTFS; check signature to confirm */
#define PART_TYPE_EMU68_VIRT   0x76   /* Emu68 virtual Amiga hard drive        */

typedef struct {
    uint8_t  status;
    uint8_t  chs_first[3];
    uint8_t  type;
    uint8_t  chs_last[3];
    uint32_t lba_start;
    uint32_t lba_size;
} __attribute__((packed)) mbr_part_t;

/* Scan the MBR and return the LBA start of the first FAT32 partition.
 * Returns 0 if not found.                                                    */
uint32_t mbr_find_fat32(void);
uint32_t mbr_find_fat32_nth(int n);  /* 1=first, 2=second FAT32 partition */

/* Return the LBA start of partition with 1-based index (1..4).
 * Returns 0 if the slot is empty or index is out of range.                  */
uint32_t mbr_part_lba(int index);

/* Return the partition type byte for a given 1-based slot. */
uint8_t mbr_part_type(int index);

/* Fill all four mbr_part_t entries from LBA 0.
 * Returns 0 on success.                                                      */
int mbr_read(mbr_part_t out[4]);

#endif /* MBR_H */
