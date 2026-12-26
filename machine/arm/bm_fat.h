/* bm_fat.h — Pi4000: small FAT32 / exFAT reader and writer for the card.
 * SPDX-License-Identifier: MIT
 */
#ifndef BM_FAT_H
#define BM_FAT_H

#include <stdint.h>

typedef struct {
    char     name[96];
    uint32_t clus;          /* first cluster, 0 = empty file                */
    uint64_t size;          /* bytes (exFAT directories: their allocation)   */
    uint32_t dirent_lba;    /* where its (short / file) entry lives         */
    uint16_t dirent_off;
    uint8_t  is_dir;
    uint8_t  attr;          /* FAT attribute byte                            */
    uint8_t  contig;        /* exFAT: clusters in one run, no FAT chain      */
    uint8_t  dir_contig;    /* the same for the directory it is in           */
    uint32_t dir_clus;      /* the directory it is in (0 = root)             */
    uint32_t dir_nclus;     /* its clusters, when dir_contig                 */
    uint32_t slot_first;    /* its first directory slot (long name / file)   */
    uint32_t slot_short;    /* its last slot (short entry / last name)       */
    uint32_t mtime;         /* last change, DOS format: date << 16 | time    */
    uint8_t  sfn[11];       /* FAT32: the short name as the card has it (entry_now) */
} bm_file_t;

/* Mount the n-th FAT32 or exFAT partition of the card (1 = boot, 2 = data).
   0 (v1.57, a USB stick): one without a partition table, else its first. */
int bm_fat_mount(int nth);
/* 1 when the mounted partition is exFAT */
int bm_fat_is_exfat(void);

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

/* ---- writing (folder drives) ------------------------------------------------
   Errors are negative AmigaDOS error numbers where one fits: */
#define BM_FAT_E_EXISTS    (-203)   /* ERROR_OBJECT_EXISTS          */
#define BM_FAT_E_NOTFOUND  (-205)   /* ERROR_OBJECT_NOT_FOUND       */
#define BM_FAT_E_NAME      (-210)   /* ERROR_INVALID_COMPONENT_NAME */
#define BM_FAT_E_TYPE      (-212)   /* ERROR_OBJECT_WRONG_TYPE      */
#define BM_FAT_E_NOTEMPTY  (-216)   /* ERROR_DIRECTORY_NOT_EMPTY    */
#define BM_FAT_E_FULL      (-221)   /* ERROR_DISK_FULL              */
#define BM_FAT_E_IO        (-218)   /* ERROR_NOT_A_DOS_DISK (I/O)   */

/* A new empty file or directory `name` in directory `dir` (path). */
int bm_fat_create(const char *dir, const char *name, int is_dir, bm_file_t *out);
/* Write len bytes at off, growing the file (a gap reads as zeros). */
int bm_fat_write_at(bm_file_t *f, uint64_t off, const void *data, uint32_t len);
/* Read up to len bytes at off. Returns bytes read or <0. */
int bm_fat_read_at(const bm_file_t *f, uint64_t off, void *buf, uint32_t len);
/* Set the file's size: cut off, or grow with zeros. */
/* clusters of the file that count as free are marked again (v1.69); 1: there were some */
int bm_fat_mend(bm_file_t *f);
int bm_fat_truncate(bm_file_t *f, uint64_t size);
/* a new, empty exFAT file: size bytes as one contiguous run, only the first
   zero_bytes zeroed (v1.32). BM_FAT_E_FULL: no run that long free */
int bm_fat_alloc_run(bm_file_t *f, uint64_t size, uint32_t zero_bytes);
/* Delete a file or an empty directory. */
int bm_fat_delete(const char *path);
/* Move / rename: the object at `from` becomes `name` in directory `todir`. */
int bm_fat_rename(const char *from, const char *todir, const char *name);

/* Size and free space of the mounted partition, in bytes. The first call
   may take a moment (FAT32: the whole FAT is counted once). 0 = ok. */
int bm_fat_space(uint64_t *total, uint64_t *free);

/* v1.57: the volume label (Latin-1, trailing blanks cut; "" = none) */
int bm_fat_label(char *out, int max);

#endif
