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
#include "bm_sock.h"

#define BMHD_MAGIC     0x424d4844u     /* "BMHD" */
#define BMHD_VERSION   1u
#define BMHD_UNITS     16u             /* hard disks: DH0-DH15 of F11 Drives */
#define BMHD_UNITS_LOW 4u              /* of them units 0-3 of bmhd.device; the others are units 6-17, */
#define BMHD_UNIT_NOS  18u             /* 4 is the CD drive (DOSDrivers/CD0 names it), 5 the USB stick */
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
       BMHD_FS_INFO = 14,    /* -> data: uint32 blocks in all, free (512 bytes each)        */
       /* v1.42: the CD drive (unit BMHD_CD_UNIT) */
       BMHD_CD_READ = 15,    /* lba = 2048-byte sector, count sectors -> data, result n,
                                -1 no disc, -2 outside the disc, -3 not a data track,
                                -4 card error                                               */
       /* v1.68: audio tracks (bm_cdda.h) */
       BMHD_CD_RAW = 16,     /* as BMHD_CD_READ, 2352-byte sectors of an audio track        */
       BMHD_CD_PLAY = 17,    /* lba = from (ffffffff: where it is), count = sectors         */
       BMHD_CD_PAUSE = 18,   /* lba = 1 pause, 0 go on; -5 nothing is playing               */
       BMHD_CD_STOP = 19,
       BMHD_CD_VOLUME = 20 };/* lba = left channel, volume, right channel, volume (a byte
                                each; SCSI mode page 0E: channel 0 none, 1 left, 2 right)   */
/* v1.98 (issue #65): the keys the Amiga still holds, after a request that failed
   with -103 (no key left): lba = 1 the first part, count = keys (uint32) in data,
   arg = 1 the last part. Then the unit's other keys are free again: result their number */
#define BMHD_FS_KEEP 21u

#define BMHD_UF_FOLDER 1u    /* bmhd_unit.flags: a folder, not an image */

struct bmhd_fsinfo {
    uint32_t key, type;      /* type: 1 directory, 2 file, 3 the root */
    uint32_t size, days, mins, ticks;
    char     name[108];
};

/* v2.07: a plain image's file system from amiga/fs, as an RDB would have it (bm_hdfs.h) */
#define BMHD_FSV_LBA 0xfff00000u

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
#define BMHD_RTG_CAP_NO_BGRA 2u   /* v2.06, F11 -> Display -> RTG 32 bit: leave these modes out */
#define BMHD_RTG_CAP_NO_ARGB 4u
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
    uint32_t pad;
    uint32_t rtg_hz;                                 /* v2.08, SetGC: the picture rate the mode asks for, 0 = not known (bm_rtgrate.h) */
    uint32_t col[4];                                 /* 0x00RRGGBB; [0] unused (clear) */
    uint8_t  img[BMHD_CUR_MAX * BMHD_CUR_MAX];
};

/* v1.42: a CD-ROM drive, unit 4 of bmhd.device (the hard disks: bmhd_unit_no). The disc
   is an image in amiga/iso (.iso, .bin, .cue), changed from the F11 menu at
   any time, as on a real drive. The Amiga talks to it with SCSI commands
   (HD_SCSICMD) or plain reads of 2048-byte sectors; a CD file system
   (OS 3.9's CDFileSystem, AmiCDFS ...) mounts it as CD0. Kernel writes,
   68k reads: present is 0 while the rest changes, then changes is counted
   up and present set. */
#define BMHD_CD_UNIT   4u
/* v1.52: C:CPUSpeed. OpenDevice("bmhd.device", BMHD_CTL_UNIT), then
   io_Command BMHD_CMD_CPUSPEED, io_Length = 0 (ask), n (speed n-1) or
   BMHD_CPU_RESTORE; io_Actual = cpu_cur afterwards. */
#define BMHD_CTL_UNIT      0x100u
#define BMHD_CMD_CPUSPEED  0x5043u      /* "PC" */
#define BMHD_CPU_RESTORE   0xffffu
#define BMHD_CPU_SAVED     0x10000u     /* cpu_cur: a speed is kept for RESTORE */
/* cpu_req high bits select Chip RAM independently of the low CPU word.
   Older kernels reject the entire extended request as an invalid index.
   cpu_cur keeps the original index and CPU restore flag for older tools. */
#define BMHD_SET_REAL      0x10000u
#define BMHD_SET_FAST      0x20000u
#define BMHD_HAS_CHIP      0x20000u
#define BMHD_CHIP_FAST     0x40000u
#define BMHD_CHIP_SAVED    0x80000u
/* v1.54: C:WaitNet - io_Command BMHD_CMD_NETSTATE on BMHD_CTL_UNIT;
   io_Actual = net_state, io_Offset = net_ip afterwards */
