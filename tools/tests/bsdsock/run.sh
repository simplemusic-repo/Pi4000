#!/bin/sh
# Pi4000: bsdsocket.library (68k, tools/bmhd/bsdsock.c) on Musashi, against the
# kernel's sockets (bm_sock.c) on the real lwIP.
# Needs gcc, m68k-linux-gnu-*, git.
set -e
here=$(cd "$(dirname "$0")" && pwd)
top=$here/../../..
w=${TMPDIR:-/tmp}/pi4000-bsdsock
rm -rf "$w"; mkdir -p "$w/lwip/arch"
m=${TMPDIR:-/tmp}/pi4000-m68k
mkdir -p "$m"
[ -d "$m/musashi" ] || git clone -q --depth 1 https://github.com/kstenerud/Musashi "$m/musashi"
if [ ! -f "$m/musashi/m68kops.c" ]; then (cd "$m/musashi" && gcc -o m68kmake m68kmake.c && ./m68kmake . m68k_in.c >/dev/null); fi
(cd "$top/tools/bmhd" && ./build.sh >/dev/null)
sed 's/^\(\s*\)\. = 0;/\1. = 0x100000;/' "$top/tools/bmhd/bmhd.ld" > "$w/bench.ld"
b=$top/tools/bmhd/build
m68k-linux-gnu-ld -q -T "$w/bench.ld" -o "$w/bmhd.elf" "$b/stubs.o" "$b/bmhd.o" "$b/rtg_stubs.o" "$b/rtg.o" "$b/net_stubs.o" "$b/net.o" "$b/ahi_stubs.o" "$b/ahi.o" "$b/bsdsock_stubs.o" "$b/bsdsock.o" "$b/odfs.o" 2>/dev/null
m68k-linux-gnu-objcopy -O binary "$w/bmhd.elf" "$w/bmhd.bin"
m68k-linux-gnu-nm "$w/bmhd.elf" > "$w/bmhd.sym"
cp "$top/machine/arm/ext/lwip/port/lwipopts.h" "$w/lwip/"
cat > "$w/lwip/arch/cc.h" <<'X'
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#define LWIP_PLATFORM_DIAG(x) do { printf x; } while (0)
#define LWIP_PLATFORM_ASSERT(x) do { puts(x); abort(); } while (0)
#define LWIP_RAND() ((u32_t)rand())
X
printf '#include <stdio.h>\n#include <stdlib.h>\n' > "$w/lwip/support.h"
printf '#include <stdlib.h>\n#define tlsf 0\n#define tlsf_malloc(t,n) malloc(n)\n#define tlsf_free(t,p) free(p)\n' > "$w/lwip/tlsf.h"
M=$m/musashi; L=$top/machine/arm/ext/lwip/src
gcc -std=gnu11 -O1 -g -w -DBM_SOCK_HOST_TEST -DM68K_ILLG_HAS_CALLBACK=M68K_OPT_ON -I"$w/lwip" -I"$L/include" -I"$M" -I"$top/machine/arm" -o "$w/bsd_bench" \
    "$here/bsd_bench.c" "$L"/core/*.c "$L"/core/ipv4/*.c "$L/netif/ethernet.c" "$M/m68kcpu.c" "$M/m68kops.c" "$M/m68kdasm.c" "$M/softfloat/softfloat.c" -lm
"$w/bsd_bench" "$w/bmhd.bin" "$w/bmhd.sym"
