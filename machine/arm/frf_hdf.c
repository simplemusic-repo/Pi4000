/* frf_hdf.c — HDF → virtual SCSI bridge implementation for Emu68-AGA.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 BM-Amiga project contributors.
 */

#include "frf_hdf.h"
#include "fatfs/bcm_emmc.h"
#include "fatfs/fat32.h"
#include "fatfs/mbr.h"

#include <support.h>    /* kprintf */
#include <string.h>

/* ── Global state ───────────────────────────────────────────────────────── */

frf_hdf_slot_t frf_hdf_slots[FRF_HDF_MAX];
int            frf_hdf_count = 0;

static fat32_fs_t *s_fs = NULL;   /* mounted FAT32 filesystem handle          */

/* ── Internal helpers ───────────────────────────────────────────────────── */

/* File handle for sequential streaming of HDF data during scan only.
   After scan, reads are done sector-by-sector via the fat32 layer.          */
static fat32_file_t s_fh[FRF_HDF_MAX];

/* Try to mount the first FAT32 (or FAT16) partition on the SD card. */
static fat32_fs_t *mount_fat(void)
{
    if (bcm_emmc_init() != 0) {
        kprintf("[HDF] eMMC init failed\n");
        return NULL;
    }
    uint32_t lba = mbr_find_fat32();
    if (!lba) {
        kprintf("[HDF] No FAT32 partition found\n");
        return NULL;
    }
    fat32_fs_t *fs = fat32_mount(lba);
    if (!fs) kprintf("[HDF] FAT32 mount failed at LBA %u\n", lba);
    return fs;
}

/* ── Public API ─────────────────────────────────────────────────────────── */

int frf_hdf_scan(void)
{
    memset(frf_hdf_slots, 0, sizeof(frf_hdf_slots));
    frf_hdf_count = 0;

    s_fs = mount_fat();
    if (!s_fs) return 0;

    /* Look up amiga/hdf directory */
    fat32_entry_t hdf_dir;
    if (!fat32_stat(s_fs, "amiga/hdf", &hdf_dir) || !hdf_dir.is_dir) {
        kprintf("[HDF] amiga/hdf not found on FAT32\n");
        return 0;
    }

    fat32_dir_t d = fat32_opendir(s_fs, hdf_dir.first_cluster);
    fat32_entry_t e;

    while (fat32_dir_read(&d, &e) == 1 && frf_hdf_count < FRF_HDF_MAX) {
        if (e.is_dir) continue;

        /* Check .hdf extension (case-insensitive) */
        int nlen = (int)strlen(e.name);
        if (nlen < 5) continue;
        const char *ext = e.name + nlen - 4;
        if (!((ext[0] == '.' || ext[0] == '.') &&
              ((ext[1] == 'h' || ext[1] == 'H') &&
               (ext[2] == 'd' || ext[2] == 'D') &&
               (ext[3] == 'f' || ext[3] == 'F')))) continue;

        uint32_t secs = e.size / 512;
        if (secs == 0) {
            kprintf("[HDF] Skipping empty file: %s\n", e.name);
            continue;
        }

        frf_hdf_slot_t *slot = &frf_hdf_slots[frf_hdf_count];
        snprintf(slot->path, sizeof(slot->path), "amiga/hdf/%s", e.name);
        slot->size_sectors  = secs;
        slot->fat_cluster   = e.first_cluster;
        slot->fat_file_size = e.size;
        slot->valid         = 1;
        slot->write_protect = 1;   /* all HDFs are read-only for now          */

        s_fh[frf_hdf_count] = fat32_fopen(s_fs, &e);

        kprintf("[HDF] Slot %d: %s (%u sectors, %u MB)\n",
                frf_hdf_count, e.name, secs, secs / 2048);

        frf_hdf_count++;
    }

    kprintf("[HDF] %d HDF file(s) mounted\n", frf_hdf_count);
    return frf_hdf_count;
}

int frf_hdf_read(int slot, uint32_t lba, uint32_t count, uint8_t *buf)
{
    if (slot < 0 || slot >= frf_hdf_count) return -1;
    frf_hdf_slot_t *s = &frf_hdf_slots[slot];
    if (!s->valid) return -1;
    if (lba + count > s->size_sectors) return -1;
    if (!s_fs) return -1;

    /* Seek file to byte offset lba*512 and read count*512 bytes */
    fat32_file_t fh = s_fh[slot];
    /* Reset to start of file and fast-seek to lba */
    /* NOTE: fat32_file_t has no seek — we do a fresh open + forward read.
       For small HDFs this is acceptable; for large HDFs a seek implementation
       in fat32.c would be needed.  Added as a known limitation.              */
    fat32_entry_t dummy;
    dummy.first_cluster = s->fat_cluster;
    dummy.size          = s->fat_file_size;
    dummy.is_dir        = 0;
    fh = fat32_fopen(s_fs, &dummy);

    /* Skip lba * 512 bytes */
    uint32_t skip = lba * 512u;
    uint8_t  discard[512];
    while (skip >= 512) {
        int r = fat32_fread(&fh, discard, 512);
        if (r <= 0) return -1;
        skip -= (uint32_t)r;
    }

    /* Read count * 512 bytes */
    uint32_t total = count * 512u;
    uint32_t done  = 0;
    while (done < total) {
        int r = fat32_fread(&fh, buf + done, total - done);
        if (r <= 0) return -1;
        done += (uint32_t)r;
    }
    return 0;
}

uint32_t frf_hdf_sectors(int slot)
{
    if (slot < 0 || slot >= frf_hdf_count) return 0;
    return frf_hdf_slots[slot].valid ? frf_hdf_slots[slot].size_sectors : 0;
}
