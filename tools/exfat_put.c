/* exfat_put IMAGE NTH SRCDIR - copy a host directory tree into the root of
 * the NTH FAT32/exFAT partition of a card image, with Pi4000's own FAT code
 * (machine/arm/bm_fat.c). make-image.sh fills the test data partition so. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include "../machine/arm/bm_fat.h"
extern FILE *sd_img;

static int put_dir(const char *host, const char *card)
{
    DIR *d = opendir(host);
    if (!d) { perror(host); return 1; }
    struct dirent *e;
    int rc = 0;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char hp[1024], cp[1024];
        snprintf(hp, sizeof hp, "%s/%s", host, e->d_name);
        snprintf(cp, sizeof cp, "%s%s%s", card, *card ? "/" : "", e->d_name);
        struct stat st;
        if (stat(hp, &st)) continue;
        bm_file_t f;
        int dir = S_ISDIR(st.st_mode);
        int r = bm_fat_create(card, e->d_name, dir, &f);
        if (r) { fprintf(stderr, "exfat_put: %s: %d\n", cp, r); rc = 1; continue; }
        if (dir) { rc |= put_dir(hp, cp); continue; }
        FILE *in = fopen(hp, "rb");
        if (!in) { rc = 1; continue; }
        static unsigned char buf[1 << 20];
        unsigned long long off = 0;
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
            if (bm_fat_write_at(&f, off, buf, (unsigned)n)) { fprintf(stderr, "exfat_put: write %s\n", cp); rc = 1; break; }
            off += n;
        }
        fclose(in);
    }
    closedir(d);
    return rc;
}

int main(int argc, char **argv)
{
    if (argc < 4) { fprintf(stderr, "usage: exfat_put IMAGE NTH SRCDIR\n"); return 2; }
    sd_img = fopen(argv[1], "r+b");
    if (!sd_img || bm_fat_mount(atoi(argv[2]))) { fprintf(stderr, "exfat_put: cannot mount\n"); return 2; }
    int rc = put_dir(argv[3], "");
    bm_fat_invalidate();
    fclose(sd_img);
    return rc;
}
