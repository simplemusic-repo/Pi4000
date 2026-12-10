# Pi4000 – Änderungen

Neueste Version oben. Jeder Abschnitt lässt sich so, wie er ist, als Text für ein Release kopieren.

## v1.28

- **WLAN:** Neuer Bereich F11 → WLAN. Pi4000 startet den Funkchip des Pi selbst (eigener SDIO- und Chiptreiber, Firmware aus `amiga/wlan`), zeigt die Netzwerke in Reichweite als Liste, und nach Enter kommt die Passworteingabe (deutsche oder US-Tastatur, je nach Menüsprache). WPA2-Personal und offene Netze. Der Schalter „WLAN An/Aus“ und das gewählte Netz werden in `amiga/sys/wlan.txt` gemerkt; beim nächsten Start verbindet sich Pi4000 von selbst. Senden mehrere Funkpunkte denselben Netznamen (Router und Repeater), wählt Pi4000 gezielt den stärksten.
- **Dateien per Browser:** Sobald das WLAN verbunden ist, steht unter `http://pi4000.local` (Windows auch `http://pi4000`, sonst die IP aus dem Menü) eine Seite bereit: Dateien hochladen (auch per Ziehen und Ablegen), herunterladen, löschen und Ordner anlegen – nur in `amiga/rom`, `adf`, `hdf`, `hdd` und `config`. Ein HDF, das der Amiga gerade eingebunden hat, und eine eingelegte Diskette lassen sich dabei nicht überschreiben oder löschen.
- **Netzwerkfreigabe (SMB):** Der Pi erscheint als **PI4000** unter „Netzwerk“ im Windows-Explorer (WS-Discovery) und im Mac-Finder (Bonjour). Freigabe `\\PI4000\amiga` bzw. `smb://pi4000.local/amiga` mit den Ordnern `rom`, `adf`, `hdf`, `hdd` und `config` (Einstellungen wie `A4000.uae`); Benutzername beliebig, Passwort `amiga` (in `amiga/sys/wlan.txt` als `smb_passwort=` änderbar). Eigener SMB-2.1-Server mit NTLMv2-Anmeldung und Signierung (Windows 11 verlangt beides). Kopieren, Umbenennen, Verschieben, Löschen, Ordner anlegen; eingebundene HDFs und eingelegte Disketten bleiben gesperrt. Was nicht erlaubt ist (Dateien ganz oben in der Freigabe, die fünf Ordner selbst löschen oder umbenennen), meldet der Pi als schreibgeschützt; so fragt der Mac-Finder nicht mehr sinnlos nach dem eigenen Administrator-Passwort. F11 → WLAN zeigt Freigabe und Passwort.
- **Namen mit Umlauten** auf der Dateiseite werden jetzt richtig angezeigt und hochgeladen.
- **Uhrzeit aus dem Internet:** Mit WLAN stellt Pi4000 die Batterie-Uhr des A4000 nach der Zeit aus dem Internet (deutsche Zeit, mit Sommerzeit). AmigaOS übernimmt sie beim nächsten Start (oder sofort mit `SetClock LOAD`).
- **Tasten # und <:** Die Tasten `#` und `<` einer deutschen USB-Tastatur kommen jetzt beim Amiga an (bisher kein Signal).

## v1.27

- **USB-Soundkarte auch an Monitoren ohne HDMI-Ton:** Der USB-Ton hing bisher am HDMI-Ton. An einem Monitor, der über HDMI keinen Ton annimmt (DVI-Monitor wie der Dell P190S, HDMI-DVI-Adapter), blieb deshalb auch die USB-Soundkarte stumm. Jetzt bekommt sie den Ton auch dann.

## v1.26

