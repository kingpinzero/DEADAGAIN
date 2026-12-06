/* widescreen.c - wider-than-4:3 fight scenes.
 *
 * Arena backgrounds are not panoramas: the game keeps one pre-rendered 320x200
 * view per camera position (about 90 per arena) and decodes the current one
 * every frame (arena_draw_background, 0x76bb1). Neighbouring views overlap,
 * shifted by a few pixels, so the area left and right of the current view can be
 * taken from views further along the camera path. The camera also moves forward
 * a little (parallax: the floor shifts more than the back wall), so the shift is
 * measured separately for every band of 8 rows, once per arena.
 *
 * Sprites that the game clips at the screen edge (decorations, a fighter
 * standing at the border) are drawn again, unclipped, by the game's own blitter
 * into a scratch buffer, and the part outside the 4:3 view is pasted in. */
#include "runtime.h"
#include <math.h>
#include "remaster.h"
#include <stdlib.h>
#include <string.h>

#define BAND 8
#define NBANDS (200 / BAND)
#define EDGE 12                    /* columns at the sides of a view that are not used */
#define MAXVIEWS 160

typedef struct {
    uint32_t base;                 /* guest address of the arena data */
    uint32_t sig;                  /* fingerprint of it: every arena is loaded at the same place */
    int n;                         /* number of views */
    uint8_t *views;                /* n * 64000 pixels: raw or cum, see mode */
    uint8_t *raw;                  /* each view on its own (0x0a = "keep") */
    uint8_t *cum;                  /* each view over the previous ones */
    int mode;                      /* what "keep" means here: -1 not known yet,
                                      0 transparent (the game cleared and drew a
                                      backdrop first), 1 the previous view (the
                                      game draws over the last frame) */
    int32_t *pos[2];               /* n * NBANDS: x position of each view, per band,
                                      measured near the left and the right edge
                                      (near and far things move differently) */
} arena_t;
static arena_t arena;

int ws_width = 320;                /* canvas width requested by the presenter (320 = off) */
uint8_t ws_canvas[WS_MAXW * 200];
int ws_canvas_w;                   /* width of the last composed canvas (320 = not wide) */
int16_t ws_owner[WS_MAXW * 200];   /* who drew each canvas pixel (see remaster.c) */
uint8_t ws_wrote[WS_MAXW * 200], ws_under[WS_MAXW * 200];
static uint32_t arena_signature(uint32_t base)
{
    uint32_t h = 2166136261u, n = RD32(base);
    if (n > MAXVIEWS * 4) n = MAXVIEWS * 4;
    for (uint32_t i = 0; i < n + 512; i++) { h ^= RD8(base + i); h *= 16777619u; }
    return h;
}
static uint32_t frame_bg_base; static int frame_bg_cam = -1000, frame_has_bg;
static int frame_bg_index;          /* draw-list items before the arena background: backdrops */
static uint8_t frame_under_bg[64000];  /* the frame just before the arena was drawn over it */

/* ------------------------------------------------------------ decoding */
static int decode_view(uint32_t base, int idx, uint8_t *out)
{
    uint32_t off = base + RD32(base + idx * 4);
    uint32_t src = off + 0x800;
    uint32_t ax = 0xffff; int dx = 0xa, o = 0;
#define NIB(b) do { if (ax == 0xffff) { uint32_t w = RD16(src); src += 2; ax = ((w | 0xffff0000u) >> 4); b = (int)(w & 15); } \
                    else { b = (int)(ax & 15); ax >>= 4; } } while (0)
    while (o < 64000) {
        int b, b2; NIB(b);
        if (b < 0xb) {
            int n = b + 1; NIB(b2);
            int dl = RD8(off + (uint32_t)((((dx - 0xa) & 0xff) << 4) + b2));
            for (int k = 0; k < n && o < 64000; k++) out[o++] = (uint8_t)dl;
            dx = dl;
        } else {
            for (int k = 0; k < b - 0xa && o < 64000; k++) {
                NIB(b2);
                int dl = RD8(off + (uint32_t)((((dx - 0xa) & 0xff) << 4) + b2));
                out[o++] = (uint8_t)dl; dx = dl;
            }
        }
        if (src - off > 0x40000) return 0;      /* runaway: not a valid view */
    }
#undef NIB
    return 1;
}

