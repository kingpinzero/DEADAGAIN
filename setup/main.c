/* main.c - DeadAgain-Setup: the window. Pick the game (a CD image or a folder,
 * also by dragging it onto the window), where to install it, the language and
 * the official 1.1 patch; then install (install.c) and play.
 * Drawn with SDL's renderer and stb_truetype, in the style of the game's own
 * settings menu (runtime/menu.c). */
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "install.h"
#include "fsutil.h"
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#endif

#define BLOB(n) extern const unsigned char n[]; extern const size_t n##_size;
BLOB(font_body) BLOB(font_gothic) BLOB(icon_png)
extern unsigned char *stbi_load_from_memory(const unsigned char *, int, int *, int *, int *, int);
extern void stbi_image_free(void *);

static SDL_Window *win; static SDL_Renderer *ren;
static int W = 960, H = 620;

/* ---------------------------------------------------------------- texts */
static int IT;
#define TR(en, it) (IT ? (it) : (en))
static const char *lang_name(int l)
{
    static const char *n[] = { "English", "Italiano", "Fran\xc3\xa7" "ais", "Deutsch", "Espa\xc3\xb1ol", NULL };
    if (l == LANG_IT_PROJECT) return TR("Italiano (the project's translation)", "Italiano (traduzione del progetto)");
    return n[l];
}

/* ---------------------------------------------------------------- fonts */
typedef struct { SDL_Texture *tex; stbtt_bakedchar ch[224]; float size; int ascent; } font_t;
static font_t fonts[8]; static int nfonts;
static font_t *font(const unsigned char *ttf, float size)
{
    for (int i = 0; i < nfonts; i++) if (fonts[i].size == size && fonts[i].tex && SDL_GetTextureUserData(fonts[i].tex) == ttf) return &fonts[i];
    if (nfonts == 8) return &fonts[0];
    font_t *f = &fonts[nfonts++];
    int aw = 1024, ah = size > 40 ? 1024 : 512;
    unsigned char *bmp = calloc(1, (size_t)aw * ah);
    stbtt_BakeFontBitmap(ttf, 0, size, bmp, aw, ah, 32, 224, f->ch);
    stbtt_fontinfo fi; stbtt_InitFont(&fi, ttf, 0);
    int a, d, g; stbtt_GetFontVMetrics(&fi, &a, &d, &g);
    f->ascent = (int)(a * stbtt_ScaleForPixelHeight(&fi, size));
    uint32_t *rgba = malloc((size_t)aw * ah * 4);
    for (int i = 0; i < aw * ah; i++) rgba[i] = 0x00ffffffu | (uint32_t)bmp[i] << 24;
    f->tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, aw, ah);
    SDL_UpdateTexture(f->tex, NULL, rgba, aw * 4);
    SDL_SetTextureBlendMode(f->tex, SDL_BLENDMODE_BLEND);
    SDL_SetTextureUserData(f->tex, (void *)ttf);
    f->size = size;
    free(bmp); free(rgba);
    return f;
}
static int next_cp(const char **s)
{
    const unsigned char *p = (const unsigned char *)*s; int c = *p++;
    if (c >= 0xc0 && c < 0xe0 && (*p & 0xc0) == 0x80) c = (c & 0x1f) << 6 | (*p++ & 0x3f);
    else if (c >= 0xe0 && c < 0xf0) { c = '?'; while ((*p & 0xc0) == 0x80) p++; }
    else if (c >= 0xf0) { c = '?'; while ((*p & 0xc0) == 0x80) p++; }
    *s = (const char *)p;
    return c;
}
static float text_w(font_t *f, const char *s)
{
    float x = 0, y = 0; stbtt_aligned_quad q;
    while (*s) { int c = next_cp(&s); if (c < 32 || c > 255) c = '?'; stbtt_GetBakedQuad(f->ch, 1024, 1024, c - 32, &x, &y, &q, 1); }
    return x;
}
static void text(font_t *f, float x, float y, const char *s, SDL_Color col)
{
    SDL_SetTextureColorMod(f->tex, col.r, col.g, col.b); SDL_SetTextureAlphaMod(f->tex, col.a);
    float ah = f->size > 40 ? 1024 : 512;
    float cx = x, cy = y + f->ascent;
    while (*s) {
        int c = next_cp(&s); if (c < 32 || c > 255) c = '?';
        stbtt_aligned_quad q; stbtt_GetBakedQuad(f->ch, 1024, (int)ah, c - 32, &cx, &cy, &q, 1);
        SDL_Rect src = { (int)(q.s0 * 1024), (int)(q.t0 * ah), (int)((q.s1 - q.s0) * 1024 + 0.5f), (int)((q.t1 - q.t0) * ah + 0.5f) };
        SDL_Rect dst = { (int)q.x0, (int)q.y0, (int)(q.x1 - q.x0 + 0.5f), (int)(q.y1 - q.y0 + 0.5f) };
        SDL_RenderCopy(ren, f->tex, &src, &dst);
    }
}
/* text clipped to a width, with "..." in the middle (paths) */
static void text_fit(font_t *f, float x, float y, float w, const char *s, SDL_Color col)
{
    if (text_w(f, s) <= w) { text(f, x, y, s, col); return; }
    char b[1200]; size_t n = strlen(s), keep = n;
    while (keep > 8) {
        keep -= 2;
        size_t h = keep / 3;
        snprintf(b, sizeof b, "%.*s...%s", (int)h, s, s + n - (keep - h));
        if (text_w(f, b) <= w) break;
    }
    text(f, x, y, b, col);
}
static void text_wrap(font_t *f, float x, float y, float w, const char *s, SDL_Color col, float lh)
{
    char line[600] = ""; const char *p = s;
    while (*p) {
        const char *e = p; while (*e && *e != ' ') e++;
        char trial[700]; snprintf(trial, sizeof trial, "%s%s%.*s", line, line[0] ? " " : "", (int)(e - p), p);
        if (line[0] && text_w(f, trial) > w) { text(f, x, y, line, col); y += lh; snprintf(line, sizeof line, "%.*s", (int)(e - p), p); }
        else snprintf(line, sizeof line, "%s", trial);
        p = *e ? e + 1 : e;
    }
    if (line[0]) text(f, x, y, line, col);
}

