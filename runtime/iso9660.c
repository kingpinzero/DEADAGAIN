/* iso9660.c - read-only access to the data track of the CD image (drive D:). */
#include "runtime.h"
#include "iso9660.h"
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>

static FILE *img;
static uint32_t sector_size = 2048, data_off;   /* raw 2352 (MODE1) or cooked 2048 */
static uint32_t root_lba, root_size;
int iso_ok;

int iso_read_sector(uint32_t lba, uint8_t *buf)
{
    if (!img) return 0;
    if (fseek(img, (long)lba * sector_size + data_off, SEEK_SET)) return 0;
    return fread(buf, 1, 2048, img) == 2048;
}

int iso_open_image(const char *path, int raw)
{
    img = fopen(path, "rb");
    if (!img) return 0;
    sector_size = raw ? 2352 : 2048; data_off = raw ? 16 : 0;
    uint8_t pvd[2048];
    if (!iso_read_sector(16, pvd) || memcmp(pvd + 1, "CD001", 5)) {
        /* try the other layout */
        sector_size = raw ? 2048 : 2352; data_off = raw ? 0 : 16;
        if (!iso_read_sector(16, pvd) || memcmp(pvd + 1, "CD001", 5)) { fclose(img); img = 0; return 0; }
    }
    root_lba = pvd[156 + 2] | pvd[156 + 3] << 8 | pvd[156 + 4] << 16 | (uint32_t)pvd[156 + 5] << 24;
    root_size = pvd[156 + 10] | pvd[156 + 11] << 8 | pvd[156 + 12] << 16 | (uint32_t)pvd[156 + 13] << 24;
    iso_ok = 1;
    fprintf(stderr, "CD data track mounted as D: (%s, %u-byte sectors)\n", path, sector_size);
    return 1;
}

/* iterate a directory: calls cb for each entry; stops when cb returns nonzero */
static int iso_dir_iter(uint32_t lba, uint32_t size, int (*cb)(iso_entry_t *, void *), void *u)
{
    uint8_t buf[2048];
    for (uint32_t off = 0; off < size; off += 2048) {
        if (!iso_read_sector(lba + off / 2048, buf)) return 0;
        for (uint32_t p = 0; p < 2048;) {
            uint8_t len = buf[p];
            if (!len) break;
            iso_entry_t e;
            e.lba = buf[p + 2] | buf[p + 3] << 8 | buf[p + 4] << 16 | (uint32_t)buf[p + 5] << 24;
            e.size = buf[p + 10] | buf[p + 11] << 8 | buf[p + 12] << 16 | (uint32_t)buf[p + 13] << 24;
            e.dir = (buf[p + 25] & 2) != 0;
            int nl = buf[p + 32];
            if (nl == 1 && (buf[p + 33] == 0 || buf[p + 33] == 1)) { p += len; continue; }
            int k = 0;
            for (int i = 0; i < nl && k < 63; i++) { char c = (char)buf[p + 33 + i]; if (c == ';') break; e.name[k++] = (char)toupper((unsigned char)c); }
            if (k && e.name[k - 1] == '.') k--;
            e.name[k] = 0;
            if (cb(&e, u)) return 1;
            p += len;
        }
    }
    return 0;
}

typedef struct { const char *want; iso_entry_t found; } find_ctx;
static int match_cb(iso_entry_t *e, void *u) { find_ctx *c = u; if (!strcasecmp(e->name, c->want)) { c->found = *e; return 1; } return 0; }

int iso_lookup(const char *path, iso_entry_t *out)
{
    if (!iso_ok) return 0;
    iso_entry_t cur = { "", root_lba, root_size, 1 };
    char p[512]; snprintf(p, sizeof p, "%s", path);
    for (char *c = p; *c; c++) if (*c == '\\') *c = '/';
    char *s = p; if (s[0] && s[1] == ':') s += 2;
    char *tok = strtok(s, "/");
    while (tok) {
        if (!strcmp(tok, ".")) { tok = strtok(0, "/"); continue; }
        find_ctx c = { tok };
        if (!cur.dir || !iso_dir_iter(cur.lba, cur.size, match_cb, &c)) return 0;
        cur = c.found;
        tok = strtok(0, "/");
    }
    *out = cur;
    return 1;
}

typedef struct { int index, n; iso_entry_t *out; int (*match)(const char *); } list_ctx;
static int list_cb(iso_entry_t *e, void *u)
{
    list_ctx *c = u;
    if (!c->match(e->name)) return 0;
    if (c->n++ == c->index) { *c->out = *e; return 1; }
    return 0;
}
int iso_dir_entry(const iso_entry_t *dir, int index, int (*match)(const char *), iso_entry_t *out)
{
    list_ctx c = { index, 0, out, match };
    return iso_dir_iter(dir->lba, dir->size, list_cb, &c);
}

uint32_t iso_pread(const iso_entry_t *f, uint32_t pos, uint8_t *dst, uint32_t n)
{
    if (pos >= f->size) return 0;
    if (n > f->size - pos) n = f->size - pos;
    uint8_t buf[2048]; uint32_t done = 0;
    while (done < n) {
        uint32_t p = pos + done, sec = p / 2048, o = p % 2048;
        if (!iso_read_sector(f->lba + sec, buf)) break;
        uint32_t k = 2048 - o; if (k > n - done) k = n - done;
        memcpy(dst + done, buf + o, k); done += k;
    }
    return done;
}
