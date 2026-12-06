/* menu.c - the settings menu (F1), drawn at the window's own resolution.
 *
 * Same look as the menu of SSF2T DOS Edition Remastered: a dark translucent
 * panel with gold lines, a "flame" title (pale yellow -> orange -> red, dark
 * outline and shadow), tabs, blue section headers, a highlighted row with an
 * orange marker and values as  <  value  >. Fonts: Anton (title, tabs) and
 * Barlow Semi Condensed (items), SIL Open Font License, embedded at build time
 * and rasterised with stb_truetype. The game is paused while the menu is open. */
#include "runtime.h"
#include "settings.h"
#include <SDL.h>
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"

extern const unsigned char font_title[], font_body[];
extern int show_drawlist;
int menu_open;
static int dirty = 1, tab, sel, top;
static char msg[128];

/* ------------------------------------------------------------- strings */
#define L(it, en) { it, en }
enum { TAB_VIDEO, TAB_REMASTER, TAB_AUDIO, TAB_SYSTEM, TAB_COUNT };
static const char *tab_names[TAB_COUNT][2] = { L("Video", "Video"), L("Remaster", "Remaster"), L("Audio", "Audio"), L("Sistema", "System") };
static const char *s_title[2] = L("IMPOSTAZIONI", "SETTINGS");
static const char *s_help[2] = L("Tab: scheda      Su/Gi\xc3\xb9: scegli      Sx/Dx: cambia      Invio: conferma      F1/Esc: chiudi",
                                 "Tab: section      Up/Down: select      Left/Right: change      Enter: confirm      F1/Esc: close");
#define T(s) ((s)[cfg.lang])

/* --------------------------------------------------------------- items */
enum { IT_HDR, IT_CHOICE, IT_PERC, IT_ACTION };
typedef struct {
    int type;
    const char *label[2];
    int *val;
    const char *const (*choices)[2];   /* IT_CHOICE: choices[n][lang] */
    int nchoices;
    void (*action)(void);
} item_t;

static const char *const c_noyes[][2] = { L("No", "Off"), L("S\xc3\xac", "On") };
static const char *const c_screen[][2] = { L("Finestra", "Window"), L("Schermo intero", "Fullscreen") };
static const char *const c_aspect[][2] = { L("4:3", "4:3"), L("4:3 multipli interi", "4:3 integer"), L("Allunga", "Stretch") };
static const char *const c_wide[][2] = { L("No (4:3)", "Off (4:3)"), L("16:9", "16:9"), L("Adatta alla finestra", "Fit the window") };
static const char *const c_filter[][2] = { L("Nitido", "Sharp"), L("Morbido", "Smooth"), L("Scanline", "Scanlines"), L("CRT", "CRT") };
static const char *const c_picture[][2] = { L("Rimasterizzata", "Remastered"), L("Classica (1996)", "Classic (1996)") };
static const char *const c_lang[][2] = { L("Italiano", "Italiano"), L("English", "English") };

static void act_defaults(void)
{
    int lang = cfg.lang, fs = cfg.fullscreen;
    settings_t d = { .aspect = 0, .filter = 1, .scanline = 50, .curvature = 30, .mask = 1, .glow = 1, .vignette = 1, .vsync = 1,
                     .widescreen = 0, .xbr = 1, .music = 100, .sound = 100 };
    cfg = d; cfg.lang = lang; cfg.fullscreen = fs;
    snprintf(msg, sizeof msg, "%s", cfg.lang ? "Defaults restored" : "Impostazioni predefinite ripristinate");
}
static int quit_armed;
static void act_quit(void)
{
    if (!quit_armed) { quit_armed = 1; snprintf(msg, sizeof msg, "%s", cfg.lang ? "Press Enter again to quit" : "Premi di nuovo Invio per uscire"); return; }
    settings_save(); plat_quit(); exit(0);
}

