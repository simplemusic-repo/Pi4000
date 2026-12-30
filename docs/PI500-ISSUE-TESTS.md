# Raspberry Pi 500: tests from the original project's closed issues

The 16 closed issues of [simplemusic-repo/Pi4000](https://github.com/simplemusic-repo/Pi4000/issues?q=is%3Aissue+state%3Aclosed),
read on 2026-12-21, each turned into a check for the Pi 500. The fixes were made and confirmed on other models. Evidence
comes from the [development log](PI500.md#development-log) and the logs of the Pi 500.

- **PROVEN**: the issue's case passed on the real Pi 500.
- **PARTLY**: a related or smaller case passed; the test column says what is missing.
- **OPEN**: never tried on the Pi 500.
- **BLOCKED**: needed WLAN, which connects on the Pi 500 since 2026-12-21 (stage 5): T12 can now be done.

Result: 15 proven, 0 partly, 1 open, 0 blocked (2026-12-24).

| Issue | Subject | Status | Evidence on the Pi 500 | Test still needed | Pass when |
|---|---|---|---|---|---|
| [1](https://github.com/simplemusic-repo/Pi4000/issues/1) | Wrong colours in 32-bit RTG | **PROVEN** | Workbench and MagicWB icons (pens 4 and up, where the fault was) keep their colours in 16 and 32 bit, also after changing twice (T6, 2026-12-21, [logs read](#results)) | None | Red, blue and icon colours right, also after changing between 16 and 32 bit |
| [2](https://github.com/simplemusic-repo/Pi4000/issues/2) | WLAN for the Amiga | **PROVEN** | Pings to the internet answered, web pages loaded with v1.60 (T12, 2026-12-24, [development log](PI500.md#development-log)) | None; "Own address" passed too | The Amiga reaches the internet |
| [3](https://github.com/simplemusic-repo/Pi4000/issues/3) | Making an HDF takes hours | **PROVEN** | 2000 MB made in one piece in under 16 s, full size, 2026-12-21, [log read](#results) | None | Ready in seconds, full size |
| [4](https://github.com/simplemusic-repo/Pi4000/issues/4) | System does not start from a folder | **PROVEN** | Workbench 3.1 starts from a folder and from a hard disk image (T3, T4, 2026-12-21, [logs read](#results)) | None | Workbench 3.1 starts from the folder, no "C:Version not found"; OS 3.9 too if you have it |
| [5](https://github.com/simplemusic-repo/Pi4000/issues/5) | `log.txt` over the network share | **PROVEN** | Read from a PC over the share several times while the Pi 500 ran (2026-12-22, [development log](PI500.md#development-log)) | None | The log can be fetched from the PC |
| [6](https://github.com/simplemusic-repo/Pi4000/issues/6) | State of the Art: wrong polygons | **PROVEN** (from ADF) | Watched to its end with v1.45 at full CPU speed on 2026-12-21, no fault seen, [log read](#results) | None. The report used the WHDLoad version, not tried | No streaks, bars or double dancers at CPU speed "full" |
| [7](https://github.com/simplemusic-repo/Pi4000/issues/7) | Jim Power intro too fast | **PROVEN** with SysInfo | Works at once and in the right steps, survives a restart, 2026-12-21, [log read](#results) | None. Jim Power itself not tried | Slower at once, normal speed at 7 MHz, setting kept after a restart |
| [8](https://github.com/simplemusic-repo/Pi4000/issues/8) | Volume below 100 % | **PROVEN** | Over HDMI each step sounds as set, 50 % is kept after switching off (T9, 2026-12-21, [log read](#results)) | None; T11 for USB sound | Clearly quieter at 50 % and 10 %, clean sound, setting kept |
| [9](https://github.com/simplemusic-repo/Pi4000/issues/9) | Big files hang on the network share | **PROVEN** | 2 MB and 700 MB both ways, identical, no pause over 0.8 s (v1.60, 5 GHz, 2026-12-24); 100 MB on 2.4 and 5 GHz (2026-12-22), [development log](PI500.md#development-log) | None | No stall, files identical |
| [10](https://github.com/simplemusic-repo/Pi4000/issues/10) | Network support (`bsdsocket.library`) | **PROVEN** | IBrowse with AmiTCP_NG showed two web pages with their pictures (T12, 2026-12-24, [development log](PI500.md#development-log)) | None | An Amiga program loads a web page |
| [11](https://github.com/simplemusic-repo/Pi4000/issues/11) | CD images (iso/cue/bin) | **PROVEN**, `.cue` with the fix | `.iso`, `.bin` and `.cue` with `.bin` read without a wrong byte, disc changed while running (T5, 2026-12-21, [logs read](#results)) | None. Audio tracks are not played yet | CD icon appears, files readable, disc change seen |
| [12](https://github.com/simplemusic-repo/Pi4000/issues/12) | A4000 Kickstarts 3.1, 3.2, 3.2.3 hang | **PROVEN**, 3.2.3 itself not tried | 3.1 (40.68), 3.2 (47.96) and 3.2.2 (47.111) passed with v1.45 on 2026-12-21, [logs read](#results) | 3.2.3 (47.115) when the ROM is available | Each starts, and the log names the A4000 ROM |
| [13](https://github.com/simplemusic-repo/Pi4000/issues/13) | Amiga Forever ROMs do not start | **OPEN** | Decoding only tested on the PC | T1, with `rom.key` | Log: `decoded with rom.key`; the ROM starts |
| [14](https://github.com/simplemusic-repo/Pi4000/issues/14) | No picture on a Pi 400 | **PROVEN** on two monitors, the Pi 400 itself not tried | Raspberry Pi Monitor (1080p) and iiyama G2770QSU (2560x1440), both at 1920x1080, 50 Hz, on the socket next to the power socket (T10, 2026-12-21, [log read](#results)) | None; a TV would be a bonus | Picture on other monitors; a wrong socket or monitor is documented |
| [15](https://github.com/simplemusic-repo/Pi4000/issues/15) | Pi 500 support, first start from a new card | **PROVEN** | v1.44 and v1.45 on 2026-12-20: data partition made, 50 Hz, sound | None; repeat for each release | As before |
| [16](https://github.com/simplemusic-repo/Pi4000/issues/16) | Print key saves no picture | **PROVEN** | Correct PNG of a 1920x1080 RTG screen in 32 bit, and of smaller ones (T6, 2026-12-21, [log read](#results)) | None | Correct 1920x1080 PNG |

## The Kickstart name mix-up

The saved Pi 500 logs (v1.38-500, 2026-12-20) ask for one ROM and load another:

```
[BM-CFG] kickstart_rom_file="kick40068.A4000" -> choice 5, used 5
[BM-CFG] A4000.uae: Kickstart kick40068.A1200, AGA, PAL, ...
```

Cause: `kick_resolve()` in `machine/arm/bm_cfg.c` compares names without their ending. `kick40068.A1200` and
`kick40068.A4000` are then both `kick40068`, and the first one wins. The code is shared by all models and still in v1.45.
**Fixed** on 2026-12-21 on the branch `fix-kickstart-name`: the full name decides first (`machine/arm/frf_kickname.h`, PC test
`test_v146_kickname`). **Passed on the Pi 500** the same day, see [Results](#results).
The A1200 ROM never had the fault of issues 12 and 13, so these runs do not prove the fix. On 2026-12-21 it happened the other way
round: the setting said `kick40068.A1200` and the A4000 ROM was loaded, because it came first on the card.

**For tests with v1.45 and older:** rename the file, for example to `kick40068-A4000.rom`, and check the ROM named in the log.

## Results

### 2026-12-21: T1, Kickstart 3.1 of the A4000, v1.45

Kernel MD5 `d689add1...` (the merged v1.45 image). ROM `kick40068-A4000.rom`, CRC32 `d6bae334`, contains the module "A4000 bonus".

- **Passed:** the log names this ROM. The Amiga was ready after 2.9 s, got past the Zorro III Fast RAM and all 7 Emu68 modules, and did so
  again after an Amiga reset. xSysInfo 0.12.0 then ran from floppy for about two minutes, to the end of the log (229 s). 50 pictures a second, none skipped.
- **The first disk stood still.** From the measurement at 13 s to the one at 103 s the program from DF0 stood still: all interrupts off
  (`INTENA 0`), no access to Chip RAM or registers, no menu open until 66 s. Probably Pinball Dreams 1 (disk 2 was in DF1; the log
  does not name DF0). The tester puts it down to resetting too early;
  later runs were fine. See the note on the pause under 3.2.2.
- The start from the newly saved setting followed in the next run.

### 2026-12-21: Pinball Dreams with the A4000 Kickstart 3.1, v1.45

- **Passed:** started from the saved setting (`kick40068-A4000.rom` asked for and loaded). Both Pinball Dreams disks put in through the menu, Amiga
  reset; the game loads and runs with sound to the end of the log (about 160 s). 50 pictures a second, none skipped. The tester saw no fault.
- **Not the same conditions as the run that stopped:** CPU speed was limited to `68040 40 MHz` here, saved in the run before; that run
  started at full speed. So the stop is not reproduced, but not explained either. To do: the same disks at CPU speed "full".
- For issue 7: the CPU speed setting survived a restart. Its effect on a program is not tested yet.

### 2026-12-21: T1, Kickstart 3.2 (47.96) of the A4000, v1.45

ROM `kick32-A4000.rom`, CRC32 `9bb8fc93`, the same as the 3.2 ROM that stopped in issue 12. CPU speed "full".

- **Passed:** the saved setting loaded this ROM. Past the Zorro III Fast RAM, all 7 Emu68 modules, Amiga ready after 5.0 s, again after an Amiga reset.
- xSysInfo 0.12.0 put in through the menu, then after a reset both Pinball Dreams disks: the program from them runs with sound activity to the end of the log
  (about 130 s). 50 pictures a second, none skipped; 43 to 46 in single seconds. One `HDMI-Ton-Aussetzer`.
- So full CPU speed alone does not stop Pinball Dreams. About the first run see the next entry.

### 2026-12-21: T1, Kickstart 3.2.2 (47.111) of the A4000, v1.45

ROM `kick322-A4000.rom`, CRC32 `4bea9798`. CPU speed "full".

- **Passed:** loaded from the saved setting, past the Zorro III Fast RAM, all 7 Emu68 modules, Amiga ready after 5.0 s, again after an Amiga reset.
- xSysInfo put in, then both Pinball Dreams disks and a reset: the game runs with sound activity to the end of the log (about 150 s). 50 pictures a second,
  none skipped, 43 to 46 in five single seconds; no `HDMI-Ton-Aussetzer`.
- **The pause in Pinball Dreams:** here too everything stood still (`INTENA 0`, no accesses) at the same point of loading, for up to 9 s, then it went
  on without a key. In the other runs it was about 1 s, in the first run at least 90 s, until the reset. The game may wait for a mouse click there: not checked, and
  the log cannot tell, as `Maus-Meldungen` stays 0 on the Pi 500 (the USB driver for the Pi 4 and Pi 500 does not count them).

**Tester's report for all three Kickstarts (3.1, 3.2, 3.2.2):** Pinball Dreams ran and played very well.

### 2026-12-21: T7, State of the Art, v1.45

`Stateart.adf` (CRC32 `06a38a1a`, a Skid Row version), Kickstart 3.1 of the A4000, CPU speed "full".

- **Passed:** the tester watched it to its end and saw nothing wrong. Four screenshots (`Shot004` to `Shot007`) show clean shapes, without streaks or bars.
- The handling of code that rewrites itself was in use: 198 seconds with it in the log, about 410,000 instructions translated on their own.
- 50 pictures a second (49 now and then) for the whole demo, none skipped; no `HDMI-Ton-Aussetzer`.
- The demo ended about 234 s after the disk went in (tester). From then on the log counts 0 pictures a second and no CPU access until it was switched off a
  minute later: the chipset loop stood still too, unlike in the Pinball Dreams pause. No message in the log; cause not examined.

### 2026-12-21: the Kickstart name fix on the Pi 500

Kernel from the branch `fix-kickstart-name` (MD5 `2666fe54...`, the same on the card; build of 2026-12-21 09:35:56 in both logs, version still 1.45).
On the card: `kick40068.A1200` first (choice 4), `kick40068.A4000` second (choice 5).

- **Passed:** `kickstart_rom_file="kick40068.A4000"` gives choice 5 and loads `kick40068.A4000`. The old kernel would have taken the first of the two, the A1200.
  Kickstart starts normally, 50 pictures a second.
- The other log is from the start before the choice was saved: the setting still had the old name `kick40068-A4000.rom`, no longer on the card, so the first 3.1
  was taken (`kick40068.A1200`), as intended. A start with `kick40068.A1200` in the settings is not in a log; the PC test covers it.

### 2026-12-21: T8, CPU speed, and T2, new hard disk of 2 GB

Kernel with the name fix, Kickstart 3.1 of the A4000, SysInfo 4.4. Values from the three screenshots:

| CPU speed | Dhrystones | Mips | Against the real machine in SysInfo's list |
|---|---|---|---|
| Full | 2,977,075 | 3107 | 163 times an A4000 68040 25 MHz |
| 68020 14 MHz A1200 | 3288 | 3.43 | 2.70 times an A1200 |
| 68000 7 MHz A500 | 801 | 0.83 | 1.51 times an A600 |

- **CPU speed passed:** changed in the menu while SysInfo ran, without a restart. The two limited speeds are 4.1 to 1, as set (2.8 to 0.7 million instructions a
  second). Both are faster than the machine they are named after: Pi4000 counts instructions, not cycles.
- **2 GB disk passed:** `Neu1.hdf`, 2,097,152,000 bytes, `fertig (am Stueck)`. Started at 176.3 s, finished before the log ends at 192 s. The first MB
  is zeroed, the end can be read. Not used as a drive yet (T3).
- **Seen on the way:** at full speed, from 23 to 43 s, only 4 to 7 pictures a second and 5 to 14 `HDMI-Ton-Aussetzer` a second. Core 3 needed 211 ms a picture instead
  of about 3. It ended by itself, before the first screenshot. The tester had clicked SPEED in SysInfo
  around then, so it goes with SysInfo's speed test at full speed. Why it slows core 3 (perhaps the memory's bandwidth) is not examined. No other log shows it,
  and it did not happen in the tests at the two limited speeds.

### 2026-12-21: T3, Workbench 3.1 on a hard disk

Kernel with the name fix, Kickstart 3.1 of the A4000, DH0 = `Neu1.hdf` (2 GB, from T2). The first hard disk used on the Pi 500.

- **Installing and starting passed:** Workbench 3.1 installed from its six floppies through the F12 menu. After an Amiga reset with empty drives DH0 was mounted, and the
  tester saw Workbench start from it. 50 pictures a second, none skipped, 43 to 46 in eight single seconds; one `HDMI-Ton-Aussetzer`, at the start.
- **The disk is sound (image read on the PC):** 356 files and 56 folders; every checksum right, no block used twice, the bitmap valid and matching. 357 files of the
  floppies are on it with the same contents. Others were not installed (languages, printers) or changed by the installation (icons, `Startup-Sequence`).
- **Fault found: AmigaOS uses only 1023 MB of the 2 GB.** The root block is at 999424, so the volume has 1,998,848 blocks, not 4,096,000. That is 62464
  cylinders of 32 blocks: 128000 less 65536. `bmhd.device` gives a plain image 1 surface and 32 blocks a track, so from 1 GiB on there are more than 65535
  cylinders, and Kickstart 3.1 keeps only 16 bits of them. Images up to 1000 MB have 64000 cylinders at most and are not affected. What is on the disk
  is safe; the rest is not used.
- **Fixed, passed on the Pi 500 (see below):** an empty image from 1 to 4 GiB gets fewer cylinders, a formatted one keeps its numbers
  (`machine/arm/frf_hdgeom.h`, PC test `test_v146_hdgeom`). In QEMU, with this Kickstart and a 2000 MB image: formatted with the old kernel 1023 MB, the root
  block at 999424 as here; with the new one 2097 MB. The new kernel then read and wrote both disks without a fault.
- **Large file and a new start passed (same kernel, image read on the PC):** a file of 5,873,796 bytes made with `Join` on DH0 and copied there. After F11, Power off
  and a new start from DH0 both were there; both have exactly the expected contents. The disk is still sound: 363 files, bitmap valid. **T3 is done.**

### 2026-12-21: T4, Workbench 3.1 from a folder

Same kernel (built 09:35:56, without the 1 GiB fix) and Kickstart as T3. DH0 = the folder `amiga/hdd/Workbench`, no disk image mounted, no floppy.

- **Passed:** the system copied from `Neu1.hdf` with `Copy DH0: DH1: ALL CLONE` starts from the folder; `C:Version` is found. Creating, renaming, listing and
  deleting a file worked. 50 pictures a second (49 in eight seconds), none skipped; no failure in the log; clean power-off.
- **The copy is complete (compared on the PC):** 356 files and 56 folders, all with the same contents as on the disk image.
- **Seen, free space:** the window shows "2% full, 800M free, 2,096M in use"; really about 125 GB of 128 GB are free. Probably Workbench 3.1 cannot
  calculate with a partition this large (not examined). A program that checks for free space first might refuse.
- **Seen, date:** the Amiga's date is 1 January 1978, though the Pi's clock stood at 2026-12-06 (log, and the time of the new file, shown as "Future").
  From the disk image it was 4 September 1995, also not the Pi's date. So Kickstart does not seem to take the time from the emulated clock chip. Cause not known.

### 2026-12-21: hard disk files over 1 GiB, with the fix

Kernel from the branch `hdf-over-1gb` (MD5 `b2ec76b0...`), Kickstart 3.1 of the A4000, DH0 = `Neu1.hdf` (formatted with the old kernel), DH1 = `Neu2.hdf` (new, 2000 MB).

- **Passed, new disk:** made in the menu and formatted in Workbench, `Info` shows 1999M (the old kernel gave 975M). The system copied to it with `Copy ALL CLONE`;
  after F11, Power off and a new start the listing is the same.
- **Passed, old disk:** Workbench starts from it as before, `Info` shows 975M; the log says "geometry left as it was".
- **Both images are sound (read on the PC):** every checksum right, the bitmaps valid. The root block of the new one is at 2048000, the middle. All 356 files and
  56 folders are the same on both, and unchanged on the old one since T3 (apart from the deleted test files).
- 50 pictures a second in the session after the restart, none skipped, no failure in the log. Not tested: a disk filled beyond 1 GB, sizes other than 2000 MB.

### 2026-12-21: T9, volume

Kernel with the 1 GiB fix (MD5 `b2ec76b0...`), Pinball Dreams, sound over HDMI.

- **Passed (tester's ears):** 100, 50, 10 %, mute and 100 % again each sounded as set. After Save at 50 %, switching off and on, the menu still said 50 % and it sounded so.
- **On the card:** `bm_hdmi_volume=-6`, which is 50 %. The log covers the 20 seconds after the restart: 50 pictures a second, none skipped, no `HDMI-Ton-Aussetzer`,
  clean power-off. The changes of the volume before it are not in the log. Whether a click can be heard on changing was not reported. USB sound: not tested (T11).

### 2026-12-21: T6, Picasso96

Kernel with the 1 GiB fix (MD5 `b2ec76b0...`), Kickstart 3.1, DH0 = `Neu2.hdf`, Picasso96 2.0 from Aminet with the card uaegfx. The first RTG picture on the Pi 500.

- **Passed:** Workbench in 1024x768 16 bit, 32 bit, 16 bit again, then 1920x1080 32 bit. The tester saw right colours and a clean pointer each time.
- **Colours measured in the screenshots:** only Workbench's four (grey, white, black, blue). 32 bit `aaaaaa ffffff 000000 6688bb`, 16 bit the same but for its
  coarser steps. No red and blue swapped. The pointer is not in RTG screenshots, so it is judged by eye only.
- **Not covered here:** icons with more than four colours, such as MagicWB. That was the fault reported in issue 1; see below.
- **Print:** four correct PNGs, one of 1920x1080 (6.2 MB). The log does not say `(zeilenweise)`: the picture was copied in one piece, so reading line by line, used
  when memory is short, was not tried here.
- 59 to 60 pictures a second in RTG, none skipped; no failure in the log. `Neu2.hdf` is sound after the installation (406 files, bitmap valid).
- **When installing:** the support files are suggested for `Work:`, which does not exist here; `SYS:` is right. The source folder should not be called `Picasso96`,
  as the installer adds an assign of that name; otherwise switch its drive off before the restart.

### 2026-12-21: T6, MagicWB icons (issue 1)

As above, with 28 icons of the set MS-MWB-1 from Aminet (more than four colours) in an open window, in a folder drive. The MagicWB palette is not installed, so
pens 4 to 6 are pure blue, magenta and cyan: red and blue swapped would show at once.

- **Passed (measured in six screenshots):** native PAL with 256 colours as the reference, then 1024x768 in 16, 32, 16 and 32 bit. Pens 4 to 6 have the same colour at
  the same place in all RTG pictures (7850 points), and the native picture has exactly twice as many of each, as its pixels are doubled in height.
- The log has no line "had red and blue swapped - repaired": the correction made for issue 1 was not needed. Not tested: the MagicWB palette itself.

### 2026-12-21: T5, CD drive

Kernel: this fork with v1.48 merged (MD5 `5051797f...`), its first run on the Pi 500. Kickstart 3.1, DH0 = `Neu2.hdf`, "CD0 automatic" on, so nothing was installed.
Two generated discs of 44 files each: `TestA.iso` (10 MB), and `TestB.cue` with `TestB.bin` (5 MB of data in raw sectors, and an audio track).

- **Passed:** all 44 files of each disc, copied to DH0 in the Shell, are identical to the originals. `Neu2.hdf` is sound (494 files, bitmap valid).
- **Disc change:** from `TestA.iso` to disc B without a restart; the log shows it. The tester saw both CDs in Workbench; there is no
  screenshot of the icons.
- **Fault found:** the menu did not list `TestB.cue` but `TestB.bin`. `cdc_cb` in `bm_cfg.c` leaves out every file under 2048 bytes, and a `.cue` is a short text
  (here 135 bytes). The `.bin` alone gives the data, but no audio tracks. So the `.cue` was not tested on the Pi 500; in QEMU, set in the `.uae`, it works.
- **Clock:** `Date` says 6 December 2026, as Pi4000's clock does. With v1.45 it was 1995.
- Not tested: CD-ROM-Install (issue 12, last comments), images in a folder below `amiga/iso`, "Empty".

### 2026-12-21: T5 again, the `.cue` with the fix

Kernel from the branch `fix-small-cue` (MD5 `53611d2c...`): the 2048 byte limit is only for `.iso` and `.bin`.

- **Passed:** `TestB.cue` chosen in the menu while running, in place of `TestB.bin`. The log shows both tracks (`2 track(s) (2352 data, 2352 audio)`), before it was one.
- All 44 files copied from it are identical to the originals. `CDDA` with the audio track is there too. As expected the audio cannot be read: the log shows one refused read,
  at the start of the audio track (sector 2813). `Neu2.hdf` is sound (539 files, bitmap valid).

### 2026-12-21: T10, a second monitor

Kernel with v1.48 and the `.cue` fix (MD5 `53611d2c...`). iiyama G-Master G2770QSU, a 2560x1440 monitor, on the socket next to the power socket. Until now all tests
ran on a Raspberry Pi Monitor (1920x1080).

- **Passed:** the monitor's own menu says `1920x1080 50Hz HDMI` (photo), with the Picasso96 Workbench in 1920x1080 on it. The log has the change to 50 Hz too.
- 128 seconds in the log, no picture skipped, no dropout of the HDMI sound, clean power-off. In RTG the log counts 59 to 60 pictures a second, as in T6: that is the
  chipset's count, the HDMI signal stays at 50 Hz.
- Not tested: a TV, a monitor that cannot do 1080p, the second HDMI socket (not supported). Whether sound was heard was not reported.

## Tests, in this order

Before starting: v1.45 or later, monitor on its own power supply, an empty `amiga/sys/log.txt` on the card. Each start
overwrites the log, so **copy it after every test**. Use copies of hard disk files, not your only ones.

| Test | Covers | Needs | Steps |
|---|---|---|---|
| **T1** Kickstarts | 12, 13 | A4000 ROMs 3.1, 3.2.x; Amiga Forever ROM and `rom.key` | Names as above. Choose each in the menu, Save, switch off and on |
| **T2** New HDF | 3 | 2 GB free | F11, Drives, new hard disk, 2 GB (or the largest offered). Time it |
| **T3** Use an HDF | base for the others | Workbench 3.1 | Choose it as DH0, Save. Partition, format, install, restart from it. Copy a large file and compare it |
| **T4** Folder drive | 4 | T3's system as files | Copy it to `amiga/hdd/Workbench`, choose as DH0, start. Create, rename and delete a file |
| **T5** CD | 11, 12 (last comments) | An `.iso` and a `.cue`/`.bin` | Choose the folder `cd-rom` as a drive, run CD-ROM-Install. Insert a disc in F11, Drives, CD0; read files; change it |
| **T6** RTG | 1, 16 | T3 with Picasso96, card `uaegfx` | 16 bit, then 32 bit, then 16 again; look at the colours and the pointer. Press Print at 1920x1080 in 32 bit. 8 bit works since 2026-12-30 |
| **T7** State of the Art | 6 | Demo as ADF, or WHDLoad | CPU speed "full". Watch it all, screenshots of any fault |
| **T8** CPU speed | 7 | Jim Power, or SysInfo | F11, System, CPU speed: full, 68020 14 MHz, 68000 7 MHz while running. Save, restart |
| **T9** Volume | 8 | Anything with music | F11, Sound: 100, 50, 10 %, mute, 100. Set 50 % (100 % is the default and proves nothing), Save, switch off and on |
| **T10** Monitors | 14 | A second monitor or TV, if possible one that is not 1080p | Start with each; note the resolution and 50 Hz. Then the second HDMI socket (only the first is supported) |
| **T11** USB sound | 8 (reported with one) | USB sound card, 16 bit 48 kHz | Plug in before the start, choose it in F11, Sound, repeat T9 |
| **T12** Network | 2, 5, 9, 10 | WLAN connected | WLAN, share, log, big files both ways, then `uaenet.device` on the Amiga |

T1, T2, T7, T8 and T9 need no installed system and can be done first. T4, T5 and T6 need T3.
