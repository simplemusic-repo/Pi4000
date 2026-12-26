# Pi4000 – Changelog

Newest version at the top. Each section can be copied as it is into the text of a release.

## v1.69

- **Damaged files on the card fixed** (all models; found in a log of Munjetta, issue #36): when a file was emptied, replaced or deleted over the network share while Pi4000 or the Amiga was still writing it, the writing went on in the old place, which was free by then. The next new file on the card could get the same place, and both were damaged. It could happen to `amiga/sys/log.txt` when it was replaced over the share with the Pi running, and to files in a folder drive that the Amiga and a PC change at the same time. HDFs, ADFs and CDs in use were never affected: the share refuses changes to them. Now the file system looks up where a file is before every change. A `log.txt` damaged by an older version is repaired at the start. Checked on the PC with 57,500 random operations on 13 cards; not tested on real hardware yet.
- If you have replaced or emptied `log.txt` over the share with an older version: switch the Pi off, put the card into a computer and let it check the drive PI4000 once (Mac: Disk Utility, First Aid; Windows: drive Properties, Tools, Check).

## v1.68

- **The CD drive plays music** (all models; not tested on real hardware yet): the audio tracks of a `.cue`/`.bin` image are played, for CD players on the Workbench and for games that start their music with SCSI commands: play, pause, go on, stop, the position, and the volume a program sets. The music is mixed into the Amiga's sound on HDMI, USB sound and the headphone jack. **F11 → Sound → CD music**, 0 to 100 % in steps of 10, 100 % is the default. Programs can also read audio tracks as data. As in a real drive, reading data ends the music. While no CD plays, the Amiga's sound is the same as before. More in [docs/CDROM.md](CDROM.md).
- **CD32 pad** (all models; not tested on real hardware yet): a USB or Bluetooth controller can be the seven button pad of the CD32. Games that know that pad get all its buttons. **F11 → Controller → CD32 pad → On**; red is Fire, blue is Fire 2, and five rows appear for green, yellow, the two shoulder buttons and Play/Pause, each set like the other buttons. It is off by default, and then everything about controllers is as before. Games that do not know the pad see an ordinary two button joystick.
- **CD32 games: not tested.** I have no CD32 game, so I could not try any – neither the CD music nor the pad in one. CD32 games also need a CD32 emulation on the Amiga side, such as the one of IDEfix97, set to `bmhd.device` unit 4. Reports are welcome.
- **Pseudo stereo** (all models; not tested on real hardware yet): Paula plays two of its channels only on the left and two only on the right, which is tiring on headphones. Now each side can also get some of the other one, a few milliseconds late, like the stereo delay of WinUAE. **F11 → Sound → Pseudo stereo**, off to 100 % in steps of 10, and **Stereo delay**, 1 to 23 ms. Best with Stereo at "Amiga (100%)". Off is the default, and then the sound is the same as before; CD music and floppy sounds are not changed by it.

## v1.67

- **Floppy drive sounds** (all models): the steps of the head, the turning motor, and a disk going in or out can be heard, on HDMI, USB sound and the headphone jack. **F11 → Sound → Floppy sounds**, 0 to 100 % in steps of 10; 0 % is off and the default, Save keeps it. DF0 also clicks when it is empty, like a real Amiga; empty DF1–DF3 stay silent. They are built on a free recording of a real Amiga 600 by asie (CC0): the rattle of a seek and the disk going in and out come from it, the fuller single click and the motor are partly or fully calculated. At 0 % the Amiga's sound is the same as before.

## v1.66

- **`CPUSpeed` also sets the Chip RAM speed** (pull request #47 by mcgurk; all models): `CPUSpeed CHIP=REAL` (7 MHz, like an A4000) and `CPUSpeed CHIP=FAST` do from the Shell what F11 → System → Chip RAM speed does, also together with a CPU speed: `CPUSpeed A1200 CHIP=REAL`. Without arguments both are shown. `CPUSpeed RESTORE` brings both back; a setting changed in the F11 menu in the meantime stays. **9 Fingers by Spaceballs** ran without picture errors on a Pi 400 with `CPUSpeed A1200 CHIP=REAL`, given in the Shell before WHDLoad starts. The new `CPUSpeed` has to be copied to `C:` once more.

## v1.65

- **`CPUSpeed` is only done when the new speed really applies** (pull request #46 by mcgurk, tested on a Pi 400; all models): the command, also in WHDLoad start scripts, could return a moment before the CPU had taken over the new limit, so the next program started at the old speed. It now waits until the CPU has confirmed the change. A speed picked in the F11 menu in the meantime still wins.

## v1.64

- **Compute Module 4: USB sockets** (issue #45, thanks to theshinyknight; not tested on real hardware yet): keyboard, mouse and every other USB device were dead on a Compute Module 4. It has no VL805, the USB chip of the Pi 4 and 400, and Pi4000 only knew that one. It now uses the USB controller inside the BCM2711. That needs `otg_mode=1` in `config.txt`, which the new image has. After an update without flashing, add these two lines at the end of `config.txt` on the drive `PI4000-BOOT`: `[cm4]` and `otg_mode=1`. Carrier boards with a VL805 of their own, and all other models, work as before.
- **Display settings stay saved when the Amiga starts straight into an RTG screen** (issue #44, thanks to Munjetta; all models): the saved settings from F11 → Display (scale such as 16:9, size, scanlines, Monitor and the others) and the HDMI volume were only taken over when the first picture of the Amiga's own chipset appeared. If Workbench opens at once on a Picasso96 screen, there is no such picture: the menu showed the defaults again after every restart, and the next Save wrote them over the saved ones. They are now taken over with the first frame.
- **log.txt shows where a copy over the network waits** (issue #39; all models): while the Amiga moves data over the network, each second now has two more lines. They say how much went out and in, how much had to be sent again, how long the other side took to confirm and to answer, how long the Amiga took to fetch a packet and to send its next one, and how long packets waited for the WLAN chip. Only sizes and times are recorded, not the contents of files. The network itself works as before; this is to find the reason for slow copies to a NAS.

## v1.63

- **The CD drive CD0 reads again** (issue #43, thanks to VelocityNL for the log; all models): since v1.57 every read from a CD image failed, and `CD0:` said "no disk present" with any image. The place the USB stick `USB0:` got inside the hard disk code has the same number as the CD drive's unit, so the CD's requests went to the stick and were refused. Found with the log, reproduced and fixed on the PC; `tools/tests/usb/run.sh` now reads a CD image with and without a stick mounted.
- **WLAN: a quick restart connects at the first try again** (all models): Pi4000 now signs off from the access point before it restarts, before it switches off, and when WLAN is switched off in the menu. Until now it left without a word: the access point kept the old connection for some minutes, and the first key exchange of a start in that time ran out (in the log: `key exchange status 8 reason 15`, `join failed (108)`). It then connected at a later try, 24 s after the start instead of 17, sometimes about 40. The sign-off took 20 ms; if the chip does not answer, the restart goes on after 1.5 s at most. Tested on a Pi 500 on 5 GHz with one access point: with v1.60 all 9 starts within 4 minutes of the last connection failed at the first try, with this change 8 of 8 worked (six times "Restart", twice "Power off"). WLAN off and on in the menu works too. Not tried on a Pi 3, Zero 2 W, 4 or 400. After pulling the plug while it runs, the first try can still fail.
- **Raspberry Pi 500:** the network tests of 24 December are in [docs/PI500.md](PI500.md). With v1.60 the Amiga loads web pages, also after five Amiga resets and with "Own address", and copies of 700 MB came out identical both ways.

## v1.62

- **Network of the Amiga: incoming packets are reported at once** (issue #39, thanks to Munjetta for the logs; all models): the Amiga looked for new packets only once a frame, every 17 to 20 ms, so a copy to a network share stood still that long for each confirmation from the server. In the log it ran at a fixed pace of 24 blocks of 32 KB a second, about 750 KB/s, while the bus to the WLAN chip was only 10 % busy. The kernel now raises a level 2 interrupt for a new packet, as a network card does; the look once a frame stays as a safety net. One interrupt covers all packets that come together, and a game that has taken over the machine gets one at most. Tested with the real driver on the PC (`tools/tests/net/run.sh`, 61 checks), not yet on a Pi.
- **Copying in small pieces is faster** (issue #36, thanks to Munjetta for the logs; Pi 4, 400 and 500): some copy programs move 512 bytes at a time, and each piece was an SD card command of its own – about 800 reads and 800 writes a second, 400 KB/s, with the Amiga's CPU waiting for the card. Small reads that follow each other now fetch up to 32 KB ahead (folders, hard disk images, CD images, directories), and small writes to a hard disk image that follow each other go to the card together, 64 KB at most. In the test with the real card driver in QEMU a copy of 600 such pieces takes 13 reads and 8 writes instead of 600 each; how much faster it is on a Pi is still to be measured. Everything is written in the same order as before and waits 20 ms at most for more; restarting and switching off in the menu write it first. The Pi 3 and Zero 2 W are unchanged: their card driver moves one block per command.

## v1.61

- **USB controllers on the Pi 4 and 400** (pull request #42 by mcgurk): the Microsoft Xbox 360 Wireless Gaming Receiver (`045e:0719`, the controller on its first channel), devices with the wired Xbox 360 interface (`045e:028e`) and HID joysticks and gamepads that are a device of their own with one unnumbered report. Up to two at once, plugged in at any time; the first is on port 2, buttons and port as set in F11 → Controller. A GPIO joystick on the same port goes first. Until now only the Pi 3 and Zero 2 W took USB controllers. Tested by mcgurk on a Pi 400 with three devices, one at a time; two at once, a separate Pi 4 and pads behind a hub are not tried yet. Changed against the pull request: a device that does not confirm its configuration is still used, as before, and the log says when a device is left out.
- **HID joysticks whose axes know only -1, 0 and +1** (such as Arduino adapters) work on the Pi 3 and Zero 2 W too: their directions were never seen (pull request #42; tested on a Pi 400 and on the PC, not on a Pi 3).
- **The test of the Pi 500's USB driver builds again:** `scripts/test-pi500-usb-qemu.sh` did not copy the files that came with USB sticks in v1.57. Only the test changed, not the kernels. It passes in QEMU.
- **Building guide:** the address to clone from is this repository, and the number of PC tests is right again.
- **Removed:** `logo_aga_rgb.h.orig`, an old copy of the start picture that nothing used.
- **Raspberry Pi 500:** the test results of 23 December (USB stick, USB replugging, hard disk fix, v1.57 and v1.59) are in [docs/PI500.md](PI500.md).

## v1.60

- **"Software Failure, DH0" when writing to a hard disk image** (all models; pull request #41 by Paweł Lenart): copying a file to a hard disk image could stop the file system with error 80000004 or 8000000B, most often with a very big file on the disk. The hard disk driver did the whole transfer on the stack of the program that asked for it, and Kickstart 3.1's file system has only 512 bytes there. The driver now does the transfers in a task of its own, as other Amiga drivers do. It takes 28 bytes of the caller's stack instead of about 200. Tested by Paweł Lenart on a Pi 500 with Kickstart 3.1 and FFS (thousands of files, disk checked afterwards) and in QEMU, where v1.59 crashed with a 468 MB file on the disk and the new driver did not; not tried on a Pi 3 or 4 yet.

## v1.59

- **WLAN figures in the log** (issue #39: about 1 MB/s from the network share on a Pi 4, against 3–3.5 MB/s on a Pi 500): with `amiga/sys/log.txt` on, every second in which at least 64 KB go over WLAN gets a line with what went out and came in over the WLAN chip's bus, how long that took, how much of it was the copy through the controller's data port, and the single register commands between. With the SD card line it shows where a slow copy loses its time.
- **Drive figures in the log** (issue #36): with `amiga/sys/log.txt` on, every second with drive activity gets a line with what each drive (DH0–DH3, USB0) read and wrote, in how many requests and how long they took, and what the SD card itself did (commands, KB and milliseconds, reads and writes apart). It shows where the time goes when copying is slow.
- **WLAN after a quick restart** (issue #29, thanks to retromiga): the saved network (`amiga/dat/wlan.txt`) is now tried again by itself – after 5, 10, 20, then every 30 seconds – also when the attempt looked like a wrong password. After a quick restart the router can still hold the Pi's previous connection and let the key exchange run out; Pi4000 then showed "Wrong password?" and stopped trying, and only waiting a few minutes and restarting helped. A password typed in the menu is still not tried again when it looks wrong.
- **NTSC interlace on a PAL machine at full speed** (issue #27, thanks to Higgy69 for the logs): v1.56 stopped the Amiga from waiting for the 50 Hz screen, but an interlaced picture still waited - AmigaVision's NTSC menu (interlaced) ran at 50 frames instead of 59.3, the Amiga at 84 %, and its music crackled 3-4 times a second, while the same tune on the Workbench sounded clean. Now an interlaced frame the screen can't take is left out too; only while the F11 menu or a message is on screen does it still wait. Pi 4, 400 and 500.
- **F11 → Display → Monitor is saved** (issue #27, thanks to Higgy69): the temperature and frames display was forgotten at every restart and switched off at every Amiga reset. It is now saved with the other display settings (`bm_monitor` in `A4000.uae`) and stays on over a reset.

## v1.58

- **The Pi 400's own LED as the Amiga's power light** (pull request #40 by mcgurk): on a Pi 400 the built-in green light (GPIO 42) now shows the Amiga's power light out of the box – on while the Amiga runs, dimmed while the audio filter is off as on the real machine, off at the safe power-off. `led_disk=42` gives it to drive activity instead, `led_power=off` leaves it to the firmware, `led_power=10` uses an external LED. Other models are unchanged. Two LED settings on the same pin: power wins over drives, drives over WLAN, logged. Tested by mcgurk on a Pi 400; host tests for board revisions, GPIO banks, polarity, pin conflicts and the 250 Hz dimming.
- **Raster splits written by the CPU at the end of a line** (contributed by nobody, English Amiga Board): Lionheart's copper interrupt handler waits for the beam at h $D5 and then writes the bitplane pointers (BPLxPT) for the next band. On a 68000 those writes land after the line's last fetch block; with the JIT they came a few colour clocks earlier, inside it, and the last fetch and the modulo were added on top of the new pointer - cloud bands flashed, water tiles jumped. A CPU write (not the copper's) to BPLxPT inside the last fetch block now waits until that fetch has ended (`playfield.c`), and the power-saving batches no longer run the beam on while an interrupt is pending (`aga_glue.c`). It helps but does not cure everything in Lionheart. The log counts where in the line such writes land, and copper interrupts that found the previous one still pending; `aga.irqhold` on the command line (off, experimental) also stops the catch-up while an interrupt is pending. Same pixels as before on the chipset fuzz test (3000 random screens) and in the host tests.

## v1.57

- **USB sticks as the drive USB0:** (issue #34, Pi 4, 400 and 500): a FAT32 or exFAT stick shows on the Workbench as a drive of its own, named after the stick's label. Mounted and ejected in **F11 → Drives → USB stick**; with **USB automatic** on (`usbauto=on`) it is mounted as soon as it is plugged in. The menu warns in orange to eject a stick there before pulling it; a stick pulled anyway is let go of by itself, nothing hangs. Read-only for now, one stick at a time, also behind a hub. New: a USB mass storage driver (Bulk-Only Transport, `bm_msc.c`) in the Pi 4's own USB driver, a second FAT32/exFAT instance for the stick (`bm_fat_usb.c`, the card's FAT untouched) and a removable-media mode in the folder handler of `bmhd.device`. Tested on the PC (`tools/tests/usb/run.sh`: the transport against a simulated stick with stalls, phase errors and a pulled stick, 14 checks; USB0: against FAT32 and exFAT stick images - mount, read, eject, pull, change, auto mount, Amiga reset, 29 checks); not yet on a Pi.
- **Atari joysticks on the GPIO pins** (pull request #33 by mcgurk, Pi 4 and 400): one or two passive Commodore/Atari joysticks wired like BMC64's GPIO Config 1 (stick 1: GPIO 17, 18, 27, 22, 23; stick 2: 5, 6, 12, 13, 19), read on core 2 once a millisecond (`bm_gpio_joy.c`). Off unless `bm-amiga.ini` says `gpiojoy=1` (stick 1 on port 2) or `gpiojoy=2` (also stick 2 on port 1, shared with the USB mouse: the stick takes the port over, the mouse gets it back once the stick is neutral and the mouse moves or a button is pressed afresh - `bm_port1.h`). Off, no pin is touched and nothing changes. A Bluetooth controller sends nothing to a port with a GPIO stick; an LED set on a joystick pin is left off (logged). Changed against the pull request: switched on in the ini instead of always on in the Pi 4 kernel, one-stick mode, the LED check, the keyboard joystick left as set in F11, and a USB gamepad on port 1 can still work the F11 menu with port 1 shared. Tested on the PC (`tests/test_pi4_gpio_joy.c`, `_joy_one.c`, `_port1.c`: all 1,024 pin combinations, off, one stick, LED check, mouse/stick takeover under concurrency); mcgurk tested the sticks on a Pi 400 with v1.56; not yet tried on a Pi 4.
- **USB devices can be plugged in and out at any time** (Pi 4, 400, 500): before, a device unplugged and plugged in again was never set up anew, and one plugged in later behind a hub (on the Pi 4: every USB 2 device) was only found after a restart. Now the root ports and the hubs' ports are looked at every two seconds; an unplugged device's slot is let go of.
- **LED example pins moved to GPIO 10, 9 and 11** (issue #32): the example in `docs/LEDS.md` and `bm-amiga.ini` used GPIO 23, 24 and 25, and 23 is the fire button of port 1 on BMC64-style joystick adapters (24 and 25 are its menu buttons). The new pins clash with neither; `docs/LEDS.md` lists the pins such adapters use. Only the example changed: pins already set in the ini stay as they are.
- **README: the temperature display is listed** (issue #37): the F11 table now names **Display → Monitor**, which shows the Pi's temperature and frames per second in the top right corner (green, yellow at the firmware's temperature limit, red while the Pi throttles or gets too little voltage). The display itself is not new; only the README did not mention it.
- **Update packages now always bring all Amiga tools** (issue #21): the folder `PI4000` in an update package held only the tools that were new or changed since the version before. A card that skipped a version - for example v1.53 updated with the v1.55 package - never got `WaitNet`, which came with v1.54. Now every update package carries the whole of `amiga/hdd/tools` (CPUSpeed, WaitNet, the CD-ROM and WiFi installers), and `UPDATE.txt` still names the ones that changed. About 1.3 MB more per package.

## v1.56

- **NTSC screens on a PAL machine: clean sound and full speed again (Pi 4, 400 and 500)** (issue #27): a PAL Amiga switched to an NTSC screen mode (AmigaVision via Prefs → Screen Mode, or any NTSC game) makes 59.3 pictures a second, the HDMI screen stays at 50. Since v1.26 Pi4000 waited after each picture until the screen had taken the one before - so the emulated Amiga could never make more than 50 pictures a second and ran at only 84 % of its speed. The HDMI sound, made from the Amiga's own time, then ran dry 3-4 times a second: music crackled and broke up. The log showed exactly that (50 pictures, 3-4 HDMI sound dropouts a second, only while NTSC was on). Now a picture the screen cannot take yet is left out and the next one is drawn into the same page, so the Amiga keeps its full speed; it is never drawn into the page on screen, which is what the wait was there for. PAL screens are not affected (49.92 pictures on 50 Hz). Tested on the PC (`tools/tests/keeppage/run.sh`, 10 checks, and a timing model of the loop that reproduces the log); not yet on a Pi.

## v1.55

- **WLAN, all models: copies to the network share are about four times as fast** (Pi 500: 2.6 instead of 0.65 MB/s). The WLAN chip sometimes kept the last packet until something else happened, and the PC waited for it. Downloads from the file page are about three times as fast and no longer get slower towards the end of the file, and other devices still get answers meanwhile. Changing from one network to another works without switching WLAN off and on, and a first try that fails right after the start is repeated instead of saying "Wrong password?". Tried on a Pi 500, not on a Pi 3 or 4 yet. Details in [docs/PI500.md](PI500.md#development-log).
- **Raspberry Pi 500: WLAN is no longer a beta.** 100 MB copies both ways and 30 minutes without a break passed on 2.4 and 5 GHz. The big copies that broke off before did so in a poor network. The Amiga's own network over WLAN is not tested on the Pi 500 yet.

## v1.54

- **LEDs on the Pi's GPIO pins** (issue #30): for a case with its own lights - `led_power=`, `led_disk=`, `led_wlan=` with a GPIO number in `amiga/dat/bm-amiga.ini`. Power: on while the Amiga runs, dimmed when the audio filter is off (CIA-A /LED) as on the real machine (`led_power_dim=off` keeps it bright). Drives: at every hard disk and CD access, like an A3000/A4000's drive LED. WLAN: on while connected, out for a moment at traffic. `led_active_low=on` for LEDs wired from 3.3 V. Pins 2-27 except 14/15; Pi 3, 4 and 400, not yet the Pi 500. Off unless set. See `docs/LEDS.md`. The logic is tested on the PC (`tools/tests/run_led_test.sh`, 11 checks); not yet with real LEDs.
- **WaitNet - wait for the WLAN at the start** (issue #21): the Amiga is at the Workbench after a few seconds, the Pi's WLAN needs 5 to 15 to connect, so an SMB share mounted in `S:User-Startup` came too early and failed on the first start. The new Shell command `WaitNet` (in `amiga/hdd/tools/waitnet`) waits until the WLAN is connected - 30 seconds at most, `WaitNet 60` for longer - and returns at once when it already is. Returns 0 with the network, 5 (WARN) without, so `If NOT WARN` can guard the mount. It asks Pi4000 through `bmhd.device`'s control unit, like `CPUSpeed`. Tested on the PC: the command as it ships on Musashi (`tools/tests/waitnet/run.sh`, 9 checks), the driver (`tools/tests/hd/run.sh`, now 39) and the kernel side (`hd_test cpu`); not yet on a Pi.

## v1.53

- **Chip RAM speed in the menu** (issue #24): F11 → System → **Chip RAM speed**: *Real (7 MHz)* - the default, as on a real A4000 - or *Fast*. With *Real*, every access of the CPU to Chip RAM waits for the A4000's 7 MHz bus, as before. Programs that work a lot in Chip RAM crawl then: unpacking with Amelinium made 828,373 such accesses in one log interval, `lha x` in the Shell about 4,000. *Fast* does not hold the CPU back, like Amiberry and WinUAE; timing-sensitive games and demos may then run differently, so it is off unless chosen. Saved in `amiga/dat/bm-amiga.ini` as `chipspeed=real|fast`. Not yet tested on a Pi: how much faster Amelinium becomes is open - each access still goes through Pi4000, only the 7 MHz wait is gone.
- **Many Amiga resets no longer use up the memory (all models):** each reset of the Amiga lost about 470 KB of Pi4000's own memory. After a while no other floppy could be put in, and then the Amiga started wrongly; a Pi 500 hung after that. Now the same memory is used again at every reset. Found on a Pi 500; the same code runs on the Pi 3 and 4. The log shows the free memory at each Amiga start.

## v1.52

- **CPU speed from the Shell: `CPUSpeed`** (issue #26): a new command in `amiga/hdd/tools/cpuspeed` sets the same speeds as F11 → System → CPU speed - `CPUSpeed A1200`, `CPUSpeed A500`, `CPUSpeed FULL`, `CPUSpeed LIST`, and `CPUSpeed RESTORE` goes back to the speed before the first change. Made for WHDLoad: `ExecuteStartup=CPUSpeed A1200` and `ExecuteCleanup=CPUSpeed RESTORE` in a game's tooltypes run that game like on an A1200 while Workbench stays at full speed. The speed holds until power-off or a change in the menu (the menu wins; then RESTORE has nothing to go back to) and is not saved on the card. It talks to Pi4000 through a new control unit of `bmhd.device` (unit 256); on another Amiga it says so and returns 20. Tested on the PC: the command as it ships on Musashi (`tools/tests/cpuspeed/run.sh`, 11 checks), the driver's control unit (`tools/tests/hd/run.sh`, now 36) and the kernel side (`hd_test cpu`, 9); not yet on a Pi with WHDLoad.

## v1.51

- **Hard disks answer SCSI commands** (issue #23): PFS3 partitions of the type `PDS\3` - AmigaVision's, for example - can read through SCSI commands (`HD_SCSICMD`, "direct SCSI"). `bmhd.device` only answered them for the CD drive; a partition set to use nothing else stayed at "No disk present in device DH0". Now the hard disks answer them as a real A4000 with a SCSI controller does (and WinUAE): TEST UNIT READY, INQUIRY, READ CAPACITY (10/16), MODE SENSE (geometry pages), READ and WRITE (6/10/16), REQUEST SENSE. Write protection is kept. Tested with the real 68k driver on the PC (new bench `tools/tests/hd/run.sh`, 30 checks); not yet with AmigaVision itself.
- **Log: the partitions of a hard disk:** with `log.txt` on, every partition of an RDB is listed - name, type, first and last sector, flags - with a warning if it ends after the end of the file, and the first refused requests of each disk are written down. A disk that does not start can be told apart this way.
- **Raspberry Pi 500: no start messages on the screen any more.** The screen stays black until Pi4000's start picture, and the LED no longer blinks three times, which also saves about 3.5 seconds. The power LED now stays lit; before, the kernel switched it off after the start. The messages are still in `log.txt`; for finding faults they come back with `PI500_BOOT_TEXT` in `machine/arm/pi500.h`.
- **Raspberry Pi 500: no longer experimental.** Start, SD card, picture, HDMI sound, keyboard, mouse, disks and Picasso96 are now supported there as a stable part of Pi4000. WLAN on the Pi 500 stays a beta; Bluetooth, CRT effects and 8-bit RTG are still missing. What is not tested yet is listed in [docs/PI500.md](PI500.md#what-is-still-open).
- **Raspberry Pi 500: WLAN** (beta): the Pi 4's driver now runs on the Pi 500 too. Connecting, the file page and the network share work there, but speed varies a lot and big copies broke off on 5 GHz; the one network tried may be the cause, so it stays beta until it is proven in a reliable one. The Amiga's network is not tested yet. Before, the network part was left out of that kernel, and F11 → WLAN stayed at "searching ..." for ever. Details in [docs/PI500.md](PI500.md#stage-5-wlan).
- **Docs: which HDMI socket** (issue #14): README and SETUP.md said "the socket next to the power" – that sent a Pi 400 user to the wrong one. Now: Pi4000 uses only HDMI0; no picture or only the rainbow – try the other socket.

## v1.50

- **Network share on the Mac: files no longer come and go** (issue #21): the Finder showed files in a folder appearing and disappearing every second. Pi4000 gave each file in a listing its place in that listing as its ID, and the Finder tells files apart by that ID: when a file was added or removed – also by the Amiga – the places moved and one file got another's ID. Now the ID comes from the file's path and stays the same. New check in the SMB test bench (`tools/tests/smb/fileid.py`): before, 19 of 39 files changed their ID when others were added; now none.
- **The Amiga's own Ethernet address** (issue #21): every Amiga had the address `02:50:00:00:00:00` – it was taken from the WLAN chip before the chip knew its own. With "Own address" in the home network the router saw that, and a FritzBox would not give it a fixed IP. Now the address comes from the Pi's serial number: its own for every Pi, the same at every start (`02:50:` and four bytes of the serial number; the log shows it).
- **The F11 menu by controller** (asked for on the English Amiga Board): F11 → Controller → **Menu button** – press Enter, then the controller's button (Select, Start …). That button opens the menu; the stick moves, fire chooses, button 2 goes back, the menu button closes it. The game gets nothing of it meanwhile. Off by default, so no game opens it by mistake; `pad_menu=` in `bm-amiga.ini`. For the first USB or Bluetooth controller.
- **The menu is never cut by Size** (asked for on the English Amiga Board): with Size *Auto* (and *Custom* or 640×256) the picture is cut to what the game shows – in Turrican II AGA or on the Kickstart screen so small that the menu, drawn into the picture, was cut off. While the menu is open the standard 720×272 shows; when it closes, the Size is back. On the Pi 3 the menu has a plane of its own and was never cut.
- **Own address in the home network:** should the router ever offer the Amiga the Pi's own address, Pi4000 does not pass it on, so the Pi stays reachable (the log says so).

## v1.49

- **Picture on Pi 400s whose firmware ends the low RAM 1 MB lower** (issue #14): on such a Pi 400 the screen stayed grey – only the Workbench's background colour, no windows, icons, pointer or start logo – while the same card worked on a Pi 4. Its firmware reported the end of the low RAM at 0x3df00000 instead of 0x3e000000; Pi4000 carves the VC4 framebuffer, chip RAM and the output frames off that top, and they all ended up on odd megabytes instead of 2 MB boundaries. The top is now rounded down to 2 MB first, so the layout is the same as on every other Pi (1 MB less RAM for the Pi there). Pis whose top is aligned already – all others seen so far – are not changed at all. The kernel log says `low RAM ends at … - rounded down to 2 MB` when it happens.
- *The next three fixes are by **Paweł Lenart** (hrwath on the English Amiga Board), found on his Pi 500 – thank you!*
- **Short `.cue` files are in the CD list again:** F11 → Drives → CD0 left out every file under 2048 bytes. A cue sheet with few tracks is shorter than that, so its `.bin` was offered in its place – the data is readable that way, but the audio tracks are missing from the table of contents. Now the limit is only for `.iso` and `.bin`. A disc chosen as a `.bin` before stays that way until the `.cue` is chosen. New PC test `test_v148_cdlist`. Found and tested on a Pi 500; the code is the same on all models, but it was not tried on a Pi 3 or Pi 4.
- **New hard disk files from 1 GiB up are used in full:** a new 2000 MB disk came out as 1023 MB under Kickstart 3.1. Pi4000 described it with 128000 cylinders, and Kickstart keeps only 16 bits of that number. An empty image from 1 to 4 GiB without a partition table now gets more surfaces and fewer cylinders. **Disks already formatted keep their size and stay readable:** Pi4000 looks where the root block is. To get the full size, make a new disk and copy the files over; formatting the old one again is not enough. Sizes set in the `.uae` file, partition tables and images over 4 GiB are left alone. New PC test `test_v146_hdgeom`. Found on a Pi 500; the code is the same on all models. Tested with Kickstart 3.1 on a Pi 500 and in QEMU; not on a Pi 3 or Pi 4.
- **The chosen Kickstart is the one that starts:** two ROMs whose names differ only behind the last dot, such as `kick40068.A1200` and `kick40068.A4000`, were taken for the same file, and after a restart the first one on the card was used, whichever the settings named. Now the full name in `kickstart_rom_file` decides; only when there is no such file does the name without its ending count, as before (`kick31` finds `kick31.rom`). New PC test `test_v146_kickname`. Found on a Pi 500; the code is the same on all models.

## v1.48

- **CD0 automatic** (issue #12): F11 → Drives → **CD0 automatic** → On. Pi4000's driver then mounts `CD0` at every start with the CD file system ODFileSystem built into it – nothing to install on the Amiga, and it works from any boot floppy, also the Install floppy of a fresh AmigaOS installation from CD. Off by default (an Amiga's own `CD0` stays as it is); `cd0auto=on` in `bm-amiga.ini`. Checked in the CD test bench: off, nothing changes; on, CD0 is announced on unit 4 with 2048-byte blocks, never as a boot drive, and ODFileSystem loads from the driver.
- **Installing AmigaOS from CD without "CD0 automatic":** [docs/CDROM.md](CDROM.md) and the help texts in `tools/cd-rom` explain how to mount CD0 from the Install floppy for one session, without writing to it.

## v1.47

- **The Amiga's own address in the home network** (issue #17): F11 → WLAN → **Amiga in network** → *Own address*. The Amiga gets an address from the home router like a real Amiga with a network card, and the PC, other machines and network games reach it – ApolloExplorer, servers on the Amiga, printer and share discovery. Its frames go out with the Pi's hardware address (a WLAN device may send only with its own); DHCP is passed to the router with the broadcast flag. The default stays *Behind the Pi* (10.0.2.15). Setting `amiganet=lan` in `bm-amiga.ini`. Checked with the network test bench (uaenet.device against the router: DHCP, ARP, unicast in and out, mDNS, the Pi's own traffic left alone); not yet on a real home network.
- **The battery clock is found again** (issue #19): `SetClock` said "can't find battery-backed up clock", and AmigaOS did not take the time from the clock at the start. The Kickstart tells the A4000's RP5C01 from an MSM6242 by writing into a register of bank 1 that the RP5C01 does not have; Pi4000 kept the value, so the Kickstart took the clock for an MSM6242 and then found none. Bank 1 now keeps only the bits the chip has. Checked with the battclock.resource of Kickstart 3.1 (40.68) in a 68k test bench (`tools/tests/rtc`): before, no clock; now the RP5C01 is found, and the time written is read back, also after 2000.
- **Network behind the Pi:** source ports below 1024 stay as the Amiga chose them (printers that take LPD jobs only from such ports), except where the Pi's own services answer (53, 67, 68, 80, 123, 137–139, 445).

## v1.46

- **Update package:** next to the full image a release can now have `Pi4000vX.XX-update.7z` (about 2 MB), for a card with the version before. Its files are copied over the drive PI4000-BOOT – no flashing, the Amiga files and the settings (`config.txt`) stay. There is none when a release changes `config.txt`: then the full image is needed. Built by `scripts/make-update.sh`.
- **Raspberry Pi 500:** tested on the machine: half an hour of sound without dropouts, switching PAL/NTSC in the menu, making hard disk files, and the first start from a new card, also with the v1.44 and v1.45 images; screenshots (Print) work too ([PI500.md](PI500.md)). The separate test card (`pi500-amiga`) now holds only the boot partition, like the normal image. The QEMU test also shows the welcome window.
- **Raspberry Pi 500, `config.txt`:** `core_freq=250` is now set only for the Pi 3, Zero 2 W and Pi 4, as before for them. Up to v1.45 it stood above the model sections and so also reached the Pi 500, which had been developed and tested without it. Whether it does harm there is not known; this brings the file in line with what was tested. The update package leaves `config.txt` alone: on a Pi 500 either write the full image, or delete the line `core_freq=250` near the top of `config.txt` on the drive PI4000-BOOT.

## v1.45

- **Faster sprite copies** (contributed by **nobody**, notes in [docs/SPRITE-COPY-SPEED-NOTES.md](SPRITE-COPY-SPEED-NOTES.md)): a lores sprite copy the copper places along the line visits only its opaque pixels, whole groups of eight written at once, and the sprite-over-playfield loop tests one count instead of four bounds. Jim Power's title needs 12.7 % less chipset work and runs at 50 frames a second on a Pi Zero 2 W at about 1300 MHz, where it needed 1375 MHz and got hot before. Checked with 15,000 random screens against the core before the patch, 20 real chip RAM dumps and the State of the Art test bench: the same pixels.
- **Screenshots on large RTG screens** (issue #16): Print gave "Screenshot: error" or "no picture" on a 1920x1080 Picasso96 screen. The PNG was built in memory as a whole next to a full copy of the picture – about 12 MB, more than the kernel had free. The PNG now goes to the card in 256 KB pieces, and an RTG screen too big to copy is read line by line while it is written. The log now says `[SHOT] … gespeichert` or `[SHOT] kein Bild (n)`.

## v1.44

- **Right Ctrl as the right Amiga key** (F11 → System → Right Ctrl: Ctrl / Right Amiga): for keyboards without a right Windows key, such as the Pi 400's – many programs have their shortcuts on Right-Amiga. Off by default; saved in `bm-amiga.ini` as `rctrl=amiga` / `rctrl=ctrl`. The left Ctrl stays Ctrl (the A4000's own keyboard has only one Ctrl key). With it on, **Ctrl + left Windows + right Ctrl** is the Amiga reset as well. A key released after the setting changed is released where it was pressed (no key left held). In the help page Keys too.
- **Code that rewrites itself runs as on a 68000** (issue #6, Spaceballs – State of the Art): the demo's polygon clipper writes numbers into the immediates of its own instructions (`divu.w #…`, `move.w #…`, `addi.w #…`) a few bytes before it runs them – about 80,000 times in the first minute. The JIT had translated those instructions once and kept the old numbers until the next picture, so edges cut at the screen border went wrong and the fill ran across the picture (streaks, bars at the bottom, broken dancers). Now an instruction that names an address within 2 KB of itself in chip RAM marks it as patched; every instruction holding a patched word is translated on its own and compared with memory each time it runs, and is translated again when it changed. Other code, and data that only sits near code, is not affected. The log (`log.txt`) shows in which seconds this happens (`JIT: veraenderbarer Code`).
- **Raspberry Pi 500** (contributed by **Paweł Lenart**, issue #15, experimental): the image now also starts on a Pi 500, with a kernel of its own (`kernel-pi500.img`, chosen by `[pi500]` in `config.txt`, built with `PI=500 scripts/build-kernel.sh`). Works on his Pi 500: start on all four cores, SD card, settings, Kickstart ROMs, floppies, HDMI picture at 50 Hz, HDMI sound, built-in keyboard, USB mouse and menus. Not yet: WLAN, Bluetooth, CRT effects, 8-bit RTG; the HDMI output setting has no effect there (the firmware chooses). Nearly all of it is in files of its own (`machine/arm/pi500*`, `machine/pi500`); the shared code changes only behind `#ifdef AGA_PI5`, and the Pi 3 and Pi 4 kernels are byte for byte the same as before (apart from the commit name in them). Also from him: `docs/BUILDING.md` and `docs/SETUP.md`, building on Windows through WSL (`scripts/wsl-build.sh`), the PC tests in one script (`scripts/run-host-tests.sh`), QEMU tests for the Pi 500 kernel and `.gitattributes` (shell scripts keep LF), and the right folder for `wlan.txt` and `bm-amiga.ini` in KNOWN_ISSUES (`amiga/dat`).
- **Kickstart 3.1 of the A4000 (40.68) starts** (contributed by **Paweł Lenart**, issue #15): it hung on a black screen. The ROM sets up RAMSEY, the A4000's memory controller, and waits until the register at `$DE0003` shows the new value; Pi4000 always answered `$FF`. The register now keeps what is written, the version register `$DE0043` says `$0F` (RAMSEY revision 7, as in the A4000). This was also the cause of issue #12: the A4000 versions of Kickstart 3.1, 3.2 and 3.2.3 all stopped right after the Zorro III Fast RAM was set up, while the A1200/A500 versions booted – the known-issues entry about Kickstart 3.2 47.96 is withdrawn.
- **Faster sprites, the same picture** (contributed by **nobody** from the [English Amiga Board](https://eab.abime.net/), notes in [docs/SPRITE-SPEED-NOTES.md](SPRITE-SPEED-NOTES.md)): attached sprite pairs that the copper moves along the line are drawn in one pass when both sprites of the pair sit at the same places (Risky Woods builds its background that way: 26–32 % less chipset work a frame, a solid 50 frames a second on a Pi Zero 2 W); a lores sprite pixel is written in one step, and over a stretch of playfield where the sprite is solid or absent the colour is worked out once (Jim Power's title screen: 22 % less work, 50 instead of about 33 frames a second on the Zero 2 W). Every other case keeps the old path. Checked with 15,000 random screens against the v1.38 core and with chip RAM dumps of the real games: the same bytes. `tools/tests/chipset-speed/run.sh` now also moves sprites with the copper and has a Risky-Woods-like scene; `replay.c` runs a chip RAM dump of a real game.
- **Tests:** `tools/tests/demo/run.sh` runs a whole Amiga on the PC – Musashi 68000 (or 68020/030/040), Pi4000's own chipset core, CIAs and floppy – and boots a trackloader disk from its bootblock, without Kickstart. Switches log blits, bitplane pointers, divisions, code the program rewrites (and whether the JIT's rule sees it) and the code run in chosen frames.

## v1.43

- **Network for the Amiga** (details in [docs/NETWORK.md](NETWORK.md)): a built-in SANA-II network card, **`uaenet.device` unit 0** – the same name as WinUAE's, so setups made for WinUAE work unchanged. It goes out through the Pi's WLAN; Pi4000 is the router in between, like WinUAE's slirp: it gives the Amiga `10.0.2.15` by DHCP (gateway `10.0.2.2`, name server `10.0.2.3`, which Pi4000 passes on to the WLAN's name server), answers ARP and a ping to the gateway, and translates the Amiga's TCP, UDP and ICMP connections to the Pi's address (NAPT, ports 20000–29999, up to 512 at a time). Web, FTP, mail, IRC, NTP and `ping` from the Amiga; the Amiga is not reachable from outside. The driver sits in the ROM board next to `bmhd.device` and `uaegfx` – nothing to copy to `DEVS:Networks`. It answers DHCP from the start, even before the WLAN is up. IPv6 is not passed on.
- **Network installer:** the folder `amiga/hdd/tools/wifi` (not mounted): pick `[tools]` once as a DH drive and double-click **WiFi-Install**. On OS 3.2 it sets up Roadshow; without a TCP/IP stack (OS 3.1, OS 3.9 without Genesis) it installs **AmiTCP_NG** 4.1.8 (Andy Taylor, free, GPL-2, shipped unchanged with its source); another stack is left alone unless you say yes. It writes `DEVS:NetInterfaces/uaenet` (DHCP), appends a block `Pi4000-WiFi` to `S:User-Startup` so the network starts at every start, and starts it right away. Read-me in German and English, with the steps by hand for Roadshow, AmiTCP_NG, Genesis and any other stack.
- **`amiga/hdd/tools`:** the installers now live together in one folder – `tools/cd-rom` (v1.42's `amiga/hdd/cd-rom`, unchanged apart from the read-me) and `tools/wifi`; one DH drive `[tools]` gives both.
- **WLAN joins again by itself:** if the saved network was not found at the start, or the join failed for another reason than the password, Pi4000 searches and joins again by itself – after 5, 10 and 20 s, then every 30 s – instead of waiting for a restart (on the Pi 400 the first search over 2.4 and 5 GHz now and then missed the access point). A setting the WLAN chip answers late (the Pi 400's chip takes over 2 s for some right after loading its channel rules) no longer costs a further 2 s per try: the late answer to the first try counts. The log shows the times of the start, the search and the join.
- **Drive choice list wider:** the list of F11 → Drives (DH0–DH3, CD0) is 48 characters wide instead of 34, and a longer name is shortened in the middle (`ProTracker-SimpleTracker-v0.13-R...tion.hdf`) instead of running over the window's edge.
- **Tests:** `tools/tests/net/run.sh` runs the real 68k `uaenet.device` on Musashi against the real router (34 checks: DHCP, ARP – also that an address probe for the Amiga's own address gets no answer –, UDP/TCP/ICMP out and back with checksums, DNS through `10.0.2.3`, reads by packet type, orphans, AbortIO, offline, a WLAN without address, 700 connections).

## v1.42

- **A CD-ROM drive, CD0** (details in [docs/CDROM.md](CDROM.md)): CD images in the new folder `amiga/iso` (`.iso`, `.cue` with one or more `.bin` files, `.bin` alone; also one folder deeper). F11 → Drives → CD0 puts a disc in or takes it out at any time, as on a real drive; the choice is kept in the `.uae` as `cdimage0=` (WinUAE's entry). The Amiga sees a removable SCSI CD-ROM drive, unit 4 of `bmhd.device`, with SCSI commands (`HD_SCSICMD`: INQUIRY, READ (6/10/12), READ CD, READ TOC, READ CAPACITY, MODE SENSE …) and trackdisk reads; a disc change reaches the file system at once (change interrupts, UNIT ATTENTION). On the Amiga a CD file system mounts it: OS 3.9's own `CDFileSystem` (change `Device` and `Unit` in its `CD0` entry) or ODFileSystem / AmiCDFS from Aminet on OS 3.1. Audio tracks are in the table of contents but are not played. The folder `amiga/iso` is on the network share and the file page too, and is made on older cards at the start; the files of the disc in the drive cannot be deleted or overwritten over the network.
- **CD drive installer:** a new card has the folder `amiga/hdd/cd-rom` (not mounted): pick it once as a DH drive and double-click **CD-ROM-Install** – it copies the CD file system ODFileSystem (Stefan Reinauer, BSD licence) to `L:`, the entry `CD0` for `bmhd.device` unit 4 to `DEVS:DOSDrivers` (an old `CD0` is kept in `S:`) and mounts it. Read-me in German and English, with the steps by hand. ODFileSystem carries one fix: under Workbench 3.1 a CD window stayed empty (its ExAll() match hook got its two arguments the wrong way round; `dir` and `list` were fine).
- **Screenshots over the network:** the folder `amiga/scr` is now on the network share and on the file page (tab "Screenshots"), so the screenshots can be looked at, fetched and deleted without taking the card out.
- **Tests:** `tools/tests/cd/run.sh` runs the real 68k `bmhd.device` on Musashi against the real kernel side on a card image with ISO, MODE1/2352, MODE2/2352 and mixed-mode discs (53 checks).

## v1.41

- **Faster chipset core, the same picture** (contributed by **nobody** from the [English Amiga Board](https://eab.abime.net/), notes in [docs/CHIPSET-SPEED-NOTES.md](CHIPSET-SPEED-NOTES.md)): core 3 needs 20–37 % less work per frame on every Pi, with not a single pixel changed – checked with a differential test of 20,000 random screens against the old core (`tools/tests/chipset-speed/run.sh`). The beam position is published once per 8-colour-clock step instead of every clock, lores and hires lines without and with sprites have fast loops, only the planes a line fetched are cleared, idle clocks are skipped, and the bitplane fetch is inlined. While frame skip is on, a frame is now left out only when the last one was more than 2.5 ms late, instead of every other one: on a Zero 2 W Jim Power went from 25 to almost always 50 frames a second.
- **Composite (Zero 2 W):** the picture sits 11 TV pixels further right instead of 6 (measured again on a real set), and the start picture fills the whole TV screen.
- **Credits:** the Zero 2 W work of v1.40 (composite TV output, USB sound on the Pi 3 kernel, PC gameport sticks) came from **nobody** as well.
- **Network share: reading big files no longer stalls:** A PC asks for several pieces of a file ahead. While Pi4000 was still sending one piece it refused the next requests, the network stack then dropped them, and the PC waited longer and longer before it sent them again: a copy from the Pi stood still for seconds or broke off. Now the requests are taken at once, and the PC is told how much room there is. Tested on Linux with the same source (lwIP and the SMB server on a virtual network card): 70 MB that broke off after 26 seconds take a good second. Not tested on a Pi yet.


## v1.40

- **Pi Zero 2 W on a TV over composite, sound from a USB sound card, PC gameport sticks** (a contributed patch, notes in [docs/ZERO2W-COMPOSITE-USB-AUDIO.md](ZERO2W-COMPOSITE-USB-AUDIO.md)):
  - **Composite:** a Zero 2 W with no HDMI screen at power-on drives its TV output at 288p (PAL, `sdtv_mode=18`) or 240p (NTSC), and Pi4000 places the picture the way a real Amiga's signal lands on a TV ("Real TV" in F11 → Display → Size). PAL/NTSC in the menu switches the TV mode. The Pi 3 and Pi 4 keep HDMI forced on as before; for composite on a Pi 3 delete `hdmi_force_hotplug=1` under `[pi3]` in config.txt.
  - **USB sound on the Pi 3 kernel** (Pi 3, Zero 2 W), also behind a hub. Three USB bugs fixed on the way, two of them in TinyUSB itself: the sample-rate request had a byte-swapped length on a big-endian CPU, and isochronous data through a hub's transaction translator was sent as "middle of a packet" and thrown away. Behind a hub a card runs at 44.1 kHz (48 kHz does not fit in one microframe there).
  - **Analog PC gameport sticks through a USB adapter:** the centre and the travel are learned from the stick itself, with hysteresis, and axes that never move give no direction. Before, right and down did not work with an uncalibrated stick. Digital pads are unchanged; the Pi 4's USB is not touched by this.

## v1.39

- **Kickstart ROMs from Amiga Forever:** Cloanto's ROMs (e.g. `amiga-os-310-a4000.rom`) are encrypted: the file starts with `AMIROMTYPE1` and the ROM in it is mixed with the key file `rom.key` that Amiga Forever keeps next to them. Pi4000 did not even list them. Now it reads `rom.key` from `amiga/rom` and decodes such a ROM in memory when it starts; the file on the card stays as it is. Without `rom.key` the menu shows "ROM.KEY MISSING" and the log says what to copy; a key that does not fit is told apart too. WinUAE reads them the same way.

- **A new hard disk can be a folder:** F11 → Drives → New hard disk has a last choice "Folder": Enter makes an empty folder `amiga/hdd/NeuN`, which DH0–DH3 can then pick right away.

- **Screenshots without Pi4000's messages:** On a Pi 4 / 400 the menu and messages are painted into the Amiga's picture, so the message of one screenshot ("Screenshot: ShotNNN.png", shown for 3 seconds) was in the next one. Now Pi4000 paints nothing of its own for three frames before it takes the picture; the menu or message is gone for that moment only.

## v1.38

- **Starting a system from a folder works (issue #4):** Workbench 3.1 and OS 3.9 in a folder of `amiga/hdd` stopped at the first command called through an assign: "C:SetPatch" or "C:Version not found", and the assigns seemed gone. AmigaDOS sends such a name in full ("C:SetPatch") together with the lock of the assigned directory (here C). Pi4000 went to the folder's top for every name with a colon and looked for `SetPatch` there. Now the part before the colon is skipped and the rest counts from the lock DOS sent; only a name that starts with a colon (":S/Startup-Sequence") or comes without a lock (a volume or device name) starts at the top. Found with a log from a Workbench 3.1 folder. The fix of v1.32 for this ("every lock knows its volume") was not the cause.

- **Longer log for folder drives:** With `log.txt` on, the first 4000 requests to folder drives are written instead of 300, so a system that starts twice (OS 3.9's SetPatch) is in the log as a whole.

## v1.37

- **CPU speed:** F11 → System → CPU speed limits the Amiga's CPU to roughly the speed of a real one: 68060 at 75 or 50 MHz, 68040 at 40 or 25 MHz (A4000), 68030 at 50 or 25 MHz (A3000), 68020 at 14 MHz (A1200), 68000 at 14 or 7 MHz (A500). "Full" (the default) is the JIT's own speed as before. Pi4000 counts the 68k instructions run and waits when the CPU is ahead of the chosen speed, but never past an interrupt the Amiga would take. This is not cycle exact: it is meant for games, intros and demos that count on a slower CPU and run too fast (issue #7, maybe #6). Stored in `bm-amiga.ini` as `cpu=`, saved with Save.

## v1.36

- **Network share: big files no longer hang (Pi 4 / Pi 400):** Two things made a copy from Windows or the Mac stand still and then fail. The SD driver of the Pi 4 and Pi 400 sent every 512-byte block to the card as a command of its own, so a 64 KB piece was 128 commands, each with the card's own waiting time. And the Explorer and the Finder first tell the file its size: Pi4000 then wrote the whole file full of zeros, in one request, before the first byte of data. On a card that takes 20 ms for a single block this is a minute for 1.5 MB, longer than the PC waits. Now the driver reads and writes many blocks with one command (CMD18 / CMD25), and a new file that is given its size only gets its room on the card (exFAT, one run); the data follows, and what is never written is made zeros when the file is closed. If a card does not take the new commands, the driver goes back to one block per command by itself and says so in the log. Everything that reads or writes the card gets faster with it: hard disk files, folders, floppies, new hard disks. The Pi 3 has its own driver and is unchanged.

- **Network share: an answer that could not go out is offered again:** When the network stack could not take an answer at that moment and nothing else was under way, nobody tried again and the transfer stood until the PC gave up. Pi4000 now tries again every millisecond.

- **Network share: one line per file in the log:** With `log.txt` on, every file of 256 KB or more leaves a line when it is closed: how much was written and read, how long it was open and how much of that time the card took.

- **Volume below 100 %:** F11 → Sound → Volume now goes mute, 10 % to 90 % in steps of ten, then 100, 150, 200, 300 and 400 % as before. For headphones on a USB sound card, which are far too loud at 100 %. Stored settings keep their meaning.

## v1.35

- **Mouse wheel on the Pi 4 and Pi 400:** Pi4000's own USB driver for these boards read only movement and buttons, so the wheel never reached the Amiga. The driver now reads the mouse's own report format, including the wheel. A mouse that has no wheel or refuses this format works as before. Programs that know the NewMouse standard can use the wheel, without a driver on the Amiga.

- **Wheel direction on all models:** Wheel up and wheel down were swapped on the Pi 3. Pi4000 now sends the codes of the NewMouse standard: 0x7A for up, 0x7B for down.

## v1.34

- **Second partition of an HDF mounts again:** If an HDF had two partitions (DH0 and DH1, "Work", say) and a folder drive was set to DH1 as well, both got the name DH1 and the partition stayed away. Now the hard disks with all their partitions are mounted first; a folder drive whose name is already taken moves on to the next free DHn (here DH2). The same folder set for two drives is only mounted once.

- **Picasso96 finds the built-in card again:** Picasso96 versions that open the card as `Picasso96/uaegfx.card` did not see Pi4000's card in memory and loaded WinUAE's `uaegfx.card` from `LIBS:Picasso96` instead (the installer copies it there). That one talks to WinUAE, not to the Pi: no screen modes in ScreenMode prefs, and a flickering picture already at the start. Pi4000's card now also answers to these names.

- **Picasso96 2.0 from Aminet finds the card:** It keeps its files in `LIBS:Picasso96` and opens its cards with a path of its own, so it never reached Pi4000's card and loaded WinUAE's `uaegfx.card` from the disk – no screen modes (only "CGXPAL"/"CGXNTSC"), and a flickering picture. Now every way of naming `uaegfx.card`, with any path and in any case, opens the built-in card; WinUAE's file on the disk is never loaded on Pi4000. Picasso96 does not start while CyberGraphX is installed on the same disk (its `cybergraphics.library`/`cgxsystem.library` in memory make `rtg.library` give up) - remove CyberGraphX first.

- **32-bit RTG icon colours:** After switching the Workbench between 16 and 32 bit, the icons' extra colours (pens 4 and up, e.g. MagicWB's beige) came out with red and blue swapped until the next restart; the system colours and the AGA picture were right. Measured with screenshots and the card's log: Picasso96's own colour table held those pens swapped against the screen's palette. The card now draws planar images onto 32-bit screens itself (BlitPlanar2Direct) and repairs Picasso96's colour table whenever it draws - only entries that are exactly the palette colour with red and blue swapped, in 16 and 32 bit.

- **Interlace decided per frame, not per last line:** A frame now counts as interlaced when any of its lines had LACE, and the woven picture stays for a few frames without it, so a screen whose two fields end differently cannot flip between "interlaced" and "not". (The flicker reported on OS 3.9 came from elsewhere: the menu on laced screens, see below, and CyberGraphX on that disk.)

- **`amiga/sys` holds only the log, and is on the network:** Pi4000's settings (`bm-amiga.ini`, `uhr.txt`, `monitor.txt`, `bluetooth.txt`, `wlan.txt`) now live in `amiga/dat`; Pi4000 moves them there by itself on older cards. `amiga/sys` keeps only `log.txt` and appears in the network share `amiga` next to rom, adf, hdf, hdd and config – make, fetch or delete the log from the PC. The WLAN passwords in `wlan.txt` stay off the network.

- **Pi4000 menu steady on interlaced screens:** On a Pi 4/400 the menu is drawn into the Amiga picture. An interlaced picture (e.g. High Res Laced) is one page the display shows while the next field is drawn into it. There the chipset's lines ran across the menu, and the menu's own repaint every frame - its box white, then blue, then the text - showed as white bands. Now the chipset leaves the menu's rectangle alone, and the menu is painted aside and copied in finished, only when it changed. The picture behind it stays as it is.

- **Black screen after a warm reset no longer flickers:** After the Amiga resets itself during the start (OS 3.9 does, for its ROM update) the screen flickered until the Workbench appeared. Pi4000 showed a page it had filled black - one the chipset was drawing the Amiga's dark grey background into at the same time. It now shows the Amiga's finished frame, as a real Amiga does.

- **As a real A4000 again:** Pi4000 no longer adds a drive of its own and no longer sets up or starts anything on the Amiga's disks. The folder `amiga/hdd/Pi4000` with RTG-Setup is no longer put on new cards: installing Picasso96 with "uaegfx" is all it takes (on a card that has the folder it can simply be deleted). Drives with boot priority -128 are only mounted, never booted from.

## v1.33

- **New hard disk without freezing:** In v1.32 making a new HDF still wrote the whole disk to the card sector by sector, now in 64 MB steps – the Pi held its file system for minutes at a time and seemed to hang. Now Pi4000 reserves the whole disk at once as one contiguous piece on the data partition and only zeroes its first megabyte (where the RDB and the start of the partition go). A 2 GB disk is ready in seconds. If the card has no free piece that large, Pi4000 makes the disk the old way.

## v1.32

- **Booting OS 3.9 from a folder:** An OS 3.9 installation in a folder of `amiga/hdd` stopped right after SetPatch with "C:Version not found", and the assigns seemed gone (as an HDF it worked). During the boot AmigaDOS makes its locks (SYS:, C:, S:, LIBS: …) before the folder drive's volume could be announced; those locks had no volume. Kickstart 3.1 tolerates that, OS 3.9 does not. Now every lock knows its volume from the start, and locks made earlier get it as soon as the volume exists.
- **New hard disks much faster:** Making a new HDF in F11 → Drives wrote the zeros to the card sector by sector – a 2 GB disk took hours. Now 64 KB go to the card at once; a 2 GB disk is ready in a few minutes (depending on the card).

## v1.31

- **The mouse keeps moving while copying:** Every hard disk request (HDF or folder) used to stop all of AmigaOS until the Pi had read the data from the card – with large copies the mouse kept freezing. Once AmigaOS is up, only the program that uses the drive waits now; mouse, keyboard and other programs keep running. Requests are also split into pieces of at most 32 KB, so no single wait lasts long. During the boot everything stays as before.

## v1.30

- **English by default:** Menus, messages, the first-start progress, the boot picture and the starter files are now in English; German can be chosen in F11 → Menu → Language. Cards set up earlier keep their saved language. Your own start picture now goes into `amiga/splash` (`amiga/startbild` still works); `amiga/sys/wlan.txt` uses English keys (`on=`, `password=`, `smb_password=`; the German ones are still read).
- **The Amiga no longer gets slow:** v1.28 still made the diagnostic log `amiga/sys/log.txt` by itself and rewrote the whole file every 5 seconds. With a growing log this held the Pi for seconds: the mouse froze every 5 seconds, the Amiga got slower, Bluetooth lost reports and in the end it could crash. Now Pi4000 makes no log by itself anymore, and the log is only extended instead of rewritten.
- **The log only with log.txt:** Pi4000 collects and writes its diagnostic log only while `amiga/sys/log.txt` exists; without the file nothing is collected, made or written. Make an empty `log.txt` to switch it on, delete it to switch it off (also while running).
- **Documentation in English:** README, known issues, contributing guide, changelog and the GitHub templates are now in English; the pictures show the English menus.

## v1.28

- **WLAN:** New area F11 → WLAN. Pi4000 starts the Pi's radio chip itself (its own SDIO and chip driver, firmware from `amiga/wlan`), shows the networks in range as a list, and Enter brings up the password entry (US or German keyboard, following the menu language). WPA2-Personal and open networks. Pi4000 does the WPA2 key exchange with the router itself. The switch "WLAN on/off" and the chosen network are remembered in `amiga/sys/wlan.txt`; on the next start Pi4000 connects by itself. If several access points send the same network name (router and repeater), Pi4000 picks the strongest one.
- **Files in the browser:** Once WLAN is connected, a page is ready at `http://pi4000.local` (Windows also `http://pi4000`, otherwise the IP from the menu): upload files (also by drag and drop), download, delete and make folders – only in `amiga/rom`, `adf`, `hdf`, `hdd` and `config`. An HDF the Amiga has mounted and an inserted floppy cannot be overwritten or deleted.
- **Network share (SMB):** The Pi appears as **PI4000** under "Network" in Windows Explorer (WS-Discovery) and the Mac Finder (Bonjour). Share `\\PI4000\amiga` or `smb://pi4000.local/amiga` with the folders `rom`, `adf`, `hdf`, `hdd` and `config` (settings such as `A4000.uae`); any user name, password `amiga` (changeable in `amiga/sys/wlan.txt`). Pi4000's own SMB 2.1 server with NTLMv2 sign-in and signing (Windows 11 demands both). Copy, rename, move, delete, make folders; mounted HDFs and inserted floppies stay locked. What is not allowed (files at the very top of the share, deleting or renaming the five folders themselves) is reported as write-protected, so the Mac Finder no longer pointlessly asks for the Mac's own administrator password. F11 → WLAN shows the share and the password.
- **Names with umlauts** on the file page are now shown and uploaded correctly.
- **Time from the internet:** With WLAN, Pi4000 sets the A4000's battery clock from the internet time (German time, with daylight saving). AmigaOS takes it over on the next start (or at once with `SetClock LOAD`).
- **Keys # and <:** The keys `#` and `<` of a German USB keyboard now reach the Amiga (no signal before).

## v1.27

- **USB sound card also on monitors without HDMI sound:** The USB sound used to depend on HDMI sound. On a monitor that takes no sound over HDMI (a DVI monitor like the Dell P190S, HDMI-DVI adapters), the USB sound card therefore stayed silent too. Now it gets the sound in that case as well.

## v1.26

- **No more flicker with the menu open (Pi 4/400):** When the Amiga picture and the HDMI picture were running slightly against each other (allowed since v1.25), a frame was dropped now and then. The Pi 4 then drew the next one into exactly the page that was still on the screen – without the menu. Now it waits for the frame change in that case (one frame at most) instead of dropping. Menu and picture stay steady.
- **Key help corrected:** The line "Ctrl+Shift+F12 at start: Early Startup" is gone from F11 → Help → Keys – that combination never existed like that.
- **Memory in the menu complete:** F11 → Memory now shows two rows: **Fast RAM** is the Zorro III card (128 MB), **Emu68 RAM** the Pi's RAM that Emu68 gives AmigaOS directly on top (about 880 MB). Both as "… free / … MB", as AmigaOS sees them right now. Before, AmigaOS's memory list could not be read by the menu, which always showed just "128 MB".

## v1.25

- **No more short black picture:** The HDMI lockstep (v1.13 to v1.23) is off again. It kept changing the length of the HDMI frames minimally to match the Amiga's clock. Some monitors (e.g. Dell P190S) go black briefly on every such change – when opening the menu, with size "Auto" or when the Pi had to skip frames. Now the HDMI timing always stays the same. In return, with PAL a frame is shown twice about every 12 seconds, as up to v1.12.
- **No log out of the box:** On the first start Pi4000 no longer makes an `amiga/sys/log.txt`. Anyone who needs a log for troubleshooting makes an empty `log.txt` there themselves.
- **Mouse pointer on the Pi 3:** The hardware mouse pointer from v1.21 was a black square on the Pi 3. On the Pi 3 Picasso96 draws the mouse pointer itself again, as before v1.21, which always worked fine there. The hardware mouse pointer stays on Pi 4 and Pi 400, where it is shown correctly.

## v1.24

- **Mouse pointer on the Pi 3:** Attempt to make the black edge of the hardware mouse pointer on the Pi 3 transparent (replaced in v1.25 by Picasso96's own pointer).

## v1.23

- **Smaller power-off window:** Shorter texts ("Saving drives ...") and less margin. The window is about a third narrower and one line lower.
- **RTG again without waiting for the picture:** The vertical sync from v1.22 is removed again. "WaitVerticalSync" returns at once, as with WinUAE's uaegfx, as close as possible to the familiar Amiga feel.

## v1.22

- **USB sound card (Pi 4/400):** A plugged-in USB sound card (USB Audio Class 1, 16 bit stereo, 48 or 44.1 kHz) is found. Only then does the F11 menu offer "USB" under Sound → Sound output as well. When chosen it gets the same mix as HDMI (with volume and effects), HDMI stays silent meanwhile. The choice is saved; if the card is missing at the next start, the sound comes over HDMI again.
- **RTG with vertical sync:** The graphics card uaegfx now really waits for the blanking of the HDMI picture on "WaitVerticalSync" and reports it through "GetVSyncState". Programs that follow the picture build-up thus draw and flip in step with the screen.

## v1.21

- **Hardware mouse pointer for RTG (Picasso96):** The built-in graphics card uaegfx now reports a hardware sprite. Picasso96 no longer draws the mouse pointer into screen memory itself and no longer has to restore anything when moving. The pointer lies as a picture layer of its own above the RTG picture, below the menu, with up to 64×64 pixels and three colours, on Pi 3 and Pi 4/400. "Big mouse pointer" and "high-resolution mouse pointer" from the Picasso96 settings are honoured.

## v1.20

- **Automatic at most 720p:** "Automatic" now picks 720p at 50 Hz (NTSC 60 Hz) if the monitor offers it, else 576p. The monitor's own default is also limited to at most 720p size. 1080p can be set fixed in the F11 menu under Display → HDMI output.
- **Menus undistorted on every screen:** Up to now the aspect ratio of the menu, welcome window, help and power-off window followed the Amiga picture. If the picture was stretched (fill, 16:9 shape or an unusual monitor format), the menu was stretched with it. Now the menu always has the shape it has on a PAL screen. Monitors that squeeze the signal to their own format are taken into account (by the screen size from the EDID).

## v1.19

- **Every monitor shows a picture, also over DVI:** Pi4000 always forced an HDMI TV mode at 50 Hz. Older PC monitors and monitors on an HDMI-DVI adapter often cannot do that and stayed black. Now the first start takes what the monitor itself reports as its default, like the Pi without a card. After that "Automatic" picks a 50 Hz mode (NTSC 60 Hz) only if the monitor offers it itself: 1080p from 1920×1080, else 720p, else 576p. Otherwise its default stays, and the menu shows "Automatic (monitor)". 4K monitors get 1080p at most.
- `hdmi_drive=2` is no longer fixed in `config.txt`. The Pi itself recognises whether HDMI (with sound) or DVI (without sound) is connected.

## v1.18

- **Picture width as in v1.16:** The whole-number picture width from v1.17 is removed again. It did not fix the stutter on the 4K monitor.

## v1.17

- **Even sideways scrolling:** With 1080p the Amiga picture was enlarged 1.96 times in width (800 Amiga columns onto 1570 screen columns). Most columns were 2 pixels wide, every 27th only 1 pixel. When scrolling sideways the picture runs over these fixed places and catches there, not up or down. If the width is at most 4 % off a whole-number factor, Pi4000 now takes exactly that factor, i.e. 1600 instead of 1570 pixels at 1080p. The picture gets about 2 % wider. With "Fill" everything stays as before.

## v1.16

- **Sideways scrolling on Pi 4 and Pi 400 without stutter:** The Pi 4 swapped the Amiga picture while HDMI was drawing it. The old picture was still visible at the top, the new one already at the bottom. With a still picture or scrolling up it hardly shows, when scrolling sideways the picture stutters (e.g. in Turrican). Now the picture changes only at the start of an HDMI frame, as on the Pi 3, without tearing.
- **HDMI sound on Pi 4 and Pi 400 more stable:** The Pi 4 wrote the sound only 21 ms ahead. A short pause of the chipset was enough for a dropout. Now it is 48 ms ahead, as on the Pi 3.
- **Log:** The per-second line now shows "frame change dropped" and "HDMI sound dropout" when there were any in that second.

## v1.15

- **HDMI output automatic:** 576p is no longer the default and no longer in the menu. New is "Automatic" (default): at the start Pi4000 reads the monitor's resolution (EDID). From 1920×1080, also with 4K and larger, there is 1080p. From 1280×720 there is 720p. Only smaller monitors get 576p (NTSC 480p). If the choice changes, the Pi restarts once. If the EDID cannot be read, the previous resolution stays. In the F11 menu under Display → HDMI output there are Automatic, 720p, 1080p and monitor resolution; with Automatic the chosen resolution is shown in brackets after it.

## v1.14

- **576p as default:** Pi4000 now outputs 576p at 50 Hz (720×576), the PAL TV standard, with NTSC 480p at 60 Hz. A PAL Amiga has 288 lines, each becomes exactly two HDMI lines. In the F11 menu under Display → HDMI output 576p, 720p, 1080p or the monitor's resolution can be chosen (restart). If a monitor shows no 576p, `config.txt` holds the alternative `hdmi_mode=19` (720p).
- **PAL/NTSC with 576p:** 576p and 480p have different line counts, so the video standard only changes here after a restart. The menu then shows "(restart)" after PAL or NTSC. With 720p and 1080p it changes at once as before.
- **Menu aspect ratio at 720p:** The F11 menu, the welcome window, the help and the power-off window looked narrow and tall at 720p. The enlargement was rounded separately for width and height. At 720p that gave 1:3 instead of about 1:2. Now Pi4000 picks the enlargement for both directions together, so that the menu has the same proportions as the Amiga picture. That applies to 720p, 1080p and the monitor resolution.

## v1.13

- **720p as default:** Pi4000 now outputs 720p, PAL at 50 Hz and NTSC at 60 Hz. Every monitor and TV can do 720p. In the F11 menu under Display → HDMI output 720p, 1080p or the monitor's resolution can be chosen.
- **HDMI in lockstep with the Amiga:** A PAL Amiga shows exactly 49.92 frames per second, HDMI runs at 50.00 Hz. So a frame was shown twice about every 12.5 seconds. The logs then show "frames 49" now and then. Now Pi4000 lengthens each HDMI frame by one or two invisible lines, so that HDMI runs exactly with the Amiga. In return there are no more doubled frames. The function was already in the code but switched off.

## v1.12

- **Pairing Bluetooth controllers anew:** If the controller had been paired before and meanwhile has a different key (paired with another device or reset), it refused the saved key ("pairing failed 05"). It then stayed half connected and kept blinking. Now Pi4000 deletes the old key and pairs anew at once, as with a new controller. If that fails too, Pi4000 disconnects cleanly. If the controller is still connected when pairing, Pi4000 pairs directly instead of connecting again (before: "status 0b").

## v1.11

- **Progress strip on the very first start visible again:** The chipset showed its still empty frames before the data partition was ready, replacing the boot picture and the strip. Now the boot picture stays until the card is prepared and "done" has been visible for a second.

## v1.10

- **Menu:** Values that cannot be changed are greyed out and have no arrows `< >`. That concerns temperature, measured clock, CPU, Fast RAM, controller info, driver and keyboard info and the Bluetooth status.
- **PAL/NTSC without a restart on the Pi 4 / Pi 400:** The Pi 4's HDMI encoder keeps the blanking in other registers than the Pi 3's. Pi4000 now reads them there. Before, it reported "restart needed".
- **Bluetooth "no version":** On a new attempt Pi4000 no longer switches the radio module off. After such a power cut it no longer answered the version query. As before, only the lines are set up anew and the reset is sent again.

## v1.09

- **Switch PAL/NTSC at once:** In the F11 menu (System → Video standard) the HDMI picture now changes between 50 Hz (PAL) and 60 Hz (NTSC) without a restart. 1080p50 and 1080p60 (and 720p too) run with the same pixel clock. Pi4000 only changes the horizontal blanking in the video output and the picture number the monitor is told. The Amiga then restarts in the new standard. Before writing, Pi4000 checks every value against the standard. If something does not fit, for instance with "monitor resolution", the change only applies after a restart.
- **PAL always means 50 Hz:** Also with "monitor resolution" the monitor gets 50 Hz with PAL and 60 Hz with NTSC, not the rate it prefers itself.

## v1.08

- **Bluetooth on the Pi 4 / Pi 400:** "no version" fixed. Since the firmware calls work (v1.04), Pi4000 switched the radio module off and on for 50 ms at the start. That interrupted the module in the middle of booting. Now the radio module stays on as the firmware switched it on. Only if it does not answer does Pi4000 switch it off properly (0.5 s), on again and give it a second to boot. After "no version" there are now up to three more attempts too.

## v1.07

- **"Monitor resolution" starts again:** Pi4000 used to leave the choice of resolution entirely to the firmware (`hdmi_group=0`). On a 4K monitor it then took 3840x2160, and the Pi no longer started. Now Pi4000 reads the monitor's data (EDID) itself and takes its own resolution only up to 1920x1200. If it is larger (4K, 1440p), Pi4000 picks the largest fitting resolution, else 1080p. Cards that still say `hdmi_group=0` are changed by Pi4000 itself on the next start.

## v1.06

- **Welcome window only on the very first start:** It now only appears on the start that makes the data partition. On every later start it stays away, also if it was closed with Power off instead of Continue.

## v1.05

- **Firmware calls right after the start:** The firmware is briefly busy in the first seconds. Queries like the clock rate or switching on Bluetooth now get up to a second instead of 100 ms. Bluetooth thus starts on the very first attempt. The log only reports calls that really get no answer.
- Tested on the Pi 400: USB keyboard and mouse, Ctrl+Esc, Fn+F10 to power off.

## v1.04

- **Pi 4 / Pi 400: mailbox the proven way of Emu68.** All of Pi4000's requests to the firmware now go through the same buffer and the same sequence as Emu68's built-in requests. The firmware always answered those, also on the Pi 4. Old answers left lying around are thrown away beforehand. The log shows at `[MBOX]` how long the firmware took.

## v1.03

- **Pi 4 / Pi 400: keyboard reliable.** In v0.99 the keyboard only worked by luck. Several parts of Pi4000 asked the firmware through the mailbox at the same time, one part even without coordination, and read each other's answers. So the message to the USB chip sometimes got lost, and it did not get its code. Now there is one shared lock for all mailbox calls. The buffers lie in the lowest memory, where the firmware surely sees them. If the USB chip still does not load its code, Pi4000 tries up to three times.

## v1.02

- **Power off, safer:** After the power-off command the Amiga keeps running briefly and writes its last data to the hard disks. Keyboard, mouse and joysticks no longer reach it from that moment. The window in the middle of the picture first says "Saving drives – please wait", then "You can switch off now". Only when the drives are quiet does the Amiga stop.

## v1.01

- **Power off:** The Amiga stops at once. A small window "Pi4000 is powering off" appears in the middle of the picture, below it first "Saving drives – please wait", then "You can switch off now". That applies to Fn+F10 / Ctrl+F10, to "Power off" in the F11 menu and to the button in the welcome window.

## v1.00

- **Pi 4 / Pi 400: USB keyboard and mouse work.** Pi4000 has its own driver for the USB chip VL805 of the Pi 4 and Pi 400. With it, the Pi 400's built-in keyboard, the menus and the welcome window work too.
- **Power off by key:** **Fn+F10** on the Pi 400 (the same key also switches it on), **Ctrl+F10** on other keyboards. Like "Power off" in the F11 menu: the drives are saved first, the menu shows when the power may be pulled. Also listed in F11 > Help > Keys.

## v0.99

- **Pi 4 / Pi 400: mailbox, third attempt.** Pi4000 now hands over the buffer with the bus address in the VideoCore's uncached area (0xC0000000 + address), as Linux does. Through the plain address the firmware's answer probably stuck in its own cache and never arrived in memory. The log now also shows at `[MBOX]` whether the firmware did not answer at all (timeout) or refused (refused).

## v0.98

- **Pi 4 / Pi 400: mailbox, second attempt.** The detour buffer from v0.97 is now written through the kernel's mapping of the real memory. Before, it went through a mapping where it was not certain the data really arrived where the firmware reads it. The first calls write into the log whether the firmware answers (`[MBOX]`).

## v0.97

- **Pi 4 / Pi 400: calls to the firmware (mailbox).** The Pi's graphics unit (VideoCore) can only read the first GB of memory. On the Pi 4, Pi4000's calls lie at about 3.7 GB though. The firmware therefore never saw them and never answered. That is why it never loaded the code of the USB chip VL805 either: the USB controller did not come up, and keyboard and mouse did not work. The calls now go through a buffer in low memory. That also concerns switching on Bluetooth.

## v0.96

- **Pi 4 / Pi 400 USB:** The PCIe link and the USB chip VL805 are now found. At the start the firmware loads the VL805's code and resets the chip doing so. The driver did not wait long enough for that and set the chip up too early. Now it waits for the firmware's answer and only sets up the chip after that.

## v0.95

- **Progress display on the first start:** now a narrow strip at the very top with small lettering and a thin bar. The boot picture stays clear.
- **Pi 4 / Pi 400 USB:** The driver read the addresses of the PCIe registers wrongly from the device tree (byte order) and therefore never started at all.

## v0.94

- **Pi 4 / Pi 400: keyboard, menus and welcome window.** A start marker was missing on the Pi 4: the Amiga was never considered "ready". That is why keys were never taken, the welcome window never opened, and the new USB driver waited endlessly for its start.

## v0.93

- **Log on the first start:** `amiga/sys/log.txt` stayed empty after the first start. The log wanted to write before the data partition was ready and then switched itself off entirely. Now it waits for the data partition.
- **Pi 4 / Pi 400 USB:** An error when addressing PCIe can no longer paralyse the USB core together with the log.

## v0.92

- **First attempt: USB on the Raspberry Pi 4 and Pi 400.** Keyboard and mouse hang there on the USB 3 chip VL805, which is attached over PCIe. There was no driver for it, which is also why the Pi 400's built-in keyboard did not work. Pi4000 now brings up the PCIe link itself, wakes the VL805 and drives it as an xHCI controller:
  - USB keyboards and mice directly on the Pi or behind the USB 2 hub of the Pi 4 or Pi 400
  - devices plugged in after the start are so far only found on free ports directly on the controller
- **Pi 4:** Menus and windows now also appear over an RTG picture, on a picture layer of their own as on the Pi 3.

## v0.91

- **First start with a progress display:** Pi4000 now only makes the data partition once the boot picture is visible. At the very top there is a blue-and-white box in the style of the menus. It shows what is happening (checking the card, making the partition, formatting, copying the starter files) and a bar with a percentage.
- **`amiga/` holds only folders now.** Pi4000's own files (`bm-amiga.ini`, `uhr.txt`, `log.txt`, `monitor.txt`, `bluetooth.txt`) now live in `amiga/sys`. On cards from older versions Pi4000 moves them there itself on the next start.

## v0.90

- **Raspberry Pi 4 / Pi 400: RTG picture on HDMI.** Up to now it only appeared on the Pi 3. On the Pi 400 the boot picture with the dots therefore stayed, because the AROS ROM opens its screen on the RTG card.
- **Keys for keyboards without F11/F12** (e.g. Pi 400). F11 and F12 keep working:
  - **Ctrl + Esc** = F11 (settings)
  - **Ctrl + Shift + Esc** = Shift+F11 (pause / resume the Amiga)
  - **Ctrl + Tab** = F12 (floppies)
  - **Ctrl + left Shift + Backspace** = restart the Pi
- The page F11 > Help > Keys, the welcome window and the README are adjusted accordingly.

## v0.89

- **Screenshots with the Print key:** Pi4000 saves the picture currently on HDMI (Amiga or RTG) as `ShotNNN.png` in the folder `amiga/scr`. Menus and messages are not in the picture.
- The key is also listed in F11 > Help > Keys.

## v0.88

- **F11 menu: new item "Help" (at the very bottom)** with three pages, switched with Left/Right:
  - **Files:** how large the data partition is and which files go into which folders under `amiga/`
  - **Keys:** all shortcuts, the handling of the menus and the keyboard joystick
  - **RTG:** Picasso96 with the built-in card "uaegfx" in three steps (only with your own Kickstart 3.x)

## v0.87

- **The AROS system is no longer in the image.** Without your own ROM only the free AROS Kickstart starts. You put your own Kickstart ROMs, HDFs, hard disk folders and ADFs into the folders under `amiga/` yourself.
- **The data partition PI4000 takes the whole SD card.** Pi4000 makes it on the first start. The image is thus only a few MB in size.
- **Welcome window at the start** (as large as the F11 menu). It shows the size of the data partition and which files go into which folders:
  - **Continue** closes the window for good (`willkommen=aus` in `amiga/bm-amiga.ini`)
  - **Power off** shuts Pi4000 down as in the F11 menu
- Note in the welcome window: RTG with Picasso96 does not work with AROS, only with your own Kickstart 3.x.
- The folder `amiga/hdd/RTG` is gone. The graphics card "uaegfx" is built in, and the Picasso96 installer sets it up itself.

## v0.86

- **Folder drives:** A second drive could block Wanderer, and then no drive was visible at all. That is fixed: the driver no longer waits for AmigaDOS's volume list.

## v0.85

- Second folder drive (removed again later in v0.87).

## v0.84

- **Faster RTG:** The built-in graphics card "uaegfx" now draws itself. It fills and inverts rectangles, copies blocks (moving windows, scrolling) and draws text and patterns. Before, the operating system did this work pixel by pixel.

## v0.83

- **AROS crash after starting Wanderer fixed:** Wanderer's stack (8 KB) overflowed and overwrote the saved state of another process. Wanderer now gets 128 KB before it starts.

## v0.77 – v0.82

- Folder drives accept change notifications (ADD/REMOVE_NOTIFY).
- Diagnostics in the log (`amiga/log.txt`) for crashes: registers, stack, code, task frame and stack limits of the tasks.

## v0.70 – v0.76

- AROS as the start system (AROS ROM of 7 Dec 2026). The folder drive can be opened as the boot drive.
- Loading animation: three round dots below the boot picture.
