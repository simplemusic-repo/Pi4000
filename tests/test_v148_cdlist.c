/* Pi4000: which files the CD menu lists (machine/arm/frf_cdlist.h).
 * A .cue is a short text; with the size limit of the images it was left out
 * and its .bin listed in its place, without the audio tracks.
 * cc -std=c11 -Wall -Wextra -Werror tests/test_v148_cdlist.c -o /tmp/t && /tmp/t
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include "../machine/arm/frf_cdlist.h"

static int fails;
static void check(const char *name, uint64_t size, int want)
{
    int got = cdlist_takes(name, size);
    if (got != want) { printf("FAIL \"%s\" %llu: %d, expected %d\n", name, (unsigned long long)size, got, want); fails++; }
}

int main(void)
{
    /* the fault: TestB.cue of the test on the Pi 500 */
    check("TestB.cue", 135, 1);
    check("GAME.CUE", 70, 1);
    check("long.cue", 2047, 1);
    check("long.cue", 5000, 1);
    check("empty.cue", 0, 0);

    /* as before: an image has at least one sector */
    check("a.iso", 2048, 1);
    check("a.iso", 2047, 0);
    check("a.bin", 2352, 1);
    check("a.BIN", 100, 0);
    check("big.iso", 5000000000ull, 1);

    /* no discs */
    check("_info.txt", 192, 0);
    check("readme.txt", 9000, 0);
    check("._TestB.cue", 4096, 0);
    check(".cue", 135, 0);
    check("x.cue.txt", 135, 0);
    check("cue", 135, 0);

    puts(fails ? "FAILED" : "PASSED");
    return fails != 0;
}
