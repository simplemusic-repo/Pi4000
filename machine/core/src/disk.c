/* AGA-STORM — virtualni disketni pogoni (ADF slike) na emuliranoj Pauli.
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Model: do AGA_MAX_DRIVES pogona koji drže ADF slike u memoriji. Trenutačna
 * staza drži se MFM-kodirana (standardni AmigaDOS raspored: 11/22 sektora od
 * 544 MFM riječi, zatim gap od 0xAAAA riječi; 6334 riječi po DD okretaju).
 * Pogon se okreće kad god mu je motor uključen: DSK_WORDS_PER_LINE riječi
 * prođe glavom po scanlineu (2 us po MFM bitu = 32 us po riječi, okretaj
 * svakih 200 ms). Paulin disk DMA (DSKPT/DSKLEN/DSKSYNC, WORDSYNC u ADKCON)
 * čita te riječi u chip RAM ili piše riječi chip RAM-a na stazu; zapisana
 * staza dekodira se natrag u sliku kad prijenos završi. Upravljačke linije
 * pogona posao su pravih CIA na stroju; glue ovdje preslikava CIA-B PRB
 * upise (aga_disk_cia_prb) i zamjenjuje statusne bitove CIA-A PRA
 * (aga_disk_cia_pra) dok je virtualni pogon odabran.
 *
 * The DD track length and gap (6334 words, 175 longs of gap) and the
 * 83-cylinder limit are WinUAE disk.cpp's values, and the DSKBYTR bits are
 * put together as there; the rest is mine, bugs and all.
 *   WinUAE disk.cpp: Copyright 1995 Hannu Rummukainen,
 *     Copyright 1995-2001 Bernd Schmidt, Copyright 2000-2021 Toni Wilen
 * Promijenjeno u odnosu na UAE/WinUAE kod za AGA-STORM 2026.
 * UAE i WinUAE su GPL, kao i ova datoteka.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "internal.h"
#include "aga/ipf.h"

#define DSK_DD_SIZE      901120u
#define DSK_HD_SIZE      1802240u
#define DSK_SECTOR_WORDS 544
#define DSK_TRACK_WORDS_DD 6334
#define DSK_TRACK_WORDS_HD 12668
#define DSK_GAP_LONGS_DD   175
#define DSK_GAP_LONGS_HD   350
#define DSK_MAX_CYL      83

/* BM-Amiga: how many drives are connected (nr_floppies of the .uae) */
int aga_disk_ndrives = 4;
/* Pi4000: floppy turbo. While disk DMA runs, the selected drive turns this
   many times faster - a track that takes 200 ms comes in in about 3 ms, and
   the sync search before it shrinks the same way. Without DMA (a loader
   reading DSKBYTR itself, index timing between transfers) the disk turns at
   its real speed, so such loaders see nothing unusual. 1 = off. */
int aga_disk_turbo = 64;

static disk_drive_t *cur_drive(aga_t *a)
{
    disk_t *d = a->dsk;
    if (!d || d->selected < 0) return NULL;
    return &d->drv[d->selected];
}

/* ---- MFM ------------------------------------------------------------------ */
static inline uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static inline void put_be32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

/* neparni/parni split: bitovi podataka padaju na parne bit-pozicije izlaznih longova */
static void split_block(uint32_t *out, const uint8_t *in, int nlongs)
{
    for (int i = 0; i < nlongs; i++) {
        uint32_t v = be32(in + 4 * i);
        out[i] = (v >> 1) & 0x55555555;          /* neparni bitovi */
        out[nlongs + i] = v & 0x55555555;        /* parni bitovi */
    }
}

static uint32_t join_block(const uint32_t *odd, const uint32_t *even)
{
    return ((*odd & 0x55555555) << 1) | (*even & 0x55555555);
}

/* umetni clock bitove u niz longova kojima bitovi podataka sjede na parnim pozicijama */
static void fill_clocks(uint32_t *l, int n, int prev_bit0)
{
    for (int i = 0; i < n; i++) {
        uint32_t d = l[i] & 0x55555555;
        uint32_t clock = ~((d << 1) | (d >> 1)) & 0xAAAAAAAA;
        if (prev_bit0) clock &= ~0x80000000u;
        l[i] = d | clock;
        prev_bit0 = d & 1;
    }
}