/* ---------------------------------------------------------------- colours, shapes */
static const SDL_Color BONE = { 214, 200, 166, 255 }, BONE_D = { 150, 135, 118, 255 }, RED = { 225, 62, 40, 255 },
                       BLOOD = { 130, 18, 12, 255 }, OKC = { 170, 210, 140, 255 }, ERRC = { 255, 110, 90, 255 };
static void fill(int x, int y, int w, int h, SDL_Color c) { SDL_SetRenderDrawColor(ren, c.r, c.g, c.b, c.a); SDL_Rect r = { x, y, w, h }; SDL_RenderFillRect(ren, &r); }
static void frame(int x, int y, int w, int h, SDL_Color c, int t) { fill(x, y, w, t, c); fill(x, y + h - t, w, t, c); fill(x, y, t, h, c); fill(x + w - t, y, t, h, c); }

static SDL_Texture *bg;
static void make_background(void)
{
    /* charred dark red, embers at the bottom, a vignette; procedural */
    uint32_t *px = malloc((size_t)W * H * 4);
    unsigned seed = 1234;
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        seed = seed * 1103515245u + 12345u;
        float n = (float)((seed >> 16) & 255) / 255.0f;
        float fy = (float)y / H, fx = (float)x / W;
        float v = 1.0f - 0.85f * ((fx - 0.5f) * (fx - 0.5f) * 1.6f + (fy - 0.45f) * (fy - 0.45f) * 1.2f);
        float ember = fy > 0.75f ? (fy - 0.75f) * 4.0f : 0;
        float r = (22 + 18 * fy) * v + ember * 70 * (0.6f + 0.4f * sinf(fx * 23.0f + n)) + n * 6;
        float g = (6 + 4 * fy) * v + ember * 18 + n * 2, b = (6 + 3 * fy) * v + n * 2;
        px[y * W + x] = 0xff000000u | (uint32_t)(r > 255 ? 255 : r) << 16 | (uint32_t)g << 8 | (uint32_t)b;
    }
    bg = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, W, H);
    SDL_UpdateTexture(bg, NULL, px, W * 4);
    free(px);
}

