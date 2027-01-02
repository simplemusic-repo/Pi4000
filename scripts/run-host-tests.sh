#!/usr/bin/env bash
# Pi4000: the tests that run on the PC (tests/*.c and the FAT/exFAT writer).
# They check logic only - nothing here replaces a test on a real Pi.
#
#   scripts/run-host-tests.sh          all of them
#
# Needs: gcc; parted, mtools, dosfstools, exfatprogs, python3 for FAT/exFAT.
# Exit code 0 when everything passes, known failures aside.

set -uo pipefail
cd "$(dirname "$0")/.."
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT

INC="-Imachine/arm -Imachine/core/include -Imachine/core/src
     -Imachine/Emu68/src/frf_usb -Imachine/Emu68/src/frf_usb/native"
CORE=$(ls machine/core/src/*.c)
CORE_NO_AUDIO=$(ls machine/core/src/*.c | grep -v '/audio\.c$')
CORE_NO_CUSTOM=$(ls machine/core/src/*.c | grep -v "/custom\\.c\$")

# expects DF2 to be absent; since then four floppy drives are the default
KNOWN_FAIL="test_rc13_drive_id"

pass=0; fail=0; known=0
result() {   # name, exit code, output file
    if [[ $2 == 0 ]]; then echo "pass   $1"; pass=$((pass + 1))
    elif [[ " $KNOWN_FAIL " == *" $1 "* ]]; then echo "known  $1 (fails, see this script)"; known=$((known + 1))
    else echo "FAIL   $1"; tail -5 "$3" | sed 's/^/         /'; fail=$((fail + 1)); fi
}

for src in tests/*.c; do
    name=$(basename "$src" .c)
    extra=""
    case "$name" in
        test_pi4_gpio_port1) extra="-pthread" ;;
        test_pi4_usb_pad|test_usb_pad_dragonrise) extra="machine/Emu68/src/frf_usb/tinyusb/frf_r19_hid_descriptor.c" ;;
        test_frf_guest_reset_keys)
            echo "int bm_kbjoy_layout; volatile int bm_rctrl_ramiga;" > "$T/stub.c"
            extra="machine/Emu68/src/frf_usb/native/frf_native_keyboard.c $T/stub.c" ;;
        test_pi3_v1124_clock) extra=$CORE_NO_AUDIO ;;
        test_pi4_r147_paula_irq) extra=$CORE_NO_CUSTOM ;;      # it includes custom.c itself
        test_pi4_r148_beam|test_pi4_r151a_core_state|test_pi4_r151d_roundtrip|\
        test_pi4_r152a_live_roundtrip|test_pi4_r152b_chip_guard) extra=$CORE ;;
        test_ipf|test_rc11_floppy_swap) extra=machine/core/src/disk.c ;;
        test_lang) extra="-DROOT=\"$PWD\"" ;;                                    # it reads image/lang/fr.txt
        test_gw|test_db) extra="-DFRF_VIRTUAL_AGA=1 machine/core/src/disk.c" ;;
        test_swap_memory)                                                       # with Emu68's real allocator
            sed '/^#include "support.h"/d; /^#include "spinlock.h"/d; s/asm volatile("wfe")/abort()/' machine/Emu68/src/tlsf.c > "$T/tlsf_host.c"
            sed -n '/^int aga_disk_insert_image/,/^}/p' machine/arm/aga_glue.c > "$T/insert_image.h"
            cp machine/Emu68/include/tlsf.h "$T/"; extra="-I$T" ;;
        test_disk_memory)                                                       # the kernel's real calloc() and free()
            sed '/^#include "support.h"/d; /^#include "spinlock.h"/d; s/asm volatile("wfe")/abort()/' machine/Emu68/src/tlsf.c > "$T/tlsf_host.c"
            sed -n '/^void \*calloc(/,/^}/p; /^void free(/,/^}/p' machine/arm/aga_glue.c > "$T/shims.h"
            cp machine/Emu68/include/tlsf.h "$T/"; extra="-I$T" ;;
        test_shot_memory)                                                       # the real screenshot code
            sed -n '/^static int shot_rtg, /,/^\/\* core 3, aga_video_present/p' machine/arm/aga_hvs.c | sed '$d; /extern void \*tlsf/d' > "$T/shot_grab.h"
            sed '/^#include <support.h>/d; /^#include <tlsf.h>/d; /^#include "libdeflate.h"/d' machine/arm/bm_shot.c > "$T/bm_shot_host.c"
            extra="-I$T" ;;
        test_chd)                                                               # the real CD drive and libchdr, every way of packing
            sed 's/__asm__ volatile(/ASMSTUB(/' machine/arm/bm_cd.c > "$T/bm_cd_host.c"
            L=machine/arm/ext/libchdr
            extra="-w -DROOT=\"$PWD\" -DBM_FAT_HOST_TEST -DBM_CHD_HOST_TEST -DASMSTUB(...)=((void)0) -DDR_FLAC_NO_SIMD -DZSTD_DISABLE_ASM=1 -Itools/tests/stub -I$T"
            for f in machine/arm/bm_chd.c $L/src/*.c $L/deps/lzma-26.02/src/LzmaDec.c $L/deps/zstd-1.6.0/zstddeclib.c; do
                gcc -O1 -w -DBM_CHD_HOST_TEST -DDR_FLAC_NO_SIMD -DZSTD_DISABLE_ASM=1 -Imachine/arm -include machine/arm/bm_chd_port.h -c -o "$T/chd_$(basename "$f" .c).o" "$f"
            done
            extra="$extra machine/arm/bm_inflate.c $(ls "$T"/chd_*.o | tr '\n' ' ')" ;;
        test_v167_floppysnd) extra="-DFRF_VIRTUAL_AGA=1 machine/core/src/disk.c" ;;
        test_v168_cd32pad|test_v170_padset)                                     # with the real button mapping of bm_cfg.c
            sed 's/__asm__ volatile(/ASMSTUB(/g' machine/arm/bm_cfg.c > "$T/bm_cfg_host.c"
            extra="-DBM_CFG_HOST_TEST -DBM_FAT_HOST_TEST -DASMSTUB(...)=((void)0) -Itools/tests/stub -ffunction-sections -fdata-sections -Wl,--gc-sections $T/bm_cfg_host.c" ;;
        test_v194_log)                                                          # the real bm_log_service, its card and clock made up
            sed 's/__asm__ volatile(/ASMSTUB(/g' machine/arm/bm_cfg.c > "$T/bm_cfg_host.c"
            { sed -n '/^volatile int bm_log_want/,/^int bm_osd_log/p' machine/arm/bm_log.c
              sed -n '/^static int log_force;/,/^\/\* v1.77: how long/p' machine/arm/bm_log.c | sed '$d'; } > "$T/log_part.h"
            extra="-DBM_CFG_HOST_TEST -DBM_FAT_HOST_TEST -DASMSTUB(...)=((void)0) -Itools/tests/stub -Imachine/arm -I$T -ffunction-sections -fdata-sections -Wl,--gc-sections" ;;
        test_many_drives)                                                        # the real menu (bm_cfg.c) and drives (bm_hd.c)
            for f in bm_cfg bm_hd; do sed 's/__asm__ volatile(/ASMSTUB(/g' machine/arm/$f.c > "$T/${f}_host.c"; done
            extra="-DBM_CFG_HOST_TEST -DBM_FAT_HOST_TEST -DASMSTUB(...)=((void)0) -Itools/tests/stub -Imachine/arm -I$T -ffunction-sections -fdata-sections -Wl,--gc-sections $T/bm_hd_host.c" ;;
        test_v171_padrows|test_v176_padprof|test_v177_quick|test_v179_kbjoy|test_long_names|test_usbown|test_lang_cfg|test_configs)                                                      # its bm-amiga.ini side too
            sed 's/__asm__ volatile(/ASMSTUB(/g' machine/arm/bm_cfg.c > "$T/bm_cfg_host.c"
            extra="-DBM_CFG_HOST_TEST -DBM_FAT_HOST_TEST -DASMSTUB(...)=((void)0) -Itools/tests/stub -Imachine/arm -I$T -ffunction-sections -fdata-sections -Wl,--gc-sections -DROOT=\"$PWD\"" ;;
        test_pi3_usbown)                                                        # the Pi 3's real USB stack, its controller, hubs and devices made up
            U=machine/Emu68/third_party/tinyusb/src; F=machine/Emu68/src/frf_usb/tinyusb
            echo "_Bool frf_tusb_cdc_wanted(unsigned short vid, unsigned short pid) { return 1; }" > "$T/stub.c"   # takes every serial device it is shown
            extra="$T/stub.c -DFRF_USB_TINYUSB=1 -I$F -I$U $F/frf_usb_own.c $F/frf_usb_relay.c $U/tusb.c $U/common/tusb_fifo.c $U/host/usbh.c $U/host/hub.c
                   $U/class/hid/hid_host.c $U/class/msc/msc_host.c $U/class/midi/midi_host.c $U/class/audio/audio_host.c $U/class/cdc/cdc_host.c" ;;
        test_pi3_cancel)                                                        # the Pi 3's real controller driver, its registers a piece of memory
            U=machine/Emu68/third_party/tinyusb/src
            sed 's/\([a-z0-9]*->[^ ]*hcint\)  *= \(.*\);/w1c(\&\1, \2);/' $U/portable/synopsys/dwc2/hcd_dwc2.c > "$T/hcd_dwc2_host.c"
            extra="-DFRF_USB_TINYUSB=1 -I$T -Imachine/Emu68/src/frf_usb/tinyusb -I$U -I$U/portable/synopsys/dwc2" ;;
        test_v181_copskip|test_v181_copblit|test_v182_blitbeam|test_v186_planes) extra="-DFRF_VIRTUAL_AGA=1 $CORE" ;;
        test_bt_pi500)                                                          # the same as the Pi 500 kernel has it, its UART a piece of memory
            sed 's/__asm__ volatile(/ASMSTUB(/g' machine/arm/pi500_btuart.h > "$T/pi500_btuart.h"
            sed 's/__asm__ volatile(/ASMSTUB(/g; s/^static uint64_t now_ms(void)$/static uint64_t now_ms_real(void)/; s/^static void spin_us(uint32_t us)$/static void spin_us_real(uint32_t us)/; s/^static int tx(const uint8_t \*b, int n)$/static int tx_real(const uint8_t *b, int n)/' machine/arm/bm_bt.c > "$T/bm_bt_host.c"
            extra="-DAGA_PI5 -DASMSTUB(...)=((void)0) -DBM_FAT_HOST_TEST -Itools/tests/stub -Imachine/arm -I$T -ffunction-sections -fdata-sections -Wl,--gc-sections machine/arm/bm_crypto.c" ;;
        test_v180_btpad|test_v183_btpair|test_v185_btle|test_bt_*)                                                        # the real bm_bt.c, its radio and its clock made up
            sed 's/__asm__ volatile(/ASMSTUB(/g; s/^static uint64_t now_ms(void)$/static uint64_t now_ms_real(void)/; s/^static int tx(const uint8_t \*b, int n)$/static int tx_real(const uint8_t *b, int n)/' machine/arm/bm_bt.c > "$T/bm_bt_host.c"
            extra="-DASMSTUB(...)=((void)0) -DBM_FAT_HOST_TEST -Itools/tests/stub -Imachine/arm -I$T -ffunction-sections -fdata-sections -Wl,--gc-sections machine/arm/bm_crypto.c" ;;
        test_v187_wlanhang|test_v195_meanwhile|test_wlan_memory)                                                     # the real bm_wlan.c, its bus and its clock made up
            sed 's/__asm__ volatile(/ASMSTUB(/g; /^#include <support.h>/d; s/^static uint64_t us_now(void)$/static uint64_t us_now_real(void)/; s/^static int cmd53(int fn, int write, uint32_t addr, int incr, uint8_t \*buf, uint32_t len)$/static int cmd53_real(int fn, int write, uint32_t addr, int incr, uint8_t *buf, uint32_t len)/; s/^static int cmd52(int fn, int write, uint32_t addr, uint8_t in, uint8_t \*out)$/static int cmd52_real(int fn, int write, uint32_t addr, uint8_t in, uint8_t *out)/' machine/arm/bm_wlan.c > "$T/bm_wlan_host.c"
            extra="-DASMSTUB(...)=((void)0) -DBM_FAT_HOST_TEST -Itools/tests/stub -Imachine/arm -I$T -ffunction-sections -fdata-sections -Wl,--gc-sections machine/arm/bm_crypto.c" ;;
        test_sd_hung)                                                           # the real bm_sd.c and bm_sd_emmc2.h (Pi 4)
            sed '/^#include <support.h>/d; s/^    uint64_t t0;$/    uint64_t t0 = 0;/; s/^    uint64_t t1, fq;/    uint64_t t1 = 0, fq = 1;/; s/__asm__ volatile(/ASMSTUB(/g' machine/arm/bm_sd.c > "$T/bm_sd_host.c"
            sed 's/^    uint64_t c, f;$/    uint64_t c = fake_now(), f = 1000000;/; s/= \*(volatile uint32_t \*)(EMMC2 + off);/= fake_rd(off);/; s/^    \*(volatile uint32_t \*)(EMMC2 + off) = v;/    fake_wr(off, v);/; s/\*p++ = \*(volatile uint32_t \*)(EMMC2 + E_DATA);/*p++ = fake_in();/; s/\*(volatile uint32_t \*)(EMMC2 + E_DATA) = \*p++;/fake_out(*p++);/; s/__asm__ volatile(/ASMSTUB(/g' machine/arm/bm_sd_emmc2.h > "$T/bm_sd_emmc2.h"
            extra="-DASMSTUB(...)=((void)0) -I$T -Imachine/arm" ;;
        test_v188_sd_again)                                                     # the real bm_sd.c (Pi 3), its controller, card and clock made up
            sed '/^#include <support.h>/d; s/\*(volatile uint32_t \*)(SDHOST + SDDATA) = v;/fake_out(v);/; s/return \*(volatile uint32_t \*)(SDHOST + SDDATA);/return fake_in();/; s/= \*(volatile uint32_t \*)(SDHOST + off);/= fake_rd(off);/; s/^    \*(volatile uint32_t \*)(SDHOST + off) = v;/    fake_wr(off, v);/; s/= \*(volatile uint32_t \*)(GPIO_BASE + off);/= 0;/; s/^    \*(volatile uint32_t \*)(GPIO_BASE + off) = v;/    (void)off;/; s/^    uint64_t c, f;$/    uint64_t c = fake_now(), f = 1000000;/; s/^    uint64_t t0;$/    uint64_t t0 = 0;/; s/^    uint64_t t1, fq;/    uint64_t t1 = 0, fq = 1;/; s/__asm__ volatile(/ASMSTUB(/g' machine/arm/bm_sd.c > "$T/bm_sd_host.c"
            extra="-DASMSTUB(...)=((void)0) -DAGA_PI3 -Imachine/arm -I$T" ;;
        test_v191_z2ram)                                                        # the real cache.c of Emu68
            sed '/^#include "/d' machine/Emu68/src/cache.c > "$T/cache_host.c"
            extra="-DAGA_PISTORM -I$T" ;;
        test_ahi_port)                                                          # the real ring check of aga_hdmi.c
            sed -n '/^void aga_hdmi_ahi_nibble/p; /^static int ahi_mapped/,/^}/p; /^void aga_hdmi_ahi(int on)/,/^}/p' machine/arm/aga_hdmi.c |
                sed 's/__asm__ volatile("sev");//' > "$T/ahi_ring_host.c"
            extra="-I$T" ;;
        test_fakeid)                                                            # the real frf_fakeid.c
            sed '/^#include </d' machine/Emu68/src/boards/frf_fakeid.c > "$T/frf_fakeid_host.c"
            extra="-I$T" ;;
        test_lan)                                                               # the real bm_net.c and lwIP
            L=machine/arm/ext/lwip/src; mkdir -p "$T/lwip/arch"; cp machine/arm/ext/lwip/port/lwipopts.h "$T/lwip/"
            printf '#include <stdint.h>\n#include <stdio.h>\n#include <stdlib.h>\n#define LWIP_PLATFORM_DIAG(x) do { printf x; } while (0)\n#define LWIP_PLATFORM_ASSERT(x) do { puts(x); abort(); } while (0)\n#define LWIP_RAND() ((u32_t)rand())\n' > "$T/lwip/arch/cc.h"
            printf '#include <stdio.h>\n#include <stdlib.h>\n' > "$T/lwip/support.h"
            printf '#include <stdlib.h>\n#define tlsf 0\n#define tlsf_malloc(t,n) malloc(n)\n#define tlsf_free(t,p) free(p)\n' > "$T/lwip/tlsf.h"
            extra="-DBM_NET_HOST_TEST -DBM_FAT_HOST_TEST -DBM_LAN_GENET -I$T/lwip -I$L/include -ffunction-sections -fdata-sections -Wl,--gc-sections machine/arm/bm_fat.c $(ls $L/core/*.c $L/core/ipv4/*.c $L/netif/ethernet.c $L/apps/mdns/*.c $L/apps/netbiosns/*.c $L/apps/sntp/*.c | tr '\n' ' ')" ;;
        test_um_board)                                                          # the real frf_usb_mass_board.c, as in the Pi 3 kernel
            sed '/^#include <\(boards\|tlsf\|mmu\|A64\|support\).h>/d; s/__asm__ volatile(/ASMSTUB(/' machine/Emu68/src/frf_usb/frf_usb_mass_board.c > "$T/frf_usb_mass_board_host.c"
            extra="-DFRF_USB_TINYUSB=1 -DASMSTUB(...)=((void)0) -I$T" ;;
        test_v185_lecrypt) extra="-Imachine/arm machine/arm/bm_crypto.c" ;;
        test_p256sig) extra="-Imachine/arm machine/arm/bm_crypto.c" ;;
        test_v184_waitnet)                                                      # the real bm_anet.c
            sed 's/__asm__ volatile(/ASMSTUB(/' machine/arm/bm_anet.c > "$T/bm_anet_host.c"
            sed -n '/^static int net_booted;/,/^}/p' machine/arm/bm_net.c > "$T/undecided.h"
            extra="-DBM_ANET_HOST_TEST -DASMSTUB(...)=((void)0) -Itools/tests/net -Imachine/arm -I$T" ;;
        test_rc13_drive_id) extra="-DFRF_VIRTUAL_AGA=1 machine/core/src/disk.c" ;;
    esac
    case "$name" in test_chd|test_configs|test_long_names|test_many_drives) extra="$extra tools/tests/stub/no_usb.c" ;; esac   # v2.05
    if [[ "$name" == test_long_names ]]; then
        extra="$extra -DTEST_ZIP_FIXTURE machine/arm/bm_inflate.c"
        sed -n '/^static int flp_drive,/,/^static void flp_enter(void)/p' machine/arm/aga_hvs.c | sed '$d' > "$T/flp_menu_host.h"
        python3 - "$T" <<'PYZIP'
from pathlib import Path
import sys, zipfile
root = Path(sys.argv[1])
with zipfile.ZipFile(root / "a.zip", "w") as z:
    z.writestr("__MACOSX/._A.adf", b"metadata")
    z.writestr("A.adf", b"A" * 901120)
with zipfile.ZipFile(root / "b.ZIP", "w", zipfile.ZIP_DEFLATED) as z:
    for name in ("A", "B"):
        z.writestr("disks/" + name + ".adf", name.encode() * 901120)
bad = bytearray((root / "a.zip").read_bytes())
bad[1024] ^= 1
(root / "c.zip").write_bytes(bad)
PYZIP
    fi
    # shellcheck disable=SC2086
    if gcc -std=gnu11 -O1 -w $INC "$src" $extra -o "$T/t" -lm > "$T/out" 2>&1; then
        (cd "$T" && timeout 60 ./t > out 2>&1 < /dev/null); result "$name" $? "$T/out"
    else
        result "$name" 1 "$T/out"
    fi
done

for fs in fat32 exfat; do
    bash tools/tests/run_fat_test.sh $fs > "$T/out" 2>&1; result "fat_test $fs" $? "$T/out"
done
bash tools/tests/run_led_test.sh > "$T/out" 2>&1; result "led_test" $? "$T/out"   # v1.54: GPIO LEDs
sh tools/tests/keeppage/run.sh > "$T/out" 2>&1; result "keeppage" $? "$T/out"   # v1.56: NTSC on 50 Hz HDMI (#27)
sh tools/tests/usb/run.sh > "$T/out" 2>&1; result "usb" $? "$T/out"   # v1.57: USB sticks, USB0: (#34)
sh tools/tests/xhci/run.sh > "$T/out" 2>&1; result "xhci pads" $? "$T/out"   # v1.72: the USB driver with made-up controllers
bash tools/tests/fat_runs.sh > "$T/out" 2>&1; result "fat runs" $? "$T/out"            # v1.96: chains freed and read in runs
bash tools/tests/hdkeep/run.sh > "$T/out" 2>&1; result "hd keys" $? "$T/out"        # v1.98: more files than keys (#65)
EVERY=400 bash tools/tests/update/run.sh > "$T/out" 2>&1; result "update" $? "$T/out"   # v1.94: the update from the menu, with power cuts
if python3 -c 'import bumble' 2> /dev/null; then      # v1.85: Bluetooth LE against Google's Bluetooth (pip install bumble), two minutes
    sh tools/tests/btle/run.sh > "$T/out" 2>&1; result "btle" $? "$T/out"
fi

echo "$pass passed, $known known failure(s), $fail failed"
[[ $fail == 0 ]]