#define CHOICES(arr) arr, (int)(sizeof arr / sizeof *arr)
static const item_t items_video[] = {
    { IT_HDR, L("Schermo", "Display") },
    { IT_CHOICE, L("Modalit\xc3\xa0", "Mode"), &cfg.fullscreen, CHOICES(c_screen) },
    { IT_CHOICE, L("Proporzioni", "Aspect ratio"), &cfg.aspect, CHOICES(c_aspect) },
    { IT_CHOICE, L("Widescreen (sperimentale)", "Widescreen (experimental)"), &cfg.widescreen, CHOICES(c_wide) },
    { IT_CHOICE, L("Vsync", "Vsync"), &cfg.vsync, CHOICES(c_noyes) },
    { IT_HDR, L("Filtro", "Filter") },
    { IT_CHOICE, L("Filtro", "Filter"), &cfg.filter, CHOICES(c_filter) },
    { IT_PERC, L("Intensit\xc3\xa0 scanline", "Scanline strength"), &cfg.scanline },
    { IT_PERC, L("Curvatura", "Curvature"), &cfg.curvature },
    { IT_CHOICE, L("Maschera fosfori", "Phosphor mask"), &cfg.mask, CHOICES(c_noyes) },
    { IT_CHOICE, L("Bagliore", "Glow"), &cfg.glow, CHOICES(c_noyes) },
    { IT_CHOICE, L("Vignettatura", "Vignette"), &cfg.vignette, CHOICES(c_noyes) },
};
static const item_t items_remaster[] = {
    { IT_HDR, L("Grafica", "Graphics") },
    { IT_CHOICE, L("Immagine (F2)", "Picture (F2)"), &cfg.classic, CHOICES(c_picture) },
    { IT_CHOICE, L("Smussatura pixel art (2xBR)", "Pixel art smoothing (2xBR)"), &cfg.xbr, CHOICES(c_noyes) },
    { IT_HDR, L("Diagnostica", "Diagnostics") },
    { IT_CHOICE, L("Riquadri degli sprite (F4)", "Sprite boxes (F4)"), &show_drawlist, CHOICES(c_noyes) },
};
static const item_t items_audio[] = {
    { IT_HDR, L("Volume", "Volume") },
    { IT_PERC, L("Musica (CD)", "Music (CD)"), &cfg.music },
    { IT_PERC, L("Effetti", "Sound effects"), &cfg.sound },
};
static const item_t items_system[] = {
    { IT_HDR, L("Generale", "General") },
    { IT_CHOICE, L("Lingua", "Language"), &cfg.lang, CHOICES(c_lang) },
    { IT_ACTION, L("Ripristina predefiniti", "Restore defaults"), .action = act_defaults },
    { IT_ACTION, L("Esci dal gioco", "Quit the game"), .action = act_quit },
};
static const struct { const item_t *it; int n; } tabs[TAB_COUNT] = {
    { CHOICES(items_video) }, { CHOICES(items_remaster) },
    { CHOICES(items_audio) }, { CHOICES(items_system) },
};

static void first_selectable(void)
{
    sel = 0; top = 0;
    while (sel < tabs[tab].n && tabs[tab].it[sel].type == IT_HDR) sel++;
}

void menu_invalidate(void) { dirty = 1; }

void menu_toggle(void)
{
    menu_open = !menu_open; dirty = 1; msg[0] = 0; quit_armed = 0;
    if (menu_open) first_selectable();
    else settings_save();
    SDL_PauseAudio(menu_open);
}

