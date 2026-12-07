/* fat32.c — Minimal read-only FAT32/FAT16 for Emu68-AGA ARM64 bare-metal.
 *
 * Only supports:
 *   • FAT16 and FAT32 (not FAT12, not exFAT).
 *   • Read access (no write / create / delete).
 *   • Long File Names (LFN) stored as UCS-2 → ASCII downconverted.
 *   • Files up to 4 GiB (FAT32 file-size field is 32 bits).
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 BM-Amiga project contributors.
 */

#include "fat32.h"
#include "bcm_emmc.h"
/* Standard headers before support.h: support.h defines __used__ which
 * clashes with glibc cdefs.h's __has_attribute(__used__) check. */
#include <string.h>
#include <support.h>    /* kprintf, tlsf_malloc, tlsf_free */
#include <tlsf.h>

/* ── on-disk structures ─────────────────────────────────────────────────── */

typedef struct __attribute__((packed)) {
    uint8_t  jump[3];
    uint8_t  oem[8];
    uint16_t bytes_per_sector;
    uint8_t  sectors_per_cluster;
    uint16_t reserved_sectors;
    uint8_t  num_fats;
    uint16_t root_entry_count;   /* 0 for FAT32 */
    uint16_t total_sectors_16;
    uint8_t  media_type;
    uint16_t fat_size_16;        /* 0 for FAT32 */
    uint16_t sectors_per_track;
    uint16_t num_heads;
    uint32_t hidden_sectors;
    uint32_t total_sectors_32;
    /* FAT32 extended BPB follows */
    uint32_t fat_size_32;
    uint16_t ext_flags;
    uint16_t fs_version;
    uint32_t root_cluster;
    uint16_t fs_info;
    uint16_t backup_boot_sec;
    uint8_t  reserved[12];
    uint8_t  drive_number;
    uint8_t  reserved2;
    uint8_t  boot_sig;
    uint32_t volume_id;
    uint8_t  volume_label[11];
    uint8_t  fs_type[8];         /* "FAT32   " or "FAT16   " */
} bpb_t;

typedef struct __attribute__((packed)) {
    uint8_t  name[8];
    uint8_t  ext[3];
    uint8_t  attr;
    uint8_t  nt_res;
    uint8_t  crt_time_tenth;
    uint16_t crt_time;
    uint16_t crt_date;
    uint16_t lst_acc_date;
    uint16_t first_clus_hi;
    uint16_t wrt_time;
    uint16_t wrt_date;
    uint16_t first_clus_lo;
    uint32_t file_size;
} direntry_t;

typedef struct __attribute__((packed)) {
    uint8_t  order;
    uint16_t name1[5];
    uint8_t  attr;         /* must be 0x0F */
    uint8_t  type;
    uint8_t  checksum;
    uint16_t name2[6];
    uint16_t first_clus;
    uint16_t name3[2];
} lfn_entry_t;

#define ATTR_DIR    0x10
#define ATTR_LFN    0x0F
#define ATTR_VOL    0x08

/* ── filesystem handle ──────────────────────────────────────────────────── */

struct fat32_fs {
    uint32_t part_lba;           /* partition start LBA                       */
    uint32_t fat_lba;            /* LBA of FAT table                          */
    uint32_t data_lba;           /* LBA of cluster 2 (data area)             */
    uint32_t root_cluster;       /* FAT32: root dir cluster; FAT16: 0         */
    uint32_t root_lba;           /* FAT16: LBA of root directory              */
    uint32_t root_entries;       /* FAT16: number of root directory entries   */
    uint32_t spc;                /* sectors per cluster                        */
    uint8_t  fat_type;           /* 16 or 32                                  */
};

/* ── sector cache (single slot, good enough for sequential reads) ────────── */
static uint8_t  cache_buf[512];
static uint32_t cache_lba = 0xFFFFFFFFu;

static const uint8_t *read_sector(uint32_t lba)
{
    if (lba != cache_lba) {
        if (bcm_emmc_read_block(lba, cache_buf) != 0)
            return NULL;
        cache_lba = lba;
    }
    return cache_buf;
}

/* ── FAT cluster chain ───────────────────────────────────────────────────── */

