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
        test_pi4_usb_pad) extra="machine/Emu68/src/frf_usb/tinyusb/frf_r19_hid_descriptor.c" ;;
        test_frf_guest_reset_keys)
            echo "int bm_kbjoy_layout; volatile int bm_rctrl_ramiga;" > "$T/stub.c"
            extra="machine/Emu68/src/frf_usb/native/frf_native_keyboard.c $T/stub.c" ;;
        test_pi3_v1124_clock) extra=$CORE_NO_AUDIO ;;
        test_pi4_r147_paula_irq) extra=$CORE_NO_CUSTOM ;;      # it includes custom.c itself
        test_pi4_r148_beam|test_pi4_r151a_core_state|test_pi4_r151d_roundtrip|\
        test_pi4_r152a_live_roundtrip|test_pi4_r152b_chip_guard) extra=$CORE ;;
        test_rc11_floppy_swap) extra=machine/core/src/disk.c ;;
        test_v167_floppysnd) extra="-DFRF_VIRTUAL_AGA=1 machine/core/src/disk.c" ;;
        test_v168_cd32pad)                                     # with the real button mapping of bm_cfg.c
            sed 's/__asm__ volatile(/ASMSTUB(/g' machine/arm/bm_cfg.c > "$T/bm_cfg_host.c"
            extra="-DBM_CFG_HOST_TEST -DBM_FAT_HOST_TEST -DASMSTUB(...)=((void)0) -Itools/tests/stub -ffunction-sections -fdata-sections -Wl,--gc-sections $T/bm_cfg_host.c" ;;
        test_rc13_drive_id) extra="-DFRF_VIRTUAL_AGA=1 machine/core/src/disk.c" ;;
    esac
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

echo "$pass passed, $known known failure(s), $fail failed"
[[ $fail == 0 ]]
