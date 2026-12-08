/* cdimg.c - CD images for the setup (see cdimg.h) */
#include "cdimg.h"
#include "fsutil.h"
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#ifdef _WIN32
#define strncasecmp _strnicmp
#else
#include <strings.h>
#endif

#ifdef _WIN32
#define fseek64 _fseeki64
#else
#define fseek64 fseeko
#endif

static void seterr(char *err, size_t en, const char *msg, const char *p) { snprintf(err, en, msg, p ? path_base(p) : ""); }

/* ---------------------------------------------------------------- cue */
static int parse_cue(cd_disc *d, const char *path, char *err, size_t en)
{
    FILE *f = u8fopen(path, "rb");
    if (!f) { seterr(err, en, "cannot open %s", path); return 0; }
    char dir[1100]; path_dir(dir, sizeof dir, path);
    char line[1200]; int cur = -1;
    while (fgets(line, sizeof line, f)) {
        char *s = line; while (isspace((unsigned char)*s)) s++;
        if (!strncmp(s, "\xef\xbb\xbf", 3)) s += 3;
        if (!strncasecmp(s, "FILE", 4)) {
            char *q = strchr(s, '"'), name[1000];
            if (q) { char *e = strchr(q + 1, '"'); if (!e) continue; snprintf(name, sizeof name, "%.*s", (int)(e - q - 1), q + 1); }
            else { if (sscanf(s + 4, " %999s", name) != 1) continue; }
            if (d->nfiles >= 16) break;
            /* relative to the cue; GOG and others sometimes give only the name */
            if (name[0] == '/' || (name[0] && name[1] == ':')) snprintf(d->files[d->nfiles], sizeof d->files[0], "%s", name);
            else path_join(d->files[d->nfiles], sizeof d->files[0], dir, name);
            if (!u8isfile(d->files[d->nfiles])) {                       /* try the name alone, case-insensitive */
                char alt[1100]; path_join(alt, sizeof alt, dir, path_base(name));
                if (u8isfile(alt)) snprintf(d->files[d->nfiles], sizeof d->files[0], "%s", alt);
            }
            cur = d->nfiles++;
        } else if (!strncasecmp(s, "TRACK", 5)) {
            int n; char mode[32];
            if (sscanf(s + 5, "%d %31s", &n, mode) != 2 || n < 1 || n > 99 || cur < 0) continue;
            cd_track *t = &d->t[n - 1]; memset(t, 0, sizeof *t);
            t->file = cur; t->audio = !strncasecmp(mode, "AUDIO", 5);
            t->ssize = strstr(mode, "2048") ? 2048 : strstr(mode, "2448") ? 2448 : 2352;
            if (n > d->nt) d->nt = n;
        } else if (!strncasecmp(s, "INDEX 01", 8) && d->nt) {
            int m, sec, fr;
            if (sscanf(s + 8, "%d:%d:%d", &m, &sec, &fr) == 3) {
                cd_track *t = &d->t[d->nt - 1];
                t->index1 = (uint32_t)(m * 4500 + sec * 75 + fr);
                t->offset = (int64_t)t->index1 * t->ssize;
            }
        }
    }
    fclose(f);
    if (!d->nt || !d->nfiles) { seterr(err, en, "%s is not a cue sheet", path); return 0; }
    for (int i = 0; i < d->nfiles; i++) if (!u8isfile(d->files[i])) { seterr(err, en, "%s: the image file it names is missing", path); return 0; }
    snprintf(d->kind, sizeof d->kind, "CUE");
    return 1;
}

