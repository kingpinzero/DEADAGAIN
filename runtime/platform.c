/* platform.c - SDL2 window, keyboard (translated to XT scancodes), audio,
 * timing, and the presentation of the frames (OpenGL, see gl.c; a plain SDL
 * renderer when OpenGL 3.3 is not available). */
#include "runtime.h"
#include "remaster.h"
#include "settings.h"
#include "pad.h"
#include <SDL.h>
#include <stdlib.h>

static SDL_Window *win;
static SDL_Renderer *ren;          /* fallback presenter only */
static int use_gl, headless;
static SDL_AudioDeviceID audio_dev;
static uint64_t t0;
int show_drawlist;
static void present_now(int force);
void plat_toggle_menu(void);
void plat_screenshot_hd(const char *path, int boxes);
int gl_init(SDL_Window *w);
void gl_set_vsync(int on);
void gl_layout(int ow, int oh, int fw, int fh, int *vx, int *vy, int *vw, int *vh);
void gl_present(const uint32_t *rgb, int tw, int th, int fw, int fh, const uint32_t *ovl, int ovl_dirty,
                const uint32_t *hd, int hd_on, int hd_y0, int hd_y1);
void gl_screenshot(const char *path);
void gl_set_side(const uint32_t *rgba, int dirty, int over);
int panels_frame(uint32_t *rgba, int w, int h, int vx, int vw, int fighter, int *over);
int moves_panel_fighter(int player);
void scale_2xbr(const uint32_t *src, int w, int h, uint32_t *dst);

/* ------------------------------------------------------------ keyboard */
static uint8_t kq[256]; static int kq_head, kq_tail; static uint8_t last_code;
void kbd_push(uint8_t c) { int n = (kq_tail + 1) & 255; if (n != kq_head) { kq[kq_tail] = c; kq_tail = n; } irq_raise(1); }
int kbd_pending(void) { return kq_head != kq_tail; }
uint8_t kbd_port60(void)
{
    if (kq_head != kq_tail) { last_code = kq[kq_head]; kq_head = (kq_head + 1) & 255; }
    return last_code;
}