static uint32_t fat_next(fat32_fs_t *fs, uint32_t cluster)
{
    if (fs->fat_type == 32) {
        uint32_t offset = cluster * 4;
        uint32_t lba    = fs->fat_lba + (offset / 512);
        const uint8_t *s = read_sector(lba);
        if (!s) return 0x0FFFFFFFu;
        uint32_t idx = (offset % 512) / 4;
        uint32_t val;
        memcpy(&val, s + (offset % 512), 4);
        val &= 0x0FFFFFFFu;
        return val;
    } else {
        /* FAT16 */
        uint32_t offset = cluster * 2;
        uint32_t lba    = fs->fat_lba + (offset / 512);
        const uint8_t *s = read_sector(lba);
        if (!s) return 0xFFFFu;
        uint16_t val;
        memcpy(&val, s + (offset % 512), 2);
        return val;
    }
}

static int fat_eoc(fat32_fs_t *fs, uint32_t cluster)
{
    if (fs->fat_type == 32) return cluster >= 0x0FFFFFF8u;
    return cluster >= 0xFFF8u;
}

/* ── Cluster → LBA ───────────────────────────────────────────────────────── */

static uint32_t clus_to_lba(fat32_fs_t *fs, uint32_t cluster)
{
    return fs->data_lba + (cluster - 2) * fs->spc;
}

/* ── Mount ──────────────────────────────────────────────────────────────── */

fat32_fs_t *fat32_mount(uint32_t part_lba)
{
    const uint8_t *s = read_sector(part_lba);
    if (!s) return NULL;

    bpb_t bpb;
    memcpy(&bpb, s, sizeof(bpb));

    uint16_t bps = bpb.bytes_per_sector;
    if (bps != 512) {
        kprintf("[FAT32] Unsupported sector size %u\n", bps);
        return NULL;
    }

    uint32_t fat_size = bpb.fat_size_16 ? bpb.fat_size_16 : bpb.fat_size_32;
    uint32_t total    = bpb.total_sectors_16 ? bpb.total_sectors_16
                                              : bpb.total_sectors_32;

    uint32_t root_lba_v  = part_lba + bpb.reserved_sectors
                         + bpb.num_fats * fat_size;
    uint32_t root_secs   = ((uint32_t)bpb.root_entry_count * 32 + 511) / 512;
    uint32_t data_start  = root_lba_v + root_secs;
    uint32_t data_clus   = (total - (data_start - part_lba)) / bpb.sectors_per_cluster;

    uint8_t fat_type;
    if (data_clus < 4085)       fat_type = 12;
    else if (data_clus < 65525) fat_type = 16;
    else                        fat_type = 32;

    if (fat_type == 12) {
        kprintf("[FAT32] FAT12 not supported\n");
        return NULL;
    }

    fat32_fs_t *fs = tlsf_malloc(tlsf, sizeof(*fs));
    if (!fs) return NULL;

    fs->part_lba     = part_lba;
    fs->fat_lba      = part_lba + bpb.reserved_sectors;
    fs->spc          = bpb.sectors_per_cluster;
    fs->fat_type     = fat_type;

    if (fat_type == 32) {
        fs->root_cluster = bpb.root_cluster;
        fs->root_lba     = 0;
        fs->root_entries = 0;
        fs->data_lba     = data_start;
    } else {
        fs->root_cluster = 0;
        fs->root_lba     = root_lba_v;
        fs->root_entries = bpb.root_entry_count;
        fs->data_lba     = data_start;
    }

    kprintf("[FAT32] Mounted FAT%u: part=%u fat=%u data=%u spc=%u\n",
            fat_type, part_lba, fs->fat_lba, fs->data_lba, fs->spc);
    return fs;
}

void fat32_unmount(fat32_fs_t *fs)
{
    tlsf_free(tlsf, fs);
}

/* ── LFN helpers ─────────────────────────────────────────────────────────── */

/* Append UCS-2LE characters from a 2-byte array to an ASCII output buffer.
 * Stops at NUL or end of array; advances *pos.                               */
static void lfn_append(char *out, int *pos, const uint16_t *src, int count)
{
    for (int i = 0; i < count; i++) {
        uint16_t ch;
        memcpy(&ch, &src[i], 2);
        if (ch == 0 || ch == 0xFFFF) break;
        out[(*pos)++] = (ch < 128) ? (char)ch : '?';
        if (*pos >= FAT_MAX_NAME - 1) break;
    }
}

/* ── Directory iteration ─────────────────────────────────────────────────── */

fat32_dir_t fat32_root(fat32_fs_t *fs)
{
    fat32_dir_t d;
    d.fs          = fs;
    d.dir_cluster = (fs->fat_type == 32) ? fs->root_cluster : 0;
    d.entry_index = 0;
    return d;
}