/* horizontal shift of view b relative to view a over one band: b[c] == a[c + s] */
static int band_shift(const uint8_t *a, const uint8_t *b, int band, int c0, int c1, int *confident)
{
    int best = 0, best_e = 1 << 30, worst_e = 0;
    for (int s = -12; s <= 12; s++) {
        int e = 0, cnt = 0;
        for (int y = band * BAND; y < band * BAND + BAND; y++)
            for (int c = c0; c < c1; c += 2) {
                int ca = c + s;
                if (ca < 0 || ca >= 320) continue;
                e += a[y * 320 + ca] != b[y * 320 + c]; cnt++;
            }
        e = cnt ? e * 1000 / cnt : 1000;
        if (e < best_e) { best_e = e; best = s; }
        if (e > worst_e) worst_e = e;
    }
    *confident = worst_e - best_e > 150;      /* flat or black bands give no signal */
    return best;
}

static void arena_prepare(uint32_t base)
{
    free(arena.raw); free(arena.cum); free(arena.pos[0]); free(arena.pos[1]); memset(&arena, 0, sizeof arena);
    arena.mode = -1;
    arena.base = base; arena.sig = arena_signature(base);
    int n = (int)(RD32(base) / 4);
    if (getenv("PFD_WS_DEBUG")) fprintf(stderr, "ws: prepare %08x (%d entries) at %llums\n", base, n, (unsigned long long)(plat_ticks_us() / 1000));
    if (n < 2 || n > MAXVIEWS) return;
    arena.views = arena.raw = malloc((size_t)n * 64000);
    int ok = 0;
    for (int i = 0; i < n; i++) { if (!decode_view(base, i, arena.raw + (size_t)i * 64000)) break; ok = i + 1; }
    if (ok < n) ok--;                          /* the last entry is not always a complete view */
    /* some tables end with an entry that decodes to noise: drop views much
     * busier than the typical one */
    if (ok > 4) {
        int busy[MAXVIEWS], sorted[MAXVIEWS];
        for (int i = 0; i < ok; i++) {
            const uint8_t *v = arena.raw + (size_t)i * 64000; int b = 0;
            for (int p = 1; p < 64000; p++) b += v[p] != v[p - 1];
            busy[i] = sorted[i] = b;
        }
        for (int i = 1; i < ok; i++) for (int j = i; j > 0 && sorted[j] < sorted[j - 1]; j--) { int t = sorted[j]; sorted[j] = sorted[j - 1]; sorted[j - 1] = t; }
        int med = sorted[ok / 2];
        while (ok > 2 && busy[ok - 1] > med * 3 / 2 + 1000) ok--;
    }
    arena.n = ok;
    /* the views drawn one over the other, for arenas whose "keep" pixels mean
     * "as in the previous view"; also the better input for measuring shifts */
    arena.cum = malloc((size_t)(ok > 0 ? ok : 1) * 64000);
    for (int i = 0; i < ok; i++) {
        const uint8_t *r = arena.raw + (size_t)i * 64000; uint8_t *c = arena.cum + (size_t)i * 64000;
        for (int p = 0; p < 64000; p++) c[p] = r[p] != 0x0a || !i ? r[p] : c[p - 64000];
    }
    for (int side = 0; side < 2; side++) {
    int32_t *pos = arena.pos[side] = calloc((size_t)(ok > 0 ? ok : 1) * NBANDS, sizeof(int32_t));
    int c0 = side ? 200 : 16, c1 = side ? 304 : 120;
    for (int i = 1; i < ok; i++) {
        const uint8_t *a = arena.cum + (size_t)(i - 1) * 64000, *b = arena.cum + (size_t)i * 64000;
        int sh[NBANDS], conf[NBANDS], frame_sum = 0, frame_cnt = 0;
        for (int k = 0; k < NBANDS; k++) { sh[k] = band_shift(a, b, k, c0, c1, &conf[k]); if (conf[k]) { frame_sum += sh[k]; frame_cnt++; } }
        for (int k = 0; k < NBANDS; k++) if (!conf[k]) {
            /* borrow from the nearest confident band, or the view's average */
            int d, v = frame_cnt ? (frame_sum + frame_cnt / 2) / frame_cnt : 0;
            for (d = 1; d < NBANDS; d++) {
                if (k - d >= 0 && conf[k - d]) { v = sh[k - d]; break; }
                if (k + d < NBANDS && conf[k + d]) { v = sh[k + d]; break; }
            }
            sh[k] = v;
        }
        /* a band that disagrees with both neighbours is a measuring error (it
         * shows as blocks at the sides): median of three */
        int sm[NBANDS];
        for (int k = 0; k < NBANDS; k++) {
            int a3 = sh[k > 0 ? k - 1 : k], b3 = sh[k], c3 = sh[k < NBANDS - 1 ? k + 1 : k];
            sm[k] = a3 > b3 ? (b3 > c3 ? b3 : a3 > c3 ? c3 : a3) : (a3 > c3 ? a3 : b3 > c3 ? c3 : b3);
        }
        memcpy(sh, sm, sizeof sh);
        for (int k = 0; k < NBANDS; k++) pos[i * NBANDS + k] = pos[(i - 1) * NBANDS + k] + sh[k];
    }
    }
    fprintf(stderr, "widescreen: arena at %08x, %d views\n", base, ok);
}

