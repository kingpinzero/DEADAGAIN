/* runtime.c - CPU glue: globals, dispatch, interrupts, ports, selectors, main(). */
#include "runtime.h"
#include <SDL.h>
#include <stdlib.h>
#include <stdarg.h>
#include <math.h>
#include <string.h>
#include <setjmp.h>

uint8_t *MEM;
regs_t R;
uint16_t SEG[6];
uint32_t SB[6];
int DF, IFLAG = 1;
lazyflags_t FL;
#ifdef PFD_FNTRACE
uint32_t shadow[4096]; int shadow_top;
#endif
double FPU_ST[8]; int FPU_TOP; uint16_t FPU_CW = 0x37f, FPU_SW;
volatile int rt_pending;
int rt_trace;

#ifdef PFD_JIT
/* the game code is compiled at startup (jit.c) */
extern const dispatch_entry_t *pfd_jit_dispatch;
extern int pfd_jit_dispatch_count;
extern uint32_t pfd_jit_entry, pfd_jit_stack;
#define game_dispatch pfd_jit_dispatch
#define game_dispatch_count pfd_jit_dispatch_count
#define game_entry pfd_jit_entry
#define game_stack pfd_jit_stack
int jit_load(const char *dir, const char *libdir, const char *cpu_h, size_t cpu_n, char *err, size_t en);
extern const unsigned char cpu_h_src[];
extern const size_t cpu_h_src_size;
#else
extern const dispatch_entry_t game_dispatch[];
extern const int game_dispatch_count;
#endif

#ifdef PFD_FNTRACE
uint32_t fn_ring[256]; unsigned fn_ring_pos; int fn_log;
void shadow_mismatch(uint32_t got)
{
    static int reported[64]; static int nrep;
    for (int i = 0; i < nrep; i++) if (reported[i] == (int)got) return;
    if (nrep < 64) reported[nrep++] = (int)got;
    fprintf(stderr, "WARNING: ret to %05x but caller expected %05x\n", got - RELOC, shadow[(shadow_top - 1) & 4095] - RELOC);
    rt_dump_trace();
}
uint32_t diff_addr, diff_sp; static int diff_n, diff_count;
void rt_snapshot(const char *path);
void diff_enter(uint32_t a)
{
    (void)a;
    if (++diff_count != diff_n) return;
    void dos_dump_handles(const char *); dos_dump_handles("/tmp/pre.handles");
    rt_snapshot("/tmp/pre.bin"); diff_sp = ESP;
}
void diff_check(void)
{
    if (ESP == diff_sp + 4) { rt_snapshot("/tmp/post.bin"); fprintf(stderr, "diff snapshots written\n"); exit(0); }
}
void fn_log_print(uint32_t a) { fprintf(stderr, "> %05x esp=%08x eax=%08x edx=%08x\n", a, ESP, EAX, EDX); }
#endif
void rt_dump_trace(void);
void rt_where(void)
{
    fprintf(stderr, "where: IF=%d\n", IFLAG);
#ifdef PFD_FNTRACE
    fprintf(stderr, "call stack:"); for (int i = 0; i < shadow_top && i < 64; i++) fprintf(stderr, " %05x", shadow[i] - RELOC); fprintf(stderr, "\n");
#endif
    rt_dump_trace();
}
void rt_dump_trace(void)
{
#ifdef PFD_FNTRACE
    fprintf(stderr, "last functions:");
    for (unsigned i = fn_ring_pos - 64; i != fn_ring_pos; i++) fprintf(stderr, " %05x", fn_ring[i & 255]);
    fprintf(stderr, "\n");
#endif
}
void rt_fatal(const char *fmt, ...)
{
    rt_dump_trace();
    char msg[512];
    va_list ap; va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap); va_end(ap);
    fprintf(stderr, "\n*** fatal: %s", msg);
    FILE *log = fopen("pfd-crash.txt", "w");
    if (log) {
        fprintf(log, "fatal: %s\nEAX=%08x EBX=%08x ECX=%08x EDX=%08x ESI=%08x EDI=%08x EBP=%08x ESP=%08x\nstack:",
                msg, EAX, EBX, ECX, EDX, ESI, EDI, EBP, ESP);
        for (int i = 0; i < 16; i++) fprintf(log, " %08x", RD32(ESP + i * 4));
        fprintf(log, "\n"); fclose(log);
    }
    { char box[700]; snprintf(box, sizeof box, "The game stopped because of an emulation error:\n\n%s\n\nDetails were written to pfd-crash.txt.", msg);
      SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Pray for Death", box, NULL); }
    fprintf(stderr, "\n    EAX=%08x EBX=%08x ECX=%08x EDX=%08x ESI=%08x EDI=%08x EBP=%08x ESP=%08x\n",
            EAX, EBX, ECX, EDX, ESI, EDI, EBP, ESP);
    fprintf(stderr, "    stack:");
    for (int i = 0; i < 16; i++) fprintf(stderr, " %08x", RD32(ESP + i * 4));
    fprintf(stderr, "\n");
    video_screenshot("crash.bmp");
    plat_quit();
    exit(1);
}

