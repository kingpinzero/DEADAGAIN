/* install.c - the setup's work: find the game in what the user picked, copy
 * its files (with the language chosen among the official ones on the CD),
 * apply the official 1.1 patch from P4DEATH1.ZIP if given, translate PRAY.EXE
 * into C (tools/recomp/recomp.c) and put the runtime next to it.
 * Nothing of the game travels with the setup: everything comes from the
 * user's own copy. */
#include "install.h"
#include "fsutil.h"
#include "cdimg.h"
#include "../tools/recomp/recomp.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>
#include <stdarg.h>
#include <SDL.h>
#ifndef _WIN32
#include <sys/stat.h>
#endif
#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#include <objbase.h>
#include <shobjidl.h>
#include <objidl.h>
#endif

#define STBI_ONLY_PNG
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#include "stb_image.h"

/* embedded by tools/bin2c.py (CMake, PFD_SETUP) */
#define BLOB(n) extern const unsigned char n[]; extern const size_t n##_size;
BLOB(sym_pray) BLOB(sym_pray11) BLOB(sym_pray11_map) BLOB(tcc_libtcc1) BLOB(icon_png)
#ifdef _WIN32
BLOB(tcc_msvcrt_def) BLOB(tcc_kernel32_def)
#endif

static const char LANG_LETTER[] = "EIFDS";
int setup_it;                       /* messages in Italian (main.c) */
#define TR(en, it) (setup_it ? (it) : (en))

/* ---------------------------------------------------------------- helpers */
static int write_blob(const char *path, const unsigned char *d, size_t n)
{
    FILE *f = u8fopen(path, "wb"); if (!f) return 0;
    int ok = fwrite(d, 1, n, f) == n; if (fclose(f)) ok = 0;
    return ok;
}
static unsigned char *read_all(const char *path, size_t *n)
{
    FILE *f = u8fopen(path, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET);
    if (l < 0 || l > 64 << 20) { fclose(f); return NULL; }
    unsigned char *b = malloc((size_t)l + 1);
    *n = fread(b, 1, (size_t)l, f); fclose(f);
    return b;
}
static int has_v11(const unsigned char *d, size_t n)
{
    static const char k[] = "Pray for Death V1.1";
    for (size_t o = 0; o + sizeof k - 1 <= n; o++) if (d[o] == 'P' && !memcmp(d + o, k, sizeof k - 1)) return 1;
    return 0;
}
static int is_le_exe(const unsigned char *d, size_t n)
{
    if (n < 0x40 || d[0] != 'M' || d[1] != 'Z') return 0;
    uint32_t o = d[0x3c] | d[0x3d] << 8 | d[0x3e] << 16 | (uint32_t)d[0x3f] << 24;
    return o + 2 < n && d[o] == 'L' && d[o + 1] == 'E';
}

