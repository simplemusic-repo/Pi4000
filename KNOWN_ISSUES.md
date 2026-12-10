# Bekannte Einschränkungen

- **Festplatten:** `.hdf`-Images aus `amiga/hdf` und Unterordner von
  `amiga/hdd` (z. B. `amiga/hdd/Workbench`, `amiga/hdd/Spiele`) werden über
  F11 → LAUFWERKE → DH0–DH3 gewählt und mit SPEICHERN übernommen (Neustart;
  noch wenig getestet). Die Zeile TREIBER zeigt, wie viele Laufwerke beim
  Start eingebunden wurden. Ordner sind les- und schreibbar (neu in v0.27,
  noch wenig getestet); Schutzbits, Kommentare und Datum speichert FAT/exFAT
  nicht; das Datum neuer Dateien kommt von der Uhr des Amiga. Dateien über 4 GB in einem
  Ordner kann AmigaOS nicht öffnen (als `.hdf` geht es).
- **Ton über die Klinke:** nur auf dem Pi 3.
- **WLAN (seit v1.28, neu):** Nur WPA2-Personal (Passwort) und offene Netze,
  kein reines WPA3 und kein WPA2-Enterprise. Der Pi 3B funkt nur im 2,4-GHz-Band.
  Versteckte Netze erscheinen nicht in der Liste. Das Passwort steht im Klartext
  in `amiga/sys/wlan.txt`. Über die Dateiseite lassen sich nur Dateien in
  `amiga/rom`, `adf`, `hdf`, `hdd` und `config` ablegen, ändern und löschen; ein
  eingebundenes HDF und eine eingelegte Diskette sind gesperrt. Ein abgebrochener
  Upload hinterlässt eine unvollständige Datei. Noch wenig getestet.
- **Netzwerkfreigabe (seit v1.28, neu):** SMB 2.1 mit Anmeldung (Benutzername
  beliebig, Passwort `amiga`, änderbar über `smb_passwort=` in
  `amiga/sys/wlan.txt`). Windows 11 verlangt die Anmeldung, „Gast“ geht dort
  nicht. Kein SMB 1, keine Verschlüsselung der Übertragung – nur im eigenen
  Heimnetz benutzen. Der Explorer aktualisiert die Ansicht nicht von selbst,
  wenn sich auf der Karte etwas ändert (F5 drücken). Unter „Netzwerk“ erscheint
  der Pi bei Windows nur, wenn dort die Netzwerkerkennung eingeschaltet ist
  (privates Netzwerk); sonst `\\PI4000\amiga` direkt in die Adresszeile tippen.
- **USB-Soundkarte (seit v1.22):** nur auf Pi 4/400, nur Geräte nach USB Audio
  Class 1 (die meisten USB-Sticks und kleinen Soundkarten) mit 16 Bit Stereo
  und 48 oder 44,1 kHz. Die Karte muss beim Start eingesteckt sein oder wird
  innerhalb von zwei Sekunden nach dem Einstecken erkannt. Der Ton läuft über
  dieselbe Mischung wie HDMI (Lautstärke, Filter, Effekte) und spielt seit
  v1.27 auch an Monitoren ohne HDMI-Ton (DVI, HDMI-DVI-Adapter).
- **Manche Monitore und 50 Hz:** Einige PC-Monitore nehmen ein 50-Hz-Signal
  an, zeigen es aber intern mit 60 Hz. Dann ruckeln scrollende Spiele, obwohl
  Pi4000 gleichmäßig 50 Bilder pro Sekunde liefert. So verhält sich zum Beispiel
  der Samsung U28E590 (4K), an anderen Monitoren und Fernsehern läuft dasselbe
  flüssig. Abhilfe: ein anderer Monitor oder Fernseher, oder NTSC-Spiele.
- **Pi-Register:** die Hardware des Pi ist für den Amiga weiter erreichbar
  (wie bei Emu68 üblich). Einen SD-Karten-Treiber hat der Amiga nicht mehr,
  ein Programm, das die Register gezielt anspricht, käme aber noch an die
  Karte.
- **Raspberry Pi 4 / Pi 400:** USB (Tastatur, Maus) läuft seit v1.04 zuverlässig über einen
  eigenen Treiber für den VL805 (xHCI über PCIe) – auf dem Pi 400 getestet:
  Hubs nur USB 2, Gamepads und USB-Sticks noch nicht, später eingesteckte
  Geräte hinter einem Hub werden erst nach einem Neustart erkannt.
- **Disketten:** was der Amiga schreibt, kommt in die `.adf`-Datei, sobald
  der Laufwerksmotor aus ist (einige Sekunden nach dem Speichern), beim
  Wechseln per F12 und vor einem Neustart. Wer den Strom direkt nach dem
  Speichern abzieht, verliert die letzten Änderungen.
- **CPU:** immer der 68040-JIT von Emu68 (also ein A4000); CPU-Typ und
  zyklusgenaue Emulation lassen sich nicht einstellen. Der Takt des Pi
  (F11 → System → Pi-Takt, 100–60 %) macht den Amiga langsamer und den Pi kühler. Ältere Spiele über
  WHDLoad starten.
- **Kickstart 1.3:** wenig getestet. Emu68 meldet sich dem Amiga immer über
  eine Zorro-III-Karte an.
- **SD-Karte:** die Datenpartition (exFAT) legt Pi4000 beim ersten Start an.
  Karten mit der alten FAT32-Datenpartition (bis v0.26) funktionieren weiter.
- **WHDLoad und RTG (Picasso96):** die Kompatibilität ist je nach Spiel,
  Demo und Programm unterschiedlich. RTG läuft über die eingebaute Karte
  uaegfx (Pi 3, Pi 4/400). Auf Pi 4/400 hat sie seit v1.21 einen
  Hardware-Mauszeiger (eigene Bildebene, höchstens 64×64 Pixel); auf dem Pi 3
  zeichnet Picasso96 den Zeiger selbst. Rechtecke füllen, kopieren und
  Text zeichnen erledigt der Treiber selbst mit schnellen CPU-Schleifen
  (seit v0.84); einen eigenen Grafikchip-Blitter nutzt er nicht.
- **Disketten-Turbo:** (F11 → Laufwerke, ab Werk an) beschleunigt nur, was
  per Disk-DMA gelesen oder geschrieben wird. Lädt ein Spiel damit nicht,
  den Turbo für dieses Spiel ausschalten.
- **HDMI-Ausgabe „Automatisch (Monitor)“:** bietet ein Monitor keinen
  50-Hz-Fernsehmodus an (viele ältere PC- und DVI-Monitore), läuft er mit
  seinem eigenen Standard, meist 60 Hz. PAL-Spiele können dann leicht
  ruckeln, und PAL/NTSC wechselt erst nach einem Neustart.
- **Stromsparen:** der Pi schläft, wenn der Amiga nichts zu tun hat (neu in
  v0.05). Falls Ton oder Bild deswegen stocken: `aga.nosleep` in
  `cmdline.txt` auf der Boot-Partition eintragen, dann läuft alles wieder
  ständig mit voller Leistung.
- **Uhr:** der Pi hat keine eigene Uhr. Die Zeit des Amiga läuft weiter, solange
  der Pi an ist, und wird jede Minute gemerkt; nach dem Einschalten geht sie
  vom letzten Stand aus weiter (die ausgeschaltete Zeit fehlt). Einmal unter
  Prefs/Time stellen, dann stimmt sie bis auf diese Lücke.
