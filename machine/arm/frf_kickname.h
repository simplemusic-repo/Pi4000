/* frf_kickname.h - Pi4000: the file in amiga/rom that a name in the settings
 * means. No kernel calls: tests/test_v146_kickname.c runs it on the PC.
 * SPDX-License-Identifier: MIT
 */
#ifndef FRF_KICKNAME_H
#define FRF_KICKNAME_H

static inline char kickname_lc(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

/* behind the last / \ or : - a path in any OS notation */
static inline const char *kickname_base(const char *path)
{
    const char *b = path;
    for (const char *p = path; *p; p++) if (*p == '/' || *p == '\\' || *p == ':') b = p + 1;
    return b;
}

/* length without the ending */
static inline int kickname_stem_len(const char *b)
{
    int n = 0, dot = -1;
    for (; b[n]; n++) if (b[n] == '.') dot = n;
    return dot >= 0 ? dot : n;
}

/* Index of the ROM that val names, or -1; name(i) is file i of n.
 * The full name first: kick40068.A1200 and kick40068.A4000 are two ROMs.
 * Only then without the ending (kick31 finds kick31.rom). */
static inline int kickname_find(const char *val, const char *(*name)(int), int n)
{
    const char *v = kickname_base(val);
    int vl = kickname_stem_len(v);
    for (int i = 0; i < n; i++) {
        const char *f = kickname_base(name(i));
        int k = 0;
        while (v[k] && kickname_lc(v[k]) == kickname_lc(f[k])) k++;
        if (!v[k] && !f[k]) return i;
    }
    for (int i = 0; i < n; i++) {
        const char *f = kickname_base(name(i));
        int k = 0;
        if (kickname_stem_len(f) != vl) continue;
        while (k < vl && kickname_lc(v[k]) == kickname_lc(f[k])) k++;
        if (k == vl) return i;
    }
    return -1;
}
#endif
