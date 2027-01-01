PI4000USB.DEVICE - THE PI'S USB PORTS FOR THE AMIGA (BETA)
=========================================================

For a Raspberry Pi 3 Model B. Devices in the USB ports you choose belong
to a USB stack on the Amiga, not to Pi4000. The Pi 3B's own network
socket can be handed over too.

You need a USB stack for the Amiga. Tested with Neptune 6.5. It is not
part of Pi4000.

CHOOSE THE PORTS
----------------
On the PC, in amiga/dat/bm-amiga.ini on the drive PI4000:
  usbamiga=1,2,3        three ports
  usbamiga=eth,1,2,3    and the network socket
  usbamiga=off          none (the default)
One port always stays with Pi4000, for a keyboard.

INSTALL
-------
Install Neptune first. Then, in a Shell, in this folder:
  copy pi4000usb.device DEVS:USBHardware/
(Make the folder "tools" a drive first: F11 -> Drives -> a free DH ->
[tools], then Save.)

START
-----
  USBAddClasses QUIET
  USBAddHardware DEVICE=pi4000usb.device UNIT=0

More, also about the network: docs/USB-AMIGA.md in the Pi4000 project.
