/* host test for bm_fat writing: run against an MBR image with a FAT32/exFAT
   partition 1, then check with fsck and mtools */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../../machine/arm/bm_fat.h"
extern FILE *sd_img;
#define CHECK(x) do { int _r = (x); if (_r) { printf("FAIL %s = %d (line %d)\n", #x, _r, __LINE__); exit(1); } } while (0)
static uint8_t big[3 * 1024 * 1024 + 777];
int main(int argc, char **argv)
{
    sd_img = fopen(argv[1], "r+b");
    if (!sd_img) return 2;
    CHECK(bm_fat_mount(1));
    bm_file_t f, g;
    /* directories */
    CHECK(bm_fat_create("", "amiga", 1, &f));
    CHECK(bm_fat_create("amiga", "hdd", 1, &f));
    CHECK(bm_fat_create("amiga/hdd", "Work", 1, &f));
    if (bm_fat_create("amiga/hdd", "work", 1, &f) != BM_FAT_E_EXISTS) { puts("FAIL exists"); return 1; }
    /* a small file, written in pieces */
    CHECK(bm_fat_create("amiga/hdd/Work", "Hello World.txt", 0, &f));
    CHECK(bm_fat_write_at(&f, 0, "Hallo ", 6));
    CHECK(bm_fat_write_at(&f, 6, "Amiga!\n", 7));
    /* a big one with an unaligned start and a gap */
    for (unsigned i = 0; i < sizeof big; i++) big[i] = (uint8_t)(i * 7 + (i >> 9));
    CHECK(bm_fat_create("amiga/hdd/Work", "big.bin", 0, &g));
    CHECK(bm_fat_write_at(&g, 0, big, 1000));
    CHECK(bm_fat_write_at(&g, 1000, big + 1000, sizeof big - 1000));
    CHECK(bm_fat_find("amiga/hdd/Work/big.bin", &g));
    if (g.size != sizeof big) { printf("FAIL size %u\n", (unsigned)g.size); return 1; }
    uint8_t *rb = malloc(sizeof big);
    if (bm_fat_read(&g, rb, sizeof big) != (int)sizeof big || memcmp(rb, big, sizeof big)) { puts("FAIL readback"); return 1; }
    /* gap: write past the end */
    CHECK(bm_fat_create("amiga/hdd/Work", "gap.bin", 0, &g));
    CHECK(bm_fat_write_at(&g, 70000, "END", 3));
    CHECK(bm_fat_find("amiga/hdd/Work/gap.bin", &g));
    memset(rb, 1, 70003);
    if (bm_fat_read(&g, rb, 70003) != 70003 || rb[0] || rb[69999] || memcmp(rb + 70000, "END", 3)) { puts("FAIL gap"); return 1; }
    /* truncate */
    CHECK(bm_fat_truncate(&g, 10));
    CHECK(bm_fat_truncate(&g, 5000));
    /* many files: the directory has to grow */
    char nm[64];
    for (int i = 0; i < 300; i++) {
        snprintf(nm, sizeof nm, "Datei Nummer %03d mit langem Namen.info", i);
        CHECK(bm_fat_create("amiga/hdd/Work", nm, 0, &f));
        CHECK(bm_fat_write_at(&f, 0, nm, (uint32_t)strlen(nm)));
    }
    for (int i = 0; i < 300; i += 2) {
        snprintf(nm, sizeof nm, "amiga/hdd/Work/Datei Nummer %03d mit langem Namen.info", i);
        CHECK(bm_fat_delete(nm));
    }
    /* rename in place (case), across directories, a directory */
    CHECK(bm_fat_rename("amiga/hdd/Work/Hello World.txt", "amiga/hdd/Work", "hello world.TXT"));
    CHECK(bm_fat_create("amiga/hdd/Work", "Sub", 1, &f));
    CHECK(bm_fat_rename("amiga/hdd/Work/big.bin", "amiga/hdd/Work/Sub", "Gross.bin"));
    CHECK(bm_fat_create("amiga/hdd", "Other", 1, &f));
    CHECK(bm_fat_rename("amiga/hdd/Work/Sub", "amiga/hdd/Other", "Moved"));
    if (bm_fat_delete("amiga/hdd/Other/Moved") != BM_FAT_E_NOTEMPTY) { puts("FAIL notempty"); return 1; }
    CHECK(bm_fat_create("amiga/hdd/Other", "Leer", 1, &f));
    CHECK(bm_fat_delete("amiga/hdd/Other/Leer"));
    CHECK(bm_fat_find("amiga/hdd/Other/Moved/Gross.bin", &g));
    memset(rb, 0, sizeof big);
    if (bm_fat_read(&g, rb, sizeof big) != (int)sizeof big || memcmp(rb, big, sizeof big)) { puts("FAIL moved readback"); return 1; }
    /* Latin-1 */
    CHECK(bm_fat_create("amiga/hdd/Work", "M\xfcller \xe4\xf6.txt", 0, &f));
    /* v1.32: a new hard disk as one run (exFAT only) */
    {
        bm_file_t h;
        CHECK(bm_fat_create("amiga/hdd/Work", "New1.hdf", 0, &h));
        int r = bm_fat_alloc_run(&h, 100u << 20, 1u << 20);
        if (r == 0) {
            static uint8_t z[4096];
            CHECK(bm_fat_find("amiga/hdd/Work/New1.hdf", &h));
            if (h.size != (100u << 20) || !h.contig) { puts("FAIL run size/contig"); return 1; }
            if (bm_fat_read(&h, z, sizeof z) != (int)sizeof z) { puts("FAIL run read"); return 1; }
            for (unsigned i = 0; i < sizeof z; i++) if (z[i]) { puts("FAIL run not zero"); return 1; }
            const char *tail = "end of disk";
            CHECK(bm_fat_write_at(&h, (100u << 20) - 64, tail, 11));
            puts("run OK");
        } else printf("run: %d (FAT32 expected)\n", r);
    }
    /* where a file was read or written last is remembered (pos_find): six files grown in turns,
       so their clusters lie mixed; read, written, cut, deleted at random, each against a copy */
    {
        enum { NF = 6, MAXF = 2 << 20 };
        static uint8_t copy[NF][MAXF], b2[100000];
        static uint32_t len[NF];
        bm_file_t h[NF];
        srand(1);
        for (int i = 0; i < NF; i++) {
            snprintf(nm, sizeof nm, "pos%d.bin", i);
            CHECK(bm_fat_create("amiga/hdd/Other", nm, 0, &h[i]));
        }
        for (int k = 0; k < 20000; k++) {
            int i = rand() % NF, what = rand() % 1000;
            uint32_t n = 1 + (uint32_t)rand() % (rand() % 4 ? 3000 : (uint32_t)sizeof b2);
            uint32_t off = len[i] ? (uint32_t)rand() % len[i] : 0;
            snprintf(nm, sizeof nm, "amiga/hdd/Other/pos%d.bin", i);
            if (what < 550) {
                uint32_t e = off + n > len[i] ? len[i] - off : n;
                int r = bm_fat_read_at(&h[i], off, b2, n);
                if (r != (int)e || memcmp(b2, copy[i] + off, e)) { printf("FAIL position: read %d at %u in step %d\n", i, off, k); return 1; }
            } else if (what < 985) {
                if (rand() % 3) off = len[i];                    /* mostly at the end */
                if (off + n > MAXF) continue;
                for (uint32_t j = 0; j < n; j++) b2[j] = (uint8_t)rand();
                CHECK(bm_fat_write_at(&h[i], off, b2, n));
                memcpy(copy[i] + off, b2, n);
                if (off + n > len[i]) len[i] = off + n;
            } else if (what < 995) {
                CHECK(bm_fat_truncate(&h[i], off));
                len[i] = off;
            } else {
                CHECK(bm_fat_delete(nm));
                CHECK(bm_fat_create("amiga/hdd/Other", nm + 16, 0, &h[i]));
                len[i] = 0;
            }
        }
        for (int i = 0; i < NF; i++) {
            snprintf(nm, sizeof nm, "amiga/hdd/Other/pos%d.bin", i);
            CHECK(bm_fat_find(nm, &h[i]));
            static uint8_t all[MAXF];
            if (h[i].size != len[i] || bm_fat_read(&h[i], all, MAXF) != (int)len[i] || memcmp(all, copy[i], len[i])) { puts("FAIL position: end"); return 1; }
            CHECK(bm_fat_delete(nm));
        }
        puts("positions OK");
    }
    fclose(sd_img);
    puts("OK");
    return 0;
}