static void encode_track(disk_drive_t *dr)
{
    int nsec = dr->sectors;
    int track = dr->cyl * 2 + dr->side;
    uint32_t *L = (uint32_t *)dr->mfm;              /* radi u longovima, zatim zamijeni u riječi */
    int nl = 0;
    uint8_t zero_label[16] = {0};
    for (int s = 0; s < nsec; s++) {
        uint32_t *sec = L + nl;
        sec[0] = 0;                                  /* gap prije synca: podaci 0 -> 0xAAAAAAAA */
        sec[1] = 0x44014401;                         /* sync, zakrpan nakon prolaza clockova */
        uint8_t info[4] = { 0xFF, (uint8_t)track, (uint8_t)s, (uint8_t)(nsec - s) };
        split_block(sec + 2, info, 1);               /* 2 longa */
        split_block(sec + 4, zero_label, 4);         /* 8 longova */
        uint32_t hchk = 0;
        for (int i = 2; i < 12; i++) hchk ^= sec[i];
        hchk &= 0x55555555;
        uint8_t hb[4]; put_be32(hb, hchk);
        split_block(sec + 12, hb, 1);                /* 2 longa */
        const uint8_t *data = dr->image + ((uint32_t)track * nsec + s) * 512;
        split_block(sec + 16, data, 128);            /* 256 longova */
        uint32_t dchk = 0;
        for (int i = 16; i < 272; i++) dchk ^= sec[i];
        dchk &= 0x55555555;
        uint8_t db[4]; put_be32(db, dchk);
        split_block(sec + 14, db, 1);                /* 2 longa */
        nl += 272;
    }
    int gap = (nsec == 11) ? DSK_GAP_LONGS_DD : DSK_GAP_LONGS_HD;
    for (int i = 0; i < gap; i++) L[nl + i] = 0;
    nl += gap;
    fill_clocks(L, nl, 0);
    for (int s = 0; s < nsec; s++) L[s * 272 + 1] = 0x44894489;
    /* longovi -> big-endian tok riječi */
    for (int i = 0; i < nl; i++) {
        uint32_t v = L[i];
        dr->mfm[2 * i] = (uint16_t)(v >> 16);
        dr->mfm[2 * i + 1] = (uint16_t)v;
    }
    dr->mfm_words = nl * 2;
    dr->mfm_track = track;
    dr->mfm_valid = 1;
}

/* dekodiraj (možda prepisani) međuspremnik staze natrag u sliku */
static void decode_track(disk_drive_t *dr)
{
    int n = dr->mfm_words, nsec = dr->sectors, found = 0;
    for (int p = 0; p < n; p++) {
        /* zaglavlje slijedi nakon posljednje sync riječi niza (sync niz obično
           ima dvije riječi, ali staza zapisana nakon WORDSYNC čitanja može
           imati jednu - naravno da može) */
        if (dr->mfm[p] != 0x4489 || dr->mfm[(p + 1) % n] == 0x4489) continue;
        uint32_t w[272];
        for (int i = 0; i < 270; i++)
            w[i] = ((uint32_t)dr->mfm[(p + 1 + 2 * i) % n] << 16) | dr->mfm[(p + 2 + 2 * i) % n];
        uint32_t info = join_block(&w[0], &w[1]);
        int track = (info >> 16) & 0xFF, sector = (info >> 8) & 0xFF;
        if (((info >> 24) & 0xFF) != 0xFF || sector >= nsec || track != dr->mfm_track) continue;
        uint32_t hchk = 0;
        for (int i = 0; i < 10; i++) hchk ^= w[i];
        if ((hchk & 0x55555555) != join_block(&w[10], &w[11])) continue;
        uint32_t dchk = 0;
        for (int i = 14; i < 270; i++) dchk ^= w[i];
        if ((dchk & 0x55555555) != join_block(&w[12], &w[13])) continue;
        uint8_t *dst = dr->image + ((uint32_t)track * nsec + sector) * 512;
        for (int i = 0; i < 128; i++) put_be32(dst + 4 * i, join_block(&w[14 + i], &w[14 + 128 + i]));
        found++;
        p += 540;
    }
    if (found) {
        dr->dirty = 1;
        if (dr->mfm_track >= 0 && dr->mfm_track < 176) dr->tdirty[dr->mfm_track >> 3] |= (uint8_t)(1u << (dr->mfm_track & 7));
    }
}

/* ---- API pogona (glue) ----------------------------------------------------- */
int aga_disk_insert(aga_t *a, int drive, const uint8_t *adf, uint32_t size, int wprot)
{
    disk_t *d = a->dsk;
    if (!d || drive < 0 || drive >= AGA_MAX_DRIVES) return -1;
    if (size != DSK_DD_SIZE && size != DSK_HD_SIZE) return -2;
    disk_drive_t *dr = &d->drv[drive];
    if (dr->live) return -5;
    aga_disk_eject(a, drive);
    dr->image = calloc(1, size);
    dr->mfm = calloc(DSK_TRACK_WORDS_HD, sizeof(uint16_t));
    if (!dr->image || !dr->mfm) { aga_disk_eject(a, drive); return -3; }
    memcpy(dr->image, adf, size);
    dr->size = size;
    dr->sectors = (size == DSK_HD_SIZE) ? 22 : 11;
    dr->wprot = wprot ? 1 : 0;
    dr->inserted = 1;
    dr->changed = 1;                 /* CHNG ostaje aktivan dok step impuls ne vidi disk */
    dr->mfm_valid = 0;
    dr->dirty = 0;
    memset(dr->tdirty, 0, sizeof dr->tdirty);
    aga_logf(a, "disk: DF%d: %u KB image inserted%s", drive, size >> 10, wprot ? " (write protected)" : "");
    return 0;
}

void aga_disk_eject(aga_t *a, int drive)
{
    disk_t *d = a->dsk;
    if (!d || drive < 0 || drive >= AGA_MAX_DRIVES) return;
    disk_drive_t *dr = &d->drv[drive];
    if (dr->live) return;            /* a real one: by hand */
    if (dr->image) free(dr->image);
    if (dr->mfm) free(dr->mfm);
    if (dr->pending_image) free(dr->pending_image);
    if (dr->pending_mfm) free(dr->pending_mfm);
    dr->pending_image = NULL; dr->pending_mfm = NULL;
    dr->pending_size = 0; dr->pending_wprot = 0; dr->swap_lines = 0;
    dr->image = NULL; dr->mfm = NULL;
    dr->inserted = 0; dr->mfm_valid = 0; dr->size = 0;
    dr->changed = 1;
}