void hook_arena_draw_background(void)
{
    uint32_t base = RD32(ESP + 4);
    int cam = (int32_t)RD32(ESP + 12);
    if (base != arena.base || arena_signature(base) != arena.sig) arena_prepare(base);
    frame_bg_base = base; frame_bg_cam = cam; frame_has_bg = 1; frame_bg_index = remaster_draw_index();
    /* what the arena's transparent pixels let through: clear colour, sky
     * pictures, backdrop sprites */
    uint32_t dest = RD32(ESP + 8);
    for (int i = 0; i < 64000; i++) frame_under_bg[i] = MEM[(dest + (uint32_t)i) & MEM_MASK];
    /* what do "keep" pixels show: what was drawn before (a backdrop) or the
     * previous view? Compare, at those pixels, the frame before the draw with
     * the views drawn one over the other */
    /* (not on the first frames: the fight fades in from a black screen) */
    static int calls; static uint32_t calls_sig;
    if (calls_sig != arena.sig) { calls_sig = arena.sig; calls = 0; }
    if (arena.mode < 0 && cam >= 0 && cam < arena.n && ++calls > 20) {
        const uint8_t *r = arena.raw + (size_t)cam * 64000, *c = arena.cum + (size_t)cam * 64000;
        int keep = 0, same = 0;
        for (int i = 0; i < 64000; i++) if (r[i] == 0x0a) { keep++; same += frame_under_bg[i] == c[i]; }
        if (keep < 500 || calls > 40) arena.mode = 1;
        else if (same * 10 > keep * 6) arena.mode = 1;
        else if (same * 10 < keep * 2) arena.mode = 0;
        if (arena.mode >= 0) {
            arena.views = arena.mode ? arena.cum : arena.raw;
            fprintf(stderr, "widescreen: arena keeps %s\n", arena.mode ? "the previous view" : "the backdrop");
        }
    }
}
void hook_arena_draw_background_exit(void) { }

/* ----------------------------------------------------------- composition */
/* do views j and k agree where they overlap in this band? A wrong position
 * estimate (flat sky, fog) shows up as a poor match; such views are not used. */
static int match_at(int j, int k, int band, int pj, int pk, int side, int *total)
{
    int lo = pj > pk ? pj : pk, hi = (pj < pk ? pj : pk) + 320, same = 0;
    /* only near the edge the positions were measured at */
    if (side < 0 && hi > lo + 110) hi = lo + 110;
    if (side > 0 && lo < hi - 110) lo = hi - 110;
    *total = 0;
    for (int y = band * BAND; y < band * BAND + BAND; y += 2)
        for (int X = lo + 2; X < hi - 2; X += 3) {
            uint8_t a = arena.views[(size_t)j * 64000 + y * 320 + (X - pj)];
            uint8_t b = arena.views[(size_t)k * 64000 + y * 320 + (X - pk)];
            if (a == 0 || a == 0x0a || b == 0 || b == 0x0a) continue;
            (*total)++; same += a == b;
        }
    return same;
}
/* do views j and k agree where they overlap in this band, and clearly better
 * than with another offset? Flat or streaky content (sky, fog) matches at any
 * offset: there the position estimate means nothing and the view isn't used. */
