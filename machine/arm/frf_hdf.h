/* frf_hdf.h — HDF (Hardfile) → virtual SCSI bridge for Emu68-AGA.
 *
 * ARM reads up to FRF_HDF_MAX .hdf files from the FAT32 data partition
 * (amiga/hdf/*.hdf) and presents each as a virtual SCSI hard drive that
 * AmigaOS can see via brcm-emmc.device (or brcm-sdhc.device).
 *
 * Protocol:
 *   AmigaOS's brcm-emmc.device enumerates drives by probing LBA addresses
 *   that the ARM side intercepts.  For each HDF we reserve a "virtual slot"
 *   that maps a logical LBA range to a region inside the .hdf file on FAT32.
 *
 *   The FRF custom-register interface:
 *     $DFF1E0 (R)  — number of mounted HDF drives (0..FRF_HDF_MAX)
 *     $DFF1E2 (R)  — slot 0 size in 512-byte sectors (high word)
 *     $DFF1E4 (R)  — slot 0 size in 512-byte sectors (low word)
 *     …  (each slot adds 4 bytes: +8*(slot) for hi, +8*(slot)+2 for lo)
 *
 *   Block I/O is tunnelled through the existing FRF SCSI trap mechanism
 *   already used by brcm-emmc.device (aga_glue.c SCSI intercept).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 BM-Amiga project contributors.
 */
#ifndef FRF_HDF_H
#define FRF_HDF_H

#include <stdint.h>

/* Maximum number of .hdf files that can be mounted simultaneously. */
#define FRF_HDF_MAX  4

/* HDF slot descriptor (ARM-side). */
typedef struct {
    char     path[128];        /* "amiga/hdf/work.hdf" etc.                   */
    uint32_t size_sectors;     /* total 512-byte sectors in this HDF           */
    uint32_t fat_cluster;      /* first FAT32 data cluster of the .hdf file    */
    uint32_t fat_file_size;    /* byte size as reported by FAT32               */
    uint8_t  valid;            /* 1 if this slot is populated                  */
    uint8_t  write_protect;    /* 1 if opened read-only (all HDFs are RO)      */
} frf_hdf_slot_t;

/* Global slot table (defined in frf_hdf.c). */
extern frf_hdf_slot_t frf_hdf_slots[FRF_HDF_MAX];
extern int            frf_hdf_count;

/* Scan FAT32 partition for amiga/hdf/*.hdf and populate slot table.
 * Call once during ARM boot, after bcm_emmc_init().
 * Returns number of HDF files found (0..FRF_HDF_MAX).                       */
int frf_hdf_scan(void);

/* Read `count` 512-byte sectors starting at `lba` from HDF slot `slot`
 * into `buf`.  Returns 0 on success, -1 on error.
 * This is called by the SCSI intercept in aga_glue.c.                       */
int frf_hdf_read(int slot, uint32_t lba, uint32_t count, uint8_t *buf);

/* Return the number of sectors available in slot `slot`.
 * Returns 0 if the slot is invalid.                                          */
uint32_t frf_hdf_sectors(int slot);

#endif /* FRF_HDF_H */
