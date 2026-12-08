/*
 * cpu.h - execution model shared by the recompiled game code and the runtime.
 *
 * Guest state is global: register file R, segment selectors/bases, lazy flags FL
 * and a flat 64 MB guest memory MEM.  Guest addresses are linear addresses as
 * DOS/4GW would see them; the two LE objects are loaded RELOC bytes above their
 * link-time addresses so that conventional memory (VGA, DOS buffers) stays free.
 */
#pragma once
#if defined(PFD_JIT_GUEST) && defined(_WIN32)
/* on Windows libtcc links the runtime's symbols as DLL imports: variables
   must say so (functions get a thunk) */
#define PFD_DATA __declspec(dllimport)
#else
#define PFD_DATA
#endif
#ifdef PFD_JIT_GUEST
/* compiled by libtcc inside the game (runtime/jit.c): no system headers */
typedef signed char int8_t; typedef unsigned char uint8_t;
typedef short int16_t; typedef unsigned short uint16_t;
typedef int int32_t; typedef unsigned int uint32_t;
typedef long long int64_t; typedef unsigned long long uint64_t;
typedef __SIZE_TYPE__ size_t;
void *memcpy(void *, const void *, size_t);
void *memset(void *, int, size_t);
void *memmove(void *, const void *, size_t);
#else
#include <stdint.h>
#include <string.h>
#endif
#ifdef __TINYC__
/* TinyCC has no GCC bit builtins: portable versions (bsr/bsf, parity flag) */
static inline int pfd_clz(uint32_t v) { int n = 0; if (!v) return 32; while (!(v & 0x80000000u)) { v <<= 1; n++; } return n; }
static inline int pfd_ctz(uint32_t v) { int n = 0; if (!v) return 32; while (!(v & 1)) { v >>= 1; n++; } return n; }
static inline int pfd_parity(uint32_t v) { v ^= v >> 16; v ^= v >> 8; v ^= v >> 4; v ^= v >> 2; v ^= v >> 1; return v & 1; }
#define __builtin_clz pfd_clz
#define __builtin_ctz pfd_ctz
#define __builtin_parity pfd_parity
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------- memory */
#define MEM_SIZE  0x04000000u           /* 64 MB guest address space */
#define MEM_MASK  (MEM_SIZE - 1)
#define RELOC     0x00100000u           /* load bias for both LE objects */
#define A(orig)   ((uint32_t)(orig) + RELOC)
/* The runtime writes addresses of the 1.0 build; GA() moves them to the build
   that was recompiled (1.1: tools/port_sym.py, table in gen/game_version.c). */
#if defined(PFD_JIT) && !defined(PFD_JIT_GUEST)
/* runtime of a JIT build: the table comes from the code compiled at startup */
extern uint32_t (*pfd_jit_gv)(uint32_t);
extern const char *pfd_jit_version;
#define pfd_gv(a) pfd_jit_gv(a)
#define pfd_game_version pfd_jit_version
#else
uint32_t pfd_gv(uint32_t a);
extern const char pfd_game_version[];
#endif
#define GA(orig)  A(pfd_gv(orig))

extern PFD_DATA uint8_t *MEM;

static inline uint8_t  RD8 (uint32_t a) { return MEM[a & MEM_MASK]; }
static inline uint16_t RD16(uint32_t a) { uint16_t v; memcpy(&v, MEM + (a & MEM_MASK), 2); return v; }
static inline uint32_t RD32(uint32_t a) { uint32_t v; memcpy(&v, MEM + (a & MEM_MASK), 4); return v; }
static inline uint64_t RD64(uint32_t a) { uint64_t v; memcpy(&v, MEM + (a & MEM_MASK), 8); return v; }
static inline void WR8 (uint32_t a, uint8_t  v) { MEM[a & MEM_MASK] = v; }
static inline void WR16(uint32_t a, uint16_t v) { memcpy(MEM + (a & MEM_MASK), &v, 2); }
static inline void WR32(uint32_t a, uint32_t v) { memcpy(MEM + (a & MEM_MASK), &v, 4); }
static inline void WR64(uint32_t a, uint64_t v) { memcpy(MEM + (a & MEM_MASK), &v, 8); }

