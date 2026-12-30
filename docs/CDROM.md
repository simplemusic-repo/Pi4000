# The CD-ROM drive (CD0)

Since v1.42 Pi4000's Amiga has a CD-ROM drive, as an A4000 with a CD drive on
its SCSI bus would. The disc is an image file on the SD card; you change it
in the F11 menu at any time, as on a real drive.

## Discs

Put the images into **`amiga/iso`** on the card (drive PI4000, network share
or file page), also one folder deeper:

| File | What it is |
|---|---|
| `.iso` | 2048-byte sectors (the usual CD image) |
| `.cue` + `.bin` | a cue sheet with its `.bin` file(s): data and audio tracks, one or several files (Redump style). Keep them in one folder |
| `.bin` alone | 2352-byte raw sectors (MODE1 or MODE2/XA) or 2048-byte sectors |

**F11 → Drives → CD0**, Enter: a list of the images, Enter puts one in,
"Empty" takes the disc out. A `.bin` that has its own `.cue` next to it is only
listed as the `.cue`. The choice is kept in the `.uae` (`cdimage0=`, as in
WinUAE), so the disc is still in after a restart.

## Music from the CD (v1.68)

Audio tracks of a `.cue`/`.bin` image are played: by CD players on the
Workbench and by games that start their music with the usual SCSI commands.
The music is mixed into the Amiga's sound, on HDMI, USB sound and the
headphone jack. **F11 → Sound → CD music** sets how loud it is, 0 to 100 % in
steps of 10 (100 % is the default). A plain `.iso` has no audio tracks; tracks
as `.mp3`, `.ogg` or `.wav` files in the cue sheet are not supported.

As in a real drive there is one head: reading data ends the music.

## On the Amiga

The drive is **unit 4 of `bmhd.device`** (the hard disks of F11 → Drives are units 0–3 and 6–17). The Amiga
needs a CD file system and a mount entry `CD0` for it, as for any CD drive.
Pi4000 does not write onto your Amiga disks by itself, so this is done once
by you – with a double-click.

### The easiest way: CD0 automatic (v1.48)

**F11 → Drives → CD0 automatic → On**, then Save (restarts). From then on
Pi4000's own driver mounts `CD0` at every start, with the CD file system
ODFileSystem built into it – nothing is installed or written on the Amiga's
disks, and it works with any Workbench and any boot floppy, also the Install
floppy of a fresh AmigaOS installation. The drive is never booted from.

It is off by default, so an Amiga with its own `CD0` (installed with the
installer below, or another CD file system) keeps it. With it on, Pi4000's
`CD0` comes first, and an own `CD0` in `DEVS:DOSDrivers` cannot be mounted
any more (that name is taken) – switch one of the two off.

### The easy way: the installer

A new card has the folder **`amiga/hdd/tools/cd-rom`** with everything needed
(it is in this repository under [`image/hdd/tools`](../image/hdd/tools) too –
copy the folder `tools` into `amiga/hdd` on older cards; v1.42 had it as
`amiga/hdd/cd-rom`):

1. F11 → Drives → a free DH (e.g. DH1) → `[tools]`, then Save (restarts).
2. On the Workbench open the drive `tools`, in it `cd-rom`, and double-click
   **CD-ROM-Install**.
3. Insert a disc: F11 → Drives → CD0. The CD shows up on the Workbench
   under its own name.

The installer copies the CD file system **ODFileSystem** (by Stefan Reinauer,
BSD licence; the 68020 build on a 68020 or better; with one fix by Pi4000 –
without it, CD windows stay empty under Workbench 3.1) to `L:`, the entry `CD0`
with its icon to `DEVS:DOSDrivers` (an existing `CD0` is kept as
`S:CD0.vor-Pi4000`) and mounts it. If an old `CD0` was mounted already –
OS 3.9 has one for `scsi.device` unit 2 – it asks for a restart. Afterwards
the DH drive can go back to "Off". Works with Workbench 3.0, 3.1, 3.2, 3.5
and 3.9.

### Installing AmigaOS from CD (from the Install floppy)

The simplest way is **CD0 automatic** (above): switch it on, boot the
Install floppy, and `CD0:` is there.

