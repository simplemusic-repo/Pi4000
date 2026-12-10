# Hinweise zu Fremdprojekten und Danksagungen

Pi4000 beansprucht nur die eigenen Beiträge für sich. Grundlage ist
*EMU68AGA Bare Metal* von **Future Retro Fusion (FRF)**, das wiederum auf den
folgenden Projekten aufbaut. Deren Urheberschaft, Lizenzen und Hinweise bleiben
unverändert erhalten.

## Emu68

Emu68 stammt von **Michal Schulz und Mitwirkenden**.

Upstream: https://github.com/michalsc/Emu68

Die Emu68-Quellen in diesem Projekt behalten ihre MPL-2.0-Hinweise und -Lizenz.

## AGA-Storm (früher AGA-PiStorm)

AGA-Storm von **Astair86 und Mitwirkenden** liefert den virtuellen
AGA-Chipsatz dieses Projekts.

Projektseite: https://astair86.itch.io/aga-storm

Die ursprünglichen Lizenz- und Copyright-Hinweise bleiben erhalten; die
Chipsatz-Quellen tragen ihre GPL-2.0-only-Kopfzeilen.

## PiStorm

PiStorm wurde von **Claude Schwarz (`captain-amygdala`)** geschaffen und von
vielen Mitwirkenden weiterentwickelt. Die PiStorm-Anteile gehören zur
Herkunftslinie dieses Projekts.

## UAE / WinUAE

Die AGA-Storm-Quellen enthalten Chipsatz-Code, der aus UAE/WinUAE abgeleitet
bzw. angepasst wurde. Der zugehörige Hinweis liegt unter
`machine/package/UAE-WinUAE-notice.txt`.

Weitere erhaltene Dateien: `machine/LICENSE`, `machine/COPYING`,
`machine/MPL-2.0.txt`, `machine/Emu68/LICENSE` sowie die Copyright- und
Lizenz-Kopfzeilen der Quelldateien.

## Mitwirkende laut AGA-Storm v1.121

Die Integration von AGA-Storm v1.121 (durch FRF) ist von **AGA-Storm** von
**Astair86** und Mitwirkenden abgeleitet; sie ist keine eigenständige
Neuimplementierung des AGA-Chipsatzes. Upstream v1.121 nennt ausdrücklich
folgende Mitwirkende und Quellen, die hier erhalten und ergänzt werden:

- **UAE / WinUAE:** Bernd Schmidt, Alessandro Bissacco, Toni Wilen und die
  übrigen UAE-Autoren für die Grundlagen von Blitter, Copper, Playfield,
  Sprites, Kollisionen und Custom-Registern. **Richard Drummond** für E-UAE.
- **Emu68:** Michal Schulz und die Mitwirkenden CrypticalCode0, MBeijer,
  mras0, rondoval, captain-amygdala, ronaegis, apolkosnik, mdpye und
  TomCat666. Die Emu68-Quelldateien tragen MPL-2.0-Hinweise.
- **PiStorm:** Claude Schwarz (captain-amygdala) sowie die PiStorm- und
  PiStorm600-Community und **LemaruX**.
- **WHDLoad:** Wepl, dessen kick31.asm die Grundlage der whdslave-Beispiele
  von Upstream war.
- **AGA-Storm-Tests:** katzazakis, FraBro und Angelclaww.
- **USB-Hilfe laut Upstream:** Lemaru für dwc2usb.device und die Arbeit an
  der USB-Pad-Unterstützung für den Pi 3. Die USB-Treiber von PiStormAGA
  werden in Pi4000 **nicht** mitkompiliert.
- **FRF-Tests:** Gennaro gtv3000 für Kernel- und Joypad-Tests.
- **TinyUSB:** Ha Thach und Mitwirkende; MIT-lizenzierte USB-Host-Quellen,
  verwendet im eigenständigen DWC2-Treiber.
- **lwIP** (v1.28): Swedish Institute of Computer Science, Adam Dunkels und
  Mitwirkende; BSD-lizenzierter TCP/IP-Stack für das WLAN, unverändert unter
  `machine/arm/ext/lwip` (Lizenz in `machine/arm/ext/lwip/COPYING`).
