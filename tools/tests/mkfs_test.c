#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../../machine/arm/bm_fat.h"
#include "../../machine/arm/bm_mkfs.h"
extern FILE *sd_img; extern uint32_t sd_card_sectors;
int main(int argc, char **argv)
{
    (void)argc;
    sd_img = fopen(argv[1], "r+b");
    fseeko(sd_img, 0, SEEK_END);
    sd_card_sectors = (uint32_t)(ftello(sd_img) / 512);
    int r = bm_mkfs_first_start();
    printf("first start: %d, exfat=%d\n", r, bm_fat_is_exfat());
    if (r) return 1;
    bm_file_t f;
    if (bm_fat_find("amiga/rom/aros-rom.bin", &f)) { puts("FAIL no rom"); return 1; }
    printf("aros-rom.bin %llu bytes\n", (unsigned long long)f.size);
    { uint64_t t, fr; if (bm_fat_space(&t, &fr) == 0) printf("space: %llu MB, %llu MB free\n", (unsigned long long)(t >> 20), (unsigned long long)(fr >> 20)); }
    /* a big file over 4 GB, sparse-ish: write at 4.5 GB */
    if (argc > 2) {
        if (bm_fat_create("amiga/hdf", "big.hdf", 0, &f)) { puts("FAIL create big"); return 1; }
        if (bm_fat_write_at(&f, 4608ull << 20, "TAIL", 4)) { puts("FAIL write big"); return 1; }
        uint8_t b[4];
        if (bm_fat_find("amiga/hdf/big.hdf", &f) || bm_fat_read_at(&f, 4608ull << 20, b, 4) != 4 || memcmp(b, "TAIL", 4)) { puts("FAIL big readback"); return 1; }
        printf("big.hdf %llu bytes\n", (unsigned long long)f.size);
    }
    fclose(sd_img);
    puts("OK");
    return 0;
}
