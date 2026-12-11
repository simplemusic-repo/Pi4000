# USB and licences

For USB (keyboard, mouse, controllers, USB sticks) Pi4000's Pi 3 kernel uses
the **TinyUSB** host stack (MIT licence, Ha Thach and contributors) together
with an independently written DWC2 driver. It is built with
`FRF_USB_HOST=ON`, `FRF_USB_NATIVE_DWC2=ON`, `FRF_USB_TINYUSB=ON` and
`FRF_DISTRIBUTION_BUILD=ON`; the build configuration refuses other USB
variants.

**USPi is neither used nor linked.** So the earlier licence conflict no longer
exists: older EMU68AGA kernels, only used locally, had USPi (GPL-3.0-or-later)
statically linked with the AGA-Storm chipset (GPL-2.0-only) – that combination
could not be passed on.

PiStormAGA's USB modules `aga_usb.c` and `aga_pad.c` are not linked either.

The Pi 4 kernel uses Pi4000's own xHCI driver for the VL805 (the controller of
the Pi 4's USB-A ports, attached over PCIe); it contains no third-party USB code.

The TinyUSB licence is in `machine/Emu68/third_party/tinyusb/LICENSE`.
All other licence notices of the source files apply unchanged; see
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
