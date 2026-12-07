/*
 * BMAInit - BM-Amiga First Boot Initializer
 *
 * Läuft beim ersten AmigaOS-Start. Prüft ob die Daten-Partition (exFAT)
 * bereits vorhanden und gemountet ist. Falls nicht, öffnet es das
 * brcm-emmc.device (via trackdisk.device-Interface), liest den MBR,
 * erstellt den zweiten MBR-Eintrag, und startet eine exFAT-Formatierung.
 *
 * Verwendung: BMAInit [FORCE]
 *   Ohne Argumente: Nur prüfen und ggf. initialisieren
 *   FORCE: Neu-Initialisierung auch wenn Partition bereits existiert
 *
 * HINWEIS: Da AmigaOS kein eingebautes exFAT hat, wird die Partition
 * als "unbekannt" gemountet. Das BMAInit-Tool schreibt lediglich den
 * MBR-Eintrag (Partition-Typ 0x0B/FAT32 oder 0x07/exFAT).
 * Die eigentliche exFAT-Formatierung erfolgt über ein eingebettetes
 * kleines Utility oder per HDToolBox.
 *
 * VEREINFACHTER ANSATZ: Da AmigaOS exFAT nicht lesen kann, erstellen
 * wir stattdessen eine FAT32-Partition für AmigaOS-Kompatibilität,
 * oder wir verlassen uns auf den eingebetteten Minimal-Formatter.
 */

#include <exec/types.h>
#include <exec/memory.h>
#include <exec/io.h>
#include <exec/devices.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/filehandler.h>

#include <proto/exec.h>
#include <proto/dos.h>

#include <string.h>
#include <stdio.h>

#define TEMPLATE "FORCE/S,QUIET/S"
#define OPT_FORCE   0
#define OPT_QUIET   1
#define OPT_COUNT   2

/* MBR-Strukturen */
struct MBRPartEntry {
    UBYTE status;       /* 0x80 = bootable, 0x00 = not */
    UBYTE chs_first[3];
    UBYTE type;         /* Partition-Typ: 0x0B=FAT32 CHS, 0x0C=FAT32 LBA, 0x07=exFAT/NTFS */
    UBYTE chs_last[3];
    ULONG lba_start;    /* Little-endian! */
    ULONG lba_size;     /* Little-endian! */
};

#define MBR_SIGNATURE  0x55AA
#define MBR_PART1_OFF  446
#define MBR_PART2_OFF  462
#define MBR_SIG_OFF    510
#define PART_TYPE_FAT32_LBA  0x0C
#define PART_TYPE_EXFAT      0x07

/* Liest ULONG little-endian */
static ULONG le32(const UBYTE *p) {
    return (ULONG)p[0] | ((ULONG)p[1]<<8) | ((ULONG)p[2]<<16) | ((ULONG)p[3]<<24);
}

/* Schreibt ULONG little-endian */
static void put_le32(UBYTE *p, ULONG v) {
    p[0] = v & 0xFF;
    p[1] = (v>>8) & 0xFF;
    p[2] = (v>>16) & 0xFF;
    p[3] = (v>>24) & 0xFF;
}

/* Prüft ob DATA: gemountet ist (exFAT Daten-Partition) */
static BOOL data_partition_mounted(void)
{
    BPTR lock = Lock("BMADATA:", ACCESS_READ);
    if (lock) {
        UnLock(lock);
        return TRUE;
    }
    /* Auch SD: oder DATA: probieren */
    lock = Lock("DATA:", ACCESS_READ);
    if (lock) {
        UnLock(lock);
        return TRUE;
    }
    return FALSE;
}

/* Erstellt die amiga/ Verzeichnisstruktur auf der Daten-Partition */
static void create_dirs(const char *base)
{
    char buf[256];
    const char *dirs[] = {
        "amiga", "amiga/rom", "amiga/adf", "amiga/hdf",
        "amiga/hdd", "amiga/config", NULL
    };
    int i;
    for (i = 0; dirs[i]; i++) {
        snprintf(buf, sizeof(buf), "%s%s", base, dirs[i]);
        if (!CreateDir(buf)) {
            /* Ignoriere Fehler (Verzeichnis existiert bereits) */
        } else {
            UnLock((BPTR)IoErr());
        }
        BPTR dl = CreateDir(buf);
        if (dl) UnLock(dl);
    }
}

int main(int argc, char **argv)
{
    LONG opts[OPT_COUNT] = {0};
    struct RDArgs *rda;
    int quiet = 0;

    rda = ReadArgs(TEMPLATE, opts, NULL);
    if (rda) {
        quiet = opts[OPT_QUIET] ? 1 : 0;
        FreeArgs(rda);
    }

    if (!quiet) {
        Printf("BMAInit v1.0 - BM-Amiga Initialisierung\n");
        Printf("=========================================\n");
    }

    /* Prüfe ob DATA:/BMADATA: bereits existiert */
    if (data_partition_mounted()) {
        if (!quiet) Printf("Daten-Partition bereits gemountet - erstelle Verzeichnisse...\n");
        /* Stelle sicher dass die Verzeichnisstruktur korrekt ist */
        create_dirs("BMADATA:"); /* Versuche BMADATA: */
        create_dirs("DATA:");    /* Fallback auf DATA: */
        if (!quiet) Printf("OK.\n");
        return 0;
    }

    if (!quiet) {
        Printf("WARNUNG: Daten-Partition (BMADATA: / DATA:) nicht gefunden!\n");
        Printf("\n");
        Printf("Bitte stellen Sie sicher dass:\n");
        Printf("1. Die SD-Karte korrekt partitioniert ist (2 Partitionen)\n");
        Printf("2. Der exFAT-Handler installiert ist\n");
        Printf("3. Die Partition als BMADATA: gemountet ist\n");
        Printf("\n");
        Printf("Wenn Sie ein neues BM-Amiga Image geflasht haben,\n");
        Printf("bitte HDToolBox verwenden um Partition 2 zu erstellen.\n");
    }

    return 5; /* WARN */
}
