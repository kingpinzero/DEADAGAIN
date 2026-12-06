/* video.c - VGA / VESA emulation: mode 13h, banked SVGA 8-bit modes, DAC palette, retrace. */
#include "runtime.h"
#include "remaster.h"
#include <stdlib.h>

#define VRAM_SIZE (2u << 20)
static uint8_t vram[VRAM_SIZE];          /* backing store for banked SVGA modes */
static uint8_t dac[256][3];              /* 6-bit DAC values */
static int dac_w_idx, dac_w_comp, dac_r_idx, dac_r_comp;
static int width = 320, height = 200, pitch = 320, banked;
static int cur_bank, mode = 3;
static uint32_t display_start;
static int crtc_idx, seq_idx, gc_idx, attr_flip;
static int headless_mode;

int video_init(int headless) { headless_mode = headless; return 0; }
void video_palette_rgb(uint8_t *pal)
{
    for (int i = 0; i < 256; i++) for (int c = 0; c < 3; c++) pal[i * 3 + c] = (uint8_t)(dac[i][c] << 2 | dac[i][c] >> 4);
}

/* -------------------------------------------------------------- banking */
void video_bank_switch(int window, int bank)
{
    (void)window;
    if (!banked || bank == cur_bank) return;
    memcpy(vram + (uint32_t)cur_bank * 0x10000, MEM + LIN_VGA, 0x10000);
    cur_bank = bank & 31;
    memcpy(MEM + LIN_VGA, vram + (uint32_t)cur_bank * 0x10000, 0x10000);
}

static void set_mode(int m)
{
    TRACE("set video mode %x\n", m);
    if (m != mode) fprintf(stderr, "video: mode %xh\n", m);
    mode = m; banked = 0; cur_bank = 0; display_start = 0;
    WR8(0x449, (uint8_t)(m < 0x100 ? m : 0x13));
    WR16(0x44a, m == 0x13 ? 40 : 80); WR8(0x484, m == 0x13 ? 24 : 24);
    switch (m) {
    case 0x13: width = 320; height = 200; pitch = 320; break;
    case 0x100: width = 640; height = 400; pitch = 640; banked = 1; break;
    case 0x101: width = 640; height = 480; pitch = 640; banked = 1; break;
    default: width = 320; height = 200; pitch = 320; break;   /* text: just keep last picture */
    }
    if (m == 0x13 || banked) { memset(MEM + LIN_VGA, 0, 0x10000); memset(vram, 0, sizeof vram); }
}

/* ------------------------------------------------------------- present */
void video_present(void)
{
    static uint8_t frame[640 * 480];
    uint8_t pal[768];
    for (int i = 0; i < 256; i++) for (int c = 0; c < 3; c++) pal[i * 3 + c] = (uint8_t)(dac[i][c] << 2 | dac[i][c] >> 4);
    /* 640x400 is the game's high resolution setting: fights are still drawn at
     * 320x200 and doubled by present_frame. The 320x200 picture (or the wide
     * one) is shown instead, so that smoothing, HD sprites and widescreen work */
    if (banked && width == 640 && height == 400 && plat_ticks_us() - flip_time < 200000) {
        static uint8_t wide[WS_MAXW * 200];
        if (ws_canvas_w > 320) { memcpy(wide, ws_canvas, (size_t)ws_canvas_w * 200); plat_present(wide, ws_canvas_w, 200, pal); }
        else { memcpy(wide, flip_frame, 64000); plat_present(wide, 320, 200, pal); }
        return;
    }
    if (banked) {
        memcpy(vram + (uint32_t)cur_bank * 0x10000, MEM + LIN_VGA, 0x10000);
        for (int y = 0; y < height; y++) memcpy(frame + y * width, vram + display_start + (uint32_t)y * pitch, width);
    } else if (mode == 0x13) {
        if (ws_canvas_w > 320) {          /* widescreen fight frame composed at the flip */
            static uint8_t wide[WS_MAXW * 200];
            memcpy(wide, ws_canvas, (size_t)ws_canvas_w * 200);
            plat_present(wide, ws_canvas_w, 200, pal);
            return;
        }
        memcpy(frame, MEM + LIN_VGA, 320 * 200);
    } else return;
    plat_present(frame, width, height, pal);
}