/* ---- Pi4000: a real drive ----------------------------------------------- */
int aga_disk_live(aga_t *a, int drive, uint8_t *store)
{
    disk_t *d = a->dsk;
    if (!d || drive < 0 || drive >= AGA_MAX_DRIVES || !store) return -1;
    aga_disk_eject(a, drive);
    disk_drive_t *dr = &d->drv[drive];
    if (!dr->live_w) dr->live_w = calloc(AGA_LIVE_WMAX, sizeof(uint16_t));
    if (!dr->live_w) return -3;
    dr->live_store = store;
    dr->live = 1;
    dr->sectors = 11;
    dr->wprot = 1;
    dr->live_wstate = 0;
    return 0;
}
/* a track handed to the adapter is let go of: the Amiga's DSKBLK comes now */
static void live_wend(aga_t *a, disk_drive_t *dr)
{
    if (dr->live_wstate == 2) aga_intreq_set(a, INTF_DSKBLK);
    dr->live_wstate = 0;
}
void aga_disk_live_media(aga_t *a, int drive, int in)
{
    disk_drive_t *dr = &a->dsk->drv[drive];
    if (!dr->live) return;
    for (int i = 0; i < AGA_LIVE_TRACKS; i++) { dr->live_bits[i] = 0; dr->live_bad[i] = 0; }
    /* a track handed to the adapter stays with it: it goes to the disk that is
       in when it can, as the Amiga's DMA writes to whatever disk is in. An
       adapter without pin 34 (Greaseweazle F1) sees a swap only seconds late,
       and the Amiga may have written to the new disk by then. If none comes,
       the adapter lets it go (aga_disk_live_wdone, not written). */
    if (dr->live_wstate == 1) dr->live_wstate = 0;
    dr->wprot = 1;                   /* until the adapter has seen the tab of this one */
    dr->inserted = in;
    dr->changed = 1;
    dr->bitpos = 0; dr->bitcnt = 0; dr->pos = 0;
}
void aga_disk_live_nochange(aga_t *a, int drive, int on)
{
    disk_drive_t *dr = &a->dsk->drv[drive];
    dr->live_nochg = on ? 1 : 0;
    dr->live_moff = a->dsk->lines;
}
int aga_disk_wprot(const aga_t *a, int drive)
{
    return a && a->dsk && drive >= 0 && drive < AGA_MAX_DRIVES ? a->dsk->drv[drive].wprot : 1;
}
void aga_disk_live_writable(aga_t *a, int drive, int on)
{
    disk_drive_t *dr = &a->dsk->drv[drive];
    dr->live_wr = on ? 1 : 0;
    if (!on) dr->wprot = 1;
}
void aga_disk_live_wprot(aga_t *a, int drive, int wp)
{
    disk_drive_t *dr = &a->dsk->drv[drive];
    if (dr->live) dr->wprot = (wp || !dr->live_wr || !dr->inserted) ? 1 : 0;
}
int aga_disk_live_wwant(aga_t *a, int drive, const uint16_t **words, unsigned *n, unsigned *gen)
{
    disk_drive_t *dr = &a->dsk->drv[drive];
    if (!dr->live || dr->live_wstate != 2) return -1;
    *words = dr->live_w; *n = (unsigned)dr->live_wn; *gen = dr->live_wgen;
    return dr->live_wtrack;
}
void aga_disk_live_wdone(aga_t *a, int drive, unsigned gen, int ok)
{
    disk_drive_t *dr = &a->dsk->drv[drive];
    if (!dr->live || dr->live_wstate != 2 || gen != dr->live_wgen) return;
    int t = dr->live_wtrack;
    if (t >= 0 && t < AGA_LIVE_TRACKS) { dr->live_bad[t] = 0; __atomic_store_n(&dr->live_bits[t], 0u, __ATOMIC_RELEASE); }   /* read again from the disk */
    if (!ok) aga_logf(a, "disk: DF%d: track %d could not be written", drive, t);
    live_wend(a, dr);
}
/* the adapter is unplugged: nobody will write that track any more, the Amiga must not wait for it */
void aga_disk_live_gone(aga_t *a, int drive)
{
    disk_drive_t *dr = &a->dsk->drv[drive];
    if (!dr->live) return;
    if (dr->live_wstate == 2) aga_disk_live_wdone(a, drive, dr->live_wgen, 0);
    aga_disk_live_media(a, drive, 0);
}
static int live_track(const disk_drive_t *dr) { int t = dr->cyl * 2 + dr->side; return t < AGA_LIVE_TRACKS ? t : AGA_LIVE_TRACKS - 1; }
int aga_disk_live_want(aga_t *a, int drive, int *motor)
{
    disk_drive_t *dr = &a->dsk->drv[drive];
    *motor = dr->live && dr->inserted && dr->motor;
    return *motor && !dr->live_bits[live_track(dr)] ? live_track(dr) : -1;
}
uint8_t *aga_disk_live_room(aga_t *a, int drive, int track)
{
    disk_drive_t *dr = &a->dsk->drv[drive];
    return dr->live && dr->inserted && track >= 0 && track < AGA_LIVE_TRACKS && !dr->live_bits[track] ?
           dr->live_store + (uint32_t)track * AGA_LIVE_STRIDE : NULL;
}
void aga_disk_live_track(aga_t *a, int drive, int track, uint32_t nbits, int good)
{
    disk_drive_t *dr = &a->dsk->drv[drive];
    if (!aga_disk_live_room(a, drive, track) || nbits < 1000 || nbits > AGA_LIVE_STRIDE * 8u) return;
    dr->live_bad[track] = !good;
    __atomic_store_n(&dr->live_bits[track], nbits, __ATOMIC_RELEASE);
}
static void dma_finished(aga_t *a, disk_drive_t *dr);
/* one word the Amiga writes: kept for the adapter, unless the disk is protected */
static void live_wword(aga_t *a, disk_drive_t *dr)
{
    disk_t *d = a->dsk;
    if (!dr->wprot && dr->live_w) {
        if (dr->live_wstate == 0) { dr->live_wstate = 1; dr->live_wn = 0; dr->live_wtrack = live_track(dr); }
        if (dr->live_wstate == 1 && dr->live_wn < AGA_LIVE_WMAX) dr->live_w[dr->live_wn++] = chip_rd16(a, d->dskpt);
    }
    d->dskpt += 2;
    if (--d->dma_left <= 0) dma_finished(a, dr);
}
/* bits pass the head, as in Paula: every 16 make a word, and with WORDSYNC on
   a word starts anew behind each sync, wherever in the turn it comes */