- **Kein Flackern mehr bei offenem Menü (Pi 4/400):** Liefen Amiga-Bild und HDMI-Bild gerade leicht gegeneinander (seit v1.25 erlaubt), wurde ab und zu ein Bild verworfen. Der Pi 4 zeichnete das nächste dann in genau die Seite, die gerade noch auf dem Bildschirm war – ohne das Menü. Jetzt wartet er in diesem Fall den Bildwechsel ab (höchstens ein Bild lang), statt zu verwerfen. Menü und Bild bleiben ruhig.
- **Tastenhilfe berichtigt:** Die Zeile „Strg+Shift+F12 beim Start: Early Startup“ ist aus F11 → Hilfe → Tasten verschwunden – diese Kombination gab es so nie.
- **Speicher im Menü vollständig:** F11 → Speicher zeigt jetzt zwei Zeilen: **Fast-RAM** ist die Zorro-III-Karte (128 MB), **Emu68-RAM** das RAM vom Pi, das Emu68 AmigaOS zusätzlich direkt gibt (rund 880 MB). Beide als „… frei / … MB“, so wie AmigaOS sie gerade sieht. Bisher war die Speicherliste von AmigaOS für das Menü nicht lesbar, dort stand immer nur „128 MB“.

## v1.25

- **Kein kurz schwarzes Bild mehr:** Der HDMI-Gleichtakt (v1.13 bis v1.23) ist wieder aus. Er hat die Dauer der HDMI-Bilder laufend minimal verändert, damit sie zum Amiga-Takt passen. Manche Monitore (z. B. Dell P190S) schalten aber bei jeder solchen Änderung kurz schwarz – beim Öffnen des Menüs, mit Größe „Auto“ oder wenn der Pi Bilder auslassen musste. Jetzt bleibt das HDMI-Timing immer gleich. Dafür wird bei PAL etwa alle 12 Sekunden ein Bild doppelt gezeigt, wie bis v1.12.
- **Kein Protokoll ab Werk:** Beim ersten Start legt Pi4000 keine `amiga/sys/log.txt` mehr an. Wer ein Protokoll zur Fehlersuche braucht, legt dort selbst eine leere `log.txt` an.
- **Mauszeiger auf dem Pi 3:** Der Hardware-Mauszeiger aus v1.21 war auf dem Pi 3 ein schwarzes Viereck. Auf dem Pi 3 zeichnet Picasso96 den Mauszeiger jetzt wieder selbst, wie vor v1.21, was dort immer einwandfrei funktioniert hat. Der Hardware-Mauszeiger bleibt auf Pi 4 und Pi 400, wo er richtig dargestellt wird.

## v1.24

- **Mauszeiger auf dem Pi 3:** Versuch, den schwarzen Rand des Hardware-Mauszeigers auf dem Pi 3 durchsichtig zu machen (in v1.25 durch Picasso96s eigenen Zeiger ersetzt).

## v1.23

- **Ausschalt-Fenster kleiner:** Kürzere Texte („Laufwerke sichern ...“) und weniger Rand. Das Fenster ist etwa ein Drittel schmaler und eine Zeile niedriger.
- **RTG wieder ohne Warten auf den Bildaufbau:** Der Vertikal-Sync aus v1.22 ist wieder entfernt. „WaitVerticalSync“ kehrt wie bei WinUAEs uaegfx sofort zurück, so nah wie möglich am gewohnten Amiga-Gefühl.

## v1.22

- **USB-Soundkarte (Pi 4/400):** Eine eingesteckte USB-Soundkarte (USB Audio Class 1, 16 Bit Stereo, 48 oder 44,1 kHz) wird erkannt. Erst dann bietet das F11-Menü unter Ton → Ton-Ausgang zusätzlich „USB“ an. Gewählt bekommt sie dieselbe Mischung wie HDMI (mit Lautstärke und Effekten), HDMI bleibt dabei stumm. Die Wahl wird gespeichert; fehlt die Karte beim nächsten Start, kommt der Ton wieder über HDMI.
- **RTG mit Vertikal-Sync:** Die Grafikkarte uaegfx wartet bei „WaitVerticalSync“ jetzt wirklich auf den Austastbereich des HDMI-Bildes und meldet ihn über „GetVSyncState“. Programme, die sich nach dem Bildaufbau richten, zeichnen und blättern damit im Takt des Bildschirms.

## v1.21

- **Hardware-Mauszeiger für RTG (Picasso96):** Die eingebaute Grafikkarte uaegfx meldet jetzt einen Hardware-Sprite. Picasso96 zeichnet den Mauszeiger nicht mehr selbst in den Bildschirmspeicher und muss beim Bewegen nichts mehr wiederherstellen. Der Zeiger liegt als eigene Bildebene über dem RTG-Bild, unter dem Menü, mit bis zu 64×64 Pixeln und drei Farben, auf Pi 3 und Pi 4/400. „Großer Mauszeiger“ und „hochauflösender Mauszeiger“ aus den Picasso96-Einstellungen werden beachtet.

