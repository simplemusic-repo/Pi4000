/* bmaadfload — BM-Amiga ADF directory scanner and slot loader.
 * Scans a directory for *.adf files and loads the first four
 * into the EMU68AGA virtual-floppy OSD slots 1–4.
 * After loading, slot 1 is automatically available as DF0 via
 * the OSD (Ctrl+Alt+F12 → DF0 INSERT).
 *
 * Usage:  bmaadfload [directory]
 *   directory defaults to DATA:amiga/adf
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/dosasl.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <string.h>
#include <stdio.h>

/* EMU68AGA FRF virtual-floppy register protocol */
#define FRF_ADF_CONTROL    (*(volatile UWORD *)0xDFF1F2)
#define FRF_ADF_SIZEFLAG   (*(volatile UWORD *)0xDFF1F0)
#define FRF_ADF_PTR_HI     (*(volatile UWORD *)0xDFF1EC)
#define FRF_ADF_PTR_LO     (*(volatile UWORD *)0xDFF1EE)

#define ADF_DD  901120L
#define ADF_HD  1802240L

#define MAX_SLOTS 4

static int frf_supported(void)
{
    return (FRF_ADF_CONTROL & 0xFF00u) == 0xAD00u;
}

/* Load an ADF file into slot 1..4.
 * Returns 0 on success, non-zero on error. */
static int load_slot(const char *path, int slot)
{
    BPTR fh;
    APTR data;
    LONG len, got;
    ULONG addr;
    UWORD result;

    fh = Open((STRPTR)path, MODE_OLDFILE);
    if (!fh) {
        Printf((CONST_STRPTR)"bmaadfload: cannot open %s\n", (ULONG)path);
        return 1;
    }

    len = Seek(fh, 0L, OFFSET_END);
    if (len == -1L || (Seek(fh, 0L, OFFSET_BEGINNING) == -1L)) {
        Printf((CONST_STRPTR)"bmaadfload: seek failed: %s\n", (ULONG)path);
        Close(fh);
        return 1;
    }
    /* len is now the file size (returned by the second Seek) */
    len = Seek(fh, 0L, OFFSET_BEGINNING);
    /* Reopen trick: Seek returns old position, we need size */
    {
        LONG sz = Seek(fh, 0L, OFFSET_END);
        Seek(fh, 0L, OFFSET_BEGINNING);
        len = sz;
    }

    if (len != ADF_DD && len != ADF_HD) {
        Printf((CONST_STRPTR)"bmaadfload: not a valid ADF (%ld bytes): %s\n",
               (ULONG)len, (ULONG)path);
        Close(fh);
        return 1;
    }

    data = AllocMem((ULONG)len, MEMF_PUBLIC | MEMF_FAST);
    if (!data) {
        Printf((CONST_STRPTR)"bmaadfload: not enough Fast RAM for slot %d\n",
               (ULONG)slot);
        Close(fh);
        return 1;
    }

    got = Read(fh, data, len);
    Close(fh);

    if (got != len) {
        Printf((CONST_STRPTR)"bmaadfload: short read %ld/%ld: %s\n",
               (ULONG)got, (ULONG)len, (ULONG)path);
        FreeMem(data, (ULONG)len);
        return 1;
    }

    addr = (ULONG)data;
    if (addr < 0x200000UL) {
        Printf((CONST_STRPTR)"bmaadfload: ADF buffer not in Fast RAM: %s\n",
               (ULONG)path);
        FreeMem(data, (ULONG)len);
        return 1;
    }

    /* Send to kernel: address → size/flags → command $ADCn (load slot n) */
    FRF_ADF_PTR_HI  = (UWORD)(addr >> 16);
    FRF_ADF_PTR_LO  = (UWORD)(addr & 0xFFFFu);
    FRF_ADF_SIZEFLAG = (UWORD)(((ULONG)len >> 10) | 0x1000u); /* bit12 = write-protect */
    FRF_ADF_CONTROL  = (UWORD)(0xAD00u | (UWORD)(0xC0 | slot)); /* $ADC1..$ADC4 */
    result = FRF_ADF_CONTROL;

    /* Kernel copies synchronously; free guest RAM immediately */
    FreeMem(data, (ULONG)len);

    if (result == 0xAD83u) {
        /* Extract filename only for display */
        const char *name = path + strlen(path);
        while (name > path && name[-1] != '/' && name[-1] != ':') name--;
        Printf((CONST_STRPTR)"  Slot %ld: %s (%ld KB)\n",
               (ULONG)slot, (ULONG)name, (ULONG)(len >> 10));
        return 0;
    }

    Printf((CONST_STRPTR)"bmaadfload: slot %d load failed (status $%04lx): %s\n",
           (ULONG)slot, (ULONG)result, (ULONG)path);
    return 1;
}

int main(int argc, char **argv)
{
    const char *dir = argc >= 2 ? argv[1] : "DATA:amiga/adf";
    struct AnchorPath *ap;
    char pattern[128];
    int slot = 1, loaded = 0, rc;

    if (!frf_supported()) {
        PutStr((CONST_STRPTR)"bmaadfload: EMU68AGA FRF interface not present\n");
        return 20;
    }

    /* Build pattern: dir/#?.adf */
    snprintf(pattern, sizeof pattern, "%s/#?.adf", dir);

    ap = (struct AnchorPath *)AllocMem(sizeof(struct AnchorPath) + 256,
                                       MEMF_CLEAR | MEMF_PUBLIC);
    if (!ap) {
        PutStr((CONST_STRPTR)"bmaadfload: out of memory\n");
        return 20;
    }
    ap->ap_Strlen = 256;

    Printf((CONST_STRPTR)"BM-Amiga: loading ADF slots from %s\n", (ULONG)dir);

    rc = MatchFirst((STRPTR)pattern, ap);
    while (rc == 0 && slot <= MAX_SLOTS) {
        if (!(ap->ap_Info.fib_DirEntryType > 0)) {  /* file, not dir */
            load_slot(ap->ap_Buf, slot);
            slot++;
            loaded++;
        }
        rc = MatchNext(ap);
    }
    MatchEnd(ap);
    FreeMem(ap, sizeof(struct AnchorPath) + 256);

    if (loaded == 0) {
        Printf((CONST_STRPTR)"BM-Amiga: no ADF files found in %s\n", (ULONG)dir);
        return 5;
    }

    Printf((CONST_STRPTR)"BM-Amiga: %ld ADF slot(s) ready — open OSD with Ctrl+Alt+F12\n",
           (ULONG)loaded);
    return 0;
}
