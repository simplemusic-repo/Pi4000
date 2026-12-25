# Third-party notices and acknowledgements

Pi4000 claims only its own contributions. It is based on *EMU68AGA Bare Metal*
by **Future Retro Fusion (FRF)**, which in turn builds on the following
projects. Their authorship, licences and notices are kept unchanged.

## Emu68

Emu68 is by **Michal Schulz and contributors**.

Upstream: https://github.com/michalsc/Emu68

The Emu68 sources in this project keep their MPL-2.0 notices and licence.

## AGA-Storm (formerly AGA-PiStorm)

AGA-Storm by **Astair86 and contributors** provides this project's virtual AGA
chipset.

Project page: https://astair86.itch.io/aga-storm

The original licence and copyright notices are kept; the chipset sources carry
their GPL-2.0-only headers.

## PiStorm

PiStorm was created by **Claude Schwarz (`captain-amygdala`)** and developed
further by many contributors. The PiStorm parts belong to this project's line
of descent.

## UAE / WinUAE

The AGA-Storm sources contain chipset code derived from or adapted from
UAE/WinUAE. The corresponding notice is in
`machine/package/UAE-WinUAE-notice.txt`.

Further files kept: `machine/LICENSE`, `machine/COPYING`,
`machine/MPL-2.0.txt`, `machine/Emu68/LICENSE` and the copyright and licence
headers of the source files.

## Contributors according to AGA-Storm v1.121

The integration of AGA-Storm v1.121 (by FRF) is derived from **AGA-Storm** by
**Astair86** and contributors; it is not an independent reimplementation of the
AGA chipset. Upstream v1.121 explicitly names the following contributors and
sources, which are kept and added to here:

- **UAE / WinUAE:** Bernd Schmidt, Alessandro Bissacco, Toni Wilen and the
  other UAE authors for the foundations of blitter, copper, playfield, sprites,
  collisions and custom registers. **Richard Drummond** for E-UAE.
- **Emu68:** Michal Schulz and the contributors CrypticalCode0, MBeijer,
  mras0, rondoval, captain-amygdala, ronaegis, apolkosnik, mdpye and
  TomCat666. The Emu68 source files carry MPL-2.0 notices.
- **PiStorm:** Claude Schwarz (captain-amygdala) and the PiStorm and
  PiStorm600 community and **LemaruX**.
- **WHDLoad:** Wepl, whose kick31.asm was the basis of upstream's whdslave
  examples.
- **AGA-Storm tests:** katzazakis, FraBro and Angelclaww.
- **USB help according to upstream:** Lemaru for dwc2usb.device and the work
  on USB pad support for the Pi 3. PiStormAGA's USB drivers are **not**
  compiled into Pi4000.
- **FRF tests:** Gennaro gtv3000 for kernel and joypad tests.
- **TinyUSB:** Ha Thach and contributors; MIT-licensed USB host sources, used
  in the standalone DWC2 driver.
- **lwIP** (v1.28): Swedish Institute of Computer Science, Adam Dunkels and
  contributors; BSD-licensed TCP/IP stack for WLAN, unchanged under
  `machine/arm/ext/lwip` (licence in `machine/arm/ext/lwip/COPYING`).
- **Network share** (v1.28): the SMB2 server (`machine/arm/bm_smb.c`),
  MD4/MD5/SHA-1/SHA-256/RC4/AES and the WPA2 key exchange
  (`machine/arm/bm_crypto.c`, `bm_wlan.c`) and WS-Discovery (`bm_netsvc.c`) are
  Pi4000's own new code written from the open Microsoft specifications
  [MS-SMB2], [MS-NLMP], [MS-SRVS], IEEE 802.11-2016, FIPS 197 and RFCs
  1320/1321/2898/3394/6234; no third-party code.
- **WLAN firmware** (v1.28): Cypress/Infineon and Synaptics, unchanged binary
  files from RPi-Distro/firmware-nonfree, only renamed; the licence is in the
  image under `amiga/wlan/LICENCE.txt` (in the repo `image/wlan/LICENCE.txt`).

Sources:
- README and the enclosed credits/licences of AGA-Storm v1.121
- https://github.com/michalsc/Emu68
- https://github.com/tonioni/WinUAE
- https://github.com/hathach/tinyusb
- https://github.com/lwip-tcpip/lwip
- https://github.com/RPi-Distro/firmware-nonfree

The AGA-Storm chipset keeps its GPL-2.0-only headers, Emu68 stays under the
MPL-2.0 terms of the individual files, TinyUSB under MIT. When passing it on,
source code, notices and licences must be included as required. Future Retro
Fusion and Pi4000 claim only their own changes.

## Supporting the original projects

Please support the development of the original projects directly:
- AGA-Storm (formerly AGA-PiStorm), Astair86:
  https://astair86.itch.io/aga-storm (voluntary contribution possible)
- Emu68, Michal Schulz and contributors:
  https://github.com/michalsc/Emu68
- VideoCore.card:
  https://github.com/michalsc/VideoCore.card
- Official Emu68 tools:
  https://github.com/michalsc/Emu68-tools

Donations to this project are separate from the original projects and must not
be presented as support for their authors.