- **Netzwerkfreigabe** (v1.28): SMB2-Server (`machine/arm/bm_smb.c`), MD4/MD5/
  SHA-1/SHA-256/RC4/AES und der WPA2-Schlüsselaustausch (`machine/arm/bm_crypto.c`,
  `bm_wlan.c`) und WS-Discovery (`bm_netsvc.c`) sind
  eigene Pi4000-Neuschreibungen nach den offenen Microsoft-Spezifikationen
  [MS-SMB2], [MS-NLMP], [MS-SRVS], IEEE 802.11-2016, FIPS 197 und den RFCs 1320/1321/2898/3394/6234; kein fremder Code.
- **WLAN-Firmware** (v1.28): Cypress/Infineon und Synaptics, unveränderte
  Binärdateien aus RPi-Distro/firmware-nonfree, nur umbenannt; die Lizenz liegt
  im Image unter `amiga/wlan/LICENCE.txt` (im Repo `image/wlan/LICENCE.txt`).

Quellen:
- README und beigelegte Credits/Lizenzen von AGA-Storm v1.121
- https://github.com/michalsc/Emu68
- https://github.com/tonioni/WinUAE
- https://github.com/hathach/tinyusb
- https://github.com/lwip-tcpip/lwip
- https://github.com/RPi-Distro/firmware-nonfree

Der AGA-Storm-Chipsatz behält seine GPL-2.0-only-Kopfzeilen, Emu68 steht
weiterhin unter den MPL-2.0-Bedingungen der einzelnen Dateien, TinyUSB unter
MIT. Bei einer Weitergabe müssen Quelltext, Hinweise und Lizenzen wie
vorgeschrieben beiliegen. Future Retro Fusion und Pi4000 beanspruchen nur
ihre eigenen Änderungen.

## Unterstützung der Originalprojekte

Bitte unterstützt die Entwicklung der Originalprojekte direkt:
- AGA-Storm (früher AGA-PiStorm), Astair86:
  https://astair86.itch.io/aga-storm (freiwilliger Beitrag möglich)
- Emu68, Michal Schulz und Mitwirkende:
  https://github.com/michalsc/Emu68
- VideoCore.card:
  https://github.com/michalsc/VideoCore.card
- Offizielle Emu68-Werkzeuge:
  https://github.com/michalsc/Emu68-tools

Spenden an dieses Projekt sind von den Originalprojekten getrennt und dürfen
nicht als Unterstützung ihrer Autoren dargestellt werden.

## AROS Kickstart-ROM und AROS-System (`image/roms/aros-*.bin`, im Image `amiga/hdd/AROS`)

Freies, quelloffenes Kickstart-Ersatz-ROM und Betriebssystem des AROS-Projekts
(m68k-Amiga-Port, Nightly-Build vom 7.12.2026, `AROS-20261207-amiga-m68k-boot-iso`
von https://aros.sourceforge.io/nightly1.php). ROM (`aros-rom.bin`, `aros-ext.bin`)
und System stammen aus demselben Build. Ins Image kommt das System ohne den
Ordner `Developer` und ohne die Notfall-Diskette; die Treiber SAGA, Z3660, ZZ9000
und P96 liegen nach `Storage/Monitors` verschoben, `Devs/DOSDrivers/AUX` entfernt (AUX ist unter FAT und exFAT ein verbotener Name), dazu ein Monitor `uaegfx`
(Kopie von P96 mit `CARD=uaegfx.card`) und `Pi4000-LIESMICH.txt`.
Lizenz: AROS Public License (APL, auf der Mozilla Public License 1.1 basierend),
https://aros.sourceforge.io/license.html; Lizenztext und Danksagungen
(`LICENSE`, `ACKNOWLEDGEMENTS`) liegen im Laufwerk mit dabei.
Pi4000 startet ab Werk damit.

## stb_image (`machine/arm/ext/stb_image.h`)

PNG-/JPEG-Decoder von Sean Barrett, Version 2.34, für das eigene Startbild
(`amiga/startbild`). Lizenz: wahlweise Public Domain (Unlicense) oder MIT,
https://github.com/nothings/stb. Unverändert übernommen.

## exFAT-Großbuchstabentabelle (`machine/arm/bm_exfat_upcase.h`)

Die empfohlene Up-case-Tabelle aus der exFAT-Spezifikation von Microsoft
(Abschnitt 7.2.5.1), so wie Windows und mkfs.exfat sie schreiben. Pi4000
schreibt sie beim Anlegen der Datenpartition. Die Tabelle ist reine
Zuordnung von Unicode-Zeichen zu ihren Großbuchstaben (Prüfsumme
0xE619D30D).