static int views_agree(int j, int k, int band, const int32_t *pos, int cam, int side)
{
    int pj = pos[j * NBANDS + band], pk = pos[k * NBANDS + band], t, t2;
    /* views far along the camera path can be incomplete (only some tiles
     * drawn, the rest "keep"): much more "keep" than the current view = not used */
    int kj = 0, kk = 0;
    for (int y = band * BAND; y < band * BAND + BAND; y++)
        for (int x = 0; x < 320; x += 2) {
            kj += arena.views[(size_t)j * 64000 + y * 320 + x] == 0x0a;
            kk += arena.views[(size_t)cam * 64000 + y * 320 + x] == 0x0a;
        }
    if (kj > kk + kk / 2 + 24) return 0;
    int same = match_at(j, k, band, pj, pk, side, &t);
    if (t < 16 || same * 2 < t) return 0;
    for (int d = -6; d <= 6; d += 12) {
        int s2 = match_at(j, k, band, pj + d, pk, side, &t2);
        if (t2 >= 16 && s2 * 100 / t2 > same * 100 / t - 15) return 0;
    }
    return 1;
}

/* ----------------------------------------------------------- composition */
/* the offset (view j column = current view column + off) that best continues
 * the current view's edge strip, searched around the estimate */
static int refine_offset(int cam, int j, int band, int side, int est)
{
    const uint8_t *a = arena.views + (size_t)cam * 64000, *b = arena.views + (size_t)j * 64000;
    int c0 = side < 0 ? 2 : 270, c1 = side < 0 ? 50 : 318;
    int best = est, best_e = 1 << 30, worst_e = 0;
    for (int off = est - 12; off <= est + 12; off++) {
        if (c0 + off < 0 || c1 + off > 320) continue;
        int e = 0, cnt = 0;
        for (int y = band * BAND; y < band * BAND + BAND; y++)
            for (int c = c0; c < c1; c++) {
                uint8_t p = a[y * 320 + c], q = b[y * 320 + c + off];
                if (p == 0x0a || q == 0x0a) continue;
                e += p != q; cnt++;
            }
        if (cnt < 64) continue;
        e = e * 1000 / cnt;
        if (e < best_e || (e == best_e && abs(off - est) < abs(best - est))) { best_e = e; best = off; }
        if (e > worst_e) worst_e = e;
    }
    return worst_e - best_e > 100 ? best : est;     /* no clear answer: keep the estimate */
}

/* darker versions of each palette colour: dark[l][c], l = 0..8 (8 = black) */
static uint8_t dark[9][256];
static void build_dark(const uint8_t *pal)
{
    static uint8_t last[768]; static int built;
    if (built && !memcmp(last, pal, 768)) return;
    memcpy(last, pal, 768); built = 1;
    for (int l = 0; l <= 8; l++)
        for (int c = 0; c < 256; c++) {
            int r = pal[c * 3] * (8 - l) / 8, g = pal[c * 3 + 1] * (8 - l) / 8, b = pal[c * 3 + 2] * (8 - l) / 8;
            int best = c, be = 1 << 30;
            for (int k = 0; k < 256; k++) {
                int dr = pal[k * 3] - r, dg = pal[k * 3 + 1] - g, db = pal[k * 3 + 2] - b, e = dr * dr + dg * dg + db * db;
                if (e < be) { be = e; best = k; }
            }
            dark[l][c] = (uint8_t)best;
        }
}

/* fill the holes of a row outside the centre (have[c] == 0): past the end of
 * what was ever rendered the last real pixel fades to black. (A mirror image
 * looked richer but moves the wrong way when the camera or the zoom moves.) */
#define FADE 24
static void fade_fill(uint8_t *row, const uint8_t *have, int W, int ext)
{
    for (int side = -1; side <= 1; side += 2) {
        int c = side < 0 ? ext - 1 : ext + 320, d = 0;
        uint8_t last = row[c - side];
        for (; c >= 0 && c < W; c += side) {
            if (have[c]) { last = row[c]; d = 0; continue; }
            d++;
            int l = d * 8 / FADE; if (l > 8) l = 8;
            row[c] = last == 0x0a ? 0x0a : dark[l][last];
        }
    }
}

/* The frame of a fight is: clear (colour 0x10), backdrop sprites, the arena view
 * (0x0a = transparent), then fighters, effects and HUD. The sides are built in
 * the same layers: backdrops drawn unclipped, the view from neighbouring camera
 * positions, then the sprites that cross the edges. */
