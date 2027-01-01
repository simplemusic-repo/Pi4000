# Pi4000 – Changelog

Newest version at the top. Each section can be copied as it is into the text of a release.

## Next version

- **USB ports and the Pi 3's network chip for the Amiga (Beta): the kernel's part** (Pi 3 Model B). `usbamiga=` in `amiga/dat/bm-amiga.ini` names USB sockets that Pi4000 leaves alone, for example `usbamiga=eth,1,2,3`; `eth` is the Pi 3B's own Ethernet chip, which hangs on USB. Off unless it is set, and then nothing changes. One socket always stays with Pi4000, for a keyboard. What is plugged into the others is for a USB stack on the Amiga, by way of memory it shares with the kernel; that needs the Amiga driver `pi4000usb.device`. After an Amiga reset the ports of the devices that were in use are reset, as on a real controller. No sound cards or webcams (isochronous transfers). Not on other models: there the setting does nothing. Tests: `tests/test_usbown.c`, `tests/test_usbrelay.c`, `tests/test_pi3_usbown.c`.
- **Pi 3 USB: cancelled and long transfers.** A cancelled transfer now gives its channel and its buffer back at once; before, the channel could stay taken, and there are eight. Writes of more than one packet to a slow device behind a hub send every packet; before, only the first went out and the rest was reported as sent. Test: `tests/test_pi3_cancel.c`.

## v2.06