Without it: on a fresh system there is nothing to install CD0 into yet, and
CD-ROM-Install would write onto the Install floppy. So for the installation
mount CD0 just for this session, straight from the `tools` folder – nothing
is written anywhere:

1. F11 → Drives → a free DH (e.g. DH1) → `[tools]`, then Save (restarts).
2. Boot the Install floppy (e.g. AmigaOS 3.2's `Install3.2`) and open a Shell.
3. Type:
   ```
   Assign L: tools:cd-rom/L ADD
   Mount tools:cd-rom/DOSDrivers/CD0
   ```
   The `Assign` lets `L:ODFileSystem` be found in the `tools` folder (the
   68000 build, which runs on every CPU).
4. Insert the CD image: F11 → Drives → CD0. It shows up as `CD0:` / under its
   name – install as usual.

After the installation, start the new system and run CD-ROM-Install once
(above), so that CD0 is there at every start.

This is the same step as on a real Amiga: there, too, the CD0 entry of the
Install floppy has to be told which controller and unit the CD drive is on.
With the 3.2 Install floppy that works here as well, without the `tools`
folder: copy its `CD0` entry and icon to `RAM:`, set the icon's tool types to
`DEVICE=bmhd.device` and `UNIT=4`, and double-click it there.

### By hand

In a Shell, in that folder (`cd tools:cd-rom`):

```
copy L/ODFileSystem020 L:ODFileSystem      ; on a 68000: L/ODFileSystem
copy DOSDrivers/CD0 DEVS:DOSDrivers/
copy DOSDrivers/CD0.info DEVS:DOSDrivers/
mount DEVS:DOSDrivers/CD0
```

Move an existing `DEVS:DOSDrivers/CD0` (and `CD0.info`, whose tool types may
name another device) out of the way first, then restart instead of mounting.
The entry, as ODFileSystem's own sample with Pi4000's device:

```
FileSystem     = L:ODFileSystem
Device         = bmhd.device
Unit           = 4
Flags          = 0
Surfaces       = 1
BlocksPerTrack = 1
BlockSize      = 2048
Reserved       = 0
LowCyl         = 0
HighCyl        = 0
Buffers        = 20
BufMemType     = 0
StackSize      = 16384
Priority       = 5
GlobVec        = -1
DosType        = 0x43443031
ForceLoad      = 1
Activate       = 1
```

OS 3.9's own `L:CDFileSystem` works as well: in its `CD0` entry change only
`Device = bmhd.device` and `Unit = 4` (and the `DEVICE`/`UNIT` tool types of
`CD0.info`, if it has them). AmiCDFS and other CD file systems take the same
two lines.

## What the drive does

- SCSI commands (`HD_SCSICMD`): INQUIRY (a removable CD-ROM drive "PI4000
  CD-ROM"), TEST UNIT READY, REQUEST SENSE, READ CAPACITY, READ (6), (10),
  (12), READ CD (user data, audio sectors), READ TOC (tracks, MSF, sessions),
  READ SUB-CHANNEL (with the playing position), PLAY AUDIO (10), (12), MSF,
  TRACK INDEX and relative, PAUSE / RESUME, STOP PLAY, MODE SENSE / SELECT
  (with the volume page 0E), START STOP, PREVENT ALLOW. A disc
  change is reported once as UNIT ATTENTION, as a real drive does; an empty
  drive answers NOT READY / MEDIUM NOT PRESENT.
- Trackdisk commands: `CMD_READ`, `TD_READ64`, `NSCMD_TD_READ64` at any byte
  offset, `TD_CHANGENUM`, `TD_CHANGESTATE`, `TD_PROTSTATUS` (always
  write-protected), `TD_GETGEOMETRY` (2048-byte sectors, CD-ROM, removable),
  `TD_ADDCHANGEINT` / `TD_REMCHANGEINT` (the file system hears of a disc
  change at once).
- Not there: writing, CD32/CDTV (`cd.device`). CD32 games need a CD32
  emulation on the Amiga side, such as the one of IDEfix97, set to
  `bmhd.device` unit 4 (not tried yet). For their controls see
  [CD32 pad](SETUP.md#usb-controllers-on-pi-4-and-pi-400).

While a disc is in, its files cannot be deleted or overwritten over the
network (as with mounted hard disks and inserted floppies).
