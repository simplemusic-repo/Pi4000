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
    fclose(sd_img);
    puts("OK");
    return 0;
}
