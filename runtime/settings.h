/* settings.h - user settings (pfd.ini next to the executable) and the F1 menu. */
#pragma once
#include <stdint.h>

typedef struct {
    int fullscreen;   /* 0 window, 1 fullscreen (desktop resolution) */
    int aspect;       /* 0 4:3, 1 4:3 integer multiples, 2 stretch */
    int filter;       /* 0 sharp, 1 smooth, 2 scanlines, 3 CRT */
    int scanline;     /* scanline strength, % */
    int curvature;    /* CRT curvature, % */
    int mask, glow, vignette, vsync;
    int widescreen;   /* 0 off (4:3), 1 16:9, 2 fit the window */
    int xbr;          /* 2xBR smoothing of the pixel art before the filter */
    int hd;           /* HD replacement sprites (folder hd, see hd.c) */
    int collect;      /* save every new sprite to the folder dump (remaster.c) */
    int music, sound; /* volumes, % */
    int classic;      /* F2: the original picture, exactly as in 1996 */
    int pad1, pad2;   /* player played by the first / second pad: 0 none, 1, 2 */
    int move_l1, move_r1, move_l2, move_r2;   /* one-button moves (pad.c) */
    int rumble;       /* pads vibrate when their player is hit (pad.c) */
    int panels;       /* move panels at the sides: 0 off, 1 player 1, 2 player 2 (panels.inc) */
    char art[128];    /* artwork file in the folder artwork, "none" = off */
    int patch11;      /* texts of the official 1.1 patch when it is in a folder "patch" (patch11.c) */
    int ch_health, ch_credits, ch_speed, ch_portable, ch_toon, ch_pause, ch_time, ch_onehit;   /* cheats.c */
    int lang;         /* game texts: 0 English (the original), 1 Italiano (lang/it.txt, lang.c) */
} settings_t;

extern settings_t cfg;
/* what the presenter should use now: cfg, or the plain picture in classic mode */
const settings_t *settings_effective(void);
void settings_load(void);
void settings_save(void);
void settings_apply(void);     /* push volumes, widescreen width, vsync, fullscreen */

/* menu.c */
extern int menu_open;
void menu_toggle(void);
int  menu_key(int sdl_scancode, int shift);   /* 1 = consumed */
/* draws the menu into an RGBA buffer of w x h when it changed; returns 1 when redrawn */
int  menu_render(uint32_t *rgba, int w, int h);
void menu_invalidate(void);
