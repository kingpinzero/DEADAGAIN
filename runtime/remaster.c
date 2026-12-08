/* remaster.c - observes the game's drawing to build a per-frame draw list,
 * and dumps the game's sprites for asset work.
 *
 * Every sprite the game draws goes through blit_sprite(x, y, flip, sprite,
 * dest, mode, param). The hook records the call; the original code still does
 * the drawing, so the classic picture is always exact. The remastered renderer
 * (platform.c) can then use the draw list to know what is on screen. */
#include "runtime.h"
#include "remaster.h"
#include <SDL.h>
#include <stdlib.h>
#include <string.h>

static draw_item_t list_a[MAX_DRAW], list_b[MAX_DRAW];
static draw_item_t *building = list_a;
static int nbuilding;
draw_item_t *frame_list = list_b;       /* last completed frame */
int frame_count;

/* FNV-1a over the raw sprite record: identifies a sprite independently of where
 * it was loaded in memory ("pixel fingerprint") */
uint32_t sprite_fingerprint(uint32_t spr, int w, int h)
{
    uint32_t hsh = 2166136261u;
    uint32_t n = 4 + (uint32_t)(w > 0 ? w : 0) * (uint32_t)(h > 0 ? h : 0);
    if (n > 1 << 20) n = 1 << 20;
    for (uint32_t i = 0; i < n; i++) { hsh ^= RD8(spr + i); hsh *= 16777619u; }
    return hsh;
}

/* -------------------------------------------------- unclipped rendering */
#define SCRATCH 0x03c00000u

/* draw one item unclipped into a 320x200 scratch area with the game's blitter,
 * twice over different backgrounds to find its transparent pixels */