static void head_bits(aga_t *a, disk_drive_t *dr, int words)
{
    disk_t *d = a->dsk;
    int t = live_track(dr);
    const aga_ipf_t *ipf = dr->live ? NULL : (const aga_ipf_t *)dr->image;
    uint32_t len = ipf ? ipf->bits[t] : __atomic_load_n(&dr->live_bits[t], __ATOMIC_ACQUIRE);
    int sel = d->selected == (int)(dr - d->drv);
    if (!len) {                                              /* still on its way: the disk turns, nothing is read */
        for (int k = 0; k < words && d->dma_active && d->dma_write && aga_dma_enabled(a, DMAF_DSKEN); k++)
            live_wword(a, dr);                               /* but it can be written to: a format needs no reading */
        dr->pos += DSK_WORDS_PER_LINE;
        if (dr->pos >= DSK_TRACK_WORDS_DD) { dr->pos = 0; if (sel && a->hooks.disk_index) a->hooks.disk_index(a->hooks.user, (int)(dr - d->drv)); }
        return;
    }
    const uint8_t *b = ipf ? ipf->bytes[t] : dr->live_store + (uint32_t)t * AGA_LIVE_STRIDE;
    if (dr->bitpos >= len) dr->bitpos = 0;
    for (int n = words * 16; n > 0; n--) {
        int dma_ok = d->dma_active && aga_dma_enabled(a, DMAF_DSKEN);
        if (dma_ok && d->dma_write) {                        /* to the adapter; write protected: nowhere */
            if (!(n & 15)) live_wword(a, dr);
        } else {
            dr->shift = (uint16_t)(dr->shift << 1 | (b[dr->bitpos >> 3] >> (7u - (dr->bitpos & 7u)) & 1));
            dr->bitcnt++;
            if (!(dr->bitcnt & 7)) d->dskbytr = 0x8000 | (dr->shift & 0xFF);
            int hit = dr->shift == d->dsksync, first = hit && !d->synced;
            d->wordequal = hit;
            if (dr->bitcnt >= 16) {
                d->dskdat = dr->shift;
                if (dma_ok && d->synced) {
                    chip_wr16(a, d->dskpt, dr->shift);
                    d->dskpt += 2;
                    if (--d->dma_left <= 0) dma_finished(a, dr);
                }
                dr->bitcnt = 0;
            }
            if (hit) {
                aga_intreq_set(a, INTF_DSKSYN);
                if (a->adkcon & 0x0400) dr->bitcnt = 0;
                if (dma_ok && first) d->synced = 1;          /* the sync itself is not stored */
            }
        }
        if (++dr->bitpos >= len) {
            dr->bitpos = 0;
            if (sel && a->hooks.disk_index) a->hooks.disk_index(a->hooks.user, (int)(dr - d->drv));
        }
        /* Don't run past the end of a short IPF read at turbo speed. */
        if (ipf && words > DSK_WORDS_PER_LINE && !d->dma_active) break;
    }
}

static void stage_image(aga_t *a, int drive, uint8_t *copy, uint16_t *track,
                        uint32_t size, int wprot)
{
    disk_t *d = a->dsk;
    disk_drive_t *dr = &d->drv[drive];
    aga_disk_eject(a,drive);
    dr->pending_image=copy;
    dr->pending_mfm=track;
    dr->pending_size=size;
    dr->pending_wprot=!!wprot;
    /* Both PAL and NTSC deliver approximately 15.6k lines/second. */
    dr->swap_lines=8600u; /* ~0.55 sec */
    d->dma_active=0; d->dsklen_armed=0;
    dr->changed=1;
    if(a->hooks.disk_index)a->hooks.disk_index(a->hooks.user,drive);
    aga_logf(a,"disk: DF%d: removed, staging %u KB replacement",drive,size>>10);
}

