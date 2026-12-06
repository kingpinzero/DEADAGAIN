/* panels.inc - artwork at the sides of the game and the move list panels.
 * Included at the end of menu.c (it uses its fonts and drawing).
 *
 * Artwork: any PNG/JPG in the folder "artwork" (next to PRAY.EXE or the
 * executable), picked in F1 > Remaster. It is scaled to the window's height and
 * centred. An opaque picture shows at the sides of the game; one with
 * transparency (a bezel) goes over the game too.
 *
 * Move panels: two columns beside the game for the fighter of player 1 or 2
 * (the cursor on the select screen, then the fighter in play): specials on the
 * left, killer chain, combo breaker, deadly and idiot move on the right. They
 * sit where the included artwork has its frames: for a W x H picture,
 * side = (W - H*4/3) / 2, x from 12% to 88% of the side, y from 17% to 92%.
 * Without artwork they take the space beside the game, on a dark box. The text
 * never leaves its column: the font gets smaller until everything fits. */
#include "moves.h"
#include "stb_image.h"
#include <sys/stat.h>
#include <dirent.h>

#define PANEL_X0 0.12
#define PANEL_X1 0.88
#define PANEL_Y0 0.17
#define PANEL_Y1 0.92

/* ------------------------------------------------------------ artwork */
static char art_names[ART_MAX][96];
static char art_dir[1100];

static void art_find_dir(void)
{
    char *base = SDL_GetBasePath();
    const char *dirs[2] = { game_dir, base };
    art_dir[0] = 0;
    for (int i = 0; i < 2 && !art_dir[0]; i++) {
        if (!dirs[i]) continue;
        size_t l = strlen(dirs[i]);
        char p[1100]; snprintf(p, sizeof p, "%s%sartwork", dirs[i], l && (dirs[i][l - 1] == '/' || dirs[i][l - 1] == '\\') ? "" : "/");
        struct stat st; if (!stat(p, &st) && S_ISDIR(st.st_mode)) snprintf(art_dir, sizeof art_dir, "%s", p);
    }
    SDL_free(base);
}
static int art_cmp(const void *a, const void *b) { return strcasecmp((const char *)a, (const char *)b); }

/* the menu's list: Off + the pictures of the folder (read again each time the menu opens) */
static void art_scan(void)
{
    art_find_dir();
    art_count = 0;
    DIR *d = art_dir[0] ? opendir(art_dir) : NULL;
    struct dirent *e;
    while (d && (e = readdir(d)) && art_count < ART_MAX) {
        size_t l = strlen(e->d_name);
        if (l < 5 || l >= sizeof art_names[0]) continue;
        const char *x = e->d_name + l - 4;
        if (strcasecmp(x, ".png") && strcasecmp(x, ".jpg") && (l < 6 || strcasecmp(e->d_name + l - 5, ".jpeg"))) continue;
        snprintf(art_names[art_count++], sizeof art_names[0], "%s", e->d_name);
    }
    if (d) closedir(d);
    qsort(art_names, (size_t)art_count, sizeof art_names[0], art_cmp);
    art_choices[0] = "Off";
    art_sel = 0;
    for (int i = 0; i < art_count; i++) { art_choices[i + 1] = art_names[i]; if (!strcasecmp(art_names[i], cfg.art)) art_sel = i + 1; }
}
static void art_sync(void)   /* menu -> settings */
{
    if (art_sel <= 0 || art_sel > art_count) snprintf(cfg.art, sizeof cfg.art, "none");
    else snprintf(cfg.art, sizeof cfg.art, "%s", art_names[art_sel - 1]);
}

