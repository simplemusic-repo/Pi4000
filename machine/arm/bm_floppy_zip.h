/* Read-only floppy ZIPs for bm_cfg.c. Standard single-volume ZIP, stored
 * or raw DEFLATE. No extraction to disk. SPDX-License-Identifier: MIT */
#ifndef BM_FLOPPY_ZIP_H
#define BM_FLOPPY_ZIP_H
#include "bm_inflate.h"

#define FZ_MAX 64
#define FZ_INVALID (-8)
#define FZ_EMPTY (-9)
#define FZ_MEMORY (-5)
#define FZ_LIMIT (-10)
typedef struct {
    char name[NAME_N];
    uint32_t offset, packed, size, crc;
    unsigned flags, method;
} fz_entry;

typedef struct {
    bm_file_t file;
    int usb, count;
    uint32_t central;
    fz_entry entries[FZ_MAX];
    tinfl_decompressor inflater;
    uint8_t buf[65535 + 22];
} fz_archive;

static unsigned fz16(const uint8_t *p) { return p[0] | ((unsigned)p[1] << 8); }
static uint32_t fz32(const uint8_t *p) { return fz16(p) | (fz16(p+2) << 16); }

static int fz_read(fz_archive *z, uint32_t off, uint32_t n)
{
    return n <= sizeof z->buf && (uint64_t)off+n <= z->file.size &&
           any_read_at(z->usb,&z->file,off,z->buf,n) == (int)n;
}

/* "|" cannot occur in a FAT file name. Only the part before it is ever
 * passed to the filesystem. The member name is matched exactly on reboot. */
static const char *fz_member(const char *path)
{
    for (; *path; ++path) if (*path == '|') return path+1;
    return NULL;
}
static int is_zip(const char *s)
{
    int n = (int)strlen(s);
    return n > 4 && ieq(s+n-4,".zip");
}

static int fz_open(fz_archive *z, const char *path)
{
    z->usb = any_usb(path) != NULL;
    z->count = 0;
    if (any_find(path,&z->file) || z->file.is_dir || z->file.size < 22 ||
        z->file.size >= 0xffffffffu) return FZ_INVALID;
    uint32_t size = (uint32_t)z->file.size;
    unsigned tail = size < sizeof z->buf ? size : sizeof z->buf;
    if (!fz_read(z,size-tail,tail)) return FZ_INVALID;
    int pos = (int)tail-22;
    for (; pos >= 0; --pos)
        if (fz32(z->buf+pos)==0x06054b50 && pos+22+fz16(z->buf+pos+20)==tail) break;
    if (pos < 0) return FZ_INVALID;
    const uint8_t *end = z->buf+pos;
    unsigned count = fz16(end+10);
    if (fz32(end+4) || fz16(end+8)!=count || count==65535) return FZ_INVALID;
    uint32_t off = z->central = fz32(end+16), stop = size-tail+pos;
    if (off > stop || fz32(end+12)!=stop-off) return FZ_INVALID;
    if (count > 2048) return FZ_LIMIT;
    for (unsigned i=0; i<count; ++i) {
        if (stop-off < 46 || !fz_read(z,off,46)) return FZ_INVALID;
        const uint8_t *h = z->buf;
        if (fz32(h)!=0x02014b50 || fz16(h+34)) return FZ_INVALID;
        unsigned n = fz16(h+28), step = 46+n+fz16(h+30)+fz16(h+32);
        if (!n || step > stop-off) return FZ_INVALID;
        fz_entry e = {0};
        e.flags = fz16(h+8); e.method = fz16(h+10);
        e.crc = fz32(h+16); e.packed = fz32(h+20); e.size = fz32(h+24);
        e.offset = fz32(h+42);
        off += step;
        if (n < 5) continue;
        if (!fz_read(z,off-step+46,n)) return FZ_INVALID;
        const uint8_t *name = z->buf;
        if ((n >= 9 && !memcmp(name,"__MACOSX/",9)) || name[n-1]=='/') continue;
        unsigned base = n;
        while (base && name[base-1]!='/') --base;
        if (name[base]=='.') continue;
        char ext[5];
        memcpy(ext,name+n-4,4); ext[4]=0;
        if (!ieq(ext,".ipf") && !ieq(ext,".adf")) continue;
        if (n >= sizeof e.name || z->count == FZ_MAX) return FZ_LIMIT;
        for (unsigned j=0; j<n; ++j)
            if (name[j] < 32 || name[j]=='|' || name[j]=='\\' || name[j]==':') return FZ_INVALID;
        memcpy(e.name,name,n); e.name[n]=0;
        for (int j=0; j<z->count; ++j)
            if (ieq(e.name,z->entries[j].name)) return FZ_INVALID;
        z->entries[z->count++] = e;
    }
    if (off != stop) return FZ_INVALID;
    return z->count ? 0 : FZ_EMPTY;
}

static int fz_unpack(fz_archive *z, const fz_entry *e, uint8_t *out)
{
    if ((e->flags & ~0x080eu) || (e->method != 0 && e->method != 8) ||
        !e->size || e->size > 1802240u || !e->packed || e->packed > 2u*1024*1024 ||
        (is_adf(e->name) && e->size != 901120u && e->size != 1802240u)) return FZ_INVALID;
    uint32_t at = e->offset;
    if (at > z->central || z->central-at < 30 || !fz_read(z,at,30)) return FZ_INVALID;
    const uint8_t *h = z->buf;
    unsigned n = fz16(h+26), skip = 30+n+fz16(h+28);
    if (fz32(h)!=0x04034b50 || fz16(h+6)!=e->flags || fz16(h+8)!=e->method ||
        n != strlen(e->name) || skip > z->central-at || e->packed > z->central-at-skip ||
        (!(e->flags & 8) && (fz32(h+14)!=e->crc || fz32(h+18)!=e->packed || fz32(h+22)!=e->size)) ||
        !fz_read(z,at+30,n) || memcmp(e->name,z->buf,n)) return FZ_INVALID;
    at += skip;
    if (!e->method) {
        if (e->packed != e->size ||
            any_read_at(z->usb,&z->file,at,out,e->size)!=(int)e->size) return FZ_INVALID;
    } else {
        tinfl_init(&z->inflater);
        uint32_t left = e->packed, written = 0;
        for (;;) {
            size_t in = left > 32768 ? 32768 : left, got = e->size-written;
            if (!in || !fz_read(z,at,(uint32_t)in)) return FZ_INVALID;
            unsigned flags = TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF;
            if (left > in) flags |= TINFL_FLAG_HAS_MORE_INPUT;
            tinfl_status s = tinfl_decompress(&z->inflater,z->buf,&in,out,out+written,&got,flags);
            at += in; left -= in; written += got;
            if (s == TINFL_STATUS_DONE) {
                if (left || written != e->size) return FZ_INVALID;
                break;
            }
            if (s != TINFL_STATUS_NEEDS_MORE_INPUT || !in) return FZ_INVALID;
        }
    }
    return (uint32_t)mz_crc32(0,out,e->size)==e->crc ? 0 : FZ_INVALID;
}
#endif