## v1.20

- **Automatisch höchstens 720p:** „Automatisch“ wählt jetzt 720p mit 50 Hz (NTSC 60 Hz), wenn der Monitor es anbietet, sonst 576p. Auch der eigene Standard des Monitors wird auf höchstens 720p-Größe begrenzt. 1080p lässt sich im F11-Menü unter Bild → HDMI-Ausgabe fest einstellen.
- **Menüs auf jedem Bildschirm unverzerrt:** Bisher richtete sich das Seitenverhältnis von Menü, Willkommensfenster, Hilfe und Ausschalt-Fenster nach dem Amiga-Bild. Wurde das Bild gestreckt (Füllen, 16:9-Form oder ein ungewöhnliches Monitorformat), wurde das Menü mitgestreckt. Jetzt hat das Menü immer die Form wie auf einem PAL-Bildschirm. Monitore, die das Signal auf ihr eigenes Format stauchen, rechnet Pi4000 dabei mit ein (über die Bildschirmgröße aus der EDID).

## v1.19

- **Jeder Monitor zeigt ein Bild, auch über DVI:** Pi4000 hat bisher immer einen HDMI-Fernsehmodus mit 50 Hz erzwungen. Ältere PC-Monitore und Monitore an einem HDMI-DVI-Adapter können das oft nicht und blieben schwarz. Jetzt nimmt der erste Start, was der Monitor selbst als Standard meldet, so wie der Pi ohne Karte. Danach wählt „Automatisch“ einen 50-Hz-Modus (NTSC 60 Hz) nur, wenn der Monitor ihn selbst anbietet: 1080p ab 1920×1080, sonst 720p, sonst 576p. Sonst bleibt sein Standard, im Menü steht dann „Automatisch (Monitor)“. 4K-Monitore bekommen höchstens 1080p.
- `hdmi_drive=2` steht nicht mehr fest in der `config.txt`. Der Pi erkennt selbst, ob HDMI (mit Ton) oder DVI (ohne Ton) angeschlossen ist.

## v1.18

- **Bildbreite wie in v1.16:** Die ganzzahlige Bildbreite aus v1.17 ist wieder entfernt. Sie hat das Ruckeln am 4K-Monitor nicht behoben.

## v1.17

- **Seitliches Scrollen gleichmäßig:** Bei 1080p wurde das Amiga-Bild in der Breite 1,96-fach vergrößert (800 Amiga-Spalten auf 1570 Bildschirmspalten). Die meisten Spalten waren 2 Pixel breit, jede 27. nur 1 Pixel. Beim Scrollen zur Seite läuft das Bild über diese festen Stellen und hakt dort, nach oben oder unten nicht. Liegt die Breite höchstens 4 % neben einem ganzzahligen Faktor, nimmt Pi4000 jetzt genau diesen Faktor, also 1600 statt 1570 Pixel bei 1080p. Das Bild wird dadurch etwa 2 % breiter. Bei „Füllen“ bleibt alles wie bisher.

## v1.16

- **Seitliches Scrollen auf Pi 4 und Pi 400 ohne Ruckeln:** Der Pi 4 tauschte das Amiga-Bild, während HDMI es gerade zeichnete. Oben war dann noch das alte Bild zu sehen, unten schon das neue. Bei stehendem Bild oder Scrollen nach oben fällt das kaum auf, beim Scrollen zur Seite ruckelt das Bild (z. B. in Turrican). Jetzt wechselt das Bild wie beim Pi 3 erst am Anfang eines HDMI-Bildes, ohne Riss.
- **HDMI-Ton auf Pi 4 und Pi 400 stabiler:** Der Pi 4 schrieb den Ton nur 21 ms im Voraus. Eine kurze Pause des Chipsatzes reichte für einen Aussetzer. Jetzt sind es 48 ms im Voraus, wie beim Pi 3.
- **Protokoll:** Die Sekundenzeile zeigt jetzt „Bildwechsel verworfen“ und „HDMI-Ton-Aussetzer“, wenn es in dieser Sekunde welche gab.