int menu_key(int sc, int shift)
{
    if (!menu_open) return 0;
    const item_t *its = tabs[tab].it; int n = tabs[tab].n;
    const item_t *it = &its[sel];
    int changed = 0;
    if (sc != SDL_SCANCODE_RETURN && sc != SDL_SCANCODE_KP_ENTER) { quit_armed = 0; }
    msg[0] = 0;
    switch (sc) {
    case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_F1: menu_toggle(); return 1;
    case SDL_SCANCODE_TAB: tab = (tab + (shift ? TAB_COUNT - 1 : 1)) % TAB_COUNT; first_selectable(); break;
    case SDL_SCANCODE_PAGEUP: tab = (tab + TAB_COUNT - 1) % TAB_COUNT; first_selectable(); break;
    case SDL_SCANCODE_PAGEDOWN: tab = (tab + 1) % TAB_COUNT; first_selectable(); break;
    case SDL_SCANCODE_UP: case SDL_SCANCODE_DOWN: {
        int d = sc == SDL_SCANCODE_UP ? -1 : 1, s = sel;
        do { s = (s + d + n) % n; } while (its[s].type == IT_HDR && s != sel);
        sel = s; break;
    }
    case SDL_SCANCODE_LEFT: case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: {
        int d = sc == SDL_SCANCODE_LEFT ? -1 : 1;
        if (it->type == IT_CHOICE) { *it->val = (*it->val + d + it->nchoices) % it->nchoices; changed = 1; }
        else if (it->type == IT_PERC) { int v = *it->val + d * 5; *it->val = v < 0 ? 0 : v > 100 ? 100 : v; changed = 1; }
        else if (it->type == IT_ACTION && sc != SDL_SCANCODE_LEFT && sc != SDL_SCANCODE_RIGHT) { it->action(); changed = 1; }
        break;
    }
    default: return 1;   /* the game doesn't see keys while the menu is open */
    }
    if (changed) settings_apply();
    dirty = 1;
    return 1;
}

/* ------------------------------------------------------------- drawing */
typedef struct { uint32_t *px; int w, h; } canvas_t;   /* RGBA, straight alpha */

static void put(canvas_t *c, int x, int y, int r, int g, int b, int a)
{
    if (x < 0 || y < 0 || x >= c->w || y >= c->h || a <= 0) return;
    uint8_t *d = (uint8_t *)&c->px[y * c->w + x];
    int da = d[3], dw = da * (255 - a) / 255, oa = a + dw;
    if (oa <= 0) return;
    d[0] = (uint8_t)((r * a + d[0] * dw) / oa); d[1] = (uint8_t)((g * a + d[1] * dw) / oa);
    d[2] = (uint8_t)((b * a + d[2] * dw) / oa); d[3] = (uint8_t)oa;
}
static void rect(canvas_t *c, int x, int y, int w, int h, int r, int g, int b, int a)
{
    for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) put(c, i, j, r, g, b, a);
}

static stbtt_fontinfo f_title, f_body;
static int fonts_ok;
static void fonts_init(void)
{
    if (fonts_ok) return;
    stbtt_InitFont(&f_title, font_title, stbtt_GetFontOffsetForIndex(font_title, 0));
    stbtt_InitFont(&f_body, font_body, stbtt_GetFontOffsetForIndex(font_body, 0));
    fonts_ok = 1;
}

static int utf8_next(const char **s)
{
    const unsigned char *p = (const unsigned char *)*s; int c = *p++;
    if (c >= 0xf0) { c = (c & 7) << 18 | (p[0] & 63) << 12 | (p[1] & 63) << 6 | (p[2] & 63); p += 3; }
    else if (c >= 0xe0) { c = (c & 15) << 12 | (p[0] & 63) << 6 | (p[1] & 63); p += 2; }
    else if (c >= 0xc0) { c = (c & 31) << 6 | (p[0] & 63); p += 1; }
    *s = (const char *)p; return c;
}