void ws_compose(uint32_t backbuf, uint32_t shown)
{
    /* built aside: the game's blitter (called below) can let the presenter run,
     * which must still find the previous canvas */
    static uint8_t work[WS_MAXW * 200], back[WS_MAXW * 200], back_have[WS_MAXW * 200];
    static uint8_t pix[64000], mask[64000];
    int W = ws_width, ext = (W - 320) / 2;
    int cam = frame_bg_cam;
    /* the game may flip more than once per arena draw (and skips drawing when
     * it runs late): the arena counts as on screen for a short while */
    static uint64_t bg_time; uint64_t now = plat_ticks_us();
    if (frame_has_bg) bg_time = now;
    frame_has_bg = 0;
    /* some arenas are not redrawn every frame (the game only repairs what the
     * sprites covered): the arena is on screen as long as the picture still
     * shows the last view drawn */
    int showing = now - bg_time <= 200000;
    if (!showing && arena.n && cam >= 0 && cam < arena.n && W > 320) {
        const uint8_t *v = arena.views + (size_t)cam * 64000;
        int same = 0, total = 0;
        for (int y = 2; y < 200; y += 4)
            for (int x = 2; x < 320; x += 4) {
                uint8_t a = v[y * 320 + x];
                if (a == 0x0a) continue;
                total++; same += MEM[(backbuf + (uint32_t)(y * 320 + x)) & MEM_MASK] == a;
            }
        showing = total > 200 && same * 2 > total;
    }
    if (W <= 320 || !showing || frame_bg_base != arena.base || cam < 0 || cam >= arena.n || arena.mode < 0) {
        /* while an arena is on screen, say why the frame stays 4:3 (once a second) */
        static uint64_t said;
        if (W > 320 && arena.n && now - bg_time < 30000000 && now - said > 1000000) {
            said = now;
            fprintf(stderr, "widescreen: 4:3 frame: width %d, showing %d, arena drawn %dms ago, base %x/%x, camera %d/%d, mode %d\n",
                    W, showing, (int)((now - bg_time) / 1000), frame_bg_base, arena.base, cam, arena.n, arena.mode);
        }
        ws_canvas_w = 320;
        return;
    }
    int nback = frame_bg_index < frame_count ? frame_bg_index : frame_count;
    /* the renderer's void around the modelled scene: colour 0 (dark purple) and
     * the shades next to it; never meant to be seen */
    uint8_t pal[768], is_void[256];
    video_palette_rgb(pal);
    build_dark(pal);
    int purple_void = pal[2] >= 40 && pal[2] > pal[0] + 10 && pal[2] > pal[1] + 30;   /* not every palette has it */
    for (int i = 0; i < 256; i++) {
        int dr = pal[i * 3] - pal[0], dg = pal[i * 3 + 1] - pal[1], db = pal[i * 3 + 2] - pal[2];
        is_void[i] = purple_void && dr * dr + dg * dg + db * db < 24 * 24;
    }

    /* layer 1: what lies behind the arena: in the middle exactly what the game
     * had drawn before it (clear colour, sky, backdrops); at the sides the
     * backdrop sprites drawn unclipped, fading to black past them */
    memset(back, 0x10, (size_t)W * 200);
    memset(back_have, 0, (size_t)W * 200);
    for (int y = 0; y < 200; y++) {
        /* (when the game draws over the last frame, that holds old sprites) */
        if (arena.mode == 0) memcpy(back + y * W + ext, frame_under_bg + y * 320, 320);
        memset(back_have + y * W + ext, 1, 320);
    }
    for (int i = 0; i < nback; i++) {
        const draw_item_t *d = &frame_list[i];
        int left = d->flip ? d->x - d->w + 1 : d->x;
        if (d->dest != backbuf || (left >= 0 && left + d->w <= 320) || !render_unclipped(d, pix, mask)) continue;
        for (int y = 0; y < d->h; y++) {
            int sy = d->y + y; if (sy < 0 || sy >= 200) continue;
            for (int x = 0; x < d->w; x++) {
                int sx = left + x, cx = sx + ext;
                if ((sx >= 0 && sx < 320) || cx < 0 || cx >= W || !mask[y * d->w + x]) continue;
                back[sy * W + cx] = pix[y * d->w + x]; back_have[sy * W + cx] = 1;
            }
        }
    }
    for (int y = 0; y < 200; y++) fade_fill(back + y * W, back_have + y * W, W, ext);

    /* layer 2: the arena view, from the camera positions next to this one.
     * For each side one view is used for the whole height, so that the side
     * is one coherent picture (per band, different views give blocks where
     * near and far things move differently, as with columns in a library):
     * per band, the views that can be used form a chain of neighbours that
     * agree with each other; each band names the nearest one reaching the
     * outer edge; the side takes the most named. Its exact offset in each
     * band comes from matching the strip along the screen's edge, so the
     * seam is continuous. Bands it can't serve fade to black. */
    int sel_view[2], sel_off[2][NBANDS];
    for (int s2 = 0; s2 < 2; s2++) {
        int side = s2 ? 1 : -1;
        const int32_t *pos = arena.pos[s2];
        int chain[NBANDS], want[NBANDS], votes[MAXVIEWS] = { 0 };
        for (int band = 0; band < NBANDS; band++) {
            int last = cam;
            for (int j = cam + side; j >= 0 && j < arena.n; j += side) { if (!views_agree(j, last, band, pos, cam, side)) break; last = j; }
            chain[band] = last;
            int x0 = pos[cam * NBANDS + band], outer = x0 + (side < 0 ? -ext : 320 + ext - 1);
            want[band] = last;
            for (int j = cam + side; j != last + side; j += side) {
                int lx = outer - pos[j * NBANDS + band];
                if (lx >= EDGE && lx < 320 - EDGE) { want[band] = j; break; }
            }
            if (want[band] != cam) votes[want[band]]++;
        }
        int best = cam, bv = 0;
        for (int j = 0; j < arena.n; j++) if (votes[j] > bv || (votes[j] == bv && bv && abs(j - cam) < abs(best - cam))) { bv = votes[j]; best = j; }
        sel_view[s2] = best;
        for (int band = 0; band < NBANDS; band++) {
            /* usable in this band if inside its chain */
            int ok = best != cam && (side < 0 ? best >= chain[band] : best <= chain[band]);
            int x0 = pos[cam * NBANDS + band];
            sel_off[s2][band] = ok ? refine_offset(cam, best, band, side, x0 - pos[best * NBANDS + band]) : 1 << 20;
        }
    }
    static uint8_t row[WS_MAXW], have[WS_MAXW];
    for (int y = 0; y < 200; y++) {
        int band = y / BAND;
        const uint8_t *cur = arena.views + (size_t)cam * 64000 + y * 320;
        memset(have, 0, W);
        for (int x = 0; x < 320; x++) { row[ext + x] = cur[x]; have[ext + x] = !is_void[cur[x]]; }
        for (int s2 = 0; s2 < 2; s2++) {
            int jsel = sel_view[s2], off = sel_off[s2][band];
            if (off == 1 << 20) continue;
            for (int c = 0; c < ext; c++) {
                int col = s2 ? 320 + c : -ext + c;            /* column relative to the current view */
                int cx = s2 ? ext + 320 + c : c;
                int lx = col + off;
                if (lx < EDGE || lx >= 320 - EDGE) continue;
                uint8_t v = arena.views[(size_t)jsel * 64000 + y * 320 + lx];
                if (!is_void[v]) { row[cx] = v; have[cx] = 1; }
            }
        }
        fade_fill(row, have, W, ext);
        uint8_t *out = work + y * W;
        for (int c = 0; c < W; c++) out[c] = row[c] != 0x0a ? row[c] : back[y * W + c];
    }

    /* centre: the game's own frame */
    static int16_t own[WS_MAXW * 200]; static uint8_t wrote[WS_MAXW * 200], under[WS_MAXW * 200];
    for (int i = 0; i < W * 200; i++) own[i] = -1;
    for (int y = 0; y < 200; y++) {
        memcpy(work + y * W + ext, MEM + ((shown + (uint32_t)y * 320) & MEM_MASK), 320);
        if (!frame_owner_valid) continue;
        memcpy(own + y * W + ext, frame_owner + y * 320, 320 * sizeof *own);
        memcpy(wrote + y * W + ext, frame_wrote + y * 320, 320);
        memcpy(under + y * W + ext, frame_under + y * 320, 320);
    }

    /* layer 3: fighters, effects and HUD crossing the edges, in drawing order */
    for (int i = nback; i < frame_count; i++) {
        const draw_item_t *d = &frame_list[i];
        if (d->dest != backbuf) continue;
        int left = d->flip ? d->x - d->w + 1 : d->x, right = left + d->w;
        if (left >= 0 && right <= 320) continue;
        if (!render_unclipped(d, pix, mask)) continue;
        for (int y = 0; y < d->h; y++) {
            int sy = d->y + y; if (sy < 0 || sy >= 200) continue;
            for (int x = 0; x < d->w; x++) {
                int sx = left + x;
                if (sx >= 0 && sx < 320) continue;        /* the game drew that part already */
                int cx = sx + ext; if (cx < 0 || cx >= W) continue;
                if (!mask[y * d->w + x]) continue;
                int p = sy * W + cx;
                under[p] = work[p]; work[p] = wrote[p] = pix[y * d->w + x]; own[p] = (int16_t)i;
            }
        }
    }
    /* the game leaves junk in column 0 (unseen at 320 wide, a dotted line
     * in the middle of a wide picture) */
    for (int y = 0; y < 200; y++) work[y * W + ext] = work[y * W + ext + 1];
    memcpy(ws_canvas, work, (size_t)W * 200);
    memcpy(ws_owner, own, (size_t)W * 200 * sizeof *own);
    memcpy(ws_wrote, wrote, (size_t)W * 200); memcpy(ws_under, under, (size_t)W * 200);
    ws_canvas_w = W;
}

