/* bm_cfg.h — BM-Amiga: Amiga models as .uae files, like BMCA.
 *
 *   amiga/config/A4000.uae the machine (UAE format; the CPU is always Emu68's
 *                          68040 JIT, so it is an A4000)
 *   amiga/bm-amiga.ini     lang=de|en, pause=on|off
 *   amiga/rom/           kick13.rom, kick20.rom, kick31.rom ..., aros.rom
 *   amiga/adf/           floppy images, loaded into RAM at boot
 *
 * The SD card belongs to the kernel alone - the Amiga has no SD driver
 * (no dtoverlay=sdhc) and only gets what the kernel hands it: floppies,
 * later hard disk images and folders.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef BM_CFG_H
#define BM_CFG_H

#include <stdint.h>

/* ---- boot (core 0, from start.c) ------------------------------------- */

/* Reads ini, the active .uae, all models, the ROM list and loads the ROM.
 * Fills the bm_boot_* values below.  Safe without an SD card. */
void bm_cfg_boot(void);
/* After the chipset is up: ECS switch, ADFs into the swap slots, DF0/DF1. */
void bm_cfg_boot_late(void);

extern uint32_t    bm_boot_chip_bytes;   /* 512K, 1M or 2M              */
extern int         bm_boot_ntsc;
extern int         bm_boot_ecs;
extern uint32_t    bm_boot_z2_mb;        /* 8 = only the Zorro II card, 0 = the most there is */
extern uint32_t    bm_boot_fakeid;       /* F11 > System > Compatibility: 0 off, 1 UAE */
extern uint32_t    bm_boot_z3_mb;        /* 0 = no Z3 Fast RAM board    */
extern const void *bm_boot_rom;          /* NULL = use the built-in ROM */
extern uint32_t    bm_boot_rom_size;

/* ---- display values stored in the .uae as bm_* ------------------------ */

enum { BMD_SCAN, BMD_SHAPE, BMD_MASK, BMD_LOOK, BMD_SIZE, BMD_SCALE, BMD_BRIGHT,
       BMD_GAMMA, BMD_FLICKER, BMD_VOLUME, BMD_SOFT_H, BMD_SOFT_V, BMD_MONITOR, BMD_N };
/* Values from the boot .uae; valid[i] = 0 when the key is absent. */
void bm_cfg_display_get(int v[BMD_N], int valid[BMD_N]);

/* ---- F11 menu (core 3) ------------------------------------------------ */

int         bm_osd_model_count(void);
const char *bm_osd_model_name(int i);     /* "A1200" (file name w/o .uae) */
int         bm_osd_model(void);           /* selected model                */
void        bm_osd_model_set(int i);      /* loads that model's values     */
int         bm_osd_model_changed(void);   /* selected != running model     */
int         bm_osd_needs_restart(void);   /* model or system values changed */

void bm_osd_kick_text(char *buf, int n);  /* "AUTO (KICK31.ROM)" ...       */
void bm_osd_kick_step(int dir);
int  bm_osd_ecs(void);       void bm_osd_ecs_set(int on);
int  bm_osd_ntsc(void);      void bm_osd_ntsc_set(int on);
int  bm_osd_chip_kb(void);   void bm_osd_chip_step(int dir);
int  bm_osd_z2_mb(void);     void bm_osd_z2_step(int dir);
int  bm_osd_fakeid(void);    void bm_osd_fakeid_step(int dir);
int  bm_osd_fakeid_changed(void);
int  bm_osd_z3_mb(void);     void bm_osd_z3_step(int dir);
int  bm_osd_lang_en(void);   void bm_osd_lang_step(int dir);   const char *bm_osd_lang_name(void);
const char *bm_lang_tr(const char *s);   /* the menu's text in the language from a file (bm_lang.h) */
int  bm_osd_sd_ok(void);                   /* settings can be saved        */
int  bm_osd_sd_err(void);                  /* why not (diagnosis)          */
int  bm_osd_pause(void);   void bm_osd_pause_set(int on);   /* Amiga pauses in menus */
int  bm_osd_audio_jack(void); void bm_osd_audio_jack_set(int on); /* jack (1) or HDMI (0) */
int  bm_osd_hdmi_native(void); void bm_osd_hdmi_native_set(int on); int bm_osd_hdmi_changed(void);   /* monitor's own mode */
int  bm_osd_hdfnew_mb(void); void bm_osd_hdfnew_step(int dir); void bm_osd_hdfnew_start(void);
int  bm_osd_hdfnew_state(uint32_t *done_mb, const char **name);
/* v1.70: F11 -> Controller setup (bm_padmap.h) */
#define BM_PADSET_N 17
enum { BM_PADKIND_NUMBERS, BM_PADKIND_X360, BM_PADKIND_NAMED };      /* what is known about a controller's buttons */
uint32_t bm_pad_setup(uint32_t key, int kind, int first, uint32_t raw, uint16_t *joy);
void bm_padset_get(uint8_t *src);
void bm_padset_put(uint32_t key, const uint8_t *src);
int  bm_padset_has(void);
int  bm_padset_named(void);
extern volatile uint32_t bm_ps_key, bm_ps_bits;
extern volatile int bm_ps_kind;
int  bm_osd_pseudo(void);  void bm_osd_pseudo_step(int dir);        /* v1.68: 0 off - 100 % */
int  bm_osd_pseudo_ms(void);  void bm_osd_pseudo_ms_step(int dir);  /* its delay */
int  bm_osd_cdmusic(void); void bm_osd_cdmusic_step(int dir);       /* CD0's audio tracks */
int  bm_osd_floppyvol(void); void bm_osd_floppyvol_step(int dir);   /* the floppy drives' sound */
int  bm_osd_afilter(void); void bm_osd_afilter_set(int m);   /* audio filter */
int  bm_osd_stereo(void); void bm_osd_stereo_set(int i); int bm_osd_mouse_pct(void); void bm_osd_mouse_step(int dir);
int  bm_osd_turbo(void); void bm_osd_turbo_set(int on);   /* floppy turbo */
int  bm_osd_clock_pct(void); int bm_osd_clock_mhz(void); void bm_osd_clock_set(int pct);   /* Pi clock % */
const char *bm_osd_cpuspeed_name(int en); void bm_osd_cpuspeed_step(int dir);   /* v1.37: CPU speed */
int  bm_osd_kbjoy(void);   void bm_osd_kbjoy_set(int l);     /* 0 off, 1 arrows+LCtrl, 2 keypad, 3 WASD, 4 arrows+Ctrl+Alt */