/* font size in pixels = the em, as GDI's CreateFont(-px) in the original menu */
typedef struct { stbtt_fontinfo *f; float scale; int asc, line; } font_t;
static font_t font(stbtt_fontinfo *f, int px)
{
    font_t r = { f, stbtt_ScaleForMappingEmToPixels(f, (float)px), 0, 0 };
    int a, d, g; stbtt_GetFontVMetrics(f, &a, &d, &g);
    r.asc = (int)(a * r.scale + 0.5f); r.line = (int)((a - d) * r.scale + 0.5f);
    return r;
}
static int text_w(font_t f, const char *s)
{
    float x = 0; int prev = 0;
    while (*s) {
        int c = utf8_next(&s), adv, lsb;
        if (prev) x += stbtt_GetCodepointKernAdvance(f.f, prev, c) * f.scale;
        stbtt_GetCodepointHMetrics(f.f, c, &adv, &lsb); x += adv * f.scale; prev = c;
    }
    return (int)(x + 0.5f);
}
/* coverage mask of a string; the caller frees it */
static uint8_t *text_mask(font_t f, const char *s, int pad, int *bw, int *bh)
{
    *bw = text_w(f, s) + pad * 2 + 4; *bh = f.line + pad * 2 + 4;
    uint8_t *m = calloc((size_t)*bw * *bh, 1);
    float x = (float)(pad + 1); int prev = 0;
    while (*s) {
        int c = utf8_next(&s), adv, lsb, x0, y0, x1, y1;
        if (prev) x += stbtt_GetCodepointKernAdvance(f.f, prev, c) * f.scale;
        stbtt_GetCodepointHMetrics(f.f, c, &adv, &lsb);
        float sx = x - (int)x;
        stbtt_GetCodepointBitmapBoxSubpixel(f.f, c, f.scale, f.scale, sx, 0, &x0, &y0, &x1, &y1);
        int gw = x1 - x0, gh = y1 - y0;
        if (gw > 0 && gh > 0) {
            uint8_t *g = malloc((size_t)gw * gh);
            stbtt_MakeCodepointBitmapSubpixel(f.f, g, gw, gh, gw, f.scale, f.scale, sx, 0, c);
            int ox = (int)x + x0, oy = pad + 1 + f.asc + y0;
            for (int j = 0; j < gh; j++) for (int i = 0; i < gw; i++) {
                int X = ox + i, Y = oy + j;
                if (X < 0 || Y < 0 || X >= *bw || Y >= *bh) continue;
                int v = m[Y * *bw + X] + g[j * gw + i]; m[Y * *bw + X] = (uint8_t)(v > 255 ? 255 : v);
            }
            free(g);
        }
        x += adv * f.scale; prev = c;
    }
    return m;
}

enum { FLAT, FLAME };
/* text with its top left corner at (x, y); returns the width */
static int text(canvas_t *c, font_t f, const char *s, int x, int y, int style, int r, int g, int b)
{
    int pad = style == FLAME ? f.line / 14 + 2 : 1, bw, bh;
    uint8_t *m = text_mask(f, s, pad, &bw, &bh);
#define COV(i, j) ((i) < 0 || (j) < 0 || (i) >= bw || (j) >= bh ? 0 : m[(j) * bw + (i)])
    int ox = x - pad - 1, oy = y - pad - 1;
    if (style == FLAME) {
        int ol = f.line / 26 > 1 ? f.line / 26 : 1, sh = ol + 1;
        for (int j = 0; j < bh + sh; j++) for (int i = 0; i < bw + sh; i++) { int a = COV(i - sh, j - sh); if (a) put(c, ox + i, oy + j, 0, 0, 0, a * 3 / 5); }
        for (int j = -ol; j < bh + ol; j++) for (int i = -ol; i < bw + ol; i++) {
            int a = 0;
            for (int dj = -ol; dj <= ol && a < 255; dj++) for (int di = -ol; di <= ol; di++) {
                if (di * di + dj * dj > ol * ol + ol) continue;
                int v = COV(i + di, j + dj); if (v > a) a = v;
            }
            if (a) put(c, ox + i, oy + j, 60, 12, 0, a);
        }
        int top = pad + 1 + f.line / 6, bot = pad + 1 + f.line * 5 / 6;
        for (int j = 0; j < bh; j++) {
            double t = bot > top ? (double)(j - top) / (bot - top) : 0; if (t < 0) t = 0; if (t > 1) t = 1;
            int R, G, B;   /* pale yellow -> gold -> orange -> red */
            if (t < 0.35) { double k = t / 0.35; R = 255; G = (int)(250 - 40 * k); B = (int)(170 - 130 * k); }
            else if (t < 0.7) { double k = (t - 0.35) / 0.35; R = 255; G = (int)(210 - 90 * k); B = (int)(40 - 25 * k); }
            else { double k = (t - 0.7) / 0.3; R = (int)(255 - 35 * k); G = (int)(120 - 80 * k); B = (int)(15 + 5 * k); }
            for (int i = 0; i < bw; i++) { int a = COV(i, j); if (a) put(c, ox + i, oy + j, R, G, B, a); }
        }
    } else {
        for (int j = 0; j < bh; j++) for (int i = 0; i < bw; i++) { int a = COV(i, j); if (a) put(c, ox + i, oy + j, r, g, b, a); }
    }
#undef COV
    free(m);
    return bw - pad * 2 - 4;
}

