/* lang.c - the game's texts in another language.
 *
 * The texts the game shows in words (the taunts before a fight, the fighter
 * cards, the endings, the hints and cheats) live in the .INS files: 16 offsets,
 * then the texts separated by '*', each made of 80-byte lines (the characters
 * NOT-ed, a NOT-ed '\n', zero padding). With "Game texts" set to Italiano and
 * lang/it.txt in the game folder (or next to the executable), every .INS the
 * game opens is rebuilt in memory with the translated texts:
 *
 *     [ANUBI.INS 6]          text 6 of ANUBI.INS (counting from 0)
 *     Fossi un nobile,
 *     potresti chiedere
 *     l'immortalità!
 *                            a blank line ends the text
 * Lines starting with # are comments. The file is UTF-8; accented letters go to
 * the code page 437 characters the game's font has. A text that isn't in the
 * file stays as it is. The file is read again when it changes, so it can be
 * edited while playing: a text shows the change the next time the game loads it. */
#include "runtime.h"
#include "settings.h"
#include <SDL.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

typedef struct { char file[16]; int idx; char *lines; int nlines; } block_t;   /* lines: 80 bytes each, NUL-padded cp437 */
static block_t *blocks; static int nblocks;
static char loaded_path[1100]; static long long loaded_mtime = -1;
typedef struct { char file[16]; uint8_t *data; uint32_t size; } built_t;
static built_t built[32]; static int nbuilt;
int lang_blocks;   /* for the menu: texts in the file (0 = no file) */

/* UTF-8 -> the font's code page 437 (the accented letters it has) */
static int to_cp437(const char *s, char *out, int max)
{
    static const struct { unsigned cp; const char *to; } map[] = {
        { 0xe0, "\x85" }, { 0xe8, "\x8a" }, { 0xe9, "\x82" }, { 0xec, "\x8d" }, { 0xf2, "\x95" }, { 0xf9, "\x97" },
        { 0xe1, "\xa0" }, { 0xed, "\xa1" }, { 0xf3, "\xa2" }, { 0xfa, "\xa3" }, { 0xf1, "\xa4" }, { 0xd1, "\xa5" },
        { 0xfc, "\x81" }, { 0xe7, "\x87" }, { 0xea, "\x88" }, { 0xeb, "\x89" }, { 0xe2, "\x83" }, { 0xe4, "\x84" },
        { 0xef, "\x8b" }, { 0xee, "\x8c" }, { 0xf4, "\x93" }, { 0xf6, "\x94" }, { 0xfb, "\x96" }, { 0xbf, "\xa8" }, { 0xa1, "\xad" },
        { 0xc0, "A'" }, { 0xc8, "E'" }, { 0xc9, "E'" }, { 0xcc, "I'" }, { 0xd2, "O'" }, { 0xd9, "U'" }, { 0xc7, "C" },
        { 0x2018, "'" }, { 0x2019, "'" }, { 0x201c, "\"" }, { 0x201d, "\"" }, { 0x2026, "..." }, { 0x2013, "-" }, { 0x2014, "-" },
    };
    int n = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p && n < max) {
        unsigned cp = *p++;
        if (cp >= 0xc0) {
            int more = cp >= 0xf0 ? 3 : cp >= 0xe0 ? 2 : 1;
            cp &= 0x3f >> more;
            while (more-- && (*p & 0xc0) == 0x80) cp = cp << 6 | (*p++ & 0x3f);
        }
        if (cp < 0x80) { out[n++] = (char)cp; continue; }
        const char *to = "?";
        for (size_t i = 0; i < sizeof map / sizeof *map; i++) if (map[i].cp == cp) { to = map[i].to; break; }
        while (*to && n < max) out[n++] = *to++;
    }
    return n;
}

static void find_file(char *out, size_t n)
{
    char *base = SDL_GetBasePath();
    const char *dirs[2] = { game_dir, base };
    out[0] = 0;
    for (int i = 0; i < 2; i++) {
        if (!dirs[i]) continue;
        size_t l = strlen(dirs[i]);
        snprintf(out, n, "%s%slang/it.txt", dirs[i], l && (dirs[i][l - 1] == '/' || dirs[i][l - 1] == '\\') ? "" : "/");
        struct stat st;
        if (!stat(out, &st)) break;
        out[0] = 0;
    }
    SDL_free(base);
}

