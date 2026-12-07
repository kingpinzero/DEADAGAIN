/* patch11.c - the improvements of the official 1.1 patch, taken from the patch
 * itself.
 *
 * The recompilation is made from PRAY.EXE 1.0. The 1.1 patch (P4DEATH1.ZIP,
 * Light Shock / Virgin, July 1996) replaces whole files: a rebuilt PRAY.EXE and
 * the English texts (grammar fixes, Cthulhu, a date in Maelstrom's card, the
 * credits). Its PRAY.EXE can't be used (the recompiled code is the 1.0 one),
 * but its texts can: when the patch is found in a folder "patch" (the zip, or
 * the files extracted from it), the game reads those .INS files instead of its
 * own, and the one name the new PRAY.EXE fixes ("Glory of Rah") is fixed in
 * memory. Nothing of the patch is distributed with this project: each player
 * uses their own copy. The patch's files have the same texts in the same
 * order, so the translations (lang.c) still apply on top of them.
 *
 * Where: patch/ next to PRAY.EXE, one or two folders up, or next to the
 * executable. F1 > System > "1.1 patch texts" turns it off. */
#include "runtime.h"
#include "cpu.h"
#include "settings.h"
#include <SDL.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>

char *stbi_zlib_decode_noheader_malloc(const char *buffer, int len, int *outlen);   /* hd.c */

/* the patch's file names (from its PATCH.EXE) */
static const struct { const char *ins, *file; } files[] = {
    { "CREDITS.INS", "PA00002.001" }, { "CREDITS2.INS", "PA00003.001" }, { "FLACK.INS", "PA00004.001" },
    { "FLICK.INS", "PA00005.001" }, { "FLOCK.INS", "PA00006.001" }, { "FINAL.INS", "PE00001.001" },
    { "JANFUN.INS", "PE00002.001" }, { "MAEL.INS", "PE00003.001" }, { "PAIN.INS", "PE00004.001" },
    { "SCHEDE.INS", "PE00005.001" },
};
#define NF (int)(sizeof files / sizeof *files)
static uint8_t *data[NF]; static uint32_t size[NF];
static int searched, found;
static char where[1100];

static uint8_t *read_all(const char *p, uint32_t *n)
{
    FILE *f = fopen(p, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *d = l > 0 ? malloc((size_t)l) : NULL;
    if (d && fread(d, 1, (size_t)l, f) != (size_t)l) { free(d); d = NULL; }
    fclose(f); if (d) *n = (uint32_t)l;
    return d;
}

/* the files out of a zip (stored or deflated) */
static int from_zip(const char *path)
{
    uint32_t n; uint8_t *z = read_all(path, &n);
    if (!z || n < 22) { free(z); return 0; }
    int got = 0;
    for (uint32_t e = n - 22; e + 1 > 0 && e + 66000 > n; e--) {
        if (memcmp(z + e, "PK\5\6", 4)) continue;
        uint16_t cnt; uint32_t cd; memcpy(&cnt, z + e + 10, 2); memcpy(&cd, z + e + 16, 4);
        for (int i = 0; i < cnt && cd + 46 <= n && !memcmp(z + cd, "PK\1\2", 4); i++) {
            uint16_t meth, nl, xl, cl; uint32_t cs, us, lo;
            memcpy(&meth, z + cd + 10, 2); memcpy(&cs, z + cd + 20, 4); memcpy(&us, z + cd + 24, 4);
            memcpy(&nl, z + cd + 28, 2); memcpy(&xl, z + cd + 30, 2); memcpy(&cl, z + cd + 32, 2); memcpy(&lo, z + cd + 42, 4);
            char name[64]; int k = nl < 63 ? nl : 63; memcpy(name, z + cd + 46, (size_t)k); name[k] = 0;
            cd += 46u + nl + xl + cl;
            int f = -1; for (int j = 0; j < NF; j++) if (!strcasecmp(name, files[j].file)) f = j;
            if (f < 0 || data[f] || lo + 30 > n) continue;
            uint16_t lnl, lxl; memcpy(&lnl, z + lo + 26, 2); memcpy(&lxl, z + lo + 28, 2);
            uint32_t at = lo + 30u + lnl + lxl;
            if (at + cs > n) continue;
            if (meth == 0) { data[f] = malloc(cs ? cs : 1); memcpy(data[f], z + at, cs); size[f] = cs; got++; }
            else if (meth == 8) {
                int ol = 0; char *o = stbi_zlib_decode_noheader_malloc((const char *)z + at, (int)cs, &ol);
                if (o && (uint32_t)ol == us) { data[f] = (uint8_t *)o; size[f] = (uint32_t)ol; got++; } else free(o);
            }
        }
        break;
    }
    free(z);
    return got;
}

static int from_dir(const char *dir)
{
    DIR *d = opendir(dir); if (!d) return 0;
    struct dirent *e; int got = 0;
    while ((e = readdir(d))) {
        char p[1300]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        size_t l = strlen(e->d_name);
        if (l > 4 && !strcasecmp(e->d_name + l - 4, ".zip")) { got += from_zip(p); continue; }
        for (int j = 0; j < NF; j++) if (!data[j] && !strcasecmp(e->d_name, files[j].file)) { data[j] = read_all(p, &size[j]); got += data[j] != NULL; }
    }
    closedir(d);
    return got;
}

static void search(void)
{
    if (searched) return;
    searched = 1;
    char *base = SDL_GetBasePath();
    char c[6][1100];
    snprintf(c[0], sizeof c[0], "%s/patch", game_dir);
    snprintf(c[1], sizeof c[1], "%s/../patch", game_dir);
    snprintf(c[2], sizeof c[2], "%s/../../patch", game_dir);
    snprintf(c[3], sizeof c[3], "%spatch", base ? base : "./");
    snprintf(c[4], sizeof c[4], "%s../patch", base ? base : "./");
    snprintf(c[5], sizeof c[5], "%s../../patch", base ? base : "./");
    SDL_free(base);
    for (int i = 0; i < 6 && found < NF; i++) {
        int g = from_dir(c[i]);
        if (g && !where[0]) snprintf(where, sizeof where, "%s", c[i]);
        found += g;
    }
    /* only a patch that looks right: the files are .INS (16 offsets, then texts) */
    for (int j = 0; j < NF; j++) if (data[j] && size[j] < 0xa0) { free(data[j]); data[j] = NULL; found--; }
    if (found) fprintf(stderr, "patch 1.1: %d text files from %s\n", found, where);
}

int patch11_available(void) { search(); return found; }

/* the 1.1 version of a game file, if the patch has it and it is on */
int patch11_file(const char *dosname, const uint8_t **d, uint32_t *n)
{
    if (!cfg.patch11) return 0;
    search();
    if (!found) return 0;
    const char *b = strrchr(dosname, '\\'), *s = strrchr(dosname, '/');
    if (s > b) b = s;
    b = b ? b + 1 : dosname;
    if (b[0] && b[1] == ':') b += 2;
    for (int j = 0; j < NF; j++) if (data[j] && !strcasecmp(b, files[j].ins)) { *d = data[j]; *n = size[j]; return 1; }
    return 0;
}

/* "Glory of Rah" -> "Glory of Ra", as in the 1.1 PRAY.EXE (a move name) */
void patch11_fix_names(void)
{
    static uint32_t at; static int looked;
    if (!looked) {
        looked = 1;
        for (uint32_t a = 0x90000; a < 0xb4000; a++)
            if (!memcmp(MEM + A(a), "Glory of Rah", 13)) { at = a + 11; break; }
    }
    if (at) MEM[A(at)] = cfg.patch11 && patch11_available() ? 0 : 'h';
}