/* ------------------------------------------------------------- eflags */
uint32_t get_eflags(void)
{
    if ((FL.op >> 2) == K_FLAGS) return (FL.r & 0x8d5) | 0x202 | (DF << 10);
    return get_cf() | (get_pf() << 2) | (get_zf() << 6) | (get_sf() << 7) | (get_of() << 11) | 0x202 | (DF << 10);
}
void set_eflags(uint32_t f) { FL.op = FLAGS32; FL.r = f; DF = (f >> 10) & 1; IFLAG = (f >> 9) & 1; }

void rt_divide_error(void) { rt_fatal("divide error"); }

double fpu_round(double v)
{
    switch ((FPU_CW >> 10) & 3) {
    case 0: return nearbyint(v);
    case 1: return floor(v);
    case 2: return ceil(v);
    default: return trunc(v);
    }
}
double rdf80(uint32_t a)
{
    uint64_t m = RD64(a); uint16_t se = RD16(a + 8);
    int e = se & 0x7fff; if (!e && !m) return 0.0;
    double v = ldexp((double)m, e - 16383 - 63);
    return (se & 0x8000) ? -v : v;
}
void wrf80(uint32_t a, double d)
{
    if (d == 0) { WR64(a, 0); WR16(a + 8, 0); return; }
    int e; double fr = frexp(fabs(d), &e);
    uint64_t m = (uint64_t)ldexp(fr, 64);
    WR64(a, m); WR16(a + 8, (uint16_t)((e - 1 + 16383) | (d < 0 ? 0x8000 : 0)));
}
void fpu_compare(double a, double b)
{
    FPU_SW &= ~0x4500;
    if (a < b) FPU_SW |= 0x0100; else if (a == b) FPU_SW |= 0x4000; else if (a != a || b != b) FPU_SW |= 0x4500;
}
void fpu_comi(double a, double b)
{
    uint32_t f = get_eflags() & ~0x45u;
    if (a < b) f |= 1; else if (a == b) f |= 0x40; else if (a != a || b != b) f |= 0x45;
    set_flags_word(f);
}

/* ------------------------------------------------------------ dispatch */
guest_fn dispatch_lookup(uint32_t addr)
{
    int lo = 0, hi = game_dispatch_count - 1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (game_dispatch[m].addr == addr) return game_dispatch[m].fn;
        if (game_dispatch[m].addr < addr) lo = m + 1; else hi = m - 1;
    }
    return NULL;
}