void video_screenshot(const char *path)
{
    if (!(banked || mode == 0x13)) return;
    if (banked) memcpy(vram + (uint32_t)cur_bank * 0x10000, MEM + LIN_VGA, 0x10000);
    FILE *f = fopen(path, "wb"); if (!f) return;
    int nz = 0; for (int i = 0; i < 256; i++) if (dac[i][0] | dac[i][1] | dac[i][2]) nz++;
    fprintf(stderr, "  (DAC: %d non-black entries)\n", nz);
    int w = width, h = height, rowb = (w * 3 + 3) & ~3;
    uint32_t sz = 54 + rowb * h;
    uint8_t hd[54] = { 'B', 'M' };
    memcpy(hd + 2, &sz, 4); hd[10] = 54; hd[14] = 40;
    memcpy(hd + 18, &w, 4); memcpy(hd + 22, &h, 4); hd[26] = 1; hd[28] = 24;
    fwrite(hd, 1, 54, f);
    uint8_t row[640 * 3 + 4] = { 0 };
    for (int y = h - 1; y >= 0; y--) {
        for (int x = 0; x < w; x++) {
            uint8_t p = banked ? vram[display_start + y * pitch + x] : MEM[LIN_VGA + y * 320 + x];
            row[x * 3 + 0] = (uint8_t)(dac[p][2] << 2); row[x * 3 + 1] = (uint8_t)(dac[p][1] << 2); row[x * 3 + 2] = (uint8_t)(dac[p][0] << 2);
        }
        fwrite(row, 1, rowb, f);
    }
    fclose(f);
}

/* ---------------------------------------------------------------- ports */
uint8_t vga_in(uint16_t port)
{
    switch (port) {
    case 0x3da: case 0x3ba: {
        attr_flip = 0;
        static int idle_reads;
        uint64_t now = plat_ticks_us(), t = now % 14286;     /* 70 Hz */
        /* a program spinning on the status port is waiting for the next retrace:
         * sleep instead of burning a CPU core, then let timers/input catch up */
        if (t <= 13000 && ++idle_reads > 50) {
            uint64_t wait_us = 13000 - t;
            if (wait_us > 1500) { plat_sleep_us(wait_us - 1000); rt_pending = 1; }
            idle_reads = 0;
            t = plat_ticks_us() % 14286;
        } else if (t > 13000) idle_reads = 0;
        uint8_t v = 0;
        if (t > 13000) v |= 0x08 | 0x01;          /* vertical retrace */
        else if ((t / 32) & 1) v |= 0x01;         /* horizontal blanking toggles */
        return v;
    }
    case 0x3c9: {
        uint8_t v = dac[dac_r_idx][dac_r_comp];
        if (++dac_r_comp == 3) { dac_r_comp = 0; dac_r_idx = (dac_r_idx + 1) & 255; }
        return v;
    }
    case 0x3c8: return (uint8_t)dac_w_idx;
    case 0x3cc: return 0x63;
    case 0x3c4: return (uint8_t)seq_idx;
    case 0x3d4: return (uint8_t)crtc_idx;
    case 0x3c5: return 0; case 0x3d5: return 0; case 0x3cf: return 0;
    }
    return 0;
}

void vga_out(uint16_t port, uint8_t v)
{
    switch (port) {
    case 0x3c8: dac_w_idx = v; dac_w_comp = 0; if (rt_trace > 1) fprintf(stderr, "DAC idx %d\n", v); return;
    case 0x3c7: dac_r_idx = v; dac_r_comp = 0; return;
    case 0x3c9:
        if (rt_trace > 2) fprintf(stderr, "DAC[%d].%d = %d\n", dac_w_idx, dac_w_comp, v);
        dac[dac_w_idx][dac_w_comp] = v & 63;
        if (++dac_w_comp == 3) { dac_w_comp = 0; dac_w_idx = (dac_w_idx + 1) & 255; }
        return;
    case 0x3d4: crtc_idx = v; return;
    case 0x3d5:
        if (crtc_idx == 0x0c) display_start = (display_start & 0x00ff) | (uint32_t)v << 8;
        else if (crtc_idx == 0x0d) display_start = (display_start & 0xff00) | v;
        return;
    case 0x3c4: seq_idx = v; return;
    case 0x3ce: gc_idx = v; return;
    }
}