int aga_disk_mount_ipf(aga_t *a, int drive, aga_ipf_t *disk)
{
    if (!a || !a->dsk || !disk || drive < 0 || drive >= AGA_MAX_DRIVES) return -1;
    disk_drive_t *dr = &a->dsk->drv[drive];
    if (dr->live) return -5;
    if (dr->inserted && dr->dirty) return -4;
    if (dr->inserted || dr->pending_image) {
        stage_image(a,drive,(uint8_t *)disk,NULL,sizeof *disk,1);
    } else {
        aga_disk_eject(a,drive);
        dr->image = (uint8_t *)disk;
        dr->size = sizeof *disk;
        dr->sectors = 11;
        dr->wprot = dr->inserted = 1;
        dr->dirty = dr->bitcnt = dr->bitpos = dr->shift = 0;
        memset(dr->tdirty,0,sizeof dr->tdirty);
    }
    return 0;
}

/* RC11: a direct ADF replacement skipped the empty-drive interval.
 * AmigaOS retained the old trackdisk volume/CHANGE counter. Stage a
 * ~0.55-second absent interval so it sees /CHNG, then new media and
 * INDEX pulses; the actual ADF and MFM buffers are allocated before
 * changing disk state, not on the realtime chipset scanline. */
int aga_disk_swap(aga_t *a, int drive, const uint8_t *adf, uint32_t size, int wprot)
{
    disk_t *d=a ? a->dsk : NULL;
    if (!d || !adf || drive<0 || drive>=AGA_MAX_DRIVES) return -1;
    if (size!=DSK_DD_SIZE && size!=DSK_HD_SIZE) return -2;
    disk_drive_t *dr=&d->drv[drive];
    if (dr->live) return -5;
    if (dr->inserted && dr->dirty) return -4;
    /* If empty and no delayed replacement is running, mount immediately
     * (cold boot / first insert). Replacements need an observable gap. */
    if (!dr->inserted && !dr->pending_image)
        return aga_disk_insert(a,drive,adf,size,wprot);
    /* Pi4000: the memory of the disk that goes out serves for the one
     * that comes in when the size is the same. Before, a second image was
     * needed for the moment, and with four disks in there was no room. What
     * can fail comes first: after -3 the old disk is in as before. */
    uint8_t **image=dr->pending_image ? &dr->pending_image : &dr->image;
    uint16_t **mfm=dr->pending_image ? &dr->pending_mfm : &dr->mfm;
    uint32_t had=dr->pending_image ? dr->pending_size : dr->size;
    uint8_t *copy=had==size ? *image : calloc(1,size);
    if (!copy) return -3;
    uint16_t *track=*mfm;                /* as big for every disk */
    if (!track) {                       /* replacing a read-only IPF */
        track = calloc(DSK_TRACK_WORDS_HD,sizeof *track);
        if (!track) { if (copy != *image) free(copy); return -3; }
    }
    if (copy==*image) *image=NULL;
    *mfm=NULL;
    /* Avoid host libc __memcpy_chk generated by -D_FORTIFY_SOURCE=3:
     * bare metal deliberately has no glibc fortify runtime. The
     * volatile destination keeps this slow-path copy explicit. */
    volatile uint8_t *out=(volatile uint8_t *)copy;
    for(uint32_t j=0;j<size;j++)out[j]=adf[j];
    stage_image(a,drive,copy,track,size,wprot);
    return 0;
}

int aga_disk_inserted(const aga_t *a, int drive)
{
    return a->dsk && drive >= 0 && drive < AGA_MAX_DRIVES && a->dsk->drv[drive].inserted;
}

int aga_disk_media_busy(const aga_t *a)
{
 if(!a||!a->dsk)return 0;
 for(int i=0;i<AGA_MAX_DRIVES;i++)if(a->dsk->drv[i].inserted||a->dsk->drv[i].pending_image)return 1;
 return a->dsk->dma_active;
}

int aga_disk_active(const aga_t *a)
{
    if (!a->dsk) return 0;
#ifdef FRF_VIRTUAL_AGA
    /* Standalone virtual machine: DF0 is a physical drive even if empty.
     * CIA RDY/CHNG/TK0 must stay functional; no fake blank ADF. */
    return 1;
#endif
    for (int i = 0; i < AGA_MAX_DRIVES; i++)
        if (a->dsk->drv[i].inserted) return 1;
    return 0;
}

/* Pi4000: the written tracks of a drive, for saving them to the ADF file.
   need_idle: only when the motor is off and no disk DMA runs. Copies the
   image to out (size bytes), the track bits to bits[22], clears both
   marks and returns 1; 0 when there is nothing (yet) to save. */
int aga_disk_take_dirty(aga_t *a, int drive, int need_idle, uint8_t *out, uint32_t max,
                        uint32_t *size, uint8_t *bits)
{
    if (!a->dsk || drive < 0 || drive >= AGA_MAX_DRIVES) return 0;
    disk_drive_t *dr = &a->dsk->drv[drive];
    if (!dr->inserted || !dr->dirty || !dr->image || dr->size > max) return 0;
    if (need_idle && (dr->motor || a->dsk->dma_active)) return 0;
    memcpy(bits, dr->tdirty, sizeof dr->tdirty);
    memset(dr->tdirty, 0, sizeof dr->tdirty);
    dr->dirty = 0;
    memcpy(out, dr->image, dr->size);
    *size = dr->size;
    return 1;
}