/* special targets living in a reserved area: default interrupt handlers etc. */
#define STUB_BASE 0x00007000u
void CALL_INDIRECT(uint32_t t)
{
    guest_fn f = dispatch_lookup(t);
#ifdef PFD_FNTRACE
    if (f) { shadow[shadow_top++ & 4095] = RD32(ESP); f(); shadow_top--; if (diff_sp) diff_check(); return; }
#else
    if (f) { f(); return; }
#endif
    if (t >= STUB_BASE && t < STUB_BASE + 0x100) {   /* default IRQ handler: acts like iretd */
        ESP += 12; return;
    }
    rt_fatal("indirect call/jump to unknown address %08x (orig %05x)", t, t - RELOC);
}
void JUMP_INDIRECT(uint32_t t)
{
    guest_fn f = dispatch_lookup(t);
    if (f) { f(); return; }
    CALL_INDIRECT(t);
}
void call_guest(uint32_t addr) { CALL_INDIRECT(addr); }

void rt_unimpl(uint32_t addr, const char *what)
{
    rt_fatal("unimplemented at %05x: %s", addr, what);
}
void rt_bad_switch(uint32_t addr, uint32_t idx) { rt_fatal("switch at %05x: index %u out of table", addr, idx); }

/* ------------------------------------------------------------ selectors */
typedef struct { uint32_t base, limit; int used; } desc_t;
static desc_t gdt[1024];
static void sel_init(void)
{
    gdt[SEL_CODE >> 3] = (desc_t){ 0, 0xffffffff, 1 };
    gdt[SEL_DATA >> 3] = (desc_t){ 0, 0xffffffff, 1 };
    gdt[SEL_PSP >> 3] = (desc_t){ LIN_PSP, 0xff, 1 };
    gdt[SEL_ENV >> 3] = (desc_t){ LIN_ENV, 0x7ff, 1 };
}
uint32_t sel_base(uint16_t sel) { return gdt[(sel >> 3) & 1023].base; }
uint32_t sel_limit(uint16_t sel) { return gdt[(sel >> 3) & 1023].limit; }
uint16_t sel_alloc(uint32_t base, uint32_t limit)
{
    for (int i = 0x40; i < 1024; i++) if (!gdt[i].used) { gdt[i] = (desc_t){ base, limit, 1 }; return (uint16_t)(i << 3 | 3); }
    rt_fatal("out of selectors");
    return 0;
}
void sel_set_base(uint16_t sel, uint32_t base) { gdt[(sel >> 3) & 1023].base = base; }
void sel_set_limit(uint16_t sel, uint32_t limit) { gdt[(sel >> 3) & 1023].limit = limit; }
void sel_free(uint16_t sel) { gdt[(sel >> 3) & 1023].used = 0; }
void set_seg(int s, uint32_t sel) { SEG[s] = (uint16_t)sel; SB[s] = sel_base((uint16_t)sel); }
uint32_t rt_lsl(uint16_t sel)
{
    desc_t *d = &gdt[(sel >> 3) & 1023];
    set_flags_word((get_eflags() & ~0x40u) | (d->used ? 0x40 : 0));
    return d->limit;
}
uint32_t rt_lar(uint16_t sel)
{
    desc_t *d = &gdt[(sel >> 3) & 1023];
    set_flags_word((get_eflags() & ~0x40u) | (d->used ? 0x40 : 0));
    return sel == SEL_CODE ? 0x00cf9a00 : 0x00cf9200;
}

/* ------------------------------------------------------------ interrupts */
uint32_t irq_vec[256];
uint16_t irq_sel[256];
static int in_irq;
static uint64_t next_tick_us, next_frame_us, next_pump_us;
uint32_t pit_divisor = 65536;
static int pending_irq[16];

void irq_raise(int irq) { pending_irq[irq] = 1; rt_pending = 1; }

/* Interrupt handlers run as nested C calls.  A handler can leave through
 * _chain_intr (a far jump to the previous handler); that path ends with a
 * longjmp back to the frame that invoked the interrupt. */
#if defined(_WIN32) && defined(__GNUC__)
/* GCC's builtin pair only restores the registers: no SEH unwinding, which the
   code compiled by TinyCC at startup could not support (jit.c) */