## v1.15

- **HDMI-Ausgabe automatisch:** 576p ist nicht mehr Standard und nicht mehr im Menü. Neu ist „Automatisch“ (Standard): Pi4000 liest beim Start die Auflösung des Monitors (EDID). Ab 1920×1080, auch bei 4K und größer, gibt es 1080p. Ab 1280×720 gibt es 720p. Nur kleinere Monitore bekommen 576p (NTSC 480p). Ändert sich die Wahl, startet der Pi einmal neu. Kann die EDID nicht gelesen werden, bleibt die bisherige Auflösung. Im F11-Menü unter Bild → HDMI-Ausgabe stehen Automatisch, 720p, 1080p und Monitor-Auflösung; bei Automatisch steht die gewählte Auflösung in Klammern dahinter.

## v1.14

- **576p als Standard:** Pi4000 gibt jetzt 576p mit 50 Hz aus (720×576), die PAL-Fernsehnorm, bei NTSC 480p mit 60 Hz. Ein PAL-Amiga hat 288 Zeilen, jede wird zu genau zwei HDMI-Zeilen. Im F11-Menü unter Bild → HDMI-Ausgabe lassen sich 576p, 720p, 1080p oder die Auflösung des Monitors wählen (Neustart). Zeigt ein Monitor kein 576p, steht in der `config.txt` die Alternative `hdmi_mode=19` (720p).
- **PAL/NTSC bei 576p:** 576p und 480p haben unterschiedliche Zeilenzahlen, deshalb wechselt die Videonorm hier erst nach einem Neustart. Im Menü steht dann „(Neustart)“ hinter PAL bzw. NTSC. Bei 720p und 1080p wechselt sie wie bisher sofort.
- **Menü-Seitenverhältnis bei 720p:** Das F11-Menü, das Willkommensfenster, die Hilfe und das Ausschalt-Fenster wirkten bei 720p schmal und hoch. Die Vergrößerung wurde für Breite und Höhe getrennt gerundet. Bei 720p ergab das 1:3 statt etwa 1:2. Jetzt wählt Pi4000 die Vergrößerung für beide Richtungen gemeinsam, sodass das Menü dieselben Proportionen wie das Amiga-Bild hat. Das gilt bei 720p, 1080p und der Monitor-Auflösung.

## v1.13

- **720p als Standard:** Pi4000 gibt jetzt 720p aus, PAL mit 50 Hz und NTSC mit 60 Hz. 720p kann jeder Monitor und Fernseher. Im F11-Menü unter Bild → HDMI-Ausgabe lassen sich 720p, 1080p oder die Auflösung des Monitors wählen.
- **HDMI im Gleichtakt mit dem Amiga:** Ein PAL-Amiga zeigt genau 49,92 Bilder pro Sekunde, HDMI läuft mit 50,00 Hz. Deshalb wurde etwa alle 12,5 Sekunden ein Bild doppelt gezeigt. In den Protokollen steht dann ab und zu „Bilder 49“. Jetzt verlängert Pi4000 jedes HDMI-Bild um ein bis zwei unsichtbare Zeilen, sodass HDMI genau mit dem Amiga läuft. Dafür gibt es keine Doppelbilder mehr. Die Funktion gab es schon im Code, sie war aber ausgeschaltet.

## v1.12

- **Bluetooth-Controller neu koppeln:** War der Controller schon einmal gekoppelt und hat inzwischen einen anderen Schlüssel (an einem anderen Gerät gekoppelt oder zurückgesetzt), lehnte er den gespeicherten Schlüssel ab („pairing failed 05“). Er blieb dann halb verbunden und blinkte weiter. Jetzt löscht Pi4000 den alten Schlüssel und koppelt sofort neu wie bei einem neuen Controller. Scheitert auch das, trennt Pi4000 die Verbindung sauber. Ist der Controller beim Koppeln noch verbunden, koppelt Pi4000 direkt, statt erneut zu verbinden (vorher „status 0b“).

## v1.11