static uint8_t *art_px; static int art_w, art_h, art_alpha; static char art_loaded[128] = "\x01";
static void art_load(void)
{
    if (!strcmp(art_loaded, cfg.art)) return;
    snprintf(art_loaded, sizeof art_loaded, "%s", cfg.art);
    if (art_px) { stbi_image_free(art_px); art_px = NULL; }
    art_w = art_h = 0; art_alpha = 0;
    if (!strcmp(cfg.art, "none") || !cfg.art[0]) return;
    if (!art_dir[0]) art_find_dir();
    char p[1300]; snprintf(p, sizeof p, "%s/%s", art_dir, cfg.art);
    int n; art_px = stbi_load(p, &art_w, &art_h, &n, 4);
    if (!art_px) { fprintf(stderr, "artwork: cannot read %s\n", p); return; }
    for (int i = 0; i < art_w * art_h && !art_alpha; i++) art_alpha = art_px[i * 4 + 3] < 250;
    fprintf(stderr, "artwork: %s %dx%d%s\n", cfg.art, art_w, art_h, art_alpha ? " (with transparency: over the game)" : "");
}

/* the picture scaled to the height, bilinear */
static void art_draw(canvas_t *c, int ax, int aw)
{
    for (int y = 0; y < c->h; y++) {
        double sy = (y + 0.5) * art_h / c->h - 0.5; int y0 = (int)sy; double fy = sy - y0;
        if (y0 < 0) { y0 = 0; fy = 0; }
        int y1 = y0 + 1 < art_h ? y0 + 1 : y0;
        for (int x = ax < 0 ? 0 : ax; x < ax + aw && x < c->w; x++) {
            double sx = (x - ax + 0.5) * art_w / aw - 0.5; int x0 = (int)sx; double fx = sx - x0;
            if (x0 < 0) { x0 = 0; fx = 0; }
            int x1 = x0 + 1 < art_w ? x0 + 1 : x0;
            const uint8_t *a = art_px + (y0 * art_w + x0) * 4, *b = art_px + (y0 * art_w + x1) * 4,
                          *cc = art_px + (y1 * art_w + x0) * 4, *d = art_px + (y1 * art_w + x1) * 4;
            uint8_t *o = (uint8_t *)&c->px[y * c->w + x];
            for (int k = 0; k < 4; k++)
                o[k] = (uint8_t)((a[k] * (1 - fx) + b[k] * fx) * (1 - fy) + (cc[k] * (1 - fx) + d[k] * fx) * fy + 0.5);
        }
    }
}

/* ------------------------------------------------------------ shapes */
/* filled polygon, 4x4 supersampled */
static void poly(canvas_t *c, const double *xy, int n, int r, int g, int b, int a)
{
    double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    for (int i = 0; i < n; i++) { if (xy[2 * i] < x0) x0 = xy[2 * i]; if (xy[2 * i] > x1) x1 = xy[2 * i]; if (xy[2 * i + 1] < y0) y0 = xy[2 * i + 1]; if (xy[2 * i + 1] > y1) y1 = xy[2 * i + 1]; }
    for (int y = (int)y0; y <= (int)y1; y++) for (int x = (int)x0; x <= (int)x1; x++) {
        int cov = 0;
        for (int sj = 0; sj < 4; sj++) for (int si = 0; si < 4; si++) {
            double px = x + (si + 0.5) / 4, py = y + (sj + 0.5) / 4; int in = 0;
            for (int i = 0, j = n - 1; i < n; j = i++) {
                double xi = xy[2 * i], yi = xy[2 * i + 1], xj = xy[2 * j], yj = xy[2 * j + 1];
                if ((yi > py) != (yj > py) && px < (xj - xi) * (py - yi) / (yj - yi) + xi) in = !in;
            }
            cov += in;
        }
        if (cov) put(c, x, y, r, g, b, a * cov / 16);
    }
}
static void round_box(canvas_t *c, int x, int y, int w, int h, int rad, int r, int g, int b, int a)
{
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) {
        int dx = i < rad ? rad - i : i >= w - rad ? i - (w - rad - 1) : 0, dy = j < rad ? rad - j : j >= h - rad ? j - (h - rad - 1) : 0;
        double d = sqrt((double)dx * dx + dy * dy) - rad;
        int aa = d > 0.5 ? 0 : d < -0.5 ? a : (int)(a * (0.5 - d));
        if (aa) put(c, x + i, y + j, r, g, b, aa);
    }
}

