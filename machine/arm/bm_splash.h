/* bm_splash.h — Pi4000: the user's own start picture (amiga/startbild/). */
#ifndef BM_SPLASH_H
#define BM_SPLASH_H
#include <stdint.h>

/* Draw a PNG/JPEG held in memory into a 16-bit (RGB565) framebuffer,
   scaled to fit, centred on black. 0 = drawn, <0 = nothing drawn. */
int bm_splash_render(const uint8_t *file, uint32_t len,
                     uint16_t *fb, uint32_t W, uint32_t H, uint32_t pitch,
                     uint64_t par_n, uint64_t par_d);

/* Look in amiga/startbild/ and draw what is there. 0 = the user's picture
   is on screen, <0 = none (keep the built-in splash). */
int bm_splash_user(uint16_t *fb, uint32_t W, uint32_t H, uint32_t pitch,
                   uint64_t par_n, uint64_t par_d);

#endif
