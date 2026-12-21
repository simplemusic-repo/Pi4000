/* Pi4000: the geometry of hard disk images from 1 GiB up (machine/arm/frf_hdgeom.h).
 * A new disk gets fewer than 65536 cylinders; one that is formatted already
 * keeps its numbers, or its root block would not be found any more.
 * cc -std=c11 -Wall -Wextra -Werror tests/test_v146_hdgeom.c -o /tmp/t && /tmp/t
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <string.h>
#include "../machine/arm/frf_hdgeom.h"

struct disk { const char *first; uint32_t first_at, root1, root2; int broken, fail; };
static int fails;

static int rd(void *v, uint32_t n, uint8_t *b)
{
    struct disk *d = v;
    memset(b, 0, 512);
    if (d->fail) return -1;
    if (d->first && n == d->first_at) memcpy(b, d->first, 4);
    if (n && (n == d->root1 || n == d->root2)) {
        b[3] = 2; b[15] = 72; b[511] = 1;
        uint32_t s = 0u - (2u + 72u + 1u) + (d->broken ? 1u : 0u);
        b[20] = (uint8_t)(s >> 24); b[21] = (uint8_t)(s >> 16); b[22] = (uint8_t)(s >> 8); b[23] = (uint8_t)s;
    }
    return 0;
}
static void check(const char *what, uint32_t blocks, struct disk d, uint32_t want)
{
    uint32_t got = hdgeom_surfaces(blocks, 2, rd, &d);
    if (got != want) { printf("FAIL %s: %u, expected %u\n", what, got, want); fails++; }
}
#define MB(n) ((uint32_t)(n) * 2048u)

int main(void)
{
    struct disk empty = { 0 };
    /* the menu's sizes: only 2000 MB is concerned */
    check("50 MB", MB(50), empty, 0);
    check("1000 MB", MB(1000), empty, 0);
    check("2000 MB", MB(2000), empty, 2);
    /* the limits */
    check("65535 cylinders", 65535u * 32u + 31u, empty, 0);
    check("65536 cylinders", 65536u * 32u, empty, 2);
    check("4 GiB", 8388608u, empty, 8);
    check("over 4 GiB", 8388609u, empty, 0);
    for (uint32_t b = 65536u * 32u; b <= 8388608u; b += 99991u) {
        uint32_t s = hdgeom_surfaces(b, 2, rd, &empty);
        if (!s || b / (32u * s) > 65535u) { printf("FAIL %u blocks: %u surfaces\n", b, s); fails++; }
    }
    /* formatted: the 2 GB disk of the Pi 500 test, root block at 999424 */
    check("old, 1 GB used", MB(2000), (struct disk){ .first = "DOS\3", .root1 = 999424 }, 0);
    check("new, all used", MB(2000), (struct disk){ .first = "DOS\3", .root1 = 2048000 }, 2);
    check("new, an older root left over", MB(2000), (struct disk){ .first = "DOS\3", .root1 = 2048000, .root2 = 999424 }, 2);
    check("empty, an older root left over", MB(2000), (struct disk){ .root1 = 999424 }, 2);
    check("root with a wrong sum", MB(2000), (struct disk){ .first = "DOS\3", .root1 = 2048000, .broken = 1 }, 0);
    check("formatted, no root", MB(2000), (struct disk){ .first = "DOS\3" }, 0);
    /* size not a multiple of the new cylinder, formatted in full with the old one */
    check("root elsewhere", MB(2000) + 32u, (struct disk){ .first = "DOS\3", .root1 = 2048016 }, 0);
    /* others */
    check("partition table", MB(2000), (struct disk){ .first = "RDSK" }, 0);
    check("partition table in block 3", MB(2000), (struct disk){ .first = "RDSK", .first_at = 3 }, 0);
    check("another file system", MB(2000), (struct disk){ .first = "SFS" }, 0);
    check("cannot be read", MB(2000), (struct disk){ .fail = 1 }, 0);
    puts(fails ? "FAILED" : "PASSED");
    return fails != 0;
}
