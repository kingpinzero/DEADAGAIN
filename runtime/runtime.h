/* runtime.h - internal interfaces of the DOS / hardware emulation layer. */
#pragma once
#include "cpu.h"
#include <stdio.h>

extern int rt_trace;                 /* PFD_TRACE=1: log DOS/DPMI calls */
#define TRACE(...) do { if (rt_trace) { fprintf(stderr, __VA_ARGS__); } } while (0)

int le_load(const char *path, uint32_t *entry, uint32_t *stack);
void rt_fatal(const char *fmt, ...);

/* memory map (linear guest addresses) */
#define LIN_PSP        0x00008000u
#define LIN_ENV        0x00008200u
#define LIN_DTA_DEF    0x00008080u
#define LIN_DOSMEM     0x00010000u   /* DPMI DOS-memory allocations */
#define LIN_DOSMEM_END 0x0009f000u
#define LIN_VGA        0x000a0000u
#define LIN_HEAP       0x00200000u   /* extended-memory allocations */

/* selectors */
#define SEL_CODE 0x168
#define SEL_DATA 0x170
#define SEL_PSP  0x24
#define SEL_ENV  0x2c
uint32_t sel_base(uint16_t sel);
uint16_t sel_alloc(uint32_t base, uint32_t limit);
void sel_set_base(uint16_t sel, uint32_t base);
void sel_set_limit(uint16_t sel, uint32_t limit);
uint32_t sel_limit(uint16_t sel);

/* dos.c */
void dos_init(const char *gamedir, const char *cue);
void dos_int21(void);
void dpmi_int31(void);
void dos_int2f(void);
void realmode_int(int n, uint32_t rmcs);
uint32_t dos_alloc_paras(uint32_t paras);
extern char game_dir[1024];

/* video.c */
void video_int10(void);
void video_realmode_int10(uint32_t rmcs);
uint8_t vga_in(uint16_t port);
void vga_out(uint16_t port, uint8_t v);
void video_present(void);
void video_bank_switch(int window, int bank);
int video_init(int headless);
void video_screenshot(const char *path);

/* platform.c (SDL) */
void plat_init(int headless);
void plat_pump(void);
uint64_t plat_ticks_us(void);
void plat_sleep_us(uint64_t us);
void plat_present(const uint8_t *pixels, int w, int h, const uint8_t *pal_rgb);
void plat_audio_init(void);
void plat_quit(void);

/* input */
void kbd_push(uint8_t scancode);
uint8_t kbd_port60(void);
int kbd_pending(void);

/* timer / irq */
extern uint32_t pit_divisor;
extern uint32_t irq_vec[256];       /* protected-mode handler (guest linear address), 0 = default */
extern uint16_t irq_sel[256];
void irq_raise(int irq);
void irq_chain(uint32_t target);

/* cd audio (cdaudio.c) */
void cd_init(const char *cue_path);
void cd_play(uint32_t start_lba, uint32_t nsectors);
void cd_stop(void);
void cd_resume(void);
int cd_playing(void);
uint32_t cd_position(void);
int cd_tracks(int *first, int *last);
uint32_t cd_track_start(int t);
int cd_track_is_audio(int t);
uint32_t cd_leadout(void);
void cd_mix(int16_t *out, int frames);
void sfx_mix(int16_t *out, int frames);
void cd_tick(uint64_t now_us);          /* advances playback when there is no audio device */
extern int audio_active;
extern int cd_volume;

/* guest function lookup */
guest_fn dispatch_lookup(uint32_t addr);
void call_guest(uint32_t addr);