const uint8_t *aga_disk_image(const aga_t *a, int drive, uint32_t *size, int *dirty)
{
    if (!aga_disk_inserted(a, drive)) return NULL;
    const disk_drive_t *dr = &a->dsk->drv[drive];
    if (size) *size = dr->size;
    if (dirty) *dirty = dr->dirty;
    return dr->image;
}

uint8_t aga_disk_cia_prb_mask(const aga_t *a)
{
    uint8_t m = 0;
    if (!a->dsk) return 0;
    for (int i = 0; i < AGA_MAX_DRIVES; i++)
        if (a->dsk->drv[i].inserted) m |= (uint8_t)(0x08 << i);   /* SELx bitovi koje treba forsirati visoko na pravoj CIA */
    return m;
}

/* v1.67, for the drives' sound: called for every cylinder a head really moves,
   with the chipset lock held */
void (*aga_disk_step_hook)(int drive, int inserted);
/* bit 0-3 motor on, 4-7 disk in */
/* the light on a floppy drive: on while its motor turns, a real one's as well */
int aga_disk_lit(const aga_t *a)
{
    if (a && a->dsk) for (int i = 0; i < AGA_MAX_DRIVES; i++) if (a->dsk->drv[i].motor) return 1;
    return 0;
}
unsigned aga_disk_drives(const aga_t *a)
{
    unsigned m = 0;
    if (a->dsk) for (int i = 0; i < AGA_MAX_DRIVES; i++) {
        if (a->dsk->drv[i].live) continue;                   /* a real one is heard as it is */
        if (a->dsk->drv[i].motor) m |= 1u << i;
        if (a->dsk->drv[i].inserted) m |= 0x10u << i;
    }
    return m;
}

/* CIA-B PRB: 7 MTR, 6 SEL3, 5 SEL2, 4 SEL1, 3 SEL0, 2 SIDE, 1 DIR, 0 STEP (svi aktivni nisko) */
void aga_disk_cia_prb(aga_t *a, uint8_t prb)
{
    disk_t *d = a->dsk;
    if (!d) return;
    uint8_t old = d->prb;
    d->prb = prb;
    d->selected = -1;
    for (int i = 0; i < AGA_MAX_DRIVES; i++) {
        disk_drive_t *dr = &d->drv[i];
        int sel_bit = 0x08 << i;
        int sel = !(prb & sel_bit), was_sel = !(old & sel_bit);
#ifdef FRF_VIRTUAL_AGA
        /* RC13: two permanently connected virtual 3.5" DD drives only.
         * DF1 must respond to Kickstart's motor-off 32-bit drive-ID
         * probe even if no ADF has been inserted. DF2/DF3 must instead
         * look physically absent; RC12 accidentally advertised 4 drives. */
        if (sel && i >= aga_disk_ndrives) continue;   /* BM-Amiga: 1-4 drives connected */
#else
        if (sel && !dr->inserted) continue;
#endif
        if (sel && d->selected < 0) d->selected = i;
        if (sel && !was_sel) {
            int was = dr->motor;
            dr->motor = !(prb & 0x80);                       /* MTR se pamti na silaznom rubu SEL-a */
            if (dr->live && was && !dr->motor) dr->live_moff = d->lines;
            if (dr->live && dr->live_nochg && !was && dr->motor && d->lines - dr->live_moff >= 15625u) {
                /* Pi4000: no disk change line - another disk may be in by now (DiskCopy:
                   "insert the disk, then click"). What is kept is read again from the disk. */
                for (int t = 0; t < AGA_LIVE_TRACKS; t++) { dr->live_bad[t] = 0; dr->live_bits[t] = 0; }
            }
        }
        dr->side = (prb & 0x04) ? 0 : 1;
        if (sel && (old & 1) && !(prb & 1)) {                /* silazni rub STEP-a */
            int at = dr->cyl;
            if (dr->live && dr->live_bad[live_track(dr)]) {  /* another try when the Amiga comes back */
                dr->live_bad[live_track(dr)] = 0; dr->live_bits[live_track(dr)] = 0;
            }
            if (prb & 0x02) { if (dr->cyl > 0) dr->cyl--; }
            else            { if (dr->cyl < DSK_MAX_CYL - 1) dr->cyl++; }
            if (dr->cyl != at && aga_disk_step_hook && !dr->live) aga_disk_step_hook(i, dr->inserted);
            if (dr->inserted) dr->changed = 0;
        }
    }
}

/* statusni bitovi CIA-A PRA za odabrani virtualni pogon: 5 RDY, 4 TK0, 3
   WPROT, 2 CHNG (aktivni nisko). Vraća 0 ako nijedan virtualni pogon nije
   odabran (vrijedi vrijednost prave CIA) - i tada se ne pretvaram da sam
   disketa. */