/* ---------------------------------------------------------------- zip (P4DEATH1.ZIP) */
typedef struct { char name[64]; uint32_t off, csize, usize; int method; } zent;
static int zip_dir(const unsigned char *z, size_t n, zent *out, int max)
{
    if (n < 22) return 0;
    size_t e = n - 22;
    while (e > 0 && !(z[e] == 'P' && z[e + 1] == 'K' && z[e + 2] == 5 && z[e + 3] == 6)) e--;
    if (z[e] != 'P') return 0;
    uint32_t cnt = z[e + 10] | z[e + 11] << 8, cd = z[e + 16] | z[e + 17] << 8 | z[e + 18] << 16 | (uint32_t)z[e + 19] << 24;
    int k = 0;
    for (uint32_t i = 0, p = cd; i < cnt && k < max && p + 46 <= n; i++) {
        if (memcmp(z + p, "PK\1\2", 4)) break;
        zent *t = &out[k];
        t->method = z[p + 10] | z[p + 11] << 8;
        t->csize = z[p + 20] | z[p + 21] << 8 | z[p + 22] << 16 | (uint32_t)z[p + 23] << 24;
        t->usize = z[p + 24] | z[p + 25] << 8 | z[p + 26] << 16 | (uint32_t)z[p + 27] << 24;
        int nl = z[p + 28] | z[p + 29] << 8, xl = z[p + 30] | z[p + 31] << 8, cl = z[p + 32] | z[p + 33] << 8;
        t->off = z[p + 42] | z[p + 43] << 8 | z[p + 44] << 16 | (uint32_t)z[p + 45] << 24;
        snprintf(t->name, sizeof t->name, "%.*s", nl < 63 ? nl : 63, (const char *)z + p + 46);
        k++; p += 46 + (uint32_t)(nl + xl + cl);
    }
    return k;
}
static unsigned char *zip_get(const unsigned char *z, size_t n, const zent *t)
{
    uint32_t p = t->off;
    if (p + 30 > n || memcmp(z + p, "PK\3\4", 4)) return NULL;
    uint32_t data = p + 30 + (uint32_t)(z[p + 26] | z[p + 27] << 8) + (uint32_t)(z[p + 28] | z[p + 29] << 8);
    if (data + t->csize > n) return NULL;
    if (t->method == 0) { unsigned char *b = malloc(t->usize + 1); memcpy(b, z + data, t->usize); return b; }
    if (t->method == 8) {
        int len = 0;
        char *b = stbi_zlib_decode_noheader_malloc((const char *)z + data, (int)t->csize, &len);
        if (!b || (uint32_t)len != t->usize) { free(b); return NULL; }
        return (unsigned char *)b;
    }
    return NULL;
}
static const char *const PATCH_FILES[][2] = {
    { "Pa00001.001", "PRAY.EXE" },
    { "Pa00002.001", "CREDITS.INS" }, { "Pa00003.001", "CREDITS2.INS" }, { "Pa00004.001", "FLACK.INS" },
    { "Pa00005.001", "FLICK.INS" }, { "Pa00006.001", "FLOCK.INS" },
    { "Pe00001.001", "FINAL.INS" }, { "Pe00002.001", "JANFUN.INS" }, { "Pe00003.001", "MAEL.INS" },
    { "Pe00004.001", "PAIN.INS" }, { "Pe00005.001", "SCHEDE.INS" },
};
static const zent *zfind(const zent *e, int n, const char *name)
{
    for (int i = 0; i < n; i++) if (str_ieq(path_base(e[i].name), name)) return &e[i];
    return NULL;
}

int setup_check_patch(setup_t *s, char *err, size_t en)
{
    s->patch_ok = 0;
    if (!s->patch[0]) return 1;
    size_t n; unsigned char *z = read_all(s->patch, &n);
    if (!z) { snprintf(err, en, TR("cannot read %s", "impossibile leggere %s"), path_base(s->patch)); return 0; }
    zent e[64]; int k = zip_dir(z, n, e, 64);
    const zent *x = zfind(e, k, "Pa00001.001");
    unsigned char *exe = x ? zip_get(z, n, x) : NULL;
    int ok = exe && is_le_exe(exe, x->usize) && has_v11(exe, x->usize);
    free(exe); free(z);
    if (!ok) { snprintf(err, en, TR("%s is not the official 1.1 patch (P4DEATH1.ZIP)", "%s non \xc3\xa8 la patch ufficiale 1.1 (P4DEATH1.ZIP)"), path_base(s->patch)); return 0; }
    s->patch_ok = 1;
    return 1;
}

