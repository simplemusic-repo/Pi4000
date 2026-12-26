/* bm_fat_usb.c - Pi4000 v1.57: a second, separate FAT32 / exFAT for the USB
 * stick. The very code of bm_fat.c, compiled once more with its own sector
 * cache, its own state and its own lock - and the stick's sectors instead of
 * the card's. Nothing on the card's side changes.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdint.h>
#include "bm_usb.h"

#define bm_sd_read          ufat_dev_read
#define bm_sd_write         ufat_dev_write
#define bm_fat_mount        ufat_mount
#define bm_fat_is_exfat     ufat_is_exfat
#define bm_fat_find         ufat_find
#define bm_fat_list         ufat_list
#define bm_fat_list_dir     ufat_list_dir
#define bm_fat_read         ufat_read
#define bm_fat_rewrite      ufat_rewrite
#define bm_fat_runs         ufat_runs
#define bm_fat_invalidate   ufat_invalidate
#define bm_fat_create       ufat_create
#define bm_fat_write_at     ufat_write_at
#define bm_fat_read_at      ufat_read_at
#define bm_fat_truncate     ufat_truncate
#define bm_fat_alloc_run    ufat_alloc_run
#define bm_fat_delete       ufat_delete
#define bm_fat_mend         ufat_mend
#define bm_fat_rename       ufat_rename
#define bm_fat_space        ufat_space
#define bm_fat_label        ufat_label

#include "bm_fat.c"

int ufat_dev_read(uint32_t lba, uint32_t count, void *buf) { return bm_usb_io(lba, count, buf, 0); }
int ufat_dev_write(uint32_t lba, uint32_t count, const void *buf) { return bm_usb_io(lba, count, (void *)buf, 1); }