/* ---------------------------------------------------------------- widgets */
static int mx, my, clicked;
static int hit(int x, int y, int w, int h) { return mx >= x && mx < x + w && my >= y && my < y + h; }
static int button(int x, int y, int w, int h, const char *label, int enabled, int big)
{
    int over = enabled && hit(x, y, w, h);
    fill(x, y, w, h, over ? (SDL_Color){ 110, 18, 14, 255 } : enabled ? (SDL_Color){ 60, 12, 10, 255 } : (SDL_Color){ 35, 22, 20, 255 });
    frame(x, y, w, h, enabled ? BONE : BONE_D, big ? 2 : 1);
    font_t *f = big ? font(font_gothic, 34) : font(font_body, 19);
    float tw = text_w(f, label);
    text(f, x + (w - tw) / 2, y + (h - f->size) / 2 - (big ? 2 : 1), label, enabled ? BONE : BONE_D);
    return over && clicked;
}
static void field(int x, int y, int w, int h, const char *value, const char *placeholder)
{
    fill(x, y, w, h, (SDL_Color){ 12, 6, 6, 220 });
    frame(x, y, w, h, BONE_D, 1);
    font_t *f = font(font_body, 18);
    if (value && value[0]) text_fit(f, x + 10, y + (h - 18) / 2 - 1, w - 20, value, BONE);
    else text_fit(f, x + 10, y + (h - 18) / 2 - 1, w - 20, placeholder, (SDL_Color){ 120, 105, 95, 255 });
}
static int checkbox(int x, int y, const char *label, int *v, int enabled)
{
    font_t *f = font(font_body, 18);
    int w = 22 + 10 + (int)text_w(f, label);
    int over = enabled && hit(x, y, w, 22);
    fill(x, y, 22, 22, (SDL_Color){ 12, 6, 6, 255 }); frame(x, y, 22, 22, enabled ? BONE : BONE_D, 1);
    if (*v) fill(x + 5, y + 5, 12, 12, enabled ? RED : BONE_D);
    text(f, x + 32, y + 1, label, enabled ? (over ? (SDL_Color){ 240, 228, 200, 255 } : BONE) : BONE_D);
    if (over && clicked) { *v = !*v; return 1; }
    return 0;
}
static void header(int x, int y, const char *num, const char *label)
{
    font_t *g = font(font_gothic, 28);
    text(g, x, y, num, RED);
    text(g, x + 30, y, label, BONE);
}

/* ---------------------------------------------------------------- dialogs */
static int pick(char *out, size_t n, int folder, const char *title, int zip)
{
#ifdef _WIN32
    wchar_t buf[1200] = L"", wt[200];
    MultiByteToWideChar(CP_UTF8, 0, title, -1, wt, 200);
    if (folder) {
        CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        BROWSEINFOW bi = { 0 }; bi.lpszTitle = wt; bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        PIDLIST_ABSOLUTE id = SHBrowseForFolderW(&bi);
        int ok = id && SHGetPathFromIDListW(id, buf);
        if (id) CoTaskMemFree(id);
        CoUninitialize();
        if (!ok) return 0;
    } else {
        OPENFILENAMEW o = { 0 }; o.lStructSize = sizeof o; o.lpstrFile = buf; o.nMaxFile = 1200; o.lpstrTitle = wt;
        o.lpstrFilter = zip ? L"P4DEATH1.ZIP\0*.zip\0\0" : L"CD image (cue, iso, bin, mdf, mds, ins, gog)\0*.cue;*.iso;*.bin;*.img;*.mdf;*.mds;*.ins;*.gog\0All files\0*.*\0\0";
        o.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetOpenFileNameW(&o)) return 0;
    }
    WideCharToMultiByte(CP_UTF8, 0, buf, -1, out, (int)n, NULL, NULL);
    return 1;
