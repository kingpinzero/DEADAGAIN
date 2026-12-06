/* platform.c - SDL2 window, keyboard (translated to XT scancodes), audio, timing. */
#include "runtime.h"
#include <SDL.h>
#include <stdlib.h>

static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *tex;
static int tex_w, tex_h, headless;
static SDL_AudioDeviceID audio_dev;
static uint64_t t0;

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

/* scripted input for automated tests: PFD_SCRIPT="ms:scancode[up],..." */
typedef struct { uint64_t t; uint8_t code; } script_ev;
static script_ev script[512]; static int script_n, script_i;
static void script_load(void)
{
    const char *s = getenv("PFD_SCRIPT"); if (!s) return;
    while (*s && script_n < 512) {
        char *e; unsigned long t = strtoul(s, &e, 10); if (*e != ':') break;
        unsigned long c = strtoul(e + 1, &e, 16);
        script[script_n].t = t * 1000ull; script[script_n].code = (uint8_t)c; script_n++;
        if (*e == ',') s = e + 1; else break;
    }
}

static int fullscreen;
void plat_pump(void)
{
    uint64_t now = plat_ticks_us();
    while (script_i < script_n && script[script_i].t <= now) {
        uint8_t c = script[script_i++].code;
        if (c == 0xff) { char p[64]; snprintf(p, sizeof p, "shot_%03d.bmp", script_i); video_screenshot(p); fprintf(stderr, "screenshot %s at %llums\n", p, (unsigned long long)(now / 1000)); }
        else if (c == 0xfe) { plat_quit(); exit(0); }
        else kbd_push(c);
    }
    if (headless) return;
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) { plat_quit(); exit(0); }
        if ((ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP) && !ev.key.repeat) {
            if (ev.type == SDL_KEYDOWN && ev.key.keysym.scancode == SDL_SCANCODE_RETURN && (ev.key.keysym.mod & KMOD_ALT)) {
                fullscreen = !fullscreen; SDL_SetWindowFullscreen(win, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0); continue;
            }
            if (ev.type == SDL_KEYDOWN && ev.key.keysym.scancode == SDL_SCANCODE_F12 && (ev.key.keysym.mod & KMOD_CTRL)) {
                video_screenshot("screenshot.bmp"); continue;
            }
            int ext; int c = xt_code(ev.key.keysym.scancode, &ext);
            if (!c) continue;
            if (ext) kbd_push(0xe0);
            kbd_push((uint8_t)(c | (ev.type == SDL_KEYUP ? 0x80 : 0)));
        }
    }
}

/* --------------------------------------------------------------- video */
void plat_present(const uint8_t *px, int w, int h, const uint8_t *pal)
{
    if (headless) return;
    if (!tex || w != tex_w || h != tex_h) {
        if (tex) SDL_DestroyTexture(tex);
        tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
        tex_w = w; tex_h = h;
        SDL_RenderSetLogicalSize(ren, 640, 480);
    }
    void *p; int tp;
    if (SDL_LockTexture(tex, NULL, &p, &tp)) return;
    uint32_t lut[256];
    for (int i = 0; i < 256; i++) lut[i] = 0xff000000u | pal[i * 3] << 16 | pal[i * 3 + 1] << 8 | pal[i * 3 + 2];
    for (int y = 0; y < h; y++) {
        uint32_t *row = (uint32_t *)((uint8_t *)p + y * tp);
        for (int x = 0; x < w; x++) row[x] = lut[px[y * w + x]];
    }
    SDL_UnlockTexture(tex);
    SDL_RenderClear(ren);
    SDL_RenderCopy(ren, tex, NULL, NULL);
    SDL_RenderPresent(ren);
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
    SDL_AudioSpec want = { 0 }, have;
    want.freq = 44100; want.format = AUDIO_S16LSB; want.channels = 2; want.samples = 2048; want.callback = audio_cb;
    /* the legacy device API lets sfx.c use SDL_LockAudio() */
    audio_dev = SDL_OpenAudio(&want, &have) == 0 ? 1 : 0;
    if (audio_dev) { SDL_PauseAudio(0); audio_active = 1; }
}

static Uint32 tick_cb(Uint32 interval, void *p) { (void)p; rt_pending = 1; return interval; }

void plat_sleep_us(uint64_t us) { SDL_Delay((Uint32)(us / 1000)); }
uint64_t plat_ticks_us(void) { return (SDL_GetPerformanceCounter() - t0) * 1000000ull / SDL_GetPerformanceFrequency(); }

void plat_init(int hl)
{
    headless = hl;
    if (SDL_Init(SDL_INIT_TIMER | (hl ? 0 : SDL_INIT_VIDEO | SDL_INIT_AUDIO)) < 0) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); exit(1); }
    t0 = SDL_GetPerformanceCounter();
    SDL_AddTimer(1, tick_cb, NULL);
    script_load();
    if (hl) return;
    win = SDL_CreateWindow("Pray for Death", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 960, SDL_WINDOW_RESIZABLE);
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED);
    if (!ren) ren = SDL_CreateRenderer(win, -1, 0);
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    plat_audio_init();
}

void plat_quit(void) { if (audio_dev) SDL_CloseAudio(); SDL_Quit(); }