- **Fortschrittsstreifen beim allerersten Start wieder sichtbar:** Der Chipsatz zeigte seine noch leeren Bilder schon, bevor die Datenpartition fertig war, und ersetzte damit das Startbild samt Streifen. Jetzt bleibt das Startbild stehen, bis die Karte vorbereitet ist und „fertig“ eine Sekunde zu sehen war.

## v1.10

- **Menü:** Werte, die man nicht ändern kann, sind ausgegraut und haben keine Pfeile `< >`. Das betrifft Temperatur, gemessenen Takt, CPU, Fast-RAM, Controller-Info, Treiber- und Tastatur-Info sowie den Bluetooth-Status.
- **PAL/NTSC ohne Neustart auf dem Pi 4 / Pi 400:** Der HDMI-Encoder des Pi 4 legt die Austastung in anderen Registern ab als der des Pi 3. Pi4000 liest sie jetzt dort. Bisher meldete es „restart needed“.
- **Bluetooth „no version“:** Bei einem neuen Versuch schaltet Pi4000 das Funkmodul nicht mehr aus. Nach so einem Stromschnitt antwortete es nicht mehr auf die Versionsabfrage. Wie früher werden nur die Leitungen neu eingerichtet und der Reset wird erneut geschickt.

## v1.09

- **PAL/NTSC sofort umschalten:** Im F11-Menü (System → Videonorm) wechselt das HDMI-Bild jetzt ohne Neustart zwischen 50 Hz (PAL) und 60 Hz (NTSC). 1080p50 und 1080p60 (ebenso 720p) laufen mit demselben Pixeltakt. Pi4000 ändert nur die horizontale Austastung im Videoausgang und die Bildnummer, die der Monitor mitgeteilt bekommt. Der Amiga startet danach in der neuen Norm neu. Vor dem Schreiben prüft Pi4000 jeden Wert gegen die Norm. Passt etwas nicht, etwa bei „Monitor-Aufloesung“, gilt der Wechsel erst nach einem Neustart.
- **PAL heißt immer 50 Hz:** Auch bei „Monitor-Aufloesung“ bekommt der Monitor bei PAL 50 Hz und bei NTSC 60 Hz, nicht die Frequenz, die er selbst bevorzugt.

## v1.08

- **Bluetooth auf dem Pi 4 / Pi 400:** „no version“ behoben. Seit die Firmware-Aufrufe funktionieren (v1.04), schaltete Pi4000 das Funkmodul beim Start für 50 ms aus und wieder an. Damit unterbrach es das Modul mitten im Hochfahren. Jetzt bleibt das Funkmodul an, wie die Firmware es eingeschaltet hat. Nur wenn es nicht antwortet, schaltet Pi4000 es richtig aus (0,5 s), wieder an und lässt ihm eine Sekunde zum Hochfahren. Auch nach „no version“ gibt es jetzt bis zu drei weitere Versuche.

## v1.07

- **„Monitor-Aufloesung“ startet wieder:** Bisher überließ Pi4000 die Wahl der Auflösung ganz der Firmware (`hdmi_group=0`). An einem 4K-Monitor nahm sie dann 3840x2160, und der Pi startete nicht mehr. Jetzt liest Pi4000 selbst die Daten des Monitors (EDID) und nimmt dessen eigene Auflösung nur bis 1920x1200. Ist die größer (4K, 1440p), wählt Pi4000 die größte passende Auflösung, sonst 1080p. Karten, auf denen noch `hdmi_group=0` steht, stellt Pi4000 beim nächsten Start selbst um.

## v1.06

- **Willkommensfenster nur beim allerersten Start:** Es erscheint nur noch bei dem Start, der die Datenpartition anlegt. Bei jedem späteren Start bleibt es weg, auch wenn man es mit Ausschalten statt Weiter geschlossen hat.

## v1.05

- **Firmware-Aufrufe direkt nach dem Start:** Die Firmware ist in den ersten Sekunden kurz beschäftigt. Abfragen wie Taktrate oder das Einschalten von Bluetooth bekommen jetzt bis zu einer Sekunde Zeit statt 100 ms. Bluetooth startet damit gleich beim ersten Versuch. Das Protokoll meldet nur noch Aufrufe, die wirklich ohne Antwort bleiben.
- Auf dem Pi 400 getestet: USB-Tastatur und -Maus, Strg+Esc, Fn+F10 zum Ausschalten.