#else
    char cmd[600]; FILE *p = NULL;
    const char *filt = zip ? "*.zip *.ZIP" : "*.cue *.CUE *.iso *.ISO *.bin *.BIN *.img *.mdf *.MDF *.mds *.MDS *.ins *.gog";
    if (system("command -v zenity >/dev/null 2>&1") == 0) {
        snprintf(cmd, sizeof cmd, "zenity --file-selection %s --title=\"%s\" %s%s%s 2>/dev/null", folder ? "--directory" : "", title,
                 folder ? "" : "--file-filter=\"", folder ? "" : filt, folder ? "" : "\"");
        p = popen(cmd, "r");
    } else if (system("command -v kdialog >/dev/null 2>&1") == 0) {
        snprintf(cmd, sizeof cmd, folder ? "kdialog --getexistingdirectory ~ --title \"%s\" 2>/dev/null" : "kdialog --getopenfilename ~ \"%s\" --title \"%s\" 2>/dev/null",
                 folder ? title : filt, title);
        p = popen(cmd, "r");
    }
    if (!p) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "Dead Again", TR("Drag the file or the folder onto the setup window.", "Trascina il file o la cartella sulla finestra del setup."), win);
        return 0;
    }
    char line[1200] = "";
    if (!fgets(line, sizeof line, p)) line[0] = 0;
    pclose(p);
    line[strcspn(line, "\r\n")] = 0;
    if (!line[0]) return 0;
    snprintf(out, n, "%s", line);
    return 1;
#endif
}

/* ---------------------------------------------------------------- state */
static setup_t S;
static char src_info[600], src_err[600], patch_info[400];
static int src_ok;
enum { ST_EDIT, ST_RUN, ST_DONE, ST_FAIL };
static int state = ST_EDIT;
static SDL_mutex *mtx; static float progress; static char lastline[600], fail_msg[700];
static int langs_avail[LANG_COUNT], lang_list[LANG_COUNT], nlang;

static void refresh_langs(void)
{
    nlang = 0;
    for (int l = 0; l < LANG_COUNT; l++) {
        int ok = l == LANG_IT_PROJECT ? 1 : (S.langs >> l) & 1;
        if (!src_ok && l != LANG_EN && l != LANG_IT_PROJECT) ok = 0;
        langs_avail[l] = ok;
        if (ok) lang_list[nlang++] = l;
    }
    if (!langs_avail[S.lang]) S.lang = IT && langs_avail[LANG_IT] ? LANG_IT : LANG_EN;
}
static void set_source(const char *p)
{
    snprintf(S.src, sizeof S.src, "%s", p);
    char err[600] = "";
    src_ok = setup_detect(&S, err, sizeof err);
    src_err[0] = src_info[0] = 0;
    if (!src_ok) { snprintf(src_err, sizeof src_err, "%s", err); refresh_langs(); return; }
    char langs[64] = ""; static const char *ab[] = { "EN", "IT", "FR", "DE", "ES" };
    for (int l = 0; l < 5; l++) if ((S.langs >> l) & 1) { strcat(langs, langs[0] ? " " : ""); strcat(langs, ab[l]); }
    snprintf(src_info, sizeof src_info, TR("Found: %s%sCD image %s (%lld MB)  -  PRAY.EXE %s  -  official texts: %s",
                                          "Trovato: %s%simmagine del CD %s (%lld MB)  -  PRAY.EXE %s  -  testi ufficiali: %s"),
             S.game_dir[0] ? TR("installed game, ", "gioco installato, ") : "", "", S.image_kind, (long long)(S.cd_bytes >> 20),
             S.exe_ver == 11 ? "1.1" : "1.0", langs);
    if (S.lang == LANG_EN && IT && (S.langs >> LANG_IT) & 1) S.lang = LANG_IT;
    refresh_langs();
}
static void set_patch(const char *p)
{
    snprintf(S.patch, sizeof S.patch, "%s", p);
    char err[400] = "";
    patch_info[0] = 0;
    if (!setup_check_patch(&S, err, sizeof err)) { snprintf(patch_info, sizeof patch_info, "%s", err); S.patch[0] = 0; }
}
static void on_drop(const char *p)
{
    if (str_iends(p, ".zip")) set_patch(p); else set_source(p);
}