#define BMHD_CMD_NETSTATE  0x4e54u      /* "NT" */
#define BMHD_NET_WAIT      0u           /* not connected yet */
#define BMHD_NET_READY     1u           /* connected, with an address */
#define BMHD_NET_OFF       2u           /* the Pi's WLAN is switched off: nothing to wait for */
/* v1.47: shared->reserved[0], the kernel's options for the 68k driver */
#define BMHD_OPT_CD0   1u   /* mount CD0 (ODFileSystem, unit 4) at the start - F11 Drives "CD0 automatic" */
#define BMHD_OPT_NTSC  4u   /* v2.08: the machine is NTSC - uaegfx.card's modes say 60 Hz instead of 50 */
#define BMHD_OPT_UAE   2u   /* add uae.resource (tools/bmhd/ahi.c) - F11 System "Compatibility" on UAE */
#define BMHD_CD_MAXSEC (BMHD_CHUNK / 2048u)   /* sectors in one BMHD_CD_READ */
#define BMHD_CD_TRACKS 99u
#define BMHD_CD_RAWSEC (BMHD_CHUNK / 2352u)   /* ... in one BMHD_CD_RAW */
/* bmhd_cd.play_state: SCSI's audio status */
#define BMHD_PLAY_ON     0x11u
#define BMHD_PLAY_PAUSED 0x12u
#define BMHD_PLAY_DONE   0x13u           /* came to its end */
#define BMHD_PLAY_ERROR  0x14u
#define BMHD_PLAY_NONE   0x15u
struct bmhd_cd {
    uint32_t present;                    /* 1 = a disc is in                         */
    uint32_t blocks;                     /* 2048-byte sectors: the lead-out's address */
    uint32_t changes;                    /* +1 at every insert and eject             */
    uint32_t ntracks;                    /* 1 .. 99                                  */
    uint32_t start[BMHD_CD_TRACKS + 1];  /* track n+1 begins at start[n]; [ntracks] = blocks */
    uint8_t  ctl[BMHD_CD_TRACKS + 1];    /* its control nibble: 4 data, 0 audio      */
    char     name[64];                   /* the file, for the log                   */
    uint32_t play_state, play_lba;       /* v1.68: BMHD_PLAY_*, the sector being played */
    uint32_t play_seq;                   /* +1 with every BMHD_CD_PLAY               */
};

/* v1.43: a network card for the Amiga, as WinUAE's uaenet.device (SANA-II,
   Ethernet). bm_anet.c on the kernel side is a small router: the Amiga's
   own network 10.0.2.0/24 (the Amiga 10.0.2.15 by DHCP, gateway 10.0.2.2,
   DNS 10.0.2.3 - as WinUAE's slirp), to the world through the Pi's WLAN.
   Two rings of whole Ethernet frames: rx kernel -> 68k, tx 68k -> kernel.
   A ring's writer fills slot [head % N], then counts head up; its reader
   takes [tail % N], then counts tail up. */
#define BMHD_NET_MAGIC 0x4E455431u     /* "NET1" */
#define BMHD_NET_RX    32u
#define BMHD_NET_TX    16u
#define BMHD_NET_FRAME 1536u
struct bmhd_netslot { uint32_t len; uint8_t d[BMHD_NET_FRAME]; };
struct bmhd_net {
    uint32_t magic, link;                /* link: 1 = the WLAN has an address */
    uint32_t rx_head, rx_tail, tx_head, tx_tail;
    uint32_t rx_drop, tx_drop;
    uint8_t  mac[8];                     /* the Amiga's Ethernet address */
    uint32_t rx_irq;                     /* v1.62: 1 = the driver has taken all frames and wants an
                                            interrupt for the next one; the kernel sets it to 0 */
    uint32_t pad;
    struct bmhd_netslot rx[BMHD_NET_RX], tx[BMHD_NET_TX];
};

/* v1.57: the USB stick as the drive USB0: (unit BMHD_USB_UNIT). The folder
   commands (BMHD_FS_*) on it carry the mount they are meant for: unit =
   BMHD_USB_UNIT | mgen << 8. A request for an older mount - the stick was
   ejected, pulled or changed since - is answered with -226 (ERROR_NO_DISK). */
#define BMHD_USB_UNIT  5u
struct bmhd_usb {
    uint32_t present;       /* this Pi has the drive (Pi 4, 400, 500) */
    uint32_t mounted;       /* a stick's file system is mounted */
    uint32_t mgen;          /* counts every mount and eject */
    struct bmhd_unit ui;    /* volname = the stick's label, readonly */
};
_Static_assert(sizeof(struct bmhd_usb) == 76, "bmhd_usb");