static int xt_code(SDL_Scancode s, int *ext)
{
    *ext = 0;
    switch (s) {
    case SDL_SCANCODE_ESCAPE: return 0x01;
    case SDL_SCANCODE_1: return 0x02; case SDL_SCANCODE_2: return 0x03; case SDL_SCANCODE_3: return 0x04;
    case SDL_SCANCODE_4: return 0x05; case SDL_SCANCODE_5: return 0x06; case SDL_SCANCODE_6: return 0x07;
    case SDL_SCANCODE_7: return 0x08; case SDL_SCANCODE_8: return 0x09; case SDL_SCANCODE_9: return 0x0a;
    case SDL_SCANCODE_0: return 0x0b; case SDL_SCANCODE_MINUS: return 0x0c; case SDL_SCANCODE_EQUALS: return 0x0d;
    case SDL_SCANCODE_BACKSPACE: return 0x0e; case SDL_SCANCODE_TAB: return 0x0f;
    case SDL_SCANCODE_Q: return 0x10; case SDL_SCANCODE_W: return 0x11; case SDL_SCANCODE_E: return 0x12;
    case SDL_SCANCODE_R: return 0x13; case SDL_SCANCODE_T: return 0x14; case SDL_SCANCODE_Y: return 0x15;
    case SDL_SCANCODE_U: return 0x16; case SDL_SCANCODE_I: return 0x17; case SDL_SCANCODE_O: return 0x18;
    case SDL_SCANCODE_P: return 0x19; case SDL_SCANCODE_LEFTBRACKET: return 0x1a; case SDL_SCANCODE_RIGHTBRACKET: return 0x1b;
    case SDL_SCANCODE_RETURN: return 0x1c; case SDL_SCANCODE_LCTRL: return 0x1d;
    case SDL_SCANCODE_A: return 0x1e; case SDL_SCANCODE_S: return 0x1f; case SDL_SCANCODE_D: return 0x20;
    case SDL_SCANCODE_F: return 0x21; case SDL_SCANCODE_G: return 0x22; case SDL_SCANCODE_H: return 0x23;
    case SDL_SCANCODE_J: return 0x24; case SDL_SCANCODE_K: return 0x25; case SDL_SCANCODE_L: return 0x26;
    case SDL_SCANCODE_SEMICOLON: return 0x27; case SDL_SCANCODE_APOSTROPHE: return 0x28; case SDL_SCANCODE_GRAVE: return 0x29;
    case SDL_SCANCODE_LSHIFT: return 0x2a; case SDL_SCANCODE_BACKSLASH: return 0x2b;
    case SDL_SCANCODE_Z: return 0x2c; case SDL_SCANCODE_X: return 0x2d; case SDL_SCANCODE_C: return 0x2e;
    case SDL_SCANCODE_V: return 0x2f; case SDL_SCANCODE_B: return 0x30; case SDL_SCANCODE_N: return 0x31;
    case SDL_SCANCODE_M: return 0x32; case SDL_SCANCODE_COMMA: return 0x33; case SDL_SCANCODE_PERIOD: return 0x34;
    case SDL_SCANCODE_SLASH: return 0x35; case SDL_SCANCODE_RSHIFT: return 0x36; case SDL_SCANCODE_KP_MULTIPLY: return 0x37;
    case SDL_SCANCODE_LALT: return 0x38; case SDL_SCANCODE_SPACE: return 0x39; case SDL_SCANCODE_CAPSLOCK: return 0x3a;
    case SDL_SCANCODE_F1: return 0x3b; case SDL_SCANCODE_F2: return 0x3c; case SDL_SCANCODE_F3: return 0x3d;
    case SDL_SCANCODE_F4: return 0x3e; case SDL_SCANCODE_F5: return 0x3f; case SDL_SCANCODE_F6: return 0x40;
    case SDL_SCANCODE_F7: return 0x41; case SDL_SCANCODE_F8: return 0x42; case SDL_SCANCODE_F9: return 0x43;
    case SDL_SCANCODE_F10: return 0x44; case SDL_SCANCODE_KP_7: return 0x47; case SDL_SCANCODE_KP_8: return 0x48;
    case SDL_SCANCODE_KP_9: return 0x49; case SDL_SCANCODE_KP_MINUS: return 0x4a; case SDL_SCANCODE_KP_4: return 0x4b;
    case SDL_SCANCODE_KP_5: return 0x4c; case SDL_SCANCODE_KP_6: return 0x4d; case SDL_SCANCODE_KP_PLUS: return 0x4e;
    case SDL_SCANCODE_KP_1: return 0x4f; case SDL_SCANCODE_KP_2: return 0x50; case SDL_SCANCODE_KP_3: return 0x51;
    case SDL_SCANCODE_KP_0: return 0x52; case SDL_SCANCODE_KP_PERIOD: return 0x53;
    case SDL_SCANCODE_F11: return 0x57; case SDL_SCANCODE_F12: return 0x58;
    case SDL_SCANCODE_RCTRL: *ext = 1; return 0x1d; case SDL_SCANCODE_RALT: *ext = 1; return 0x38;
    case SDL_SCANCODE_KP_ENTER: *ext = 1; return 0x1c; case SDL_SCANCODE_KP_DIVIDE: *ext = 1; return 0x35;
    case SDL_SCANCODE_HOME: *ext = 1; return 0x47; case SDL_SCANCODE_UP: *ext = 1; return 0x48;
    case SDL_SCANCODE_PAGEUP: *ext = 1; return 0x49; case SDL_SCANCODE_LEFT: *ext = 1; return 0x4b;
    case SDL_SCANCODE_RIGHT: *ext = 1; return 0x4d; case SDL_SCANCODE_END: *ext = 1; return 0x4f;
    case SDL_SCANCODE_DOWN: *ext = 1; return 0x50; case SDL_SCANCODE_PAGEDOWN: *ext = 1; return 0x51;
    case SDL_SCANCODE_INSERT: *ext = 1; return 0x52; case SDL_SCANCODE_DELETE: *ext = 1; return 0x53;
    default: return 0;
    }
}

