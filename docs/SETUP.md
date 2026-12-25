# Setting up and running Pi4000

From an SD card image to a running Amiga. Where the image comes from: the
project's releases page, or your own build ([BUILDING.md](BUILDING.md)).

- [What you need](#what-you-need)
- [1. Write the card](#1-write-the-card)
- [2. First start](#2-first-start)
- [3. Kickstart](#3-kickstart)
- [4. Floppies](#4-floppies)
- [5. Hard disks and Workbench](#5-hard-disks-and-workbench)
- [6. Picture, sound, controllers, network](#6-picture-sound-controllers-network)
- [Switching off](#switching-off)
- [Updating](#updating)
- [If something does not work](#if-something-does-not-work)

## What you need

- **A Raspberry Pi 3A+, 3B, 3B+, Zero 2 W, 4, 400 or 500.** The Pi 500 is
  supported since v1.44: [what works](../README.md#raspberry-pi-500).
- A microSD card. Everything on it will be erased. 8 GB or more is sensible.
- An HDMI monitor or TV, a USB keyboard, a USB mouse.
- For most Amiga software, **your own Kickstart ROM** and Workbench disks.
  They are copyrighted and not included. Legal sources are a dump of your own
  Amiga, Amiga Forever (Cloanto) and AmigaOS 3.2 (Hyperion).

Without a Kickstart ROM, Pi4000 starts with the free AROS. That shows that
everything works, but many Amiga programs need the original.

## 1. Write the card

Use the **Raspberry Pi Imager** (Operating System → Use custom) or
**balenaEtcher** and choose the image file (`.img`, or `.img.xz` from a
release; it need not be unpacked). If the Imager offers to apply OS settings,
answer **No**: Pi4000 is not Linux and does not read them.

If Windows then offers to format the card, choose **Cancel**.

## 2. First start

Put the card into the Pi, connect the monitor and keyboard, then the power.

On this start Pi4000 makes the data partition **PI4000** on the rest of the
card, which takes a few seconds. **Do not switch off** until the welcome
window appears. Choose **Continue** with Enter: the Amiga is running, with
AROS.

Two key combinations to remember:

| Keys | Opens |
|---|---|
| **F11** or **Ctrl + Esc** | Settings |
| **F12** or **Ctrl + Tab** | Floppies |

On a Pi 400 use the ones with Ctrl. In the menus: Up/Down choose, Left/Right
change a value, Enter does it, Esc goes back.

**Settings only last after F11 → Save.** Some take effect after the restart
that Save then does.

## 3. Kickstart

Adding a ROM takes **two** steps. Copying the file is not enough, because new
cards are set to AROS.

**Step 1: copy the ROM.** [Switch off](#switching-off), put the card into the
PC, open the drive **PI4000** and copy the ROM into `amiga/rom`. With WLAN this
also works over the network.

**Step 2: choose it.** Start the Pi, press **F11 → System → Kickstart**,
press Left/Right until your file is shown, then **Save**. The Pi restarts with
it. With Kickstart 3.1 and no disk you now see its "insert disk" picture: that
is correct.

### Which file

For an A4000 take **Kickstart 3.1** (version 40), named `kick31.rom`.

- The file must be exactly **262144, 524288, 1048576 or 2097152 bytes** (256 KB,
  512 KB, 1 MB, 2 MB). Anything else is ignored and does not appear in the menu.
- Encrypted ROMs (Amiga Forever files that come with a `rom.key`) are a few
  bytes longer and are therefore ignored. Use an unencrypted copy.
- The file name is free, as the version is read from the contents. Only a ROM
  without a readable version goes by its name:

| Name | Version |
|---|---|
| `kick13.rom` | 34 |
| `kick20.rom` | 37 |
| `kick30.rom` | 39 |
| `kick31.rom` | 40 |
| `kick314.rom` | 46 |
| `kick32.rom` | 47 |

- Byte-swapped dumps are recognised and corrected.
- Keep `aros` out of the names of other ROMs: such files are taken for AROS.

### What the choices in the menu mean

| Menu | In `A4000.uae` | Meaning |
|---|---|---|
| a file name | `kickstart_rom_file=kick31.rom` | This file. If it is missing, another ROM of the same version, else AROS |
| `AUTO …` | `kickstart_rom_file=` | The first Kickstart 3.1 in `amiga/rom`, else AROS |
| `AROS` | `kickstart_rom_file=:AROS` | The free AROS; **the setting on a new card** |
| `BUILT-IN` | `kickstart_rom_file=:BUILTIN` | The ROM inside the boot partition, also AROS |

You can also make the setting on the PC, in `amiga/config/A4000.uae` on the
drive PI4000, with a plain text editor. **F11 → Defaults** sets it back to AROS.

## 4. Floppies

Copy `.adf` files into `amiga/adf`, also in subfolders. A normal disk is exactly
901120 bytes, an HD disk 1802240 bytes; other sizes are not shown.

**F12** opens the menu. Left/Right chooses the drive (DF0 to DF3), Up/Down the disk, Enter
inserts it. `< new blank disk >` makes an empty one.

Whatever the Amiga writes goes into the `.adf` file a few seconds later. Keep
a copy of disks that matter to you.

For games over several disks, insert disk 2 in DF1, or change the disk in DF0
when the game asks.

## 5. Hard disks and Workbench

Pi4000 takes up to four hard disks, DH0 to DH3, chosen in **F11 → Drives**.
**DH0 starts the system.** Each can be one of two kinds:

| | Goes into | Shown as | Good for |
|---|---|---|---|
| Image | `amiga/hdf/Work.hdf` | `Work.hdf` | Complete systems, existing WinUAE images |
| Folder | `amiga/hdd/Work/` | `[Work]` | Swapping files with the PC |

An image may be one folder deeper (`amiga/hdf/ClassicWB/System.hdf`). In
`amiga/hdd` every folder is a drive of its own; loose files there are not.

### Use an image or folder you already have

1. Copy it onto the card as in the table.
2. **F11 → Drives → DH0**: Left/Right until it is shown.
3. **Save**. The Pi restarts from it.

A system made for another Amiga may need another Kickstart: OS 3.2 needs its
own 3.2 ROM, Workbench 3.1 goes with Kickstart 3.1.

### Install Workbench 3.1 on an empty disk

You need Kickstart 3.1, already [chosen](#3-kickstart), and the Workbench 3.1
floppies as `.adf` files in `amiga/adf`.

1. **F11 → Drives → New hard disk**: Left/Right for the size (500 MB is
   plenty), **Enter**. Wait until `Neu1.hdf made` is shown.
2. Set **DH0** to `Neu1.hdf`, then **Save**. The Pi restarts.
3. **F12**: insert the `Install` disk in DF0. If the Amiga does not start from
   it, reset it with F12 → RESET.
4. On the Workbench, click the unformatted DH0 icon once and choose
   **Icons → Format Disk** from the menu bar (hold the right mouse button).
   Name it `System`, switch **Fast File System** on, choose **Quick Format**.
5. Open the `Install` disk, start the installation and follow it. Change
   disks with F12 when it asks for one.
6. At the end remove the floppy (F12) and reset. The Amiga starts from DH0.

The steps 3 to 6 are the Amiga's own; the wording differs a little between
versions. The disk needs no HDToolBox and no partitions.

### Games and WHDLoad

Games on floppy start from the drive. Many expect a slower Amiga: set
**F11 → System → CPU speed** to `68020` or `68000` if one runs too fast, and
switch **Floppy turbo** off if one does not load. Games installed on the hard
disk with WHDLoad cause the least trouble.

**CPU speed per game (v1.52):** the Shell command `CPUSpeed` sets the same
speeds as the menu. Copy it once from `amiga/hdd/tools/cpuspeed` to `C:`
(make the folder `tools` a drive first: F11 → Drives → a free DH → `[tools]`).
For a WHDLoad game that needs a slower CPU, put into its tooltypes:

    ExecuteStartup=CPUSpeed A1200
    ExecuteCleanup=CPUSpeed RESTORE

The game then runs like on an A1200 and Workbench goes back to full speed
afterwards. `CPUSpeed LIST` shows all speeds (`FULL`, `A4000`, `A3000`,
`A1200`, `A500` …), `CPUSpeed` alone the one in use. The speed holds until
power-off or a change in the menu; it is not saved on the card.

Since v1.66 the command also sets the Chip RAM speed (below), alone or together
with a CPU speed: `CPUSpeed CHIP=FAST`, `CPUSpeed A1200 CHIP=REAL`. `RESTORE`
brings both back. A few programs need it before WHDLoad starts: for *9 Fingers*
by Spaceballs, run `CPUSpeed A1200 CHIP=REAL` in the Shell first. After an update
from an older version, copy `CPUSpeed` to `C:` again.

**Chip RAM speed (v1.53):** like a real A4000, Pi4000 lets the CPU reach Chip
RAM only at 7 MHz (**F11 → System → Chip RAM speed: Real**). Programs that
work a lot in Chip RAM are slow then, as on the real machine. **Fast** lifts
that, like Amiberry and WinUAE do – handy for Workbench programs, but games
and demos that count on the real timing may run differently. Save keeps it.

## 6. Picture, sound, controllers, network

Everything is in F11; the [README](../README.md#settings-f11) lists every item.
The ones most people need:

- **Smooth scrolling:** F11 → Display → HDMI output → `720p` or `1080p`, then
  Save. The Pi then sends 50 Hz, like a PAL Amiga.
- **PAL or NTSC:** F11 → System → Video standard.
- **Sound:** F11 → Sound → Sound output: HDMI, headphone jack (Pi 3 only) or a
  USB sound card (Pi 4 and 400).
- **Controllers:** F11 → Bluetooth → Search controllers. USB controllers work on
  the Pi 3 and [Pi 4 / Pi 400](#usb-controllers-on-pi-4-and-pi-400).
  To play with the keyboard, choose F11 → Controller → Keyboard joystick.
- **WLAN:** F11 → WLAN:
  switch it on, choose the network, enter the password (WPA2). Afterwards you can copy ROMs, floppies and disks from the PC:
  - in the browser at `http://pi4000.local`
  - in Windows Explorer at `\\PI4000\amiga`, any user name, password `amiga`
- **Graphics card (RTG):** install Picasso96, choose the card **uaegfx**, then
  a `Pi4000:` mode in Prefs/ScreenMode. Needs a real Kickstart 3.x, not AROS.
- **RAM:** Chip RAM is set in F11 → Memory. Fast RAM is always the maximum,
  whatever the `.uae` file says.

### USB controllers on Pi 4 and Pi 400

Plug in the controller or receiver before starting Pi4000 or while it is
running. The first controller uses Amiga port 2 by default. To change the
port or assign buttons, open **F11 → Controller**. On a Pi 400 you can
also open the menu with **Ctrl + Esc**.

| USB input | What to use |
| --- | --- |
| Microsoft Xbox 360 Wireless Gaming Receiver (`045e:0719`) | Turn on a controller paired to the receiver's first channel. The driver requests a steady player-one light. |
| Wired Xbox 360 input (`045e:028e`) | Connect a device with the Xbox 360 controller interface on interface 0. |
| HID joystick or gamepad | Use a standalone device with one non-boot HID interface and a single unnumbered input report. Digital axes with values −1, 0 and +1 are supported. |

For both Xbox input paths, the D-pad and left stick control direction.
A and B default to Fire and Fire 2. A receiver reserves one of the two
USB controller slots even when the controller is off. Only connected
controllers count in the menu. If a GPIO joystick is enabled on the same
Amiga port, it takes priority.

**CD32 pad** (v1.68, all models, USB and Bluetooth): with **F11 → Controller
→ CD32 pad** on, the controller is the seven button pad of the CD32 for games
that know it. Red is Fire, blue is Fire 2. The other five have rows of their
own, by default the controller's buttons 3 (green), 4 (yellow), 5 and 6
(shoulders) and 8 (Play/Pause). A button that is already fire, jump, autofire
or the menu button stays that; the row then says "in use". Off by default.
In Amiga port 1 it is there while a controller is used, not the mouse.

The three devices tested on a Pi 400 were a Microsoft receiver with an
Xbox 360 wireless controller, an Arduino adapter using wired Xbox 360
input and an Arduino HID joystick (`2341:8036`). Each was tested separately.

## Switching off

Press **F11 → Power off** (or Ctrl + F10, Pi 400: Fn + F10) and wait for the
message **You can switch off now**. Only then are the last changes on the card.
Pulling the power earlier can lose them.

On the PC, eject the card before you pull it out.

## Updating

Writing a new image **erases the whole card**, your files included. To keep
them, only replace the kernel:

1. Switch off, put the card into the PC, open the drive **PI4000-BOOT**.
2. Copy the new kernel over the old one: `kernel-pi4.img` for the Pi 4 and 400,
   `kernel-pi3.img` for the others. From your own build:
   [BUILDING.md](BUILDING.md#after-a-change).

If you do write a new image, save the folder `amiga` from the drive PI4000
first and copy your files back after the first start.

## If something does not work

| What you see | What to do |
|---|---|
| AROS starts, though my ROM is on the card | Choose it: F11 → System → Kickstart, then Save |
| My ROM is not in the menu | Wrong size, an encrypted ROM, or not directly in `amiga/rom`: see [Which file](#which-file) |
| "Insert disk" picture | Correct when there is no disk and no DH0. Insert one with F12 or choose DH0 |
| My hard disk does not start | It must be DH0 and saved. `.hdf` files go into `amiga/hdf`, folders into `amiga/hdd`. Try the matching Kickstart |
| DH0 is shown but cannot be read | It is empty: format it, see [above](#install-workbench-31-on-an-empty-disk) |
| Settings are gone after a restart | F11 → Save was missing |
| The monitor stays black, or shows only the Pi's rainbow picture | Pi4000 uses only one of the two HDMI sockets (HDMI0) on a Pi 4, 400 or 500 – try the other socket first; it is easy to mix them up. Then put `pi4000_hdmi=auto` and `hdmi_group=0` into `config.txt` on PI4000-BOOT |
| No drive PI4000 on the PC | It appears after the first start in the Pi. Windows may also need a drive letter: Disk Management |
| A Pi 500 shows nothing | Use the HDMI socket next to the power socket. Images before v1.44 do not start on a Pi 500: [README](../README.md#raspberry-pi-500) |
| Scrolling stutters | HDMI output to `720p` or `1080p`, as above. Some monitors turn 50 Hz into 60 Hz themselves |

**Make a log:** put an empty file `log.txt` into `amiga/sys` on the drive
PI4000, start the Pi and repeat the problem. The file then holds what
happened. Delete it afterwards, as logging slows the Amiga down a little.

More known limits: [KNOWN_ISSUES.md](../KNOWN_ISSUES.md).
