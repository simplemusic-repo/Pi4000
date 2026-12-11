# Pi4000

Achtung: Nach dem erstmaligen Einrichten bitte aus dem Verzeichnis "/amiga/sys" auf der SD-Karte die Datei "log.txt" löschen, diese sollte nur 
zu Testzwecken enthalten sein. Wenn diese nicht gelöscht wird, kann es den Amiga verlangsamen. Beim nächsten Release werde ich diesen Fehler korrigieren.

> **Ruckeln Spiele beim Scrollen?** Ab Werk übernimmt Pi4000 die Auflösung, die
> dein Monitor am liebsten hat – oft mit 60 Hz. Für butterweiches Scrollen
> wie am echten Amiga (PAL, 50 Hz): **F11 → Bild → HDMI-Ausgabe** auf **720p**
> oder **1080p** stellen, **Speichern** – der Pi startet neu und läuft danach
> mit 50 Hz.

> **Beim ersten Einlegen in den Pi wird die SD-Karte vorbereitet.** Das Image
> enthält nur die kleine Startpartition. Beim ersten Start legt Pi4000 auf dem
> Rest der Karte die Datenpartition **PI4000** (exFAT) an, so groß wie die Karte
> es erlaubt, und kopiert die Startdateien hinein. Das dauert einige Sekunden.
> Danach erscheint ein Willkommensfenster, das zeigt, wohin Kickstart-ROMs,
> HDFs, Festplatten-Ordner und ADFs gehören. Die Release-Downloads bleiben so
> nur wenige MB groß.

![Pi4000 Startbildschirm](docs/bilder/startbild.png)

<p align="center"><img src="docs/bilder/sysinfo.png" alt="SysInfo auf Pi4000: 68040 mit FPU, AGA (Alice/Lisa), PAL"></p>

**Ein eigenständiger Amiga auf dem Raspberry Pi – ohne Linux, ohne echten Amiga, ohne PiStorm.**