int aga_disk_cia_pra(aga_t *a, uint8_t *bits)
{
    disk_drive_t *dr = cur_drive(a);
    if (!dr) return 0;
    uint8_t v = 0x3C;                                        /* sve linije neaktivne (visoko) */
    if (dr->motor) {
        if (dr->inserted) v &= ~0x20;                        /* RDY */
    } else {
        /* Motor-off /RDY is the 32-bit external drive-ID stream.
         * DRT_AMIGA = 0x00000000 (3.5" DD present): asserted-low RDY
         * on every selected pulse. DRT_EMPTY = 0xFFFFFFFF (no drive):
         * no virtual selection / no override for DF2 and DF3.
         * Do not invert this polarity: Kickstart would miss DF1. */
        v &= (uint8_t)~0x20u;
    }
    if (dr->cyl == 0) v &= ~0x10;                            /* TK0 */
    if (dr->wprot || !dr->inserted) v &= ~0x08;              /* WPROT */
    if (!dr->inserted || dr->changed) v &= ~0x04;            /* CHNG */
    *bits = v;
    return 1;
}

/* ---- Paula strana --------------------------------------------------------- */
void dsk_reset(aga_t *a)
{
    disk_t *d = a->dsk;
    if (!d) return;
    d->dsklen = 0; d->dsklen_armed = 0; d->dskpt = 0; d->dsksync = 0x4489;
    d->dma_active = 0; d->dma_write = 0; d->dma_left = 0; d->synced = 0;
    d->dskbytr = 0; d->dskdat = 0; d->wordequal = 0;
    d->selected = -1; d->prb = 0xFF;
    for (int i = 0; i < AGA_MAX_DRIVES; i++) {
        d->drv[i].motor = 0; d->drv[i].mfm_valid = 0; d->drv[i].pos = 0;
        d->drv[i].cyl = 0; d->drv[i].side = 0;
        d->drv[i].live_wstate = 0;   /* a track the adapter still writes is not waited for any more */
    }
}

int dsk_read(aga_t *a, uint32_t reg, uint16_t *v)
{
    disk_t *d = a->dsk;
    if (!d || !aga_disk_active(a)) return 0;
    switch (reg) {
    case DSKDATR: *v = d->dskdat; return 1;
    case DSKBYTR: {
        uint16_t r = d->dskbytr & 0x80FF;
        d->dskbytr &= 0x7FFF;                                /* DSKBYT se čisti čitanjem */
        if ((d->dsklen & 0x8000) && aga_dma_enabled(a, DMAF_DSKEN)) r |= 0x4000;
        if (d->dsklen & 0x4000) r |= 0x2000;
        if (d->wordequal) r |= 0x1000;
        *v = r;
        return 1;
    }
    default: return 0;
    }
}

int dsk_write(aga_t *a, uint32_t reg, uint16_t v)
{
    disk_t *d = a->dsk;
    if (!d || !aga_disk_active(a)) return 0;
    switch (reg) {
    case DSKPTH: d->dskpt = ((uint32_t)v << 16) | (d->dskpt & 0xFFFF); return 1;
    case DSKPTL: d->dskpt = (d->dskpt & 0xFFFF0000u) | (v & 0xFFFE); return 1;
    case DSKSYNC: d->dsksync = v; return 1;
    case DSKDAT: return 1;
    case DSKLEN:
        if (!(v & 0x8000)) {
            d->dma_active = 0;
            d->dsklen_armed = 0;
        } else if (d->dsklen_armed) {
            /* drugi upis s postavljenim DMAEN: prijenos počinje */
            d->dma_active = 1;
            d->dma_write = (v & 0x4000) ? 1 : 0;
            for (int i = 0; i < AGA_MAX_DRIVES; i++)          /* a write that was broken off is not handed on */
                if (d->drv[i].live_wstate == 1) d->drv[i].live_wstate = 0;
            d->dma_left = v & 0x3FFF;
            d->synced = (a->adkcon & 0x0400) ? 0 : 1;        /* WORDSYNC: prvo čekaj DSKSYNC */
            d->dsklen_armed = 0;
            if (d->dma_left == 0) {                           /* nema što raditi */
                d->dma_active = 0;
                aga_intreq_set(a, INTF_DSKBLK);
            }
        } else {
            d->dsklen_armed = 1;
        }
        d->dsklen = v;
        return 1;
    default: return 0;
    }
}

static void dma_finished(aga_t *a, disk_drive_t *dr)
{
    disk_t *d = a->dsk;
    d->dma_active = 0;
    if (dr && dr->live && d->dma_write && dr->live_wstate == 1) {     /* a real disk: DSKBLK when it is written */
        dr->live_wstate = 2;
        dr->live_wgen++;
        return;
    }
    aga_intreq_set(a, INTF_DSKBLK);
    if (d->dma_write && dr && dr->mfm_valid) decode_track(dr);
}

/* jedna riječ prolazi glavom - polako, kao i sve na disketi */
static void head_word(aga_t *a, disk_drive_t *dr)
{
    disk_t *d = a->dsk;
    int dma_ok = d->dma_active && aga_dma_enabled(a, DMAF_DSKEN);
    if (dma_ok && d->dma_write) {
        if (!dr->wprot) {
            dr->mfm[dr->pos] = chip_rd16(a, d->dskpt);
            d->dskpt += 2;
        }
        if (--d->dma_left <= 0) dma_finished(a, dr);
    } else {
        uint16_t w = dr->mfm[dr->pos];
        d->dskdat = w;
        d->dskbytr = 0x8000 | (w & 0xFF);
        d->wordequal = 0;
        if (w == d->dsksync) {
            d->wordequal = 1;
            aga_intreq_set(a, INTF_DSKSYN);
            if (dma_ok && !d->synced) { d->synced = 1; goto next; }   /* sama sync riječ se ne pohranjuje */
        }
        if (dma_ok && d->synced) {
            chip_wr16(a, d->dskpt, w);
            d->dskpt += 2;
            if (--d->dma_left <= 0) dma_finished(a, dr);
        }
    }
next:
    if (++dr->pos >= dr->mfm_words) {
        dr->pos=0;
        /* Every revolution is an index edge on CIA-B FLAG.  The callback
         * only queues an atomic event; never take CIA lock inside AGA lock. */
        /* CIA-B /FLAG is wired to the SELECTED drive's INDEX only.
         * Unselected motors keep rotating but must never interrupt the OS. */
        if(d->selected==(int)(dr-d->drv) && a->hooks.disk_index)
            a->hooks.disk_index(a->hooks.user,(int)(dr-d->drv));
    }
}