/* ---------------------------------------------------------------- mds (Alcohol 120%) */
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static int parse_mds(cd_disc *d, const char *mds, char *err, size_t en)
{
    int64_t n = u8size(mds);
    if (n < 0x60 || n > 1 << 20) { seterr(err, en, "%s: unexpected size", mds); return 0; }
    uint8_t *b = malloc((size_t)n); FILE *f = u8fopen(mds, "rb");
    if (!f || fread(b, 1, (size_t)n, f) != (size_t)n) { if (f) fclose(f); free(b); seterr(err, en, "cannot read %s", mds); return 0; }
    fclose(f);
    if (memcmp(b, "MEDIA DESCRIPTOR", 16)) { free(b); seterr(err, en, "%s is not an MDS file", mds); return 0; }
    uint32_t so = le32(b + 0x50);
    if (so + 24 > n) { free(b); seterr(err, en, "%s: damaged", mds); return 0; }
    int blocks = b[so + 10]; uint32_t to = le32(b + so + 20);
    /* image file: same name with .mdf */
    char mdf[1100]; snprintf(mdf, sizeof mdf, "%s", mds); strcpy(mdf + strlen(mdf) - 4, ".mdf");
    if (!u8isfile(mdf)) { strcpy(mdf + strlen(mdf) - 4, ".MDF"); }
    if (!u8isfile(mdf)) { free(b); seterr(err, en, "the .mdf next to %s is missing", mds); return 0; }
    snprintf(d->files[0], sizeof d->files[0], "%s", mdf); d->nfiles = 1;
    for (int i = 0; i < blocks && to + (uint32_t)(i + 1) * 80 <= n; i++) {
        const uint8_t *t = b + to + i * 80;
        int point = t[4];
        if (point < 1 || point > 99) continue;
        cd_track *ct = &d->t[point - 1]; memset(ct, 0, sizeof *ct);
        ct->file = 0; ct->audio = t[0] == 0xa9;
        ct->ssize = le16(t + 0x10);
        ct->index1 = le32(t + 0x24);
        ct->offset = (int64_t)le32(t + 0x28) | (int64_t)le32(t + 0x2c) << 32;
        if (point > d->nt) d->nt = point;
    }
    free(b);
    if (!d->nt) { seterr(err, en, "%s: no tracks", mds); return 0; }
    snprintf(d->kind, sizeof d->kind, "MDF");
    return 1;
}

/* ---------------------------------------------------------------- open */
static int find_pvd(cd_disc *d)
{
    static const int lay[][2] = { { 2352, 16 }, { 2048, 0 }, { 2352, 24 }, { 2448, 16 }, { 2448, 24 } };
    const cd_track *t = &d->t[0];
    for (int k = 0; k < 5; k++) {
        if (t->ssize && lay[k][0] != t->ssize && k) continue;
        d->dss = lay[k][0]; d->duoff = lay[k][1];
        d->dbase = t->offset;   /* sector 0 of the data track */
        uint8_t pvd[2048];
        if (cd_read(d, 16, pvd) && pvd[0] == 1 && !memcmp(pvd + 1, "CD001", 5)) return 1;
    }
    /* last chance: any layout */
    for (int k = 0; k < 5; k++) {
        d->dss = lay[k][0]; d->duoff = lay[k][1]; d->dbase = t->offset;
        uint8_t pvd[2048];
        if (cd_read(d, 16, pvd) && pvd[0] == 1 && !memcmp(pvd + 1, "CD001", 5)) return 1;
    }
    return 0;
}

