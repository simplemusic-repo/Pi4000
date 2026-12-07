/* frf_data_part.c — BM-Amiga: ARM-side FAT32 data-partition scanner.
 *
 * Called once from start.c after AGA chipset init, before the M68k JIT
 * starts.  Reads ADFs from the second FAT32 partition (the PC-writable
 * BM-AMIGA data partition) and pre-loads them into the internal ADF swap
 * slots so the user can pick them from the OSD without any AmigaOS tool.
 *
 * Layout on the data partition:
 *   amiga/adf/   — *.adf files (DD 880 KB or HD 1760 KB)
 *   amiga/rom/   — kick*.rom (optional; overrides initramfs-embedded ROM)
 *   amiga/config/— future: OSD settings, key mappings
 *
 * Partition detection:
 *   The image has three primary partitions:
 *     1. FAT32  (boot, 256 MB)   — kernel / initramfs
 *     2. FAT32  (data, 256 MB+)  — PC-readable user files
 *     3. type 0x76               — AmigaOS HDD (brcm-emmc.device native)
 *   mbr_find_fat32_nth(2) returns the LBA start of partition 2.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 BM-Amiga project contributors.
 */

#include "frf_data_part.h"

#include "fatfs/bcm_emmc.h"
#include "fatfs/fat32.h"
#include "fatfs/mbr.h"

/* Standard headers must come before support.h: support.h defines __used__ as
 * a macro which clashes with glibc's __has_attribute(__used__) check in
 * sys/cdefs.h when that header is pulled in by stdlib.h. */
#include <stdlib.h>
#include <string.h>
/* kprintf() and other Emu68 support layer wrappers.                           */
#include "support.h"

/* From aga_glue.c — insert an ADF into a drive and optionally populate a
 * swap slot.  Declared here rather than in a header to avoid a header
 * dependency cycle; the linker resolves it.                                   */
extern int aga_boot_insert_adf(int drive, const uint8_t *adf, uint32_t size, int wprot);

/* Pre-load an ADF image into a swap slot from ARM init code (before M68k
 * starts).  Defined in aga_glue.c (declared weak here so we build even if
 * the aga_glue version is not linked).                                        */
extern void __attribute__((weak))
aga_preload_slot(int slot, const uint8_t *buf, uint32_t size);

/* ---- module state --------------------------------------------------------- */

static int          s_ready;   /* 1 after successful mount                     */
static fat32_fs_t  *s_fs;      /* mounted FAT32 context for the data partition  */

/* ---- ROM list state ------------------------------------------------------- */

#define FRF_ROM_MAX  8          /* max ROMs we track in amiga/rom/             */

static char  s_rom_names[FRF_ROM_MAX][32];  /* filenames, e.g. "kick31.rom"   */
static int   s_rom_count;                   /* how many found                  */
static int   s_rom_active_idx;              /* index of active ROM, -1 = none  */
static uint8_t *s_rom_buf;                  /* loaded ROM bytes (boot only)    */
static uint32_t s_rom_buf_size;

/* ---- helpers -------------------------------------------------------------- */

/** True if file extension matches (case-insensitive ASCII). */
static int ext_match(const char *name, const char *ext)
{
    const char *dot = 0;
    for (const char *p = name; *p; p++)
        if (*p == '.') dot = p;
    if (!dot) return 0;
    dot++;
    for (int i = 0; ext[i]; i++) {
        char a = dot[i], b = ext[i];
        if (a >= 'A' && a <= 'Z') a += 32;
        if (b >= 'A' && b <= 'Z') b += 32;
        if (a != b) return 0;
    }
    return dot[0] != 0;
}

/** Resolve a directory path and return the first_cluster of the final entry.
 *  Returns 0 on failure, or the cluster number (1 is valid for FAT root-dir
 *  cluster which fat32_opendir() treats as root when == 0 internally — but
 *  our fat32_stat already resolves it correctly).                             */
static int resolve_dir(fat32_fs_t *fs, const char *path, uint32_t *out_cluster)
{
    fat32_entry_t e;
    if (fat32_stat(fs, path, &e) != 1) return 0;
    if (!e.is_dir) return 0;
    *out_cluster = e.first_cluster;
    return 1;
}

/** Read an entire file from the mounted FAT32 partition into a heap buffer.
 *  Returns pointer to buffer (caller must free) or NULL on error.
 *  *out_size is set to the actual number of bytes read.                       */
static uint8_t *read_whole_file(fat32_fs_t *fs, const char *path, uint32_t *out_size)
{
    fat32_entry_t e;
    if (fat32_stat(fs, path, &e) != 1 || e.is_dir) return 0;

    uint32_t sz = e.size;
    if (sz == 0 || sz > 2u * 1024u * 1024u) return 0;   /* max 2 MB sanity  */

    uint8_t *buf = (uint8_t *)calloc(1, sz);
    if (!buf) return 0;

    fat32_file_t f = fat32_fopen(fs, &e);
    int got = fat32_fread(&f, buf, sz);
    if ((uint32_t)got != sz) {
        free(buf);
        return 0;
    }
    *out_size = sz;
    return buf;
}