/* ------------------------------------------------------------- registers */
typedef union { uint32_t d; uint16_t w; struct { uint8_t l, h; } b; } reg_t;
typedef struct { reg_t a, b, c, d, si, di, bp, sp; } regs_t;
extern PFD_DATA regs_t R;

#define EAX R.a.d
#define EBX R.b.d
#define ECX R.c.d
#define EDX R.d.d
#define ESI R.si.d
#define EDI R.di.d
#define EBP R.bp.d
#define ESP R.sp.d
#define AX R.a.w
#define BX R.b.w
#define CX R.c.w
#define DX R.d.w
#define SI R.si.w
#define DI R.di.w
#define BP R.bp.w
#define SP R.sp.w
#define AL R.a.b.l
#define AH R.a.b.h
#define BL R.b.b.l
#define BH R.b.b.h
#define CL R.c.b.l
#define CH R.c.b.h
#define DL R.d.b.l
#define DH R.d.b.h

enum { ES = 0, CS = 1, SS = 2, DS = 3, FS = 4, GS = 5 };
extern PFD_DATA uint16_t SEG[6];
extern PFD_DATA uint32_t SB[6];                   /* segment bases */
void set_seg(int s, uint32_t sel);

extern PFD_DATA int DF, IFLAG;

/* ----------------------------------------------------------------- stack */
static inline void PUSH32(uint32_t v) { ESP -= 4; WR32(ESP, v); }
static inline void PUSH16(uint16_t v) { ESP -= 2; WR16(ESP, v); }
static inline uint32_t POP32(void) { uint32_t v = RD32(ESP); ESP += 4; return v; }
static inline uint16_t POP16(void) { uint16_t v = RD16(ESP); ESP += 2; return v; }
static inline void PUSHAD(void) {
    uint32_t sp = ESP;
    PUSH32(EAX); PUSH32(ECX); PUSH32(EDX); PUSH32(EBX);
    PUSH32(sp); PUSH32(EBP); PUSH32(ESI); PUSH32(EDI);
}
static inline void POPAD(void) {
    EDI = POP32(); ESI = POP32(); EBP = POP32(); ESP += 4;
    EBX = POP32(); EDX = POP32(); ECX = POP32(); EAX = POP32();
}

/* ------------------------------------------------------------------ flags
 * Flags are evaluated lazily: producers record the operation, its operands
 * and result; consumers compute only the flag they need.
 */
enum {
    K_ADD = 0, K_SUB = 1, K_LOGIC = 2, K_INC = 3, K_DEC = 4, K_ADC = 5, K_SBB = 6,
    K_SHF = 7,      /* shifts: c = CF, b = OF */
    K_FLAGS = 8     /* r holds an explicit EFLAGS image */
};
#define FLOP(k, sz) ((k) * 4 + (sz))
#define ADD8 FLOP(K_ADD,0)
#define ADD16 FLOP(K_ADD,1)
#define ADD32 FLOP(K_ADD,2)
#define SUB8 FLOP(K_SUB,0)
#define SUB16 FLOP(K_SUB,1)
#define SUB32 FLOP(K_SUB,2)
#define LOGIC8 FLOP(K_LOGIC,0)
#define LOGIC16 FLOP(K_LOGIC,1)
#define LOGIC32 FLOP(K_LOGIC,2)
#define INC8 FLOP(K_INC,0)
#define INC16 FLOP(K_INC,1)
#define INC32 FLOP(K_INC,2)
#define DEC8 FLOP(K_DEC,0)
#define DEC16 FLOP(K_DEC,1)
#define DEC32 FLOP(K_DEC,2)
#define ADC8 FLOP(K_ADC,0)
#define ADC16 FLOP(K_ADC,1)
#define ADC32 FLOP(K_ADC,2)
#define SBB8 FLOP(K_SBB,0)
#define SBB16 FLOP(K_SBB,1)
#define SBB32 FLOP(K_SBB,2)
#define SHF8 FLOP(K_SHF,0)
#define SHF16 FLOP(K_SHF,1)
#define SHF32 FLOP(K_SHF,2)
#define FLAGS32 FLOP(K_FLAGS,2)