static void upper(char *d, const char *s)   /* ASCII and accented Latin-1 letters */
{
    int n = 0;
    for (; *s && n < 62; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch >= 'a' && ch <= 'z') d[n++] = (char)(ch - 32);
        else if (ch == 0xc3 && (unsigned char)s[1] >= 0xa0 && (unsigned char)s[1] <= 0xbe && (unsigned char)s[1] != 0xb7) { d[n++] = (char)0xc3; d[n++] = (char)((unsigned char)s[1] - 0x20); s++; }
        else d[n++] = (char)ch;
    }
    d[n] = 0;
}

static void item_value(const item_t *it, char *v, size_t n)
{
    v[0] = 0;
    if (it->type == IT_CHOICE) { int k = *it->val; if (k < 0 || k >= it->nchoices) k = 0; snprintf(v, n, "%s", it->choices[k][cfg.lang]); }
    else if (it->type == IT_PERC) snprintf(v, n, "%d%%", *it->val);
}

int menu_render(uint32_t *out, int W, int H)
{
    static int lw, lh;
    if (!dirty && lw == W && lh == H) return 0;
    dirty = 0; lw = W; lh = H;
    fonts_init();
    memset(out, 0, (size_t)W * H * 4);
    canvas_t c = { out, W, H };
    double u = H / 100.0; if (W / 150.0 < u) u = W / 150.0;
    int pw = (int)(140 * u), ph = (int)(88 * u); if (pw > W - 8) pw = W - 8;
    int px = (W - pw) / 2, py = (H - ph) / 2;
    /* backdrop, panel, gold lines */
    rect(&c, 0, 0, W, H, 0, 0, 0, 120);
    rect(&c, px, py, pw, ph, 12, 12, 30, 238);
    int gl = (int)(0.35 * u) + 1;
    rect(&c, px, py, pw, gl, 240, 180, 40, 255); rect(&c, px, py + ph - gl, pw, gl, 240, 180, 40, 255);
    /* title */
    font_t ft = font(&f_title, (int)(6.2 * u));
    text(&c, ft, T(s_title), px + (pw - text_w(ft, T(s_title))) / 2, py + (int)(2.2 * u), FLAME, 0, 0, 0);
    font_t fs = font(&f_body, (int)(2.4 * u));
    const char *sub = "Pray for Death  \xc2\xb7  remaster";
    text(&c, fs, sub, px + pw - (int)(2 * u) - text_w(fs, sub), py + (int)(2.0 * u), FLAT, 150, 160, 190);
    /* tabs */
    int tsz = (int)(3.4 * u), tw, gap = (int)(3.5 * u);
    font_t fTab;
    for (;;) {
        fTab = font(&f_title, tsz);
        tw = 0; for (int i = 0; i < TAB_COUNT; i++) { char up[64]; upper(up, T(tab_names[i])); tw += text_w(fTab, up); }
        if (tw + gap * (TAB_COUNT - 1) <= pw - 6 * u || tsz <= 10) break;
        tsz--;
    }
    int tx = px + (pw - (tw + gap * (TAB_COUNT - 1))) / 2, ty = py + (int)(11.5 * u);
    for (int i = 0; i < TAB_COUNT; i++) {
        char up[64]; upper(up, T(tab_names[i]));
        int wdt = text_w(fTab, up);
        if (i == tab) {
            text(&c, fTab, up, tx, ty, FLAME, 0, 0, 0);
            rect(&c, tx, ty + tsz * 5 / 4 + (int)(0.5 * u), wdt, (int)(0.45 * u) + 1, 240, 180, 40, 255);
        } else text(&c, fTab, up, tx, ty, FLAT, 140, 142, 170);
        tx += wdt + gap;
    }
    int ly = ty + tsz * 5 / 4 + (int)(1.8 * u);
    rect(&c, px + (int)(3 * u), ly, pw - (int)(6 * u), 1 + (int)(0.12 * u), 70, 72, 110, 255);
    /* items */
    const item_t *its = tabs[tab].it; int n = tabs[tab].n;
    int y0 = ly + (int)(2.2 * u), y1 = py + ph - (int)(7.5 * u);
    int rowh = (int)(5.0 * u);
    if (n * rowh > y1 - y0) rowh = (y1 - y0) / n;
    if (rowh < (int)(3.4 * u)) rowh = (int)(3.4 * u);
    int lines = (y1 - y0) / rowh;
    if (sel < top) top = sel;
    if (sel >= top + lines) top = sel - lines + 1;
    if (top < 0) top = 0;
    int isz = rowh * 56 / 100; if (isz > (int)(2.9 * u)) isz = (int)(2.9 * u);
    font_t fi = font(&f_body, isz);
    int lx = px + (int)(6 * u), rx = px + pw - (int)(6 * u);
    for (int k = 0; k < lines && top + k < n; k++) {
        int i = top + k; const item_t *it = &its[i];
        int y = y0 + k * rowh, ty2 = y + (rowh - fi.line) / 2;
        if (it->type == IT_HDR) { text(&c, fi, T(it->label), lx - (int)(2 * u), ty2, FLAT, 110, 170, 255); continue; }
        int s = i == sel;
        if (s) {
            rect(&c, lx - (int)(3 * u), y + rowh / 10, rx - lx + (int)(6 * u), rowh - rowh / 5, 55, 62, 130, 235);
            rect(&c, lx - (int)(3 * u), y + rowh / 10, (int)(0.6 * u) + 1, rowh - rowh / 5, 255, 150, 30, 255);
        }
        text(&c, fi, T(it->label), lx, ty2, FLAT, s ? 255 : 205, s ? 255 : 205, s ? 255 : 215);
        char v[64]; item_value(it, v, sizeof v);
        if (v[0]) {
            char str[96]; snprintf(str, sizeof str, "\xe2\x80\xb9  %s  \xe2\x80\xba", v);
            text(&c, fi, str, rx - text_w(fi, str), ty2, FLAT, s ? 255 : 230, s ? 215 : 185, s ? 90 : 80);
        }
    }
    /* help line or message */
    const char *help = msg[0] ? msg : T(s_help);
    font_t fh = font(&f_body, (int)(2.3 * u));
    int hw = text_w(fh, help);
    if (hw > pw - 4 * u) { fh = font(&f_body, (int)(2.3 * u * (pw - 4 * u) / hw)); hw = text_w(fh, help); }
    text(&c, fh, help, px + (pw - hw) / 2, py + ph - (int)(5.0 * u), FLAT, msg[0] ? 255 : 165, msg[0] ? 220 : 165, msg[0] ? 90 : 190);
    return 1;
}
