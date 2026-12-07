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
- **Pi-Register:** die Hardware des Pi ist für den Amiga weiter erreichbar
  (wie bei Emu68 üblich). Einen SD-Karten-Treiber hat der Amiga nicht mehr,
  ein Programm, das die Register gezielt anspricht, käme aber noch an die
  Karte.
- **Raspberry Pi 4:** die SD-Karte geht seit v0.27 über einen eigenen
  Treiber (EMMC2, noch ungetestet). USB (Tastatur/Maus) fehlt weiter: die
  Buchsen hängen am VL805-Chip (xHCI über PCIe), für den es noch keinen
  Treiber gibt.
- **Disketten:** was der Amiga schreibt, kommt in die `.adf`-Datei, sobald
  der Laufwerksmotor aus ist (einige Sekunden nach dem Speichern), beim
  Wechseln per F12 und vor einem Neustart. Wer den Strom direkt nach dem
  Speichern abzieht, verliert die letzten Änderungen.
- **CPU:** immer der 68040-JIT von Emu68 (also ein A4000); CPU-Typ, Takt und
  zyklusgenaue Emulation lassen sich nicht einstellen. Ältere Spiele über
  WHDLoad starten.
- **Kickstart 1.3:** wenig getestet. Emu68 meldet sich dem Amiga immer über
  eine Zorro-III-Karte an.
- **SD-Karte:** die Datenpartition (exFAT) legt Pi4000 beim ersten Start an.
  Karten mit der alten FAT32-Datenpartition (bis v0.26) funktionieren weiter.
- **WHDLoad und RTG (Picasso96):** die Kompatibilität ist je nach Spiel,
  Demo und Programm unterschiedlich.
- **Stromsparen:** der Pi schläft, wenn der Amiga nichts zu tun hat (neu in
  v0.05). Falls Ton oder Bild deswegen stocken: `aga.nosleep` in
  `cmdline.txt` auf der Boot-Partition eintragen, dann läuft alles wieder
  ständig mit voller Leistung.
- **Uhr:** der Pi hat keine eigene Uhr. Die Zeit des Amiga läuft weiter, solange
  der Pi an ist, und wird jede Minute gemerkt; nach dem Einschalten geht sie
  vom letzten Stand aus weiter (die ausgeschaltete Zeit fehlt). Einmal unter
  Prefs/Time stellen, dann stimmt sie bis auf diese Lücke.
