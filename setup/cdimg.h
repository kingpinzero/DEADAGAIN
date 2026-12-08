/* cdimg.h - CD images for the setup: CUE/BIN (one or more files), GOG .ins/.gog,
 * ISO, a lone BIN/IMG, MDF/MDS. Reads the data track (ISO9660 root) and writes
 * the single-file cue sheet the game uses (runtime/cdaudio.c). */
#pragma once
#include <stdint.h>
#include <stdio.h>

typedef struct {
    int file;            /* index in files[] */
    int ssize;           /* bytes per sector in the file: 2048, 2352, 2448 */
    int audio;
    uint32_t index1;     /* first sector, relative to the start of its file */
    int64_t offset;      /* byte offset of index1 in the file (MDS gives it) */
} cd_track;

typedef struct {
    char files[16][1100]; int nfiles;
    cd_track t[100]; int nt;                 /* t[0] = track 1 */
    char kind[16];                           /* "CUE", "ISO", "MDF", "BIN" */
    FILE *df; int64_t dbase; int dss, duoff; /* data track: file, offset of sector 0, sector size, user data offset */
} cd_disc;

typedef struct { char name[64]; uint32_t lba, size; } cd_file;

int cd_open(cd_disc *d, const char *path, char *err, size_t en);
void cd_close(cd_disc *d);
int cd_read(cd_disc *d, uint32_t lba, uint8_t *buf);           /* 2048 bytes of user data */
int cd_list_root(cd_disc *d, cd_file **out);                     /* malloc'd array, count */
int cd_extract(cd_disc *d, const cd_file *f, const char *to);
/* true if the image can be used where it is (one file, 2048 or 2352 bytes per sector) */
int cd_single_file(const cd_disc *d);
int64_t cd_total_bytes(const cd_disc *d);
/* writes <dir>/pray4death.cue; copy: also writes <dir>/pray4death.bin (always done when
 * the image is not a single usable file) */
int cd_write_cue(cd_disc *d, const char *dir, int copy, void (*progress)(int64_t, void *), void *u, char *err, size_t en);
