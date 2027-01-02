<h1 align="center">Pi4000 – An Amiga 4000 on your Raspberry Pi</h1>

<!-- THANKS: user names only (no real names), in alphabetical order. Everyone whose code - a pull
     request, a patch, a fix sent in an issue - brought a new function or mended a fault is added. -->
<table align="center"><tr><td align="center">
  <h2>💛 Thank you to everyone who contributes! 💛</h2>
  <p><b>Without you, a project like this would not be as beautiful as it is now.</b></p>
  <p>
  <kbd>⭐&nbsp;<b>CooLajz</b>&nbsp;⭐</kbd> <kbd>⭐&nbsp;<b>Foxxxxman</b>&nbsp;⭐</kbd> <kbd>⭐&nbsp;<b>galp49893&#8209;dot</b>&nbsp;⭐</kbd> <kbd>⭐&nbsp;<b>gheydon</b>&nbsp;⭐</kbd> <kbd>⭐&nbsp;<b>hrwath</b>&nbsp;⭐</kbd>
  <kbd>⭐&nbsp;<b>katrav2</b>&nbsp;⭐</kbd> <kbd>⭐&nbsp;<b>mcgurk</b>&nbsp;⭐</kbd> <kbd>⭐&nbsp;<b>nobody</b>&nbsp;⭐</kbd> <kbd>⭐&nbsp;<b>ozdemir&#8209;mehmet</b>&nbsp;⭐</kbd>
  <kbd>⭐&nbsp;<b>SteveElbows</b>&nbsp;⭐</kbd> <kbd>⭐&nbsp;<b>xinteksik</b>&nbsp;⭐</kbd>
  </p>
  <p><sub>🕹️ They wrote code for Pi4000: new functions and fixes. 🕹️</sub></p>
</td></tr></table>

<p align="center">
  <a href="https://www.youtube.com/watch?v=jId_QiiHemU"><img src="docs/images/trailer.jpg" alt="Watch the Pi4000 trailer on YouTube" width="640"></a><br>
  <a href="https://www.youtube.com/watch?v=jId_QiiHemU"><b>▶&nbsp;Watch the trailer on YouTube</b></a>
</p>

<p align="center">
  <a href="https://pi4000.com/"><b>🌐&nbsp;pi4000.com</b></a> – the website with all guides:
  <a href="https://pi4000.com/download/">Download</a> ·
  <a href="https://pi4000.com/">Get started</a> ·
  <a href="https://pi4000.com/whats-new/">What's new</a>
</p>