/* scripted input for automated tests: PFD_SCRIPT="ms:scancode,...". Besides XT
 * scancodes: ff classic screenshot, fc/fd 2xBR screenshot (fd with the sprite
 * boxes), fb screenshot of the window, fa F1 menu, fe quit. While the menu is
 * open the arrow/Enter/Tab/Esc scancodes drive it. */
typedef struct { uint64_t t; uint8_t code; } script_ev;
static script_ev script[32768]; static int script_n, script_i;
static void script_load(void)
{
    const char *s = getenv("PFD_SCRIPT"); if (!s) return;
    if (*s == '@') {   /* long scripts from a file: PFD_SCRIPT=@path */
        static char buf[1 << 20]; FILE *f = fopen(s + 1, "rb"); if (!f) return;
        size_t n = fread(buf, 1, sizeof buf - 1, f); fclose(f); buf[n] = 0; s = buf;
    }
    while (*s && script_n < 32768) {
        char *e; unsigned long t = strtoul(s, &e, 10); if (*e != ':') break;
        unsigned long c = strtoul(e + 1, &e, 16);
        script[script_n].t = t * 1000ull; script[script_n].code = (uint8_t)c; script_n++;
        if (*e == ',') s = e + 1; else break;
    }
}

static void script_step(void)
{
    uint64_t now = plat_ticks_us();
    while (script_i < script_n && script[script_i].t <= now) {
        uint8_t c = script[script_i++].code;
        char p[64];
        if (c == 0xfd || c == 0xfc) { snprintf(p, sizeof p, "hd_%03d.bmp", script_i); if (!menu_open) video_present(); plat_screenshot_hd(p, c == 0xfd); }
        else if (c == 0xff) { snprintf(p, sizeof p, "shot_%03d.bmp", script_i); video_screenshot(p); fprintf(stderr, "screenshot %s at %llums\n", p, (unsigned long long)(now / 1000)); }
        else if (c == 0xfb) { snprintf(p, sizeof p, "win_%03d.bmp", script_i); present_now(1); if (use_gl) gl_screenshot(p); }
        else if (c == 0xfa) { if (!headless) menu_toggle(); }
        else if (c >= 0xf0 && c <= 0xf3) { extern void pad_test_move(int); pad_test_move(c - 0xf0); }
        else if (c >= 0xe0 && c <= 0xee) { extern void pad_test_button(int); pad_test_button(c - 0xe0); }
        else if (c == 0xf7) {   /* where the game is (trace builds) */
            void rt_where(void); rt_where();
        }
        else if (c == 0xf8) {   /* data segment snapshot, for finding variables */
            snprintf(p, sizeof p, "mem_%03d.bin", script_i);
            FILE *f = fopen(p, "wb"); if (f) { fwrite(MEM + A(0x80000), 1, 0x40000, f); fclose(f); }
        }
        else if (c == 0xfe) { plat_quit(); exit(0); }
        else if (menu_open) {
            static const struct { uint8_t xt; int sc; } map[] = {
                { 0x48, SDL_SCANCODE_UP }, { 0x50, SDL_SCANCODE_DOWN }, { 0x4b, SDL_SCANCODE_LEFT }, { 0x4d, SDL_SCANCODE_RIGHT },
                { 0x1c, SDL_SCANCODE_RETURN }, { 0x0f, SDL_SCANCODE_TAB }, { 0x01, SDL_SCANCODE_ESCAPE }, { 0x3b, SDL_SCANCODE_F1 } };
            for (size_t i = 0; i < sizeof map / sizeof *map; i++) if (map[i].xt == c) menu_key(map[i].sc, 0);
        }
        else kbd_push(c);
    }
}

static void update_title(void)
{
    if (win) SDL_SetWindowTitle(win, "Pray for Death: Dead Again   [F1 settings]");
}

