# Bekannte Einschränkungen

- **Festplatten:** `.hdf`-Images und Festplatten-Ordner (`amiga/hdf`,
  `amiga/hdd`) werden noch nicht eingebunden. Dafür entsteht ein eigener
  Amiga-Gerätetreiber.
- **Raspberry Pi 4:** startet, aber ohne USB (Tastatur/Maus) und ohne Zugriff
  auf die SD-Karte – Einstellungen und Disketten stehen dort noch nicht zur
  Verfügung.
- **AROS:** noch nicht als freies Standard-ROM eingebaut. Bis dahin wird ein
  eigenes Kickstart-ROM in `amiga/rom` benötigt.
- **Disketten:** Images werden schreibgeschützt eingelegt; Schreibzugriffe
  landen nicht in der `.adf`-Datei.
- **Kickstart 1.3 / A500:** wenig getestet. Emu68 meldet sich dem Amiga
  immer über eine Zorro-III-Karte an.
- **CPU:** immer der 68040-JIT von Emu68; CPU-Typ, Takt und zyklusgenaue
  Emulation lassen sich nicht einstellen.
- **SD-Karte:** die Datenpartition wird noch nicht auf die volle
  Kartengröße erweitert.
- **WHDLoad und RTG (Picasso96):** die Kompatibilität ist je nach Spiel,
  Demo und Programm unterschiedlich.