/* one input: an arrow (U D B F, as facing right) or a button badge */
static int input_icon(canvas_t *c, font_t f, uint32_t code, int x, int y, int s, int draw)
{
    if (code == 1 || code == 2 || code == 4 || code == 8) {
        if (draw) {
            /* arrow pointing right, rotated */
            static const double shape[] = { 0.08, 0.40, 0.52, 0.40, 0.52, 0.18, 0.94, 0.5, 0.52, 0.82, 0.52, 0.60, 0.08, 0.60 };
            double xy[14]; double cx = x + s / 2.0, cy = y + s / 2.0;
            for (int i = 0; i < 7; i++) {
                double u = shape[2 * i] - 0.5, v = shape[2 * i + 1] - 0.5, X = u, Y = v;
                if (code == 8) { X = -u; Y = v; } else if (code == 4) { X = -v; Y = u; } else if (code == 1) { X = v; Y = -u; }
                xy[2 * i] = cx + X * s; xy[2 * i + 1] = cy + Y * s;
            }
            poly(c, xy, 7, 150, 215, 255, 255);
        }
        return s;
    }
    const char *lab = code == 0x1010 ? "P1" : code == 0x1020 ? "P2" : code == 0x1040 ? "K1" : code == 0x1080 ? "K2" : "?";
    int kick = code == 0x1040 || code == 0x1080;
    int tw = text_w(f, lab), w = tw + s / 2;
    if (w < s) w = s;
    if (draw) {
        round_box(c, x, y + s / 12, w, s - s / 6, s / 4, kick ? 40 : 150, kick ? 90 : 40, kick ? 170 : 20, 235);
        text(c, f, lab, x + (w - tw) / 2, y + (s - f.line) / 2, FLAT, 255, 240, 220);
    }
    return w;
}

/* ------------------------------------------------------------ panels */
typedef struct { canvas_t *c; int x0, x1, y, ybot, over, draw; } col_t;

static void col_text(col_t *k, font_t f, const char *s, int style, int r, int g, int b, int gap)
{
    if (text_w(f, s) > k->x1 - k->x0) k->over = 1;
    if (k->draw) text(k->c, f, s, k->x0, k->y, style, r, g, b);
    k->y += f.line + gap;
}
static void col_inputs(col_t *k, font_t fb, const move_t *m, int s, int gap)
{
    int x = k->x0 + s / 3, sp = s / 5;
    for (int i = 0; i < m->n; i++) { x += input_icon(k->c, fb, m->codes[i], x, k->y, s, k->draw) + sp; }
    if (x - sp > k->x1) k->over = 1;
    k->y += s + gap;
}

static const char *const L_SPECIALS[2] = { "SPECIAL MOVES", "MOSSE SPECIALI" };
static const char *const L_SPECIAL[2] = { "Special move", "Mossa speciale" };
static const char *const L_CHAIN[2] = { "KILLER CHAIN", "KILLER CHAIN" };
static const char *const L_OPEN[2] = { "Opening", "Apertura" };
static const char *const L_20[2] = { "then, 20 hits", "poi, 20 colpi" };
static const char *const L_40[2] = { "or 40 hits", "oppure 40 colpi" };
static const char *const L_BREAKER[2] = { "COMBO BREAKER", "COMBO BREAKER" };
static const char *const L_DEADLY[2] = { "DEADLY MOVE", "MOSSA MORTALE" };
static const char *const L_IDIOT[2] = { "IDIOT MOVE", "MOSSA IDIOTA" };
static const char *const L_NOTE1[2] = { "P1 P2 punch, K1 K2 kick (fast, strong): pad X Y, A B", "P1 P2 pugno, K1 K2 calcio (veloce, forte): pad X Y, A B" };
static const char *const L_NOTE2[2] = { "Arrows as facing right", "Frecce: rivolto a destra" };
static const char *const L_NOTE3[2] = { "Deadly and idiot move: match won, at the right distance",
                                        "Mosse mortale e idiota: a incontro vinto, alla distanza giusta" };