fat32_dir_t fat32_opendir(fat32_fs_t *fs, uint32_t cluster)
{
    fat32_dir_t d;
    d.fs          = fs;
    d.dir_cluster = cluster;
    d.entry_index = 0;
    return d;
}

int fat32_dir_read(fat32_dir_t *d, fat32_entry_t *out)
{
    fat32_fs_t *fs = d->fs;

    /* LFN accumulator */
    char   lfn_buf[FAT_MAX_NAME];
    int    lfn_len     = 0;
    int    lfn_pending = 0;
    uint8_t lfn_chk    = 0;

    uint32_t cluster      = d->dir_cluster;
    uint32_t entries_done = d->entry_index;

    for (;;) {
        /* Determine LBA for current entry */
        uint32_t lba;
        uint32_t entries_per_sec = 512 / 32;

        if (fs->fat_type == 16 && cluster == 0) {
            /* FAT16 root directory (fixed region) */
            uint32_t sec_offset = entries_done / entries_per_sec;
            if (sec_offset * entries_per_sec >= fs->root_entries) return 0;
            lba = fs->root_lba + sec_offset;
        } else {
            /* Cluster chain */
            if (!cluster || fat_eoc(fs, cluster)) return 0;
            uint32_t spc = fs->spc;
            uint32_t secs_in_clus = entries_done / entries_per_sec;
            if (secs_in_clus >= spc) {
                cluster = fat_next(fs, cluster);
                if (fat_eoc(fs, cluster)) return 0;
                entries_done -= spc * entries_per_sec;
                secs_in_clus  = 0;
                /* update saved cluster */
                d->dir_cluster = cluster;
            }
            lba = clus_to_lba(fs, cluster) + secs_in_clus;
        }

        const uint8_t *sec = read_sector(lba);
        if (!sec) return -1;

        uint32_t idx_in_sec = entries_done % entries_per_sec;
        const direntry_t *de = (const direntry_t *)(sec + idx_in_sec * 32);
        entries_done++;
        d->entry_index = entries_done;

        if (de->name[0] == 0x00) return 0;   /* end of directory */
        if (de->name[0] == 0xE5) {           /* deleted entry    */
            lfn_pending = 0; lfn_len = 0;
            continue;
        }

        if (de->attr == ATTR_LFN) {
            /* LFN entry */
            const lfn_entry_t *lf = (const lfn_entry_t *)de;
            uint8_t order = lf->order;
            if (order & 0x40) {             /* first LFN entry (last in seq)  */
                lfn_len     = 0;
                lfn_pending = 1;
                lfn_chk     = lf->checksum;
            }
            if (!lfn_pending) continue;

            /* Insert segment at the right position (segments are reversed)   */
            /* Simple approach: build LFN by prepending segments.             */
            char seg[14]; int slen = 0;
            lfn_append(seg, &slen, lf->name1, 5);
            lfn_append(seg, &slen, lf->name2, 6);
            lfn_append(seg, &slen, lf->name3, 2);

            /* Shift existing lfn_buf right by slen */
            int new_len = slen + lfn_len;
            if (new_len >= FAT_MAX_NAME) new_len = FAT_MAX_NAME - 1;
            memmove(lfn_buf + slen, lfn_buf, (uint32_t)lfn_len);
            memcpy(lfn_buf, seg, (uint32_t)slen);
            lfn_len = new_len;
            continue;
        }

        if (de->attr & ATTR_VOL) {           /* volume label — skip           */
            lfn_pending = 0; lfn_len = 0;
            continue;
        }

        /* Proper directory entry */
        uint32_t first_clus = ((uint32_t)de->first_clus_hi << 16)
                            | de->first_clus_lo;

        if (lfn_pending && lfn_len > 0) {
            lfn_buf[lfn_len] = '\0';
            strncpy(out->name, lfn_buf, FAT_MAX_NAME - 1);
            out->name[FAT_MAX_NAME - 1] = '\0';
        } else {
            /* 8.3 name */
            char n[13]; int ni = 0;
            for (int i = 0; i < 8 && de->name[i] != ' '; i++)
                n[ni++] = de->name[i];
            if (de->ext[0] != ' ') {
                n[ni++] = '.';
                for (int i = 0; i < 3 && de->ext[i] != ' '; i++)
                    n[ni++] = de->ext[i];
            }
            n[ni] = '\0';
            strncpy(out->name, n, FAT_MAX_NAME - 1);
        }

        /* Skip dot / dotdot */
        if (out->name[0] == '.' &&
            (out->name[1] == '\0' || (out->name[1] == '.' && out->name[2] == '\0'))) {
            lfn_pending = 0; lfn_len = 0;
            continue;
        }

        out->size          = de->file_size;
        out->first_cluster = first_clus;
        out->is_dir        = (de->attr & ATTR_DIR) ? 1 : 0;

        lfn_pending = 0; lfn_len = 0;
        return 1;
    }
}