## AROS Kickstart ROM and AROS system (`image/roms/aros-*.bin`, in the image `amiga/hdd/AROS`)

Free, open-source Kickstart replacement ROM and operating system of the AROS
project (m68k Amiga port, nightly build of 7 Dec 2026,
`AROS-20261207-amiga-m68k-boot-iso` from https://aros.sourceforge.io/nightly1.php).
ROM (`aros-rom.bin`, `aros-ext.bin`) and system come from the same build. The
system goes into the image without the `Developer` folder and without the
rescue floppy; the drivers SAGA, Z3660, ZZ9000 and P96 are moved to
`Storage/Monitors`, `Devs/DOSDrivers/AUX` is removed (AUX is a forbidden name
under FAT and exFAT), plus a monitor `uaegfx` (a copy of P96 with
`CARD=uaegfx.card`) and `Pi4000-LIESMICH.txt`.
Licence: AROS Public License (APL, based on the Mozilla Public License 1.1),
https://aros.sourceforge.io/license.html; the licence text and acknowledgements
(`LICENSE`, `ACKNOWLEDGEMENTS`) are included on the drive.
Pi4000 starts with it out of the box.

## Raspberry Pi 500 support (`machine/arm/pi500*`, `machine/pi500`, `docs/PI500.md`)

Contributed by Paweł Lenart (https://github.com/pawellenart/Pi4000). MIT licence,
except `pi500_hdmi.h`, `pi500_hvs.h` and `pi500_sound.h`: GPL-2.0-only, as their
headers say (`SPDX-License-Identifier`). The device tree
`bcm2712-rpi-500.dtb` and the overlay `bcm2712d0.dtbo` in the image come from
Raspberry Pi's firmware repository, like the other `.dtb` files there.

## stb_image (`machine/arm/ext/stb_image.h`)

PNG/JPEG decoder by Sean Barrett, version 2.34, for your own start picture
(`amiga/splash`). Licence: public domain (Unlicense) or MIT, your choice,
https://github.com/nothings/stb. Taken over unchanged.

## exFAT up-case table (`machine/arm/bm_exfat_upcase.h`)

The recommended up-case table from Microsoft's exFAT specification
(section 7.2.5.1), as Windows and mkfs.exfat write it. Pi4000 writes it when
making the data partition. The table is a pure mapping of Unicode characters to
their capital letters (checksum 0xE619D30D).

## ODFileSystem (`image/hdd/tools/cd-rom/L`, in the image `amiga/hdd/tools/cd-rom`)

Since v1.48 the `ODFileSystem020` binary is also built into Pi4000's Amiga driver
`bmhd.device` (`tools/bmhd/odfs.S`, in every kernel), for "CD0 automatic".

CD file system for AmigaOS by Stefan Reinauer, version 1.0.0-rc1, the
binaries `ODFileSystem` and `ODFileSystem020` from `ODFileSystem.lha`
(https://github.com/reinauer/ODFileSystem, also on Aminet `disk/cdrom`),
with its read-me. One change (`tools/cdrom/make_folder.py`): its ExAll()
`eac_MatchFunc` hook got the ExAllData in a2 and the type in a1, the other way
round from dos.library's autodoc, so Workbench 3.1 showed CD drawers empty;
two instructions of its hook wrapper are swapped. Everything else unchanged. Licence (BSD-2-Clause), also on the
drive as `L/ODFileSystem-LICENSE.txt`:

```
Copyright (c) 2026 Stefan Reinauer
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## AmiTCP_NG (`image/hdd/tools/wifi/AmiTCP_NG`, in the image `amiga/hdd/tools/wifi/AmiTCP_NG`)

TCP/IP stack for AmigaOS (bsdsocket.library and commands), version 4.1.8,
by Andy Taylor (MW0MWZ), based on AmiTCP/IP 3.0b2 (the AmiTCP/IP Group) and
4.4BSD-Lite networking code. https://github.com/MW0MWZ/AmiTCP_NG

Licence: GNU General Public License version 2 – the full text is next to the
program as `AmiTCP_NG/COPYING`, the copyright notices as
`AmiTCP_NG/COPYRIGHTS`. The release archive `AmiTCP_NG-v4.1.8.lha` is shipped
unpacked and **unchanged**; its complete source (the repository at tag
`v4.1.8`) is shipped with it as `AmiTCP_NG/Source/AmiTCP_NG-4.1.8-src.tar.gz`.
It is a separate program: Pi4000 only copies it onto the card, and the Amiga
installs it when the user double-clicks `WiFi-Install`. Pi4000's own files
in that folder (`WiFi-Install`, `NetInterfaces/uaenet`, `Startup/`, the
read-mes and icons) are part of Pi4000.

## Amiga 600 floppy drive sounds (`machine/arm/bm_floppysnd_tab.h`)

Recorded by **asie** from an Amiga 600 in 2014, released under **CC0 1.0** (public
domain): <https://opengameart.org/content/amiga-600-floppy-drive-sounds>. Single
clicks were cut from the recordings by `tools/floppysnd/make.py`. CC0 asks for no
credit; it is given with thanks.
