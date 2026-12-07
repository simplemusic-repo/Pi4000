/* bm_hd.h — BM-Amiga: hard disk images (.hdf) for the Amiga.
 *
 * The kernel reads and writes the image files on the SD card; the Amiga
 * only sees them as units of bmhd.device (tools/bmhd), never the card.
 * The two talk through one shared page (struct bmhd_shared) that the Emu68
 * ROM board maps for the 68k; core 2 serves the requests.
 *
 * Both sides are big-endian and lay the structure out the same way
 * (32-bit fields only, 68k alignment).
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef BM_HD_H
#define BM_HD_H

#include <stdint.h>

#define BMHD_MAGIC     0x424d4844u     /* "BMHD" */
#define BMHD_VERSION   1u
#define BMHD_UNITS     4u
#define BMHD_BUF       (128u * 1024u)  /* data window: 256 sectors */
#define BMHD_PLACEHOLDER 0xB5A1B5A1u   /* in bmhd.device, patched to the page's address */

enum { BMHD_IDLE = 0, BMHD_REQ = 1, BMHD_BUSY = 2, BMHD_DONE = 3, BMHD_ERROR = 4 };
enum { BMHD_READ = 1, BMHD_WRITE = 2 };

struct bmhd_unit {                       /* 64 bytes */
    uint32_t present;                    /* 1 = an image is there              */
    uint32_t readonly;
    uint32_t blocks;                     /* 512-byte sectors                    */
    int32_t  bootpri;
    uint32_t sectors, surfaces, reserved;/* plain hardfile geometry, 0 = auto  */
    uint32_t flags;                      /* reserved                            */
    char     dosname[32];                /* "DH0"                               */
};

struct bmhd_shared {
    uint32_t magic, version, units, bufbytes;        /* 0x00 */
    uint32_t state, seq, cmd, unit;                  /* 0x10 */
    uint32_t lba, count, result, completed;          /* 0x20: result = sectors done or <0 */
    uint32_t reserved[4];                            /* 0x30 */
    struct bmhd_unit unit_info[BMHD_UNITS];          /* 0x40 .. 0x140 */
    uint8_t  pad[0x200 - 0x140];
    uint8_t  data[BMHD_BUF];                         /* 0x200 */
};

/* core 0, before the 68k starts: the hardfile lines of the machine's .uae
   (hardfile2= / hardfile=), each resolved to a file in amiga/hdf */
void bm_hd_boot(const char *uae_text);
/* Emu68 ROM board mapping: the page for the 68k, at map_base + off.
   Returns the 68k address of the page, 0 when there is none. */
uint32_t bm_hd_map(uint32_t map_base, uint32_t off);
/* core 2, all the time: serve a pending request */
void bm_hd_service(void);

/* for the menu: the image of unit u ("" = none) */
const char *bm_hd_unit_file(int u);

#endif