/* text wrapped at the column's width (only a single word too long makes it not fit) */
static void col_wrap(col_t *k, font_t f, const char *s, int r, int g, int b, int gap)
{
    char line[200] = "", word[96]; const char *p = s;
    while (*p) {
        int n = 0; while (*p == ' ') p++;
        while (*p && *p != ' ' && n < 95) word[n++] = *p++;
        word[n] = 0;
        if (!n) break;
        char trial[300]; snprintf(trial, sizeof trial, "%s%s%s", line, line[0] ? " " : "", word);
        if (line[0] && text_w(f, trial) > k->x1 - k->x0) { col_text(k, f, line, FLAT, r, g, b, 0); snprintf(line, sizeof line, "%s", word); }
        else snprintf(line, sizeof line, "%s", trial);
    }
    if (line[0]) col_text(k, f, line, FLAT, r, g, b, gap);
}
static void col_note(col_t *k, font_t f, const char *s, int gap) { col_wrap(k, f, s, 175, 160, 150, gap); }

static int panels_layout(col_t *L, col_t *R, int fs, int fighter)
{
    int lg = cfg.lang == 1;
    move_t mv[25]; int n = moves_of(fighter, mv, 25);
    font_t fName = font(&f_title, fs * 2), fHdr = font(&f_title, fs * 6 / 5), fMove = font(&f_body, fs),
           fSmall = font(&f_body, fs * 4 / 5), fBadge = font(&f_body, fs * 3 / 4);
    int gap = fs / 3, icon = fs * 6 / 5;
    L->over = R->over = 0;
    int ly = L->y, ry = R->y;
    /* left: who, and the specials */
    col_text(L, fName, moves_fighter_name[fighter], FLAME, 0, 0, 0, 0);
    col_text(L, fSmall, moves_fighter_title[lg][fighter], FLAT, 200, 185, 160, gap * 3);
    col_text(L, fHdr, L_SPECIALS[lg], FLAT, 255, 120, 70, gap);
    for (int i = 0; i < n; i++) if (mv[i].role == MR_SPECIAL) {
        col_wrap(L, fMove, mv[i].name ? mv[i].name : L_SPECIAL[lg], 255, 250, 240, gap / 2);
        col_inputs(L, fBadge, &mv[i], icon, gap * 2);
    }
    for (int i = 0; i < n; i++) if (mv[i].role == MR_BREAKER) {
        L->y += gap;
        col_text(L, fHdr, L_BREAKER[lg], FLAT, 255, 120, 70, gap);
        if (mv[i].name) col_wrap(L, fMove, mv[i].name, 255, 250, 240, gap / 2);
        col_inputs(L, fBadge, &mv[i], icon, gap * 2);
    }
    /* right: the killer chain, the breaker, the finishing moves, notes */
    col_text(R, fName, moves_fighter_name[fighter], FLAME, 0, 0, 0, gap * 3);
    static const int order[] = { MR_CHAIN, MR_CHAIN20, MR_CHAIN40, MR_DEADLY, MR_IDIOT };
    for (size_t o = 0; o < sizeof order / sizeof *order; o++)
        for (int i = 0; i < n; i++) if (mv[i].role == order[o]) {
            int r = order[o];
            if (r == MR_CHAIN) col_text(R, fHdr, L_CHAIN[lg], FLAT, 255, 120, 70, gap);
            if (r == MR_BREAKER) col_text(R, fHdr, L_BREAKER[lg], FLAT, 255, 120, 70, gap);
            if (r == MR_DEADLY) col_text(R, fHdr, L_DEADLY[lg], FLAT, 255, 120, 70, gap);
            if (r == MR_IDIOT) col_text(R, fHdr, L_IDIOT[lg], FLAT, 255, 120, 70, gap);
            const char *sub = r == MR_CHAIN ? L_OPEN[lg] : r == MR_CHAIN20 ? L_20[lg] : r == MR_CHAIN40 ? L_40[lg] : NULL;
            char line[128];
            if (sub && mv[i].name) snprintf(line, sizeof line, "%s: %s", sub, mv[i].name);
            else snprintf(line, sizeof line, "%s", sub ? sub : mv[i].name ? mv[i].name : "");
            if (line[0]) col_wrap(R, fMove, line, 255, 250, 240, gap / 2);
            col_inputs(R, fBadge, &mv[i], icon, gap * 2);
        }
    R->y += gap;
    col_note(R, fSmall, L_NOTE1[lg], gap);
    col_note(R, fSmall, L_NOTE2[lg], gap);
    if (fighter < 10) col_note(R, fSmall, L_NOTE3[lg], gap);
    int fits = L->y <= L->ybot && R->y <= R->ybot && !L->over && !R->over;
    L->y = ly; R->y = ry;
    return fits;
}

