/* frf_cdlist.h - Pi4000: which files in amiga/iso the CD menu lists.
 * No kernel calls: tests/test_v148_cdlist.c runs it on the PC.
 * SPDX-License-Identifier: MIT
 */
#ifndef FRF_CDLIST_H
#define FRF_CDLIST_H

#include <stdint.h>

/* name ends in ext (".iso", lower case), with something before it */
static inline int cdlist_ext(const char *name, const char *ext)
{
    int n = 0, e = 0;
    while (name[n]) n++;
    while (ext[e]) e++;
    if (n <= e) return 0;
    for (int i = 0; i < e; i++) {
        char c = name[n - e + i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c != ext[i]) return 0;
    }
    return 1;
}

/* A disc needs at least one sector. A .cue is only a short text about its
 * .bin, often under 200 bytes: any that is not empty counts. */
static inline int cdlist_takes(const char *name, uint64_t size)
{
    if (name[0] == '.' || name[0] == '_') return 0;
    if (cdlist_ext(name, ".cue")) return size > 0;
    return (cdlist_ext(name, ".iso") || cdlist_ext(name, ".bin")) && size >= 2048u;
}
#endif