/* ---------------------------------------------------------------- detect */
typedef struct { char exe[1100]; char img[32][1100]; int rank[32]; int nimg; int depth; } scan_t;
/* GOG's cue sheets are .ins files, like the game's own texts: a cue is small text with FILE in it */
static int looks_like_cue(const char *path)
{
    if (u8size(path) > 16384) return 0;
    FILE *f = u8fopen(path, "rb"); if (!f) return 0;
    char b[512]; size_t n = fread(b, 1, sizeof b - 1, f); fclose(f); b[n] = 0;
    for (size_t i = 0; i < n; i++) if (!b[i] || ((unsigned char)b[i] < 9)) return 0;
    return strstr(b, "FILE") || strstr(b, "file");
}
static int img_rank(const char *name)
{
    const char *e = path_ext(name);
    if (str_ieq(e, ".cue") || str_ieq(e, ".mds")) return 3;
    if (str_ieq(e, ".ins")) return looks_like_cue(name) ? 3 : 0;
    if (str_ieq(e, ".iso") || str_ieq(e, ".mdf")) return 2;
    if (str_ieq(e, ".bin") || str_ieq(e, ".img") || str_ieq(e, ".gog")) return 1;
    return 0;
}
static void scan(scan_t *sc, const char *dir, int depth);
typedef struct { scan_t *sc; const char *dir; int depth; } scan_ctx;
static int scan_cb(const char *name, int is_dir, void *u)
{
    scan_ctx *c = u; char p[1100]; path_join(p, sizeof p, c->dir, name);
    if (is_dir) { if (c->depth < 4) scan(c->sc, p, c->depth + 1); return 0; }
    if (!c->sc->exe[0] && str_ieq(name, "PRAY.EXE")) snprintf(c->sc->exe, sizeof c->sc->exe, "%s", p);
    int r = img_rank(p);
    if (r && c->sc->nimg < 32) { snprintf(c->sc->img[c->sc->nimg], 1100, "%s", p); c->sc->rank[c->sc->nimg++] = r; }
    return 0;
}
static void scan(scan_t *sc, const char *dir, int depth) { scan_ctx c = { sc, dir, depth }; u8listdir(dir, scan_cb, &c); }

static int disc_ok(const char *path, setup_t *s, char *err, size_t en)
{
    cd_disc d; cd_file *f; char e2[300];
    if (!cd_open(&d, path, e2, sizeof e2)) { snprintf(err, en, "%s", e2); return 0; }
    int n = cd_list_root(&d, &f), pray = -1;
    for (int i = 0; i < n; i++) if (str_ieq(f[i].name, "PRAY.EXE")) pray = i;
    if (pray < 0) { cd_close(&d); free(f); snprintf(err, en, TR("%s is not a Pray for Death CD", "%s non \xc3\xa8 un CD di Pray for Death"), path_base(path)); return 0; }
    s->langs = 0;
    for (int l = 0; l < 5; l++) {
        char want[16]; snprintf(want, sizeof want, "ANUBI%c.INS", LANG_LETTER[l]);
        for (int i = 0; i < n; i++) if (str_ieq(f[i].name, want)) s->langs |= 1u << l;
    }
    if (!s->langs) s->langs = 1;      /* one language only: the plain files */
    if (!s->game_dir[0]) {
        /* version of the EXE on the CD */
        char tmp[1100]; path_join(tmp, sizeof tmp, s->dest[0] ? s->dest : ".", ".pfd-probe.exe");
        unsigned char *b = malloc(f[pray].size + 1); uint8_t sec[2048]; uint32_t left = f[pray].size, o = 0;
        for (uint32_t k = 0; left; k++) { if (!cd_read(&d, f[pray].lba + k, sec)) break; uint32_t m = left < 2048 ? left : 2048; memcpy(b + o, sec, m); o += m; left -= m; }
        s->exe_ver = has_v11(b, o) ? 11 : 10;
        free(b); (void)tmp;
    }
    snprintf(s->image, sizeof s->image, "%s", path);
    snprintf(s->image_kind, sizeof s->image_kind, "%s", d.kind);
    s->cd_bytes = cd_total_bytes(&d);
    cd_close(&d); free(f);
    return 1;
}

