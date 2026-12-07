/* fat32.h — Minimal read-only FAT32 (and FAT16) filesystem for Emu68-AGA.
 *
 * Only the operations needed to list a directory and open/read a file are
 * implemented.  No write support.  exFAT is NOT supported by this module.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 BM-Amiga project contributors.
 */
#ifndef FAT32_H
#define FAT32_H

#include <stdint.h>
#include <stddef.h>

/* Maximum path component length (including NUL). */
#define FAT_MAX_NAME 256

/* ── Public types ───────────────────────────────────────────────────────── */

/* Opaque filesystem handle returned by fat32_mount(). */
typedef struct fat32_fs fat32_fs_t;

/* Iterator for directory listing. */
typedef struct {
    fat32_fs_t *fs;
    uint32_t    dir_cluster;   /* 0 → root dir (FAT16/FAT32 root region)     */
    uint32_t    entry_index;   /* next 32-byte entry index to examine         */
} fat32_dir_t;

/* Information about one directory entry. */
typedef struct {
    char     name[FAT_MAX_NAME];   /* UTF-8 / ASCII long name or 8.3          */
    uint32_t size;                 /* file size in bytes (0 for directories)  */
    uint32_t first_cluster;        /* starting data cluster                   */
    uint8_t  is_dir;               /* 1 if directory, 0 if file               */
} fat32_entry_t;

/* File handle. */
typedef struct {
    fat32_fs_t *fs;
    uint32_t    first_cluster;
    uint32_t    current_cluster;
    uint32_t    size;
    uint32_t    pos;              /* current byte position                    */
} fat32_file_t;

/* ── API ────────────────────────────────────────────────────────────────── */

/* Mount FAT16/FAT32 on the partition that starts at sector `part_lba`.
 * Uses bcm_emmc_read_blocks() internally.
 * Returns a heap-allocated handle, or NULL on error. */
fat32_fs_t *fat32_mount(uint32_t part_lba);

/* Free a mounted filesystem. */
void fat32_unmount(fat32_fs_t *fs);

/* Open the root directory for iteration.
 * Call fat32_dir_read() repeatedly until it returns 0. */
fat32_dir_t fat32_root(fat32_fs_t *fs);

/* Open a subdirectory identified by its first cluster. */
fat32_dir_t fat32_opendir(fat32_fs_t *fs, uint32_t cluster);

/* Read the next entry from a directory iterator.
 * Returns 1 if an entry was stored in *out, 0 when the directory is exhausted,
 * -1 on I/O error.  Dot and dotdot entries are skipped. */
int fat32_dir_read(fat32_dir_t *d, fat32_entry_t *out);

/* Look up a single name component (case-insensitive) starting from cluster
 * `dir_cluster` (0 = root).  On success fills *out and returns 1. */
int fat32_lookup(fat32_fs_t *fs, uint32_t dir_cluster,
                 const char *name, fat32_entry_t *out);

/* Resolve a full path like "amiga/hdf/work.hdf" starting from the root.
 * Returns 1 on success (and fills *out), 0 if not found, -1 on I/O error.  */
int fat32_stat(fat32_fs_t *fs, const char *path, fat32_entry_t *out);

/* Open a file by its entry. */
fat32_file_t fat32_fopen(fat32_fs_t *fs, const fat32_entry_t *e);

/* Read up to `len` bytes from file `f` into `buf`.
 * Returns bytes actually read (0 at end-of-file, -1 on error). */
int fat32_fread(fat32_file_t *f, void *buf, uint32_t len);

/* Return current position in file. */
uint32_t fat32_ftell(const fat32_file_t *f);

/* Return file size. */
uint32_t fat32_fsize(const fat32_file_t *f);

#endif /* FAT32_H */