typedef void *irq_buf[5];
#define IRQ_SETJMP(b) __builtin_setjmp(b)
#define IRQ_LONGJMP(b) __builtin_longjmp(b, 1)
#else
typedef jmp_buf irq_buf;
#define IRQ_SETJMP(b) setjmp(b)
#define IRQ_LONGJMP(b) longjmp(b, 1)
#endif
static irq_buf irq_jb[8]; static int irq_depth;
static uint16_t saved_segs[8][6];

void irq_chain(uint32_t target)
{
    /* the stack now holds the original iretd frame */
    if (target >= 0x7000 && target < 0x7100) ESP += 12;   /* default handler: just iret */
    else call_guest(target);
    if (irq_depth > 0) IRQ_LONGJMP(irq_jb[irq_depth - 1]);
    rt_fatal("_chain_intr outside of an interrupt");
}

static void run_handler(uint32_t handler)
{
    PUSH32(get_eflags()); PUSH32(SEL_CODE); PUSH32(0xdeadbeef);
    if (irq_depth >= 8) rt_fatal("interrupt nesting too deep");
    memcpy(saved_segs[irq_depth], SEG, sizeof SEG);
#ifdef PFD_FNTRACE
    int st = shadow_top;
#endif
    if (!IRQ_SETJMP(irq_jb[irq_depth++])) call_guest(handler);
    irq_depth--;
#ifdef PFD_FNTRACE
    shadow_top = st;
#endif
    for (int s = 0; s < 6; s++) set_seg(s, saved_segs[irq_depth][s]);
}

static void deliver(int vec)
{
    if (!irq_vec[vec]) return;
    lazyflags_t fl = FL; int df = DF;
    regs_t saved = R;
    in_irq = 1; IFLAG = 0;
    run_handler(irq_vec[vec]);
    in_irq = 0; IFLAG = 1;
    if (ESP != saved.sp.d) fprintf(stderr, "irq %02x: unbalanced stack (%08x vs %08x)\n", vec, ESP, saved.sp.d);
    R = saved; FL = fl; DF = df;
}

static uint64_t off_since; static int told;
void rt_service(void)
{
    rt_pending = 0;
    if (in_irq) return;
    uint64_t now = plat_ticks_us();
    if (now >= next_pump_us) { plat_pump(); next_pump_us = now + 4000; }
    if (now >= next_frame_us) { video_present(); cd_tick(now); next_frame_us = now + 14286; }
    if (!IFLAG) {
        /* diagnostics: the game waiting with interrupts off */
        if (!off_since) off_since = now;
        else if (now - off_since > 2000000 && !told) {
            told = 1;
            fprintf(stderr, "warning: interrupts off for 2 s\n");
#ifdef PFD_FNTRACE
            fprintf(stderr, "call stack:"); for (int i = 0; i < shadow_top && i < 64; i++) fprintf(stderr, " %05x", shadow[i] - RELOC); fprintf(stderr, "\n");
#endif
            rt_dump_trace();
        }
        rt_pending = 1; return;
    }
    off_since = 0;
    /* timer: PIT input clock 1193182 Hz */
    uint64_t period = (uint64_t)pit_divisor * 1000000ull / 1193182ull;
    if (period < 200) period = 200;
    int n = 0;
    while (now >= next_tick_us && n < 4) {
        if (irq_vec[0x08]) deliver(0x08);
        WR32(0x46c, (uint32_t)(now * 182 / 10000000));
        next_tick_us += period; n++;
    }
    if (now >= next_tick_us) next_tick_us = now + period;  /* don't spiral after a stall */
    if (pending_irq[1] || kbd_pending()) {
        pending_irq[1] = 0;
        if (irq_vec[0x09]) deliver(0x09);
        if (kbd_pending()) rt_pending = 1;
    }
}

void rt_idle_wait(void)
{
    uint64_t now = plat_ticks_us();
    if (next_tick_us > now + 1500) plat_sleep_us(next_tick_us - now - 1000);
    rt_service();
}