static void events(void)
{
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) { settings_save(); plat_quit(); exit(0); }
        if (pad_event(&ev)) continue;
        if (ev.type == SDL_WINDOWEVENT) { menu_invalidate(); present_now(1); continue; }
        if (ev.type != SDL_KEYDOWN && ev.type != SDL_KEYUP) continue;
        SDL_Scancode sc = ev.key.keysym.scancode;
        int down = ev.type == SDL_KEYDOWN;
        if (down && sc == SDL_SCANCODE_RETURN && (ev.key.keysym.mod & KMOD_ALT)) {
            cfg.fullscreen = !cfg.fullscreen; settings_apply(); continue;
        }
        if (menu_open) { if (down) menu_key(sc, (ev.key.keysym.mod & KMOD_SHIFT) != 0); continue; }
        if (ev.key.repeat) continue;
        if (sc == SDL_SCANCODE_F1 || sc == SDL_SCANCODE_F2 || sc == SDL_SCANCODE_F3 || sc == SDL_SCANCODE_F4) {
            if (!down) continue;
            if (sc == SDL_SCANCODE_F1) plat_toggle_menu();
            else if (sc == SDL_SCANCODE_F2) cfg.classic = !cfg.classic;
            else if (sc == SDL_SCANCODE_F3) { cfg.classic = 0; cfg.filter = (cfg.filter + 1) % 4; }
            else show_drawlist = !show_drawlist;
            if (sc != SDL_SCANCODE_F1) { settings_apply(); settings_save(); }
            continue;
        }
        if (down && sc == SDL_SCANCODE_F12 && (ev.key.keysym.mod & KMOD_CTRL)) { video_screenshot("screenshot.bmp"); continue; }
        int ext; int c = xt_code(sc, &ext);
        if (!c) continue;
        if (ext) kbd_push(0xe0);
        kbd_push((uint8_t)(c | (down ? 0 : 0x80)));
    }
}

void plat_toggle_menu(void)
{
    menu_toggle();
    /* the game must not see keys that were held when the menu opened */
    for (int c = 1; c < 0x59; c++) kbd_push((uint8_t)(c | 0x80));
}

void cheats_apply(void);
void plat_pump(void)
{
    script_step();
    pad_update();
    cheats_apply();
    if (headless) return;
    events();
    /* the game is paused while the menu is open */
    while (menu_open) {
        script_step();
        events();
        pad_update();
        present_now(0);
        SDL_Delay(10);
    }
}

