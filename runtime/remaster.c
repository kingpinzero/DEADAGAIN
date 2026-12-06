/* remaster.c - observes the game's drawing to build a per-frame draw list,
 * and dumps the game's sprites for asset work.
 *
 * Every sprite the game draws goes through blit_sprite(x, y, flip, sprite,
 * dest, mode, param). The hook records the call; the original code still does
 * the drawing, so the classic picture is always exact. The remastered renderer
 * (platform.c) can then use the draw list to know what is on screen. */
#include "runtime.h"
#include "remaster.h"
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

static void capture_begin(const draw_item_t *d);

int remaster_quiet;
int remaster_draw_index(void) { return nbuilding; }   /* items drawn so far this frame */

void hook_blit_sprite(void)
{
    if (remaster_quiet) return;
    uint32_t a = ESP + 4;
    draw_item_t d;
    d.x = (int16_t)RD16(a); d.y = (int16_t)RD16(a + 4);
    d.flip = (int)RD32(a + 8);
    d.sprite = RD32(a + 12);
    d.dest = RD32(a + 16);
    d.mode = (int)RD32(a + 20);
    d.param = (int)RD32(a + 24);
    d.w = (int16_t)RD16(d.sprite); d.h = (int16_t)RD16(d.sprite + 2);
    d.id = sprite_fingerprint(d.sprite, d.w, d.h);
    if (nbuilding < MAX_DRAW) building[nbuilding++] = d;
    if (getenv("PFD_DUMP_SPRITES")) capture_begin(&d);
}

void hook_present_frame(void)
{
    /* the frame just composed in the back buffer is about to reach the screen */
    draw_item_t *t = frame_list; frame_list = building; building = t;
    frame_count = nbuilding; nbuilding = 0;
    ws_compose(RD32(ESP + 8));
}

/* ------------------------------------------------------------- sprite dump
 * The sprite format doesn't need to be understood: on entry we save the
 * destination rectangle, on exit we compare. Changed pixels are the sprite,
 * unchanged ones are taken as transparent. Only unflipped, unclipped, plain
 * (mode 0/1) draws are captured, once per fingerprint. */
static uint32_t seen[65536];
static struct { int active; draw_item_t d; uint8_t before[320 * 200]; } cap;

static void capture_begin(const draw_item_t *d)
{
    cap.active = 0;
    if (d->flip || d->w <= 0 || d->h <= 0 || d->x < 0 || d->y < 0 || d->x + d->w > 320 || d->y + d->h > 200) return;
    if (seen[d->id & 0xffff] == d->id) return;
    for (int y = 0; y < d->h; y++) memcpy(cap.before + y * d->w, MEM + ((d->dest + (uint32_t)(d->y + y) * 320 + d->x) & MEM_MASK), d->w);
    cap.d = *d; cap.active = 1;
}

void hook_blit_sprite_exit(void)
{
    if (remaster_quiet || !cap.active) return;
    cap.active = 0;
    const draw_item_t *d = &cap.d;
    seen[d->id & 0xffff] = d->id;
    char path[512]; snprintf(path, sizeof path, "%s/%08x_%dx%d.tga", getenv("PFD_DUMP_SPRITES"), d->id, d->w, d->h);
    FILE *f = fopen(path, "wb"); if (!f) return;
    uint8_t hd[18] = { 0, 0, 2 };
    hd[12] = (uint8_t)d->w; hd[13] = (uint8_t)(d->w >> 8); hd[14] = (uint8_t)d->h; hd[15] = (uint8_t)(d->h >> 8);
    hd[16] = 32; hd[17] = 0x28;
    fwrite(hd, 1, 18, f);
    uint8_t pal[768]; video_palette_rgb(pal);
    for (int y = 0; y < d->h; y++)
        for (int x = 0; x < d->w; x++) {
            uint8_t now = MEM[(d->dest + (uint32_t)(d->y + y) * 320 + d->x + x) & MEM_MASK];
            int opaque = now != cap.before[y * d->w + x];
            uint8_t px[4] = { pal[now * 3 + 2], pal[now * 3 + 1], pal[now * 3], (uint8_t)(opaque ? 255 : 0) };
            fwrite(px, 1, 4, f);
        }
    fclose(f);
}

void hook_present_frame_exit(void) { }
