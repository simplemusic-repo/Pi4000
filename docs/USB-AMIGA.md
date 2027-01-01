# USB ports for the Amiga (Beta)

Chosen USB ports of the Pi can belong to the Amiga. Pi4000 leaves the devices in
them alone, and a USB stack on the Amiga drives them, with its own drivers. On
the Pi 3B the network socket hangs on USB too, so it can be handed over the same
way.

**Raspberry Pi 3 Model B only.** On other models the setting does nothing yet.

## What you need

- A Raspberry Pi 3 Model B with Pi4000
- A USB stack on the Amiga. Tested: **Neptune 6.5** on AmigaOS 3.2. The driver is
  written for Poseidon 4 as well, but that has not been tried.
- For the network socket: a TCP/IP stack (tested: **Roadshow 1.15**) and flype's
  `smsc95xx.usbclass` (tested: 0.18)

Neptune, Roadshow and `smsc95xx.usbclass` are not part of Pi4000.

## 1. Choose the ports

Switch the Pi off and put the card into a PC. In `amiga/dat/bm-amiga.ini` on the
drive **PI4000**, change or add one line:

| Line | The Amiga gets |
|---|---|
| `usbamiga=off` | Nothing (the default) |
| `usbamiga=3` | Port 3 |
| `usbamiga=1,2,3` | Ports 1, 2 and 3 |
| `usbamiga=eth` | Only the network socket |
| `usbamiga=eth,1,2,3` | The network socket and three ports |

- **One port always stays with Pi4000**, for a keyboard. Whoever asks for all four
  gets 2, 3 and 4. The network socket does not count.
- A typing error hands over nothing, so it cannot take your keyboard away.
- A USB hub in a port is Pi4000's; the devices behind it are the Amiga's. At most
  eight devices.

**Which port is which?** Switch on F11 → System → Log and plug something in.
`amiga/sys/log.txt` then has a line such as
`[USB-OWN] 0781:5591 addr=3 route=3 socket=2: held for the Amiga`. `Pi4000` at the
end instead means that the port is not the Amiga's.

## 2. Install the driver

Install Neptune on the Amiga first. The driver is in `amiga/hdd/tools/usb`:
F11 → Drives → a free DH → `[tools]`, Save. Then, in a Shell in its folder `usb`:

```
copy pi4000usb.device DEVS:USBHardware/
```

## 3. Start it

```
USBAddClasses QUIET
USBAddHardware DEVICE=pi4000usb.device UNIT=0
```

The stack then shows a hub with 12 ports: 1 to 4 are the Pi's, the others are for
the network socket and for what hangs behind a hub.

## 4. The network socket

1. Copy `smsc95xx.usbclass` to `DEVS:USBClasses/`.
2. Make the file `DEVS:NetInterfaces/smsc95xx`:

   ```
   DEVICE=smsc95xx.device
   UNIT=0
   CONFIGURE=DHCP
   IPREQUESTS=128
   WRITEREQUESTS=128
   ARPREQUESTS=8
   REQUIRESINITDELAY=NO
   COPYMODE=FAST
   ```

3. Start the USB stack as above, wait some seconds, then:

   ```
   AddNetInterface DEVS:NetInterfaces/smsc95xx TIMEOUT=30
   ```

If there is no address yet, run the last command again. Using this at the same
time as Pi4000's own network (`uaenet.device`) has not been tried.

## What was tested

Everything on one Raspberry Pi 3 Model B v1.2, with Neptune 6.5 and Roadshow 1.15:

- a SanDisk Ultra USB 3.0 stick: reading, writing, deleting
- an ESP32 board with an FTDI serial chip
- the network socket: about 6.5 MB/s to the Amiga, 4.5 MB/s from it; the cable
  pulled and put back
- Amiga resets in the middle of transfers
- four hours of network and stick at the same time, every file compared

## What does not work, and what to mind

- **Sound cards and webcams** do not work: there are no isochronous transfers.
- **Do not pull a stick while the Amiga writes to it**, as on any computer.
- Do not use Neptune's debug version (the package "serial"). It is many times
  slower, and deleting large files crashed with it.
- Other sticks, network adapters and Poseidon have not been tried.

## Building the driver

`tools/usbpass/build.sh` writes `image/hdd/tools/usb/pi4000usb.device`. It takes
`m68k-linux-gnu-gcc` with Python 3, or `m68k-amigaos-gcc`. The one that is checked in
was built with `m68k-amigaos-gcc`.