/* ---- F12 floppy browser (core 3, 68k paused) -------------------------- */
int         bm_flp_list(void);              /* (re)read the current folder; <0 error */
int         bm_flp_count(void);
const char *bm_flp_name(int i);             /* file name or folder name      */
int         bm_flp_is_dir(int i);
int         bm_flp_is_usb(int i);           /* v2.05: the entry that opens the USB stick (is_dir too) */
int         bm_flp_in_zip(void);
int         bm_flp_reopen_zip(int drive); /* member index, -1 for normal browsing */
int         bm_flp_on_usb(void);            /* the list shows a folder of the stick */
int         bm_flp_is_vol(int i);           /* DH tabs: a folder of amiga/hdd */
const char *bm_flp_dir(void);               /* "ADF/GAMES"                   */
int         bm_flp_at_root(void);
int         bm_flp_open(int i);             /* into folder i                 */
int         bm_flp_up(void);                /* one folder up                 */
int         bm_flp_insert(int i, int drive);/* 1 inserted, 2 ZIP list, <0 error */
void        bm_flp_eject(int drive);
const char *bm_flp_drive_name(int drive);   /* "" = empty                    */
void        bm_flp_root(int hdf);           /* browse amiga/adf (0) or amiga/hdf (1) */
const char *bm_hdf_drive_name(int unit);    /* DH0/DH1 image from the .uae, "" = none */
/* ---- F11 drives: DH0-DH15 and the number of floppy drives -------------- */
#define BM_HD_N 16                          /* as BMHD_UNITS (bm_hd.h) */
int  bm_osd_hd_rows(int again);             /* DH rows to show: DH0-DH3, and one free one behind the last in use; again: the menu opens */
int  bm_osd_hd_scan(void);                  /* (re)read amiga/hdf + amiga/hdd */
int  bm_osd_hd_choices(void);               /* off + images + folders        */
void bm_osd_hd_choice_text(int i, char *buf, int n);
int  bm_osd_hd_get(int unit);               /* choice index, -1 = other      */
void bm_osd_hd_text(int unit, char *buf, int n);
int  bm_osd_hd_set(int unit, int i);        /* edits the .uae (Save restarts) */
/* v1.42: CD0 - 0 empty, then the images of amiga/iso; set = in at once */
int  bm_osd_cd_scan(void);
int  bm_osd_cd_choices(void);
void bm_osd_cd_choice_text(int i, char *buf, int n);
int  bm_osd_cd_get(void);
void bm_osd_cd_text(char *buf, int n);
int  bm_osd_cd_set(int i);
void bm_osd_hd_step(int unit, int dir);
int  bm_osd_hd_changed(void);
int  bm_osd_nfloppy(void); void bm_osd_nfloppy_step(int dir); int bm_osd_nfloppy_boot(void);

void bm_osd_defaults(void);                /* built-in values of the model */
/* Writes ini + .uae (system, display, floppies). Restarts the Pi when the
 * system values changed (bm_osd_needs_restart), else returns 0; <0 error. */
int  bm_osd_save_restart(const int disp[BMD_N]);
/* v2.04: whole configurations under names (bm_conf.h) */
void bm_cf_scan(const int disp[BMD_N]);
int  bm_cf_count(void), bm_cf_running(void), bm_cf_changed(void), bm_cf_find(const char *name);
const char *bm_cf_name(int i);                   /* Latin-1 */
int  bm_cf_save(const char *name, const int disp[BMD_N]), bm_cf_delete(int i);
const char *bm_cf_check(int i);                  /* a file it needs that is not on the card, or "" */
const char *bm_cf_missing(void);                 /* what that found */
void bm_cf_start(int i);                         /* change over, restarts the Pi */
int  bm_cf_going(void), bm_cf_error(void);
void bm_osd_restart(void) __attribute__((noreturn));

#endif
