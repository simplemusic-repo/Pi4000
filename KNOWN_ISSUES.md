# Known limitations

- **Hard disks:** `.hdf` images from `amiga/hdf` and subfolders of
  `amiga/hdd` (e.g. `amiga/hdd/Workbench`, `amiga/hdd/Games`) are chosen in
  F11 → Drives → DH0–DH3 and taken over with Save (restart; not much tested
  yet). The row Driver shows how many drives were mounted at the start.
  Folders can be read and written (new in v0.27, not much tested yet);
  FAT/exFAT does not store protection bits, comments and dates; the date of new
  files comes from the Amiga's clock. AmigaOS cannot open files over 4 GB in a
  folder (as an `.hdf` it works).
- **Hard disk files of 1 GiB or more, formatted up to v1.48:** Kickstart 3.1 uses
  only part of them (a 2000 MB disk: 1023 MB). They stay as they are. For the
  full size make a new disk (F11 → Drives) and copy the files over.
- **Sound over the headphone jack:** only on the Pi 3.
- **WLAN (since v1.28, new):** only WPA2-Personal (password) and open networks,
  no pure WPA3 and no WPA2-Enterprise. The Pi 3B uses the 2.4 GHz band only.
  Hidden networks do not appear in the list. The password is stored in plain
  text in `amiga/dat/wlan.txt`. If several devices send the same network name
  (router and repeater), Pi4000 joins the strongest one. Through the file page
  only files in `amiga/rom`, `adf`, `hdf`, `hdd` and `config` can be added,
  changed and deleted; a mounted HDF and an inserted floppy are locked. An
  interrupted upload leaves an incomplete file. Not much tested yet.
- **WLAN on the Raspberry Pi 500 (beta):** it works, but needs more tests in a
  better network. Speed varies a lot, and big copies broke off on 5 GHz in the
  only network tried, which may itself be the cause. Check big files after
  copying. The Amiga's network is not tested there yet
  ([details](docs/PI500.md#stage-5-wlan)).
- **Network share (since v1.28, new):** SMB 2.1 with sign-in (any user name,
  password `amiga`, changeable with `smb_password=` in `amiga/dat/wlan.txt`).
  Windows 11 demands the sign-in, "guest" does not work there. No SMB 1, no
  encryption of the transfer – only use it in your own home network. Explorer
  does not refresh the view by itself when something changes on the card
  (press F5). On Windows the Pi only appears under "Network" when network
  discovery is switched on there (private network); otherwise type
  `\\PI4000\amiga` straight into the address bar.
- **Network for the Amiga (since v1.43, new):** `uaenet.device` goes out only
  through the Pi's WLAN (no cable network), no IPv6. Behind the Pi (the
  default) the Amiga cannot be reached from outside; with "own address" (v1.47,
  new) it can, but it then cannot reach the Pi's own file page and share, and a
  few routers may refuse a second address behind one WLAN device. Tested on the
  bench, not yet on many stacks and programs.
- **USB sound card (since v1.22):** only on Pi 4/400, only USB Audio Class 1
  devices (most USB sticks and small sound cards) with 16 bit stereo and 48 or
  44.1 kHz. The card must be plugged in at the start or is found within two
  seconds after plugging it in. The sound goes through the same mix as HDMI
  (volume, filter, effects) and since v1.27 also plays on monitors without HDMI
  sound (DVI, HDMI-DVI adapters).
- **Some monitors and 50 Hz:** some PC monitors accept a 50 Hz signal but show
  it internally at 60 Hz. Then scrolling games stutter although Pi4000 delivers
  an even 50 frames per second. The Samsung U28E590 (4K), for example, behaves
  like that; on other monitors and TVs the same runs smoothly. Remedy: another
  monitor or TV, or NTSC games.
- **Pi registers:** the Pi's hardware can still be reached by the Amiga (as
  usual with Emu68). The Amiga no longer has an SD card driver, but a program
  that addresses the registers directly could still get to the card.
- **Raspberry Pi 4 / Pi 400:** USB (keyboard, mouse) has worked reliably since
  v1.04 through Pi4000's own driver for the VL805 (xHCI over PCIe) – tested on
  the Pi 400: hubs only USB 2, gamepads and USB sticks not yet, devices plugged
  in later behind a hub are only found after a restart.
- **Floppies:** what the Amiga writes goes into the `.adf` file once the drive
  motor is off (a few seconds after saving), when changing disks with F12 and
  before a restart. Pulling the power right after saving loses the last
  changes.
- **Long file names:** the name of an `.adf` file can have at most 63
  characters, including `.adf`; many TOSEC names are longer. With 64 to 95
  characters the file is in the F12 list but does not load, with 96 or more it
  is missing from the list. Remedy: shorten the name. Brackets and spaces are
  fine. Folders in `amiga/adf` have the same limit of 63 characters. It is
  similar for `.hdf` and CD images, where the name of the subfolder counts too.
- **CPU:** always Emu68's 68040 JIT (so an A4000), far faster than a real one.
  F11 → System → CPU speed (since v1.37) brings it down to roughly the speed of
  a 68060 to a 68000; this counts instructions, it is not cycle exact. CPU type and cycle-exact
  emulation cannot be set. The Pi's clock (F11 → System → Pi clock, 100–60 %)
  makes the Amiga slower and the Pi cooler. Start older games through WHDLoad.
- **Kickstart 1.3:** little tested. Emu68 always announces itself to the Amiga
  through a Zorro III card.
- **SD card:** Pi4000 makes the data partition (exFAT) on the first start.
  Cards with the old FAT32 data partition (up to v0.26) keep working.
- **WHDLoad and RTG (Picasso96):** compatibility differs from game to game,
  demo and program. RTG runs through the built-in card uaegfx (Pi 3, Pi 4/400).
  On Pi 4/400 it has had a hardware mouse pointer since v1.21 (its own picture
  layer, at most 64×64 pixels); on the Pi 3 Picasso96 draws the pointer itself.
  Filling and copying rectangles and drawing text is done by the driver itself
  with fast CPU loops (since v0.84); it uses no graphics chip blitter.
- **Floppy turbo:** (F11 → Drives, on out of the box) only speeds up what is
  read or written by disk DMA. If a game does not load with it, switch the turbo
  off for that game.
- **HDMI output "automatic (monitor)":** if a monitor offers no 50 Hz TV mode
  (many older PC and DVI monitors), it runs with its own default, usually
  60 Hz. PAL games may then stutter slightly, and PAL/NTSC only changes after a
  restart.
- **Power saving:** the Pi sleeps when the Amiga has nothing to do (new in
  v0.05). If sound or picture stall because of it: add `aga.nosleep` to
  `cmdline.txt` on the boot partition, then everything runs at full power all
  the time again.
- **Clock:** the Pi has no clock of its own. The Amiga's time keeps running
  while the Pi is on and is remembered every minute; after switching on it
  continues from the last state (the time switched off is missing). With WLAN
  Pi4000 sets it from the internet. Without WLAN set it once in Prefs/Time,
  then it is right except for that gap.
- **Menu language:** English out of the box; German can be chosen in F11 →
  Menu → Language. Cards set up with an older version keep the language saved
  in `amiga/dat/bm-amiga.ini`. Pi4000's own log and the internal messages stay
  mixed English/German.