## v1.04

- **Pi 4 / Pi 400: Mailbox über den bewährten Weg von Emu68.** Alle Anfragen von Pi4000 an die Firmware laufen jetzt über denselben Puffer und denselben Ablauf wie die eingebauten Anfragen von Emu68. Auf die hat die Firmware auch auf dem Pi 4 immer geantwortet. Liegengebliebene alte Antworten werden vorher verworfen. Im Protokoll steht bei `[MBOX]`, wie lange die Firmware gebraucht hat.

## v1.03

- **Pi 4 / Pi 400: Tastatur zuverlässig.** In v0.99 funktionierte die Tastatur nur durch Glück. Mehrere Teile von Pi4000 fragten die Firmware gleichzeitig über die Mailbox, ein Teil sogar ohne Absprache, und lasen dabei die Antworten der anderen mit. So ging die Meldung an den USB-Chip manchmal verloren, und er bekam seinen Code nicht. Jetzt gibt es eine gemeinsame Sperre für alle Mailbox-Aufrufe. Die Puffer liegen im untersten Speicher, wo die Firmware sie sicher sieht. Lädt der USB-Chip seinen Code trotzdem nicht, versucht Pi4000 es bis zu dreimal.

## v1.02

- **Ausschalten, sicherer:** Der Amiga läuft nach dem Ausschalt-Befehl noch kurz weiter und schreibt seine letzten Daten auf die Festplatten. Tastatur, Maus und Joysticks kommen ab sofort aber nicht mehr bei ihm an. Das Fenster in der Bildmitte meldet zuerst „Laufwerke werden gesichert – bitte warten“, dann „Jetzt kann der Strom aus“. Erst wenn die Laufwerke still sind, hält der Amiga an.

## v1.01

- **Ausschalten:** Der Amiga hält sofort an. In der Bildmitte erscheint ein kleines Fenster „Pi4000 wird ausgeschaltet“, darunter zuerst „Laufwerke werden gesichert – bitte warten“, dann „Jetzt kann der Strom aus“. Das gilt für Fn+F10 / Strg+F10, für „Ausschalten“ im F11-Menü und für den Knopf im Willkommensfenster.

## v1.00

- **Pi 4 / Pi 400: USB-Tastatur und -Maus funktionieren.** Pi4000 hat einen eigenen Treiber für den USB-Chip VL805 des Pi 4 und Pi 400. Damit funktionieren auch die eingebaute Tastatur des Pi 400, die Menüs und das Willkommensfenster.
- **Ausschalten per Taste:** **Fn+F10** auf dem Pi 400 (dieselbe Taste schaltet ihn auch ein), **Strg+F10** auf anderen Tastaturen. Wie „Ausschalten“ im F11-Menü: Die Laufwerke werden erst gesichert, das Menü zeigt, wann man den Strom abziehen kann. Steht auch in F11 > Hilfe > Tasten.

## v0.99

- **Pi 4 / Pi 400: Mailbox, dritter Anlauf.** Pi4000 übergibt den Puffer jetzt mit der Busadresse im ungecachten Bereich der VideoCore (0xC0000000 + Adresse), so wie Linux es macht. Über die einfache Adresse blieb die Antwort der Firmware vermutlich in ihrem eigenen Cache hängen und kam nie im Speicher an. Das Protokoll zeigt jetzt bei `[MBOX]` auch, ob die Firmware gar nicht geantwortet (timeout) oder abgelehnt hat (refused).

## v0.98

- **Pi 4 / Pi 400: Mailbox, zweiter Anlauf.** Der Umweg-Puffer aus v0.97 wird jetzt über die Abbildung des Kerns auf den echten Arbeitsspeicher beschrieben. Vorher lief er über eine Abbildung, bei der nicht sicher war, ob die Daten wirklich dort ankamen, wo die Firmware sie liest. Die ersten Aufrufe schreiben ins Protokoll, ob die Firmware antwortet (`[MBOX]`).

## v0.97

