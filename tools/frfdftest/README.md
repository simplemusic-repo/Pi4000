# FRFDFTEST – Diagnose für trackdisk.device

Ein Amiga-Programm (68k), das nur liest. FRFDFTEST nach C: auf der Workbench
kopieren und in der Shell starten:

    FRFDFTEST
    FRFDFTEST 1

Der erste Aufruf fragt alle vier Laufwerke ab, der zweite nur DF1.

Die zwischengespeicherte ID aus disk.resource ist ein Hinweis, kein Beweis für
den aktuellen Zustand. Erwartet: DD-ID = $00000000, kein Laufwerk = $FFFFFFFF.
OpenDevice(trackdisk.device,1) = 0 bedeutet, dass das System Laufwerk 1 kennt.
TD_GETDRIVETYPE und TD_GETNUMTRACKS zeigen die emulierte Laufwerksart;
TD_CHANGESTATE = 0 heißt „Diskette eingelegt“, ungleich 0 „leer“.
TD_CHANGENUM zählt die Diskettenwechsel.

Wenn eine Workbench-formatierte ADF in DF1 liegt und die Abfragen oben
stimmen, kann zusätzlich gelesen werden:

    FRFDFTEST 1 READ

Das liest Sektor 0 per CMD_READ in Chip-RAM und gibt die ersten acht Bytes
aus. READ erst verwenden, wenn OpenDevice und TD_CHANGESTATE erfolgreich
waren – ein DMA-Fehler könnte den Lesevorgang hängen lassen.

Das Disketten-Symbol auf der Workbench ist unabhängig von der
Laufwerkserkennung: Spieledisketten ohne AmigaDOS-Dateisystem zeigen oft kein
Symbol, obwohl das Laufwerk funktioniert.