void plat_settings_changed(void)
{
    if (!win) return;
    int fs = (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) != 0;
    if (fs != cfg.fullscreen) SDL_SetWindowFullscreen(win, cfg.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    if (use_gl) gl_set_vsync(cfg.vsync);
    update_title();
    menu_invalidate();
    present_now(1);
}

/* --------------------------------------------------------------- video */
static uint8_t last_px[1024 * 480], last_pal[768]; static int last_w, last_h;
static uint32_t rgb[1024 * 480], big[2048 * 960];

/* widescreen canvas width for the current settings and window */
static void update_ws_width(void)
{
    const settings_t *s = settings_effective();
    int w = 320;
    if (s->widescreen == 1) w = 426;                            /* 16:9 */
    else if (s->widescreen == 2 && win) {                          /* the window's own shape */
        int ow, oh; SDL_GetWindowSize(win, &ow, &oh);
        if (oh > 0) w = (int)(240.0 * ow / oh) & ~1;
    }
    if (getenv("PFD_WIDE")) w = atoi(getenv("PFD_WIDE"));
    ws_width = w < 320 ? 320 : w > WS_MAXW ? WS_MAXW : w;
    static int said = -1;
    if (ws_width != said) { said = ws_width; fprintf(stderr, "widescreen: canvas width %d (setting %d)\n", ws_width, s->widescreen); }
}

/* debugging/testing: write the 2xBR picture (with the draw-list boxes) as a .bmp */
void plat_screenshot_hd(const char *path, int boxes)
{
    if (!last_w) return;
    int w = last_w, h = last_h, W = w * 2, Hh = h * 2;
    for (int i = 0; i < w * h; i++) { uint8_t c = last_px[i]; rgb[i] = (uint32_t)last_pal[c * 3] << 16 | last_pal[c * 3 + 1] << 8 | last_pal[c * 3 + 2]; }
    scale_2xbr(rgb, w, h, big);
    int ext = (w - 320) / 2;    /* sprite positions are relative to the 4:3 picture */
    if (getenv("PFD_HDSHOT")) {   /* tests: the HD layer over the frame, 4x */
        uint32_t *layer; int a0, a1;
        if (hd_build(last_px, w, h, last_pal, &layer, &a0, &a1)) {
            int S = HD_SCALE, LW = w * S, LH = h * S;
            char op[600]; snprintf(op, sizeof op, "%s.orig.ppm", getenv("PFD_HDSHOT"));
            FILE *g = fopen(op, "wb");
            if (g) {
                fprintf(g, "P6 %d %d 255\n", LW, LH);
                for (int y = 0; y < LH; y++) for (int x = 0; x < LW; x++) fwrite(last_pal + last_px[(y / S) * w + x / S] * 3, 1, 3, g);
                fclose(g);
            }
            FILE *f = fopen(getenv("PFD_HDSHOT"), "wb");
            if (f) {
                fprintf(f, "P6 %d %d 255\n", LW, LH);
                for (int y = 0; y < LH; y++) for (int x = 0; x < LW; x++) {
                    uint8_t c = last_px[(y / S) * w + x / S]; const uint8_t *l = (const uint8_t *)&layer[y * LW + x];
                    uint8_t o[3]; for (int k = 0; k < 3; k++) o[k] = (uint8_t)((last_pal[c * 3 + k] * (255 - l[3]) + l[k] * 255) / 255);
                    fwrite(o, 1, 3, f);
                }
                fclose(f);
            }
        }
    }
    if (boxes) for (int i = 0; i < frame_count; i++) {
        const draw_item_t *d = &frame_list[i];
        int x0 = (ext + (d->flip ? d->x - d->w + 1 : d->x)) * 2, y0 = d->y * 2, x1 = x0 + d->w * 2 - 1, y1 = y0 + d->h * 2 - 1;
        uint32_t col = d->mode == 1 ? 0xff3c3c : (d->y < 40 && d->h < 40) ? 0xffdc00 : 0x3cff78;
        for (int x = x0; x <= x1; x++) for (int yy = 0; yy < 2; yy++) { int y = yy ? y1 : y0;
            if (x >= 0 && x < W && y >= 0 && y < Hh) big[y * W + x] = col; }
        for (int y = y0; y <= y1; y++) for (int xx = 0; xx < 2; xx++) { int x = xx ? x1 : x0;
            if (x >= 0 && x < W && y >= 0 && y < Hh) big[y * W + x] = col; }
    }
    FILE *f = fopen(path, "wb"); if (!f) return;
    uint32_t sz = 54 + W * Hh * 3; uint8_t hd[54] = { 'B', 'M' };
    memcpy(hd + 2, &sz, 4); hd[10] = 54; hd[14] = 40; memcpy(hd + 18, &W, 4); memcpy(hd + 22, &Hh, 4); hd[26] = 1; hd[28] = 24;
    fwrite(hd, 1, 54, f);
    for (int y = Hh - 1; y >= 0; y--) for (int x = 0; x < W; x++) { uint32_t c = big[y * W + x]; uint8_t b[3] = { (uint8_t)c, (uint8_t)(c >> 8), (uint8_t)(c >> 16) }; fwrite(b, 1, 3, f); }
    fclose(f);
}

/* the F4 boxes, in window coordinates */
static void draw_boxes(uint32_t *ovl, int ow, int oh, int vx, int vy, int vw, int vh)
{
    float sx = (float)vw / last_w, sy = (float)vh / last_h;
    int ext = (last_w - 320) / 2;
    for (int i = 0; i < frame_count; i++) {
        const draw_item_t *d = &frame_list[i];
        int x0 = vx + (int)((ext + (d->flip ? d->x - d->w + 1 : d->x)) * sx), y0 = vy + (int)(d->y * sy);
        int x1 = x0 + (int)(d->w * sx), y1 = y0 + (int)(d->h * sy);
        uint32_t col = d->mode == 1 ? 0xff3c3cff : (d->y < 40 && d->h < 40) ? 0xff00dcff : 0xff78ff3c;   /* RGBA bytes */
        for (int x = x0; x <= x1; x++) for (int k = 0; k < 2; k++) { int y = k ? y1 : y0; if (x >= 0 && x < ow && y >= 0 && y < oh) ovl[y * ow + x] = col; }
        for (int y = y0; y <= y1; y++) for (int k = 0; k < 2; k++) { int x = k ? x1 : x0; if (x >= 0 && x < ow && y >= 0 && y < oh) ovl[y * ow + x] = col; }
    }
}

/* the menu and the boxes are drawn at the window's resolution */
static uint32_t *ovl_buf, *menu_buf; static size_t ovl_cap;
static const uint32_t *build_overlay(int ow, int oh, int *dirty)
{
    *dirty = 0;
    if (!menu_open && !show_drawlist) return NULL;
    size_t n = (size_t)ow * oh;
    if (n > ovl_cap) { free(ovl_buf); free(menu_buf); ovl_buf = malloc(n * 4); menu_buf = malloc(n * 4); ovl_cap = n; menu_invalidate(); }
    int menu_new = menu_open ? menu_render(menu_buf, ow, oh) : 0;
    static int had_boxes;
    if (!show_drawlist) {
        if (menu_new || had_boxes) { memcpy(ovl_buf, menu_buf, n * 4); *dirty = 1; }
        had_boxes = 0;
        return ovl_buf;
    }
    had_boxes = 1;
    memset(ovl_buf, 0, n * 4);
    int vx, vy, vw, vh; gl_layout(ow, oh, last_w, last_h, &vx, &vy, &vw, &vh);
    draw_boxes(ovl_buf, ow, oh, vx, vy, vw, vh);
    if (menu_open) for (size_t i = 0; i < n; i++) {
        uint8_t *m = (uint8_t *)&menu_buf[i], *d = (uint8_t *)&ovl_buf[i];
        int a = m[3]; if (!a) continue;
        int da = d[3] * (255 - a) / 255, oa = a + da;
        for (int k = 0; k < 3; k++) d[k] = (uint8_t)((m[k] * a + d[k] * da) / oa);
        d[3] = (uint8_t)oa;
    }
    *dirty = 1;
    return ovl_buf;
}

/* fallback presenter (no OpenGL 3.3): sharp or 2xBR, no filters */
static SDL_Texture *fb_tex, *fb_ovl; static int fb_tw, fb_th, fb_ow, fb_oh;
static void sdl_present(const uint32_t *src, int tw, int th, const uint32_t *ovl, int ovl_dirty)
{
    int ow, oh; SDL_GetRendererOutputSize(ren, &ow, &oh);
    if (!fb_tex || fb_tw != tw || fb_th != th) {
        if (fb_tex) SDL_DestroyTexture(fb_tex);
        fb_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, tw, th);
        fb_tw = tw; fb_th = th;
    }
    SDL_SetTextureScaleMode(fb_tex, settings_effective()->filter ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
    SDL_UpdateTexture(fb_tex, NULL, src, tw * 4);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255); SDL_RenderClear(ren);
    int vx, vy, vw, vh; gl_layout(ow, oh, last_w, last_h, &vx, &vy, &vw, &vh);
    SDL_Rect r = { vx, vy, vw, vh };
    SDL_RenderCopy(ren, fb_tex, NULL, &r);
    if (ovl) {
        if (!fb_ovl || fb_ow != ow || fb_oh != oh) {
            if (fb_ovl) SDL_DestroyTexture(fb_ovl);
            fb_ovl = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, ow, oh);
            SDL_SetTextureBlendMode(fb_ovl, SDL_BLENDMODE_BLEND);
            fb_ow = ow; fb_oh = oh; ovl_dirty = 1;
        }
        if (ovl_dirty) SDL_UpdateTexture(fb_ovl, NULL, ovl, ow * 4);
        SDL_RenderCopy(ren, fb_ovl, NULL, NULL);
    }
    SDL_RenderPresent(ren);
}

