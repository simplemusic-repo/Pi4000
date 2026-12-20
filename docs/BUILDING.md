# Building Pi4000

This guide goes from a fresh PC to an SD card image. When the image is ready,
go on with [SETUP.md](SETUP.md): writing the card, Kickstart, hard disks.

You only need this to change Pi4000 or try unreleased code. Finished images
are on the project's releases page.

- [On Windows (WSL)](#on-windows-wsl)
- [On Linux](#on-linux)
- [What the build makes](#what-the-build-makes)
- [Image options](#image-options)
- [After a change](#after-a-change)
- [Tests on the PC](#tests-on-the-pc)
- [The Amiga driver (bmhd)](#the-amiga-driver-bmhd)
- [If something fails](#if-something-fails)

**Boards:** the build makes three kernels, one for the Pi 3A+, 3B, 3B+ and
Zero 2 W, one for the Pi 4 and 400, one for the Pi 500 ([PI500.md](PI500.md)).

## On Windows (WSL)

The build tools are Linux programs. WSL runs them inside Windows.

1. **Install Ubuntu**, once. In PowerShell as administrator, then restart
   Windows if it asks for it:

   ```powershell
   wsl --install -d Ubuntu
   ```

   Start "Ubuntu" from the Start menu once and choose a user name and password.
   Use Ubuntu 24.04 or newer, for its GCC 13 packages. Tested with 26.04.

2. **Get the source** with [Git for Windows](https://git-scm.com), into any
   folder, and open PowerShell in that folder:

   ```powershell
   git clone https://github.com/pawellenart/Pi4000.git
   ```
   ```powershell
   cd Pi4000
   ```

3. **Install the build tools**, once. It asks for the Ubuntu password:

   ```powershell
   wsl -d Ubuntu -- bash scripts/wsl-build.sh setup
   ```

4. **Build the image.** This also downloads the Raspberry Pi firmware, so it
   needs the internet the first time:

   ```powershell
   wsl -d Ubuntu -- bash scripts/wsl-build.sh image
   ```

The image is now in `work\out\`, for example `Pi4000v1.44.img`. Go on with
[SETUP.md](SETUP.md).

### All commands of `wsl-build.sh`

| Command | Does |
|---|---|
| `scripts/wsl-build.sh setup` | Installs the packages |
| `scripts/wsl-build.sh` | Builds all three kernels (Pi 3, Pi 4, Pi 500) |
| `scripts/wsl-build.sh 3`, `4` or `500` | Builds one kernel |
| `scripts/wsl-build.sh image` | Builds the three kernels and the SD image (it starts on every supported Pi, the Pi 500 included) |
| `scripts/wsl-build.sh test` | Runs the tests that work on a PC |
| `scripts/wsl-build.sh pi500` | Builds the [Pi 500 test card](PI500.md#stage-1-the-start-up-test) |
| `scripts/wsl-build.sh pi500-amiga` | Builds the [Pi 500 card](PI500.md#stage-2-the-amiga-picture) |
| `scripts/wsl-build.sh pi500-usb-qemu` | [Tests the Pi 500's USB driver in QEMU](PI500.md#stage-3-usb) |
| `scripts/wsl-build.sh pi500-amiga-qemu` | Builds that card and [tests it in QEMU](PI500.md#without-a-pi-1) |
| `scripts/wsl-build.sh 500` | Builds only the Pi 500 kernel |
| `scripts/wsl-build.sh pi500-qemu` | Runs the Pi 500 test in QEMU |

From PowerShell, put `wsl -d Ubuntu -- bash` in front.

### Where it builds

The script does not build in your Windows folder: Git for Windows gives many
source files Windows line ends, which Linux scripts cannot read. It makes a clean
copy in Ubuntu, in `~/pi4000-build`, builds there and copies the results back.

- Uncommitted changes are included. You do not have to commit to test.
- Edit only in your Windows folder. The copy is overwritten by every build.
- Deleting `~/pi4000-build` is always safe; the next build just takes longer.
- `BUILD_TREE=/another/folder` puts the copy somewhere else.

## On Linux

`scripts/wsl-build.sh` works the same on plain Ubuntu. You can also call the
single steps. Packages, for Ubuntu 24.04 or newer:

```sh
sudo apt install git rsync make cmake python3 curl build-essential \
    gcc-13-aarch64-linux-gnu g++-13-aarch64-linux-gnu gcc-aarch64-linux-gnu \
    libc6-dev-arm64-cross device-tree-compiler \
    parted mtools dosfstools exfatprogs gcc-m68k-linux-gnu qemu-system-arm
```

Then, in the source folder:

```sh
scripts/build-kernel.sh     # both kernels (PI=3 or PI=4 in front: only one)
scripts/setup.sh            # Raspberry Pi firmware, once
scripts/make-image.sh       # SD image into work/out/
```

Nothing here needs root, except installing the packages.

`build-kernel.sh` also writes two tracked files, `machine/arm/bm_version.h` and
`bm_default_cfg.h`. They change only when `VERSION` or `image/config/*.uae`
changed; commit them together with that change.

## What the build makes

Everything goes into `work/`, which git ignores.

| File | Contents |
|---|---|
| `work/build/Emu68-pi3.img` | Kernel for Pi 3A+, 3B, 3B+, Zero 2 W; on the card `kernel-pi3.img` |
| `work/build/Emu68-pi4.img` | Kernel for Pi 4 and 400; on the card `kernel-pi4.img` |
| `work/out/Pi4000v….img` | The SD card image: one 256 MB boot partition |

The image holds only the boot partition. Pi4000 makes the data partition
**PI4000** by itself when the card first starts in a Pi.

The only ROM in the image is the free AROS. Your Kickstart goes onto the
finished card: [SETUP.md](SETUP.md#3-kickstart). Please do not
pass on images with Commodore ROMs in them.

The version number in the menu and in the file name comes from the file
`VERSION`, the default Amiga settings from `image/config/A4000.uae`.

## Image options

Set in front of `scripts/make-image.sh`, or of `scripts/wsl-build.sh image` or `pi500-amiga` in
an Ubuntu shell:

| Option | Effect |
|---|---|
| `EXFAT_MB=512` | Makes the data partition right away, 512 MB large. For tests only: it does not grow to the card's size |
| `WITH_LOG=1` | Together with `EXFAT_MB`: switches the diagnostic log on from the first start. Always on for the Pi 500 card |
| `INITRAMFS=/path/file` | Another built-in ROM instead of AROS (256 KB, 512 KB or 1 MB). Rarely useful: ROMs on the card are easier to change |

`scripts/build-initramfs.sh my.rom` alone has no effect on the image:
`make-image.sh` runs that script again, with AROS.

## After a change

You do not have to write the whole card again, and your files on it stay:

1. Build, for example only the Pi 4 kernel:

   ```powershell
   wsl -d Ubuntu -- bash scripts/wsl-build.sh 4
   ```

2. Put the card into the PC and open the drive **PI4000-BOOT**.
3. Copy `work\build\Emu68-pi4.img` over `kernel-pi4.img`
   (for the Pi 3: `Emu68-pi3.img` over `kernel-pi3.img`).
4. Eject the card properly, then start the Pi.

Keep `config.txt` on the card: Pi4000 stores the HDMI choice in it.

Before an image goes to somebody else, walk through
[RELEASE-CHECKLIST.md](RELEASE-CHECKLIST.md).

## Tests on the PC

```powershell
wsl -d Ubuntu -- bash scripts/wsl-build.sh test
```

Expected last line: `29 passed, 1 known failure(s), 0 failed`. The known one,
`test_rc13_drive_id`, expects fewer floppy drives than the four that are now
the default.

These tests check logic such as the chipset, floppy, mouse and the FAT/exFAT
writer. They cannot show that a change works on a Pi: picture, sound, USB, SD
card and timing need real hardware.

Other tests with their own needs, each described at the top of its script:
`tools/tests/run_hd_test.sh`, `run_mkfs_test.sh` and `smb/run.sh` (root).

## The Amiga driver (bmhd)

`tools/bmhd` is the part that runs on the Amiga: hard disks and the graphics
card. Its finished form is checked in as
`machine/Emu68/src/boards/bmhd.device.h`, so a normal build does not make it.

Only after changing `tools/bmhd`, run in Ubuntu, in a Linux checkout:

```sh
tools/bmhd/build.sh
```

This rewrites the checked-in file. Another compiler version gives another
binary even without a source change (GCC 15 from Ubuntu 26.04 does), so do not
commit it by accident, and test every new one on a Pi.

## If something fails

| Message or symptom | Reason and remedy |
|---|---|
| `$'\r': command not found`, `bad interpreter` | A script with Windows line ends, usually from a checkout made before `.gitattributes` existed. Remove them: `wsl -d Ubuntu --exec sed -i 's/\r$//' scripts/wsl-build.sh`. The build copy of everything else is converted anyway |
| `aarch64-linux-gnu-gcc-13: not found` | Run `setup` again. Ubuntu older than 24.04 does not have this package |
| `gnu/stubs-lp64_be.h: No such file` | Ubuntu's headers lack the big-endian variant. `build-kernel.sh` supplies it; build through that script, not with cmake directly |
| `expected identifier … before '_Generic'` in `support.h` | Source older than the fix for glibc 2.43 (Ubuntu 26.04): update the source |
| `exists and is not a build copy` | The folder for the build copy holds something else. Choose another one with `BUILD_TREE` |
| `start.elf fehlt` | The Pi firmware is missing: run `scripts/setup.sh` |
| `WARNUNG: … nicht verfügbar` in `setup.sh` | A download failed. Run it again; files already there are kept |
| `wsl` does not know "Ubuntu" | `wsl -l -v` lists the names; use yours after `-d` |