void rt_int(int n)
{
    switch (n) {
    case 0x21: dos_int21(); break;
    case 0x31: dpmi_int31(); break;
    case 0x10: video_int10(); break;
    case 0x2f: dos_int2f(); break;
    case 0x33: EAX = 0; break;    /* no mouse */
    case 0x16:  /* BIOS keyboard */
        if (AH == 1 || AH == 0x11) { set_flags_word(get_eflags() | 0x40); }
        else if (AH == 2) { AL = 0; }
        else { TRACE("int16 ah=%02x\n", AH); AX = 0; }
        break;
    case 0x1a: { uint64_t t = plat_ticks_us() * 182 / 10000000; CX = (uint16_t)(t >> 16); DX = (uint16_t)t; AL = 0; break; }
    case 0x15: set_flags_word(get_eflags() | 1); break;
    default:
        if (irq_vec[n]) { run_handler(irq_vec[n]); return; }   /* software int into a guest handler */
        rt_fatal("int %02x ah=%02x not implemented", n, AH);
    }
}

/* ------------------------------------------------------------- I/O ports */
static uint8_t pit_latch_lo; static int pit_phase, pic_mask;
uint8_t rt_in8(uint16_t port)
{
    if ((port >= 0x3c0 && port <= 0x3df)) return vga_in(port);
    switch (port) {
    case 0x60: return kbd_port60();
    case 0x61: return 0;
    case 0x64: return kbd_pending() ? 1 : 0;
    case 0x21: return (uint8_t)pic_mask;
    case 0x40: { uint32_t c = (uint32_t)(plat_ticks_us() * 1193182ull / 1000000ull) % (pit_divisor ? pit_divisor : 65536);
                 c = (pit_divisor ? pit_divisor : 65536) - c; return (uint8_t)(pit_phase++ & 1 ? c >> 8 : c); }
    case 0x201: return 0xff;    /* no joystick */
    }
    TRACE("in8 %03x\n", port);
    return 0xff;
}
uint16_t rt_in16(uint16_t port) { return rt_in8(port) | (rt_in8(port + 1) << 8); }
uint32_t rt_in32(uint16_t port) { return rt_in16(port) | ((uint32_t)rt_in16(port + 2) << 16); }
void rt_out8(uint16_t port, uint8_t v)
{
    if (port >= 0x3c0 && port <= 0x3df) { vga_out(port, v); return; }
    switch (port) {
    case 0x20: case 0xa0: return;          /* EOI */
    case 0x21: pic_mask = v; return;
    case 0x43: pit_phase = 0; return;
    case 0x40:
        if (pit_phase == 0) { pit_latch_lo = v; pit_phase = 1; }
        else { pit_divisor = pit_latch_lo | (v << 8); if (!pit_divisor) pit_divisor = 65536; pit_phase = 0;
               TRACE("PIT divisor %u (%.1f Hz)\n", pit_divisor, 1193182.0 / pit_divisor); }
        return;
    case 0x61: return;
    }
    TRACE("out8 %03x,%02x\n", port, v);
}
void rt_out16(uint16_t port, uint16_t v) { rt_out8(port, (uint8_t)v); rt_out8(port + 1, (uint8_t)(v >> 8)); }
void rt_out32(uint16_t port, uint32_t v) { rt_out16(port, (uint16_t)v); rt_out16(port + 2, (uint16_t)(v >> 16)); }
void ONCE_OUTSB(void) { rt_out8(DX, RD8(SB[DS] + ESI)); ESI += STEP(1); }
void ONCE_OUTSD(void) { rt_out32(DX, RD32(SB[DS] + ESI)); ESI += STEP(4); }
void ONCE_INSB(void) { WR8(SB[ES] + EDI, rt_in8(DX)); EDI += STEP(1); }
void ONCE_INSD(void) { WR32(SB[ES] + EDI, rt_in32(DX)); EDI += STEP(4); }
void REP_OUTSB(void) { for (; ECX; ECX--) ONCE_OUTSB(); }
void REP_INSB(void) { for (; ECX; ECX--) ONCE_INSB(); }
void REP_OUTSW(void) { for (; ECX; ECX--) { rt_out16(DX, RD16(SB[DS] + ESI)); ESI += STEP(2); } }
void REP_INSW(void) { for (; ECX; ECX--) { WR16(SB[ES] + EDI, rt_in16(DX)); EDI += STEP(2); } }