static void progress_cb(float f, const char *line, void *u)
{
    (void)u;
    SDL_LockMutex(mtx);
    if (f >= 0) progress = f;
    if (line) { snprintf(lastline, sizeof lastline, "%s", line); fprintf(stderr, "setup: %s\n", line); }
    SDL_UnlockMutex(mtx);
}
static int install_thread(void *u)
{
    (void)u;
    char err[700] = "";
    int ok = setup_install(&S, progress_cb, NULL, err, sizeof err);
    SDL_LockMutex(mtx);
    if (ok) state = ST_DONE; else { state = ST_FAIL; snprintf(fail_msg, sizeof fail_msg, "%s", err); }
    SDL_UnlockMutex(mtx);
    return 0;
}

static void play(void)
{
    char exe[1300]; setup_game_exe(&S, exe, sizeof exe);
#ifdef _WIN32
    wchar_t we[1300], wd[1300];
    MultiByteToWideChar(CP_UTF8, 0, exe, -1, we, 1300); MultiByteToWideChar(CP_UTF8, 0, S.dest, -1, wd, 1300);
    ShellExecuteW(NULL, L"open", we, NULL, wd, SW_SHOWNORMAL);
#else
    char cmd[2800]; snprintf(cmd, sizeof cmd, "cd \"%s\" && \"%s\" >/dev/null 2>&1 &", S.dest, exe);
    if (system(cmd)) {}
#endif
}