/* the middle of the canvas as the game finally showed it (after its screen
 * effects); the sides stay as composed */
void ws_shown(const uint8_t *frame)
{
    int W = ws_canvas_w, ext = (W - 320) / 2;
    if (W <= 320) return;
    for (int y = 0; y < 200; y++) { memcpy(ws_canvas + y * W + ext, frame + y * 320, 320); ws_canvas[y * W + ext] = frame[y * 320 + 1]; }
}

/* The game zooms the fight picture (and shakes it, and shows it small in a
 * few scenes) by drawing the 320x200 frame as a textured quad: corners q[0..7]
 * = top left, top right, bottom right, bottom left, in screen pixels. The wide
 * canvas gets the same treatment, the quad extended to its width, so the sides
 * zoom with the middle. (Affine, from three corners: the game's quads are
 * rectangles, possibly shifted.) */
void ws_warp(const int *q)
{
    int W = ws_canvas_w, ext = (W - 320) / 2;
    if (W <= 320) return;
    static uint8_t src[WS_MAXW * 200];
    memcpy(src, ws_canvas, (size_t)W * 200);
    /* screen = TL + U * u + V * v, with u in source pixels across 320, v across 200 */
    double ux = (q[2] - q[0]) / 320.0, uy = (q[3] - q[1]) / 320.0;
    double vx = (q[6] - q[0]) / 200.0, vy = (q[7] - q[1]) / 200.0;
    double det = ux * vy - uy * vx;
    if (det > -1e-6 && det < 1e-6) return;
    for (int y = 0; y < 200; y++) {
        double dy = y + 0.5 - q[1];
        for (int x = -ext; x < 320 + ext; x++) {
            double dx = x + 0.5 - q[0];
            double u = (dx * vy - dy * vx) / det, v = (ux * dy - uy * dx) / det;
            int su = (int)floor(u) + ext, sv = (int)floor(v);
            ws_canvas[y * W + x + ext] = su >= 0 && su < W && sv >= 0 && sv < 200 ? src[sv * W + su] : 0x10;
        }
    }
    /* the HD layer can't follow a zoom */
    for (int i = 0; i < W * 200; i++) ws_owner[i] = -1;
}

