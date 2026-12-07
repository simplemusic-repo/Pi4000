# USB und Lizenzen

Der Pi-3-Kernel von BM-Amiga verwendet für USB (Tastatur, Maus, Controller,
USB-Sticks) den **TinyUSB**-Host-Stack (MIT-Lizenz, Ha Thach und Mitwirkende)
zusammen mit einem eigenständig geschriebenen DWC2-Treiber. Gebaut wird mit
`FRF_USB_HOST=ON`, `FRF_USB_NATIVE_DWC2=ON`, `FRF_USB_TINYUSB=ON` und
`FRF_DISTRIBUTION_BUILD=ON`; die Build-Konfiguration lehnt andere USB-Varianten
ab.

**USPi wird nicht verwendet und nicht eingebunden.** Damit besteht der frühere
Lizenzkonflikt nicht mehr: Ältere, nur lokal genutzte EMU68AGA-Kernel hatten
USPi (GPL-3.0-or-later) statisch mit dem AGA-Storm-Chipsatz (GPL-2.0-only)
verbunden – diese Kombination durfte nicht weitergegeben werden.

Ebenfalls nicht eingebunden sind die USB-Module `aga_usb.c` und `aga_pad.c` aus
PiStormAGA.

Der Pi-4-Kernel enthält derzeit keinen USB-Treiber: Die USB-A-Buchsen des Pi 4
hängen an einem anderen Controller (VL805, xHCI über PCIe).

Die TinyUSB-Lizenz liegt unter `machine/Emu68/third_party/tinyusb/LICENSE`.
Alle übrigen Lizenzhinweise der Quelldateien gelten unverändert; siehe
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
