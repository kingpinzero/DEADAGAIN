#pragma once
#include <stdint.h>

#define MAX_DRAW 512
typedef struct {
    int x, y, w, h;      /* position as passed to the game's blitter (flipped sprites: x is the right edge) */
    int flip, mode, param;
    uint32_t arg7;       /* 8th argument, used by some modes */
    uint32_t sprite;     /* guest address of the sprite record */
    uint32_t dest;       /* guest address of the target buffer */
    uint32_t id;         /* fingerprint of the sprite data */
} draw_item_t;

extern draw_item_t *frame_list;
extern int frame_count;
uint32_t sprite_fingerprint(uint32_t spr, int w, int h);
void video_palette_rgb(uint8_t *pal768);

/* widescreen.c */
#define WS_MAXW 512
extern int ws_width;                 /* wanted canvas width (320 = 4:3) */
extern uint8_t ws_canvas[WS_MAXW * 200];
extern int ws_canvas_w;              /* width of the last composed frame (320 = not available) */
void ws_compose(uint32_t backbuf, uint32_t shown);
void ws_shown(const uint8_t *frame);
void ws_warp(const int *quad);
void ws_zoom(int z, const uint8_t *shown);         /* the game's zoom, applied to the canvas */   /* the picture actually shown, for the middle */
extern int remaster_quiet;
int remaster_draw_index(void);           /* set while the runtime itself calls the blitter */

/* remaster.c: who drew each pixel of the last flipped frame (see hd.c) */
extern int16_t *frame_owner;         /* draw-list index, -1 = not a sprite */
extern uint8_t *frame_wrote, *frame_under;
extern int frame_owner_valid;
int render_unclipped(const draw_item_t *d, uint8_t *pix, uint8_t *mask);

/* widescreen.c: the same for the wide canvas */
extern int16_t ws_owner[WS_MAXW * 200];
extern uint8_t ws_wrote[WS_MAXW * 200], ws_under[WS_MAXW * 200];

/* hd.c */
int hd_available(void);
/* builds the HD sprite layer for a frame (w x 200, indexed) at 4x, RGBA;
 * returns 1 when it holds something. Rows *y0..*y1 (4x) changed since the
 * previous layer and need uploading (also when it returns 0) */
int hd_build(const uint8_t *px, int w, int h, const uint8_t *pal, uint32_t **layer, int *y0, int *y1);
#define HD_SCALE 4
const char *remaster_dump_dir(void);   /* NULL = not collecting sprites */
extern int sprites_dumped;
extern uint8_t flip_frame[64000]; extern uint64_t flip_time;   /* last frame passed to present_frame */
