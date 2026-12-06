/* hd.c - HD replacement sprites.
 *
 * tools/hd_sprites.py turns the sprites dumped with PFD_DUMP_SPRITES into HD
 * versions, 4x larger, kept in the folder "hd" next to the game:
 *   hd/<fp>.png      HD sprite, grey + alpha: grey = colour index, alpha = shape
 *   hd/<fp>_ref.png  the original sprite in the same form (1x)
 * <fp> is the sprite's fingerprint (remaster.c). Colours are indices rather
 * than RGB so that HD sprites follow everything the game does with colours:
 * palette fades and flashes (the current palette is used) and lighting/shadow
 * tables (each frame the original's indices are compared with what the game
 * actually wrote, which gives the remapping to apply).
 *
 * The HD layer is drawn at 4x over the (smoothed) original picture by the
 * presenter. Layering follows the frame's owner map: an HD pixel is shown where
 * its sprite is the topmost thing in the original frame, or where only things
 * drawn before it (further back) are. Where the HD outline is thinner than the
 * original's, the pixel that was under the original sprite is shown. */
#include "runtime.h"
#include "remaster.h"
#include <SDL.h>
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#include "stb_image.h"

typedef struct {
    uint32_t fp;
    int state;                 /* 0 = not looked up, 1 = no HD version, 2 = loaded */
    int w, h;                  /* original size */
    uint8_t *ref;              /* w*h: index, alpha */
    uint8_t *hd;               /* (w*4)*(h*4): index, alpha */
} hd_sprite;

#define HD_TABLE 16384
static hd_sprite table[HD_TABLE];
static char hd_dir[1100];
static int hd_count = -1;      /* HD files found in the folder; -1 = not scanned */

static void find_dir(void)
{
    if (hd_count >= 0) return;
    hd_count = 0;
    const char *env = getenv("PFD_HD");
    char *base = SDL_GetBasePath();
    const char *cands[3] = { env, game_dir, base };
    for (int i = 0; i < 3; i++) {
        if (!cands[i] || !cands[i][0]) continue;
        char probe[1200];
        if (i == 0) snprintf(hd_dir, sizeof hd_dir, "%s", env);
        else snprintf(hd_dir, sizeof hd_dir, "%s%shd", cands[i], cands[i][strlen(cands[i]) - 1] == '/' || cands[i][strlen(cands[i]) - 1] == '\\' ? "" : "/");
        snprintf(probe, sizeof probe, "%s/index.txt", hd_dir);
        FILE *f = fopen(probe, "r");
        if (!f) continue;
        char line[64];
        while (fgets(line, sizeof line, f)) hd_count++;
        fclose(f);
        fprintf(stderr, "HD sprites: %d in %s\n", hd_count, hd_dir);
        break;
    }
    SDL_free(base);
}

int hd_available(void) { find_dir(); return hd_count > 0; }

static uint8_t *load_la(const char *path, int *w, int *h)
{
    int n;
    return stbi_load(path, w, h, &n, 2);
}

static hd_sprite *lookup(uint32_t fp, int w, int h)
{
    unsigned i = (fp * 2654435761u) % HD_TABLE;
    for (int probes = 0; probes < HD_TABLE; probes++, i = (i + 1) % HD_TABLE) {
        hd_sprite *s = &table[i];
        if (s->state && s->fp != fp) continue;
        if (s->state) return s->state == 2 ? s : NULL;
        s->fp = fp; s->state = 1;
        char path[1300]; int rw, rh, hw, hh;
        snprintf(path, sizeof path, "%s/%08x_ref.png", hd_dir, fp);
        uint8_t *ref = load_la(path, &rw, &rh);
        if (!ref) return NULL;
        snprintf(path, sizeof path, "%s/%08x.png", hd_dir, fp);
        uint8_t *hd = load_la(path, &hw, &hh);
        if (!hd || rw != w || rh != h || hw != w * HD_SCALE || hh != h * HD_SCALE) {
            stbi_image_free(ref); if (hd) stbi_image_free(hd);
            fprintf(stderr, "HD sprite %08x: wrong size, ignored\n", fp);
            return NULL;
        }
        s->w = w; s->h = h; s->ref = ref; s->hd = hd; s->state = 2;
        return s;
    }
    return NULL;
}

