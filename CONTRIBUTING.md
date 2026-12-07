# Mitmachen bei BM-Amiga

Danke, dass du BM-Amiga verbessern möchtest!

## Probleme melden

Bitte die Issue-Vorlagen verwenden, damit ein Problem nachvollziehbar ist.
Besonders hilfreich sind:

- Image-Name oder Commit;
- Raspberry-Pi-Modell, Monitor/Fernseher;
- gewähltes Amiga-Modell bzw. die `.uae`-Datei;
- angeschlossene USB-Geräte (bei Controllern mit USB-VID:PID, falls bekannt);
- genaue Schritte zum Nachstellen;
- was du erwartet hast und was tatsächlich passiert ist;
- Fotos, Videos oder Logs.

## Pull Requests

Pull Requests sind willkommen – maßgeblich ist aber das Verhalten auf echter
Hardware. Ein erfolgreicher Build oder ein Test am PC beweist nicht, dass eine
Änderung auf dem Raspberry Pi funktioniert. Änderungen an USB, Timing, Reset,
HDMI/Bild, SD-Karte oder Chipsatz-Emulation sollten möglichst auf echter
Hardware getestet werden.

Bitte Pull Requests klein und auf ein Thema beschränkt halten und angeben:

- Basis-Commit;
- was geändert wurde und warum;
- Testergebnisse am PC und auf dem Pi;
- bekannte Einschränkungen.

## USB und Controller

Änderungen an USB/HID bitte mit VID:PID, Report-Länge, Achsen-/Tasten-Belegung
und dem Hinweis dokumentieren, ob mehrere Controller oder Hubs getestet wurden.

## Kompatibilitätsberichte

Berichte, ob ein Spiel, eine Demo oder ein Programm läuft, helfen auch ohne
Code-Änderung. Bitte Startweg, ggf. WHDLoad-Slave/Version, Amiga-Modell und
Bild-/Ton-/Eingabeverhalten angeben.

## Lizenzen

Beiträge zu Dateien der Originalprojekte stehen unter deren Lizenz (siehe
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)). Bitte keine Kickstart-ROMs,
AmigaOS-Dateien oder kommerzielle Software einchecken.