int cd_open(cd_disc *d, const char *path, char *err, size_t en)
{
    memset(d, 0, sizeof *d);
    const char *ext = path_ext(path);
    char alt[1100];
    int ok = 0;
    if (str_ieq(ext, ".cue") || str_ieq(ext, ".ins")) ok = parse_cue(d, path, err, en);
    else if (str_ieq(ext, ".mds")) ok = parse_mds(d, path, err, en);
    else if (str_ieq(ext, ".mdf")) {
        snprintf(alt, sizeof alt, "%s", path); strcpy(alt + strlen(alt) - 4, ".mds");
        if (!u8isfile(alt)) strcpy(alt + strlen(alt) - 4, ".MDS");
        ok = u8isfile(alt) ? parse_mds(d, alt, err, en) : 0;
        if (!ok && !u8isfile(alt)) goto raw;
    } else {
        /* .bin / .img / .gog / .iso: a cue sheet next to it wins */
        const char *cues[] = { ".cue", ".CUE", ".ins", ".INS", NULL };
        for (int i = 0; cues[i]; i++) {
            snprintf(alt, sizeof alt, "%.*s%s", (int)(strlen(path) - strlen(ext)), path, cues[i]);
            if (u8isfile(alt) && parse_cue(d, alt, err, en)) { ok = 1; break; }
            memset(d, 0, sizeof *d);
        }
        if (!ok) {
        raw:
            memset(d, 0, sizeof *d);
            snprintf(d->files[0], sizeof d->files[0], "%s", path); d->nfiles = 1;
            d->nt = 1; d->t[0].ssize = str_ieq(ext, ".iso") ? 2048 : 2352;
            snprintf(d->kind, sizeof d->kind, str_ieq(ext, ".iso") ? "ISO" : "BIN");
            ok = 1;
        }
    }
    if (!ok) return 0;
    /* sizes of the tracks that come before others in the same file are implicit */
    d->df = u8fopen(d->files[d->t[0].file], "rb");
    if (!d->df) { seterr(err, en, "cannot open %s", d->files[d->t[0].file]); return 0; }
    if (!find_pvd(d)) {
        /* an .iso with raw sectors, or the other way round */
        seterr(err, en, "%s: no data track with an ISO9660 file system", d->files[d->t[0].file]);
        fclose(d->df); d->df = NULL; return 0;
    }
    if (d->t[0].ssize != d->dss) d->t[0].ssize = d->dss;
    for (int i = 0; i < d->nt; i++) if (!d->t[i].ssize) d->t[i].ssize = d->dss;
    if (str_ieq(d->kind, "ISO") || str_ieq(d->kind, "BIN")) snprintf(d->kind, sizeof d->kind, d->dss == 2048 ? "ISO" : "BIN");
    return 1;
}
void cd_close(cd_disc *d) { if (d->df) fclose(d->df); d->df = NULL; }

int cd_read(cd_disc *d, uint32_t lba, uint8_t *buf)
{
    if (!d->df) return 0;
    if (fseek64(d->df, d->dbase + (int64_t)lba * d->dss + d->duoff, SEEK_SET)) return 0;
    return fread(buf, 1, 2048, d->df) == 2048;
}

int cd_list_root(cd_disc *d, cd_file **out)
{
    uint8_t s[2048];
    *out = NULL;
    if (!cd_read(d, 16, s)) return 0;
    uint32_t lba = le32(s + 156 + 2), size = le32(s + 156 + 10);
    if (size > 4 << 20) return 0;
    int n = 0, cap = 0; cd_file *v = NULL;
    for (uint32_t k = 0; k < (size + 2047) / 2048; k++) {
        if (!cd_read(d, lba + k, s)) break;
        for (int o = 0; o < 2048;) {
            int l = s[o];
            if (!l || o + l > 2048) break;
            int nl = s[o + 32], fl = s[o + 25];
            if (!(fl & 2) && nl && !(nl == 1 && s[o + 33] <= 1)) {
                if (n == cap) { cap = cap ? cap * 2 : 256; v = realloc(v, (size_t)cap * sizeof *v); }
                cd_file *f = &v[n++];
                int m = 0;
                for (int i = 0; i < nl && m < 63; i++) { char c = (char)s[o + 33 + i]; if (c == ';') break; f->name[m++] = c; }
                f->name[m] = 0;
                if (m && f->name[m - 1] == '.') f->name[m - 1] = 0;      /* "TM." */
                f->lba = le32(s + o + 2); f->size = le32(s + o + 10);
            }
            o += l;
        }
    }
    *out = v;
    return n;
}

int cd_extract(cd_disc *d, const cd_file *f, const char *to)
{
    FILE *o = u8fopen(to, "wb"); if (!o) return 0;
    uint8_t s[2048]; uint32_t left = f->size;
    for (uint32_t k = 0; left; k++) {
        if (!cd_read(d, f->lba + k, s)) { fclose(o); return 0; }
        uint32_t n = left < 2048 ? left : 2048;
        if (fwrite(s, 1, n, o) != n) { fclose(o); return 0; }
        left -= n;
    }
    return fclose(o) == 0;
}