int setup_detect(setup_t *s, char *err, size_t en)
{
    s->game_dir[0] = s->image[0] = 0; s->exe_ver = 0; s->langs = 0;
    if (!s->src[0]) { snprintf(err, en, TR("choose the game", "scegli il gioco")); return 0; }
    if (u8isdir(s->src)) {
        scan_t sc; memset(&sc, 0, sizeof sc);
        scan(&sc, s->src, 0);
        if (sc.exe[0]) {
            size_t n; unsigned char *b = read_all(sc.exe, &n);
            if (b && is_le_exe(b, n)) { path_dir(s->game_dir, sizeof s->game_dir, sc.exe); s->exe_ver = has_v11(b, n) ? 11 : 10; }
            free(b);
        }
        /* the best image of the folder that is really the game's CD */
        char e2[300] = "";
        for (int r = 3; r >= 1 && !s->image[0]; r--)
            for (int i = 0; i < sc.nimg && !s->image[0]; i++)
                if (sc.rank[i] == r) disc_ok(sc.img[i], s, e2, sizeof e2);
        if (!s->image[0]) {
            if (s->game_dir[0]) snprintf(err, en, TR("PRAY.EXE found, but no image of the CD in that folder: the game needs it (music and some data)", "PRAY.EXE trovato, ma nella cartella non c'\xc3\xa8 l'immagine del CD: al gioco serve (musica e alcuni dati)"));
            else snprintf(err, en, TR("no Pray for Death files in this folder", "in questa cartella non ci sono file di Pray for Death"));
            return 0;
        }
        return 1;
    }
    if (!u8isfile(s->src)) { snprintf(err, en, TR("%s not found", "%s non trovato"), s->src); return 0; }
    return disc_ok(s->src, s, err, en);
}

void setup_game_exe(const setup_t *s, char *out, size_t n)
{
#ifdef _WIN32
    path_join(out, n, s->dest, "DeadAgain.exe");
#else
    path_join(out, n, s->dest, "DeadAgain");
#endif
}

/* ---------------------------------------------------------------- install */
typedef struct { setup_progress cb; void *u; float lo, hi; int64_t total, done; } prog_t;
static void say(prog_t *p, float f, const char *fmt, ...)
{
    char b[600]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    p->cb(f, b, p->u);
}
static void bytes_cb(int64_t n, void *u)
{
    prog_t *p = u; p->done += n;
    float f = p->total ? (float)p->done / (float)p->total : 1.0f; if (f > 1) f = 1;
    p->cb(p->lo + (p->hi - p->lo) * f, NULL, p->u);
}

static int skip_ours(const char *name)
{
    static const char *const ours[] = { "DeadAgain.exe", "DeadAgain", "PrayForDeath.exe", "SDL2.dll", "pfd.ini", "pfd-log.txt", "pfd-hd-log.txt", "LEGGIMI.txt", NULL };
    for (int i = 0; ours[i]; i++) if (str_ieq(name, ours[i])) return 1;
    return 0;
}
typedef struct { const char *from, *to; prog_t *p; int ok, n; int recursive; } copy_ctx;
static int copy_cb(const char *name, int is_dir, void *u);
static int copy_tree(const char *from, const char *to, prog_t *p, int recursive)
{
    copy_ctx c = { from, to, p, 1, 0, recursive };
    u8mkdirs(to);
    u8listdir(from, copy_cb, &c);
    return c.ok;
}
static int copy_cb(const char *name, int is_dir, void *u)
{
    copy_ctx *c = u; char a[1200], b[1200];
    path_join(a, sizeof a, c->from, name); path_join(b, sizeof b, c->to, name);
    if (is_dir) { if (c->recursive && !copy_tree(a, b, c->p, 1)) c->ok = 0; return !c->ok; }
    if (!c->recursive && skip_ours(name)) return 0;
    if (!u8copy(a, b, bytes_cb, c->p)) { c->ok = 0; return 1; }
    c->n++;
    return 0;
}
typedef struct { int64_t n; int recursive; } size_ctx;
static int size_cb_dir(const char *dir, size_ctx *c);
typedef struct { const char *dir; size_ctx *c; } sz2;
static int size_cb(const char *name, int is_dir, void *u)
{
    sz2 *s = u; char p[1200]; path_join(p, sizeof p, s->dir, name);
    if (is_dir) { if (s->c->recursive) size_cb_dir(p, s->c); }
    else if (s->c->recursive || !skip_ours(name)) { int64_t n = u8size(p); if (n > 0) s->c->n += n; }
    return 0;
}
static int size_cb_dir(const char *dir, size_ctx *c) { sz2 s = { dir, c }; u8listdir(dir, size_cb, &s); return 0; }
static int64_t tree_size(const char *dir, int recursive) { size_ctx c = { 0, recursive }; size_cb_dir(dir, &c); return c.n; }

static setup_progress g_cb; static void *g_u;
static void recomp_log(const char *line) { if (g_cb) g_cb(-1, line, g_u); }