int render_unclipped(const draw_item_t *d, uint8_t *pix, uint8_t *mask)
{
    if (d->w <= 0 || d->h <= 0 || d->w > 320 || d->h > 200) return 0;
    int x = d->flip ? d->w - 1 : 0;           /* flipped sprites are positioned by their right edge */
    static uint8_t a[64000];
    regs_t saved = R; lazyflags_t fl = FL;
    uint16_t segs[6]; memcpy(segs, SEG, sizeof segs);
    for (int pass = 0; pass < 2; pass++) {
        memset(MEM + SCRATCH, pass ? 0x55 : 0xaa, 64000);
        ESP -= 0x400;
        PUSH32(d->arg7); PUSH32((uint32_t)d->param); PUSH32((uint32_t)d->mode); PUSH32(SCRATCH); PUSH32(d->sprite);
        PUSH32((uint32_t)d->flip); PUSH32(0); PUSH32((uint32_t)x);
        PUSH32(0xdeadbeef);
        EBX = (uint32_t)x;                       /* the blitter reads EBX uninitialised in mode 0 */
        remaster_quiet = 1;
        call_guest(GA(0x26c10));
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


int remaster_quiet;
uint8_t flip_frame[64000]; uint64_t flip_time;
int remaster_draw_index(void) { return nbuilding; }   /* items drawn so far this frame */

/* ------------------------------------------------------------ ownership
 * For the HD sprites the presenter must know, for every pixel of the frame,
 * which draw-list item put it there (owner), what the item wrote (so that a
 * later write by other code is noticed) and what was there before (under: the
 * background to show where the HD sprite's outline is thinner than the
 * original's). Taken by comparing the target before and after each draw; a
 * pixel that no longer holds what its sprite wrote was drawn over by other
 * code (the arena, text, bars). */
static int16_t own_a[64000], own_b[64000];
static uint8_t wrote_a[64000], wrote_b[64000], under_a[64000], under_b[64000];
static int16_t *own_build = own_a; int16_t *frame_owner = own_b;
static uint8_t *wrote_build = wrote_a, *under_build = under_a;
uint8_t *frame_wrote = wrote_b, *frame_under = under_b;
static uint32_t own_dest;                 /* the buffer the maps describe */
static uint8_t before[64000];
static int blit_x0, blit_y0, blit_x1, blit_y1, blit_track;

static void own_reset(void)
{
    for (int i = 0; i < 64000; i++) own_build[i] = -1;
    own_dest = 0;
}

void hook_blit_sprite(void)
{
    static int init;
    if (!init) { init = 1; memset(own_a, 0xff, sizeof own_a); memset(own_b, 0xff, sizeof own_b); }
    blit_track = 0;
    if (remaster_quiet) return;
    uint32_t a = ESP + 4;
    draw_item_t d;
    d.x = (int16_t)RD16(a); d.y = (int16_t)RD16(a + 4);
    d.flip = (int)RD32(a + 8);
    d.sprite = RD32(a + 12);
    d.dest = RD32(a + 16);
    d.mode = (int)RD32(a + 20);
    d.param = (int)RD32(a + 24);
    d.arg7 = RD32(a + 28);
    d.w = (int16_t)RD16(d.sprite); d.h = (int16_t)RD16(d.sprite + 2);
    d.id = sprite_fingerprint(d.sprite, d.w, d.h);
    if (nbuilding >= MAX_DRAW) return;
    building[nbuilding++] = d;
    /* only the buffer that gets flipped is followed (the first one drawn into) */
    if (!own_dest) own_dest = d.dest;
    if (d.dest != own_dest || d.w <= 0 || d.h <= 0) return;
    int left = d.flip ? d.x - d.w + 1 : d.x;
    blit_x0 = left < 0 ? 0 : left; blit_x1 = left + d.w > 320 ? 320 : left + d.w;
    blit_y0 = d.y < 0 ? 0 : d.y; blit_y1 = d.y + d.h > 200 ? 200 : d.y + d.h;
    if (blit_x0 >= blit_x1 || blit_y0 >= blit_y1) return;
    for (int y = blit_y0; y < blit_y1; y++)
        memcpy(before + y * 320 + blit_x0, MEM + ((d.dest + (uint32_t)y * 320 + blit_x0) & MEM_MASK), blit_x1 - blit_x0);
    blit_track = 1;
}

void hook_blit_sprite_exit(void)
{
    if (remaster_quiet || !blit_track) return;
    blit_track = 0;
    int16_t k = (int16_t)(nbuilding - 1);
    for (int y = blit_y0; y < blit_y1; y++)
        for (int x = blit_x0; x < blit_x1; x++) {
            int p = y * 320 + x;
            uint8_t now = MEM[(own_dest + (uint32_t)p) & MEM_MASK];
            if (now == before[p]) continue;
            own_build[p] = k; wrote_build[p] = now; under_build[p] = before[p];
        }
}

static void dump_new_sprites(void);

/* a frame reaches the screen: backbuf is where it was composed, shown where
 * the picture now is (the same, or VGA memory after a screen effect) */
static void remaster_flip(uint32_t backbuf, uint32_t shown)
{
    /* the game's own 320x200 picture: in the 640x400 mode it reaches the
     * screen doubled, the presenter prefers it as it is */
    for (int y = 0; y < 200; y++) memcpy(flip_frame + y * 320, MEM + ((shown + (uint32_t)y * 320) & MEM_MASK), 320);
    flip_time = plat_ticks_us();
    draw_item_t *t = frame_list; frame_list = building; building = t;
    frame_count = nbuilding; nbuilding = 0;
    int16_t *o = frame_owner; frame_owner = own_build; own_build = o;
    uint8_t *w = frame_wrote; frame_wrote = wrote_build; wrote_build = w;
    uint8_t *u = frame_under; frame_under = under_build; under_build = u;
    frame_owner_valid = own_dest == backbuf;
    own_reset();
    if (remaster_dump_dir()) dump_new_sprites();
    ws_compose(backbuf, shown);
}

/* fights are shown by fight_flip, which uses present_frame or, with screen
 * effects on (an option of the game: trails, warps), other routines that
 * write the picture to VGA memory. The frame is taken at its start (at its
 * end the back buffer already holds the next frame's arena), the picture as
 * shown is put in the middle of the canvas at its end. */
static int in_fight_flip, fight_fx_shown, fight_zoom;
uint32_t fight_flip_ticks;     /* SDL ticks of the last fight frame (cheats.c) */
void hook_fight_flip(void)
{
    fight_flip_ticks = SDL_GetTicks();
    in_fight_flip = 1; fight_fx_shown = 0;
    if (remaster_quiet) return;
    uint32_t backbuf = RD32(GA(0x9cc44));
    remaster_flip(backbuf, backbuf);
    /* which way fight_flip will show the frame (same tests as the game);
     * the 8-corner quad is the shake when hit, the small picture a scene */
    int q[8];
    if (RD8(GA(0x91d37))) {                    /* the picture small in the middle */
        static const int small[8] = { 0x77, 0x31, 0xc6, 0x31, 0xc6, 0x62, 0x77, 0x62 };
        memcpy(q, small, sizeof q);
    } else if (RD8(GA(0x91d38)) == 8) {        /* shake: corner offsets from a table */
        int t[8];
        for (int i = 0; i < 8; i++) t[i] = (int16_t)RD16(GA(0x91d80) + RD8(GA(0x99b70) + i) * 2);
        int z[8] = { -t[0], -t[1], 320 + t[2], -t[3], 320 + t[4], 200 + t[5], -t[6], 200 + t[7] };
        memcpy(q, z, sizeof q);
    } else {
        /* zoom (an option of the game): taken at the end, see ws_zoom */
        fight_fx_shown = RD8(GA(0xa8071)) != 0;
        fight_zoom = (int32_t)RD32(GA(0x9280c)) >> 8;
        if (fight_fx_shown && fight_zoom > 0) frame_owner_valid = 0;
        return;
    }
    frame_owner_valid = 0;                     /* the HD layer can't follow a zoom */
    ws_warp(q);
}
void hook_fight_flip_exit(void)
{
    in_fight_flip = 0;
    if (remaster_quiet) return;
    uint32_t shown = RD32(GA(0x9ca48));
    for (int y = 0; y < 200; y++) memcpy(flip_frame + y * 320, MEM + ((shown + (uint32_t)y * 320) & MEM_MASK), 320);
    if (fight_fx_shown) ws_zoom(fight_zoom, flip_frame);
}

void hook_present_frame(void)
{
    if (in_fight_flip || remaster_quiet) return;
    uint32_t backbuf = RD32(ESP + 8);
    remaster_flip(backbuf, backbuf);
}
int frame_owner_valid;

/* ------------------------------------------------------------- sprite dump
 * PFD_DUMP_SPRITES=<folder>: every distinct sprite once, drawn unflipped and
 * unclipped by the game's own blitter (so the format needn't be understood):
 *   <fp>_<w>x<h>.tga  RGBA picture, to look at or to give to an upscaler
 *   <fp>.idx          "PFDI", w, h (int16), w*h colour indices, w*h alpha
 *                     (0/255), the 768-byte palette: the input of
 *                     tools/hd_sprites.py */
static uint32_t seen[65536];
int sprites_dumped;                       /* this session */

/* where to save: PFD_DUMP_SPRITES, or the folder "dump" next to the game when
 * F1 > Remaster > Collect sprites is on (created if needed) */
#include "settings.h"
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#else
#define make_dir(p) mkdir(p, 0755)
#endif
const char *remaster_dump_dir(void)
{
    static char dir[1100]; static int made;
    if (getenv("PFD_DUMP_SPRITES")) return getenv("PFD_DUMP_SPRITES");
    if (!cfg.collect) return NULL;
    if (!made) {
        size_t n = strlen(game_dir);
        snprintf(dir, sizeof dir, "%s%sdump", game_dir, n && (game_dir[n - 1] == '/' || game_dir[n - 1] == '\\') ? "" : "/");
        make_dir(dir);
        made = 1;
    }
    return dir;
}

static void dump_new_sprites(void)
{
    static uint8_t pix[64000], mask[64000];
    const char *dir = remaster_dump_dir();
    uint8_t pal[768]; video_palette_rgb(pal);
    for (int i = 0; i < frame_count; i++) {
        draw_item_t d = frame_list[i];
        if (seen[d.id & 0xffff] == d.id) continue;
        seen[d.id & 0xffff] = d.id;
        d.flip = 0;
        char path[1300];
        snprintf(path, sizeof path, "%s/%08x.idx", dir, d.id);
        FILE *ex = fopen(path, "rb");                    /* saved in an earlier session */
        if (ex) { fclose(ex); continue; }
        if (!render_unclipped(&d, pix, mask)) continue;
        sprites_dumped++;
        snprintf(path, sizeof path, "%s/%08x_%dx%d.tga", dir, d.id, d.w, d.h);
        FILE *f = fopen(path, "wb");
        if (f) {
            uint8_t hd[18] = { 0, 0, 2 };
            hd[12] = (uint8_t)d.w; hd[13] = (uint8_t)(d.w >> 8); hd[14] = (uint8_t)d.h; hd[15] = (uint8_t)(d.h >> 8);
            hd[16] = 32; hd[17] = 0x28;
            fwrite(hd, 1, 18, f);
            for (int p = 0; p < d.w * d.h; p++) {
                uint8_t c = pix[p];
                uint8_t px[4] = { pal[c * 3 + 2], pal[c * 3 + 1], pal[c * 3], (uint8_t)(mask[p] ? 255 : 0) };
                fwrite(px, 1, 4, f);
            }
            fclose(f);
        }
        snprintf(path, sizeof path, "%s/%08x.idx", dir, d.id);
        f = fopen(path, "wb");
        if (f) {
            int16_t wh[2] = { (int16_t)d.w, (int16_t)d.h };
            fwrite("PFDI", 1, 4, f); fwrite(wh, 2, 2, f);
            fwrite(pix, 1, (size_t)d.w * d.h, f);
            for (int p = 0; p < d.w * d.h; p++) fputc(mask[p] ? 255 : 0, f);
            fwrite(pal, 1, 768, f);
            fclose(f);
        }
    }
}

void hook_present_frame_exit(void) { }
