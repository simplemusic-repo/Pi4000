/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <string.h>
#define CPUSPEED_HOST_TEST
#include "../tools/cpuspeed/cpuspeed.c"

int main(void)
{
    ULONG r;
#define CHECK(s,a,v) do { r = 0; assert(parse(s, strlen(s), &r) == a && r == (v)); } while (0)
    CHECK("", SET, 0);
    CHECK("A1200", SET, 8);
    CHECK("RESTORE\n", SET, BMHD_CPU_RESTORE);
    CHECK("chip=real", SET, BMHD_SET_REAL);
    CHECK("CHIP=FAST", SET, BMHD_SET_FAST);
    CHECK("A1200 CHIP=7MHz\n", SET, 8 | BMHD_SET_REAL);
    CHECK("chip=fast \"full\"\r\n", SET, 1 | BMHD_SET_FAST);
    CHECK("LIST", LIST, 0);
    CHECK("?", HELP, 0);
    CHECK("CHIP=real CHIP=fast", INVALID, 0);
    CHECK("CHIP=FAST RESTORE", INVALID, 0);
    CHECK("RESTORE CHIP=REAL", INVALID, 0);
    CHECK("A1200 A500", INVALID, 0);
    CHECK("A1200 CHIP=bad", INVALID, 0);
    CHECK("A1200 CHIP=FAST junk", INVALID, 0);
    CHECK("\"A500", INVALID, 0);
    return 0;
}