/* ---------------------------------------------------------------- frame */
static int draw(void)
{
    int quit = 0;
    SDL_RenderCopy(ren, bg, NULL, NULL);
    frame(14, 14, W - 28, H - 28, BONE, 2);
    frame(20, 20, W - 40, H - 40, BLOOD, 1);
    font_t *title = font(font_gothic, 54), *body = font(font_body, 18), *small = font(font_body, 16);
    const char *t1 = "Pray for Death"; const char *t2 = "Dead Again";
    float w1 = text_w(title, t1), w2 = text_w(title, t2);
    float tx = (W - (w1 + 22 + w2)) / 2;
    text(title, tx + 3, 30 + 3, t1, (SDL_Color){ 0, 0, 0, 160 });
    text(title, tx, 30, t1, RED);
    text(title, tx + w1 + 22, 30, t2, BONE);
    const char *sub = TR("installation", "installazione");
    text(small, (W - text_w(small, sub)) / 2, 96, sub, BONE_D);

    int edit = state == ST_EDIT, x0 = 50, fw = W - 100;
    /* 1: the game */
    header(x0, 124, "1", TR("Your copy of the game", "La tua copia del gioco"));
    field(x0, 162, fw - 330, 36, S.src, TR("drag here the CD image (ISO, BIN/CUE, MDF/MDS) or the game folder (GOG, Steam)",
                                           "trascina qui l'immagine del CD (ISO, BIN/CUE, MDF/MDS) o la cartella del gioco (GOG, Steam)"));
    char p[1200];
    if (button(x0 + fw - 320, 162, 155, 36, TR("CD image...", "Immagine CD..."), edit, 0) && pick(p, sizeof p, 0, TR("CD image of Pray for Death", "Immagine del CD di Pray for Death"), 0)) set_source(p);
    if (button(x0 + fw - 155, 162, 155, 36, TR("Folder...", "Cartella..."), edit, 0) && pick(p, sizeof p, 1, TR("Folder of the game", "Cartella del gioco"), 0)) set_source(p);
    if (src_err[0]) text_fit(body, x0 + 2, 205, fw, src_err, ERRC);
    else if (src_info[0]) text_fit(body, x0 + 2, 205, fw, src_info, OKC);

    /* 2: destination */
    header(x0, 240, "2", TR("Where to install it", "Dove installarlo"));
    field(x0, 278, fw - 170, 36, S.dest, "");
    if (button(x0 + fw - 155, 278, 155, 36, TR("Change...", "Cambia..."), edit, 0) && pick(p, sizeof p, 1, TR("Install into", "Installa in"), 0)) {
        /* a new subfolder unless it is already one of ours or empty-looking */
        if (!str_iends(p, "Dead Again")) path_join(S.dest, sizeof S.dest, p, "Pray for Death Dead Again"); else snprintf(S.dest, sizeof S.dest, "%s", p);
    }

    /* 3: options */
    header(x0, 330, "3", TR("Options", "Opzioni"));
    text(body, x0, 372, TR("Game texts", "Testi del gioco"), BONE);
    {
        int lx = x0 + 230, lw = 420;
        fill(lx, 366, lw, 32, (SDL_Color){ 12, 6, 6, 220 }); frame(lx, 366, lw, 32, BONE_D, 1);
        const char *ln = lang_name(S.lang);
        text(body, lx + (lw - text_w(body, ln)) / 2, 371, ln, BONE);
        int cur = 0; for (int i = 0; i < nlang; i++) if (lang_list[i] == S.lang) cur = i;
        if (button(lx - 40, 366, 32, 32, "<", edit && nlang > 1, 0)) S.lang = lang_list[(cur + nlang - 1) % nlang];
        if (button(lx + lw + 8, 366, 32, 32, ">", edit && nlang > 1, 0)) S.lang = lang_list[(cur + 1) % nlang];
    }
    text(body, x0, 416, TR("Official patch 1.1", "Patch ufficiale 1.1"), BONE);
    if (src_ok && S.exe_ver == 11) text(body, x0 + 230, 416, TR("already in your copy", "gi\xc3\xa0 presente nella tua copia"), OKC);
    else {
        field(x0 + 230, 408, fw - 230 - 300, 34, S.patch, TR("optional: P4DEATH1.ZIP", "facoltativa: P4DEATH1.ZIP"));
        if (button(x0 + fw - 290, 408, 150, 34, TR("Choose...", "Scegli..."), edit, 0) && pick(p, sizeof p, 0, "P4DEATH1.ZIP", 1)) set_patch(p);
        if (button(x0 + fw - 130, 408, 130, 34, TR("None", "Nessuna"), edit && S.patch[0], 0)) { S.patch[0] = 0; S.patch_ok = 0; patch_info[0] = 0; }
        if (patch_info[0]) text_fit(small, x0 + 230, 446, fw - 230, patch_info, ERRC);
        else if (S.patch_ok && S.lang != LANG_EN && S.lang != LANG_IT_PROJECT)
            text_fit(small, x0 + 230, 446, fw - 230, TR("its corrected texts are English only: the program is updated, the texts stay in the chosen language",
                                                         "i suoi testi corretti sono solo in inglese: si aggiorna il programma, i testi restano nella lingua scelta"), BONE_D);
    }
    checkbox(x0, 472, TR("Copy the CD image into the game folder (recommended)", "Copia l'immagine del CD nella cartella del gioco (consigliato)"), &S.copy_cd, edit);
    checkbox(x0 + 560, 472, TR("Desktop shortcut", "Collegamento sul desktop"), &S.shortcut, edit);

    /* bottom */
    int by = H - 100;
    if (state == ST_EDIT) {
        if (button(W / 2 - 150, by, 300, 56, TR("Install", "Installa"), src_ok && S.dest[0], 1)) {
            state = ST_RUN; progress = 0; lastline[0] = 0;
            SDL_DetachThread(SDL_CreateThread(install_thread, "install", NULL));
        }
    } else {
        SDL_LockMutex(mtx);
        float pr = progress; char line[600]; snprintf(line, sizeof line, "%s", state == ST_FAIL ? fail_msg : lastline);
        int st = state;
        SDL_UnlockMutex(mtx);
        fill(x0, by, fw, 16, (SDL_Color){ 12, 6, 6, 255 });
        fill(x0, by, (int)(fw * pr), 16, st == ST_FAIL ? (SDL_Color){ 120, 40, 30, 255 } : (SDL_Color){ 170, 26, 18, 255 });
        frame(x0, by, fw, 16, BONE_D, 1);
        text_wrap(body, x0, by + 24, fw - 330, line, st == ST_FAIL ? ERRC : st == ST_DONE ? OKC : BONE, 22);
        if (st == ST_DONE) {
            if (button(W - 50 - 300, by + 26, 140, 44, TR("Play", "Gioca"), 1, 0)) { play(); quit = 1; }
            if (button(W - 50 - 150, by + 26, 150, 44, TR("Close", "Chiudi"), 1, 0)) quit = 1;
        } else if (st == ST_FAIL) {
            if (button(W - 50 - 150, by + 26, 150, 44, TR("Back", "Indietro"), 1, 0)) state = ST_EDIT;
        }
    }
    return quit;
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;
    SDL_SetHint(SDL_HINT_VIDEO_HIGHDPI_DISABLED, "0");
    if (SDL_Init(SDL_INIT_VIDEO) < 0) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    SDL_Locale *loc = SDL_GetPreferredLocales();
    if (loc) { IT = loc[0].language && !strncmp(loc[0].language, "it", 2); SDL_free(loc); }
    if (getenv("PFD_SETUP_LANG")) IT = !strcmp(getenv("PFD_SETUP_LANG"), "it");
    { extern int setup_it; setup_it = IT; }
    win = SDL_CreateWindow("Pray for Death: Dead Again - Setup", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, W, H, 0);
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    { int w, h, n; unsigned char *px = stbi_load_from_memory(icon_png, (int)icon_png_size, &w, &h, &n, 4);
      if (px) { SDL_Surface *s = SDL_CreateRGBSurfaceWithFormatFrom(px, w, h, 32, w * 4, SDL_PIXELFORMAT_RGBA32); if (s) { SDL_SetWindowIcon(win, s); SDL_FreeSurface(s); } stbi_image_free(px); } }
    SDL_EventState(SDL_DROPFILE, SDL_ENABLE);
    mtx = SDL_CreateMutex();
    make_background();
    default_install_dir(S.dest, sizeof S.dest);
    S.copy_cd = 1; S.shortcut = 1; S.lang = IT ? LANG_IT : LANG_EN;
    refresh_langs();
    /* test hooks: PFD_SETUP_SRC / PFD_SETUP_DEST / PFD_SETUP_SHOT (screenshot and quit) / PFD_SETUP_AUTO (install) */
    if (getenv("PFD_SETUP_SRC")) set_source(getenv("PFD_SETUP_SRC"));
    if (getenv("PFD_SETUP_PATCH")) set_patch(getenv("PFD_SETUP_PATCH"));
    if (getenv("PFD_SETUP_DEST")) snprintf(S.dest, sizeof S.dest, "%s", getenv("PFD_SETUP_DEST"));
    if (getenv("PFD_SETUP_LANGSEL")) S.lang = atoi(getenv("PFD_SETUP_LANGSEL"));
    int autorun = getenv("PFD_SETUP_AUTO") != NULL, frames = 0;
    int run = 1;
    while (run) {
        SDL_Event e; clicked = 0;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { if (state != ST_RUN) run = 0; }
            else if (e.type == SDL_MOUSEMOTION) { mx = e.motion.x; my = e.motion.y; }
            else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) { mx = e.button.x; my = e.button.y; clicked = 1; }
            else if (e.type == SDL_DROPFILE) { if (state == ST_EDIT) on_drop(e.drop.file); SDL_free(e.drop.file); }
        }
        if (autorun && state == ST_EDIT && src_ok) { state = ST_RUN; SDL_DetachThread(SDL_CreateThread(install_thread, "install", NULL)); }
        if (draw()) run = 0;
        frames++;
        if (getenv("PFD_SETUP_SHOT") && (frames == 3 || (autorun && (state == ST_DONE || state == ST_FAIL)))) {
            SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, W, H, 32, SDL_PIXELFORMAT_ARGB8888);
            SDL_RenderReadPixels(ren, NULL, SDL_PIXELFORMAT_ARGB8888, s->pixels, s->pitch);
            SDL_SaveBMP(s, getenv("PFD_SETUP_SHOT")); SDL_FreeSurface(s);
            if (!autorun || state == ST_DONE || state == ST_FAIL) run = 0;
        }
        SDL_RenderPresent(ren);
        if (state != ST_RUN) SDL_Delay(15);
    }
    SDL_Quit();
    return 0;
}