#ifdef _WIN32
static void make_shortcut(const char *target, const char *workdir, const char *name)
{
    wchar_t desk[MAX_PATH];
    if (SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, desk) != S_OK) return;
    wchar_t wt[1200], ww[1200], wn[300], lnk[1600];
    MultiByteToWideChar(CP_UTF8, 0, target, -1, wt, 1200);
    MultiByteToWideChar(CP_UTF8, 0, workdir, -1, ww, 1200);
    MultiByteToWideChar(CP_UTF8, 0, name, -1, wn, 300);
    _snwprintf(lnk, 1600, L"%ls\\%ls.lnk", desk, wn);
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    IShellLinkW *sl = NULL;
    if (SUCCEEDED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&sl))) {
        sl->lpVtbl->SetPath(sl, wt);
        sl->lpVtbl->SetWorkingDirectory(sl, ww);
        sl->lpVtbl->SetDescription(sl, wn);
        IPersistFile *pf = NULL;
        if (SUCCEEDED(sl->lpVtbl->QueryInterface(sl, &IID_IPersistFile, (void **)&pf))) { pf->lpVtbl->Save(pf, lnk, TRUE); pf->lpVtbl->Release(pf); }
        sl->lpVtbl->Release(sl);
    }
    CoUninitialize();
}
#else
static void make_shortcut(const char *target, const char *workdir, const char *name)
{
    const char *home = getenv("HOME"); if (!home) return;
    char dir[1200], p[1300], icon[1200];
    snprintf(dir, sizeof dir, "%s/.local/share/applications", home); u8mkdirs(dir);
    snprintf(p, sizeof p, "%s/deadagain.desktop", dir);
    path_join(icon, sizeof icon, workdir, "deadagain.png");
    write_blob(icon, icon_png, icon_png_size);
    FILE *f = fopen(p, "w"); if (!f) return;
    fprintf(f, "[Desktop Entry]\nType=Application\nName=%s\nExec=\"%s\"\nPath=%s\nIcon=%s\nCategories=Game;\nTerminal=false\n", name, target, workdir, icon);
    fclose(f);
}
#endif