Pi4000 startet direkt („bare metal“) auf dem Raspberry Pi und ist im Kern
ein **Amiga 4000**: Ein 68040-JIT (Emu68) führt den Amiga-Code aus, ein
virtueller AGA-Chipsatz (aus AGA-Storm) erzeugt Bild und Ton. Der Pi liefert HDMI für Bild und Ton, USB für Tastatur,
Maus und Controller und die SD-Karte als Speicher. Bedienung und Ordner
orientieren sich an [BMCA](https://github.com/simplemusic-repo/bmca).

Pi4000 ist eine Weiterentwicklung von *EMU68AGA Bare Metal* (Future Retro
Fusion). Der eigentliche Emulator stammt von **Emu68** und **AGA-Storm** –
siehe [Herkunft, Dank und Lizenzen](#herkunft-dank-und-lizenzen).

## Was er kann

- Läuft auf **Raspberry Pi 3A+, 3B, 3B+, Zero 2 W, 4 und 400** (das Image
  wählt den passenden Kernel selbst)
- Einstellungen in `amiga/config/A4000.uae` im Format von WinUAE/Amiberry
- Kickstart aus `amiga/rom` (`kick13.rom`, `kick20.rom`, `kick31.rom` …),
  Erkennung auch am Inhalt
- Bis zu 4 Diskettenlaufwerke, Disketten aus `amiga/adf` mit Unterordnern, einlegen über **F12**
  bzw. **Strg + Tab**;
  was der Amiga auf eine Diskette schreibt (Spielstände …), landet in der `.adf`-Datei
- Bis zu 4 Festplatten DH0–DH3: `.hdf`-Images aus `amiga/hdf` (auch mit RDB,
  PFS3/SFS aus dem Image, auch über 4 GB) und Unterordner von `amiga/hdd`
  (lesen und schreiben); DH0 bootet
- Datenpartition **exFAT** (Laufwerk PI4000, am PC unter Windows, macOS und
  Linux lesbar) – legt Pi4000 beim ersten Start selbst an, über die ganze Karte
- Ton über Klinke (Standard, Pi 3), HDMI oder – auf Pi 4/400 – eine USB-Soundkarte
  (erscheint im Menü unter Ton → Ton-Ausgang, sobald eine erkannt ist),
  Tastatur-Joystick (Pfeile + linke Strg u. a.)
- Einstellungsmenü **F11** (Pi 400: **Strg + Esc**) wie bei BMCA: Bereiche links
  (System, Speicher, Bild, Laufwerke, Controller, Bluetooth, WLAN, Ton, Menü),
  Einstellungen rechts; Diskettenmenü **F12** (Pi 400: **Strg + Tab**)
- Chip-RAM 512 KB / 1 MB / 2 MB, rund 1 GB Fast-RAM (128 MB Zorro III plus das RAM
  vom Pi, das Emu68 dazugibt), AGA oder ECS
- PAL mit 50 Hz (Standard), NTSC mit 60 Hz – die HDMI-Frequenz folgt der
  Einstellung; bei 720p und 1080p lässt sich die Norm im laufenden Betrieb
  umschalten
- Bild auf jedem Monitor, auch über HDMI-DVI-Adapter; HDMI-Ausgabe
  automatisch (höchstens 720p) oder fest 720p, 1080p oder Monitor-Auflösung
- richtiges Seitenverhältnis auch auf 4:3- und 5:4-Monitoren (über die EDID
  des Monitors); Scanlines, CRT-Maske, Flimmerfilter, Helligkeit, Gamma
- USB-Tastatur und -Maus (Pi 3, Pi 4/400), USB-Controller (Pi 3)
- Bluetooth-Controller koppeln (F11 → Bluetooth), gekoppelte verbinden sich
  beim nächsten Start von selbst
- **WLAN** (F11 → WLAN): Netzwerk aus der Liste wählen, Passwort eingeben (WPA2),
  fertig. Dann lassen sich Dateien vom PC, Mac, Tablet oder Handy im Browser
  nach `amiga/rom`, `adf`, `hdf`, `hdd` und `config` hochladen (`http://pi4000.local`,
  unter Windows auch `http://pi4000`, oder die IP aus dem Menü). Außerdem
  erscheint der Pi als **PI4000** unter „Netzwerk“ im Windows-Explorer und im
  Mac-Finder: Freigabe `\\PI4000\amiga` (Mac: `smb://pi4000.local/amiga`),
  Benutzername beliebig, Passwort `amiga`. Die Batterie-Uhr des A4000 stellt
  sich dabei nach der Internetzeit
- RTG (Picasso96) mit eingebauter Grafikkarte **uaegfx** (wie WinUAE): Picasso96
  installieren, „uaegfx“ wählen, fertig – Modi bis 1920x1080 in 8, 16 und 32 Bit,
  mit Hardware-Mauszeiger (Pi 4/400)
- Disketten-Turbo und Pi-Takt (100–60 %) im Menü, neue leere Festplatte
  (`.hdf`) direkt aus dem Menü anlegen
- Bildschirmfoto mit **Druck** nach `amiga/scr`, eigenes Startbild aus
  `amiga/startbild`
- solange ein Menü offen ist, steht der Amiga still; mit **Shift + F11**
  (**Strg + Shift + Esc**) lässt er sich auch ohne Menü anhalten und weiterlaufen lassen
- Amiga-Reset mit **Strg + beide Amiga-Tasten** (Windows-Tasten), **Strg + linke Alt + F11**
  oder im Menü unter System; Pi neu starten mit **Strg + linke Shift + F11** bzw.
  **Strg + linke Shift + Rücktaste**
- Uhr des A4000 (Prefs/Time): läuft weiter und wird in `amiga/sys/uhr.txt` gemerkt
- F11 → **AUSSCHALTEN**, **Fn + F10** (Pi 400) oder **Strg + F10**: sperrt
  alle Eingaben, lässt den Amiga seine Laufwerke zu Ende schreiben, sichert
  Disketten und Uhr und meldet dann in einem Fenster, wann der Strom aus darf
- beim allerersten Start ein Willkommensfenster mit den Ordnern für eigene
  Dateien

## Schnellstart

1. Das Image (`Pi4000v….img`) mit dem Raspberry Pi Imager oder
   balenaEtcher auf eine SD-Karte schreiben.
2. Karte in den Pi, Strom an. **Beim ersten Start** richtet Pi4000 auf dem
   Rest der Karte die Datenpartition **PI4000** (exFAT) ein und kopiert die
   Startdateien hinein – je nach Kartengröße dauert das einige Sekunden.
   Danach startet der Amiga mit dem freien AROS-Kickstart und zeigt ein
   Willkommensfenster: wie gross die Datenpartition jetzt ist und welche
   Dateien in welchen Ordner gehoeren. Es erscheint nur bei diesem allerersten
   Start. **Weiter** schliesst es, **Ausschalten** faehrt herunter.

   ![Willkommensfenster](docs/bilder/willkommen.png)
3. Pi ausschalten, Karte in den PC. Das Laufwerk **PI4000** öffnen und
   eigene Dateien ablegen:
   - Kickstart-ROMs nach `amiga/rom` (z. B. `kick31.rom`)
   - Disketten nach `amiga/adf`, Festplatten-Images nach `amiga/hdf`
4. Karte wieder in den Pi. Mit **F12** eine Diskette einlegen, mit **F11**
   alles andere einstellen.

Es werden keine Kickstart-ROMs, kein AmigaOS und keine Spiele mitgeliefert.

## Ordner auf der SD-Karte (Laufwerk „PI4000“)

| Ordner | Inhalt |
|---|---|
| `amiga/rom` | Kickstart-ROMs, am besten benannt als `kick13.rom`, `kick20.rom`, `kick30.rom`, `kick31.rom`; AROS als `aros.rom` |
| `amiga/adf` | Disketten-Images (`.adf`), gern in Unterordnern |
| `amiga/config` | `A4000.uae` – die Einstellungen des Amiga (eine eigene WinUAE-/Amiberry-Config kann unter diesem Namen hinein) |
| `amiga/hdf` | Festplatten-Images (`.hdf`), auch einen Ordner tiefer |
| `amiga/hdd` | Unterordner, die der Amiga als Festplatte sieht (lesen und schreiben) |
| `amiga/startbild` | Eigenes Startbild: `start.png` oder `start.jpg` ersetzt beim Start das eingebaute Bild (passend skaliert, ohne Verzerren) |
| `amiga/scr` | Bildschirmfotos: die Taste **Druck** speichert das HDMI-Bild als `ShotNNN.png` hierher (ohne Menü und Meldungen) |
| `amiga/sys` | Pi4000s eigene Dateien (in `amiga/` liegen nur Ordner): |
| `amiga/sys/bm-amiga.ini` | Menüsprache, Disketten-Turbo, Pi-Takt, Maus-Tempo, Ton (Ausgang, Stereo, Filter), Bluetooth an/aus, Willkommensfenster |
| `amiga/sys/uhr.txt` | Die Uhr des Amiga zum letzten Ausschalten – legt Pi4000 selbst an |
| `amiga/sys/log.txt` | Zur Fehlersuche: solange es diese Datei gibt, schreibt Pi4000 alle 5 s ein Protokoll hinein |
| `amiga/sys/monitor.txt`, `bluetooth.txt` | Bildschirmgröße und gekoppelte Controller – legt Pi4000 selbst an |
| `amiga/sys/wlan.txt` | WLAN an/aus, das zuletzt gewählte Netz mit Passwort und das Passwort der Netzwerkfreigabe (`smb_passwort=`, Standard `amiga`), alles im Klartext – legt Pi4000 selbst an |
| `amiga/bt`, `amiga/wlan` | Firmware für den Funkchip des Pi (Bluetooth und WLAN), mit Lizenz |

Die SD-Karte gehört allein Pi4000. Der Amiga selbst hat keinen direkten
Zugriff darauf, er bekommt nur Disketten (und später Festplatten) gereicht.

## Tasten

| Taste | Funktion |
|---|---|
| **F11** oder **Strg + Esc** | Einstellungen |
| **Shift + F11** oder **Strg + Shift + Esc** | Amiga anhalten / weiter |
| **F12** oder **Strg + Tab** | Diskettenmenü (Tasten 1–4 = DF0–DF3) |
| **Esc** | im Menü einen Schritt zurück |
| **Strg + beide Amiga-Tasten** (Windows-Tasten) | Amiga-Reset |
| **Strg + linke Alt + F11** | Amiga-Reset |
| **Strg + linke Shift + F11** oder **Strg + linke Shift + Rücktaste** | Pi komplett neu starten |
| **Fn + F10** (Pi 400) oder **Strg + F10** | Pi ausschalten: Eingaben gesperrt, der Amiga schreibt noch zu Ende, ein Fenster in der Mitte meldet, wann der Strom aus darf |
| **Druck** | Bildschirmfoto (PNG) nach `amiga/scr` |

Tastaturen ohne F11/F12 (z. B. **Raspberry Pi 400**) nehmen die Kürzel mit der **linken Strg** + **Esc** bzw. **Tab**.
Ohne rechte Windows-Taste (Pi 400) gibt es den Amiga-Reset im F11-Menü unter **System**.
Alle Tasten stehen auch im F11-Menü unter **Hilfe > Tasten**.

![F11 > Hilfe > Tasten](docs/bilder/hilfe-tasten.png)

In den Menüs: **Hoch/Runter** wählen, **Links/Rechts** ändern,
**Enter** (oder Leertaste) öffnen/ausführen, **Rücktaste** oder **Esc** einen Schritt
zurück (ganz oben schließt Esc das Menü), **F11**/**F12** schließen sofort.
Gehaltene Pfeiltasten wiederholen sich.

### Einstellungen (F11)

![F11-Menü](docs/bilder/menue-f11.png)

| Bereich | Inhalt |
|---|---|
| System | Kickstart, CPU (immer 68040-JIT), Pi-Takt, gemessener Takt und Temperatur, Chipsatz AGA/ECS, Videonorm PAL/NTSC, Amiga-Reset |
| Speicher | Chip-RAM, Fast-RAM (Zorro-III-Karte, 128 MB), Emu68-RAM (das RAM vom Pi, rund 880 MB) – jeweils frei / gesamt |
| Bild | Scanlines, Form, CRT-Maske, Look, Größe, Skalierung, Helligkeit, Gamma, Flimmerfilter, Weichzeichnen (Soft H/V), HDMI-Ausgabe |
| Laufwerke | Anzahl Diskettenlaufwerke, Disketten-Turbo, Festplatten DH0–DH3, neue Festplatte anlegen |
| Controller | Amiga-Port, Tastenbelegung (Feuer, Feuer 2, Springen), Dauerfeuer, Tastatur-Joystick, Maus-Tempo |
| Bluetooth | Controller suchen, koppeln, gekoppelte anzeigen |
| WLAN | An/Aus, Netzwerk (Enter: Liste der Netze, dann Passwort), Status, Adresse der Dateiseite, Netzwerkfreigabe und ihr Passwort |
| Ton | Ton-Ausgang (HDMI, Klinke, USB-Soundkarte), Lautstärke, Stereo, Audiofilter, Tonkanäle |
| Menü | Sprache Deutsch / English |

Darunter die Aktionen:

- **Speichern** – schreibt alles in die `A4000.uae`. Bei Änderungen an
  Kickstart, Chipsatz, Videonorm oder RAM startet der Pi danach neu (im Menü
  steht dann „+ NEUSTART“).
- **Standard** – setzt die Einstellungen auf den Auslieferungszustand zurück
- **Neustart** – startet ohne zu speichern neu
- **Schließen**

### Disketten (F12)

![F12-Diskettenmenü](docs/bilder/menue-f12.png)

Links/Rechts wählt **DF0**, **DF1** oder **RESET**, Hoch/Runter das Image,
Enter legt ein bzw. öffnet einen Ordner, die Rücktaste geht einen Ordner
zurück. Beim Speichern (F11) merkt sich Pi4000, was in den Laufwerken liegt.

## Die Konfiguration (A4000.uae)

Die Einstellungen liegen in `amiga/config/A4000.uae`, im selben Format wie bei
WinUAE und Amiberry. Eine eigene Config kann man unter diesem Namen dort
ablegen. Pi4000 wertet diese Einträge aus:

| Eintrag | Bedeutung |
|---|---|
| `kickstart_rom_file` | Datei in `amiga/rom` (`kick31`, `kick13` … oder voller Name; auch WinUAE-Pfade wie `C:\…\kick40068.A1200`). Leer = Kickstart 3.1, `:AROS` = AROS |
| `chipset` | `aga` oder `ecs` (`ocs`, `ecs_agnus`, `ecs_denise` laufen als ECS) |
| `ntsc` | `false` = PAL (50 Hz), `true` = NTSC (60 Hz) |
| `chipmem_size` | `1` = 512 KB, `2` = 1 MB, `4` = 2 MB |
| `bogomem_size` | Slow-RAM wird dem Chip-RAM zugeschlagen |
| `z3mem_size` | Zorro-III-Fast-RAM in MB (0, 16, 32, 64, 128); `fastmem_size` wird hierauf abgebildet |
| `floppy0`, `floppy1` | Diskette, die beim Start eingelegt wird |
| `bm_*` | Display-Einstellungen (werden beim Speichern geschrieben) |

Die CPU ist immer der 68040-JIT von Emu68, `cpu_*`-Einträge werden ignoriert.
Alle übrigen Zeilen bleiben beim Speichern unverändert erhalten. Ältere Spiele,
die einen langsamen 68000 erwarten, startet man über WHDLoad.

## Bild

Die HDMI-Ausgabe richtet sich automatisch nach dem Monitor. Der erste Start
nimmt, was der Monitor selbst als Standard meldet, so wie der Pi ohne Karte:
jeder Monitor zeigt ein Bild, auch über einen HDMI-DVI-Adapter. Danach wählt
Pi4000 720p mit 50 Hz (bei NTSC 60 Hz), wenn der Monitor es selbst anbietet,
sonst 576p (480p). Bietet er keins an, wie viele ältere PC-Monitore, bleibt
sein eigener Standard, höchstens in 720p-Größe. Im F11-Menü unter Bild →
HDMI-Ausgabe lassen sich auch 720p, 1080p oder die Auflösung des Monitors fest
wählen (Neustart). PAL ist immer 50 Hz, NTSC immer
60 Hz (PAL hat genau 49,92 Bilder/s: etwa alle 12 Sekunden wird ein Bild
doppelt gezeigt, dafür ändert sich das HDMI-Timing nie). Die Videonorm lässt sich im F11-Menü (System)
sofort umschalten (bei 720p und 1080p): das HDMI-Bild wechselt ohne Neustart auf 50 bzw. 60 Hz,
der Monitor synchronisiert sich kurz neu, und der Amiga startet in der neuen
Norm neu (Reset). Mit **Speichern** bleibt die Wahl auch nach dem nächsten
Einschalten. Bei 576p/480p, „Monitor-Auflösung“ und „Automatisch (Monitor)“
braucht der Wechsel einen Neustart. Monitore, die das 16:9-Signal auf 4:3 oder 5:4 stauchen,
werden über ihre EDID erkannt und das Bild entsprechend breiter gezeichnet.
Bleibt ein Monitor dunkel, lässt sich in der `config.txt` `pi4000_hdmi=auto`,
`hdmi_group=0` eintragen: dann gilt der Standard des Monitors.

## Hardware

- **Raspberry Pi 3A+, 3B, 3B+, Zero 2 W** – volle Unterstützung, Ton auch über
  die Klinke
- **Raspberry Pi 4 / 400** – eigener Kernel (wird automatisch gewählt): SD-Karte,
  USB-Tastatur und -Maus, Bluetooth-Controller, HDMI-Ton und USB-Soundkarte;
  USB-Gamepads und USB-Sticks sind dort noch nicht getestet

## Stand

Was sich in jeder Version geändert hat: [docs/AENDERUNGEN.md](docs/AENDERUNGEN.md)

Pi4000 ist in Entwicklung. Bekannte Einschränkungen stehen in
[KNOWN_ISSUES.md](KNOWN_ISSUES.md).

## Selbst bauen

Benötigt werden ein AArch64-Cross-Compiler (`aarch64-linux-gnu-gcc`),
`cmake`, `mtools`, `parted` und `dosfstools`.

```sh
PI=3 scripts/build-kernel.sh                         # Kernel für Pi 3 / Zero 2 W
PI=4 scripts/build-kernel.sh                         # Kernel für Pi 4 / 400
scripts/build-initramfs.sh work/amiga/rom/kick31.rom # eingebautes Standard-ROM
scripts/make-image.sh                                # SD-Image nach work/out/
```

Die Standard-Konfiguration steht in `image/config/A4000.uae`; sie wird beim
Bauen zusätzlich in den Kernel eingebettet (`scripts/gen-default-cfg.py`), die
Versionsnummer kommt aus `VERSION`.
Die Bilder dieser Seite erzeugt `tools/render-doc-bilder.py`.

## Herkunft, Dank und Lizenzen

Pi4000 steht auf den Schultern dieser Projekte:

- **Emu68** – Michal Schulz und Mitwirkende (68k-JIT, MPL-2.0)
- **AGA-Storm** (früher AGA-PiStorm) – Astair86 und Mitwirkende
  (virtueller AGA-Chipsatz, GPL-2.0-only)
- **PiStorm** – Claude Schwarz und Mitwirkende
- **UAE / WinUAE** – Bernd Schmidt, Toni Wilen und die UAE-Autoren
- **TinyUSB** – Ha Thach und Mitwirkende (USB, MIT)
- **EMU68AGA Bare Metal** – Future Retro Fusion (Bare-Metal-Integration)

Bitte unterstützt die Originalprojekte direkt:
[AGA-Storm](https://astair86.itch.io/aga-storm) ·
[Emu68](https://github.com/michalsc/Emu68) ·
[Emu68-tools](https://github.com/michalsc/Emu68-tools)

Besonderer Dank an **Gennaro gtv3000** für Kernel- und Joypad-Tests während
der EMU68AGA-Entwicklung.

Alle Lizenzen und Hinweise der Originalprojekte bleiben erhalten: siehe
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md), [LICENSE-FRF.md](LICENSE-FRF.md),
`machine/COPYING`, `machine/MPL-2.0.txt` und die Kopfzeilen der Quelldateien.
Auch ein Hobbyprojekt muss diese Lizenzpflichten bei der Weitergabe erfüllen.
