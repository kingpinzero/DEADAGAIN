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
#include "remaster.h"
#include <stdlib.h>
#include <string.h>

#define BAND 8
#define NBANDS (200 / BAND)
#define EDGE 12                    /* columns at the sides of a view that are not used */
#define MAXVIEWS 160

typedef struct {
    uint32_t base;                 /* guest address of the arena data */
    int n;                         /* number of views */
    uint8_t *views;                /* n * 64000 decoded pixels (0x0a = transparent) */
    int32_t *pos;                  /* n * NBANDS: x position of each view, per band */
} arena_t;
static arena_t arena;

int ws_width = 320;                /* canvas width requested by the presenter (320 = off) */
uint8_t ws_canvas[WS_MAXW * 200];
int ws_canvas_w;                   /* width of the last composed canvas (320 = not wide) */
static uint32_t frame_bg_base; static int frame_bg_cam = -1000, frame_has_bg;
static int frame_bg_index;          /* draw-list items before the arena background: backdrops */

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
static int band_shift(const uint8_t *a, const uint8_t *b, int band, int *confident)
{
    int best = 0, best_e = 1 << 30, worst_e = 0;
    for (int s = -12; s <= 12; s++) {
        int e = 0, cnt = 0;
        for (int y = band * BAND; y < band * BAND + BAND; y++)
            for (int c = 16; c < 304; c += 2) {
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
    free(arena.views); free(arena.pos); memset(&arena, 0, sizeof arena);
    arena.base = base;
    int n = (int)(RD32(base) / 4);
    if (getenv("PFD_WS_DEBUG")) fprintf(stderr, "ws: prepare %08x (%d entries) at %llums\n", base, n, (unsigned long long)(plat_ticks_us() / 1000));
    if (n < 2 || n > MAXVIEWS) return;
    arena.views = malloc((size_t)n * 64000);
    int ok = 0;
    for (int i = 0; i < n; i++) { if (!decode_view(base, i, arena.views + (size_t)i * 64000)) break; ok = i + 1; }
    if (ok < n) ok--;                          /* the last entry is not always a complete view */
    arena.n = ok;
    arena.pos = calloc((size_t)(ok > 0 ? ok : 1) * NBANDS, sizeof(int32_t));
    for (int i = 1; i < ok; i++) {
        const uint8_t *a = arena.views + (size_t)(i - 1) * 64000, *b = arena.views + (size_t)i * 64000;
        int sh[NBANDS], conf[NBANDS], frame_sum = 0, frame_cnt = 0;
        for (int k = 0; k < NBANDS; k++) { sh[k] = band_shift(a, b, k, &conf[k]); if (conf[k]) { frame_sum += sh[k]; frame_cnt++; } }
        for (int k = 0; k < NBANDS; k++) if (!conf[k]) {
            /* borrow from the nearest confident band, or the view's average */
            int d, v = frame_cnt ? (frame_sum + frame_cnt / 2) / frame_cnt : 0;
            for (d = 1; d < NBANDS; d++) {
                if (k - d >= 0 && conf[k - d]) { v = sh[k - d]; break; }
                if (k + d < NBANDS && conf[k + d]) { v = sh[k + d]; break; }
            }
            sh[k] = v;
        }
        for (int k = 0; k < NBANDS; k++) arena.pos[i * NBANDS + k] = arena.pos[(i - 1) * NBANDS + k] + sh[k];
    }
    fprintf(stderr, "widescreen: arena at %08x, %d views\n", base, ok);
}

void hook_arena_draw_background(void)
{
    uint32_t base = RD32(ESP + 4);
    int cam = (int32_t)RD32(ESP + 12);
    if (base != arena.base) arena_prepare(base);
    frame_bg_base = base; frame_bg_cam = cam; frame_has_bg = 1; frame_bg_index = remaster_draw_index();
}
void hook_arena_draw_background_exit(void) { }

/* --------------------------------------------------- sprites at the edges */
#define SCRATCH 0x03c00000u

/* draw one item unclipped into a 320x200 scratch area with the game's blitter,
 * twice over different backgrounds to find its transparent pixels */
static int render_unclipped(const draw_item_t *d, uint8_t *pix, uint8_t *mask)
{
    if (d->w <= 0 || d->h <= 0 || d->w > 320 || d->h > 200) return 0;
    int x = d->flip ? d->w - 1 : 0;           /* flipped sprites are positioned by their right edge */
    static uint8_t a[64000];
    regs_t saved = R; lazyflags_t fl = FL;
    uint16_t segs[6]; memcpy(segs, SEG, sizeof segs);
    for (int pass = 0; pass < 2; pass++) {
        memset(MEM + SCRATCH, pass ? 0x55 : 0xaa, 64000);
        ESP -= 0x400;
        PUSH32((uint32_t)d->param); PUSH32((uint32_t)d->mode); PUSH32(SCRATCH); PUSH32(d->sprite);
        PUSH32((uint32_t)d->flip); PUSH32(0); PUSH32((uint32_t)x);
        PUSH32(0xdeadbeef);
        EBX = (uint32_t)x;                       /* the blitter reads EBX uninitialised in mode 0 */
        remaster_quiet = 1;
        call_guest(A(0x26c10));
        remaster_quiet = 0;
        if (pass == 0) memcpy(a, MEM + SCRATCH, 64000);
        else for (int i = 0; i < d->w * d->h; i++) {
            int o = (i / d->w) * 320 + i % d->w;
            uint8_t v = MEM[SCRATCH + o];
            pix[i] = a[o]; mask[i] = a[o] == v;
        }
        R = saved;
    }
    FL = fl; for (int s = 0; s < 6; s++) set_seg(s, segs[s]);
    return 1;
}

/* ----------------------------------------------------------- composition */
/* do views j and k agree where they overlap in this band? A wrong position
 * estimate (flat sky, fog) shows up as a poor match; such views are not used. */
static int match_at(int j, int k, int band, int pj, int pk, int *total)
{
    int lo = pj > pk ? pj : pk, hi = (pj < pk ? pj : pk) + 320, same = 0;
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
static int views_agree(int j, int k, int band)
{
    int pj = arena.pos[j * NBANDS + band], pk = arena.pos[k * NBANDS + band], t, t2;
    int same = match_at(j, k, band, pj, pk, &t);
    if (t < 16 || same * 2 < t) return 0;
    for (int d = -6; d <= 6; d += 12) {
        int s2 = match_at(j, k, band, pj + d, pk, &t2);
        if (t2 >= 16 && s2 * 100 / t2 > same * 100 / t - 15) return 0;
    }
    return 1;
}

/* ----------------------------------------------------------- composition */
/* fill the holes of a row (have[c] == 0) outside the centre by mirroring what
 * is next to them: past the end of what was ever rendered, a reflection reads
 * better than a flat colour */
static void mirror_fill(uint8_t *row, const uint8_t *have, int W, int ext)
{
    for (int side = -1; side <= 1; side += 2) {
        int g = side < 0 ? ext - 1 : ext + 320;            /* first column of the gap */
        while (g >= 0 && g < W && have[g]) g += side;
        int e = g - side;                                  /* mirror axis: last good column */
        for (int c = g; c >= 0 && c < W; c += side) {
            if (have[c]) continue;
            int m = 2 * e - c;
            while (m >= 0 && m < W && !have[m]) m -= side;  /* holes: step back towards the centre */
            if (m < 0 || m >= W) m = e;
            row[c] = row[m];
        }
    }
}

/* The frame of a fight is: clear (colour 0x10), backdrop sprites, the arena view
 * (0x0a = transparent), then fighters, effects and HUD. The sides are built in
 * the same layers: backdrops drawn unclipped, the view from neighbouring camera
 * positions, then the sprites that cross the edges. */
void ws_compose(uint32_t backbuf)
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
    if (W <= 320 || now - bg_time > 200000 || frame_bg_base != arena.base || cam < 0 || cam >= arena.n) {
        ws_canvas_w = 320;
        return;
    }
    int nback = frame_bg_index < frame_count ? frame_bg_index : frame_count;
    /* the renderer's void around the modelled scene: colour 0 (dark purple) and
     * the shades next to it; never meant to be seen */
    uint8_t pal[768], is_void[256];
    video_palette_rgb(pal);
    for (int i = 0; i < 256; i++) {
        int dr = pal[i * 3] - pal[0], dg = pal[i * 3 + 1] - pal[1], db = pal[i * 3 + 2] - pal[2];
        is_void[i] = i == 0 || (pal[2] > pal[1] + 30 && dr * dr + dg * dg + db * db < 24 * 24);
    }

    /* layer 1: clear colour and backdrops */
    memset(back, 0x10, (size_t)W * 200);
    memset(back_have, 0, (size_t)W * 200);
    for (int y = 0; y < 200; y++) memset(back_have + y * W + ext, 1, 320);
    for (int i = 0; i < nback; i++) {
        const draw_item_t *d = &frame_list[i];
        if (d->dest != backbuf || !render_unclipped(d, pix, mask)) continue;
        int left = d->flip ? d->x - d->w + 1 : d->x;
        for (int y = 0; y < d->h; y++) {
            int sy = d->y + y; if (sy < 0 || sy >= 200) continue;
            for (int x = 0; x < d->w; x++) {
                int cx = left + x + ext;
                if (cx < 0 || cx >= W || !mask[y * d->w + x]) continue;
                back[sy * W + cx] = pix[y * d->w + x]; back_have[sy * W + cx] = 1;
            }
        }
    }
    for (int y = 0; y < 200; y++) mirror_fill(back + y * W, back_have + y * W, W, ext);

    /* layer 2: the arena view, from the camera positions next to this one */
    static uint8_t row[WS_MAXW], have[WS_MAXW];
    int chain_end[2] = { cam, cam };
    for (int y = 0; y < 200; y++) {
        int band = y / BAND, x0 = arena.pos[cam * NBANDS + band];
        const uint8_t *cur = arena.views + (size_t)cam * 64000 + y * 320;
        memset(have, 0, W);
        for (int x = 0; x < 320; x++) { row[ext + x] = cur[x]; have[ext + x] = !is_void[cur[x]]; }
        for (int side = -1; side <= 1; side += 2) {
            /* usable views: a chain of neighbours that agree with each other */
            if (y % BAND == 0) {
                int last = cam;
                for (int j = cam + side; j >= 0 && j < arena.n; j += side) { if (!views_agree(j, last, band)) break; last = j; }
                chain_end[side > 0] = last;
            }
            int last = chain_end[side > 0];
            /* one view for the whole side of the band, so that neighbouring
             * columns come from the same picture (column by column from
             * different views gives streaks where the views are not plain
             * shifts): the nearest one reaching the outer edge, else the
             * farthest usable one */
            int outer = x0 + (side < 0 ? -ext : 320 + ext - 1), jsel = -1;
            for (int j = cam + side; j != last + side; j += side) {
                int lx = outer - arena.pos[j * NBANDS + band];
                if (lx >= EDGE && lx < 320 - EDGE) { jsel = j; break; }
            }
            if (jsel < 0) jsel = last;
            if (jsel == cam) continue;
            for (int c = 0; c < ext; c++) {
                int col = side < 0 ? -ext + c : 320 + c;      /* column relative to the current view */
                int cx = side < 0 ? c : ext + 320 + c;
                int lx = x0 + col - arena.pos[jsel * NBANDS + band];
                if (lx < EDGE || lx >= 320 - EDGE) continue;
                uint8_t v = arena.views[(size_t)jsel * 64000 + y * 320 + lx];
                if (!is_void[v]) { row[cx] = v; have[cx] = 1; }
            }
        }
        mirror_fill(row, have, W, ext);
        uint8_t *out = work + y * W;
        for (int c = 0; c < W; c++) out[c] = row[c] != 0x0a ? row[c] : back[y * W + c];
    }

    /* centre: the game's own frame */
    for (int y = 0; y < 200; y++) memcpy(work + y * W + ext, MEM + ((backbuf + (uint32_t)y * 320) & MEM_MASK), 320);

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
                work[sy * W + cx] = pix[y * d->w + x];
            }
        }
    }
    memcpy(ws_canvas, work, (size_t)W * 200);
    ws_canvas_w = W;
}