typedef struct { uint32_t op, a, b, r, c; } lazyflags_t;
extern PFD_DATA lazyflags_t FL;
#define SETF(o, A_, B_, R_)      do { FL.op = (o); FL.a = (A_); FL.b = (B_); FL.r = (R_); } while (0)
#define SETFC(o, A_, B_, R_, C_) do { FL.op = (o); FL.a = (A_); FL.b = (B_); FL.r = (R_); FL.c = (C_); } while (0)

static inline uint32_t fl_sign(void) { return 0x80u << ((FL.op & 3) * 8); }
static inline uint32_t fl_mask(void) { return (FL.op & 3) == 2 ? 0xffffffffu : (FL.op & 3) == 1 ? 0xffffu : 0xffu; }

static inline uint32_t get_cf(void) {
    uint32_t m = fl_mask();
    switch (FL.op >> 2) {
    case K_ADD: return (FL.r & m) < (FL.a & m);
    case K_SUB: return (FL.a & m) < (FL.b & m);
    case K_LOGIC: return 0;
    case K_INC: case K_DEC: case K_SHF: return FL.c & 1;
    case K_ADC: return (FL.r & m) < (FL.a & m) || (FL.c && (FL.r & m) == (FL.a & m));
    case K_SBB: return (FL.a & m) < (FL.b & m) || (FL.c && (FL.a & m) == (FL.b & m));
    default: return FL.r & 1;
    }
}
static inline uint32_t get_zf(void) { return (FL.op >> 2) == K_FLAGS ? (FL.r >> 6) & 1 : (FL.r & fl_mask()) == 0; }
static inline uint32_t get_sf(void) { return (FL.op >> 2) == K_FLAGS ? (FL.r >> 7) & 1 : (FL.r & fl_sign()) != 0; }
static inline uint32_t get_of(void) {
    uint32_t s = fl_sign();
    switch (FL.op >> 2) {
    case K_ADD: case K_ADC: return (((FL.a ^ FL.r) & (FL.b ^ FL.r)) & s) != 0;
    case K_SUB: case K_SBB: return (((FL.a ^ FL.b) & (FL.a ^ FL.r)) & s) != 0;
    case K_LOGIC: return 0;
    case K_INC: return (FL.r & fl_mask()) == s;
    case K_DEC: return (FL.r & fl_mask()) == s - 1;
    case K_SHF: return FL.b & 1;
    default: return (FL.r >> 11) & 1;
    }
}
static inline uint32_t get_pf(void) {
    if ((FL.op >> 2) == K_FLAGS) return (FL.r >> 2) & 1;
    return !__builtin_parity(FL.r & 0xff);
}
uint32_t get_eflags(void);
void set_eflags(uint32_t f);            /* popfd: also DF / IF */
static inline void set_flags_word(uint32_t f) { FL.op = FLAGS32; FL.r = f; }

#define cc_e()  (get_zf())
#define cc_ne() (!get_zf())
#define cc_b()  (get_cf())
#define cc_ae() (!get_cf())
#define cc_be() (get_cf() || get_zf())
#define cc_a()  (!get_cf() && !get_zf())
#define cc_s()  (get_sf())
#define cc_ns() (!get_sf())
#define cc_o()  (get_of())
#define cc_no() (!get_of())
#define cc_p()  (get_pf())
#define cc_np() (!get_pf())
#define cc_l()  (get_sf() != get_of())
#define cc_ge() (get_sf() == get_of())
#define cc_le() (get_zf() || get_sf() != get_of())
#define cc_g()  (!get_zf() && get_sf() == get_of())