int setup_install(setup_t *s, setup_progress cb, void *u, char *err, size_t en)
{
    prog_t P = { cb, u, 0, 0, 0, 0 };
    g_cb = cb; g_u = u;
    char p[1300], q[1300];
    if (!u8mkdirs(s->dest)) { snprintf(err, en, TR("cannot create %s", "impossibile creare %s"), s->dest); return 0; }
    /* room: data ~150 MB, plus the image when copied */
    int64_t need = 160 << 20; if (s->copy_cd) need += s->cd_bytes;
    int64_t fs = u8free_space(s->dest);
    if (fs >= 0 && fs < need) { snprintf(err, en, TR("not enough space: %lld MB needed, %lld MB free", "spazio insufficiente: servono %lld MB, liberi %lld MB"), (long long)(need >> 20), (long long)(fs >> 20)); return 0; }

    /* 1: data files */
    cd_disc d; char e2[400];
    if (!cd_open(&d, s->image, e2, sizeof e2)) { snprintf(err, en, "%s", e2); return 0; }
    cd_file *f; int nf = cd_list_root(&d, &f);
    char L = LANG_LETTER[s->lang == LANG_IT_PROJECT ? LANG_EN : s->lang];
    if (s->game_dir[0]) {
        say(&P, 0.01f, TR("Copying the game from %s", "Copia del gioco da %s"), s->game_dir);
        P.lo = 0.01f; P.hi = 0.35f; P.total = tree_size(s->game_dir, 0); P.done = 0;
        if (!copy_tree(s->game_dir, s->dest, &P, 0)) { snprintf(err, en, TR("copying the game files failed", "copia dei file del gioco non riuscita")); cd_close(&d); free(f); return 0; }
    } else {
        say(&P, 0.01f, TR("Copying the game from the CD (%d files)", "Copia del gioco dal CD (%d file)"), nf);
        int64_t tot = 0; for (int i = 0; i < nf; i++) tot += f[i].size;
        int64_t done = 0;
        for (int i = 0; i < nf; i++) {
            const char *n = f[i].name; size_t l = strlen(n);
            if (str_ieq(n, "INSTALL.EXE") || str_ieq(n, "TM") || !l) continue;
            /* language variants (NAMEx.INS) are handled below */
            if (l > 5 && str_iends(n, ".INS") && strchr("DEFIS", toupper((unsigned char)n[l - 5]))) {
                char base[64]; snprintf(base, sizeof base, "%.*sD.INS", (int)(l - 5), n);
                int variant = 0; for (int k = 0; k < nf; k++) if (str_ieq(f[k].name, base)) variant = 1;
                if (variant) continue;
            }
            path_join(p, sizeof p, s->dest, n);
            if (!cd_extract(&d, &f[i], p)) { snprintf(err, en, TR("cannot extract %s", "impossibile estrarre %s"), n); cd_close(&d); free(f); return 0; }
            done += f[i].size;
            cb(0.01f + 0.34f * (float)done / (float)(tot ? tot : 1), NULL, u);
        }
    }
    /* language: NAME<L>.INS -> NAME.INS (from an installed English game keep its own,
       they may be the 1.1 ones) */
    if (!(s->game_dir[0] && L == 'E')) {
        int nl = 0;
        for (int i = 0; i < nf; i++) {
            const char *n = f[i].name; size_t l = strlen(n);
            if (l > 5 && str_iends(n, ".INS") && toupper((unsigned char)n[l - 5]) == L) {
                char base[64]; snprintf(base, sizeof base, "%.*sD.INS", (int)(l - 5), n);
                int variant = 0; for (int k = 0; k < nf; k++) if (str_ieq(f[k].name, base)) variant = 1;
                if (!variant) continue;
                char out[64]; snprintf(out, sizeof out, "%.*s.INS", (int)(l - 5), n);
                path_join(p, sizeof p, s->dest, out);
                if (!cd_extract(&d, &f[i], p)) { snprintf(err, en, TR("cannot extract %s", "impossibile estrarre %s"), n); cd_close(&d); free(f); return 0; }
                nl++;
            }
        }
        say(&P, 0.36f, TR("Texts: %d files in the chosen language", "Testi: %d file nella lingua scelta"), nl);
    }
    cd_close(&d); free(f);
    /* settings the original installer wrote */
    path_join(p, sizeof p, s->dest, "CONFIG.DAT");
    if (!u8isfile(p)) { static const unsigned char c[8] = { 4, 0, 0, 0, 4, 0, 0, 0 }; write_blob(p, c, 8); }
    path_join(p, sizeof p, s->dest, "SOUND.CFG");
    if (!u8isfile(p)) { static const unsigned char c[16] = { 0x16, 0xe0, 0, 0, 0x20, 2, 0, 0, 1, 0, 0, 0, 7, 0, 0, 0 }; write_blob(p, c, 16); }

    /* 2: patch 1.1 */
    if (s->patch_ok && s->exe_ver != 11) {
        size_t n; unsigned char *z = read_all(s->patch, &n);
        zent e[64]; int k = z ? zip_dir(z, n, e, 64) : 0;
        int english = s->lang == LANG_EN || s->lang == LANG_IT_PROJECT, done = 0;
        for (size_t i = 0; i < sizeof PATCH_FILES / sizeof *PATCH_FILES; i++) {
            if (i > 0 && !english) break;          /* its texts are English only */
            const zent *x = zfind(e, k, PATCH_FILES[i][0]);
            unsigned char *b = x ? zip_get(z, n, x) : NULL;
            if (!b) continue;
            path_join(p, sizeof p, s->dest, PATCH_FILES[i][1]);
            if (write_blob(p, b, x->usize)) done++;
            free(b);
        }
        free(z);
        say(&P, 0.38f, TR("Official patch 1.1 applied (%d files)", "Patch ufficiale 1.1 applicata (%d file)"), done);
    }

    /* 3: the CD image */
    {
        path_join(p, sizeof p, s->dest, "cd");
        cd_disc dd;
        if (!cd_open(&dd, s->image, e2, sizeof e2)) { snprintf(err, en, "%s", e2); return 0; }
        int copy = s->copy_cd || !cd_single_file(&dd);
        say(&P, 0.38f, copy ? TR("Copying the CD image (%lld MB)", "Copia dell'immagine del CD (%lld MB)") : TR("Using the CD image where it is", "Uso l'immagine del CD dov'\xc3\xa8"), (long long)(s->cd_bytes >> 20));
        P.lo = 0.38f; P.hi = 0.85f; P.total = s->cd_bytes; P.done = 0;
        int ok = cd_write_cue(&dd, p, copy, bytes_cb, &P, e2, sizeof e2);
        cd_close(&dd);
        if (!ok) { snprintf(err, en, "%s", e2); return 0; }
    }

    /* 4: translate PRAY.EXE */
    say(&P, 0.86f, TR("Translating PRAY.EXE into C", "Traduzione di PRAY.EXE in C"));
    char rc[1300], sym[1300], lib[1300];
    path_join(rc, sizeof rc, s->dest, "recomp"); u8mkdirs(rc);
    path_join(sym, sizeof sym, rc, "symbols"); u8mkdirs(sym);
    path_join(q, sizeof q, sym, "pray.sym"); write_blob(q, sym_pray, sym_pray_size);
    path_join(q, sizeof q, sym, "pray11.sym"); write_blob(q, sym_pray11, sym_pray11_size);
    path_join(q, sizeof q, sym, "pray11.map"); write_blob(q, sym_pray11_map, sym_pray11_map_size);
#ifdef _WIN32
    path_join(lib, sizeof lib, rc, "lib"); u8mkdirs(lib);
    path_join(q, sizeof q, lib, "msvcrt.def"); write_blob(q, tcc_msvcrt_def, tcc_msvcrt_def_size);
    path_join(q, sizeof q, lib, "kernel32.def"); write_blob(q, tcc_kernel32_def, tcc_kernel32_def_size);
#else
    snprintf(lib, sizeof lib, "%s", rc);
#endif
    path_join(q, sizeof q, lib, "libtcc1.a"); write_blob(q, tcc_libtcc1, tcc_libtcc1_size);
    path_join(p, sizeof p, s->dest, "PRAY.EXE");
    char re[400];
    int nfn = pfd_recomp(p, rc, sym, recomp_log, re, sizeof re);
    if (!nfn) { snprintf(err, en, TR("translating PRAY.EXE: %s", "traduzione di PRAY.EXE: %s"), re); return 0; }
    say(&P, 0.93f, TR("%d functions translated", "%d funzioni tradotte"), nfn);

    /* 5: the runtime: everything in "files" next to the setup */
    char from[1200]; exe_dir(from, sizeof from);
    path_join(q, sizeof q, from, "files");
    P.lo = 0.93f; P.hi = 0.98f; P.total = tree_size(q, 1); P.done = 0;
    if (!copy_tree(q, s->dest, &P, 1)) { snprintf(err, en, TR("copying the program files from %s failed", "copia dei file del programma da %s non riuscita"), q); return 0; }
#ifdef _WIN32
    path_join(p, sizeof p, from, "SDL2.dll"); path_join(q, sizeof q, s->dest, "SDL2.dll");
    if (u8isfile(p)) u8copy(p, q, NULL, NULL);
#else
    { char exe[1300]; setup_game_exe(s, exe, sizeof exe); chmod(exe, 0755); }
#endif

    /* 6: settings */
    path_join(p, sizeof p, s->dest, "pfd.ini");
    if (!u8isfile(p)) {
        FILE *ini = u8fopen(p, "wb");
        if (ini) {
            fprintf(ini, "# written by the setup\ngame_texts = %d\npatch_1_1_texts = %d\n",
                    s->lang == LANG_IT_PROJECT ? 1 : 0, (s->lang == LANG_EN || s->lang == LANG_IT_PROJECT) ? 1 : 0);
            fclose(ini);
        }
    }
    if (s->shortcut) {
        char exe[1300]; setup_game_exe(s, exe, sizeof exe);
        make_shortcut(exe, s->dest, "Pray for Death Dead Again");
    }
    say(&P, 1.0f, TR("Done: have fun!", "Fatto: buon divertimento!"));
    return 1;
}