static int new_frame = 1;     /* set by plat_present when the picture changed */
static void present_now(int force)
{
    static uint32_t key_last;
    if (headless || !last_w || !win) return;
    const settings_t *s = settings_effective();
    uint32_t key = (uint32_t)(s->xbr * 1 + menu_open * 2 + show_drawlist * 4 + s->hd * 8);
    static uint32_t key_hd = ~0u;
    int w = last_w, h = last_h;
    int ow, oh;
    if (use_gl) SDL_GL_GetDrawableSize(win, &ow, &oh); else SDL_GetRendererOutputSize(ren, &ow, &oh);
    int odirty; const uint32_t *ovl = build_overlay(ow, oh, &odirty);
    if (key != key_last) force = 1;
    /* artwork and move panels: rebuilt when what they show changes */
    if (use_gl) {
        static uint32_t *side; static size_t side_cap; static char side_key[256];
        int vx, vy, vw, vh; gl_layout(ow, oh, w, h, &vx, &vy, &vw, &vh);
        int wide = s->widescreen && ws_width > 320;
        int fighter = !s->classic && cfg.panels && !wide ? moves_panel_fighter(cfg.panels - 1) : -1;
        char k[256]; snprintf(k, sizeof k, "%dx%d %d %d %d %d %s %d", ow, oh, vx, vw, fighter, cfg.lang, s->classic ? "" : cfg.art, wide);
        if (strcmp(k, side_key)) {
            snprintf(side_key, sizeof side_key, "%s", k);
            size_t n = (size_t)ow * oh;
            if (n > side_cap) { free(side); side = malloc(n * 4); side_cap = n; }
            int over = 0, on = !s->classic && side && panels_frame(side, ow, oh, vx, vw, fighter, &over);
            gl_set_side(on ? side : NULL, 1, over);
            force = 1;
        }
    }
    if (!force && !new_frame && !odirty) return;
    key_last = key;
    const uint32_t *src = rgb; int tw = w, th = h;
    static int scaled;
    if (s->xbr) {
        if (new_frame || !scaled) scale_2xbr(rgb, w, h, big);
        src = big; tw = w * 2; th = h * 2; scaled = 1;
    } else scaled = 0;
    /* HD sprites: rebuilt with each new frame */
    static uint32_t *hd_layer; static int hd_on;
    int hd_y0 = 0, hd_y1 = 0;
    if (use_gl && (new_frame || key != key_hd)) {
        key_hd = key;
        if (s->hd) hd_on = hd_build(last_px, w, h, last_pal, &hd_layer, &hd_y0, &hd_y1);
        else hd_on = 0;
    }
    if (use_gl) gl_present(new_frame || force ? src : NULL, tw, th, w, h, ovl, odirty, hd_layer, hd_on, hd_y0, hd_y1);
    else sdl_present(src, tw, th, ovl, odirty);
    new_frame = 0;
}