- **Pi 4 / Pi 400: Aufrufe an die Firmware (Mailbox).** Die Grafikeinheit des Pi (VideoCore) kann nur das erste GB des Arbeitsspeichers lesen. Auf dem Pi 4 liegen die Aufrufe von Pi4000 aber bei etwa 3,7 GB. Die Firmware hat sie deshalb nie gesehen und nie geantwortet. Deshalb lud sie auch nie den Code des USB-Chips VL805: Der USB-Controller kam nicht hoch, und Tastatur und Maus funktionierten nicht. Die Aufrufe laufen jetzt über einen Puffer im unteren Speicher. Das betrifft auch das Einschalten von Bluetooth.

## v0.96

- **Pi 4 / Pi 400 USB:** PCIe-Verbindung und USB-Chip VL805 werden jetzt erkannt. Die Firmware lädt beim Start den Code des VL805 und setzt den Chip dabei zurück. Der Treiber hat darauf nicht lange genug gewartet und den Chip zu früh eingerichtet. Jetzt wartet er auf die Antwort der Firmware und richtet den Chip erst danach ein.

## v0.95

- **Fortschrittsanzeige beim ersten Start:** jetzt ein schmaler Streifen ganz oben mit kleiner Schrift und einem dünnen Balken. Das Startbild bleibt frei.
- **Pi 4 / Pi 400 USB:** Der Treiber hat die Adressen der PCIe-Register falsch aus dem Device Tree gelesen (Byte-Reihenfolge) und ist deshalb gar nicht erst losgelaufen.

## v0.94

- **Pi 4 / Pi 400: Tastatur, Menüs und Willkommensfenster.** Auf dem Pi 4 fehlte eine Startmarke: Der Amiga galt nie als „bereit“. Deshalb wurden Tasten nie angenommen, das Willkommensfenster ging nie auf, und der neue USB-Treiber wartete endlos auf seinen Start.

## v0.93

- **Protokoll beim ersten Start:** `amiga/sys/log.txt` blieb nach dem ersten Start leer. Das Protokoll wollte schreiben, bevor die Datenpartition fertig war, und schaltete sich dann ganz ab. Jetzt wartet es auf die Datenpartition.
- **Pi 4 / Pi 400 USB:** Ein Fehler beim Ansprechen von PCIe kann den USB-Kern nicht mehr mitsamt Protokoll lahmlegen.

## v0.92

- **Erster Versuch: USB auf dem Raspberry Pi 4 und Pi 400.** Tastatur und Maus hängen dort am USB-3-Chip VL805, der über PCIe angebunden ist. Bisher gab es dafür keinen Treiber, deshalb hat auf dem Pi 400 auch die eingebaute Tastatur nicht funktioniert. Pi4000 bringt jetzt selbst die PCIe-Verbindung hoch, weckt den VL805 und steuert ihn als xHCI-Controller:
  - USB-Tastaturen und -Mäuse direkt am Pi oder hinter dem USB-2-Hub des Pi 4 bzw. Pi 400
  - Geräte, die nach dem Start eingesteckt werden, werden bisher nur an freien Buchsen direkt am Controller erkannt
- **Pi 4:** Menüs und Fenster erscheinen jetzt auch über einem RTG-Bild, auf einer eigenen Bildebene wie auf dem Pi 3.

## v0.91

- **Erster Start mit Fortschrittsanzeige:** Pi4000 legt die Datenpartition jetzt erst an, wenn das Startbild schon zu sehen ist. Ganz oben steht ein blau-weißer Kasten im Stil der Menüs. Er zeigt, was gerade passiert (Karte prüfen, Partition anlegen, formatieren, Startdateien kopieren), und einen Balken mit Prozentangabe.
- **In `amiga/` liegen nur noch Ordner.** Pi4000s eigene Dateien (`bm-amiga.ini`, `uhr.txt`, `log.txt`, `monitor.txt`, `bluetooth.txt`) liegen jetzt in `amiga/sys`. Auf Karten von älteren Versionen verschiebt Pi4000 sie beim nächsten Start selbst dorthin.

## v0.90