int hd_build(const uint8_t *px, int W, int H, const uint8_t *pal, uint32_t **layer_out, int *y0_out, int *y1_out)
{
    static uint32_t layer[WS_MAXW * HD_SCALE * 200 * HD_SCALE];
    static int prev_y0 = 0, prev_y1 = 0, prev_w;
    const int S = HD_SCALE, LW = W * S;
    *layer_out = layer;
    *y0_out = *y1_out = 0;
    if (!hd_available() || H != 200 || W > WS_MAXW) return 0;
    int ext = (W - 320) / 2;
    const int16_t *own; const uint8_t *wrote, *under;
    if (W > 320) { own = ws_owner; wrote = ws_wrote; under = ws_under; }
    else if (frame_owner_valid) { own = frame_owner; wrote = frame_wrote; under = frame_under; }
    else return 0;
    /* clear what the previous layer used */
    if (prev_w != W) { memset(layer, 0, sizeof layer); prev_y0 = 0; prev_y1 = 0; prev_w = W; }
    else if (prev_y1 > prev_y0) memset(layer + (size_t)prev_y0 * LW, 0, (size_t)(prev_y1 - prev_y0) * LW * 4);
    int y0 = 1 << 30, y1 = 0;

    uint32_t lut[256];
    for (int i = 0; i < 256; i++) lut[i] = 0xff000000u | pal[i * 3 + 2] << 16 | pal[i * 3 + 1] << 8 | pal[i * 3];   /* RGBA bytes */
    static hd_sprite *spr[MAX_DRAW];
    int any = 0;
    for (int k = 0; k < frame_count; k++) {
        const draw_item_t *d = &frame_list[k];
        spr[k] = d->w > 0 && d->h > 0 ? lookup(d->id, d->w, d->h) : NULL;
        any |= spr[k] != NULL;
    }
    /* the owner of a pixel: its sprite, -1 for the background, or "above
     * everything" when other code drew over it after the sprite */
#define OWNER(p) (own[p] < 0 ? -1 : px[p] != wrote[p] ? 0x7fff : own[p])
    for (int k = 0; any && k < frame_count; k++) {
        hd_sprite *s = spr[k];
        if (!s) continue;
        const draw_item_t *d = &frame_list[k];
        int left = (d->flip ? d->x - d->w + 1 : d->x) + ext;
        /* colour remapping for this frame: original index -> index written */
        uint8_t remap[256];
        for (int i = 0; i < 256; i++) remap[i] = (uint8_t)i;
        for (int y = 0; y < d->h; y++) {
            int sy = d->y + y; if (sy < 0 || sy >= 200) continue;
            for (int x = 0; x < d->w; x++) {
                int sx = left + x; if (sx < 0 || sx >= W) continue;
                int p = sy * W + sx;
                if (OWNER(p) != k) continue;
                int lx = d->flip ? d->w - 1 - x : x;
                const uint8_t *r = s->ref + (y * d->w + lx) * 2;
                if (r[1]) remap[r[0]] = px[p];
            }
        }
        int hw = d->w * S;
        for (int hy = 0; hy < d->h * S; hy++) {
            int sy = d->y + hy / S; if (sy < 0 || sy >= 200) continue;
            uint32_t *out = layer + (size_t)(sy * S + hy % S) * LW;
            int wrote_row = 0;
            for (int hx = 0; hx < hw; hx++) {
                int sx = left + hx / S; if (sx < 0 || sx >= W) continue;
                int p = sy * W + sx, o = OWNER(p);
                if (o > k && !(o < frame_count && spr[o])) continue;   /* covered by something without HD */
                int lx = d->flip ? hw - 1 - hx : hx;
                const uint8_t *h = s->hd + (hy * hw + lx) * 2;
                uint32_t *dst = out + sx * S + hx % S;
                if (h[1] >= 128) { *dst = lut[remap[h[0]]]; wrote_row = 1; }
                else if (o == k && !*dst) { *dst = lut[under[p]]; wrote_row = 1; }
            }
            if (wrote_row) { int ly = sy * S + hy % S; if (ly < y0) y0 = ly; if (ly + 1 > y1) y1 = ly + 1; }
        }
    }
#undef OWNER
    /* rows to upload: this layer's and the previous one's (to clear it) */
    int u0 = y0 < prev_y0 || prev_y1 <= prev_y0 ? y0 : prev_y0, u1 = y1 > prev_y1 ? y1 : prev_y1;
    if (y1 <= y0) { u0 = prev_y0; u1 = prev_y1; }
    prev_y0 = y1 > y0 ? y0 : 0; prev_y1 = y1 > y0 ? y1 : 0;
    *y0_out = u0 < u1 ? u0 : 0; *y1_out = u0 < u1 ? u1 : 0;
    return y1 > y0;
}