/* ------------------------------------------------- shifts and rotations */
#define DEF_SHIFTS(N, UT, ST, SZI)                                                           \
static inline UT shl_##N(UT a, uint32_t c) { c &= 31; if (!c) return a;                     \
    UT r = (UT)((uint64_t)a << c); SETFC(FLOP(K_SHF, SZI), a, ((r >> (N - 1)) & 1) ^ (uint32_t)((((uint64_t)a << c) >> N) & 1), r, (uint32_t)((((uint64_t)a << c) >> N) & 1)); return r; } \
static inline UT shr_##N(UT a, uint32_t c) { c &= 31; if (!c) return a;                     \
    UT r = (UT)((uint64_t)a >> c); SETFC(FLOP(K_SHF, SZI), a, (a >> (N - 1)) & 1, r, (uint32_t)(((uint64_t)a >> (c - 1)) & 1)); return r; } \
static inline UT sar_##N(UT a, uint32_t c) { c &= 31; if (!c) return a;                     \
    UT r = (UT)((int64_t)(ST)a >> c); SETFC(FLOP(K_SHF, SZI), a, 0, r, (uint32_t)(((int64_t)(ST)a >> (c - 1)) & 1)); return r; } \
static inline UT rol_##N(UT a, uint32_t c) { c &= 31; if (!c) return a; c %= N;             \
    UT r = c ? (UT)((a << c) | (a >> (N - c))) : a;                                          \
    uint32_t cf = r & 1; set_flags_word((get_eflags() & ~0x801u) | cf | ((cf ^ ((r >> (N - 1)) & 1)) << 11)); return r; } \
static inline UT ror_##N(UT a, uint32_t c) { c &= 31; if (!c) return a; c %= N;             \
    UT r = c ? (UT)((a >> c) | (a << (N - c))) : a;                                          \
    uint32_t cf = (r >> (N - 1)) & 1; set_flags_word((get_eflags() & ~0x801u) | cf | ((((r >> (N - 1)) ^ (r >> (N - 2))) & 1) << 11)); return r; } \
static inline UT rcl_##N(UT a, uint32_t c) { c &= 31; c %= (N + 1); if (!c) return a;      \
    uint32_t cf = get_cf(); UT r = a;                                                         \
    for (uint32_t k = 0; k < c; k++) { uint32_t nc = (r >> (N - 1)) & 1; r = (UT)((r << 1) | cf); cf = nc; } \
    set_flags_word((get_eflags() & ~0x801u) | cf | ((cf ^ ((r >> (N - 1)) & 1)) << 11)); return r; } \
static inline UT rcr_##N(UT a, uint32_t c) { c &= 31; c %= (N + 1); if (!c) return a;      \
    uint32_t cf = get_cf(); UT r = a;                                                         \
    uint32_t of = ((r >> (N - 1)) & 1) ^ cf;                                                  \
    for (uint32_t k = 0; k < c; k++) { uint32_t nc = r & 1; r = (UT)((r >> 1) | ((UT)cf << (N - 1))); cf = nc; } \
    set_flags_word((get_eflags() & ~0x801u) | cf | (of << 11)); return r; }
DEF_SHIFTS(8, uint8_t, int8_t, 0)
DEF_SHIFTS(16, uint16_t, int16_t, 1)
DEF_SHIFTS(32, uint32_t, int32_t, 2)

static inline uint32_t shld_32(uint32_t a, uint32_t b, uint32_t c) {
    c &= 31; if (!c) return a;
    uint32_t r = (a << c) | (b >> (32 - c));
    SETFC(SHF32, a, ((r ^ a) >> 31) & 1, r, (a >> (32 - c)) & 1); return r;
}
static inline uint32_t shrd_32(uint32_t a, uint32_t b, uint32_t c) {
    c &= 31; if (!c) return a;
    uint32_t r = (a >> c) | (b << (32 - c));
    SETFC(SHF32, a, ((r ^ a) >> 31) & 1, r, (a >> (c - 1)) & 1); return r;
}