- **The Amiga's sound on a Bluetooth speaker (Beta)** (Pi 3, Zero 2 W, 4 and 400; by galp49893-dot, [#100](https://github.com/simplemusic-repo/Pi4000/pull/100)). **F11 → Bluetooth → Search speakers** finds and pairs one, **Speaker** connects and disconnects it; it is kept next to the controllers, and may come back by itself after a restart. Paula only for now: no AHI, CD music or floppy sounds. Tried on a Pi 4 and a Pi 400 with one speaker (EDIFIER R1700BT); controllers at the same time and the Pi 3 are not tried yet. To make it possible, everything for the radio now leaves through a buffer, so nobody waits for it. [How to](https://github.com/simplemusic-repo/Pi4000/blob/main/docs/SETUP.md#a-bluetooth-speaker-beta-v206).
- **F11 → Display → RTG 32 bit (Beta)** (all models; [#102](https://github.com/simplemusic-repo/Pi4000/issues/102), found by Amigamerlin). Pi4000's graphics card has its 32-bit modes in two kinds: ARGB, and since v1.73 BGRA for the 3D libraries. Asked for "any 32-bit mode", Picasso96 hands out BGRA, and AmiQuake and AmiQuake 2 (RTG) stop there with "No available video device". The new row leaves one kind out: **ARGB + BGRA** (as before), **ARGB only** (for these games) or **BGRA only** (PiStorm3D asks for that). Save, then restart the Amiga. In `bm-amiga.ini`: `rtg32=both`, `argb` or `bgra`; kept in each configuration.
- **Your own start picture may be Full HD** (all models; [#103](https://github.com/simplemusic-repo/Pi4000/issues/103), found by Amigamerlin). `start.png` or `start.jpg` with 1920 × 1080 was left out without a word on the screen: unpacking it takes more memory than Pi4000 has of its own. It now borrows the Amiga's Fast RAM, which is still idle at that moment. Without Zorro III RAM the old limit stays (1280 × 720 is safe).
- **New page: [games on the graphics card](https://github.com/simplemusic-repo/Pi4000/blob/main/docs/RTG-GAMES.md)** with tips for DoomAttack, JFDuke3D and AmiQuake ([#101](https://github.com/simplemusic-repo/Pi4000/issues/101), by Amigamerlin).

## v2.05

- **Network over the LAN cable (Beta)** (Pi 4 and Pi 400; wished for by ralph303 in [#98](https://github.com/simplemusic-repo/Pi4000/issues/98)). Plug a cable into the Pi's own socket: the Amiga's network, file page, network share, clock and update go over it. The cable comes before the WLAN, one at a time; when it is pulled, the WLAN takes over again. F11 -> WLAN / LAN -> **LAN cable** shows the speed and switches it off. New driver for the Pi 4's network chip (`machine/arm/bm_lan.c`, after FreeBSD's). Tested in QEMU with a copy of that chip: address from the router, 3 MB files both ways, ping and FTP from the Amiga both "behind the Pi" and with its own address, cable pulled and put back; changing between cable and WLAN with the real network code on the PC. **Not on a real Pi yet.** Pi 500, Pi 5 and Pi 3 later. [NETWORK.md](NETWORK.md). Tests: `tests/test_lan.c`, `scripts/test-lan-qemu.sh`.
- **Hard disks, CDs and floppies on a USB stick, also to start the Amiga from (Beta)** (Pi 4, 400 and 500). Images on a FAT32 or exFAT stick, in `amiga/hdf`, `amiga/iso` and `amiga/adf` as on the card or at the top of the stick, are in the same lists in F11 → Drives, with `USB:` in front, and in F12 under **[USB stick]**. Hard disks can be written to; floppies and CDs are read only. The SD card stays in the Pi. If the stick is missing, the Amiga starts with what is on the card and the setting is kept. A stick pulled out while in use can be plugged in again and the drive goes on; a different stick is never written to. Tested on the PC, and in QEMU: Workbench 3.1 started from an image on the stick, copied a CD and its own commands to it, all identical, and no sector outside the image was changed; the USB driver with a made-up stick, also pulled out while reading. **Not on a real Pi yet - use a copy of your image at first.** [USB-STICK.md](USB-STICK.md). Tests: `tools/tests/usb`, `scripts/test-pi500-usb-qemu.sh`.
- **CD images as `.chd` (Beta)** (all models; [#95](https://github.com/simplemusic-repo/Pi4000/issues/95), wished for by ralph303): a whole CD in one packed file, with its audio tracks. Put it into `amiga/iso` and choose it in F11 → Drives → CD0 like the others. All of `chdman`'s ways of packing a CD work (LZMA, zlib, FLAC, Zstandard, none); not a `.chd` that needs a parent, nor one of a hard disk or a DVD. `.iso`, `.cue` and `.bin` are read as before. Unpacked by libchdr (BSD). Tested on the PC with discs made by `chdman` 0.264 against their `.cue`/`.bin` (every sector, the music, 1500 broken files), and in QEMU with Kickstart 3.1 (files and audio tracks copied, identical); not on a real Pi yet.
- **RTG with AmigaVision: a new tool, RTG-Install** (`amiga/hdd/tools/rtg-amigavision`). AmigaVision's own startup file does not load Picasso96's driver, so after installing Picasso96 with "uaegfx" there were no RTG modes. A double-click adds it to `Saves:custom-startup`, which AmigaVision's updates leave alone; on other systems that do not load the driver, to `S:User-Startup`. Where the system loads it by itself, or it is in there already, nothing is changed. Tested in QEMU with Kickstart 3.1 and the commands of Workbench 3.1 (nine cases, AmigaVision's files made up after its sources), and with AmigaVision on a Pi 400.
- **F11 → Configurations is easier to read** (all models): a dot before each configuration, filled and orange for the one that runs, their names in white, and a line between them and Save as and Delete.
- **Each Amiga reset used up 64 KB of Pi4000's memory** (Pi 3 and Zero 2 W; by gheydon, [#99](https://github.com/simplemusic-repo/Pi4000/pull/99)): the block in which the Amiga and the USB driver exchange a stick's sectors was made anew at every reset and never given back. On a Pi 3B with 3.7 MB free it would have been gone after nearly 60 more resets. Now two blocks are used in turn. Tested in QEMU: nine starts, the free memory the same from the second on, and the stick read and written after each, also with resets in the middle of a transfer; and by gheydon on a real Pi 3B: eight resets in the middle of reading a stick. Test: `tests/test_um_board.c`.
- **The PC test for 16 hard disks builds with newer compilers** (`tests/test_many_drives.c`, for developers): it used `bm_hd_status()` without declaring it, which GCC 15 refuses. Nothing changes in the kernels.

## v2.04

- **Whole configurations under names of your own: F11 → Configurations** (all models). **Save as** keeps the Amiga as it is set up now under a name - "Workbench", "A500 games" -, up to 16. Each is a row; Enter twice, and the Pi restarts with it, once the Amiga's drives are quiet and the floppies are written. **Delete** takes one away. A configuration holds Kickstart, chipset, PAL/NTSC, RAM, CPU and Chip RAM speed, Compatibility, DH0-DH15, the disks in the drives, floppy turbo, the display settings, stereo and filter, and what the controller's buttons do. WLAN, Bluetooth, language, sound output, volumes, mouse speed, Pi clock and the learned controllers stay as they are. It changes only when it is saved again under its name; "running (changed)" says that something is different now. When a Kickstart, a hard disk image or a folder it needs is not on the card, the menu names it before the restart. The files are `amiga/config/setups/NAME.uae` and can be copied; an `.uae` of WinUAE works there too. Pi4000 still starts with `A4000.uae` alone, so nothing changes for who does not use it. **Tested on the PC**, changing over also in QEMU from Kickstart 3.1 to 1.3 with the real kernel; not on a real Pi yet. [SETUP.md](SETUP.md#configurations). Test: `tests/test_configs.c`.
- **Pi 4 and 400: an SD card that hangs while writing is back after about 12 seconds instead of one or two minutes** (issue #62, thanks to VelocityNL for the log). The log shows that the card says "I am writing" and never gets done; Pi4000 waited a minute for it, in one case twice, then started it again without success, and only then switched its power off and on, which helped at once every time. Now it waits ten seconds, once, and switches the power straight away. The block is written again afterwards, as before. The Pi 500 and Pi 5 wait ten seconds as well; the Pi 3 and Zero 2 W cannot switch the card's power and wait as long as before. **This makes the pause shorter; why this card hangs is not known, and it may still do so.** Tested on the PC with a made-up card that hangs as in the log (`tests/test_sd_hung.c`); the old code shows the same lines there as the log. Not tested with the real card.
- **Kickstart 1.3: the keyboard works after about 5 seconds instead of 20** (issue #91, thanks to katrav2 for the log; all models). Pi4000 lets the keyboard in once the driver of the hard disks has started. Kickstart 1.3 does not know the Zorro III board that driver sits on and never starts it, so the 20 seconds meant for a hang passed at every start, and F11 did nothing. Kickstart 2.0 and up, with or without hard disks, are as before. Tested in QEMU with Kickstart 1.3 and 3.1, not on a real Pi.
- **F11 → Menu → Language: Left goes back** (issue #90, found by xinteksik, with the fix; all models). Both arrows went forward. Test: `tests/test_lang_cfg.c`.
- **DragonRise SNES-style USB pads (0079:0011): left and right, second go** (pull request #92 by katrav2; all models). The pad's own description names its five bytes X, X, X, X, Y, and the cross is the fourth; Pi4000 took the first, which never moves. Linux hides this, as it replaces the description. katrav2 tested it on a Zero 2 W and a Pi 400. Changed while taking it over: it counts only for names that follow one another and are really there, so that pads which name fewer axes than they send, or two sticks, are read as before. Test: `tests/test_usb_pad_dragonrise.c`.

## v2.03

- **Up to 16 hard disks, DH0 to DH15** (pull request #88 by xinteksik; all models), in F11 → Drives and from an `.uae` file made for WinUAE with that many, such as the one of AGS_UAE_v30 with its twelve drives. Until now the first four were taken and the others left out. The first four stay units 0 to 3 of `bmhd.device`, the CD drive unit 4, the USB stick 5; the new ones are 6 to 17. Changed while taking it over: DH4 and up appear in F11 → Drives only when the one before is in use, so the list is no longer than before for everyone else; an image that is in the `.uae` twice becomes one drive, as two would write over one another; with up to four folder drives each keeps the same share of the list of files as before. xinteksik tested it with AGS on a Pi 400, without these changes. Here on the PC: twelve drives in QEMU with AROS, each written by the Amiga and read back. Tests: `tests/test_many_drives.c`, `tools/tests/hd`.
- **Game launchers made for UAE can set the CPU's speed** (pull request #87 by xinteksik; all models). With F11 → System → **Compatibility** on **UAE**, `C:uae-configuration` works; until now it ended with error 8000000B. Amiga Game Selector (AGS) calls it in many of its scripts. `cpu_speed real` with `cpu_multiplier` 2, 4 or 8 gives an A500, A1200 or A4000, `cpu_speed max` goes back to the speed set in F11. Other options are accepted without an effect. xinteksik tested it with AGS_UAE_v30 on a Pi 400. Test: `tools/tests/uaeahi`.
- **UAE-Control no longer crashes with Compatibility on UAE** (also by xinteksik): since v2.02 it was given an address with nothing behind it. Found in the program's source, not tried on the Amiga. Its own buttons do nothing.
- **8BitDo's mechanical keyboards again, now over their wireless receiver** (issue #82, thanks to mardn1978 for the log; all models). The receiver (2dc8:5201) promises the simple "boot" protocol of keyboards, but sends its own reports all the same, with one bit for every key. Pi4000 read them as key numbers: few keys did anything, and the wrong thing. Now the report layout such a keyboard describes is read as well, and used when its reports are longer than the boot protocol's 8 bytes. Other keyboards are read as before. The log shows the first unusual reports of a keyboard. **Tested on the PC with the key presses from the log, not with the real keyboard.** Tests: `tests/test_kbd_report.c`, `tools/tests/xhci`.

## v2.02

- **Sound with UAE's own AHI driver, `uae.audio`** (pull request #86 by xinteksik; all models). Systems made for UAE, such as Coffin R65, select it as soon as they take the machine for UAE, and it crashed here. With F11 → System → **Compatibility** on **UAE** it plays on HDMI now, in 16 bits and without installing anything on the Amiga. No recording; with the setting off nothing changes. xinteksik tested it on a Pi 400 on top of v1.97. Test: `tools/tests/uaeahi`.
- **"Fake identity" is called "Compatibility" now** (F11 → System; also by xinteksik), as it does more than show a card. Saved settings stay (`identify=` in `bm-amiga.ini`).
- **The menu in French, Italian and Spanish** (issue #85; by katrav2; all models), and in any language from a text file in `amiga/sys/lang`: F11 → Menu → Language. Changed while taking it over: the three languages are in the kernel, so that an update from the menu brings them; values such as "On" are translated between their arrows too; names of disks, networks, controllers and setups are never translated; a long text cannot write past its room; a language whose file is missing for once stays chosen. A few words were corrected. **Italian and Spanish have not been checked by native speakers yet: better translations and new languages are welcome as an issue.** Limits: western European letters only, the keyboard for passwords stays US, some texts with numbers stay English. [LANGUAGES.md](LANGUAGES.md). Tests: `tests/test_lang.c`, `tests/test_lang_cfg.c`.

## v2.01

- **Pi 4 and 400: an SD card that does not come back after an error has its power switched off and on** (issue #62, VelocityNL: one of five cards, a 128 GB one, stops answering while software is installed). Until now it was only started again, which a card that hangs does not hear. Not tested with such a card.
- **Keyboards by 8BitDo, and others like them** (issue #82, mardn1978; all models). Their USB side has a simple mouse, and the keys beside it without the simple "boot" protocol; next to a mouse Pi4000 did not look for keys. On the Pi 3 and Zero 2 W they were also taken for a controller, as everything with 8BitDo's number. **Tested on the PC with a made-up keyboard after published descriptions, not with the real one.** Test: `tools/tests/xhci`.
- **Real floppy disks on the Pi 3 and the Zero 2 W as well** (beta, read only; issue #54; by katrav2). Greaseweazle and DrawBridge work there with the same row in F11 → Drives. katrav2 tested both on a Zero 2 W behind a USB hub. Two faults of TinyUSB's serial driver were fixed on the way. Changed while taking it over: only these two adapters are opened, every other serial device on USB is left alone as before. [REAL-FLOPPY.md](REAL-FLOPPY.md).
- **Raspberry Pi 500 (and Pi 5 D0): Picasso96 screens with 256 colours** (pull request #83 by ozdemir-mehmet, with ideas of Foxxxxman's patch from issue #80). They were refused, and the grey Amiga screen stayed. The kernel turns them into 32 bit now, only the lines that changed. ozdemir-mehmet tested it on a Pi 500: Workbench and Doom work; after quitting Duke Nukem 3D the Amiga stood still, cause not known yet. The other models are as before. Test: `tests/test_pi500_rtg8.c`.
- **The flicker fixer is on when the menu says so** (issue #80, thanks to Foxxxxman; all models). Without its line in the `.uae` - so on every new card until the display settings were saved once - F11 showed "On", but the chipset did not know of it, and interlaced screens flickered.
- **F12 lists all floppies of a folder** (issue #84, apaczi; all models). The list ended after 256 entries, in the order of the card, so a folder with thousands of ADFs showed some of them only. It holds 8192 now. New for long lists: a letter jumps to the next name that starts with it, Shift + Up/Down turns a page. Test: `tests/test_long_names.c`.
- **DragonRise SNES-style USB pads (0079:0011): left and right work** (issue #81, found and fixed by katrav2; all models). The pad's first report has X at the very end, and that was taken for the middle. An axis that never leaves the end gives no direction. Test: `tests/test_usb_pad_dragonrise.c`.

## v2.00

- **An LED for the floppy drives** (a user's wish; Pi 3, 4 and 400). `led_floppy=` with a GPIO number in `amiga/dat/bm-amiga.ini`: lit while a floppy drive's motor turns, like the light on a real one. With the same number as `led_disk=` one LED shows hard disks and floppies. [LEDS.md](LEDS.md).
- **Real floppy disks from a Greaseweazle or a DrawBridge** (beta, read only; Pi 4, 400 and 500; issue #54, the wish of McCarthy83). F11 → Drives → **Real floppy** makes DF0 or DF1 a real 3.5" PC drive; it is off by default. The Greaseweazle part was tried by xinteksik (V4.1); **the DrawBridge driver and the support for the plain Greaseweazle F1 are by katrav2**, who tested 17 games and programs with both adapters on a Pi 4: 14 of them run. Guide and limits: [REAL-FLOPPY.md](REAL-FLOPPY.md). Changed while taking it over: a turn too long for its place in memory is refused (a drive far too slow), and saving the menu keeps the ADF noted for the drive. Tests: `tests/test_gw.c`, `tests/test_db.c`, `tools/tests/realdrive`.
- **Disk images with long names can be inserted** (issue #77, thanks to Whirlinurd; all models). The F12 list kept only the first 63 characters of a name and then looked for a file of that shorter name: "Could not read the image". It now keeps the name as the card has it, up to 95 characters, in folders as well. The same limit is gone from the lists of hard disk and CD images and from what is written to the `.uae`, so such a disk is there again after a restart. Test: `tests/test_long_names.c`.

## v1.99

- **Copies of the Switch Pro Controller that paired, but whose buttons did nothing** (Bluetooth, all models; seen with one on a Pi 400). The log shows that it answered both commands of the start and then never sent a report. If a Switch controller sends nothing for a second, it now gets the longer start that Linux uses; if it still sends nothing, the simple report mode is set and its state is asked for again and again, as every answer carries the buttons. Controllers that send at once get exactly the commands they got before. Tested on the PC with made-up controllers (`tests/test_bt_switch.c`). **Which of the steps helps this one is not known before it is tried on the Pi; the log says it.**
- **FTP in the "active" way works behind the Pi** (issue #71, PTz0uAH; all models). Older Amiga programs such as the FTP of Directory Opus tell the server to call back for every list and every file. The address they gave, 10.0.2.15, exists only inside the Pi: the login worked, and the lists stayed empty. Pi4000 now puts its own address into that command (PORT, EPRT) and lets this one server in, as home routers do. Before, only "passive" worked, or F11 → WLAN with an own address in the home network. Encrypted FTP still needs "passive", and so does a server out in the internet when the home router does not help with FTP itself. Tested on the PC with real FTP programs through the real code, also with lost packets (`tools/tests/ftp`); before, the same test failed. **Not tested on a real Pi or with Directory Opus yet.**
- **Picasso96 draws at full speed when the CPU is set to a slower one** (issue #74, thanks to Whirlinurd; all models). With F11 → System → CPU speed at 68020 14 MHz or below, windows, text and scrolling built up visibly from top to bottom. The built-in card uaegfx draws with 68k code, and the brake held that back too; a real graphics card has a blitter of its own. The card's code no longer counts for the brake. Everything else runs at the speed that is set, before, during and after drawing. At full speed nothing changes. Tested on the PC (`tests/test_v137_cpu_speed.c`, `tools/tests/m68k`). **Not tested on a real Pi yet.**
- **A folder with only the Mac's own files left in it can be deleted.** The Mac leaves files such as `._name` and `.DS_Store` in folders. Pi4000 did not list them, but counted them when the folder was to go: "not empty", with nothing to be seen in it. They go with the folder now. Any other file or folder in there still keeps it, and nothing is touched then. The network share also shows other names with a dot in front (`.backdrop`), so that nothing invisible is in the way. This is very likely why the Mac Finder said "in use" every other time when a folder on the share was replaced: the first try emptied the folder and failed at the folder itself, the next one copied into the empty folder. The log names what keeps a folder from going. Tested on the PC on FAT32 and exFAT and over the network with smbclient (`tools/tests/smb/macdir.sh`); before, the same test failed. Not tested with a Mac.

## v1.98

- **WLAN: the search for networks works without a saved one** (issue #73, thanks to pentode1 for the log; all models). F11 → WLAN → Network said "No network found" within a moment, every time. A search has a limit of 15 seconds, and it was compared with a time taken before the search began: the search counted as too long at once and ended, while the chip was still sending what it had found. The search for a network that is already saved goes another way and was not affected, so this hit new cards. The fault has been in there since v1.28; why the same Pi found its networks with v1.66 is not certain. On the PC with the real driver: before, nothing found; now the network is found, a second search too, and a chip that never ends is given up after 15 seconds (`test_v187_wlanhang.c`). **Not tested on a real Pi yet.**
- **New: F11 → Bluetooth has a switch at the top** (all models), as WLAN has. It acts at once and is kept for the next starts, no Save needed. Off: a connected controller is hung up, none is let in, nothing is searched; the pairings stay. On again, a paired controller comes back by itself. Until now this could only be set in `bm-amiga.ini` (`bluetooth=off`). If it was off at power-on, the radio is started when it is switched on, which takes a few seconds. Tested on the PC with the real driver against Google's Bluetooth and an LE controller (`tools/tests/btle`). **Not tested on a real Pi yet.**
- **Folder drives: no more "not enough memory" with thousands of files** (issue #65, thanks to Whirlinurd for the photo). GamesMenu's AddGames on a collection of about 2,500 WHDLoad games ended with this message while more than 600 MB were free. Pi4000 gives every file and folder of a hard disk folder a number when the Amiga touches it, there are 8,192 of them, and none was given back before a restart. After that every further file got this error. Now, when a drive has used up its share, the Amiga's side says which files it still has open or locked, and all others are free again. On the PC 13,600 files and folders in one go: before, everything after about 8,200 failed, now all are read and written, and the file system is clean afterwards. New PC test `tools/tests/hdkeep`. HDF images never had this limit. **Not tested with GamesMenu itself yet; that this is the cause of issue #65 is likely, not proven.**

## v1.97

- **USB keyboards without the boot protocol work** (all models), such as adapters for real Amiga keyboards made with an Arduino Leonardo or Pro Micro. Until now Pi4000 took only keyboards that offer the simple 8-byte boot report, as those of the shop do, and said "no keyboard, mouse or gamepad" to the others. Now it reads from the keyboard's own description where its keys are (new `bm_kbd.h`). A mouse on the same adapter works on the Pi 4, 400, 500 and 5; a joystick on the same adapter works too. Nothing changes for other keyboards and controllers. The menu without F11/F12: **Ctrl + Esc**, the floppies **Ctrl + Tab**, as on the Pi 400. Tested on the PC with the real driver of the Pi 4 to 5 and the layout of the Arduino libraries (`test_kbd_report.c`, `tools/tests/xhci`). **Not tested with a real adapter yet, on any model.**
- **SD card: a card that is busy with itself is waited for** (issue #62, thanks to VelocityNL for the photos). Installing many small files into a hard disk folder on a Pi 3 ended with "Volume Data has a read/write error", then nothing went to the card any more. The times on the photos say that the card still answered, but was busy for longer than the five seconds it had; Pi4000 then reset it in the middle of its work, and it did not come back. Now it is waited for as long as it says "busy", up to a minute, and the screen says "SD card is busy, please wait". It is asked less often meanwhile. On the Pi 4, 400, 500 and 5 the same patience.
- **Pi 3 and Zero 2 W: writing several blocks as Linux does it** (issue #62): without telling the card their number first (CMD23), and with a stop command after them. v1.95 and v1.96 told it. Reading stays as it was.
- Both tested on the PC with the real driver against a made-up card that is busy for 3 and for 40 seconds and for ever, and in QEMU with the Pi 3's own controller. **Not tested on a real Pi 3 yet; that this is the cause of issue #62 is likely, not proven.**
- **Xbox controllers pair over Bluetooth while the Pi is on a 2.4 GHz WLAN** (pull request #72 by CooLajz, found and tested on a Pi 4 with an Xbox One 1708 and an Xbox Series 1914): F11 found them, but the menu stayed at "connected, pairing..." and the light went on blinking. WLAN and Bluetooth share one radio; after joining a 2.4 GHz network the WLAN chip is now told to leave Bluetooth more room (`btc_params` 51, in the chip's memory only). Before, all 16 tries failed, now both paired at the first one, and they come back faster. Only for the BCM43455 with the firmware on the card (Pi 3B+, 3A+, 4, 400 and 500), not with a 5 GHz network and not with Bluetooth switched off. **Not measured: whether WLAN is slower with it. Not tested on the other models.**

## v1.96

- **New: USB controllers on the Raspberry Pi 500 and Pi 5** (issue #68, thanks to GK-ICP for the report and the log). Until now their USB driver knew keyboards, mice, sound devices and sticks only and said "no keyboard, mouse or gamepad" to every controller. They take the same ones as the Pi 4 and 400 now, two at once, in any socket, plugged in at any time; F11 → Controller, Controller setup and CD32 pad work with them. The two USB controllers inside these models each count their devices from 1; the two places for controllers tell them apart. Tested on the PC with the real driver and made-up controllers on both, and in QEMU with keyboard, mouse and hub. **Not tested on a real Pi 500 or Pi 5 yet.**
- **Raspberry Pi 5: the first report of a real one, and it runs** (GK-ICP, v1.94, issue #68). It stays a beta.
- **Changing a floppy works again when the kernel's memory is nearly full** (pull request #69 by hrwath; all models; seen on a Pi 500 with four disks in and WLAN on). The new disk needed its memory while the old one was still in; F12 said "Could not read the image", showed the drive as empty and took the disk out of the `.uae` file, while the Amiga still had it. Now the new disk takes the old one's memory. If a change fails all the same (an HD disk for a DD one), the old disk stays in, in the menu and in the `.uae` file too, and the message is "Not enough memory - eject a disk". New PC test `test_swap_memory.c`. Tested on a Pi 500 with four disks in and WLAN on; **not tested on the other models.**
- **Floppy images have memory of their own** (pull request #69 by hrwath, all models): 12 MB of the Pi's RAM outside the kernel's 16 MB. With four floppies in at power-on, v1.94 on a Pi 500 had 2,744 KB left for everything else: WLAN found no room for its firmware, and after an Amiga reset there was no hard disk ("[BM-HD] no memory for the page", 297 KB free). In return the Amiga has 12 MB less of the Pi's memory. New PC test `test_disk_memory.c`. Tested on a Pi 500 with four floppies in at power-on: WLAN connects, and the hard disk is there after an Amiga reset. **Not tested on the other models.**
- **Screenshots of the Amiga's own screen work with little memory free** (pull request #69 by hrwath, all models; seen on a Pi 500 with four floppies in: "Screenshot: no picture"). The picture was copied whole first, 1.3 MB. If that does not fit, it is now read line by line while the file is written, as Picasso96 screens have been since v1.45. New PC test `test_shot_memory.c`. Tested on a Pi 500 with four floppies in; **not tested on the other models.**
- **WLAN says "Not enough memory" when that is the reason** (pull request #69 by hrwath, all models): the menu showed "Firmware missing (amiga/wlan)" although the file was there; the log now names the file and its size. New PC test `test_wlan_memory.c`.
- **New: AHI sound straight on HDMI** (issue #70, patch and test by xinteksik on a Pi 400 with Coffin R65 and AmigaAMP; the driver `aga-hdmi.audio` 6.3 is by Astair86, from AGA-Storm 1.129). Programs that play through AHI can go to HDMI in 16 or 24 bits instead of through Paula's four 8-bit channels. The kernel had the input for it, but with the virtual chipset as the machine nothing reached it. The driver and how to install it are in `amiga/hdd/tools/ahi`; it needs **AHI 6** on the Amiga (Aminet: driver/audio/m68k-amigaos-ahiusr.lha). Without the driver nothing changes. HDMI only, not the headphone jack or a USB sound card; F11's volume applies. New PC test `test_ahi_port.c`. **Not tested on the other models.**
- **New: F11 → System → Fake identity: Off / UAE** (issue #70, by xinteksik). Some software only starts, or starts further, when it believes it runs on UAE; Coffin is the best known. With **UAE** the Amiga shows one more expansion card, of manufacturer 2011, which is what such software looks for (`DetectUAE` in Coffin). The card is a name plate without a function, and the machine stays the same Amiga. **Off as shipped**; it takes effect after a restart (`identify=uae` in `bm-amiga.ini`). Leave it off unless a program needs it: one that then uses UAE's own functions can crash, for example Coffin's sound driver `uae.audio` – the new driver above takes its place. Seen on a Pi 400 with Coffin R65 by xinteksik; not tested on the other models.

## v1.95

- F11 → System: the row **Version before** is gone again. The files of the version before still lie in the folder `previous` on the drive PI4000-BOOT, in case a version does not start ([SETUP](SETUP.md#updating)).
- **Copying from the network onto the SD card is faster** (issue #66, thanks to Munjetta; Pi 4, 400, 500 and 5; FTP, SMB and all other protocols, also copies from a PC to the share): while the card wrote, nobody looked after the WLAN chip, about a third of the time. Now the driver fetches what comes in while it waits for the card; the order stays. In a model of such a copy on the PC with the real WLAN code that is 20 % more (3.7 → 4.6 MB/s). **Not measured on a real Pi yet.** The Pi 3 has another card driver and stays as it was.
- **Raspberry Pi 3: the WLAN chip that stops while large files are copied from the share** (issue #61, thanks to VelocityNL for the log): it fell silent four times in five minutes, without an error in its own log. **The cause is not known yet.** One difference to Linux and Plan 9 is gone on this chip: data frames go to it at their own length instead of being filled up to whole blocks.
- **If a WLAN chip stops, it is back sooner** (all models with the Pi's own WLAN): noticed after 1.5 instead of 3 s, the second join 1.2 s earlier. The log now also tells what the access point answers to a join, how long it took, and whether the Pi's voltage was too low.
- **Trouble with the SD card is shown on the screen** (issue #62, all models): a card that does not answer any more cannot take the log either, so it ended without a word. Now a line at the bottom says that the card was started again or is silent, with the error number and the sector, also when core 2 hangs. A photo of it helps. **The cause of issue #62 is not known yet**: the same installation, 6,000 files on a card of the same size, runs without a fault on the PC, and the file system is clean afterwards.
- **Raspberry Pi 3 and Zero 2 W: the SD card gets many blocks with one command** (issue #62), as the other models have since v1.36 and as Linux does it: until now every 512 bytes were a command of their own, up to a thousand writes a second – slow, and hard work for a card. Small consecutive accesses of the Amiga's hard disk images go together as well, as on the other models since v1.62. If a card or the controller does not take it, Pi4000 goes back to single blocks by itself. Tested in QEMU with the Pi 3's own controller, little and big endian, with and without a block count (CMD23), and with broken-off transfers.
- Raspberry Pi 3: after a failed transfer nothing of it can stay in the controller's buffer any more; it could have come in front of the next one's data without any error.
- The update from the menu is confirmed on a real Pi 400 (v1.93 to v1.94 over WLAN: download, installation and restart).

## v1.94

- **New: update from the menu** (F11 → System → Pi4000 update, all models, needs WLAN). It asks GitHub for a newer version, shows what is new or fixed in every version since this one, and installs it when you choose "Install". A bar shows how far it is; meanwhile everything else is locked. At the end it asks "Restart?" and the only answer is "Yes".
- **The Pi stays able to start, whatever happens.** The package is checked against the SHA-256 that GitHub names, the new files are written next to the old ones and read back, and only then they change places, each with a single write to the card. If the power goes in the middle, the next start finishes the change. Tested on the PC with a power cut before every single write of the change.
- **The version before can be put back**, with the row below (F11 → System → Version before), without WLAN too, or on a PC: its files are in the folder `previous` on the drive PI4000-BOOT.
- **A warning in red** if a version makes the settings useless, or if it needs the full image.
- Only GitHub is contacted, over an encrypted connection with checked certificates, and only when the window is opened. Nothing about the Pi or its user is sent.
- **The update package is a ZIP now** instead of 7z (`Pi4000vX.XX-update.zip`): the same file for the menu and by hand, and every PC opens it without an extra program. It holds everything that changed since v1.93, so versions may be skipped.
- **The log has a switch in the menu** (F11 → System → Log): on and off at once, no Save needed, and it stays that way for the next starts. The file `amiga/sys/log.txt` is made by Pi4000. Switched off, a file that is there stays and is left alone. If the switch was never used, an empty file switches the log on, as before – for a Pi without a picture.
- F11 → System: a line sets the update's rows apart.
- FAT32 cards: a file deleted at the moment the power went could come back under its short name (`KERNEL~1.IMG`). The short entry goes first now.
- New tests: `tools/tests/update` (the update with power cuts, the connection on the PC and in the kernel's big-endian, all of it in QEMU). Looking for a new version works on a real Pi 400 over WLAN. **Not tested on a real Pi yet: the installation.**

## v1.93

- **Raspberry Pi 500: Bluetooth controllers** (F11 → Bluetooth), as on the other models, but **one at a time**: a second one is refused while one is connected, and the menu says "only one controller". Two for two players are on the [roadmap](../ROADMAP.md). It is on from the start, because `bluetooth=on` is what the settings file for all models says; `bluetooth=off` in `amiga/dat/bm-amiga.ini` switches it off. Tested on a Pi 500 with one PS4-type controller: pairing, buttons, coming back by itself, also after a restart and an Amiga reset, and sessions of 65, 44 and 27 minutes with WLAN on. New PC test `test_bt_pi500.c`. **Not tested: a real second controller, other makes, controllers with Bluetooth LE on a Pi 500.** Nothing changes for the other models. Details in [docs/PI500.md](PI500.md#stage-5-bluetooth). Contributed by **hrwath** (#64).
- **Raspberry Pi 5 (beta): Bluetooth comes along**, as it runs the same kernel and its radio is connected the same way (device trees compared). **Not tested on a real Pi 5.**

## v1.92

- **New, BETA (experimental): Raspberry Pi 5, only the newer board** ("Rev 1.1", chip BCM2712 stepping D0). It starts the Pi 500's kernel with its own device tree. **Not tested on a real Pi 5 yet**, it may not start at all; reports are very welcome. The same things are missing as on the Pi 500: Bluetooth, USB controllers, CRT effects, the GPIO pins.
- **The older Pi 5 ("Rev 1.0", chip C1) is not supported.** Pi4000 should say so on the screen there instead of staying black, and the LED flashes in groups of seven.
- All memory sizes of the Pi 5 are taken, from 1 to 16 GB. The kernel asked for more than 4 GB before, as every Pi 500 has.
- A fan in the Pi 5's own socket is switched on at 60 °C and off below 50 °C, at full speed. New PC test `test_v192_pi5_fan.c`.
- A Pi 5 needs the full image once. For all other models the update package is enough: the new part of `config.txt` is for the Pi 5 only.
- Checked in QEMU: the start with 1 GB and 2 GB of memory and the message for the older board. Nothing changes for the Pi 3, Zero 2 W, 4 and 400; on the Pi 500 only the reading of the chip version and the memory sizes at the start is new.

## v1.91

- **New: Fast RAM can be switched between Max and 8 MB** (F11 → Memory, all models; asked for by alynna in issue #63). **Max** is the default and what it always was: the Zorro III card and the Pi's own memory. **8 MB** is a Zorro II card below 16 MB and nothing else, as many a real A4000 had one, for old programs that only know 24-bit addresses. It needs a restart. In the `.uae` file it is `fastmem_size=8` with `z3mem_size=0`, as in WinUAE.
- The menu row that showed the size of the Zorro III card is now called **Zorro III RAM**.
- Checked in QEMU with AROS and with Kickstart 3.1 (40.68). New PC test `test_v191_z2ram.c`: changed code in the card is seen at once. **Not tested on a real Pi yet.**
- **Bluetooth controllers: buttons no longer go dead in the middle of a game** (all models with Bluetooth): the radio may pass a controller's report on in several pieces, and can begin with that at any moment. Pi4000 read only the first piece and threw the report away as damaged. Now the pieces are put together. Seen on a Pi 500 with a Bluetooth test kernel and a PS4-type controller (`packets come in pieces (54 of 83 bytes)` in the log), and played there since, in sessions of 65, 44 and 27 minutes. New PC test `test_bt_pieces.c`; the driver of v1.90 fails it. **Not tested on a Pi 3, Zero 2 W, 4 or 400 yet.**
- **Paired Bluetooth controllers that connect but then only blink** (all models with Bluetooth): some PS4-type controllers wait for the other side to open the channels when they come back. Pi4000 waited too, and nothing happened. Now it opens them after 0.7 seconds. One that has no channels and sends nothing after 10 seconds is hung up, so that the menu does not say "connected" for ever. Seen and tried on a Pi 500 with a Bluetooth test kernel (`opens no channels, so we do` in the log). Its behaviour with controllers that are slow, or open their channels themselves just then, was tried on the PC only. New PC test `test_bt_waits.c`; the driver of v1.90 fails it. **Not tested on a Pi 3, Zero 2 W, 4 or 400 yet.**
- **A Bluetooth controller that calls and is gone at once no longer keeps its place** (all models with Bluetooth): until the next start, one of the four places was taken, and paired controllers with Bluetooth LE were no longer looked for, so they did not come back by themselves. Found while reading the code for the Pi 500 and shown on the PC (`test_bt_place.c`; the driver of v1.90 fails it), not seen on a real Pi. A connection from a controller that has no place (it called twice, and one call was refused) is ended, not left hanging. A Pi 500 test kernel with the first change ran without trouble, but the case itself did not come up. **Not tested on a Pi 3, Zero 2 W, 4 or 400 yet.**

## v1.90

- **PS4 controllers over Bluetooth: a damaged report is dropped however long you play** (all models with Bluetooth). The count of good reports had 16 bits and was back at 0 after 65,536 of them, about every 17 minutes; a damaged report that came right after could press buttons nobody pressed. The count now has 32 bits. New PC test `test_bt_crc_wrap.c`; tested on a Pi 500 for 44 minutes. Not tested on a Pi 3, Zero 2 W, 4 or 400 yet.
- Some internal changes and small fixes.

## v1.89

- **WLAN: the chip stopped again and again while a lot was copied from the share** (issue #61, thanks to VelocityNL for the second log; all models with the Pi's own WLAN): v1.87 did start it again, five times in two minutes, until the PC gave up. The chip's firmware had not crashed, it just took and gave nothing any more. Pi4000 did not listen to the chip in one point: it says in every frame when it wants no more data, and Pi4000 passed over that and went on sending. Now it waits, as Linux does.
- The last free place for a frame is kept for the small command that brings a frame the chip has overlooked to its notice. Before, data could take that one too, and then nothing could go on.
- The chip no longer changes between several access points of the same name by itself (there are three in that report). Pi4000 picks the strongest one, and searches again if it is lost.
- Should the chip stop all the same, the network is back sooner: the first join after it was started again always failed there, and the next try came 5 seconds later. Now it comes after 1.5 seconds.
- log.txt says how often and how long the chip held the data up.
- Checked on the PC with a made-up chip: the test fails without the first two changes. **That the chip stopped because of this is likely, but not proven, and it has not been tested on a real Pi yet.**

## v1.88

- **Installing software to a folder drive: "Please replace volume Data in any drive", then everything stands still** (issue #62, thanks to VelocityNL for the log; seen on a Pi 3): two faults of ours met there. When the SD card failed at a write, Pi4000 told the Amiga error 218, which AmigaDOS reads as "the disk is not there" - hence the question for a volume that was there all along. Now it is 296, a read/write error, and "Retry" makes sense.
- **The SD card gets a second chance** (all models): a transfer that failed three times used to leave the card's controller stuck, so that every later access failed too, even the one to log.txt. Now controller and card are started again, as at power-on, and the transfer is done once more. If the card stays away, it is asked again every three seconds; another card put in its place is never written to.
- A card may now be busy with itself for five seconds instead of one, as cards can be after many small writes.
- What made the card fail in the first place is not proven: the log ends where the card stopped taking data. From now on log.txt says so when a card is started again.
- New PC test `test_v188_sd_again.c`: the real Pi 3 driver with a made-up controller and card; the driver of v1.87 fails it. The Pi 4 driver passes its test in QEMU as before. **Not tested on a real Pi yet.**

## v1.87

- **Xbox controllers over Bluetooth: connected, but blinking and dead** (issue #60, thanks to Munjetta for the log; Pi 3, Zero 2 W, 4 and 400): when pairing, Pi4000 now also tells a Bluetooth LE controller who it is. Without that an Xbox controller takes the pairing for half done: its light goes on blinking, it sends nothing, hangs up after about 150 seconds and forgets the Pi. The same is known from Linux on the Raspberry Pi. **A controller paired with v1.85 or v1.86 has to be paired once more:** F11 → Bluetooth → forget all, controller into pairing mode, search, pick it.
- A Bluetooth LE controller picked in the search is always paired anew. One that hangs up twice in a row as soon as it is connected has lost its pairing: the Bluetooth row then says "pair it again: search first" instead of trying for ever.
- **Copying from the share no longer ends the network** (issue #61, thanks to VelocityNL for the log; seen on a Pi 3, all models with the Pi's own WLAN): after 50 seconds of copying at 2 MB/s the WLAN chip's firmware stopped - no frame in, no room for one out - and Pi4000 waited for it for ever. Now it notices within a few seconds, starts the chip again and joins the same network; address and connections are kept meanwhile, so that a copy can go on. If the chip is not back within a minute, the network is given up as before.
- What may have stopped it: while many small files were copied, Pi4000 sent the chip a small command after each pause without waiting for the answer to the last one. Now there is never more than one of them on the way, as with Linux. Whether that was the cause is not proven: log.txt now has the last words of the chip's firmware, should it happen again.
- LE controllers report every 7.5 to 11.25 ms (up to 15 ms before).
- log.txt has a part of its own for Bluetooth, with the time of every line. Before, the messages of the hard disks washed them out within seconds.
- Checked on the PC against Bumble, whose made-up controller now stays silent like the real one until it knows who we are: with v1.86 every button test fails, now all pass. **Not tested with a real Xbox controller yet.**
- WLAN: new PC test `test_v187_wlanhang.c`, the real driver with a made-up chip. **Not tested on a real Pi 3 yet.**

## v1.86

- **Bluetooth LE controllers: connected in the menu, but dead in games** (issue #60, thanks to Munjetta; Pi 3, Zero 2 W, 4 and 400): Pi4000 asked the controller to send its buttons by itself, but never read them once before that. Real Xbox controllers say yes to this and then stay silent. Now every report is read first, then switched on, for all Bluetooth LE controllers and each time one comes back. Classic Bluetooth controllers work another way and are not touched.
- The Bluetooth row says "connected" for a Bluetooth LE controller only when it is ready to be used, and the log.txt says of every report whether it was read and switched on, and when a controller stays silent.
- Checked on the PC against Bumble, whose made-up controller now stays silent like the real one until it is read: with v1.85 every button test fails there, now all pass. **Not tested with a real Xbox controller yet.**
- **Absolute Inebriation: no more bright dashes beside the turning boxes** (issue #58, thanks to vanfanel; all models): when a program switches bitplanes off in the middle of a line, a block that has been fetched but does not show yet is now drawn with the planes that are on when it begins to show, as the Amiga's Denise chip does it. Before, planes already switched off still showed in that block. What is on the screen by then stays as it was.
- Checked on the PC: of 140 pictures of Absolute Inebriation only the box scene changed, of 180 pictures of Rampage none. New test `test_v186_planes.c`. Not tested on a real Pi yet.
- Known limit: the late parts of Absolute Inebriation need a 68000 of exactly the A500's speed. The demo writes its next copper list over the one the copper is still waiting in, and with any other CPU speed it can crash there.

## v1.85

- **Controllers with Bluetooth LE** (issue #60, asked for by Munjetta; Pi 3, Zero 2 W, 4 and 400): the Xbox Series X and S controllers, Xbox One controllers with newer firmware and many recent ones of other makers only speak Bluetooth LE, and the search never saw them. Now F11 → Bluetooth finds them, pairs them (Secure Connections, or the older way when a controller knows no other) and reads them as they say themselves, like the classic ones since v1.80: stick, D-pad, all buttons, triggers and the Xbox button. They come back by themselves when they are switched on; "forget all" removes them too.
- The search takes 4 seconds longer: first the classic controllers as before, then those with Bluetooth LE. While a paired LE controller is away, the radio listens for it a small part of the time; without one paired nothing runs in the background. Classic controllers go their way as before.
- If a controller has been paired with another device since, it is not taken from that one: it has to be searched and picked again.
- An older Pi4000 on the same card shows LE controllers in its list, but cannot use them.
- Checked on the PC against Google's Bluetooth stack Bumble in the part of an Xbox controller (`tools/tests/btle`: found, paired both ways, every button, off and on, removed, with a fixed and with a changing address), the sums against the examples of the Bluetooth specification (`test_v185_lecrypt.c`), and with nonsense from the air (`test_v185_btle.c`). **Not tested with a real controller or a real Pi yet.**

## v1.84

- **WaitNet no longer gives up when the Amiga is quick** (issue #59, thanks to Munjetta; all models, since v1.54): Pi4000 switches the WLAN on about 9 seconds after the start. A `WaitNet` in `S:User-Startup` that ran before that was told "the WLAN is off" and ended at once, so whatever followed `If NOT WARN` - mounting a NAS - was skipped on the first start and worked after an Amiga reset. How soon the Amiga gets there depends on its Workbench; the Quick start of v1.77 makes it likelier, but it also happened without it. Now `WaitNet` waits until the WLAN is really on or off.
- **WaitNet also waits for the Amiga's own address** (issue #59, thanks to Munjetta; all models): with F11 → WLAN → Amiga in network → **Own address**, the Amiga asks the router for its address only once the Pi's WLAN is up. `WaitNet` looked at the Pi alone, so a NAS mounted in `S:User-Startup` could still come a few seconds too early, and people had to find out a fitting extra `Wait`. Now `WaitNet` goes on one second after the Amiga has its address, or after 15 seconds at the latest. The command itself is the same, nothing has to be copied again. Nothing changes behind the Pi, with a fixed address, or when no TCP/IP stack has been started yet.
- New PC test `test_v184_waitnet.c` with the real network code. Not tested with a real NAS yet.

## v1.83

- **A removed Bluetooth controller stays removed** (issue #56, thanks to snummelruff; Pi 3, Zero 2 W, 4 and 400): F11 → Bluetooth → Paired → "forget all" emptied the list, but a connected controller stayed connected, and any controller that called was let in and paired itself anew at the press of a button. Now the connected ones are let go, and only controllers that are paired, or were picked in the menu within the last minute, get in. To use a removed one again: put it into pairing mode, search, pick it. When a controller that is not paired calls, the status row says "not paired: search first".
- **The controller's name instead of "connected: ?"** (issue #56): a controller that connected by itself was never asked for its name. Now it is, each time. The name is kept with the pairing, and a "?" saved by an older version is replaced. A controller switched to another mode (8BitDo) shows its new name and is read accordingly.
- A controller that has a separate Bluetooth address for each of its modes has to be paired once in each mode.
- New PC test `test_v183_btpair.c`, with a made-up radio. Not tested with a real controller yet.

## v1.82

- **No more wrong colours at the bottom of the picture when a game scrolls** (issue #57, Toki, thanks to vanfanel; every Pi): Toki starts to draw its next picture into the screen memory still being shown, as soon as the beam is near the bottom. A real blitter is too slow to catch the beam up, so nobody sees it. Pi4000 has the result of a blit in memory at once, and the lowest lines came with parts of the next picture in them. Now the display sees the old contents until a real blitter would have got there; programs see no difference. Other games that draw close behind the beam gain from it as well.
- **No more black vertical lines in the zoom of Absolute Inebriation** (issue #58): the demo clears a column of pixels with one blit and fills it again with the next, both without waiting. The display now gets to see only what both have made of it.
- New PC test `test_v182_blitbeam.c`, and the test bench can run simple WHDLoad slaves (`DEMO_SLAVE`). Checked on the PC with Toki as ECS with a 68000 and as AGA with a 68020; hundreds of pictures of the demos Rampage and Absolute Inebriation compared before and after: only the faulty ones changed. Not tested on real hardware yet.

## v1.81

- **Smooth scrolling: HDMI lockstep as a second way** (issue #51, asked for by vanfanel; Pi 3, Zero 2 W, 4 and 400; not on the Pi 500): F11 → Display → Smooth scrolling now has **Off**, **On** (since v1.75: the Amiga follows the display and runs 0.16 % faster) and **HDMI lockstep**: the Amiga keeps its exact speed and pitch, and each HDMI frame is made a few invisible lines longer instead. Some monitors go black for a moment when that number changes, about every 20 to 40 seconds with 1080p and 720p - for those **On** is the better choice. With a picture HDMI cannot follow (PAL on 60 Hz, NTSC on 50 Hz, the rare games with 312 lines) nothing is changed, and the menu says "inactive".
- It is not the lockstep of v1.13 to v1.23 again: in a simulation that one only held at 1080p, with 720p and 576p it went on repeating pictures. The control is written anew (`bm_lockstep.h`): it measures over many pictures and changes the timing less often.
- New PC test `test_v181_lockstep.c`: seven display modes, 40 runs of ten minutes each, and 60 games in a row with late pictures: no repeated picture once settled (it takes up to a minute), 2 to 30 changes of the timing in ten minutes. Not tested on real hardware yet.
- **Blits last as long as on a real Amiga** (issue #58; every Pi): lines drawn by the blitter counted as twice as long as they are (8 instead of 4 colour clocks a pixel), and a blit started by the copper was timed by the Pi's clock instead of the beam. Virtual Dreams' demo Absolute Inebriation draws whole pictures from its copper list, just in time for the end of the frame: edges were missing and faces were filled wrongly. On the PC they now come out right. Games and demos that draw many lines with the blitter can get faster. New PC test `test_v181_copblit.c`.
- Absolute Inebriation is written for the exact speed of a 68000 (it even uses the stack pointer as a data register while interrupts are on), so please set F11 → System → **CPU speed** to **68000** for it. Even then it may stop in a later part: on the PC that depended on how quickly interrupts reached the CPU. Also open: short bright dashes at the left of the turning boxes, and the black vertical lines in the first zoom, which did not appear on the PC.
- **The copper's SKIP compares at the right moment** (issue #58, thanks to vanfanel; every Pi): TEK's demo Rampage broke up and hung as soon as its second scene began. It repeats lines of its copper list and leaves that loop with a SKIP at the very end of a line. A real copper compares while it fetches the next instruction, and by then the beam is on the next line; Pi4000 compared three steps too early, so the loop ran one line too long and the copper then waited for ever. On the PC the whole demo now plays to its end (its mountain scene needs an interrupt to arrive a little late, there as before). Other demos and games with such loops gain from it as well. New PC test `test_v181_copskip.c`. Not tested on real hardware yet.

## v1.80

- **More Bluetooth controllers work, 8BitDo in every mode** (issue #56, thanks to snummelruff; Pi 3, Zero 2 W, 4 and 400): until now every Bluetooth controller that was not a Switch one was read as a PS4 controller. An 8BitDo SN30 Pro in X-input mode steered with the noise of its stick, so the menu jumped, and in D-input mode the buttons were not where they were looked for. Now such a controller is asked, each time it connects, how its reports are laid out (the HID report descriptor, over SDP), and is read that way: stick, D-pad, buttons, analog triggers and Home. That also covers Xbox controllers with classic Bluetooth and many others. PS4 and Switch controllers and their clones are read as before. A controller that does not answer is treated as before, too.
- The log shows what a controller says about itself (`[BT] descriptor`), for reports about controllers.
- Tested on the PC with a made-up radio, the real descriptions of an 8BitDo SN30 Pro+ and several Xbox controllers, and a D-input layout put together by hand. Not tested with a real controller yet. Not included: controllers that only speak Bluetooth LE, such as the Xbox Series ones.

## v1.79

- **Keyboard joystick with a second fire button** (issue #55, thanks to vanfanel): F11 → Controller → Keyboard joystick → **Arrows+Ctrl+Alt**. The arrows steer, Ctrl is fire and Alt is button 2 - left or right, whichever is handier. For games and WHDLoad installs that jump with button 2; with CD32 pad on it is the blue button. Together with another key both are still Ctrl and Alt (Ctrl+C, AltGr+Q). The other choices are as before.

## v1.78

- **USB mouse, keyboard or controller no longer goes silent after an error on the wire** (issue #53, thanks to Jumpman64 for the report and the log; Pi 4, 400 and 500): on a Pi 4 the mouse of a Rapoo 8000 wireless set (24ae:2000) stopped for good after a few seconds, while the keyboard on the same receiver went on. The log showed a failed transfer between the Pi's USB hub and the receiver. The controller stops that one channel after such an error until it is reset, and Pi4000 only gave it the next request, which it never took. Now the channel is reset and goes on within about 10 ms; if it keeps failing, it is tried again up to 3 times a second. A key held at that moment is released, so that none stays stuck. The Pi 3 has another USB driver and was not affected.
- Tested in QEMU with errors put in on purpose (every 7th report): the old driver stopped after 7 of 40 mouse movements, the new one went on to the end. Not tested with the Rapoo set itself yet.

## v1.77

- **Starts 10.7 seconds faster on the Pi 4 and 400**: measured on a Pi 400 with Kickstart 3.1, the Workbench in 800x600 is there **2.5 seconds** after Pi4000 starts instead of about 13 (before that, the Pi's own firmware takes its time as ever). Since v0.95 the USB start read a register of the PCIe bridge, for the log alone, while the bridge was still in reset; it answered only after the hardware's own timeout, and until then the Amiga, its picture and the firmware's mailbox stood still. The same 10.7 seconds are in nearly every log of a Pi 4 or 400.
- **Quick start** (F11 → System → **Quick start**, on by default; not on the Pi 500): the first start on a Pi is a normal one. The firmware looks for boards on top of the Pi and for a PoE fan, a monitor that does not answer is waited for up to 2 seconds, and on a Pi 4 or 400 the Amiga is switched on when the USB devices are there. What was found is noted together with the Pi's serial number; from the next start on it is not looked for again, and the Amiga starts while USB comes up. The card in another Pi: normal once, then noted anew. After putting on or taking off a HAT or a PoE fan: switch Quick start off, **Save**, start once, and switch it on again.
- The log shows how many milliseconds after the start each step was reached (`[TIME]`).
- Tested: the faster USB start on a Pi 400 with keyboard, mouse, controller, USB sound, a stick, WLAN and Bluetooth. The switch and the noting are tested on the PC only so far.

## v1.76

- **Controller setups under names of your own** (all models; not tested on real hardware yet): F11 → Controller → **Save setup as** opens a field for a name - "Shooter", "Racing" - and keeps fire, fire 2, jump, autofire and its rate, the Amiga port and the CD32 pad's switch under it, up to eight. **My setup** changes between them with left and right, at once; Enter brings back the chosen one as it was saved. The same name again replaces it, **Delete my setup** removes it. A setup is written to the card as soon as it is saved; **Save** in the menu keeps which one is chosen. The menu button and what "Assign all" learned belong to the controller and stay as they are.
- **F11 → Controller is shorter**: only fire, fire 2, jump, autofire and what belongs to them. The rows for green, yellow, the shoulders, Play/Pause, L2, R2, Select and Home are gone: which button is which is set in F11 → CD32 pad, and there alone; with nothing set there the standard counts. What was changed in the removed rows before goes back to the standard. **Menu button** (which button opens the F11 menu) moved to F11 → CD32 pad.
- **Set to default** at the top of F11 → Controller: buttons, autofire, port and CD32 pad as on the first day.
- **The F11 menu has one size** (all models): about 70 % of the display's height and letters of the right shape, whatever the Amiga shows - Workbench, a game in 800x600, the Amiga's own picture in PAL or NTSC. Its size came from the Amiga's picture before: small over a Picasso96 Workbench, nearly the whole screen over the Amiga's own with 256 lines, and on a 5:4 monitor letters too narrow over an NTSC picture. The settings Size and Scale no longer change it. On a Pi 4, 400 and 500 the menu now lies over the Amiga's picture as a layer of its own there too, as it always did on a Pi 3, and is not painted into it.
- `bm-amiga.ini` may be longer: beyond 3000 characters its end was lost at the start.
- **Smooth scrolling** (v1.75): picture and sound are fine with it on real hardware (Dell P190S over DVI).

## v1.75

- **Smooth scrolling: no more repeated picture** (issue #51, asked for by vanfanel; F11 → Display → **Smooth scrolling**, off by default): a PAL Amiga makes 49.92 pictures a second, HDMI shows 50 - so about every 12 seconds a picture was shown twice and scrolling hitched. NTSC at 60 Hz: about every 6 seconds. With the switch on, the Amiga follows the display: it runs 0.16 % faster (NTSC 0.3 %) and every picture gets a display frame of its own. The HDMI signal is never changed, so no monitor goes black - that was the trouble with the HDMI lockstep of v1.13 to v1.23. Processor timers (CIA), Paula and the sound outputs follow together; the pitch rises by less than a tenth of a semitone. The menu shows how much faster the Amiga runs. With **Save** it stays on (`smoothscroll=on` in `bm-amiga.ini`). Off, the Amiga keeps its exact clock as before.
- It works when the display runs at the Amiga's rate (PAL at 50 Hz, NTSC at 60 Hz). An NTSC game on a 50 Hz screen or PAL on 60 Hz is not followed. On a Pi that is too slow for a game and leaves pictures out, it cannot help.
- New PC test `test_v175_follow.c`: a simulated display and Amiga, ten minutes for each of 320 cases (PAL, NTSC, interlace, 50, 59.94 and 60 Hz, uneven pictures): no repeated picture once settled, 48 without the switch.

## v1.74

- **Faster CPU, above all in 3D games** (all models; not tested on real hardware yet): Pi4000 translates the Amiga's program in blocks. The way from one block to the next was long: about 95 instructions with four calls and two locked exchanges between the Pi's processor cores, each time, though nearly always nothing was waiting. A 3D game goes that way hundreds of thousands of times a picture. There is now a short way of about 44 instructions and no locks, and the long one is taken only when something is waiting (an interrupt, the menu, a reset, a snapshot, the CPU speed setting, the check of changed code once per picture). How much it brings depends on the program: much with many small steps, little with long straight loops. The CPU speeds in F11 work as before.
- **Tested in QEMU** (the Pi 500's kernel): AROS starts, ten resets, a 3D racing game with the same checksums of its pictures as before, programs that rewrite themselves with and without telling the CPU.

## v1.73

- **Full-screen 3D on the Pi 4's 3D unit** (issue #49, found and tested by SteveElbows on a Pi 400): the RTG screen modes with 32 bit are now also there as BGRA. `ogles3.library` (OpenGL ES) and PiStorm3D (MiniGL) need them: they could not open a full screen, and PiStorm3D's windows had wrong colours. For those programs choose a "32bit BGRA" mode for the Workbench. The modes that were there before stay. Screenshots of such screens have the right colours. Pi 3 and Pi 500: the modes are there too, not tested yet.

## v1.72

- **Many more USB controllers** (Pi 4 and 400; tested with made-up controllers on the PC, not on real ones yet). Thanks to [A State Of Disrepair](https://www.youtube.com/@AStateOfDisrepair), whose video showed what goes wrong:
  - **Xbox 360 controllers and look-alikes of any maker** (8BitDo, GameSir, Logitech and others). So far only Microsoft's own number was taken. Some 8BitDo controllers came and went all the time ("1 connected", "none connected"), because Pi4000 did not ask them what every PC asks when a controller is plugged in. Now it does.
  - **Old and simple joysticks, gamepads and adapters**: those with reports longer than one packet, with directions and buttons under report numbers of their own, with other interfaces beside the gamepad, and adapters with one interface for each socket.
  - **Xbox One and Series, the first Xbox, PlayStation 3, 4 and 5, Switch Pro** with a cable.
  - Pi 3: Xbox 360 look-alikes are asked too, and Xbox One controllers of any maker are taken; these still give only directions and fire there.
- **F11 → Controller tells the truth**: a Bluetooth controller counts as connected, and a USB controller that is plugged in but cannot be used is shown with its number and "not supported".
- **F11 → CD32 pad** (all models; not tested on real hardware yet): the area "Controller setup" is now called **CD32 pad** and begins with that pad's switch, which was in **F11 → Controller** before. On: the controller is a CD32 pad, and everything below is greyed out. Off: set your own controller up right below it. **F11 → Controller** stays as it is, without the switch. Nothing changes in what the buttons do, and saved settings are kept.

## v1.71

- **Your controller setup is binding, every button arrives** (all models; not tested on real hardware yet): so far the setup only gave the buttons their names, and Start, Select, L1 or R1 never reached the Amiga. Now they do, with the CD32 pad off: Fire, Fire 2, Jump and Autofire as set in **F11 → Controller**, and below them rows for all the others, set by name with the first setup: Square, Triangle, L1, R1 and Start as the buttons green, yellow, shoulders and Play/Pause, which programs read at the joystick port; L2, R2, and new: Select and Home as the Amiga's raw keys $5A to $5D. Each row can be changed and stays that way; the menu button comes before all others. A controller without a setup works exactly as before.
- **CD32 pad: only for such a pad** (all models; not tested on real hardware yet): with it on, the buttons lie as on the CD32's pad (Cross red, Circle blue, Square green, Triangle yellow, L1 and R1, Start = Play/Pause), its rows are greyed out and your own settings rest. Switched off, those are back unchanged. Changes to its rows from v1.68 to v1.70 no longer count.
- **Setups from v1.70** get the rows once, at the first start. v1.70 could also move Fire and Fire 2 to other buttons (Triangle, for example): they are back on Cross and Circle. Then choose **Save**.
- **Menu on low pictures fixed** (all models; not tested on real hardware yet): since the controller setup came in with v1.70, the list on the left was too long for a picture with few lines (NTSC, seen behind an RTG screen of 800x600): the last entry ran into the line at the bottom, with 200 lines several ran out of the window. Now the rows move closer together where needed, and on very low pictures the list scrolls. The help pages, which lost their last lines there, are complete too. On a PAL picture nothing changes.
- **For issue #48** (areas with red and blue swapped in the browser Amelinium): `log.txt` now names the first twelve fill colours of a 32-bit RTG screen that are not in its palette. Nothing is changed in the picture yet.

## v1.70

- **Controller setup** (all models; not tested on real hardware yet): a new area in the F11 menu says which button of a controller is which – the directions, the four action buttons, L1, R1, L2, R2, L3, R3, Select, Start and Home. "Assign all" asks for one after the other (Enter: the controller has no such button), or each row is set on its own. It is kept for each controller type, up to four, after "Save". After it, the area Controller also shows the names ("Button 5 (L1)"), and fire, the menu button and the others stay on the button they were on. Without a setup everything is as before.
- **L2 and R2 as Amiga keys** (Pi 4 and 400 with every controller, Pi 3 with HID and Bluetooth controllers; not tested on real hardware yet): with the CD32 pad on, L2 is the raw key $5A and R2 is $5B, down while held, without repeat. Two rows in F11 → Controller, by default buttons 12 and 13 (LT and RT of an Xbox 360 controller). On an Amiga 4000 keyboard these are "(" and ")" of the number pad, so a program that knows nothing of it may see those characters. A button that is already fire, jump, autofire or the menu button stays that.
- **Cheap USB adapters and controllers with report IDs** (Pi 4 and 400; not tested on real hardware yet): adapters with two sockets ("Twin USB Joystick" and the like) and controllers that number their reports were not taken at all. Now they work, on an adapter both sockets, one for each Amiga port. On a Pi 3 the empty socket no longer lets go what is held on the other one. A controller that cannot be used is named in the log.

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

- **"Software Failure, DH0" when writing to a hard disk image** (all models; pull request #41 by hrwath): copying a file to a hard disk image could stop the file system with error 80000004 or 8000000B, most often with a very big file on the disk. The hard disk driver did the whole transfer on the stack of the program that asked for it, and Kickstart 3.1's file system has only 512 bytes there. The driver now does the transfers in a task of its own, as other Amiga drivers do. It takes 28 bytes of the caller's stack instead of about 200. Tested by hrwath on a Pi 500 with Kickstart 3.1 and FFS (thousands of files, disk checked afterwards) and in QEMU, where v1.59 crashed with a 468 MB file on the disk and the new driver did not; not tried on a Pi 3 or 4 yet.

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
- *The next three fixes are by **hrwath** (from the English Amiga Board), found on his Pi 500 – thank you!*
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
- **Raspberry Pi 500** (contributed by **hrwath**, issue #15, experimental): the image now also starts on a Pi 500, with a kernel of its own (`kernel-pi500.img`, chosen by `[pi500]` in `config.txt`, built with `PI=500 scripts/build-kernel.sh`). Works on his Pi 500: start on all four cores, SD card, settings, Kickstart ROMs, floppies, HDMI picture at 50 Hz, HDMI sound, built-in keyboard, USB mouse and menus. Not yet: WLAN, Bluetooth, CRT effects, 8-bit RTG; the HDMI output setting has no effect there (the firmware chooses). Nearly all of it is in files of its own (`machine/arm/pi500*`, `machine/pi500`); the shared code changes only behind `#ifdef AGA_PI5`, and the Pi 3 and Pi 4 kernels are byte for byte the same as before (apart from the commit name in them). Also from him: `docs/BUILDING.md` and `docs/SETUP.md`, building on Windows through WSL (`scripts/wsl-build.sh`), the PC tests in one script (`scripts/run-host-tests.sh`), QEMU tests for the Pi 500 kernel and `.gitattributes` (shell scripts keep LF), and the right folder for `wlan.txt` and `bm-amiga.ini` in KNOWN_ISSUES (`amiga/dat`).
- **Kickstart 3.1 of the A4000 (40.68) starts** (contributed by **hrwath**, issue #15): it hung on a black screen. The ROM sets up RAMSEY, the A4000's memory controller, and waits until the register at `$DE0003` shows the new value; Pi4000 always answered `$FF`. The register now keeps what is written, the version register `$DE0043` says `$0F` (RAMSEY revision 7, as in the A4000). This was also the cause of issue #12: the A4000 versions of Kickstart 3.1, 3.2 and 3.2.3 all stopped right after the Zorro III Fast RAM was set up, while the A1200/A500 versions booted – the known-issues entry about Kickstart 3.2 47.96 is withdrawn.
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
