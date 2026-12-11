#!/bin/sh
# Pi4000: F11 menu preview (PNG) without hardware. Needs aarch64-linux-gnu-gcc,
# qemu-aarch64 and a kernel build (for the compile flags), python3-PIL.
set -e
here=$(cd "$(dirname "$0")" && pwd); root=$here/../../..
fl=$(find "$root/work/build" -name flags.make | head -1)
D=$(grep -h C_DEFINES "$fl" | cut -d= -f2-); I=$(grep -h C_INCLUDES "$fl" | cut -d= -f2-)
w=${TMPDIR:-/tmp}/pi4000-osd; mkdir -p "$w"; cd "$w"
aarch64-linux-gnu-gcc -O0 -w -c $D $I "$here/osd_preview.c" -o main.o
aarch64-linux-gnu-nm -u main.o | awk '{print $2}' | grep -v '^__\|^str\|^mem\|^printf\|^fopen\|^fclose\|^fputc\|^fprintf\|^atoi\|^getenv' > undef.txt
aarch64-linux-gnu-objdump -r main.o | awk '/CALL26|JUMP26/ {print $3}' | sed 's/[+-].*//' | sort -u > calls.txt
python3 - <<'PY'
u=open('undef.txt').read().split(); c=set(open('calls.txt').read().split())
open('stubs.c','w').write('\n'.join(['long %s(void){return 0;}'%s if s in c else 'long %s[512];'%s for s in u])+'\n')
PY
aarch64-linux-gnu-gcc -O0 -w -c stubs.c -o stubs.o && aarch64-linux-gnu-gcc -static -o osd main.o stubs.o
qemu-aarch64 ./osd ${OSD_LANG:-1} 1 6 2 top.ppm; qemu-aarch64 ./osd ${OSD_LANG:-1} 1 2 3 display.ppm; qemu-aarch64 ./osd ${OSD_LANG:-1} 0 3 0 drives.ppm; qemu-aarch64 ./osd ${OSD_LANG:-1} 9 0 3 floppy.ppm; qemu-aarch64 ./osd ${OSD_LANG:-1} 8 0 0 welcome.ppm; qemu-aarch64 ./osd ${OSD_LANG:-1} 7 0 0 help0.ppm; qemu-aarch64 ./osd ${OSD_LANG:-1} 7 1 0 help1.ppm; qemu-aarch64 ./osd ${OSD_LANG:-1} 7 2 0 help2.ppm; qemu-aarch64 ./osd ${OSD_LANG:-1} 0 13 0 helprow.ppm; qemu-aarch64 ./osd ${OSD_LANG:-1} 10 0 0 off.ppm; qemu-aarch64 ./osd ${OSD_LANG:-1} 1 9 1 wlan.ppm; qemu-aarch64 ./osd ${OSD_LANG:-1} 11 0 1 wlanlist.ppm; qemu-aarch64 ./osd ${OSD_LANG:-1} 12 0 0 wlanpw.ppm
python3 -c "
from PIL import Image
for n in ['top','display','drives','floppy','welcome','help0','help1','help2','helprow','off','wlan','wlanlist','wlanpw']: Image.open(n+'.ppm').save(n+'.png')"
echo "$w/top.png $w/display.png $w/drives.png $w/floppy.png"
