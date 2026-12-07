/* host stand-in for bm_sd: sectors of an image file */
#include <stdio.h>
#include <stdint.h>
#include "../../machine/arm/bm_sd.h"
FILE *sd_img;
int bm_sd_init(void) { return sd_img ? 0 : -1; }
int bm_sd_read(uint32_t lba, uint32_t n, void *b)
{ if (fseeko(sd_img, (off_t)lba * 512, SEEK_SET)) return -1; return fread(b, 512, n, sd_img) == n ? 0 : -2; }
int bm_sd_write(uint32_t lba, uint32_t n, const void *b)
{ if (fseeko(sd_img, (off_t)lba * 512, SEEK_SET)) return -1; return fwrite(b, 512, n, sd_img) == n ? 0 : -2; }
void bm_sd_set_shared(int on) { (void)on; }
uint32_t sd_card_sectors;
uint32_t bm_sd_sectors(void) { return sd_card_sectors; }