/* ------------------------------------------------------------------ main */
#ifndef PFD_JIT
extern const uint32_t game_entry, game_stack;
#endif

static int file_exists(const char *p) { FILE *f = fopen(p, "rb"); if (f) fclose(f); return f != NULL; }

/* Look for the folder holding PRAY.EXE: argument, $PFD_GAMEDIR, current folder,
 * next to our executable, and the usual sub-folders of a CD/GOG-style install. */
static const char *find_game_dir(int argc, char **argv)
{
    static char buf[1200];
    const char *cands[8]; int n = 0;
    if (argc > 1) cands[n++] = argv[1];
    if (getenv("PFD_GAMEDIR")) cands[n++] = getenv("PFD_GAMEDIR");
    cands[n++] = ".";
    char *base = SDL_GetBasePath();
    static char b1[1100], b2[1100], b3[1100];
    if (base) {
        snprintf(b1, sizeof b1, "%s", base); cands[n++] = b1;
        snprintf(b2, sizeof b2, "%sPRAY", base); cands[n++] = b2;
        snprintf(b3, sizeof b3, "%sPrayforD/PRAY", base); cands[n++] = b3;
        SDL_free(base);
    }
    for (int i = 0; i < n; i++) {
        snprintf(buf, sizeof buf, "%s/PRAY.EXE", cands[i]);
        if (file_exists(buf)) { snprintf(buf, sizeof buf, "%s", cands[i]); return buf; }
    }
    return argc > 1 ? argv[1] : ".";
}

/* The CD image: $PFD_CUE, or a .cue next to / above the game folder. */
static const char *find_cue(const char *dir)
{
    static char buf[1200];
    if (getenv("PFD_CUE")) return getenv("PFD_CUE");
    const char *sub[] = { "/cd/pray4death.cue", "/../cd/pray4death.cue", "/../pray4death.cue", "/pray4death.cue", "/../cd/PRAY4DEATH.CUE", "/../PrayForDeath.cue", NULL };
    for (int i = 0; sub[i]; i++) { snprintf(buf, sizeof buf, "%s%s", dir, sub[i]); if (file_exists(buf)) return buf; }
    snprintf(buf, sizeof buf, "%s/../cd/pray4death.cue", dir);
    return buf;
}

