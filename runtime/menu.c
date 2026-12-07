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
#include "remaster.h"
#include "pad.h"
#include <SDL.h>
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"

extern const unsigned char font_title[], font_body[], font_gothic[];
extern int show_drawlist;
int menu_open;
static int dirty = 1, tab, sel, top;
static char msg[256];

/* ------------------------------------------------------------- strings */
enum { TAB_VIDEO, TAB_REMASTER, TAB_CONTROLS, TAB_AUDIO, TAB_CHEATS, TAB_SYSTEM, TAB_COUNT };
static const char *tab_names[TAB_COUNT] = { "Video", "Remaster", "Controls", "Audio", "Cheats", "System" };
static const char *s_title = "Pray for Death: Dead Again";
static const char *s_help = "Tab: section      Up/Down: select      Left/Right: change      Enter: confirm      F1/Esc: close";
const char *ui_tr(const char *en);   /* ui_lang.c: the menu speaks the language of the game texts */
#define T(s) ui_tr(s)

/* --------------------------------------------------------------- items */
enum { IT_HDR, IT_CHOICE, IT_PERC, IT_ACTION };
typedef struct {
    int type;
    const char *label;
    int *val;
    const char *const *choices;        /* IT_CHOICE */
    int nchoices;
    void (*action)(void);
} item_t;

#define ART_MAX 48
static const char *art_choices[ART_MAX + 1] = { "Off" };
static int art_sel, art_count;
static void art_scan(void);
static void art_sync(void);
static const char *const c_noyes[] = { "Off", "On" };
static const char *const c_screen[] = { "Window", "Fullscreen" };
static const char *const c_aspect[] = { "4:3", "4:3 integer", "Stretch" };
static const char *const c_wide[] = { "Off (4:3)", "16:9", "Fit the window" };
static const char *const c_filter[] = { "Sharp", "Smooth", "Scanlines", "CRT" };
static const char *const c_picture[] = { "Remastered", "Classic (1996)" };
static const char *const c_lang[] = { "English (original)", "Italiano" };
int lang_available(void);

static void act_defaults(void)
{
    int fs = cfg.fullscreen, lang = cfg.lang;
    settings_t d = { .aspect = 0, .filter = 1, .scanline = 50, .curvature = 30, .mask = 1, .glow = 1, .vignette = 1, .vsync = 1,
                     .widescreen = 0, .xbr = 1, .hd = 0, .music = 100, .sound = 100,
                     .pad1 = 1, .pad2 = 2, .move_l1 = 1, .move_r1 = 2, .move_l2 = 11, .move_r2 = 12, .rumble = 1,
                     .panels = 1, .art = "pray_for_death_panels.png", .patch11 = 1 };
    cfg = d; cfg.fullscreen = fs; cfg.lang = lang; art_scan();
    snprintf(msg, sizeof msg, "%s", T("Defaults restored"));
}
static int quit_armed;
static void act_quit(void)
{
    if (!quit_armed) { quit_armed = 1; snprintf(msg, sizeof msg, "%s", T("Press Enter again to quit")); return; }
    settings_save(); plat_quit(); exit(0);
}
void plat_restart(void);
static void act_restart(void)
{
    /* the game starts over from its title: what doesn't change while playing
     * is set up again from the saved settings */
    settings_save(); plat_restart();
}

