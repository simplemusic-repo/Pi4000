/* fpstate: does FSAVE report an unused FPU, and does every used register survive? Exit 0 = all good.
 * Runs in the Amiga's Shell, about 10 s. Build:
 * m68k-amigaos-gcc -m68040 -m68881 -Os -noixemul -Wno-misleading-indentation -o fpstate fpstate.c */
#include <exec/types.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <dos/dostags.h>
#include <stdio.h>
static ULONG null0 = 0; static int good, bad;
static void is(const char *n, ULONG got, ULONG want) { if (got == want) good++; else { bad++; printf("BAD   %s: %08lx, not %08lx\n", n, (unsigned long)got, (unsigned long)want); } }
#define RESET "frestore %1\n\t"
#define T(name, code, want) { ULONG f = 0x12345678; Forbid(); __asm__ volatile(RESET code "\n\tfsave %0\n\tfrestore %1" : "=m"(f) : "m"(null0) : "d0", "cc"); Permit(); is(name, f, want); }
#define U 0x41000000
/* the same with the instructions in different translated blocks */
#define T2(name, code, want) T(name " (2 blocks)", code "\n\tbra.s 1f\n\tnop\n1:", want)
#define BOTH(n, c, w) T(n, c, w) T2(n, c, w)
static volatile ULONG stop, rounds[2], wrong[2]; static volatile int ends;
static void work(int me)
{   /* keeps values in the FPU over many task switches */
    while (!stop) { ULONG r; __asm__ volatile("fmove.l %1,%%fp2\n\tfmove.l %1,%%fp7\n\tmove.l #20000,%%d1\n2:\tsubq.l #1,%%d1\n\tbne.s 2b\n\tfadd.x %%fp7,%%fp2\n\tfmove.l %%fp2,%0" : "=d"(r) : "d"(1000 + me) : "d1", "cc", "fp2", "fp7"); if (r != 2 * (1000 + me)) wrong[me]++; rounds[me]++; }
    ends++;
}
static void w0(void) { work(0); } static void w1(void) { work(1); }
int main(void)
{
    ULONG a, b, i; char n[24];
    BOTH("reset", "", 0)
    BOTH("fp0", "fmove.l #1,%%fp0", U) BOTH("fp1", "fmove.l #1,%%fp1", U) BOTH("fp2", "fmove.l #1,%%fp2", U) BOTH("fp3", "fmove.l #1,%%fp3", U)
    BOTH("fp4", "fmove.l #1,%%fp4", U) BOTH("fp5", "fmove.l #1,%%fp5", U) BOTH("fp6", "fmove.l #1,%%fp6", U) BOTH("fp7", "fmove.l #1,%%fp7", U)
    BOTH("zero in fp3", "fmove.l #0,%%fp3", U)
    BOTH("fpcr", "fmove.l #0x10,%%fpcr", U) BOTH("fpsr", "fmove.l #0x08000000,%%fpsr", U) BOTH("fpiar", "fmove.l #0x1234,%%fpiar", U)
    BOTH("fabs", "fabs.x %%fp0", U)
    /* used, though every register still holds its reset value */
    BOTH("fnop", "fnop", U) BOTH("0 in fpcr", "fmove.l #0,%%fpcr", U) BOTH("fp0 to fp1", "fmove.x %%fp0,%%fp1", U)
    BOTH("fnop, then an IDLE frame back", "fnop\n\tfsave -(%%sp)\n\tfrestore %1\n\tfrestore (%%sp)+", U)
    BOTH("fnop, then reset", "fnop\n\tfrestore %1", 0) BOTH("fsave twice", "fsave -(%%sp)\n\tfrestore (%%sp)+", 0)
    /* only FPCR is changed, and the translator has few registers left in this block */
    BOTH("fpcr, few registers", "fmovem.x %%fp7,-(%%sp)\n\tfmovem.x (%%sp)+,%%fp7\n\tfmove.l #0x10,%%fpcr\n\taddq.l #1,%%d0", U)
    /* the condition codes stay; the push and pop forms move by 4 */
    Forbid(); __asm__ volatile("frestore %2\n\tmove.l %%sp,%1\n\tmove.w #0x1f,%%ccr\n\tfsave -(%%sp)\n\tmove.w %%ccr,%0\n\tsub.l %%sp,%1\n\tfrestore (%%sp)+" : "=&d"(a), "=&d"(b) : "m"(null0) : "cc"); Permit();
    is("condition codes", a & 0x1f, 0x1f); is("push size", b, 4);
    /* a NULL frame gives the reset state back */
    Forbid(); __asm__ volatile("fmove.l #5,%%fp4\n\tfmove.l #0x10,%%fpcr\n\tfrestore %1\n\tfmove.l %%fpcr,%0" : "=d"(a) : "m"(null0) : "cc"); Permit(); is("fpcr after NULL", a, 0);
    /* two tasks that use the FPU and this one, for 10 s */
    if (!CreateNewProcTags(NP_Entry, (ULONG)w0, NP_Name, (ULONG)"fp 0", TAG_DONE) || !CreateNewProcTags(NP_Entry, (ULONG)w1, NP_Name, (ULONG)"fp 1", TAG_DONE)) { printf("BAD   no processes\n"); return 10; }
    Delay(500); stop = 1; for (i = 0; i < 100 && ends < 2; i++) Delay(5); Delay(10);
    for (i = 0; i < 2; i++) { sprintf(n, "task %lu", (unsigned long)i); is(n, wrong[i], 0); is(n, rounds[i] > 100, 1); }
    printf("%lu and %lu rounds in two tasks\nfpstate: %d good, %d bad\n", (unsigned long)rounds[0], (unsigned long)rounds[1], good, bad);
    return bad ? 10 : 0;
}
