/* bm_fat.h — BM-Amiga: small FAT32 reader/rewriter for the data partition.
 * SPDX-License-Identifier: MIT
 */
#ifndef BM_FAT_H
#define BM_FAT_H

#include <stdint.h>

typedef struct {
    char     name[96];
    uint32_t clus;          /* first cluster, 0 = empty file                */
    uint32_t size;
    uint32_t dirent_lba;    /* where the short entry lives (for rewriting)  */
    uint16_t dirent_off;
    uint8_t  is_dir;
} bm_file_t;

/* Mount the n-th FAT32 partition of the card (1 = boot, 2 = data). */
int bm_fat_mount(int nth);

/* Path relative to the partition root, '/' separated, case-insensitive. */
int bm_fat_find(const char *path, bm_file_t *out);

/* Calls cb for every entry of a directory (path, "" = root).
 * cb returns nonzero to stop. Returns number of entries seen or <0. */
int bm_fat_list(const char *dir, int (*cb)(const bm_file_t *f, void *ctx), void *ctx);

/* Same, for a directory already found (no path walk). */
int bm_fat_list_dir(const bm_file_t *dir, int (*cb)(const bm_file_t *f, void *ctx), void *ctx);

/* Reads up to max bytes from offset 0. Returns bytes read or <0. */
int bm_fat_read(const bm_file_t *f, void *buf, uint32_t max);

/* Replaces the contents of an existing file. Grows or shrinks the cluster
 * chain and updates the size in the directory entry. 0 = ok. */
int bm_fat_rewrite(bm_file_t *f, const void *data, uint32_t len);

/* The file's sectors on the card as runs of consecutive LBAs: start[i],
 * count[i], at most max of them. Returns the number of runs or <0.
 * start == NULL: only counts them. */
int bm_fat_runs(const bm_file_t *f, uint32_t *start, uint32_t *count, int max);

/* Forget the cached sector (before reading at run time). */
void bm_fat_invalidate(void);

#endif
