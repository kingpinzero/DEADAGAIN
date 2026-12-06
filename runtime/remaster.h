#pragma once
#include <stdint.h>

#define MAX_DRAW 512
typedef struct {
    int x, y, w, h;      /* position as passed to the game's blitter (flipped sprites: x is the right edge) */
    int flip, mode, param;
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
void ws_compose(uint32_t backbuf);
extern int remaster_quiet;
int remaster_draw_index(void);           /* set while the runtime itself calls the blitter */