/* -------------------------------------------------------------- int 10h */
static void vesa(uint32_t es_di_lin, uint16_t *ax, uint16_t *bx, uint16_t *cx, uint16_t *dx)
{
    uint8_t al = (uint8_t)*ax;
    switch (al) {
    case 0x00: {
        uint32_t d = es_di_lin;
        memcpy(MEM + d, "VESA", 4); WR16(d + 4, 0x0102);
        WR32(d + 6, 0); WR32(d + 10, 1);
        /* mode list inside the caller's buffer, as a real-mode far pointer */
        uint32_t list = d + 0x40;
        WR32(d + 14, ((list >> 4) << 16) | (list & 15));
        WR16(d + 18, 16);   /* 1 MB */
        WR16(list, 0x100); WR16(list + 2, 0x101); WR16(list + 4, 0xffff);
        *ax = 0x004f; return;
    }
    case 0x01: {
        uint32_t d = es_di_lin; int m = *cx & 0x1ff;
        memset(MEM + d, 0, 256);
        if (m != 0x100 && m != 0x101) { *ax = 0x014f; return; }
        WR16(d, 0x1b); WR8(d + 2, 7); WR8(d + 3, 0);
        WR16(d + 4, 64); WR16(d + 6, 64); WR16(d + 8, 0xa000); WR16(d + 10, 0);
        WR32(d + 12, 0);
        WR16(d + 16, 640); WR16(d + 18, 640); WR16(d + 20, m == 0x100 ? 400 : 480);
        WR8(d + 22, 8); WR8(d + 23, 16); WR8(d + 24, 1); WR8(d + 25, 8); WR8(d + 26, 1);
        WR8(d + 27, 4); WR8(d + 28, 0); WR8(d + 29, 1); WR8(d + 30, 1);
        *ax = 0x004f; return;
    }
    case 0x02: set_mode(*bx & 0x1ff); *ax = 0x004f; return;
    case 0x03: *bx = (uint16_t)mode; *ax = 0x004f; return;
    case 0x05:
        if ((*bx >> 8) == 0) video_bank_switch(*bx & 0xff, *dx);
        else *dx = (uint16_t)cur_bank;
        *ax = 0x004f; return;
    case 0x06: *bx = 640; *cx = 640; *dx = 3276; *ax = 0x004f; return;
    case 0x07: if ((*bx & 0xff) == 0) display_start = (uint32_t)*dx * pitch + *cx; else { *cx = 0; *dx = 0; } *ax = 0x004f; return;
    }
    TRACE("VESA %04x\n", *ax);
    *ax = 0x014f;
}

void video_int10(void)
{
    uint16_t ax = AX, bx = BX, cx = CX, dx = DX;
    TRACE("int10 ax=%04x bx=%04x\n", ax, bx);
    switch (AH) {
    case 0x00: set_mode(AL & 0x7f); return;
    case 0x0f: AL = (uint8_t)mode; AH = 80; BH = 0; return;
    case 0x10:
        if (AL == 0x10) { dac[BX & 255][0] = DH & 63; dac[BX & 255][1] = CH & 63; dac[BX & 255][2] = CL & 63; return; }
        if (AL == 0x15) { DH = dac[BL][0]; CH = dac[BL][1]; CL = dac[BL][2]; return; }
        if (AL == 0x12) { uint32_t p = SB[ES] + EDX; for (int i = 0; i < CX; i++) for (int c = 0; c < 3; c++) dac[(BX + i) & 255][c] = RD8(p + i * 3 + c) & 63; return; }
        if (AL == 0x17) { uint32_t p = SB[ES] + EDX; for (int i = 0; i < CX; i++) for (int c = 0; c < 3; c++) WR8(p + i * 3 + c, dac[(BX + i) & 255][c]); return; }
        return;
    case 0x4f: vesa(SB[ES] + EDI, &ax, &bx, &cx, &dx); AX = ax; BX = bx; CX = cx; DX = dx; return;
    case 0x1a: if (AL == 0) { AL = 0x1a; BL = 0x08; BH = 0; } return;          /* display combination: VGA colour */
    case 0x12: if (BL == 0x10) { BH = 0; BL = 3; CH = 0; CL = 9; } return;     /* EGA/VGA info */
    case 0x1b: AL = 0x1b; return;
    case 0x01: case 0x02: case 0x03: case 0x05: case 0x06: case 0x08: case 0x09: case 0x0e: case 0x11: return;
    }
    TRACE("int10 ah=%02x unhandled\n", AH);
}

void video_realmode_int10(uint32_t rm)
{
    uint16_t ax = RD16(rm + 0x1c), bx = RD16(rm + 0x10), cx = RD16(rm + 0x18), dx = RD16(rm + 0x14);
    uint32_t esdi = ((uint32_t)RD16(rm + 0x22) << 4) + RD16(rm + 0x00);
    if ((ax >> 8) == 0x4f) vesa(esdi, &ax, &bx, &cx, &dx);
    else if ((ax >> 8) == 0x00) set_mode(ax & 0x7f);
    else if (ax == 0x1012) {
        uint32_t p = ((uint32_t)RD16(rm + 0x22) << 4) + dx;
        for (int i = 0; i < cx; i++) for (int c = 0; c < 3; c++) dac[(bx + i) & 255][c] = RD8(p + i * 3 + c) & 63;
    } else if (ax == 0x1017) {
        uint32_t p = ((uint32_t)RD16(rm + 0x22) << 4) + dx;
        for (int i = 0; i < cx; i++) for (int c = 0; c < 3; c++) WR8(p + i * 3 + c, dac[(bx + i) & 255][c]);
    } else TRACE("RM int10 ax=%04x unhandled\n", ax);
    WR16(rm + 0x1c, ax); WR16(rm + 0x10, bx); WR16(rm + 0x18, cx); WR16(rm + 0x14, dx);
}
