/* uaecfg.h — Pi4000: "uaelib_demux", the part C:uae-configuration needs.
 *
 * Launchers made for UAE (Amiga Game Selector and others) change the
 * emulator's settings with C:uae-configuration. It asks uae.resource for
 * "uaelib_demux" and calls that with its arguments on the stack:
 *
 *   82, index, text, length, out, size of out
 *
 *   index -1, "option value option value ...": set them -> 0
 *   index -1, "option": look for it -> -1; then index 0, 1, ...: the value in
 *             out -> -1, no more -> 0, not known -> 10
 *
 * What has an effect here is the CPU's speed, the same as C:CPUSpeed's:
 *
 *   cpu_speed real, cpu_multiplier n   n times 3.5 MHz: 2 A500, 4 A1200, 8 A4000
 *   cpu_speed real                     without a multiplier: A500
 *   finegrain_cpu_speed n              A1200 (what launchers set for one)
 *   cpu_speed max                      back to the speed set in F11
 *
 * Every other option is taken without an effect, as UAE answers 0 to one it does
 * not know. The JIT cannot be switched off: cachesize is always 16384.
 *
 * Included by ahi.c. SPDX-License-Identifier: MIT
 */
struct UaeCfg {
    volatile struct bmhd_shared *m;
    ULONG mult;                         /* cpu_multiplier as set last, 0 = never */
    UBYTE asked, len, joker, pad;       /* what index 0, 1, ... look for */
    char  name[40];
};

static int cfg_same(const char *a, const char *b, int n)    /* n < 0: to the end */
{
    for (; n; n--, a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
        if (!x) return 1;
    }
    return 1;
}
/* the next word (or "words"), at most 39 characters of it; 0 = there is none */
static int cfg_word(const char **p, const char *end, char *w)
{
    const char *s = *p; int n = 0, q = 0;
    while (s < end && (*s == ' ' || *s == '\t')) s++;
    if (s < end && *s != '\n' && *s != '\r' && *s) {
        for (; s < end && *s != '\n' && *s != '\r' && *s && (q || (*s != ' ' && *s != '\t')); s++) {
            if (*s == '"') { q = !q; continue; }
            if (n < 39) w[n++] = *s;
        }
        w[n] = 0; *p = s;
        return 1;
    }
    w[0] = 0; *p = s;
    return 0;
}
static ULONG cfg_num(const char *w)
{
    ULONG v = 0;
    while (*w >= '0' && *w <= '9' && v < 100000) v = v * 10 + (ULONG)(*w++ - '0');
    return v;
}

/* the index of F11 -> System -> CPU speed (cpu_speeds[] in bm_cfg.c) + 1 */
static ULONG cfg_speed(ULONG mult) { return mult <= 2 ? 10 : mult <= 4 ? 8 : mult <= 8 ? 5 : mult <= 15 ? 4 : 3; }
static void cfg_cpu(volatile struct bmhd_shared *m, ULONG r)        /* as ctl_beginio, bmhd.c */
{
    m->cpu_req = r;
    for (ULONG k = 0; m->cpu_req && k < 4000000u; k++) ;
    if (m->cpu_req) m->cpu_req = 0;
}

static void cfg_set(struct UaeCfg *c, const char *p, const char *end)
{
    char o[40], v[40]; int speed = 0, mult = 0;             /* speed: 1 max, 2 real, 3 fine */
    while (cfg_word(&p, end, o) && cfg_word(&p, end, v)) {
        if (cfg_same(o, "cpu_speed", -1)) { if (cfg_same(v, "max", -1)) speed = 1; else if (cfg_same(v, "real", -1)) speed = 2; }
        else if (cfg_same(o, "finegrain_cpu_speed", -1)) speed = 3;
        else if (cfg_same(o, "cpu_multiplier", -1)) { c->mult = cfg_num(v); mult = 1; }
    }
    ULONG cur = c->m->cpu_cur;
    if (speed == 1) cfg_cpu(c->m, BMHD_CPU_RESTORE);
    else if (speed == 3) cfg_cpu(c->m, cfg_speed(4));
    else if (speed == 2 || (mult && (cur & 0xffff))) {
        /* a slower speed chosen in F11 is "real" already */
        if (!c->mult && (cur & 0xffff) && !(cur & BMHD_CPU_SAVED)) return;
        cfg_cpu(c->m, cfg_speed(c->mult));
    }
}

static LONG cfg_get(struct UaeCfg *c, ULONG index, char *out, ULONG size)
{
    static const char *const names[] = { "cpu_speed", "cpu_multiplier", "cachesize" };
    static const char mhz[10][3] = { "0", "21", "14", "11", "7", "14", "7", "4", "4", "2" };    /* cpu_speeds[] */
    ULONG cur = c->m->cpu_cur & 0xffff, n = 0;
    if (!c->asked) return 20;
    for (int i = 0; i < 3; i++) {
        if (!cfg_same(c->name, names[i], c->len) || (!c->joker && names[i][c->len]) || n++ != index) continue;
        const char *v = i == 0 ? (cur ? "real" : "max") : i == 1 ? mhz[cur < 10 ? cur : 0] : "16384";
        ULONG k = 0;
        if (c->joker) { for (const char *s = names[i]; *s && k + 1 < size; ) out[k++] = *s++; if (k + 1 < size) out[k++] = '='; }
        while (*v && k + 1 < size) out[k++] = *v++;
        out[k] = 0;
        return -1;
    }
    return index || c->joker ? 0 : 10;
}

/* a: the caller's stack behind its return address */
LONG uahi_demux(struct UaeCfg *c, const ULONG *a)
{
    if (a[0] != 82) return 0;                               /* UAE's answer to a number it does not know */
    char *out = (char *)a[4], w[40];
    const char *p = (const char *)a[2], *end;
    ULONG len = a[3], size = a[5];
    if (size >= 32768) return 0;
    if (out && size) out[0] = 0;
    if (a[1] != 0xffffffffu) return out && size ? cfg_get(c, a[1], out, size) : 0;
    if (!p) return 0;
    if (!len) while (len < 10000 && p[len]) len++;
    if (len > 10000) return 10;
    end = p + len;
    const char *q = p;
    int n = cfg_word(&q, end, c->name);
    if (n && cfg_word(&q, end, w)) { c->asked = 0; cfg_set(c, p, end); return 0; }
    c->len = 0; while (c->name[c->len]) c->len++;
    c->joker = !c->len || c->name[c->len - 1] == '*';       /* nothing, or cpu*: a list, name=value */
    if (c->joker && c->len) c->len--;
    c->asked = 1;
    return -1;
}