void plat_present(const uint8_t *px, int w, int h, const uint8_t *pal)
{
    /* the game flips at 70 Hz; skip the work when the picture didn't change */
    int changed = w != last_w || h != last_h || memcmp(last_px, px, (size_t)w * h) || memcmp(last_pal, pal, 768);
    if (headless) { memcpy(last_px, px, (size_t)w * h); memcpy(last_pal, pal, 768); last_w = w; last_h = h; return; }
    if (changed) {
        memcpy(last_px, px, (size_t)w * h); memcpy(last_pal, pal, 768); last_w = w; last_h = h;
        uint32_t lut[256];
        for (int i = 0; i < 256; i++) lut[i] = 0xff000000u | pal[i * 3] << 16 | pal[i * 3 + 1] << 8 | pal[i * 3 + 2];
        for (int i = 0; i < w * h; i++) rgb[i] = lut[px[i]];
        new_frame = 1;
    }
    update_ws_width();
    present_now(0);
}

/* --------------------------------------------------------------- audio */
static void audio_cb(void *u, Uint8 *stream, int len)
{
    (void)u;
    cd_mix((int16_t *)stream, len / 4);
    sfx_mix((int16_t *)stream, len / 4);
}

void plat_audio_init(void)
{
    SDL_AudioSpec want = { 0 };
    want.freq = 44100; want.format = AUDIO_S16LSB; want.channels = 2; want.samples = 2048; want.callback = audio_cb;
    /* the legacy device API lets sfx.c use SDL_LockAudio(). No "obtained"
     * spec: SDL then converts to exactly this format (with one, it may hand
     * over e.g. 48 kHz float, as WASAPI does, and the mix would be garbage) */
    audio_dev = SDL_OpenAudio(&want, NULL) == 0 ? 1 : 0;
    if (audio_dev) { SDL_PauseAudio(0); audio_active = 1; }
    fprintf(stderr, "audio: %s (%s)\n", audio_dev ? "on" : SDL_GetError(), SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "no driver");
}