int rt_argc; char **rt_argv;
int main(int argc, char **argv)
{
    rt_argc = argc; rt_argv = argv;
    const char *dir = find_game_dir(argc, argv);
#ifdef _WIN32
    /* a windowed program has no console: messages go to a log next to the game */
    { char log[1200]; snprintf(log, sizeof log, "%s/pfd-log.txt", dir); freopen(log, "w", stderr); setvbuf(stderr, NULL, _IONBF, 0); }
#endif
    fprintf(stderr, "Pray for Death port, built %s %s\n", __DATE__, __TIME__);
    rt_trace = getenv("PFD_TRACE") ? atoi(getenv("PFD_TRACE")) : 0;
#ifdef PFD_FNTRACE
    fn_log = getenv("PFD_CALLLOG") != NULL;
    if (getenv("PFD_DIFF")) { sscanf(getenv("PFD_DIFF"), "%x:%d", &diff_addr, &diff_n); diff_addr += 0; }
#endif
    MEM = calloc(1, MEM_SIZE + 0x10000);
    sel_init();
    char exe[1200]; snprintf(exe, sizeof exe, "%s/PRAY.EXE", dir);
    uint32_t entry, stack;
    if (le_load(exe, &entry, &stack)) {
        char msg[1500];
        snprintf(msg, sizeof msg, "Cannot find PRAY.EXE (looked in %s).\n\nStart the port with the folder that contains PRAY.EXE as argument, "
                 "or copy the executable into that folder.", dir);
        fprintf(stderr, "%s\n", msg);
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Pray for Death", msg, NULL);
        return 1;
    }
#ifdef PFD_JIT
    {
        /* the translated game: "recomp" next to the executable (put there by the
           setup) or in the game folder; libtcc1.a in its "lib" subfolder */
        char gen[1300], err[1200]; const char *base = SDL_GetBasePath();
        snprintf(gen, sizeof gen, "%srecomp", base ? base : "./");
        if (!file_exists(strcat(strcpy(err, gen), "/game_dispatch.c"))) snprintf(gen, sizeof gen, "%s/recomp", dir);
        if (getenv("PFD_RECOMP_DIR")) snprintf(gen, sizeof gen, "%s", getenv("PFD_RECOMP_DIR"));
        uint64_t t0 = SDL_GetPerformanceCounter();
        if (!jit_load(gen, getenv("PFD_TCC_LIB") ? getenv("PFD_TCC_LIB") : gen, (const char *)cpu_h_src, cpu_h_src_size, err, sizeof err)) {
            char msg[1500];
            snprintf(msg, sizeof msg, "The translated game could not be loaded (%s).\n\nRun the setup again to translate your copy of the game.", err);
            fprintf(stderr, "%s\n", msg);
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Pray for Death: Dead Again", msg, NULL);
            return 1;
        }
        fprintf(stderr, "game code compiled in %.0f ms (PRAY.EXE %s, %d functions)\n",
                (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 / (double)SDL_GetPerformanceFrequency(), pfd_game_version, game_dispatch_count);
    }
#endif
    if (entry != game_entry) {
        fprintf(stderr, "This build was generated from a different PRAY.EXE (entry %x vs %x).\n", entry, game_entry);
        return 1;
    }
    int headless = getenv("PFD_HEADLESS") != NULL;
    plat_init(headless);
    video_init(headless);
    dos_init(dir, find_cue(dir));
    for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--export-texts")) {
        /* lang/en.txt from the user's own .INS files, the base for a translation (lang.c) */
        int lang_export(char *, size_t);
        char out[1300], m[1500]; int n = lang_export(out, sizeof out);
        if (n) snprintf(m, sizeof m, "%d texts written to %s", n, out);
        else snprintf(m, sizeof m, "Could not write the texts (no .INS files in %s?)", dir);
        fprintf(stderr, "%s\n", m);
        if (!headless) SDL_ShowSimpleMessageBox(n ? SDL_MESSAGEBOX_INFORMATION : SDL_MESSAGEBOX_ERROR, "Pray for Death", m, NULL);
        plat_quit(); return n ? 0 : 1;
    }
    for (int i = 0; i < 6; i++) set_seg(i, SEL_DATA);
    set_seg(CS, SEL_CODE);
    set_seg(ES, SEL_PSP);
    ESP = stack;
    fpu_init();
    uint64_t now = plat_ticks_us(); next_tick_us = now; next_frame_us = now;
    PUSH32(0xdeadbeef);
    call_guest(entry);
    fprintf(stderr, "game returned from entry point\n");
    plat_quit();
    return 0;
}

/* debugging aid: dump CPU state + low 16 MB of guest memory (used by tools/difftest.py) */
void rt_snapshot(const char *path)
{
    FILE *f = fopen(path, "wb"); if (!f) return;
    fwrite(&R, sizeof R, 1, f); fwrite(&DF, sizeof DF, 1, f);
    uint32_t fl = get_eflags(); fwrite(&fl, 4, 1, f);
    fwrite(MEM, 1, 0x01000000, f);
    fclose(f);
}