#define CHOICES(arr) arr, (int)(sizeof arr / sizeof *arr)
static const item_t items_video[] = {
    { IT_HDR, "Display" },
    { IT_CHOICE, "Mode", &cfg.fullscreen, CHOICES(c_screen) },
    { IT_CHOICE, "Aspect ratio", &cfg.aspect, CHOICES(c_aspect) },
    { IT_CHOICE, "Widescreen (experimental)", &cfg.widescreen, CHOICES(c_wide) },
    { IT_CHOICE, "Vsync", &cfg.vsync, CHOICES(c_noyes) },
    { IT_HDR, "Filter" },
    { IT_CHOICE, "Filter", &cfg.filter, CHOICES(c_filter) },
    { IT_PERC, "Scanline strength", &cfg.scanline },
    { IT_PERC, "Curvature", &cfg.curvature },
    { IT_CHOICE, "Phosphor mask", &cfg.mask, CHOICES(c_noyes) },
    { IT_CHOICE, "Glow", &cfg.glow, CHOICES(c_noyes) },
    { IT_CHOICE, "Vignette", &cfg.vignette, CHOICES(c_noyes) },
};
static const char *const c_panels[] = { "Off", "Player 1", "Player 2" };
static item_t items_remaster[] = {
    { IT_HDR, "Artwork and move panels (sides of a wide screen)" },
    { IT_CHOICE, "Artwork (artwork folder)", &art_sel, art_choices, 1 },
    { IT_CHOICE, "Move panels", &cfg.panels, CHOICES(c_panels) },
    { IT_HDR, "Graphics" },
    { IT_CHOICE, "Picture (F2)", &cfg.classic, CHOICES(c_picture) },
    { IT_CHOICE, "Pixel art smoothing (2xBR)", &cfg.xbr, CHOICES(c_noyes) },
    { IT_HDR, "Diagnostics" },
    { IT_CHOICE, "Sprite boxes (F4)", &show_drawlist, CHOICES(c_noyes) },
};
static const char *const c_player[] = { "Off", "Player 1", "Player 2" };
static const item_t items_controls[] = {
    { IT_HDR, "Gamepads" },
    { IT_CHOICE, "First pad plays", &cfg.pad1, CHOICES(c_player) },
    { IT_CHOICE, "Second pad plays", &cfg.pad2, CHOICES(c_player) },
    { IT_CHOICE, "Vibration when hit", &cfg.rumble, CHOICES(c_noyes) },
    { IT_HDR, "One-button moves" },
    { IT_CHOICE, "L1 / LB", &cfg.move_l1, pad_move_names, PAD_NMOVES },
    { IT_CHOICE, "R1 / RB", &cfg.move_r1, pad_move_names, PAD_NMOVES },
    { IT_CHOICE, "L2 / LT", &cfg.move_l2, pad_move_names, PAD_NMOVES },
    { IT_CHOICE, "R2 / RT", &cfg.move_r2, pad_move_names, PAD_NMOVES },
};
static const item_t items_audio[] = {
    { IT_HDR, "Volume" },
    { IT_PERC, "Music (CD)", &cfg.music },
    { IT_PERC, "Sound effects", &cfg.sound },
};
static const char *const c_health[] = { "Off", "Player 1", "Player 2", "Both" };
static const char *const c_speed[] = { "Normal", "Faster (SENDMEFASTER)", "Underwater (BLOOBABLOOBA)" };
static const char *const c_onehit[] = { "Off", "Player 1's hits", "Everyone's hits" };
static void act_unlock(void)
{
    int cheats_unlock(void);
    if (cheats_unlock()) snprintf(msg, sizeof msg, "%s", T("Pain and Death are now in the select screen (saved by the game in PRAY.DEF)"));
    else snprintf(msg, sizeof msg, "%s", T("Pain and Death unlocked for this session (PRAY.DEF not found: start a game once first)"));
}
static const item_t items_cheats[] = {
    { IT_HDR, "The game's own cheats (credits codes, some never documented)" },
    { IT_CHOICE, "Infinite health (MENACHENONMIDOLE, VOLEMOSEBBENE)", &cfg.ch_health, CHOICES(c_health) },
    { IT_CHOICE, "Infinite continues (ETERNALCOINS)", &cfg.ch_credits, CHOICES(c_noyes) },
    { IT_CHOICE, "Game speed", &cfg.ch_speed, CHOICES(c_speed) },
    { IT_CHOICE, "Handheld console mode (NEEDNOBATTERIES)", &cfg.ch_portable, CHOICES(c_noyes) },
    { IT_CHOICE, "Toon sounds (TOONSOUND)", &cfg.ch_toon, CHOICES(c_noyes) },
    { IT_CHOICE, "Pong in the pause, P key (YEOLDEGAME)", &cfg.ch_pause, CHOICES(c_noyes) },
    { IT_ACTION, "Unlock Pain and Death (GREATWHITEGUY, WIZARDRULES)", .action = act_unlock },
    { IT_HDR, "Remaster" },
    { IT_CHOICE, "Stop the clock", &cfg.ch_time, CHOICES(c_noyes) },
    { IT_CHOICE, "Knock-out at the first hit", &cfg.ch_onehit, CHOICES(c_onehit) },
};
static void act_export(void)
{
    int lang_export(char *, size_t);
    char out[1300]; int n = lang_export(out, sizeof out);
    if (n) snprintf(msg, sizeof msg, T("%d texts written to lang/en.txt in the game folder"), n);
    else snprintf(msg, sizeof msg, "%s", T("Could not write lang/en.txt (no .INS files in the game folder?)"));
}
static const item_t items_system[] = {
    { IT_HDR, "Language" },
    { IT_CHOICE, "Game texts (taunts, cards, endings)", &cfg.lang, CHOICES(c_lang) },
    { IT_CHOICE, "Official 1.1 patch texts (patch folder)", &cfg.patch11, CHOICES(c_noyes) },
    { IT_ACTION, "Export the game texts to lang/en.txt (to translate)", .action = act_export },
    { IT_HDR, "General" },
    { IT_ACTION, "Restore defaults", .action = act_defaults },
    { IT_ACTION, "Restart the game", .action = act_restart },
    { IT_ACTION, "Quit the game", .action = act_quit },
};
static const struct { const item_t *it; int n; } tabs[TAB_COUNT] = {
    { CHOICES(items_video) }, { CHOICES(items_remaster) },
    { CHOICES(items_controls) }, { CHOICES(items_audio) }, { CHOICES(items_cheats) }, { CHOICES(items_system) },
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
    if (menu_open) { art_scan(); items_remaster[1].nchoices = art_count + 1; first_selectable(); }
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
    if (changed) { art_sync(); settings_apply(); }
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

static stbtt_fontinfo f_title, f_body, f_gothic;
static int fonts_ok;
static void fonts_init(void)
{
    if (fonts_ok) return;
    stbtt_InitFont(&f_title, font_title, stbtt_GetFontOffsetForIndex(font_title, 0));
    stbtt_InitFont(&f_body, font_body, stbtt_GetFontOffsetForIndex(font_body, 0));
    stbtt_InitFont(&f_gothic, font_gothic, stbtt_GetFontOffsetForIndex(font_gothic, 0));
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

enum { FLAT, FLAME, BLOOD };
/* text with its top left corner at (x, y); returns the width */
static int text(canvas_t *c, font_t f, const char *s, int x, int y, int style, int r, int g, int b)
{
    int pad = style != FLAT ? f.line / 14 + 2 : 1, bw, bh;
    uint8_t *m = text_mask(f, s, pad, &bw, &bh);
#define COV(i, j) ((i) < 0 || (j) < 0 || (i) >= bw || (j) >= bh ? 0 : m[(j) * bw + (i)])
    int ox = x - pad - 1, oy = y - pad - 1;
    if (style == BLOOD) {
        /* the game's own red lettering ("Ready to Die", "Fight!"): bright red
         * fading to dark blood, a black edge and a shadow */
        int ol = f.line / 30 > 1 ? f.line / 30 : 1, sh = ol + 1;
        for (int j = 0; j < bh + sh; j++) for (int i = 0; i < bw + sh; i++) { int a = COV(i - sh, j - sh); if (a) put(c, ox + i, oy + j, 0, 0, 0, a * 3 / 4); }
        for (int j = -ol; j < bh + ol; j++) for (int i = -ol; i < bw + ol; i++) {
            int a = 0;
            for (int dj = -ol; dj <= ol && a < 255; dj++) for (int di = -ol; di <= ol; di++) {
                if (di * di + dj * dj > ol * ol + ol) continue;
                int v = COV(i + di, j + dj); if (v > a) a = v;
            }
            if (a) put(c, ox + i, oy + j, 25, 0, 0, a);
        }
        int top = pad + 1 + f.line / 6, bot = pad + 1 + f.line * 5 / 6;
        for (int j = 0; j < bh; j++) {
            double t = bot > top ? (double)(j - top) / (bot - top) : 0; if (t < 0) t = 0; if (t > 1) t = 1;
            int R = (int)(255 - 90 * t), G = (int)(70 - 62 * t), B = (int)(50 - 42 * t);
            for (int i = 0; i < bw; i++) { int a = COV(i, j); if (a) put(c, ox + i, oy + j, R, G, B, a); }
        }
    } else if (style == FLAME) {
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
    if (it->type == IT_CHOICE) {
        int k = *it->val; if (k < 0 || k >= it->nchoices) k = 0;
        char seq[48];
        /* a one-button move: its inputs for player 1's fighter, if in a fight */
        if (it->choices == pad_move_names && pad_move_text(0, k, seq, sizeof seq)) snprintf(v, n, "%s   %s", T(it->choices[k]), seq);
        else snprintf(v, n, "%s", T(it->choices[k]));
    }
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
    /* backdrop: darkened, red towards the edges */
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        double dx = (x - W / 2.0) / (W / 2.0), dy = (y - H / 2.0) / (H / 2.0), r = dx * dx * 0.6 + dy * dy;
        put(&c, x, y, (int)(30 * (r > 1 ? 1 : r)), 0, 0, 150 + (int)(50 * (r > 1 ? 1 : r)));
    }
    /* the panel: charred, a glow of embers at the bottom */
    for (int y = py; y < py + ph; y++) {
        double t = (double)(y - py) / ph, g = t > 0.75 ? (t - 0.75) / 0.25 : 0;
        rect(&c, px, y, pw, 1, (int)(22 - 8 * t + 45 * g * g), (int)(7 - 3 * t + 6 * g * g), (int)(9 - 4 * t), 242);
    }
    /* bone frame with a blood line inside, rivets at the corners */
    int gl = (int)(0.35 * u) + 1, in = gl + (int)(0.5 * u) + 1;
    rect(&c, px, py, pw, gl, 214, 200, 166, 255); rect(&c, px, py + ph - gl, pw, gl, 214, 200, 166, 255);
    rect(&c, px, py, gl, ph, 214, 200, 166, 255); rect(&c, px + pw - gl, py, gl, ph, 214, 200, 166, 255);
    rect(&c, px + in, py + in, pw - 2 * in, 1, 130, 18, 12, 255); rect(&c, px + in, py + ph - in - 1, pw - 2 * in, 1, 130, 18, 12, 255);
    rect(&c, px + in, py + in, 1, ph - 2 * in, 130, 18, 12, 255); rect(&c, px + pw - in - 1, py + in, 1, ph - 2 * in, 130, 18, 12, 255);
    {
        int rr = (int)(1.1 * u) + 2;
        int cx[4] = { px, px + pw - 1, px, px + pw - 1 }, cy[4] = { py, py, py + ph - 1, py + ph - 1 };
        for (int k = 0; k < 4; k++)
            for (int j = -rr; j <= rr; j++) for (int i = -rr; i <= rr; i++) {
                double d = sqrt((double)i * i + j * j);
                if (d > rr + 0.5) continue;
                int a = d > rr - 0.5 ? (int)(255 * (rr + 0.5 - d)) : 255;
                if (d > rr - 1.6 * (u / 4 + 1)) put(&c, cx[k] + i, cy[k] + j, 220, 170, 80, a);
                else put(&c, cx[k] + i, cy[k] + j, 150 - (int)(40 * d / rr), 28, 18, a);
            }
    }
    /* title */
    font_t ft = font(&f_gothic, (int)(6.6 * u));
    text(&c, ft, T(s_title), px + (pw - text_w(ft, T(s_title))) / 2, py + (int)(1.6 * u), BLOOD, 0, 0, 0);
    font_t fs = font(&f_body, (int)(2.2 * u));
    const char *sub = "remaster";
    text(&c, fs, sub, px + pw - (int)(3 * u) - text_w(fs, sub), py + (int)(2.4 * u), FLAT, 150, 132, 112);
    /* tabs */
    int tsz = (int)(3.8 * u), tw, gap = (int)(3.5 * u);
    font_t fTab;
    for (;;) {
        fTab = font(&f_gothic, tsz);
        tw = 0; for (int i = 0; i < TAB_COUNT; i++) tw += text_w(fTab, T(tab_names[i]));
        if (tw + gap * (TAB_COUNT - 1) <= pw - 6 * u || tsz <= 10) break;
        tsz--;
    }
    int tx = px + (pw - (tw + gap * (TAB_COUNT - 1))) / 2, ty = py + (int)(11.0 * u);
    for (int i = 0; i < TAB_COUNT; i++) {
        const char *nm = T(tab_names[i]);
        int wdt = text_w(fTab, nm);
        if (i == tab) {
            text(&c, fTab, nm, tx, ty, BLOOD, 0, 0, 0);
            rect(&c, tx, ty + tsz * 5 / 4 + (int)(0.5 * u), wdt, (int)(0.45 * u) + 1, 214, 200, 166, 255);
        } else text(&c, fTab, nm, tx, ty, FLAT, 150, 135, 118);
        tx += wdt + gap;
    }
    int ly = ty + tsz * 5 / 4 + (int)(1.8 * u);
    rect(&c, px + (int)(3 * u), ly, pw - (int)(6 * u), 1 + (int)(0.12 * u), 110, 22, 16, 255);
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
        if (it->type == IT_HDR) {
            font_t fg = font(&f_gothic, isz * 6 / 5);
            text(&c, fg, T(it->label), lx - (int)(2 * u), y + (rowh - fg.line) / 2, FLAT, 225, 62, 40);
            continue;
        }
        int s = i == sel;
        if (s) {
            rect(&c, lx - (int)(3 * u), y + rowh / 10, rx - lx + (int)(6 * u), rowh - rowh / 5, 96, 14, 12, 235);
            rect(&c, lx - (int)(3 * u), y + rowh / 10, (int)(0.6 * u) + 1, rowh - rowh / 5, 230, 212, 170, 255);
        }
        text(&c, fi, T(it->label), lx, ty2, FLAT, s ? 255 : 210, s ? 248 : 198, s ? 235 : 182);
        char v[128]; item_value(it, v, sizeof v);
        if (v[0]) {
            char str[160]; snprintf(str, sizeof str, "\xe2\x80\xb9  %s  \xe2\x80\xba", v);
            text(&c, fi, str, rx - text_w(fi, str), ty2, FLAT, s ? 255 : 222, s ? 218 : 182, s ? 150 : 120);
        }
    }
    /* help line or message */
    const char *help = msg[0] ? msg : T(s_help);
    char coll[1300];
    if (!msg[0] && tab == TAB_CONTROLS) {
        char fs[160];
        if (pad_fighter_summary(0, fs, sizeof fs)) snprintf(coll, sizeof coll, T("%d pad(s).  %s.  B/F = back/forward, SP HP SK HK = X Y A B"), pad_count(), fs);
        else snprintf(coll, sizeof coll, T("%d pad(s) connected.  The moves of your fighter show here during a fight"), pad_count());
        help = coll;
    }
    if (!msg[0] && tab == TAB_REMASTER && remaster_dump_dir()) {
        snprintf(coll, sizeof coll, "Collecting sprites: %d new this session, in %s", sprites_dumped, remaster_dump_dir());
        help = coll;
    }
    int patch11_available(void);
    if (!msg[0] && tab == TAB_SYSTEM && sel >= 0 && sel < tabs[tab].n && tabs[tab].it[sel].val == &cfg.patch11) {
        int n = patch11_available();
        if (n) snprintf(coll, sizeof coll, T("1.1 patch found: %d corrected text files (English) used instead of the 1.0 ones"), n);
        else snprintf(coll, sizeof coll, "%s", T("Put the official patch P4DEATH1.ZIP (or its files) in a folder named patch next to the game"));
        help = coll;
    } else if (!msg[0] && tab == TAB_SYSTEM && cfg.lang == 1) {
        int n = lang_available();
        if (n) snprintf(coll, sizeof coll, T("Italiano: %d texts from lang/it.txt (shown the next time the game loads them)"), n);
        else snprintf(coll, sizeof coll, "%s", T("Italiano: lang/it.txt not found next to PRAY.EXE: texts stay in English"));
        help = coll;
    }
    font_t fh = font(&f_body, (int)(2.3 * u));
    int hw = text_w(fh, help);
    if (hw > pw - 4 * u) { fh = font(&f_body, (int)(2.3 * u * (pw - 4 * u) / hw)); hw = text_w(fh, help); }
    text(&c, fh, help, px + (pw - hw) / 2, py + ph - (int)(5.0 * u), FLAT, msg[0] ? 255 : 178, msg[0] ? 205 : 160, msg[0] ? 120 : 145);
    return 1;
}

#include "panels.inc"