/* ── Lookup / stat ───────────────────────────────────────────────────────── */

static int strcmp_ci(const char *a, const char *b)
{
    while (*a && *b) {
        char ca = (*a >= 'a' && *a <= 'z') ? (char)(*a - 32) : *a;
        char cb = (*b >= 'a' && *b <= 'z') ? (char)(*b - 32) : *b;
        if (ca != cb) return (unsigned char)ca - (unsigned char)cb;
        a++; b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

int fat32_lookup(fat32_fs_t *fs, uint32_t dir_cluster,
                 const char *name, fat32_entry_t *out)
{
    fat32_dir_t d = fat32_opendir(fs, dir_cluster);
    fat32_entry_t e;
    while (fat32_dir_read(&d, &e) == 1) {
        if (strcmp_ci(e.name, name) == 0) {
            *out = e;
            return 1;
        }
    }
    return 0;
}

int fat32_stat(fat32_fs_t *fs, const char *path, fat32_entry_t *out)
{
    char component[FAT_MAX_NAME];
    uint32_t cluster = (fs->fat_type == 32) ? fs->root_cluster : 0;
    fat32_entry_t e;

    while (*path == '/') path++;
    if (!*path) return 0;

    while (*path) {
        const char *sep = path;
        while (*sep && *sep != '/') sep++;
        int len = (int)(sep - path);
        if (len == 0) { path = sep + 1; continue; }
        if (len >= FAT_MAX_NAME) return 0;
        memcpy(component, path, (uint32_t)len);
        component[len] = '\0';

        if (!fat32_lookup(fs, cluster, component, &e)) return 0;

        path = sep;
        while (*path == '/') path++;

        if (*path && !e.is_dir) return 0;   /* not a dir but more path left   */
        cluster = e.first_cluster;
    }

    *out = e;
    return 1;
}

/* ── File read ───────────────────────────────────────────────────────────── */

fat32_file_t fat32_fopen(fat32_fs_t *fs, const fat32_entry_t *e)
{
    fat32_file_t f;
    f.fs              = fs;
    f.first_cluster   = e->first_cluster;
    f.current_cluster = e->first_cluster;
    f.size            = e->size;
    f.pos             = 0;
    return f;
}

int fat32_fread(fat32_file_t *f, void *buf, uint32_t len)
{
    fat32_fs_t *fs = f->fs;
    if (!len || f->pos >= f->size) return 0;
    if (f->pos + len > f->size) len = f->size - f->pos;

    uint8_t *dst   = (uint8_t *)buf;
    uint32_t total = 0;

    while (len > 0) {
        uint32_t sec_size  = 512u;
        uint32_t clus_size = fs->spc * sec_size;
        uint32_t clus_off  = f->pos % clus_size;
        uint32_t sec_in_c  = clus_off / sec_size;
        uint32_t byte_off  = clus_off % sec_size;

        uint32_t lba = clus_to_lba(fs, f->current_cluster) + sec_in_c;
        const uint8_t *sec = read_sector(lba);
        if (!sec) return (total > 0) ? (int)total : -1;

        uint32_t avail = sec_size - byte_off;
        uint32_t copy  = (avail < len) ? avail : len;

        /* Don't cross cluster boundary */
        uint32_t rem_in_clus = clus_size - clus_off;
        if (copy > rem_in_clus) copy = rem_in_clus;

        memcpy(dst, sec + byte_off, copy);
        dst    += copy;
        total  += copy;
        f->pos += copy;
        len    -= copy;

        /* Advance cluster if needed */
        if (f->pos % clus_size == 0 && f->pos < f->size) {
            f->current_cluster = fat_next(fs, f->current_cluster);
            if (fat_eoc(fs, f->current_cluster)) break;
        }
    }
    return (int)total;
}

uint32_t fat32_ftell(const fat32_file_t *f)  { return f->pos;  }
uint32_t fat32_fsize(const fat32_file_t *f)  { return f->size; }