void dsk_line_tick(aga_t *a)
{
    disk_t *d = a->dsk;
    if (!d) return;
    d->lines++;
    /* Complete queued mechanical changes even when no drive is spinning. */
    for (int i=0;i<AGA_MAX_DRIVES;i++) {
        disk_drive_t *pd=&d->drv[i];
        if (!pd->pending_image || !pd->swap_lines) continue;
        if (--pd->swap_lines==0) {
            pd->image=pd->pending_image;
            pd->mfm=pd->pending_mfm;
            pd->size=pd->pending_size;
            pd->wprot=pd->pending_wprot;
            pd->sectors=pd->size==DSK_HD_SIZE ? 22 : 11;
            pd->pending_image=NULL; pd->pending_mfm=NULL;
            pd->pending_size=0; pd->pending_wprot=0;
            pd->inserted=1; pd->changed=1;
            pd->dirty=0; pd->mfm_valid=0; pd->pos=0;
            memset(pd->tdirty,0,sizeof pd->tdirty);
            pd->bitpos=0; pd->bitcnt=0; pd->shift=0;
            pd->cyl=0; pd->side=0;
            /* A selected drive may not receive another PRB edge after an
             * OSD swap. Restore its motor state from the held line. */
            pd->motor=!(d->prb & (0x08u<<i)) && !(d->prb & 0x80u);
            if(a->hooks.disk_index)a->hooks.disk_index(a->hooks.user,i);
            aga_logf(a,"disk: DF%d: replacement mounted after change interval",i);
        }
    }
    /* Each motor rotates independently. Previously only the *first*
     * spinning drive moved, even if DF1 was selected; that routed DF1 DMA
     * to DF0 and starved DF1 of INDEX events. Preserve the prior bootable
     * DF0 fallback when no drive is selected (Kickstart deselects while
     * arming disk DMA). Paula uses the selected spinning drive otherwise. */
    int reader=-1,first=-1;
    for (int i=0;i<AGA_MAX_DRIVES;i++) {
        disk_drive_t *dr=&d->drv[i];
        if(!dr->inserted || !dr->motor)continue;
        if(first<0)first=i;
        if(d->selected==i)reader=i;
    }
    /* Existing no-select boot DMA fallback may use first spinning drive.
     * Never substitute DF0 if software explicitly selected a stopped DF1. */
    if(reader<0 && d->selected<0) reader=first;
    for (int i=0;i<AGA_MAX_DRIVES;i++) {
        disk_drive_t *dr=&d->drv[i];
        if(!dr->inserted || !dr->motor)continue;
        if (dr->live || dr->size == sizeof(aga_ipf_t)) {
            int w = DSK_WORDS_PER_LINE;
            /* IPF uses the menu multiplier for read DMA only. */
            if (i == reader && aga_disk_turbo > 1 && d->dma_active &&
                (dr->live || !d->dma_write) && aga_dma_enabled(a, DMAF_DSKEN))
                w *= aga_disk_turbo;
            if (i == reader) head_bits(a, dr, w);
            else dr->bitpos += (uint32_t)w * 16u;
            continue;
        }
        int track=dr->cyl*2+dr->side;
        if(!dr->mfm_valid || dr->mfm_track!=track) {
            encode_track(dr);
            if(dr->pos>=dr->mfm_words)dr->pos=0;
        }
        int words=dr->sectors==11 ? DSK_WORDS_PER_LINE :
                                       2*DSK_WORDS_PER_LINE;
        if(i==reader) {
            if(aga_disk_turbo>1 && d->dma_active && aga_dma_enabled(a,DMAF_DSKEN))
                words*=aga_disk_turbo;
            for(int n=0;n<words;n++)head_word(a,dr);
        } else {
            /* Unselected drives still rotate and fire index pulses, but
             * must not overwrite the selected drive's DSKDAT or DMA. */
            dr->pos+=words;
            if(dr->pos>=dr->mfm_words) {
                dr->pos-=dr->mfm_words;
                if(d->selected==i && a->hooks.disk_index)
                    a->hooks.disk_index(a->hooks.user,i);
            }
        }
    }
}

void dsk_create(aga_t *a)
{
    a->dsk = calloc(1, sizeof(disk_t));
    dsk_reset(a);
}

void dsk_destroy(aga_t *a)
{
    if (!a->dsk) return;
    for (int i = 0; i < AGA_MAX_DRIVES; i++) { aga_disk_eject(a, i); free(a->dsk->drv[i].live_w); }
    free(a->dsk);
    a->dsk = NULL;
}