struct bmhd_shared {
    uint32_t magic, version, units, bufbytes;        /* 0x00 */
    uint32_t state, seq, cmd, unit;                  /* 0x10 */
    uint32_t lba, count, result, completed;          /* 0x20: result = sectors done or <0 */
    uint32_t arg, reserved[3];                       /* 0x30 */
    struct bmhd_unit unit_info[BMHD_UNITS_LOW];      /* 0x40 .. 0x140: the first four hard disks */
    struct bmhd_rtg rtg;                             /* 0x140 .. 0x190 */
    uint32_t cpu_req;       /* v1.52, C:CPUSpeed: 0 none, n = speed n-1, BMHD_CPU_RESTORE; the kernel sets it to 0 */
    uint32_t cpu_cur;       /* the speed in use (index of F11 System -> CPU speed), | BMHD_CPU_SAVED */
    uint32_t net_req;       /* v1.54, C:WaitNet: 1 = asking; the kernel answers and sets it to 0 */
    uint32_t net_state;     /* BMHD_NET_*: the Pi's WLAN */
    uint32_t net_ip;        /* the Pi's own address in the network, when ready */
    struct bmhd_usb usb;    /* v1.57: the USB stick drive USB0: (0x1a4 .. 0x1f0) */
    uint32_t native;        /* BM_NAT_ABI (bm_native.h) */
    uint32_t card_lo;       /* v1.99: the 68k code of uaegfx.card (rtg.c), start and end: the CPU */
    uint32_t card_hi;       /* speed brake leaves it out, a graphics card draws at its own speed  */
    uint32_t usbpass;       /* where the Amiga finds struct usbp_shared (bm_usbpass.h), 0: no USB sockets for it */
    uint8_t  data[BMHD_BUF];                         /* 0x200 */
    uint32_t clut[256];                              /* RTG 8 bit: 0x00RRGGBB (68k SetColorArray) */
    struct bmhd_cursor cursor;                       /* RTG: the hardware mouse sprite (v1.21) */
    struct bmhd_cd cd;                               /* v1.42: the CD drive */
    struct bmhd_net net;                             /* v1.43: uaenet.device */
    struct bmhd_unit unit_more[BMHD_UNITS - BMHD_UNITS_LOW];   /* the other hard disks */
    struct bmhd_sock sock;                           /* bsdsocket.library (bm_sock.h) */
};
_Static_assert(__builtin_offsetof(struct bmhd_shared, card_lo) == 0x1f4 && __builtin_offsetof(struct bmhd_shared, data) == 0x200, "bmhd_shared");

/* The n-th hard disk (0-15) and its unit number of bmhd.device, both ways;
   a number that is no hard disk's gives BMHD_UNITS. */
static inline uint32_t bmhd_unit_no(uint32_t n) { return n < BMHD_UNITS_LOW ? n : n + 2u; }
static inline uint32_t bmhd_unit_index(uint32_t no)
{
    return no < BMHD_UNITS_LOW ? no : no >= 6u && no < BMHD_UNIT_NOS ? no - 2u : BMHD_UNITS;
}
/* its entry in the page, n < BMHD_UNITS */
static inline volatile struct bmhd_unit *bmhd_unit_at(volatile struct bmhd_shared *s, uint32_t n)
{
    return n < BMHD_UNITS_LOW ? &s->unit_info[n] : &s->unit_more[n - BMHD_UNITS_LOW];
}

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
uint32_t bm_hd_rtg_hz(void);                         /* the picture rate the Picasso96 mode asks for */

/* v1.42, the CD drive (bm_cd.c). Boot: the .uae's cdimage0 line. */
void bm_cd_boot(const char *uae_text);
/* bm_hd_map: where the 68k sees it */
void bm_cd_attach(volatile struct bmhd_cd *c);
/* core 2: a disc change asked for by the menu, between two requests */
void bm_cd_poll(void);
/* core 2: one BMHD_CD_READ */
int32_t bm_cd_read(uint32_t lba, uint32_t n, volatile uint8_t *out);
/* v1.68, core 2: BMHD_CD_RAW; the player's commands; reading ahead, every round */
int32_t bm_cd_raw(uint32_t lba, uint32_t n, volatile uint8_t *out);
int32_t bm_cd_play(uint32_t cmd, uint32_t lba, uint32_t n);
void bm_cdda_service(void);
/* core 3: the music for the sound output (bm_cdda.h) */
int  bm_cdda_begin(uint32_t rate, int32_t master, int32_t *gain);
void bm_cdda_next(int32_t *l, int32_t *r);
void bm_cdda_volume(int pct);                       /* F11 -> Sound -> CD music */
/* menu (any core): put the image path in ("" = take the disc out); done on
   core 2 at its next round */
void bm_cd_insert(const char *path);
/* what is in now: "amiga/iso/x.iso" or "" (the .bin of a .cue: second) */
const char *bm_cd_path(int which);
/* 1 = this file is (part of) the disc in the drive */
int bm_cd_in_use(const char *path);

/* v1.43, the Amiga's network (bm_anet.c) */
void bm_anet_attach(volatile struct bmhd_net *n);   /* bm_hd_map */
void bm_anet_poll(void);                            /* core 2, every round: frames from the Amiga */
int  bm_anet_ready(void);                           /* v1.84, C:WaitNet: the Amiga has its own address too */
int  bm_anet_from_wlan(const uint8_t *eth, uint32_t n);   /* core 2: 1 = it was the Amiga's */

/* for the menu: the image of unit u ("" = none) */
const char *bm_hd_unit_file(int u);

#endif