/* ------------------------------------------------ multiply and divide */
void rt_divide_error(void);
static inline uint32_t imul2_32(uint32_t a, uint32_t b) {
    int64_t r = (int64_t)(int32_t)a * (int32_t)b; uint32_t o = r != (int32_t)r;
    set_flags_word((get_eflags() & ~0x801u) | o | (o << 11)); return (uint32_t)r;
}
static inline uint16_t imul2_16(uint16_t a, uint16_t b) {
    int32_t r = (int32_t)(int16_t)a * (int16_t)b; uint32_t o = r != (int16_t)r;
    set_flags_word((get_eflags() & ~0x801u) | o | (o << 11)); return (uint16_t)r;
}
static inline void IMUL1_32(uint32_t v) { int64_t r = (int64_t)(int32_t)EAX * (int32_t)v; EAX = (uint32_t)r; EDX = (uint32_t)(r >> 32);
    uint32_t o = r != (int32_t)r; set_flags_word((get_eflags() & ~0x801u) | o | (o << 11)); }
static inline void IMUL1_16(uint16_t v) { int32_t r = (int32_t)(int16_t)AX * (int16_t)v; AX = (uint16_t)r; DX = (uint16_t)(r >> 16);
    uint32_t o = r != (int16_t)r; set_flags_word((get_eflags() & ~0x801u) | o | (o << 11)); }
static inline void IMUL1_8(uint8_t v) { int16_t r = (int16_t)(int8_t)AL * (int8_t)v; AX = (uint16_t)r;
    uint32_t o = r != (int8_t)r; set_flags_word((get_eflags() & ~0x801u) | o | (o << 11)); }
static inline void MUL1_32(uint32_t v) { uint64_t r = (uint64_t)EAX * v; EAX = (uint32_t)r; EDX = (uint32_t)(r >> 32);
    uint32_t o = EDX != 0; set_flags_word((get_eflags() & ~0x801u) | o | (o << 11)); }
static inline void MUL1_16(uint16_t v) { uint32_t r = (uint32_t)AX * v; AX = (uint16_t)r; DX = (uint16_t)(r >> 16);
    uint32_t o = DX != 0; set_flags_word((get_eflags() & ~0x801u) | o | (o << 11)); }
static inline void MUL1_8(uint8_t v) { AX = (uint16_t)(AL * v); uint32_t o = AH != 0; set_flags_word((get_eflags() & ~0x801u) | o | (o << 11)); }
static inline void DIV1_32(uint32_t v) { if (!v) { rt_divide_error(); return; } uint64_t n = ((uint64_t)EDX << 32) | EAX;
    uint64_t q = n / v; if (q >> 32) { rt_divide_error(); return; } EDX = (uint32_t)(n % v); EAX = (uint32_t)q; }
static inline void DIV1_16(uint16_t v) { if (!v) { rt_divide_error(); return; } uint32_t n = ((uint32_t)DX << 16) | AX;
    uint32_t q = n / v; if (q >> 16) { rt_divide_error(); return; } DX = (uint16_t)(n % v); AX = (uint16_t)q; }
static inline void DIV1_8(uint8_t v) { if (!v) { rt_divide_error(); return; } uint16_t n = AX;
    uint16_t q = n / v; if (q >> 8) { rt_divide_error(); return; } AH = (uint8_t)(n % v); AL = (uint8_t)q; }
static inline void IDIV1_32(uint32_t v) { if (!v) { rt_divide_error(); return; } int64_t n = (int64_t)(((uint64_t)EDX << 32) | EAX);
    int64_t q = n / (int32_t)v; if (q != (int32_t)q) { rt_divide_error(); return; } EDX = (uint32_t)(n % (int32_t)v); EAX = (uint32_t)q; }
