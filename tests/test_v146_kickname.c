/* Pi4000: which ROM a kickstart_rom_file value means (machine/arm/frf_kickname.h).
 * kick40068.A1200 and kick40068.A4000 differ only behind the dot: the setting
 * must find its own file, whatever the order on the card.
 * cc -std=c11 -Wall -Wextra -Werror tests/test_v146_kickname.c -o /tmp/t && /tmp/t
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include "../machine/arm/frf_kickname.h"

static const char *const *list;
static const char *name(int i) { return list[i]; }
static int fails;

static void check(const char *val, const char *const *l, int n, int want)
{
    list = l;
    int got = kickname_find(val, name, n);
    if (got != want) { printf("FAIL \"%s\": %d, expected %d\n", val, got, want); fails++; }
}

int main(void)
{
    static const char *const a[] = { "aros-rom.bin", "kick40068.A1200", "kick40068.A4000", "kick31.rom" };
    static const char *const b[] = { "kick40068.A4000", "kick40068.A1200" };
    static const char *const c[] = { "kick40068-A1200.rom", "kick40068-A4000.rom" };

    /* the fault: the full name decides, in both orders */
    check("kick40068.A4000", a, 4, 2);
    check("kick40068.A1200", a, 4, 1);
    check("kick40068.A4000", b, 2, 0);
    check("kick40068.A1200", b, 2, 1);
    check("KICK40068.a4000", a, 4, 2);
    check("C:\\Amiga\\roms\\kick40068.A4000", a, 4, 2);
    check("/home/x/roms/kick40068.A4000", a, 4, 2);
    check("kick40068-A4000.rom", c, 2, 1);

    /* as before: without the ending, or with another one, the first of that name */
    check("kick31", a, 4, 3);
    check("kick31.bin", a, 4, 3);
    check("kick40068", a, 4, 1);

    /* not there */
    check("kick13.rom", a, 4, -1);
    check("kick40068.A4000", c, 2, -1);
    check("kick31.rom", a, 0, -1);

    puts(fails ? "FAILED" : "PASSED");
    return fails != 0;
}