int cd_single_file(const cd_disc *d)
{
    if (d->nfiles != 1) return 0;
    for (int i = 0; i < d->nt; i++) if (d->t[i].ssize != 2352 && !(d->nt == 1 && d->t[i].ssize == 2048)) return 0;
    /* MDS offsets must be plain sector multiples */
    for (int i = 0; i < d->nt; i++) if (d->t[i].offset != (int64_t)d->t[i].index1 * d->t[i].ssize) return 0;
    return 1;
}
int64_t cd_total_bytes(const cd_disc *d)
{
    int64_t s = 0;
    for (int i = 0; i < d->nfiles; i++) { int64_t n = u8size(d->files[i]); if (n > 0) s += n; }
    return s;
}

static void msf(char *out, uint32_t lba) { sprintf(out, "%02u:%02u:%02u", lba / 4500, lba / 75 % 60, lba % 75); }

int cd_write_cue(cd_disc *d, const char *dir, int copy, void (*progress)(int64_t, void *), void *u, char *err, size_t en)
{
    char cue[1200], bin[1200];
    if (!u8mkdirs(dir)) { seterr(err, en, "cannot create %s", dir); return 0; }
    path_join(cue, sizeof cue, dir, "pray4death.cue");
    path_join(bin, sizeof bin, dir, "pray4death.bin");
    uint32_t start[100];
    const char *img;
    if (cd_single_file(d) && !copy) {
        img = d->files[0];
        for (int i = 0; i < d->nt; i++) start[i] = d->t[i].index1;
    } else {
        /* one raw 2352-byte image: files in order, subchannel data dropped */
        FILE *o = u8fopen(bin, "wb");
        if (!o) { seterr(err, en, "cannot write %s", bin); return 0; }
        static uint8_t buf[2448 * 64];
        uint32_t written = 0;   /* sectors */
        for (int fi = 0; fi < d->nfiles; fi++) {
            /* the tracks of this file, and their sector size */
            int ss = 2352;
            for (int i = 0; i < d->nt; i++) if (d->t[i].file == fi) { ss = d->t[i].ssize; break; }
            uint32_t file_first = written;
            for (int i = 0; i < d->nt; i++) if (d->t[i].file == fi) start[i] = file_first + (uint32_t)(d->t[i].offset / ss);
            FILE *in = u8fopen(d->files[fi], "rb");
            if (!in) { fclose(o); seterr(err, en, "cannot open %s", d->files[fi]); return 0; }
            size_t n;
            while ((n = fread(buf, 1, (size_t)ss * 64, in)) > 0) {
                size_t secs = n / (size_t)ss;
                for (size_t k = 0; k < secs; k++) {
                    uint8_t out[2352];
                    if (ss == 2048) {   /* a cooked data track: make raw MODE1 sectors (headers and EDC are not checked) */
                        memset(out, 0, sizeof out); memset(out + 1, 0xff, 10); out[15] = 1;
                        memcpy(out + 16, buf + k * ss, 2048);
                    } else memcpy(out, buf + k * ss, 2352);
                    if (fwrite(out, 1, 2352, o) != 2352) { fclose(in); fclose(o); seterr(err, en, "cannot write %s (disk full?)", bin); return 0; }
                    written++;
                }
                if (progress) progress((int64_t)n, u);
            }
            fclose(in);
        }
        if (fclose(o)) { seterr(err, en, "cannot write %s (disk full?)", bin); return 0; }
        img = "pray4death.bin";
    }
    FILE *c = u8fopen(cue, "wb");
    if (!c) { seterr(err, en, "cannot write %s", cue); return 0; }
    fprintf(c, "FILE \"%s\" BINARY\n", img);
    for (int i = 0; i < d->nt; i++) {
        char m[16]; msf(m, start[i]);
        int iso = d->nt == 1 && d->t[i].ssize == 2048 && img != (const char *)"pray4death.bin" && cd_single_file(d) && !copy;
        fprintf(c, "  TRACK %02d %s\n    INDEX 01 %s\n", i + 1, d->t[i].audio ? "AUDIO" : iso ? "MODE1/2048" : "MODE1/2352", m);
    }
    fclose(c);
    return 1;
}