static inline void IDIV1_16(uint16_t v) { if (!v) { rt_divide_error(); return; } int32_t n = (int32_t)(((uint32_t)DX << 16) | AX);
    int32_t q = n / (int16_t)v; if (q != (int16_t)q) { rt_divide_error(); return; } DX = (uint16_t)(n % (int16_t)v); AX = (uint16_t)q; }
static inline void IDIV1_8(uint8_t v) { if (!v) { rt_divide_error(); return; } int16_t n = (int16_t)AX;
    int16_t q = n / (int8_t)v; if (q != (int8_t)q) { rt_divide_error(); return; } AH = (uint8_t)(n % (int8_t)v); AL = (uint8_t)q; }

/* ------------------------------------------------------ string operations
 * ES:EDI is the destination, DS:ESI the source, as on real hardware. */
#define STEP(n) (DF ? -(n) : (n))
#define DEF_STR(W, N, UT)                                                                   \
static inline void ONCE_MOVS##W(void) { WR##N(SB[ES] + EDI, RD##N(SB[DS] + ESI)); ESI += STEP(N/8); EDI += STEP(N/8); } \
static inline void REP_MOVS##W(void) {                                                       \
    if (!DF && SB[ES] == 0 && SB[DS] == 0 && ECX && ((EDI + ECX * (N/8)) <= ESI || (ESI + ECX * (N/8)) <= EDI || EDI <= ESI)) { \
        for (; ECX; ECX--) { WR##N(EDI, RD##N(ESI)); ESI += N/8; EDI += N/8; } return; }   \
    for (; ECX; ECX--) ONCE_MOVS##W(); }                                                       \
static inline void ONCE_STOS##W(void) { WR##N(SB[ES] + EDI, (UT)EAX); EDI += STEP(N/8); }    \
static inline void REP_STOS##W(void) { for (; ECX; ECX--) ONCE_STOS##W(); }                  \
static inline void ONCE_LODS##W(void) { UT v = RD##N(SB[DS] + ESI); ESI += STEP(N/8); if (N == 32) EAX = v; else if (N == 16) AX = (uint16_t)v; else AL = (uint8_t)v; } \
static inline void REP_LODS##W(void) { for (; ECX; ECX--) ONCE_LODS##W(); }                  \
static inline void ONCE_CMPS##W(void) { UT a = RD##N(SB[DS] + ESI), b = RD##N(SB[ES] + EDI); \
    SETF(FLOP(K_SUB, N == 8 ? 0 : N == 16 ? 1 : 2), a, b, (UT)(a - b)); ESI += STEP(N/8); EDI += STEP(N/8); } \
static inline void REPE_CMPS##W(void) { while (ECX) { ECX--; ONCE_CMPS##W(); if (!get_zf()) break; } } \
static inline void REPNE_CMPS##W(void) { while (ECX) { ECX--; ONCE_CMPS##W(); if (get_zf()) break; } } \
static inline void ONCE_SCAS##W(void) { UT a = (UT)EAX, b = RD##N(SB[ES] + EDI);              \
    SETF(FLOP(K_SUB, N == 8 ? 0 : N == 16 ? 1 : 2), a, b, (UT)(a - b)); EDI += STEP(N/8); }  \
static inline void REPE_SCAS##W(void) { while (ECX) { ECX--; ONCE_SCAS##W(); if (!get_zf()) break; } } \
static inline void REPNE_SCAS##W(void) { while (ECX) { ECX--; ONCE_SCAS##W(); if (get_zf()) break; } }
DEF_STR(B, 8, uint8_t)
DEF_STR(W, 16, uint16_t)
DEF_STR(D, 32, uint32_t)
void ONCE_OUTSB(void); void ONCE_INSB(void); void ONCE_INSD(void); void ONCE_OUTSD(void);
void REP_OUTSB(void); void REP_INSB(void); void REP_INSW(void); void REP_OUTSW(void);

