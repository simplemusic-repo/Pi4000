# Bekannte Einschränkungen

- **Festplatten:** `.hdf`-Images aus `amiga/hdf` werden über F12 → DH0/DH1
  eingebunden (neu in v0.06, noch wenig getestet). Festplatten-Ordner
  (`amiga/hdd`) kommen noch.
- **Ton:** bisher nur über HDMI; die Klinke folgt.
- **Pi-Register:** die Hardware des Pi ist für den Amiga weiter erreichbar
  (wie bei Emu68 üblich). Einen SD-Karten-Treiber hat der Amiga nicht mehr,
  ein Programm, das die Register gezielt anspricht, käme aber noch an die
  Karte.
- **Raspberry Pi 4:** startet, aber ohne USB (Tastatur/Maus) und ohne Zugriff
  auf die SD-Karte – Einstellungen und Disketten stehen dort noch nicht zur
  Verfügung.
- **AROS:** noch nicht als freies Standard-ROM eingebaut. Bis dahin wird ein
  eigenes Kickstart-ROM in `amiga/rom` benötigt.
- **Disketten:** Images werden schreibgeschützt eingelegt; Schreibzugriffe
  landen nicht in der `.adf`-Datei.
- **CPU:** immer der 68040-JIT von Emu68 (also ein A4000); CPU-Typ, Takt und
  zyklusgenaue Emulation lassen sich nicht einstellen. Ältere Spiele über
  WHDLoad starten.
- **Kickstart 1.3:** wenig getestet. Emu68 meldet sich dem Amiga immer über
  eine Zorro-III-Karte an.
- **Tastatur:** einzelne Tastendrücke kommen im Menü noch nicht an (wird
  untersucht).
- **SD-Karte:** die Datenpartition wird noch nicht auf die volle
  Kartengröße erweitert.
- **WHDLoad und RTG (Picasso96):** die Kompatibilität ist je nach Spiel,
  Demo und Programm unterschiedlich.
- **Stromsparen:** der Pi schläft, wenn der Amiga nichts zu tun hat (neu in
  v0.05). Falls Ton oder Bild deswegen stocken: `aga.nosleep` in
  `cmdline.txt` auf der Boot-Partition eintragen, dann läuft alles wieder
  ständig mit voller Leistung.