/* ---- public API ----------------------------------------------------------- */

int frf_data_part_ready(void) { return s_ready; }

/**
 * Scan the data partition and populate ADF swap slots.
 *
 * Returns the number of ADFs loaded.
 */
int frf_data_part_scan(void)
{
    /* -- Step 1: initialise the SD card block driver ------------------------- */
    if (bcm_emmc_init() != 0) {
        kprintf("[DATA] bcm_emmc_init failed — skipping data partition scan\n");
        return 0;
    }

    /* -- Step 2: find the second FAT32 partition ----------------------------- */
    uint32_t lba = mbr_find_fat32_nth(2);
    if (lba == 0) {
        kprintf("[DATA] data partition (FAT32 #2) not found in MBR\n");
        return 0;
    }
    kprintf("[DATA] data partition at LBA %u\n", (unsigned)lba);

    /* -- Step 3: mount the partition ----------------------------------------- */
    s_fs = fat32_mount(lba);
    if (!s_fs) {
        kprintf("[DATA] fat32_mount failed (lba=%u)\n", (unsigned)lba);
        return 0;
    }
    s_ready = 1;

    /* -- Step 4: scan amiga/adf/ for ADF files ------------------------------- */
    int adf_count = 0;

    uint32_t adf_dir_cluster = 0;
    if (!resolve_dir(s_fs, "amiga/adf", &adf_dir_cluster)) {
        kprintf("[DATA] amiga/adf not found — no ADFs pre-loaded\n");
        goto rom_scan;
    }

    {
        fat32_dir_t dir = fat32_opendir(s_fs, adf_dir_cluster);
        fat32_entry_t ent;

        while (fat32_dir_read(&dir, &ent) == 1 && adf_count < FRF_ADF_PRELOAD) {
            if (ent.is_dir) continue;
            if (!ext_match(ent.name, "adf")) continue;

            /* Build full path: amiga/adf/<name> */
            char path[80];
            int plen = 0;
            const char *prefix = "amiga/adf/";
            while (*prefix && plen < 70) path[plen++] = *prefix++;
            for (const char *p = ent.name; *p && plen < (int)(sizeof(path) - 1); p++)
                path[plen++] = *p;
            path[plen] = '\0';

            uint32_t sz = 0;
            uint8_t *buf = read_whole_file(s_fs, path, &sz);
            if (!buf) {
                kprintf("[DATA] ADF read failed: %s\n", path);
                continue;
            }

            /* Validate ADF size: 880 KB (DD) or 1760 KB (HD) */
            if (sz != 901120u && sz != 1802240u) {
                kprintf("[DATA] %s: unexpected size %u — skipped\n",
                        ent.name, (unsigned)sz);
                free(buf);
                continue;
            }

            if (adf_count == 0) {
                /* Slot 0: auto-insert into DF0 at boot (write-protected).
                 * aga_boot_insert_adf() allocates & copies into dsk_slot[0]. */
                int rc = aga_boot_insert_adf(0, buf, sz, /*wprot=*/1);
                if (rc == 0)
                    kprintf("[DATA] ADF slot 0: %s -> DF0 (auto)\n", ent.name);
                else
                    kprintf("[DATA] ADF slot 0: DF0 insert failed rc=%d\n", rc);
            } else {
                /* Slots 1-3: pre-load into swap memory, available via OSD. */
                if (aga_preload_slot) {
                    aga_preload_slot(adf_count, buf, sz);
                    kprintf("[DATA] ADF slot %d: %s (%u KB)\n",
                            adf_count, ent.name, sz >> 10);
                }
            }

            free(buf);   /* aga_boot_insert_adf and aga_preload_slot copy the data */
            adf_count++;
        }
    }

    kprintf("[DATA] %d ADF(s) loaded from data partition\n", adf_count);

rom_scan:
    /* -- Step 5: look for a user-supplied Kickstart ROM ---------------------- */
    {
        uint32_t rom_dir_cluster = 0;
        if (resolve_dir(s_fs, "amiga/rom", &rom_dir_cluster)) {
            fat32_dir_t rdir = fat32_opendir(s_fs, rom_dir_cluster);
            fat32_entry_t rent;
            while (fat32_dir_read(&rdir, &rent) == 1) {
                if (rent.is_dir) continue;
                /* Accept kick*.rom */
                const char *n = rent.name;
                if (!((n[0]=='k'||n[0]=='K') && (n[1]=='i'||n[1]=='I') &&
                      (n[2]=='c'||n[2]=='C') && (n[3]=='k'||n[3]=='K')))
                    continue;
                if (!ext_match(rent.name, "rom")) continue;

                kprintf("[DATA] user ROM found: amiga/rom/%s (size %u)\n",
                        rent.name, (unsigned)rent.size);
                /* ROM override is a future feature; presence is logged. */
                /* TODO: call frf_load_rom_from_fat32("amiga/rom/<name>")  */
                break;
            }
        }
    }

    return adf_count;
}