/* --------------------------------------------------------------------- FPU */
extern PFD_DATA double FPU_ST[8]; extern PFD_DATA int FPU_TOP; extern PFD_DATA uint16_t FPU_CW, FPU_SW;
#define ST(i) FPU_ST[(FPU_TOP + (i)) & 7]
static inline void fpu_init(void) { FPU_TOP = 0; FPU_CW = 0x37f; FPU_SW = 0; }
static inline void fpu_push(double v) { FPU_TOP = (FPU_TOP - 1) & 7; FPU_ST[FPU_TOP] = v; }
static inline void fpu_pop(void) { FPU_TOP = (FPU_TOP + 1) & 7; }
double fpu_round(double v);
static inline float rdf32(uint32_t a) { float f; uint32_t v = RD32(a); memcpy(&f, &v, 4); return f; }
static inline double rdf64(uint32_t a) { double f; uint64_t v = RD64(a); memcpy(&f, &v, 8); return f; }
static inline void wrf32(uint32_t a, double d) { float f = (float)d; uint32_t v; memcpy(&v, &f, 4); WR32(a, v); }
static inline void wrf64(uint32_t a, double d) { uint64_t v; memcpy(&v, &d, 8); WR64(a, v); }
double rdf80(uint32_t a); void wrf80(uint32_t a, double d);
void fpu_compare(double a, double b);
void fpu_comi(double a, double b);

/* ---------------------------------------------------- control transfer */
typedef void (*guest_fn)(void);
typedef struct { uint32_t addr; guest_fn fn; } dispatch_entry_t;
void CALL_INDIRECT(uint32_t target);   /* return address already pushed */
void JUMP_INDIRECT(uint32_t target);   /* tail jump */
void rt_unimpl(uint32_t addr, const char *what);
void rt_bad_switch(uint32_t addr, uint32_t idx);

/* optional call tracing (build with -DPFD_FNTRACE) */
#ifdef PFD_FNTRACE
extern uint32_t fn_ring[256]; extern unsigned fn_ring_pos;
extern int fn_log; void fn_log_print(uint32_t a);
extern uint32_t diff_addr, diff_sp; void diff_enter(uint32_t a); void diff_check(void);
#define FN_ENTER(a) do { fn_ring[fn_ring_pos++ & 255] = (a); if (fn_log) fn_log_print(a); if ((a) == diff_addr) diff_enter(a); } while (0)
extern uint32_t shadow[4096]; extern int shadow_top; void shadow_mismatch(uint32_t got);
#define CALL(f, r) do { PUSH32(r); shadow[shadow_top++ & 4095] = (r); f(); shadow_top--; if (diff_sp) diff_check(); } while (0)
#define RET(n) do { if (shadow_top > 0 && RD32(ESP) != shadow[(shadow_top - 1) & 4095]) shadow_mismatch(RD32(ESP)); ESP += 4 + (n); return; } while (0)
#else
#define RET(n) do { ESP += 4 + (n); return; } while (0)
#define FN_ENTER(a) ((void)0)
#define CALL(f, r) do { PUSH32(r); f(); } while (0)
#endif

/* Interrupt/timer servicing at loop back-edges. */
extern PFD_DATA volatile int rt_pending;
void rt_service(void);
#define POLL() do { if (rt_pending) rt_service(); } while (0)
void rt_idle_wait(void);              /* sleep until the next timer interrupt is due */
#define IDLE_WAIT() rt_idle_wait()

/* -------------------------------------------------- DOS / hardware layer */
void rt_int(int n);
uint8_t rt_in8(uint16_t port);
uint16_t rt_in16(uint16_t port);
uint32_t rt_in32(uint16_t port);
void rt_out8(uint16_t port, uint8_t v);
void rt_out16(uint16_t port, uint16_t v);
void rt_out32(uint16_t port, uint32_t v);
uint32_t rt_lsl(uint16_t sel);
uint32_t rt_lar(uint16_t sel);

#ifdef __cplusplus
}
#endif