static Uint32 tick_cb(Uint32 interval, void *p) { (void)p; rt_pending = 1; return interval; }

void plat_sleep_us(uint64_t us) { SDL_Delay((Uint32)(us / 1000)); }
uint64_t plat_ticks_us(void) { return (SDL_GetPerformanceCounter() - t0) * 1000000ull / SDL_GetPerformanceFrequency(); }

/* Window icon: the 256x256 PNG of res/icon (embedded by bin2c). On Windows the
   exe also carries pfd.ico as a resource, for Explorer and the taskbar. */
extern const unsigned char icon_png[];
extern const size_t icon_png_size;
extern unsigned char *stbi_load_from_memory(const unsigned char *, int, int *, int *, int *, int);
extern void stbi_image_free(void *);
static void set_window_icon(void)
{
    int w, h, n;
    unsigned char *px = stbi_load_from_memory(icon_png, (int)icon_png_size, &w, &h, &n, 4);
    if (!px) return;
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormatFrom(px, w, h, 32, w * 4, SDL_PIXELFORMAT_RGBA32);
    if (s) { SDL_SetWindowIcon(win, s); SDL_FreeSurface(s); }
    stbi_image_free(px);
}

void plat_init(int hl)
{
    headless = hl;
    settings_load();
    if (getenv("PFD_CLASSIC")) cfg.classic = 1;
    update_ws_width();
    if (SDL_Init(SDL_INIT_TIMER | (hl ? 0 : SDL_INIT_VIDEO | SDL_INIT_AUDIO)) < 0) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); exit(1); }
    t0 = SDL_GetPerformanceCounter();
    SDL_AddTimer(1, tick_cb, NULL);
    script_load();
    if (hl) { settings_apply(); return; }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    Uint32 fl = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | (cfg.fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
    int ww = 1280, wh = 800;
    if (getenv("PFD_WINSIZE")) sscanf(getenv("PFD_WINSIZE"), "%dx%d", &ww, &wh);   /* tests */
    if (!getenv("PFD_NOGL")) {
        win = SDL_CreateWindow("Pray for Death", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, ww, wh, fl | SDL_WINDOW_OPENGL);
        if (win && gl_init(win)) use_gl = 1;
        else { if (win) SDL_DestroyWindow(win); win = NULL; fprintf(stderr, "OpenGL 3.3 not available: plain renderer, no filters\n"); }
    }
    if (!win) {
        win = SDL_CreateWindow("Pray for Death", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 800, fl);
        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED);
        if (!ren) ren = SDL_CreateRenderer(win, -1, 0);
    }
    SDL_SetWindowMinimumSize(win, 320, 200);
    set_window_icon();
    plat_audio_init();
    pad_init();
    settings_apply();
}

void plat_quit(void) { if (audio_dev) SDL_CloseAudio(); SDL_Quit(); }