static void load(void)
{
    char path[1100]; find_file(path, sizeof path);
    struct stat st;
    long long mt = path[0] && !stat(path, &st) ? (long long)st.st_mtime * 1000 + (long long)st.st_size % 1000 : -2;
    if (mt == loaded_mtime && !strcmp(path, loaded_path)) return;
    snprintf(loaded_path, sizeof loaded_path, "%s", path); loaded_mtime = mt;
    /* old texts and built files are let go (an open handle may still read one) */
    blocks = NULL; nblocks = 0; nbuilt = 0; lang_blocks = 0;
    FILE *f = path[0] ? fopen(path, "rb") : NULL;
    if (!f) return;
    int cap = 0; block_t *cur = NULL; char line[512];
    while (fgets(line, sizeof line, f)) {
        size_t l = strlen(line);
        while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;
        if (l >= 3 && (unsigned char)line[0] == 0xef && (unsigned char)line[1] == 0xbb && (unsigned char)line[2] == 0xbf) memmove(line, line + 3, (l -= 3) + 1);
        char name[64]; int idx;
        if (line[0] == '[' && sscanf(line, "[%63s %d]", name, &idx) == 2) {
            if (nblocks == cap) { cap = cap ? cap * 2 : 256; blocks = realloc(blocks, cap * sizeof *blocks); }
            cur = &blocks[nblocks++];
            memset(cur, 0, sizeof *cur);
            snprintf(cur->file, sizeof cur->file, "%s", name); cur->idx = idx;
            continue;
        }
        if (!cur || line[0] == '#') continue;
        /* keep blank lines inside a text (the cheats have them); the ones at
         * the end are dropped below */
        while (l && line[l - 1] == ' ') line[--l] = 0;
        cur->lines = realloc(cur->lines, (size_t)(cur->nlines + 1) * 80);
        char *o = cur->lines + cur->nlines * 80;
        memset(o, 0, 80);
        to_cp437(line, o, 78);
        cur->nlines++;
    }
    fclose(f);
    for (int i = 0; i < nblocks; i++) while (blocks[i].nlines && !blocks[i].lines[(blocks[i].nlines - 1) * 80]) blocks[i].nlines--;
    lang_blocks = nblocks;
    fprintf(stderr, "lang: %d texts from %s\n", nblocks, path);
}

static uint8_t *read_all(const char *path, uint32_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *d = malloc(n > 0 ? (size_t)n : 1);
    if (n <= 0 || fread(d, 1, (size_t)n, f) != (size_t)n) { free(d); fclose(f); return NULL; }
    fclose(f); *size = (uint32_t)n;
    return d;
}

/* the .INS rebuilt with the translated texts, or NULL to read the file as it is */
int lang_ins(const char *dosname, const char *hostpath, const uint8_t **data, uint32_t *size)
{
    if (cfg.lang != 1) return 0;
    const char *b = strrchr(dosname, '\\'), *s = strrchr(dosname, '/');
    if (s > b) b = s;
    b = b ? b + 1 : dosname;
    if (b[0] && b[1] == ':') b += 2;
    size_t bl = strlen(b);
    if (bl < 5 || strcasecmp(b + bl - 4, ".INS")) return 0;
    load();
    int any = 0;
    for (int i = 0; i < nblocks && !any; i++) any = !strcasecmp(blocks[i].file, b);
    if (!any) return 0;
    static int last_patch = -1;
    if (last_patch != cfg.patch11) { nbuilt = 0; last_patch = cfg.patch11; }
    for (int i = 0; i < nbuilt; i++) if (!strcasecmp(built[i].file, b)) { *data = built[i].data; *size = built[i].size; return 1; }

    /* the text of the 1.1 patch when it is there (patch11.c), else the game's */
    int patch11_file(const char *, const uint8_t **, uint32_t *);
    const uint8_t *pd; uint32_t n; uint8_t *src;
    if (patch11_file(dosname, &pd, &n)) { src = malloc(n); memcpy(src, pd, n); }
    else src = read_all(hostpath, &n);
    if (!src || n < 0xa0) { free(src); return 0; }
    /* the texts, split at '*' */
    int cnt = 1;
    for (uint32_t k = 0xa0; k < n; k++) cnt += src[k] == '*';
    uint32_t *st = malloc(sizeof *st * (cnt + 1)); int e = 0; st[e++] = 0xa0;
    for (uint32_t k = 0xa0; k < n; k++) if (src[k] == '*') st[e++] = k + 1;
    st[e] = n + 1;
    uint8_t *out = malloc(n + 64u * 80u * (unsigned)nblocks + 1024);
    uint32_t o = 0xa0, offs[16] = { 0 };
    memcpy(out, src, 0xa0);
    for (int t = 0; t < cnt; t++) {
        if (t) out[o++] = '*';
        if (t < 16) offs[t] = o - 0xa0;
        const block_t *bk = NULL;
        for (int i = 0; i < nblocks; i++) if (blocks[i].idx == t && !strcasecmp(blocks[i].file, b)) bk = &blocks[i];
        if (!bk) { uint32_t len = st[t + 1] - 1 - st[t]; memcpy(out + o, src + st[t], len); o += len; continue; }
        for (int L = 0; L < bk->nlines; L++) {
            const char *ln = bk->lines + L * 80; int k = 0;
            uint8_t *slot = out + o; memset(slot, 0, 80);
            for (; k < 79 && ln[k]; k++) slot[k] = (uint8_t)~ln[k];
            slot[k] = (uint8_t)~'\n';
            o += 80;
        }
    }
    for (int t = 0; t < 16; t++) memcpy(out + t * 4, &offs[t], 4);
    free(src); free(st);
    if (nbuilt < 32) { snprintf(built[nbuilt].file, sizeof built[nbuilt].file, "%s", b); built[nbuilt].data = out; built[nbuilt].size = o; nbuilt++; }
    *data = out; *size = o;
    return 1;
}

/* for the menu: is the translation there? */
int lang_available(void) { load(); return lang_blocks; }