/* The game's zoom (an option): fn_64acd copies the frame to the screen
 * enlarged, cropping z columns (half on each side) and z rows (3/4 at the
 * top); the top 43 rows, with the HUD, come from a buffer of their own. The
 * same mapping, extended to the canvas width, keeps the sides in step with
 * the middle, which is taken as the game drew it. */
void ws_zoom(int z, const uint8_t *shown)
{
    int W = ws_canvas_w, ext = (W - 320) / 2;
    if (W <= 320) return;
    if (z <= 0 || z >= 160) { ws_shown(shown); return; }
    static uint8_t src[WS_MAXW * 200];
    memcpy(src, ws_canvas, (size_t)W * 200);
    for (int y = 0; y < 200; y++) {
        int sy = (200 - z) * y / 200 + (z * 3 >> 2);
        if (sy > 199) sy = 199;
        for (int x = -ext; x < 320 + ext; x++) {
            int sx = z / 2 + (int)floor((double)x * (320 - z) / 320.0) + ext;
            ws_canvas[y * W + x + ext] = sx >= 0 && sx < W ? src[sy * W + sx] : 0x10;
        }
        /* the middle exactly as the game drew it */
        memcpy(ws_canvas + y * W + ext, shown + y * 320, 320);
    }
    for (int i = 0; i < W * 200; i++) ws_owner[i] = -1;
}
