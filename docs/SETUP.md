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
  supported since v1.44: [what works](../README.md#raspberry-pi-500). The **Raspberry Pi 5** is
  **beta, experimental and not tested yet** (v1.92), and only the newer board, "Rev 1.1", is supported:
  [please read this first](../README.md#raspberry-pi-5-beta).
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

**The starts after that are quick (v1.77).** The first one looks at your Pi and
remembers what it found; from then on the Amiga starts while USB comes up.
**F11 → System → Quick start** switches this off (then **Save**). Switch it off
for one start after you put a HAT or a PoE fan on the Pi. If a quick start ever
does not get as far as the menu: put `quickstart=off` into
`amiga/dat/bm-amiga.ini` on the PC.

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

**F12** opens the menu. In a long list a letter jumps to the next name that starts with it, and
Shift + Up/Down turns a page. Left/Right chooses the drive (DF0 to DF3), Up/Down the disk, Enter
inserts it. `< new blank disk >` makes an empty one.

Pi4000 also reads `.ipf` and `.zip` files in the same folder.
Select a ZIP in F12 and press Enter. A single disk goes straight into the
drive. For several disks, select one from the list. Press F12 again to
return to the inserted disk inside the ZIP. Switch to an empty drive to
pick a second disk from the same archive. Backspace returns to the
containing folder. The selected member is remembered in the profile
as `archive.zip|member`. Eject it before reverting to older firmware.

ZIP disks and IPFs are read-only. For a writable ADF, extract it first.
ZIP supports Store and Deflate, up to 64 disks and 2048 entries, with
member paths up to 95 bytes. Encrypted and ZIP64 archives are unsupported.
IPF support is limited to ordered CAPS encoder 1 images with 84 cylinders,
two sides, fixed density and no weak bits, up to 1802240 bytes.

Whatever the Amiga writes goes into the standalone `.adf` file a few seconds later. Keep
a copy of disks that matter to you.

For games over several disks, insert disk 2 in DF1, or change the disk in DF0
when the game asks.

## 5. Hard disks and Workbench

Pi4000 takes up to 16 hard disks, DH0 to DH15, chosen in **F11 → Drives**.
DH4 and up appear there as soon as the one before is in use.
**DH0 starts the system.** Each can be one of two kinds:

| | Goes into | Shown as | Good for |
|---|---|---|---|
| Image | `amiga/hdf/Work.hdf` | `Work.hdf` | Complete systems, existing WinUAE images |
| Folder | `amiga/hdd/Work/` | `[Work]` | Swapping files with the PC |

An image may be one folder deeper (`amiga/hdf/ClassicWB/System.hdf`). In
`amiga/hdd` every folder is a drive of its own; loose files there are not.

An image may also be on a USB stick (v2.05, Pi 4, 400 and 500), and the Amiga
can start from it: [USB-STICK.md](USB-STICK.md).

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
- **Controllers:** F11 → Bluetooth → Search controllers. The Pi 500 and Pi 5
  take [one at a time](../KNOWN_ISSUES.md). USB controllers work on
  the Pi 3 and [Pi 4, 400, 500 and 5](#usb-controllers-on-pi-4-and-pi-400).
  To play with the keyboard, choose F11 → Controller → Keyboard joystick.
  **Arrows+Ctrl+Alt** also has button 2 (Alt), for games that jump with it.
- **WLAN:** F11 → WLAN:
  switch it on, choose the network, enter the password (WPA2). Afterwards you can copy ROMs, floppies and disks from the PC:
  - in the browser at `http://pi4000.local`
  - in Windows Explorer at `\\PI4000\amiga`, any user name, password `amiga`
- **Graphics card (RTG):** install Picasso96, choose the card **uaegfx**, then
  a `Pi4000:` mode in Prefs/ScreenMode. Needs a real Kickstart 3.x, not AROS.
  **No such modes there, for example with AmigaVision?** Its own startup does not load Picasso96's
  driver. `amiga/hdd/tools/rtg-amigavision` has **RTG-Install** to double-click, which adds it once and for all.
- **RAM:** F11 → Memory. Chip RAM up to 2 MB. **Fast RAM: Max** is everything there
  is (Zorro III and the Pi's own memory) and right for nearly everything. **8 MB** is
  a Zorro II card alone, for old programs that only know 24-bit addresses.
- **AHI sound on HDMI:** programs that play through AHI can go to HDMI in 16 or 24
  bits instead of through Paula. Needs AHI 6. The driver and how to install it: `amiga/hdd/tools/ahi`.
- **Compatibility:** F11 → System → Compatibility → **UAE**, then Save (the Amiga restarts).
  Software that looks for UAE by its expansion cards (manufacturer 2011), such as
  `DetectUAE` in Coffin, then takes Pi4000 for UAE. Off as shipped.
  Coffin R65 then picks the sound driver `uae.audio`. It plays on HDMI as well, in 16 bits and without
  installing anything; it cannot record. The AHI driver above has 24 bits too.
  Game launchers made for UAE change its settings with `C:uae-configuration`. That works for the CPU's
  speed (`cpu_speed`, `cpu_multiplier`; `cpu_speed max` goes back to the one set in F11). Other settings
  are accepted without an effect.

### Plain hard disk images with PFS3 or SFS (Beta, v2.07)

An image with a partition table (RDB) brings its file system along; there is
nothing to do. A plain image, one partition and no table, as WinUAE makes them,
worked with FFS only. For PFS3 or SFS put the file system itself onto the card:

1. Get `pfs3aio` (Aminet: `disk/misc/pfs3aio.lha`) or `SmartFilesystem`
   (Aminet: `disk/misc/SFS.lha`) and unpack it.
2. Copy that one file into `amiga/fs` on the drive **PI4000**. Make the folder if
   it is not there. Its name has to begin with `pfs`, `sfs` or `smart`.
3. Choose the image in F11 → Drives as always. Pi4000 sees by itself which file
   system it is. The Amiga can start from it, too.

**A new, empty image** does not say what it wants to be. Name the file system in
the drive's line in `amiga/config/A4000.uae`, in the same place as in WinUAE:

```
hardfile2=rw,DH1:work.hdf,32,1,2,512,-1,pfs3aio,uae1
```

Then format it on the Amiga. After that the name is no longer needed.

Is the drive not there? Switch on F11 → System → Log: the lines with `amiga/fs`
say what is missing. Tried in a simulated Pi with the PFS3 and SFS of AROS
(format, write, restart, read), not on a real one yet.

### A Bluetooth speaker (Beta, v2.06)

Pi 3, Zero 2 W, 4 and 400; tried on a Pi 4 and a Pi 400 with one speaker, an
EDIFIER R1700BT. By galp49893-dot ([#100](https://github.com/simplemusic-repo/Pi4000/pull/100)).

1. Put the speaker into its pairing mode.
2. **F11 → Bluetooth → Search speakers**, about 10 seconds. What was found
   appears as a row of its own: **Enter** pairs it.
3. **Speaker → Enter** connects it, and the sound starts. Enter once more
   disconnects it. After a restart of the Pi a saved speaker may come back by
   itself; if it does not, press Enter on that row again.

Good to know:

- You hear **Paula**, the Amiga's own sound chip. AHI, CD music and the floppy
  sounds do not go to the speaker yet.
- HDMI, headphone jack or USB keep playing; the volume in F11 → Sound counts for
  the speaker too.
- Bluetooth sound comes a little late, as on every device.
- One speaker is kept. **Paired → remove all** forgets it together with the controllers.
- Controllers and a speaker at the same time, and the Pi 3, are not tried yet.
  Not on the Pi 500 and Pi 5.

### Bluetooth controllers

All models with Bluetooth (Pi 3, Zero 2 W, 4, 400, 500, 5). The Pi 500 and Pi 5 take one controller at a time; tried
on a Pi 500 with a PlayStation 4 type controller, not with Bluetooth LE, and not on a Pi 5 yet:

1. Put the controller into pairing mode. Xbox: hold the small button at the top
   until the Xbox button blinks fast. PlayStation 4: Share + PS. Switch Pro: the
   small button at the top.
2. **F11 → Bluetooth → Search controllers**, about 15 seconds. The switch at the
   top (since v1.98) must be **On**.
3. Choose the controller, Enter. From then on it connects by itself when it is
   switched on.

| Controller (Bluetooth) | State |
| --- | --- |
| PlayStation 4, Switch Pro | Work |
| 8BitDo SN30 Pro, in every mode | Works since v1.80, confirmed on a Pi 400 |
| Xbox Series X and S, Xbox One with newer firmware, others with Bluetooth LE | New in v1.85, not confirmed yet |
| Xbox One before 2016 (the plastic around the Xbox button is a separate piece) | No Bluetooth in it: use a cable |

<a id="usb-controllers-on-pi-4-and-pi-400"></a>

### USB controllers on Pi 4, 400, 500 and 5

On the **Pi 500** and **Pi 5** since v1.96, with the same controllers as on the
Pi 4 and in any of the USB sockets. Not confirmed on a real one yet.

Plug in the controller or receiver before starting Pi4000 or while it is
running. The first controller uses Amiga port 2 by default. To change the
port or assign buttons, open **F11 → Controller**. On a Pi 400 you can
also open the menu with **Ctrl + Esc**.

| Controller (USB) | State |
| --- | --- |
| Old and simple joysticks, gamepads and adapters (HID) | Work, also with two sockets, long reports or several report numbers (v1.72) |
| Logitech F310 | Confirmed with the switch on the back on **D** (Pi 4, v1.68). **X** since v1.72, not confirmed yet |
| Xbox 360 with a cable, and look-alikes of any maker (8BitDo, GameSir, Logitech, PowerA ...) | Since v1.72 of any maker; before only those with Microsoft's own number |
| Xbox 360 wireless receiver | Confirmed (`045e:0719`): the controller on the receiver's first channel |
| Xbox One, Series, the first Xbox | New in v1.72, not confirmed yet |
| PlayStation 3, 4, 5 and Switch Pro with a cable | New in v1.72, not confirmed yet |

If a controller has several modes, try the others too (8BitDo: hold another
button while plugging it in; Logitech: the switch on the back). **F11 →
Controller** shows how many are connected. A controller that is plugged in but
cannot be used is shown there with its number and "not supported": please
[report it](https://github.com/simplemusic-repo/Pi4000/issues) with that number
and a `log.txt`. Reports about controllers that work are just as welcome.

The D-pad and the left stick control direction. A and B (Cross and Circle)
default to Fire and Fire 2; old controllers number their buttons in their own
way, so set them up in **F11 → CD32 pad**. A wireless receiver reserves one of
the two USB controller places even when the controller is off. If a GPIO
joystick is enabled on the same Amiga port, it takes priority. On a **Pi 3**
simple HID controllers, Xbox 360 and Xbox One with a cable work; those Xbox
controllers give only directions and fire there.

**CD32 pad** (v1.68, all models, USB and Bluetooth): only for a pad of the
CD32, or a controller that is to be exactly that. With **F11 → CD32 pad →
CD32 pad** on (up to v1.71: F11 → Controller), the buttons lie as on the CD32's pad: Cross red (fire), Circle
blue, Square green, Triangle yellow, L1 and R1 the shoulders, Start
Play/Pause. The setup by hand and Fire, Fire 2, Jump and Autofire in F11 → Controller are greyed out and rest;
switched off, they are back as they were (v1.71). Only the menu button always
stays the menu button. Off by default. In Amiga port 1 it is there while a
controller is used, not the mouse.

**Setting up your own controller** (v1.70, all models): every controller
numbers its buttons in its own way. In **F11 → CD32 pad** (up to v1.71:
Controller setup) leave the CD32 pad **off**; below it you can say which one is L1, R1,
L2 and so on. Press a button on the controller first, choose **Assign all** and
press what the menu asks for; Enter on the keyboard means "it has none", Esc
stops. Each row can also be set alone, and **Remove setup** goes back. Then
**Save**. After that every button reaches the Amiga, with the CD32 pad off
(v1.71): Square, Triangle, L1, R1 and Start as green, yellow, the shoulders and
Play/Pause at the joystick port, for programs that know such a pad; L2, R2,
Select and Home as the Amiga's raw keys $5A, $5B, $5C and $5D. Fire, Fire 2,
Jump and Autofire are chosen in F11 → Controller. **Menu button** at the end of
F11 → CD32 pad is the button that opens the F11 menu (v1.76, before in
Controller). The setup belongs to the controller type; up to four are kept.

**A setup for each kind of game (v1.76):** set the buttons in **F11 →
Controller**, choose **Save setup as** and type a name, for example "Shooter" or
"Racing" (the keyboard is needed for that; with a controller alone, fire takes
the name offered). **My setup** changes between the saved ones with left and
right. Up to eight; the same name again replaces one, **Delete my setup** removes
it. **Set to default** at the top puts everything back as on the first day. What
"Assign all" learned and the menu button stay in all of them.

The three devices tested on a Pi 400 were a Microsoft receiver with an
Xbox 360 wireless controller, an Arduino adapter using wired Xbox 360
input and an Arduino HID joystick (`2341:8036`). Each was tested separately.

## Configurations

*(since v2.04)* One Amiga for Workbench, one for A500 games, one for AGS: keep each
under a name of your own and change between them in the menu.

![F11 > Configurations](images/menu-configurations.png)

1. Set everything up as you want it in **F11**.
2. **F11 → Configurations → Save as**, type a name, **Enter**. This saves the
   current settings as well, just like **Save**.
3. To change, choose a name and press **Enter** twice. The Pi waits until the
   drives are quiet and restarts with it.

**Kept in a configuration:** Kickstart, chipset, PAL/NTSC, RAM, CPU speed and
Chip RAM speed, Compatibility, DH0-DH15, the disks in the drives, floppy turbo, the
display settings, stereo and audio filter, what the controller's buttons do.
**The same for all:** WLAN, Bluetooth, language, sound output, volumes, mouse speed,
Pi clock, the buttons learned from your controller, log and LEDs.

- A configuration changes only when you save it again under its name. **running
  (changed)** means that something is set differently now. Disks and CDs you change
  while playing do not count.
- **Delete**: choose which one with Left/Right, then Enter twice. The Amiga goes on
  as it is.
- If a Kickstart, a hard disk image or a folder is missing, the menu says which one
  before it restarts.
- Hard disk images are not copied: two configurations with the same image share it.
- The files are `amiga/config/setups/NAME.uae` on the drive PI4000. Copy them to
  keep or share them. An `.uae` file from WinUAE works there too; its images and
  Kickstart are looked for in `amiga/hdf` and `amiga/rom`.

## Switching off

Press **F11 → Power off** (or Ctrl + F10, Pi 400: Fn + F10) and wait for the
message **You can switch off now**. Only then are the last changes on the card.
Pulling the power earlier can lose them.

On the PC, eject the card before you pull it out.

## Updating

### From the menu (v1.94 and later)

1. Connect the Pi to your [WLAN](#6-picture-sound-controllers-network).
2. **F11 → System → Pi4000 update.** If there is a newer version, the window
   shows what is new or fixed since yours (Up/Down scrolls). Red letters mean:
   read this first – the settings have to be made again, or this version needs
   the full image.
3. Save your work on the Amiga, then choose **Install**. A bar shows the
   download and the installation. **Do not switch off**; everything else is
   locked until it is done.
4. "Restart?" – **Yes**.

Your files, the settings and `config.txt` stay as they are. Should the power go
away anyway: the Pi starts, and if the files were just changing places, that
start finishes it.

**If a version does not start at all:** card into the PC, open the drive
**PI4000-BOOT**, copy everything from its folder `previous` (except `files.txt`)
over the files next to it.

### By hand

Unpack `Pi4000vX.XX-update.zip` from the
[release](https://github.com/simplemusic-repo/Pi4000/releases), switch the Pi off, put the card into the PC and copy what is in its
folder `PI4000-BOOT` onto the drive of that name, and the folder `amiga` in
`PI4000` onto the drive **PI4000**. Let it replace the files there. Your own
build: [BUILDING.md](BUILDING.md#after-a-change).

### A new image

Writing a new image **erases the whole card**, your files included. Save the folder `amiga` from the drive PI4000
first and copy your files back after the first start.

## If something does not work

| What you see | What to do |
|---|---|
| AROS starts, though my ROM is on the card | Choose it: F11 → System → Kickstart, then Save |
| My ROM is not in the menu | Wrong size, an encrypted ROM, or not directly in `amiga/rom`: see [Which file](#which-file) |
| AROS says "Waiting for boot device" | Not a fault: AROS is running and has no disk and no DH0 yet, a new card holds none. Copy floppies (`.adf`) into `amiga/adf` or a hard disk (`.hdf`) into `amiga/hdf`, then insert one with F12 or choose DH0 in F11 |
| "Insert disk" picture | Correct when there is no disk and no DH0. Insert one with F12 or choose DH0 |
| My hard disk does not start | It must be DH0 and saved. `.hdf` files go into `amiga/hdf`, folders into `amiga/hdd`. Try the matching Kickstart |
| DH0 is shown but cannot be read | It is empty: format it, see [above](#install-workbench-31-on-an-empty-disk) |
| Settings are gone after a restart | F11 → Save was missing |
| The monitor stays black, or shows only the Pi's rainbow picture | Pi4000 uses only one of the two HDMI sockets (HDMI0) on a Pi 4, 400, 500 or 5 – try the other socket first; it is easy to mix them up. Then put `pi4000_hdmi=auto` and `hdmi_group=0` into `config.txt` on PI4000-BOOT |
| No drive PI4000 on the PC | It appears after the first start in the Pi. Windows may also need a drive letter: Disk Management |
| A Pi 500 shows nothing | Use the HDMI socket next to the power socket. Images before v1.44 do not start on a Pi 500: [README](../README.md#raspberry-pi-500) |
| A Pi 5 shows "does not run on this Raspberry Pi", or nothing | Only the newer Pi 5 ("Rev 1.1") is supported, and that is experimental. It needs the full image of v1.92 or later: [README](../README.md#raspberry-pi-5-beta) |
| Scrolling stutters | HDMI output to `720p` or `1080p`, as above. Some monitors turn 50 Hz into 60 Hz themselves |

**Make a log:** switch on **F11 → System → Log** and repeat the problem. It works
at once and stays on for the next starts, no Save needed. What happened is then in
`amiga/sys/log.txt` on the drive PI4000. Switch it off afterwards, as logging
slows the Amiga down a little; the file stays, but nothing more is written.

No picture, so no menu? If the switch was never used, an empty file `log.txt`
in `amiga/sys` turns the log on too. Before v1.94 that is the only way.

More known limits: [KNOWN_ISSUES.md](../KNOWN_ISSUES.md).
