# Geplant

Was noch kommen soll, grob nach Wichtigkeit. Erledigtes steht in den
Versionshinweisen und verschwindet von hier.

## Raspberry Pi 4: USB (Tastatur, Maus, Controller)

Wartet auf einen Pi 4 zum Testen (im Moment schwer lieferbar). Beim Pi 4
hängen die USB-Buchsen nicht am SoC, sondern am Chip VL805, der über PCIe
angebunden ist. Nötig sind drei Teile, alle neu:

1. **PCIe:** den Root Complex des BCM2711 einschalten und den VL805 als
   Gerät dahinter einrichten (Busnummern, BARs, Speicherfenster). Emu68
   bildet das PCIe-Fenster schon ab (`map_pcie_mmio_window` in
   `start_rpi64.c`), mehr noch nicht.
2. **VL805-Firmware:** nach dem PCIe-Reset die Firmware des Chips über die
   Mailbox des Pi neu laden lassen (`NOTIFY_XHCI_RESET`, Tag 0x00030058).
3. **xHCI-Treiber:** TinyUSB hat keinen xHCI-Host-Treiber. Entweder einen
   kleinen eigenen Treiber für HID (Tastatur, Maus, Controller) und Hubs,
   oder einen xHCI-HCD für TinyUSB, damit die vorhandenen Geräteklassen
   (HID, Massenspeicher) weiter gelten.

Der Rest von Pi4000 (Bild, Ton über HDMI, SD-Karte, RTG mit dem
VideoCore-VI-Kernel) ist für den Pi 4 schon da.

## Später

- **USB-Speicher (SSD, Stick) als Laufwerk für den Amiga** – zuerst als
  zusätzliches Laufwerk neben der SD-Karte (TinyUSB-MSC), Starten vom USB
  danach. Auf dem Pi 3 bringt es eher Robustheit als Tempo (USB 2.0).
- **RTG:** Hardware-Mauszeiger und Blitter für die Karte uaegfx.