/* the side picture: artwork and panels, at the window's size. *over = the
 * artwork has transparency (to draw over the game). Returns 0 when there is
 * nothing to draw. */
static int panels_render(uint32_t *rgba, int w, int h, int vx, int vw, int fighter, int *over)
{
    canvas_t c = { rgba, w, h };
    memset(rgba, 0, (size_t)w * h * 4);
    art_load();
    *over = 0;
    int ax = 0, aw = w, have_art = art_px && art_h > 0;
    if (have_art) {
        aw = (int)((double)art_w * h / art_h + 0.5); ax = (w - aw) / 2;
        art_draw(&c, ax, aw);
        *over = art_alpha;
    }
    if (fighter < 0 || !cfg.panels) return have_art;
    /* the two columns */
    double side = (aw - h * 4.0 / 3.0) / 2;
    int gm = w / 160 + 2, zx[2][2], zy0, zy1;
    if (have_art && side > aw / 14.0) {
        zx[0][0] = (int)(ax + side * PANEL_X0); zx[0][1] = (int)(ax + side * PANEL_X1);
        zx[1][0] = (int)(ax + aw - side * PANEL_X1); zx[1][1] = (int)(ax + aw - side * PANEL_X0);
        zy0 = (int)(h * PANEL_Y0); zy1 = (int)(h * PANEL_Y1);
    } else {
        zx[0][0] = vx * 6 / 100; zx[0][1] = vx * 94 / 100;
        zx[1][0] = vx + vw + vx * 6 / 100; zx[1][1] = w - vx * 6 / 100;
        zy0 = h * 6 / 100; zy1 = h * 94 / 100;
    }
    if (zx[0][0] < gm) zx[0][0] = gm;
    if (zx[1][1] > w - gm) zx[1][1] = w - gm;
    if (zx[0][1] > vx - gm) zx[0][1] = vx - gm;
    if (zx[1][0] < vx + vw + gm) zx[1][0] = vx + vw + gm;
    int zw = zx[0][1] - zx[0][0] < zx[1][1] - zx[1][0] ? zx[0][1] - zx[0][0] : zx[1][1] - zx[1][0];
    if (zw < w / 22) return have_art;            /* no room at the sides */
    if (!have_art)
        for (int s = 0; s < 2; s++) {
            round_box(&c, zx[s][0], zy0, zx[s][1] - zx[s][0], zy1 - zy0, zw / 16, 210, 160, 70, 200);
            round_box(&c, zx[s][0] + 2, zy0 + 2, zx[s][1] - zx[s][0] - 4, zy1 - zy0 - 4, zw / 16, 18, 6, 8, 235);
        }
    int pad = zw / 14 + 2;
    col_t L = { &c, zx[0][0] + pad, zx[0][1] - pad, zy0 + pad, zy1 - pad, 0, 0 };
    col_t R = { &c, zx[1][0] + pad, zx[1][1] - pad, zy0 + pad, zy1 - pad, 0, 0 };
    int fs = (zw - 2 * pad) / 6; if (fs > h / 20) fs = h / 20;
    while (fs > 7 && !panels_layout(&L, &R, fs, fighter)) fs--;
    L.draw = R.draw = 1;
    panels_layout(&L, &R, fs, fighter);
    return 1;
}

int panels_frame(uint32_t *rgba, int w, int h, int vx, int vw, int fighter, int *over)
{
    fonts_init();
    return panels_render(rgba, w, h, vx, vw, fighter, over);
}
