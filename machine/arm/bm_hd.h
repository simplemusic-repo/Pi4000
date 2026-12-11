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
/* reserved[2] (v1.31): the kernel writes BMHD_MT_OK once AmigaOS has started
   (3 s without drive requests after the boot reads); bmhd.device clears it at
   every start. Until then requests run under Forbid() as before, after that
   under a semaphore, so the rest of the Amiga (mouse, keyboard) keeps running
   while a request waits for the card. */
#define BMHD_MT_OK     0x4d540001u     /* "MT" */
/* the most one request moves (v1.31): shorter waits for everything else */
#define BMHD_CHUNK     (32u * 1024u)
#define BMHD_PLACEHOLDER 0xB5A1B5A1u   /* in bmhd.device, patched to the page's address */

enum { BMHD_IDLE = 0, BMHD_REQ = 1, BMHD_BUSY = 2, BMHD_DONE = 3, BMHD_ERROR = 4 };
enum { BMHD_READ = 1, BMHD_WRITE = 2,
       /* folder drives (amiga/hdd/<name>): objects are keys, 1.. ; key 0 = the unit's root */
       BMHD_FS_LOOKUP = 3,   /* unit, lba = parent key, data = name -> fsinfo, result key  */
       BMHD_FS_EXAMINE = 4,  /* lba = key -> fsinfo                                      */
       BMHD_FS_NEXT = 5,     /* lba = dir key, count = index -> fsinfo, result <0 at end  */
       BMHD_FS_READ = 6,     /* lba = key, arg = offset, count = bytes -> data, result n  */
       BMHD_FS_PARENT = 7,   /* lba = key -> result parent key, 0 = none                  */
       /* writing (folder drives opened rw); errors come back as -(AmigaDOS error code) */
       BMHD_FS_CREATE = 8,   /* lba = parent key, data = name, arg: 1 = keep an existing
                                file (FINDUPDATE), 0 = empty it (FINDOUTPUT) -> fsinfo, key */
       BMHD_FS_MKDIR = 9,    /* lba = parent key, data = name -> fsinfo, result key        */
       BMHD_FS_WRITE = 10,   /* lba = key, arg = offset, count = bytes in data -> result n  */
       BMHD_FS_SETSIZE = 11, /* lba = key, arg = new size -> result 0                        */
       BMHD_FS_DELETE = 12,  /* lba = parent key, data = name -> result 0                    */
       BMHD_FS_RENAME = 13,  /* lba = key 1, arg = key 2, data = name1 \0 name2 -> result 0 */
       BMHD_FS_INFO = 14 };  /* -> data: uint32 blocks in all, free (512 bytes each)        */

#define BMHD_UF_FOLDER 1u    /* bmhd_unit.flags: a folder, not an image */

struct bmhd_fsinfo {
    uint32_t key, type;      /* type: 1 directory, 2 file, 3 the root */
    uint32_t size, days, mins, ticks;
    char     name[108];
};

struct bmhd_unit {                       /* 64 bytes */
    uint32_t present;                    /* 1 = an image is there              */
    uint32_t readonly;
    uint32_t blocks;                     /* 512-byte sectors                    */
    int32_t  bootpri;
    uint32_t sectors, surfaces, reserved;/* plain hardfile geometry, 0 = auto  */
    uint32_t flags;                      /* BMHD_UF_*                           */
    char     dosname[16];                /* "DH0"                               */
    char     volname[16];                /* folders: the volume's name          */
};

/* Pi4000 RTG: the built-in uaegfx.card (tools/bmhd/rtg.c) tells the kernel
   what Picasso96 wants on the screen; the kernel puts it there (aga_hvs.c). */
#define BMHD_RTG_MAGIC 0x52544731u     /* "RTG1": the kernel can show RTG */
#define BMHD_RTG_CARD  0x55474658u     /* "UGFX": uaegfx.card is installed */
struct bmhd_rtg {                                /* 0x140, 64 bytes */
    uint32_t magic, vram, vram_size, disp_w;     /* kernel: card memory (68k = phys), display */
    uint32_t disp_h, frames, card, on;           /* frames: kernel; card, on (SetSwitch): 68k */
    uint32_t addr, bpr, width, height;           /* 68k: first visible pixel, bytes a row, size */
    uint32_t format, display, seq, calls;        /* 68k: RGBFB_*, SetDisplay, ++ per change, hooks */
    uint32_t clut_seq, caps, pad1[2];            /* 68k: ++ when the 256 colours (clut, below) changed;
                                                    caps (kernel, v1.24): bit 0 = hardware sprite */
#define BMHD_RTG_CAP_SPRITE 1u
};

/* uaegfx.card's hardware sprite (v1.21): Picasso96's mouse pointer as its
   own HVS plane over the RTG screen, so moving it redraws nothing in the
   card memory. 68k writes, the kernel reads each frame. x/y: its top left
   in the screen's pixels (MouseX - XOffset), may be negative. img: one byte
   a pixel, 0 = clear, 1-3 = col[1..3]; w x h of BMHD_CUR_MAX square. */
#define BMHD_CUR_MAX 64u
struct bmhd_cursor {
    uint32_t seq, on, w, h;                          /* seq: ++ when image or colours changed */
    int32_t  x, y;
    uint32_t pad[2];
    uint32_t col[4];                                 /* 0x00RRGGBB; [0] unused (clear) */
    uint8_t  img[BMHD_CUR_MAX * BMHD_CUR_MAX];
};

struct bmhd_shared {
    uint32_t magic, version, units, bufbytes;        /* 0x00 */
    uint32_t state, seq, cmd, unit;                  /* 0x10 */
    uint32_t lba, count, result, completed;          /* 0x20: result = sectors done or <0 */
    uint32_t arg, reserved[3];                       /* 0x30 */
    struct bmhd_unit unit_info[BMHD_UNITS];          /* 0x40 .. 0x140 */
    struct bmhd_rtg rtg;                             /* 0x140 .. 0x190 */
    uint8_t  pad[0x200 - 0x190];
    uint8_t  data[BMHD_BUF];                         /* 0x200 */
    uint32_t clut[256];                              /* RTG 8 bit: 0x00RRGGBB (68k SetColorArray) */
    struct bmhd_cursor cursor;                       /* RTG: the hardware mouse sprite (v1.21) */
};

/* core 0, before the 68k starts: the hardfile lines of the machine's .uae
   (hardfile2= / hardfile=), each resolved to a file in amiga/hdf */
void bm_hd_boot(const char *uae_text);
/* Emu68 ROM board mapping: the page for the 68k, at map_base + off.
   Returns the 68k address of the page, 0 when there is none. */
uint32_t bm_hd_map(uint32_t map_base, uint32_t off);
/* core 2, all the time: serve a pending request */
void bm_hd_service(void);

/* RTG: uaegfx.card's wishes, 0 without a page */
volatile struct bmhd_rtg *bm_hd_rtg(void);

/* for the menu: the image of unit u ("" = none) */
const char *bm_hd_unit_file(int u);

#endif