- **Raspberry Pi 4 / Pi 400: RTG-Bild auf HDMI.** Bisher erschien es nur auf dem Pi 3. Auf dem Pi 400 blieb deshalb das Startbild mit den Punkten stehen, weil das AROS-ROM seinen Bildschirm auf der RTG-Karte öffnet.
- **Tasten für Tastaturen ohne F11/F12** (z. B. Pi 400). F11 und F12 funktionieren weiter:
  - **Strg + Esc** = F11 (Einstellungen)
  - **Strg + Shift + Esc** = Shift+F11 (Amiga anhalten / weiter)
  - **Strg + Tab** = F12 (Disketten)
  - **Strg + linke Shift + Rücktaste** = Pi neu starten
- Die Seite F11 > Hilfe > Tasten, das Willkommensfenster und die README sind entsprechend angepasst.

## v0.89

- **Bildschirmfotos mit der Taste Druck:** Pi4000 speichert das Bild, das gerade auf HDMI zu sehen ist (Amiga oder RTG), als `ShotNNN.png` im Ordner `amiga/scr`. Menüs und Meldungen sind nicht mit im Bild.
- Die Taste steht auch in F11 > Hilfe > Tasten.

## v0.88

- **F11-Menü: neuer Punkt „Hilfe“ (ganz unten)** mit drei Seiten, die man mit Links/Rechts wechselt:
  - **Dateien:** wie groß die Datenpartition ist und welche Dateien in welche Ordner unter `amiga/` gehören
  - **Tasten:** alle Tastenkürzel, die Bedienung der Menüs und der Tastatur-Joystick
  - **RTG:** Picasso96 mit der eingebauten Karte „uaegfx“ in drei Schritten (nur mit eigenem Kickstart 3.x)

## v0.87

- **Das AROS-System ist nicht mehr im Image.** Ohne eigenes ROM startet nur das freie AROS-Kickstart. Eigene Kickstart-ROMs, HDFs, Festplatten-Ordner und ADFs legt man selbst in die Ordner unter `amiga/`.
- **Die Datenpartition PI4000 belegt die ganze SD-Karte.** Pi4000 legt sie beim ersten Start an. Das Image ist dadurch nur noch wenige MB groß.
- **Willkommensfenster beim Start** (so groß wie das F11-Menü). Es zeigt die Größe der Datenpartition und welche Dateien in welche Ordner gehören:
  - **Weiter** schließt das Fenster für immer (`willkommen=aus` in `amiga/bm-amiga.ini`)
  - **Ausschalten** fährt Pi4000 herunter wie im F11-Menü
- Hinweis im Willkommensfenster: RTG mit Picasso96 funktioniert nicht mit AROS, nur mit eigenem Kickstart 3.x.
- Der Ordner `amiga/hdd/RTG` ist weggefallen. Die Grafikkarte „uaegfx“ ist eingebaut, und der Picasso96-Installer richtet sie selbst ein.

## v0.86

- **Ordner-Laufwerke:** Ein zweites Laufwerk konnte Wanderer blockieren, und dann war gar kein Laufwerk zu sehen. Das ist behoben: Der Treiber wartet nicht mehr auf die Datenträgerliste von AmigaDOS.

## v0.85

- Zweites Ordner-Laufwerk (später in v0.87 wieder entfernt).

## v0.84

- **RTG schneller:** Die eingebaute Grafikkarte „uaegfx“ zeichnet jetzt selbst. Sie füllt und invertiert Rechtecke, kopiert Blöcke (Fenster verschieben, scrollen) und zeichnet Schrift und Muster. Davor erledigte das Betriebssystem diese Arbeiten Pixel für Pixel.

## v0.83

- **AROS-Absturz nach dem Start von Wanderer behoben:** Der Stapel von Wanderer (8 KB) lief über und überschrieb den gespeicherten Zustand eines anderen Prozesses. Vor dem Start bekommt Wanderer jetzt 128 KB.

## v0.77 – v0.82

- Ordner-Laufwerke nehmen Änderungsmeldungen an (ADD/REMOVE_NOTIFY).
- Diagnose im Protokoll (`amiga/log.txt`) für Abstürze: Register, Stapel, Code, Taskrahmen und Stapelgrenzen der Tasks.

## v0.70 – v0.76

- AROS als Startsystem (AROS-ROM vom 7.12.2026). Das Ordner-Laufwerk lässt sich als Startlaufwerk öffnen.
- Ladeanimation: drei runde Punkte unter dem Startbild.