> [!IMPORTANT]
> **🧪 Raspberry Pi 5: BETA – and it runs!** GK-ICP was the first to start Pi4000 on a real Raspberry Pi 5 (v1.94): picture,
> keyboard, mouse and SD card work. It is **one report so far**, so it stays a beta. It is only for the **newer board,
> "Rev 1.1"** (chip BCM2712 D0); the older "Rev 1.0" is not supported.
>
> **Do you own a Pi 5? I would be very happy about your `log.txt`** – whether it works or not! Write the full image, switch on
> **F11 → System → Log**, start again and send the file `amiga/sys/log.txt` from the drive PI4000 in an
> [issue](https://github.com/simplemusic-repo/Pi4000/issues). No picture? Then make an empty file with that name
> on the drive yourself, that switches the log on too. No such drive either? A photo of the screen, or how the green
> LED flashes, helps just as much. [More about the Pi 5](#raspberry-pi-5-beta)

> **Thank you** to **hrwath** and **nobody**, both from the
> [English Amiga Board](https://eab.abime.net/), for their patches: the Pi 500, the A4000 Kickstarts,
> a much faster chipset core and sprites, and many fixes. Details [below](#origins-thanks-and-licences).

> **Having a problem?** Switch on **F11 → System → Log** (since v1.94), repeat what
> goes wrong and send the file `amiga/sys/log.txt` from the drive PI4000 with your
> report. Switch it off again afterwards, as it slows the Amiga down a little.
> Before v1.94: an empty file with this name switches the log on.

> **Do games stutter while scrolling?** Out of the box Pi4000 uses the
> resolution your monitor likes best – often at 60 Hz. For silky-smooth
> scrolling like on a real Amiga (PAL, 50 Hz): set **F11 → Display → HDMI output**
> to **720p** or **1080p**, then **Save** – the Pi restarts and runs at 50 Hz
> from then on.

> **The SD card is prepared the first time it goes into the Pi.** The image
> holds only the small boot partition. On the first start Pi4000 makes the data
> partition **PI4000** (exFAT) on the rest of the card, as large as the card
> allows, and copies the starter files into it. That takes a few seconds.
> Then a welcome window shows where Kickstart ROMs, HDFs, hard disk folders and
> ADFs go. This keeps the release downloads only a few MB in size.

<p align="center"><a href="https://ko-fi.com/benticker"><img src="https://ko-fi.com/img/githubbutton_sm.svg" alt="Support Pi4000 on Ko-fi" height="32"></a></p>

![Pi4000 boot screen](docs/images/boot-screen.png)

<p align="center"><img src="docs/images/sysinfo.png" alt="SysInfo on Pi4000: 68040 with FPU, AGA (Alice/Lisa), PAL"></p>

**A standalone Amiga on the Raspberry Pi – no Linux, no real Amiga, no PiStorm.**

Pi4000 starts directly ("bare metal") on the Raspberry Pi and at its core is
an **Amiga 4000**: a 68040 JIT (Emu68) runs the Amiga code, a virtual AGA
chipset (from AGA-Storm) makes picture and sound. The Pi provides HDMI for
picture and sound, USB for keyboard, mouse and controllers, and the SD card as
storage. Handling and folders follow
[BMCA](https://github.com/simplemusic-repo/bmca).

Pi4000 is a further development of *EMU68AGA Bare Metal* (Future Retro
Fusion). The actual emulator comes from **Emu68** and **AGA-Storm** – see
[Origins, thanks and licences](#origins-thanks-and-licences).

## What it does

- **Starts in seconds** (v1.77): on a Pi 400 the Workbench is there about
  **2.5 seconds** after Pi4000 starts, instead of 13 before – no Linux to boot.
  The Pi's own firmware needs a few seconds before that. The first start
  looks at your Pi and takes a little longer, later ones are quick
  (F11 → System → Quick start)
- Runs on **Raspberry Pi 3A+, 3B, 3B+, Zero 2 W, 4, 400 and 500** (Pi 500 by hrwath, Zero 2 W
  on a TV by nobody; the image picks the right kernel by itself; what works on the Pi 500:
  [Raspberry Pi 500](#raspberry-pi-500)). The **Raspberry Pi 5** is
  **beta and experimental** (v1.92, runs on a first real one), and only for the newer
  board, "Rev 1.1": [Raspberry Pi 5](#raspberry-pi-5-beta). The **Compute Module 4** has USB
  since v1.64, not yet confirmed on real hardware
- Settings in `amiga/config/A4000.uae` in WinUAE/Amiberry format
- Kickstart from `amiga/rom` (`kick13.rom`, `kick20.rom`, `kick31.rom` …),
  also recognised by its contents; Amiga Forever ROMs work when their
  `rom.key` is in `amiga/rom` too
- Up to 4 floppy drives, floppies from `amiga/adf` with subfolders, inserted
  with **F12** or **Ctrl + Tab**; whatever the Amiga writes to a floppy (saved
  games …) ends up in the `.adf` file
- **Real floppy disks** (beta; Pi 4, 400, 500, 3 and Zero 2 W): a PC floppy drive on a
  Greaseweazle or DrawBridge, read, and since v2.07 written to once switched on (Beta) – by katrav2, first tests by xinteksik; [docs/REAL-FLOPPY.md](docs/REAL-FLOPPY.md)
- **Floppy drive sounds** (v1.67): the head, the motor, a disk going in and out –
  F11 → Sound → Floppy sounds, 0 to 100 % (off by default; recorded by asie)
- Up to 16 hard disks DH0–DH15: `.hdf` images from `amiga/hdf` (also with RDB,
  PFS3/SFS from the image, also over 4 GB; PFS3/SFS without a partition table since v2.07, Beta) and subfolders of `amiga/hdd`
  (read and write); DH0 boots (more than four by xinteksik)
- A CD-ROM drive CD0 (v1.42): `.iso`, `.cue`/`.bin` and `.chd` (Beta) images from `amiga/iso`,
  changed in the F11 menu at any time, also with music from audio tracks
  (v1.68; F11 → Sound → CD music); the Amiga sees it as a SCSI CD drive (unit 4
  of `bmhd.device`). The Amiga needs a CD file system for it, set up
  once – the folder `amiga/hdd/tools/cd-rom` has an installer to double-click,
  see [docs/CDROM.md](docs/CDROM.md)
- Data partition **exFAT** (drive PI4000, readable on a PC with Windows, macOS
  and Linux) – Pi4000 makes it by itself on the first start, across the whole card
- Sound over the headphone jack (default, Pi 3), HDMI or – on Pi 4/400 – a USB
  sound card (appears in the menu under Sound → Sound output once one is found; on the Pi 3 and
  Zero 2 W by nobody), AHI sound straight on HDMI, also with `uae.audio` in
  systems made for UAE such as Coffin R65 (by xinteksik, driver by Astair86),
  keyboard joystick (arrows + Ctrl, also with button 2 on Alt, and others)
- Settings menu **F11** (Pi 400: **Ctrl + Esc**) like BMCA: areas on the left
  (System, Memory, Display, Drives, Controller, Bluetooth, WLAN, Sound, Menu),
  settings on the right; floppy menu **F12** (Pi 400: **Ctrl + Tab**)
- Menus in **English** (default), **German**, **French**, **Italian** and **Spanish** (F11 → Menu → Language), or in
  a language of your own from a text file – by katrav2; [docs/LANGUAGES.md](docs/LANGUAGES.md)
- **A faster chipset core and faster sprites** with exactly the same picture – by nobody
- Chip RAM 512 KB / 1 MB / 2 MB, about 1 GB Fast RAM (128 MB Zorro III plus the
  Pi's RAM that Emu68 adds), AGA or ECS
- PAL at 50 Hz (default), NTSC at 60 Hz, in every resolution and with Picasso96 too – the HDMI rate follows the setting;
  with 720p and 1080p the video standard can be switched while running
- A picture on every monitor, also through HDMI-DVI adapters; HDMI output
  automatic (at most 720p) or fixed 720p, 1080p or the monitor's resolution
- Correct aspect ratio also on 4:3 and 5:4 monitors (from the monitor's EDID);
  scanlines, CRT mask, flicker fixer, brightness, gamma
- USB keyboard, wheel mouse and controllers on Pi 3, 4 and 400; on the Pi 500
  and Pi 5 since v1.96, confirmed on a Pi 5. The first ones on the Pi 4 and 400 by mcgurk
  ([supported controllers](docs/SETUP.md#usb-controllers-on-pi-4-and-pi-400));
  DragonRise SNES-style pads by katrav2
- Several configurations of the Amiga under your own names, changed in the menu
  (F11 → Configurations, new in v2.04)
- The Amiga's sound on a Bluetooth speaker (Beta; Pi 3, 4 and 400) – by galp49893-dot;
  [how to](docs/SETUP.md#a-bluetooth-speaker-beta-v206)
- Pair Bluetooth controllers (F11 → Bluetooth), also those with Bluetooth LE
  such as the Xbox Series ones (new in v1.85); paired ones connect by
  themselves on the next start (on the Pi 500 and Pi 5 one controller at a time, by hrwath;
  Xbox beside a 2.4 GHz WLAN by CooLajz)
- **WLAN** (F11 → WLAN): pick a network from the list, enter the password
  (WPA2), done. Then files can be uploaded from a PC, Mac, tablet or phone in the
  browser to `amiga/rom`, `adf`, `hdf`, `hdd`, `iso`, `config` and `scr` (`http://pi4000.local`,
  on Windows also `http://pi4000`, or the IP address from the menu). The Pi also
  appears as **PI4000** under "Network" in Windows Explorer and the Mac Finder:
  share `\\PI4000\amiga` (Mac: `smb://pi4000.local/amiga`), any user name,
  password `amiga`. The A4000's battery clock is set from the internet time.
  Works on the [Pi 500](#raspberry-pi-500) too (by hrwath)
- **LAN cable (Beta)** (v2.05, Pi 4 and Pi 400; idea by
  ralph303): plug it into the Pi's own socket, and everything above and the
  Amiga's network go over the cable instead of the WLAN
  ([docs/NETWORK.md](docs/NETWORK.md#the-lan-cable-beta-v205-pi-4-and-pi-400))
- **Update from the menu** (v1.94; F11 → System → Pi4000 update, needs WLAN or a LAN cable): looks for a newer
  version on GitHub, shows what is new or fixed, and installs it when you say so. Your files and settings stay
  ([how it works](docs/SETUP.md#updating)). Nothing is looked for or sent on its own
- **Network for the Amiga** (v1.43): a network card **`uaenet.device`** (SANA-II,
  same name as in WinUAE) that goes out through the Pi's WLAN – Pi4000 is the
  router (DHCP, Amiga 10.0.2.15, like WinUAE's slirp). Web, FTP, mail, IRC,
  `ping` from the Amiga. Since v1.47 the Amiga can also get its **own address
  in the home network** (F11 → WLAN → Amiga in network), so the PC, other
  Amigas and network games reach it. The folder `amiga/hdd/tools/wifi` has an installer to
  double-click: on OS 3.2 it sets up Roadshow, on OS 3.1/3.9 it installs the
  free TCP/IP stack AmiTCP_NG; see [docs/NETWORK.md](docs/NETWORK.md)
- **CPU speed from the Shell** (v1.52): `CPUSpeed A1200`, `CPUSpeed RESTORE` –
  the same speeds as F11 → System → CPU speed, for scripts and WHDLoad
  (`ExecuteStartup=CPUSpeed A1200`, `ExecuteCleanup=CPUSpeed RESTORE`): a game
  runs like on an A1200, Workbench stays at full speed. In
  `amiga/hdd/tools/cpuspeed`, copy it to `C:` once. Since v1.66 it sets the Chip
  RAM speed too: `CPUSpeed A1200 CHIP=REAL` (by mcgurk). Game launchers
  made for UAE, such as AGS, can set the CPU speed as well, with Compatibility
  on UAE (by xinteksik)
- **The internet without a TCP/IP stack**: with Compatibility on UAE, programs
  find a `bsdsocket.library` as in WinUAE and Amiberry and use the Pi's
  connection ([docs/NETWORK.md](docs/NETWORK.md#without-a-tcpip-stack-compatibility-on-uae))
- **WaitNet** (v1.54): waits in `S:User-Startup` until the Pi's WLAN is
  connected, so an SMB share mounted at the start no longer comes too early.
  In `amiga/hdd/tools/waitnet`, copy it to `C:` once
- **USB sticks** (v1.57, Pi 4/400/500): a FAT32 or exFAT stick appears on the
  Workbench as its own drive `USB0:` – mounted and ejected in F11 → Drives →
  USB stick, or by itself when plugged in (read-only). **Hard disk images, CDs
  and floppies on the stick** can be used like those on the card, also to start
  the Amiga from (Beta, v2.05)
  ([docs/USB-STICK.md](docs/USB-STICK.md)). Memory lost at Amiga resets on the
  Pi 3 mended by gheydon (v2.05)
- **USB ports for the Amiga** (Beta, Pi 3B): chosen ports, and the Pi 3B's network
  socket, belong to a USB stack on the Amiga – by gheydon ([docs/USB-AMIGA.md](docs/USB-AMIGA.md))
- **Atari joysticks on the GPIO pins** (v1.57, Pi 4/400, by
  mcgurk; Pi 500 and Pi 5: Beta): one or two Commodore/Atari joysticks through a
  BMC64-style adapter, switched on with `gpiojoy=1` or `gpiojoy=2` in
  `bm-amiga.ini`; other adapters, such as those for RetroPie, with `gpiojoypins=`
  (Beta); the second stick shares port 1 with the mouse ([docs/GPIO_ATARI.md](docs/GPIO_ATARI.md))
- **LEDs in your own case** (v1.54): power, drive, floppy and WLAN LEDs on the Pi's
  GPIO pins, set in `bm-amiga.ini` – the power LED dims with the audio filter,
  as on the real Amiga; the Pi 400's built-in light by mcgurk ([docs/LEDS.md](docs/LEDS.md))
- RTG (Picasso96) with the built-in graphics card **uaegfx** (like WinUAE):
  install Picasso96, choose "uaegfx", done – modes up to 1920x1080 in 8, 16 and
  32 bit, with a hardware mouse pointer (Pi 4/400); 8 bit on the Pi 500 by ozdemir-mehmet, with ideas by
  Foxxxxman. Picasso96 does not start next to
  CyberGraphX: remove that first. For systems that do not load the driver by themselves
  (AmigaVision) there is an installer in `amiga/hdd/tools/rtg-amigavision`. Which 32-bit
  modes the card offers can be chosen for programs that take the wrong one (Beta);
  tips for Doom, Duke Nukem 3D and Quake: [docs/RTG-GAMES.md](docs/RTG-GAMES.md)
- Floppy turbo and Pi clock (100–60 %) in the menu; make a new empty hard disk
  (`.hdf`) right from the menu
- Screenshot with **Print** into `amiga/scr`, your own start picture from
  `amiga/splash`
- While a menu is open the Amiga stands still; with **Shift + F11**
  (**Ctrl + Shift + Esc**) it can also be paused and resumed without a menu
- Amiga reset with **Ctrl + both Amiga keys** (Windows keys), **Ctrl + left Alt + F11**; on keyboards without a right Windows key (Pi 400) the right Ctrl key can be the right Amiga key (F11 → System)
  or in the menu under System; restart the Pi with **Ctrl + left Shift + F11** or
  **Ctrl + left Shift + Backspace**
- The A4000's clock (Prefs/Time) keeps running and is remembered in `amiga/dat/uhr.txt`
- F11 → **Power off**, **Fn + F10** (Pi 400) or **Ctrl + F10**: locks all
  input, lets the Amiga finish writing to its drives, saves floppies and clock,
  then a window tells you when the power may go off
- On the very first start a welcome window with the folders for your own files

## Quick start

1. Write the image (`Pi4000v….img.xz`) to an SD card with the Raspberry Pi
   Imager or balenaEtcher.
2. Card into the Pi, power on. **On the first start** Pi4000 sets up the data
   partition **PI4000** (exFAT) on the rest of the card and copies the starter
   files into it – depending on the card's size this takes a few seconds.
   Then the Amiga starts with the free AROS Kickstart and shows a welcome
   window: how large the data partition is now and which files go into which
   folder. It only appears on this very first start. **Continue** closes it,
   **Power off** shuts down.

   ![Welcome window](docs/images/welcome.png)
3. Switch the Pi off, card into the PC. Open the drive **PI4000** and put your
   own files there:
   - Kickstart ROMs into `amiga/rom` (e.g. `kick31.rom`)
   - floppies into `amiga/adf`, hard disk images into `amiga/hdf`

   With WLAN this also works without taking the card out: over the network
   share or the file page in the browser.
4. Card back into the Pi. Insert a floppy with **F12**, set up everything else
   with **F11**.

No Kickstart ROMs, no AmigaOS and no games are included.

## Folders on the SD card (drive "PI4000")

| Folder | Contents |
|---|---|
| `amiga/rom` | Kickstart ROMs, best named `kick13.rom`, `kick20.rom`, `kick30.rom`, `kick31.rom`; AROS as `aros.rom` |
| `amiga/adf` | Floppy images (`.adf`), subfolders welcome |
| `amiga/config` | `A4000.uae` – the Amiga's settings (your own WinUAE/Amiberry config can go in under this name) |
| `amiga/hdf` | Hard disk images (`.hdf`), also one folder deeper |
| `amiga/hdd` | Subfolders the Amiga sees as hard disks (read and write); `tools` holds the installers for the CD drive (`cd-rom`) and the network (`wifi`) |
| `amiga/fs` | File systems for hard disk images without a partition table that are not FFS: `pfs3aio`, `SmartFilesystem` – see [docs/SETUP.md](docs/SETUP.md#plain-hard-disk-images-with-pfs3-or-sfs-beta-v207) |
| `amiga/iso` | CD images for the CD drive CD0 (`.iso`, `.cue` with its `.bin`, `.bin`, `.chd`), also one folder deeper – see [docs/CDROM.md](docs/CDROM.md) |
| `amiga/splash` | Your own start picture: `start.png` or `start.jpg` replaces the built-in picture at the start (scaled to fit, without distortion). Full HD (1920 × 1080) works since v2.06; up to v2.05 use 1280 × 720. Older cards: `amiga/startbild` still works |
| `amiga/scr` | Screenshots: the **Print** key saves the HDMI picture here as `ShotNNN.png` (without menu and messages); also on the network share and the file page |
| `amiga/dat` | Pi4000's own files (`amiga/` holds only folders): |
| `amiga/dat/bm-amiga.ini` | Menu language, floppy turbo, Pi clock, mouse speed, sound (output, CD music, floppy sounds, stereo, filter), Bluetooth on/off, welcome window |
| `amiga/dat/uhr.txt` | The Amiga's clock at the last power-off – Pi4000 makes it by itself |
| `amiga/sys/log.txt` | The only file in `amiga/sys`, which is also on the network share. For troubleshooting: Pi4000 writes its log into it while **F11 → System → Log** is on. Switched off, the file stays but nothing more is written. If that was never switched, an empty file with this name switches the log on, as before v1.94 – handy without a picture |
| `amiga/dat/monitor.txt`, `bluetooth.txt` | Screen size, paired controllers and the paired speaker – Pi4000 makes them by itself |
| `amiga/dat/wlan.txt` | WLAN on/off, the last chosen network with its password and the password of the network share (`smb_password=`, default `amiga`), all in plain text – Pi4000 makes it by itself |
| `amiga/bt`, `amiga/wlan` | Firmware for the Pi's radio chip (Bluetooth and WLAN), with licence |

The SD card belongs to Pi4000 alone. The Amiga itself has no direct access to
it; it is only handed floppies, hard disks and CDs.

## Keys

| Key | Function |
|---|---|
| **F11** or **Ctrl + Esc** | Settings |
| **Shift + F11** or **Ctrl + Shift + Esc** | Pause / resume the Amiga |
| **F12** or **Ctrl + Tab** | Floppy menu (keys 1–4 = DF0–DF3) |
| **Esc** | One step back in the menu |
| **Ctrl + both Amiga keys** (Windows keys) | Amiga reset |
| **Ctrl + left Alt + F11** | Amiga reset |
| **Ctrl + left Shift + F11** or **Ctrl + left Shift + Backspace** | Restart the whole Pi |
| **Fn + F10** (Pi 400) or **Ctrl + F10** | Power off the Pi: input locked, the Amiga finishes writing, a window in the middle tells you when the power may go off |
| **Print** | Screenshot (PNG) into `amiga/scr` |

Keyboards without F11/F12 (e.g. the **Raspberry Pi 400**) use the shortcuts with **left Ctrl** + **Esc** or **Tab**.
Without a right Windows key (Pi 400): **F11 → System → Right Ctrl → Right Amiga** makes the right Ctrl
key the right Amiga key (for programs' Right-Amiga shortcuts; the left Ctrl stays Ctrl, as on the
A4000's own keyboard, which has only one). Then **Ctrl + left Windows + right Ctrl** is the Amiga
reset too. The Amiga reset is also in the F11 menu under **System**.
All keys are also listed in the F11 menu under **Help > Keys**.

![F11 > Help > Keys](docs/images/help-keys.png)

In the menus: **Up/Down** choose, **Left/Right** change, **Enter** (or Space)
open/do it, **Backspace** or **Esc** one step back (at the top Esc closes the
menu), **F11**/**F12** close at once. Held arrow keys repeat.

### Settings (F11)

![F11 menu](docs/images/menu-f11.png)

| Area | Contents |
|---|---|
| System | Kickstart, CPU (always 68040 JIT), CPU speed (full or like a real 68000 to 68060; also from the Shell with `CPUSpeed`), Chip RAM speed (real 7 MHz like an A4000, or fast like Amiberry/WinUAE), Pi clock, measured clock and temperature, chipset AGA/ECS, video standard PAL/NTSC, Quick start, Compatibility (off, or UAE for software that looks for it, such as Coffin), Amiga reset, Log (writes `amiga/sys/log.txt`, for reports), Pi4000 update |
| Memory | Chip RAM, Fast RAM (Max, or 8 MB Zorro II for old programs with 24-bit addresses), Zorro III RAM (128 MB), Emu68 RAM (the Pi's RAM, about 880 MB) – each free / total |
| Display | Scanlines, shape, CRT mask, look, size, scale, brightness, gamma, flicker fixer, softening (Soft H/V), HDMI output, Smooth scrolling (no picture shown twice; the Amiga follows the display, or HDMI lockstep), Monitor (the Pi's temperature and frames per second in the top right corner: green, yellow at the temperature limit, red while the Pi throttles or gets too little voltage) |
| Drives | Number of floppy drives, floppy turbo, hard disks DH0–DH15, the CD drive CD0 (the disc changes at once), the USB stick (mount / eject, automatic), make a new hard disk (an .hdf or a folder). Images on a USB stick are in the same lists, with `USB:` in front |
| Controller | Amiga port, fire, fire 2, jump, autofire, setups under your own names, keyboard joystick, mouse speed |
| CD32 pad | The CD32 pad on or off, which button of your controller is which, the button that opens this menu |
| CD32 pad | CD32 pad with seven buttons on or off; off: set up your own controller (which button is L1, R1, L2 ...) |
| Bluetooth | On or off (at once, kept without Save), search for controllers, pair, remove all pairings (a removed controller stays out until it is paired again) |
| WLAN / LAN | LAN cable (Pi 4/400), WLAN on/off, network (Enter: list of networks, then password), status, address of the file page, network share and its password |
| Sound | Sound output (HDMI, jack, USB sound card), volume, CD music (0–100 %), floppy drive sounds (0–100 %), stereo, pseudo stereo (0–100 %, with delay), audio filter, sound channels |
| Configurations | Keep the whole Amiga under a name of your own ("Workbench", "A500 games"), up to 16, and restart with another one ([how it works](docs/SETUP.md#configurations)) |
| Menu | Language English / Deutsch / Español / Français / Italiano, or your own file |

![F11 > WLAN](docs/images/menu-wlan.png)

Below them, the actions:

- **Save** – writes everything into `A4000.uae`. After changes to Kickstart,
  chipset, video standard or RAM the Pi restarts afterwards (the menu then
  shows "+ restart").
- **Defaults** – resets the settings to the shipped state
- **Restart** – restarts without saving
- **Close**

### Floppies (F12)

![F12 floppy menu](docs/images/menu-f12.png)

Left/Right chooses **DF0**, **DF1** or **RESET**, Up/Down the image, Enter
inserts it or opens a folder, Backspace goes one folder up. When saving (F11)
Pi4000 remembers what is in the drives.

## The configuration (A4000.uae)

The settings live in `amiga/config/A4000.uae`, in the same format as WinUAE and
Amiberry. You can put your own config there under this name. Pi4000 reads
these entries:

| Entry | Meaning |
|---|---|
| `kickstart_rom_file` | File in `amiga/rom` (`kick31`, `kick13` … or the full name; also WinUAE paths like `C:\…\kick40068.A1200`). Empty = Kickstart 3.1, `:AROS` = AROS |
| `chipset` | `aga` or `ecs` (`ocs`, `ecs_agnus`, `ecs_denise` run as ECS) |
| `ntsc` | `false` = PAL (50 Hz), `true` = NTSC (60 Hz) |
| `chipmem_size` | `1` = 512 KB, `2` = 1 MB, `4` = 2 MB |
| `bogomem_size` | Slow RAM is added to the Chip RAM |
| `z3mem_size`, `fastmem_size` | `128` and `0`: all the Fast RAM there is (default). `0` and `8`: only 8 MB of Zorro II Fast RAM |
| `floppy0`, `floppy1` | Floppy inserted at the start |
| `cdimage0` | The disc in the CD drive (a file in `amiga/iso`; WinUAE paths work: the name is looked up in `amiga/iso`) |
| `bm_*` | Display settings (written when saving) |

The CPU is always Emu68's 68040 JIT; `cpu_*` entries are ignored. All other
lines stay unchanged when saving. Older games that expect a slow 68000 are best
started through WHDLoad.

## Display

The HDMI output adapts to the monitor by itself. The first start takes what the
monitor itself reports as its default, just like the Pi without a card: every
monitor shows a picture, also through an HDMI-DVI adapter. After that Pi4000
picks 720p at 50 Hz (60 Hz with NTSC) if the monitor offers it, otherwise 576p
(480p). If it offers none, like many older PC monitors, its own default stays,
at most in 720p size. In the F11 menu under Display → HDMI output, 720p, 1080p
or the monitor's resolution can also be fixed (restart). PAL is always 50 Hz,
NTSC always 60 Hz. PAL has exactly 49.92 frames/s: about every 12 seconds one
frame is shown twice. **F11 → Display → Smooth scrolling** (since v1.75, off by
default) takes that away: the Amiga runs 0.16 % faster, in step with the display
(NTSC 0.3 %); the HDMI timing never changes. The video
standard can be switched at once in the F11 menu (System) with 720p and 1080p:
the HDMI picture changes to 50 or 60 Hz without a restart, the monitor
resyncs briefly, and the Amiga restarts in the new standard (reset). With
**Save** the choice stays after the next power-on as well. With 576p/480p,
"monitor resolution" and "automatic (monitor)" the change needs a restart.
Monitors that squeeze the 16:9 signal to 4:3 or 5:4 are recognised by their EDID
and the picture is drawn correspondingly wider. If a monitor stays dark, put
`pi4000_hdmi=auto`, `hdmi_group=0` into `config.txt`: then the monitor's
default applies.

## Hardware

- **Raspberry Pi 3A+, 3B, 3B+, Zero 2 W** – full support, sound also over the
  headphone jack and USB sound cards; the Zero 2 W also on a TV over composite
  ([notes](docs/ZERO2W-COMPOSITE-USB-AUDIO.md))
- **Raspberry Pi 4 / 400** – their own kernel (chosen automatically): SD card,
  USB keyboard and mouse, Bluetooth controllers, WLAN, HDMI sound, USB sound
  cards and USB sticks. [USB controller support](docs/SETUP.md#usb-controllers-on-pi-4-and-pi-400)
  includes the Microsoft Xbox 360 Wireless Gaming Receiver, wired Xbox 360
  input and standalone HID joysticks and gamepads with unnumbered reports.
- **Raspberry Pi 500** – supported since v1.44, with a kernel of its own
  (chosen automatically), with WLAN and Bluetooth, there for one
  controller at a time; see below
- **Raspberry Pi 5** – **beta (experimental)** since v1.92, **only the newer board
  ("Rev 1.1", chip BCM2712 D0)**, one report of a real one that runs; see
  [below](#raspberry-pi-5-beta)

### Raspberry Pi 500

Brought to Pi4000 by **hrwath** (from the English Amiga Board) and tested by him on a Pi 500 with 8 GB.
The aim is to match the Pi 4 and 400. Details and technical notes:
[docs/PI500.md](docs/PI500.md).

| | State on the Pi 500 |
|---|---|
| Start, SD card, settings, Kickstart ROMs, floppies, screenshots (Print) | Works |
| First start from a new card: the data partition is made | Works (tried with v1.38, v1.44 and v1.45) |
| HDMI picture, PAL at 50 Hz, smooth scrolling | Works, also switching PAL/NTSC in the menu (Pi4000 uses only one of the two HDMI sockets, HDMI0 – no picture or only the Pi's rainbow? Try the other socket) |
| HDMI sound | Works (48 kHz stereo); longest logged run so far: 32 minutes |
| Hard disks (`.hdf`), folder drives | Work: new disks made in the menu, Workbench 3.1 starts from a disk and from a folder |
| CD drive (`.iso`, `.cue`/`.bin`, `.chd`) | Works, also changing the disc while running; audio tracks are played since v1.68 (not tested on real hardware yet) |
| RTG (Picasso96) | Works in 8, 16 and 32 bit, up to 1920x1080 |
| Built-in keyboard, USB mouse, menus | Works |
| USB hubs, plugging in later, USB sound cards | Not tested yet |
| HDMI output (720p, 1080p …) in the menu | No effect: the Pi 500's firmware chooses the resolution |
| WLAN: file page and network share | Works on 2.4 and 5 GHz: 100 MB copies both ways at 2.6 to 3.4 MB/s, and 30 minutes without a break ([details](docs/PI500.md#stage-5-wlan)) |
| The Amiga's own network over WLAN | Not tested yet |
| Bluetooth controllers | Work, **one at a time**: pairing, buttons, button mapping, coming back by itself and the F11 menu by controller, tried with one PS4-type controller for up to 65 minutes with WLAN on ([details](docs/PI500.md#stage-5-bluetooth)). A second one is refused while one is connected, so no two players over Bluetooth yet ([known limitations](KNOWN_ISSUES.md)); that is on the [roadmap](ROADMAP.md) |
| CRT effects | Not yet |
| Headphone jack | The Pi 500 has none: sound goes to HDMI |

Tried so far: AROS, the A4000 Kickstarts 3.1, 3.2 and 3.2.2, Workbench 3.1, SysInfo, Pinball Dreams,
Pinball Fantasies and State of the Art; two monitors ([test results](docs/PI500-ISSUE-TESTS.md)).
What is still open:
[docs/PI500.md](docs/PI500.md#what-is-still-open).

### Raspberry Pi 5 (beta)

> **Beta, experimental, and only for the newer Raspberry Pi 5.** It runs on a first real board
> (v1.94, thanks to GK-ICP): picture, USB keyboard and mouse, SD card. Everything else is not confirmed yet.
> A `log.txt` from Pi 5 owners is very welcome.

- **Only boards with the newer chip, BCM2712 stepping D0.** That is **"Raspberry Pi 5 Model B Rev 1.1"**. In
  Raspberry Pi OS `cat /proc/device-tree/model` shows it. All boards with 1 or 16 GB have it, with 2, 4 and 8 GB it depends on
  when they were made.
- **The older boards ("Rev 1.0", chip C1) are not supported.** Pi4000 should say so on the screen there, and the green LED
  flashes in groups of seven.
- It runs the Pi 500's kernel, so what works and what is missing should be the same as in the table above: **one
  Bluetooth controller at a time** (since v1.93, not tested on a Pi 5 either), USB controllers since v1.96 (not confirmed yet), no CRT effects, no LEDs or joysticks on the GPIO pins.
- A fan in the board's own socket is switched on at 60 °C and off again below 50 °C, always at full speed.
- A Pi 5 needs the **full image** the first time, not an update.

## Status

What changed in each version: [docs/CHANGELOG.md](docs/CHANGELOG.md)

Pi4000 is in development. Known limitations are listed in
[KNOWN_ISSUES.md](KNOWN_ISSUES.md).

## One machine: an Amiga 4000

Pi4000 is an Amiga 4000 and stays one. Other machines, such as the CD32 or
consoles, are not planned, as there is nobody to support them here. You are very
welcome to make your own version for one: fork this repository and mind the
[licences](THIRD_PARTY_NOTICES.md).

Have a bigger idea for the A4000? Please open an issue first, so that we can talk
about it before you put your time into it. More: [CONTRIBUTING.md](CONTRIBUTING.md).

## Building it yourself

You need an AArch64 cross compiler (`aarch64-linux-gnu-gcc`), `cmake`,
`mtools`, `parted`, `dosfstools` and `device-tree-compiler`. Step by step,
also on Windows (WSL): [docs/BUILDING.md](docs/BUILDING.md); setting up the card:
[docs/SETUP.md](docs/SETUP.md).

```sh
PI=3 scripts/build-kernel.sh                         # kernel for Pi 3 / Zero 2 W
PI=4 scripts/build-kernel.sh                         # kernel for Pi 4 / 400
PI=500 scripts/build-kernel.sh                       # kernel for Pi 500 and Pi 5
scripts/build-initramfs.sh work/amiga/rom/kick31.rom # built-in default ROM
scripts/make-image.sh                                # SD image into work/out/
```

The default configuration is in `image/config/A4000.uae`; when building it is
also embedded into the kernel (`scripts/gen-default-cfg.py`), the version number
comes from `VERSION`. The menu pictures on this page come from
`tools/tests/osd/run_osd_preview.sh`, the boot picture from `tools/mklogo_boing.py`.

## Origins, thanks and licences

Pi4000 stands on the shoulders of these projects:

- **Emu68** – Michal Schulz and contributors (68k JIT, MPL-2.0)
- **AGA-Storm** (formerly AGA-PiStorm) – Astair86 and contributors
  (virtual AGA chipset, GPL-2.0-only)
- **PiStorm** – Claude Schwarz and contributors
- **UAE / WinUAE** – Bernd Schmidt, Toni Wilen and the UAE authors
- **TinyUSB** – Ha Thach and contributors (USB, MIT)
- **EMU68AGA Bare Metal** – Future Retro Fusion (bare-metal integration)
- **ODFileSystem** – Stefan Reinauer (CD file system in `amiga/hdd/tools/cd-rom`,
  BSD-2-Clause)
- **AmiTCP_NG** – Andy Taylor (MW0MWZ), based on AmiTCP/IP 3.0b2 by the AmiTCP/IP
  Group (TCP/IP stack in `amiga/hdd/tools/wifi`, unchanged, with source, GPL-2.0)
- **Greaseweazle** – Keir Fraser ([project](https://github.com/keirf/greaseweazle)) and **DrawBridge** –
  Rob Smith ([project](https://amiga.robsmithdev.co.uk)): the USB adapters for real floppy drives
- **Amiga 600 floppy drive sounds** – asie (the clicks of the floppy drives, CC0)

Please support the original projects directly:
[AGA-Storm](https://astair86.itch.io/aga-storm) ·
[Emu68](https://github.com/michalsc/Emu68) ·
[Emu68-tools](https://github.com/michalsc/Emu68-tools)

Special thanks to **gtv3000** for kernel and joypad tests during the
EMU68AGA development.

Special thanks to **hrwath** (from the [English Amiga Board](https://eab.abime.net/))
for bringing Pi4000 to the [Raspberry Pi 500](docs/PI500.md), for the fix that
lets the A4000's own Kickstart 3.1 start, and for the fixes to Kickstart names,
large hard disk files and short `.cue` files.

Special thanks to **nobody** from the [English Amiga Board](https://eab.abime.net/)
for the [faster chipset core](docs/CHIPSET-SPEED-NOTES.md), the
[faster sprites](docs/SPRITE-SPEED-NOTES.md) ([sprite copies](docs/SPRITE-COPY-SPEED-NOTES.md)) and the
[Pi Zero 2 W work](docs/ZERO2W-COMPOSITE-USB-AUDIO.md): composite TV output,
USB sound and PC gameport sticks.

Special thanks to **katrav2** for [real floppy disks](docs/REAL-FLOPPY.md) with a
DrawBridge and a Greaseweazle F1, on the Pi 3 and Zero 2 W too, and for the
[menu languages](docs/LANGUAGES.md), to **mcgurk** for the first USB controllers on
the Pi 4 and 400, the GPIO joysticks and more, to **CooLajz** and **xinteksik**, and to
**ozdemir-mehmet** for the 256-colour Picasso96 screens on the Pi 500.

All licences and notices of the original projects are kept: see
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md), [LICENSE-FRF.md](LICENSE-FRF.md),
`machine/COPYING`, `machine/MPL-2.0.txt` and the headers of the source files.
Even a hobby project has to meet these licence duties when passing it on.
