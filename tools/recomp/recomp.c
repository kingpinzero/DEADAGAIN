/* recomp.c - the static recompiler in C: a line-by-line port of tools/le.py,
 * tools/analyze.py and tools/recomp.py, so that it can run inside the setup
 * program on the user's machine with no Python. The output must stay
 * byte-identical to the Python version (tools/recomp/check.sh compares them).
 *
 *   recomp <PRAY.EXE> <outdir> <symbols dir>
 *
 * or, from C, pfd_recomp(exe, outdir, symdir, log) (recomp.h).
 * Needs capstone 5.0 (the same version as the Python bindings). */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <stdarg.h>
#include <setjmp.h>
#include <ctype.h>
#include <capstone/capstone.h>
#include "recomp.h"

#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define MKDIR(p) mkdir(p, 0755)
#endif

/* ------------------------------------------------------------ utilities */
static void (*logf_)(const char *);
static char errbuf[512];
static jmp_buf fail_jb;
static void fail(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt); vsnprintf(errbuf, sizeof errbuf, fmt, ap); va_end(ap);
    longjmp(fail_jb, 1);
}
static void *xmalloc(size_t n) { void *p = calloc(1, n ? n : 1); if (!p) fail("out of memory"); return p; }
static void *xrealloc(void *p, size_t n) { p = realloc(p, n ? n : 1); if (!p) fail("out of memory"); return p; }

typedef struct { uint32_t *v; int n, cap; } U32V;
static void u32_push(U32V *a, uint32_t x) { if (a->n == a->cap) { a->cap = a->cap ? a->cap * 2 : 16; a->v = xrealloc(a->v, a->cap * sizeof *a->v); } a->v[a->n++] = x; }
static int cmp_u32(const void *a, const void *b) { uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }

/* string arena: every generated string lives here until the function is written */
static char *arena; static size_t arena_n, arena_cap;
static char *S(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap); va_end(ap);
    if (arena_n + (size_t)n + 1 > arena_cap) fail("string arena full");
    char *p = arena + arena_n;
    va_start(ap, fmt); vsnprintf(p, (size_t)n + 1, fmt, ap); va_end(ap);
    arena_n += (size_t)n + 1;
    return p;
}

/* ------------------------------------------------------------ LE loader (le.py) */
static uint8_t *exe_data; static size_t exe_size;
static uint32_t img_lo, img_hi; static uint8_t *img;
static uint32_t code_lo, code_hi, le_entry, le_stack;
static uint8_t *fx_has, *fx_type; static uint32_t *fx_tgt; static uint16_t *fx_obj;
typedef struct { uint32_t size, base, flags, pmi, pc; } LEObj;
static LEObj obj[8]; static int nobj;
typedef struct { uint32_t s; uint8_t t; uint32_t tgt; uint16_t tobj; } Fixup;
static Fixup *fixups; static int nfix, capfix;

static uint32_t g32(size_t o) { if (o + 4 > exe_size) fail("PRAY.EXE: truncated"); return exe_data[o] | exe_data[o + 1] << 8 | exe_data[o + 2] << 16 | (uint32_t)exe_data[o + 3] << 24; }
static uint16_t g16(size_t o) { if (o + 2 > exe_size) fail("PRAY.EXE: truncated"); return (uint16_t)(exe_data[o] | exe_data[o + 1] << 8); }
#define IN_IMG(a) ((a) >= img_lo && (a) < img_hi)

static void le_load(void)
{
    if (exe_size < 0x40) fail("PRAY.EXE: not an executable");
    size_t o = g32(0x3c);
    if (o + 0x84 > exe_size || exe_data[o] != 'L' || exe_data[o + 1] != 'E') fail("PRAY.EXE: not a DOS/4GW (LE) executable");
    uint32_t page_size = g32(o + 0x28), last_page = g32(o + 0x2c), npages = g32(o + 0x14);
    uint32_t eip_obj = g32(o + 0x18), eip = g32(o + 0x1c), esp_obj = g32(o + 0x20), esp = g32(o + 0x24);
    nobj = (int)g32(o + 0x44); if (nobj < 1 || nobj > 8) fail("PRAY.EXE: unexpected objects");
    size_t ot = o + g32(o + 0x40), opt = o + g32(o + 0x48), fpt = o + g32(o + 0x68), frt = o + g32(o + 0x6c);
    uint32_t dpo = g32(o + 0x80);
    for (int i = 0; i < nobj; i++) {
        obj[i].size = g32(ot + i * 24); obj[i].base = g32(ot + i * 24 + 4); obj[i].flags = g32(ot + i * 24 + 8);
        obj[i].pmi = g32(ot + i * 24 + 12); obj[i].pc = g32(ot + i * 24 + 16);
    }
    img_lo = 0xffffffff; img_hi = 0;
    for (int i = 0; i < nobj; i++) {
        uint32_t sz = obj[i].size > obj[i].pc * page_size ? obj[i].size : obj[i].pc * page_size;
        if (obj[i].base < img_lo) img_lo = obj[i].base;
        if (obj[i].base + sz > img_hi) img_hi = obj[i].base + sz;
    }
    if (img_hi - img_lo > 0x1000000) fail("PRAY.EXE: image too large");
    img = xmalloc(img_hi - img_lo + 16);
    for (int i = 0; i < nobj; i++) {
        for (uint32_t k = 0; k < obj[i].pc; k++) {
            uint32_t p = obj[i].pmi + k;
            size_t pe = opt + (p - 1) * 4;
            if (pe + 4 > exe_size) fail("PRAY.EXE: truncated");
            uint32_t pn = (uint32_t)exe_data[pe] << 16 | exe_data[pe + 1] << 8 | exe_data[pe + 2]; uint8_t fl = exe_data[pe + 3];
            uint32_t size = p == npages ? last_page : page_size;
            if (fl == 0) {
                size_t off = dpo + (size_t)(pn - 1) * page_size;
                uint32_t dst = obj[i].base - img_lo + k * page_size;
                for (uint32_t b = 0; b < size && off + b < exe_size; b++) img[dst + b] = exe_data[off + b];
            }
            size_t pos = frt + g32(fpt + (p - 1) * 4), end = frt + g32(fpt + p * 4);
            while (pos < end) {
                uint8_t src = exe_data[pos], flg = exe_data[pos + 1]; pos += 2;
                int cnt = 0; int16_t so1 = 0;
                if (src & 0x20) { cnt = exe_data[pos]; pos += 1; }
                else { so1 = (int16_t)g16(pos); pos += 2; }
                if ((flg & 3) != 0) fail("PRAY.EXE: external fixups");
                uint16_t tobj;
                if (flg & 0x40) { tobj = g16(pos); pos += 2; } else { tobj = exe_data[pos]; pos += 1; }
                uint8_t stype = src & 0xf; uint32_t toff;
                if (stype == 2) toff = 0;
                else if (flg & 0x10) { toff = g32(pos); pos += 4; }
                else { toff = g16(pos); pos += 2; }
                if (tobj < 1 || tobj > nobj) fail("PRAY.EXE: bad fixup");
                uint32_t tgt = obj[tobj - 1].base + toff;
                int n = (src & 0x20) ? cnt : 1;
                for (int j = 0; j < n; j++) {
                    int16_t so = so1;
                    if (src & 0x20) { so = (int16_t)g16(pos); pos += 2; }
                    if (nfix == capfix) { capfix = capfix ? capfix * 2 : 4096; fixups = xrealloc(fixups, capfix * sizeof *fixups); }
                    fixups[nfix++] = (Fixup){ obj[i].base + k * page_size + (uint32_t)(int32_t)so, stype, tgt, tobj };
                }
            }
        }
    }
    le_entry = obj[eip_obj - 1].base + eip; le_stack = obj[esp_obj - 1].base + esp;
    size_t isz = img_hi - img_lo;
    fx_has = xmalloc(isz); fx_type = xmalloc(isz); fx_tgt = xmalloc(isz * 4); fx_obj = xmalloc(isz * 2);
    for (int i = 0; i < nfix; i++) {
        Fixup *f = &fixups[i];
        if (!IN_IMG(f->s) || f->s + 4 > img_hi) continue;
        uint32_t s = f->s - img_lo;
        if (f->t == 7) { img[s] = f->tgt; img[s + 1] = f->tgt >> 8; img[s + 2] = f->tgt >> 16; img[s + 3] = f->tgt >> 24; }
        else if (f->t == 8) { uint32_t v = f->tgt - (f->s + 4); img[s] = v; img[s + 1] = v >> 8; img[s + 2] = v >> 16; img[s + 3] = v >> 24; }
        else if (f->t == 5) { img[s] = f->tgt; img[s + 1] = f->tgt >> 8; }
        fx_has[s] = 1; fx_type[s] = f->t; fx_tgt[s] = f->tgt; fx_obj[s] = f->tobj;   /* dict: the last one wins */
    }
    code_lo = obj[0].base; code_hi = obj[0].base + obj[0].size;
}
static int has_fix(uint32_t a) { return IN_IMG(a) && fx_has[a - img_lo]; }
static uint32_t fix_tgt(uint32_t a) { return fx_tgt[a - img_lo]; }
#define IN_CODE(a) ((a) >= code_lo && (a) < code_hi)

/* ------------------------------------------------------------ symbols */
typedef struct { uint32_t addr; char *name, *cmt; int hle; } Sym;
static Sym *fsym, *dsym; static int nfsym, ndsym;
static uint32_t cj_base[16], cj_stride[16], cj_count[16]; static int ncj;
static U32V idle_set; static uint32_t hook_addr[32]; static char *hook_name[32]; static int nhook;

static char *xstrdup(const char *s) { char *p = xmalloc(strlen(s) + 1); strcpy(p, s); return p; }
static void load_symbols(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return;
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        char *h = strchr(line, '#'); if (h) *h = 0;
        /* strip */
        char *p = line; while (*p && isspace((unsigned char)*p)) p++;
        char *e = p + strlen(p); while (e > p && isspace((unsigned char)e[-1])) *--e = 0;
        if (!*p) continue;
        /* split(None, 3) */
        char *parts[4]; int np = 0; char *q = p;
        while (*q && np < 4) {
            while (*q && isspace((unsigned char)*q)) q++;
            if (!*q) break;
            if (np == 3) { parts[np++] = q; break; }
            parts[np++] = q;
            while (*q && !isspace((unsigned char)*q)) q++;
            if (*q) *q++ = 0;
        }
        if (np < 3) continue;
        const char *kind = parts[0]; uint32_t addr = (uint32_t)strtoul(parts[1], NULL, 16);
        const char *cmt = np > 3 ? parts[3] : "";
        if (!strcmp(kind, "func") || !strcmp(kind, "hle")) {
            fsym = xrealloc(fsym, (nfsym + 1) * sizeof *fsym);
            fsym[nfsym++] = (Sym){ addr, xstrdup(parts[2]), xstrdup(cmt), !strcmp(kind, "hle") };
        } else if (!strcmp(kind, "cjump")) {
            if (ncj < 16) { cj_base[ncj] = addr; cj_stride[ncj] = (uint32_t)atoi(parts[2]); cj_count[ncj] = (uint32_t)atoi(np > 3 ? parts[3] : "0"); ncj++; }
        } else if (!strcmp(kind, "idle")) u32_push(&idle_set, addr);
        else if (!strcmp(kind, "hook")) { if (nhook < 32) { hook_addr[nhook] = addr; hook_name[nhook] = xstrdup(parts[2]); nhook++; } }
        else {
            dsym = xrealloc(dsym, (ndsym + 1) * sizeof *dsym);
            dsym[ndsym++] = (Sym){ addr, xstrdup(parts[2]), xstrdup(cmt), 0 };
        }
    }
    fclose(f);
}
/* last definition wins, as in a dict */
static Sym *fsym_at(uint32_t a) { for (int i = nfsym - 1; i >= 0; i--) if (fsym[i].addr == a) return &fsym[i]; return NULL; }
static Sym *dsym_at(uint32_t a) { for (int i = ndsym - 1; i >= 0; i--) if (dsym[i].addr == a) return &dsym[i]; return NULL; }
static const char *hook_at(uint32_t a) { for (int i = nhook - 1; i >= 0; i--) if (hook_addr[i] == a) return hook_name[i]; return NULL; }
static int cj_at(uint32_t a) { for (int i = ncj - 1; i >= 0; i--) if (cj_base[i] == a) return i; return -1; }
static int is_idle(uint32_t a) { for (int i = 0; i < idle_set.n; i++) if (idle_set.v[i] == a) return 1; return 0; }

/* ------------------------------------------------------------ analysis (analyze.py) */
typedef struct {
    uint32_t addr; uint8_t size; char mn[40];
    cs_insn *ci; cs_x86 *x; int nops;
    uint8_t disp_off, imm_off;
} Insn;
static csh cs;
static Insn **cache; static Insn bad_insn;          /* &bad_insn: decoding failed */
static uint8_t *table_base_set;                      /* per address */
static U32V table_bases_list;
typedef struct { uint32_t *t; int n; } JT;
static JT **jtables;
typedef struct { x86_reg reg; uint32_t base, stride, count; } CJ;
static CJ **cjump_sites;

static int fixoff(const Insn *i, int off) { return has_fix(i->addr + (uint32_t)off); }
static uint32_t fixtgt(const Insn *i, int off) { return fix_tgt(i->addr + (uint32_t)off); }
static int ins_has_any_fix(const Insn *i, int off) { return off >= 0 && off < i->size && fixoff(i, off); }

static const char *COND_JUMPS[] = { "je","jne","jb","jae","jbe","ja","jl","jge","jle","jg","js","jns",
    "jo","jno","jp","jnp","jecxz","jcxz","loop","loope","loopne", NULL };
static int in_list(const char *s, const char *const *l) { for (; *l; l++) if (!strcmp(s, *l)) return 1; return 0; }
static int is_cond(const char *mn) { return in_list(mn, COND_JUMPS); }

static Insn *decode(uint32_t a)
{
    if (!IN_IMG(a)) return NULL;
    Insn *c = cache[a - img_lo];
    if (c) return c == &bad_insn ? NULL : c;
    size_t avail = img_hi - a; if (avail > 16) avail = 16;
    cs_insn *ci = NULL;
    size_t n = cs_disasm(cs, img + (a - img_lo), avail, a, 1, &ci);
    if (n == 0) { cache[a - img_lo] = &bad_insn; return NULL; }
    Insn *i = xmalloc(sizeof *i);
    i->addr = a; i->size = (uint8_t)ci->size; i->ci = ci; i->x = &ci->detail->x86; i->nops = i->x->op_count;
    const char *mn = ci->mnemonic;
    if (!strncmp(mn, "notrack ", 8)) mn += 8;
    snprintf(i->mn, sizeof i->mn, "%s", mn);
    i->disp_off = i->x->encoding.disp_offset; i->imm_off = i->x->encoding.imm_offset;
    cache[a - img_lo] = i;
    return i;
}
static Insn *cached(uint32_t a) { if (!IN_IMG(a)) return NULL; Insn *c = cache[a - img_lo]; return c == &bad_insn ? NULL : c; }
static const char *regname(x86_reg r) { const char *n = cs_reg_name(cs, r); return n ? n : ""; }

static int64_t table_bound(const Insn *ins)
{
    x86_reg idx = ins->x->operands[0].mem.index;
    uint32_t a = ins->addr;
    for (int back = 1; back < 40; back++) {
        Insn *j = cached(a - (uint32_t)back);
        if (!j) continue;
        if (!strcmp(j->mn, "cmp") && j->nops >= 2 && j->x->operands[0].type == X86_OP_REG && j->x->operands[1].type == X86_OP_IMM) {
            const char *n1 = regname(j->x->operands[0].reg), *n2 = regname(idx);
            size_t l1 = strlen(n1), l2 = strlen(n2);
            const char *s1 = l1 >= 2 ? n1 + l1 - 2 : n1, *s2 = l2 >= 2 ? n2 + l2 - 2 : n2;
            if (j->x->operands[0].reg == idx || !strcmp(s1, s2))
                return (int64_t)((uint32_t)j->x->operands[1].imm) + 1;   /* Python int: no overflow */
        }
    }
    return -1;
}
static JT *jump_table(const Insn *ins)
{
    cs_x86_op *op = &ins->x->operands[0];
    if (op->type != X86_OP_MEM || op->mem.base != 0 || op->mem.scale != 4) return NULL;
    uint32_t t = (uint32_t)op->mem.disp;
    if (!ins_has_any_fix(ins, ins->disp_off)) return NULL;
    JT *out = xmalloc(sizeof *out);
    int64_t limit = table_bound(ins); int cap = 0;
    while (has_fix(t) && IN_CODE(fix_tgt(t))) {
        if (out->n == cap) { cap = cap ? cap * 2 : 16; out->t = xrealloc(out->t, cap * 4); }
        out->t[out->n++] = fix_tgt(t); t += 4;
        if (limit >= 0 && out->n >= limit) break;
    }
    uint32_t tb = (uint32_t)op->mem.disp;
    if (IN_IMG(tb) && !table_base_set[tb - img_lo]) { table_base_set[tb - img_lo] = 1; u32_push(&table_bases_list, tb); }
    if (!out->n) { free(out->t); free(out); return NULL; }
    return out;
}
static CJ *computed_jump(const Insn *ins)
{
    cs_x86_op *op = &ins->x->operands[0];
    if (op->type != X86_OP_REG || !ncj) return NULL;
    uint32_t a = ins->addr;
    for (int back = 1; back < 16; back++) {
        Insn *j = cached(a - (uint32_t)back);
        if (!j || j->addr + j->size != a) continue;
        if (!strcmp(j->mn, "add") && j->x->operands[0].type == X86_OP_REG && j->x->operands[0].reg == op->reg && ins_has_any_fix(j, j->imm_off)) {
            uint32_t base = fixtgt(j, j->imm_off);
            int k = cj_at(base);
            if (k >= 0) { CJ *c = xmalloc(sizeof *c); c->reg = op->reg; c->base = base; c->stride = cj_stride[k]; c->count = cj_count[k]; return c; }
        }
        a = j->addr;
    }
    return NULL;
}

/* successors: s (intra-function), calls, term */
typedef struct { uint32_t s[1100]; int ns; uint32_t call; int ncall; int term; } Succ;
static void succs(const Insn *i, Succ *r)
{
    const char *mn = i->mn; uint32_t nxt = i->addr + i->size;
    r->ns = 0; r->ncall = 0; r->term = 0;
    if (!strcmp(mn, "ret") || !strcmp(mn, "retf") || !strcmp(mn, "iretd") || !strcmp(mn, "iret") || !strcmp(mn, "hlt")) { r->term = 1; return; }
    if (!strcmp(mn, "call")) {
        r->s[r->ns++] = nxt;
        if (i->x->operands[0].type == X86_OP_IMM) { r->call = (uint32_t)i->x->operands[0].imm; r->ncall = 1; }
        return;
    }
    if (!strcmp(mn, "jmp")) {
        cs_x86_op *op = &i->x->operands[0];
        r->term = 1;
        if (op->type == X86_OP_IMM) { r->s[r->ns++] = (uint32_t)op->imm; return; }
        JT *jt = jump_table(i);
        if (jt) {
            JT *old = jtables[i->addr - img_lo];
            if (old) { free(old->t); free(old); }
            jtables[i->addr - img_lo] = jt;
            for (int k = 0; k < jt->n; k++) {           /* dict.fromkeys: unique, in order */
                int dup = 0; for (int m = 0; m < r->ns; m++) if (r->s[m] == jt->t[k]) { dup = 1; break; }
                if (!dup && r->ns < 1100) r->s[r->ns++] = jt->t[k];
            }
            return;
        }
        CJ *cj = computed_jump(i);
        if (cj) {
            CJ *old = cjump_sites[i->addr - img_lo]; free(old);
            cjump_sites[i->addr - img_lo] = cj;
            for (uint32_t k = 0; k <= cj->count && r->ns < 1100; k++) r->s[r->ns++] = cj->base + k * cj->stride;
            return;
        }
        return;
    }
    if (is_cond(mn)) { r->s[r->ns++] = (uint32_t)i->x->operands[0].imm; r->s[r->ns++] = nxt; return; }
    if (!strcmp(mn, "ljmp") || !strcmp(mn, "lcall")) {
        if (!strcmp(mn, "lcall")) r->s[r->ns++] = nxt;
        r->term = !strcmp(mn, "ljmp");
        return;
    }
    r->s[r->ns++] = nxt;
}

/* functions */
typedef struct { uint32_t entry; uint32_t *body; int n; } Func;
static Func *funcs; static int nfuncs, capfuncs;
static int32_t *func_idx;            /* per address: index in funcs, -1 */
static uint8_t *skip_set;
static uint32_t *seen_stamp; static uint32_t seen_gen;
static uint8_t *entry_set;           /* stops */

static void explore(uint32_t entry, const uint8_t *stops, U32V *body, U32V *calls)
{
    seen_gen++;
    U32V work = {0};
    body->n = 0; calls->n = 0;
    u32_push(&work, entry);
    Succ sc;
    while (work.n) {
        uint32_t a = work.v[--work.n];
        int have = 1;
        while (have && !(IN_IMG(a) && seen_stamp[a - img_lo] == seen_gen)) {
            if (a != entry && stops && IN_IMG(a) && stops[a - img_lo]) break;
            if (!IN_CODE(a)) break;
            Insn *i = decode(a);
            if (!i || !strcmp(i->mn, ".byte")) break;
            seen_stamp[a - img_lo] = seen_gen; u32_push(body, a);
            succs(i, &sc);
            for (int k = 0; k < sc.ncall; k++) {
                int dup = 0; for (int m = 0; m < calls->n; m++) if (calls->v[m] == sc.call) { dup = 1; break; }
                if (!dup) u32_push(calls, sc.call);
            }
            if (is_cond(i->mn) || (!strcmp(i->mn, "jmp") && sc.ns > 1)) { for (int k = 0; k < sc.ns; k++) u32_push(&work, sc.s[k]); break; }
            if (sc.term) { for (int k = 0; k < sc.ns; k++) u32_push(&work, sc.s[k]); break; }
            if (!sc.ns) { have = 0; break; }
            a = sc.s[0];
        }
    }
    free(work.v);
}
static int func_of(uint32_t a) { return IN_IMG(a) ? func_idx[a - img_lo] : -1; }
static void set_func(uint32_t e, U32V *body)
{
    int k = func_of(e);
    if (k < 0) {
        if (nfuncs == capfuncs) { capfuncs = capfuncs ? capfuncs * 2 : 1024; funcs = xrealloc(funcs, capfuncs * sizeof *funcs); }
        k = nfuncs++; funcs[k].entry = e; funcs[k].body = NULL; func_idx[e - img_lo] = k;
    }
    free(funcs[k].body);
    funcs[k].body = xmalloc(body->n * 4 + 4); memcpy(funcs[k].body, body->v, body->n * 4); funcs[k].n = body->n;
    qsort(funcs[k].body, funcs[k].n, 4, cmp_u32);
}

static U32V g_ptr_entries;
static void discover(void)
{
    size_t isz = img_hi - img_lo;
    uint8_t *called = xmalloc(isz);
    U32V work = {0}, body = {0}, calls = {0};
    if (IN_IMG(le_entry)) called[le_entry - img_lo] = 1;
    u32_push(&work, le_entry);
    while (work.n) {
        uint32_t e = work.v[--work.n];
        if (func_of(e) >= 0 || (IN_IMG(e) && skip_set[e - img_lo])) continue;
        explore(e, NULL, &body, &calls);
        set_func(e, &body);
        for (int k = 0; k < calls.n; k++) {
            uint32_t c = calls.v[k];
            if (func_of(c) < 0 && IN_CODE(c)) u32_push(&work, c);
            if (IN_IMG(c)) called[c - img_lo] = 1;
        }
    }
    /* code pointers from fixups (tobj == 1) that are not jump-table entries */
    uint8_t *jt_t = xmalloc(isz);
    for (uint32_t a = img_lo; a < img_hi; a++) {
        JT *j = jtables[a - img_lo];
        if (j) for (int k = 0; k < j->n; k++) if (IN_IMG(j->t[k])) jt_t[j->t[k] - img_lo] = 1;
    }
    U32V ptrs = {0};
    uint8_t *isptr = xmalloc(isz);
    for (uint32_t s = 0; s < isz; s++) {
        if (!fx_has[s] || fx_obj[s] != 1) continue;
        uint32_t p = fx_tgt[s];
        if (!IN_IMG(p) || isptr[p - img_lo]) continue;
        isptr[p - img_lo] = 1; u32_push(&ptrs, p);
    }
    qsort(ptrs.v, ptrs.n, 4, cmp_u32);
    U32V ptr_entries = {0};
    for (int k = 0; k < ptrs.n; k++) {
        uint32_t p = ptrs.v[k];
        if (jt_t[p - img_lo] || table_base_set[p - img_lo]) continue;
        u32_push(&ptr_entries, p);
    }
    int changed = 1;
    while (changed) {
        changed = 0;
        work.n = 0;
        for (int k = 0; k < ptr_entries.n; k++) {
            uint32_t p = ptr_entries.v[k];
            if (func_of(p) < 0 && !skip_set[p - img_lo]) u32_push(&work, p);
        }
        while (work.n) {
            uint32_t e = work.v[--work.n];
            if (func_of(e) >= 0) continue;
            explore(e, NULL, &body, &calls);
            set_func(e, &body); changed = 1;
            for (int k = 0; k < calls.n; k++) if (func_of(calls.v[k]) < 0 && IN_CODE(calls.v[k])) u32_push(&work, calls.v[k]);
        }
    }
    /* jump-table bases that are not called are not functions */
    for (int k = 0; k < table_bases_list.n; k++) {
        uint32_t b = table_bases_list.v[k];
        int f = func_of(b);
        if (f >= 0 && !called[b - img_lo]) {
            func_idx[b - img_lo] = -1;
            free(funcs[f].body);
            funcs[f] = funcs[--nfuncs];
            if (f < nfuncs) func_idx[funcs[f].entry - img_lo] = f;
        }
    }
    entry_set = xmalloc(isz);
    for (int k = 0; k < nfuncs; k++) entry_set[funcs[k].entry - img_lo] = 1;
    /* re-explore so bodies stop at function boundaries */
    for (int k = 0; k < nfuncs; k++) {
        explore(funcs[k].entry, entry_set, &body, &calls);
        set_func(funcs[k].entry, &body);
    }
    g_ptr_entries = ptr_entries;     /* prog.ptr_entries, for find_flag_returning */
    free(called); free(jt_t); free(isptr); free(ptrs.v); free(work.v); free(body.v); free(calls.v);
}

/* ------------------------------------------------------------ generator (recomp.py) */
static const char *REGMAP[][2] = {
    {"eax","EAX"},{"ebx","EBX"},{"ecx","ECX"},{"edx","EDX"},{"esi","ESI"},{"edi","EDI"},{"ebp","EBP"},{"esp","ESP"},
    {"ax","AX"},{"bx","BX"},{"cx","CX"},{"dx","DX"},{"si","SI"},{"di","DI"},{"bp","BP"},{"sp","SP"},
    {"al","AL"},{"ah","AH"},{"bl","BL"},{"bh","BH"},{"cl","CL"},{"ch","CH"},{"dl","DL"},{"dh","DH"}, {NULL,NULL} };
static const char *SEGS[] = { "es","cs","ss","ds","fs","gs", NULL };
static const char *SZ(int s) { return s == 1 ? "8" : s == 2 ? "16" : s == 4 ? "32" : "64"; }
static const char *UT(int s) { return s == 1 ? "uint8_t" : s == 2 ? "uint16_t" : "uint32_t"; }
static const char *ST(int s) { return s == 1 ? "int8_t" : s == 2 ? "int16_t" : s == 4 ? "int32_t" : "int64_t"; }
static uint32_t MASKV(int s) { return s == 1 ? 0xff : s == 2 ? 0xffff : 0xffffffffu; }
static const char *CC_ALIAS(const char *c)
{
    static const char *m[][2] = { {"z","e"},{"nz","ne"},{"c","b"},{"nc","ae"},{"nae","b"},{"nb","ae"},{"na","be"},{"nbe","a"},
        {"nge","l"},{"nl","ge"},{"ng","le"},{"nle","g"},{"pe","p"},{"po","np"},{NULL,NULL} };
    for (int k = 0; m[k][0]; k++) if (!strcmp(c, m[k][0])) return m[k][1];
    return c;
}
static const char *PRODUCERS[] = { "add","sub","and","or","xor","cmp","test","adc","sbb","inc","dec","neg",
    "shl","sal","shr","sar","rol","ror","rcl","rcr","shld","shrd","imul","mul",
    "bt","bts","btr","btc","bsr","bsf","clc","stc","cmc","sahf","popfd","int",
    "cmpsb","cmpsw","cmpsd","scasb","scasw","scasd","repe cmpsb","repe scasb",
    "repne scasb","repne cmpsb","repe cmpsd","repne scasw","lsl","lar",
    "fcomi","fucomi","fcomip","fucomip","div","idiv", NULL };
static const char *CONSUMERS_BASE[] = { "adc","sbb","rcl","rcr","inc","dec","pushfd","lahf","cmc","clc","stc","bt","bts",
    "btr","btc","bsr","bsf","sahf","loope","loopne", NULL };
static int is_consumer(const char *mn)
{
    if (in_list(mn, CONSUMERS_BASE)) return 1;
    if (is_cond(mn) && strcmp(mn, "loop") && strcmp(mn, "jecxz") && strcmp(mn, "jcxz")) return 1;
    static const char *cs_[] = { "e","ne","b","ae","be","a","l","ge","le","g","s","ns","o","no","p","np", NULL };
    if (!strncmp(mn, "set", 3) && in_list(mn + 3, cs_)) return 1;
    return 0;
}

static uint8_t *flag_ret;            /* FLAG_RETURNING, per address */
static int flag_ret_all;             /* while analysing: every function */

typedef struct {
    uint32_t entry; uint32_t *order; int n; Insn **ins;
    uint8_t *live_in, *live_out, *exits;
    int writes_ds; int tmp;
    const Insn *cur;
    char **out; int nout, capout;
    int *succ_off, *succ_n; uint32_t *succ_v;    /* per index */
} Gen;
static uint32_t *body_stamp, *idx_of; static uint32_t body_gen;
static uint32_t *label_stamp; static uint32_t label_gen;
static jmp_buf unsup_jb; static char unsup_msg[128];
static void unsupported(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt); vsnprintf(unsup_msg, sizeof unsup_msg, fmt, ap); va_end(ap);
    longjmp(unsup_jb, 1);
}
static Gen G;
static int in_body(uint32_t a) { return IN_IMG(a) && body_stamp[a - img_lo] == body_gen; }
static int bidx(uint32_t a) { return (int)idx_of[a - img_lo]; }
static int is_label(uint32_t a) { return IN_IMG(a) && label_stamp[a - img_lo] == label_gen; }
static void add_label(uint32_t a) { if (IN_IMG(a)) label_stamp[a - img_lo] = label_gen; }
static int live_out_of(uint32_t a) { return in_body(a) ? G.live_out[bidx(a)] : 0; }

static void emit_raw(const char *s)
{
    if (G.nout == G.capout) { G.capout = G.capout ? G.capout * 2 : 256; G.out = xrealloc(G.out, G.capout * sizeof *G.out); }
    G.out[G.nout++] = (char *)s;
}
static void E(const char *s) { emit_raw(S("    %s", s)); }

static const char *fname(uint32_t a)
{
    Sym *s = fsym_at(a);
    if (s) return S("g_%s", s->name);
    return S("fn_%05x", a);
}
static const char *addr_s(uint32_t a)
{
    Sym *s = dsym_at(a);
    if (s && s->name[0]) return S("A_%s", s->name);
    return S("A(0x%05x)", a);
}
static const char *reg(const Insn *i, x86_reg r)
{
    const char *n = regname(r);
    for (int k = 0; REGMAP[k][0]; k++) if (!strcmp(n, REGMAP[k][0])) return REGMAP[k][1];
    for (int k = 0; SEGS[k]; k++) if (!strcmp(n, SEGS[k])) { char u[4] = { (char)toupper(n[0]), (char)toupper(n[1]), 0 }; return S("SEG[%s]", u); }
    (void)i;
    unsupported("reg %s", n);
    return NULL;
}
static const char *seg_upper(const char *n) { return S("%c%c", toupper(n[0]), toupper(n[1])); }
static const char *ea(const Insn *i, const cs_x86_op *op)
{
    const x86_op_mem *m = &op->mem;
    const char *parts[4]; int np = 0;
    if (m->base) parts[np++] = reg(i, m->base);
    if (m->index) {
        const char *r = reg(i, m->index);
        parts[np++] = m->scale == 1 ? r : S("%s*%d", r, m->scale);
    }
    uint32_t disp = (uint32_t)m->disp;
    if (ins_has_any_fix(i, i->disp_off)) parts[np++] = addr_s(fixtgt(i, i->disp_off));
    else if (disp) { const char *d = (disp < 0x80000000u || !np) ? S("0x%x", disp) : S("-0x%x", (uint32_t)(-disp)); parts[np++] = d; }
    if (!np) parts[np++] = "0";
    /* ' + '.join(parts).replace('+ -', '- ') */
    char buf[512]; buf[0] = 0;
    for (int k = 0; k < np; k++) { if (k) strcat(buf, " + "); strcat(buf, parts[k]); }
    char buf2[512]; char *w = buf2;
    for (const char *p = buf; *p;) { if (p[0] == '+' && p[1] == ' ' && p[2] == '-') { *w++ = '-'; *w++ = ' '; p += 3; } else *w++ = *p++; }
    *w = 0;
    const char *e = S("%s", buf2);
    const char *seg = m->segment ? regname(m->segment) : NULL;
    if (seg && (!strcmp(seg, "es") || !strcmp(seg, "fs") || !strcmp(seg, "gs") || !strcmp(seg, "cs") || (!strcmp(seg, "ds") && G.writes_ds)))
        e = S("SB[%s] + %s", seg_upper(seg), e);
    else if (!seg && G.writes_ds && !(m->base && (!strcmp(regname(m->base), "ebp") || !strcmp(regname(m->base), "esp"))))
        e = S("SB[DS] + %s", e);
    return e;
}
static const char *imm_s(const Insn *i, const cs_x86_op *op, int size)
{
    uint32_t v = (uint32_t)op->imm;
    if (ins_has_any_fix(i, i->imm_off) && size == 4) return addr_s(fixtgt(i, i->imm_off));
    v &= MASKV(size);
    return v > 9 ? S("0x%x", v) : S("%u", v);
}
static const char *rd(const Insn *i, const cs_x86_op *op, int size)
{
    if (!size) size = op->size;
    if (op->type == X86_OP_REG) return reg(i, op->reg);
    if (op->type == X86_OP_IMM) return imm_s(i, op, size);
    if (op->type == X86_OP_MEM) return S("RD%s(%s)", SZ(size), ea(i, op));
    unsupported("op");
    return NULL;
}
static const char *wr(const Insn *i, const cs_x86_op *op, const char *val, int size)
{
    if (!size) size = op->size;
    if (op->type == X86_OP_REG) {
        const char *r = reg(i, op->reg);
        if (!strncmp(r, "SEG[", 4)) return S("set_seg(%.*s, %s);", (int)strlen(r) - 5, r + 4, val);
        return S("%s = %s;", r, val);
    }
    if (op->type == X86_OP_MEM) return S("WR%s(%s, %s);", SZ(size), ea(i, op), val);
    unsupported("wr");
    return NULL;
}
static const char *T(void) { G.tmp++; return S("t%d", G.tmp); }
static int is_seg_reg_op(const Insn *i, const cs_x86_op *op) { return op->type == X86_OP_REG && !strncmp(reg(i, op->reg), "SEG[", 4); }

/* flags */
static int flag_uses(const Insn *i, int out)
{
    const char *mn = i->mn;
    if (is_cond(mn) || !strncmp(mn, "set", 3)) {
        if (!strcmp(mn, "loop") || !strcmp(mn, "jecxz") || !strcmp(mn, "jcxz")) return 0;
        if (!strcmp(mn, "loope") || !strcmp(mn, "loopne")) return 2;
        const char *cc = CC_ALIAS(mn[0] == 'j' ? mn + 1 : mn + 3);
        if (!strcmp(cc, "b") || !strcmp(cc, "ae")) return 1;
        if (!strcmp(cc, "be") || !strcmp(cc, "a")) return 3;
        return 2;
    }
    if (!strcmp(mn, "adc") || !strcmp(mn, "sbb")) return 1;
    if (!strcmp(mn, "inc") || !strcmp(mn, "dec")) return out & 1;
    if (!strcmp(mn, "imul") || !strcmp(mn, "mul")) return out ? 3 : 0;
    if (is_consumer(mn)) return 3;
    return 0;
}
static int flag_defs(const Insn *i)
{
    if (!strcmp(i->mn, "inc") || !strcmp(i->mn, "dec")) return 2;
    if (in_list(i->mn, PRODUCERS) || !strcmp(i->mn, "call") || !strcmp(i->mn, "int")) return 3;
    return 0;
}

static void gen_setup(uint32_t entry)
{
    int f = func_of(entry);
    memset(&G, 0, sizeof G);
    G.entry = entry; G.n = funcs[f].n; G.order = funcs[f].body;
    G.ins = xmalloc(G.n * sizeof *G.ins);
    body_gen++;
    for (int k = 0; k < G.n; k++) {
        uint32_t a = G.order[k];
        G.ins[k] = decode(a);
        body_stamp[a - img_lo] = body_gen; idx_of[a - img_lo] = (uint32_t)k;
    }
    G.writes_ds = 0;
    for (int k = 0; k < G.n; k++) {
        Insn *i = G.ins[k];
        if (!strcmp(i->mn, "lds")) { G.writes_ds = 1; break; }
        if ((!strcmp(i->mn, "mov") || !strcmp(i->mn, "pop")) && i->nops && i->x->operands[0].type == X86_OP_REG && !strcmp(regname(i->x->operands[0].reg), "ds")) { G.writes_ds = 1; break; }
    }
}
static void gen_free(void)
{
    free(G.ins); free(G.live_in); free(G.live_out); free(G.exits);
    free(G.succ_off); free(G.succ_n); free(G.succ_v); free(G.out);
    memset(&G, 0, sizeof G);
}

static int is_flag_ret(uint32_t e) { return flag_ret_all ? func_of(e) >= 0 : (IN_IMG(e) && flag_ret[e - img_lo]); }

static void liveness(void)
{
    int n = G.n; Succ sc;
    G.live_in = xmalloc(n); G.live_out = xmalloc(n); G.exits = xmalloc(n);
    G.succ_off = xmalloc(n * sizeof(int)); G.succ_n = xmalloc(n * sizeof(int));
    U32V sv = {0};
    for (int k = 0; k < n; k++) {
        Insn *i = G.ins[k];
        succs(i, &sc);
        G.succ_off[k] = sv.n; int cnt = 0;
        for (int m = 0; m < sc.ns; m++) if (in_body(sc.s[m])) { u32_push(&sv, sc.s[m]); cnt++; }
        if (!sc.term && !is_cond(i->mn) && (!sc.ns || !in_body(sc.s[0]))) { sv.n = G.succ_off[k]; cnt = 0; }
        G.succ_n[k] = cnt;
        int out_of = 0; for (int m = 0; m < sc.ns; m++) if (!in_body(sc.s[m])) out_of = 1;
        const char *mn = i->mn;
        G.exits[k] = (out_of || (sc.term && !sc.ns && strcmp(mn, "hlt") && strcmp(mn, "ret") && strcmp(mn, "retf") && strcmp(mn, "iretd"))) ? 3 : 0;
        if (!strcmp(mn, "ret") || !strcmp(mn, "retf")) G.exits[k] = is_flag_ret(G.entry) ? 3 : 0;
    }
    G.succ_v = sv.v;
    int changed = 1;
    while (changed) {
        changed = 0;
        for (int k = n - 1; k >= 0; k--) {
            Insn *i = G.ins[k];
            int out = strcmp(i->mn, "call") ? G.exits[k] : 0;
            for (int m = 0; m < G.succ_n[k]; m++) out |= G.live_in[bidx(G.succ_v[G.succ_off[k] + m])];
            int lin = flag_uses(i, out) | (out & ~flag_defs(i));
            if (lin != G.live_in[k]) { G.live_in[k] = (uint8_t)lin; changed = 1; }
        }
    }
    for (int k = 0; k < n; k++) {
        Insn *i = G.ins[k];
        int out = strcmp(i->mn, "call") ? G.exits[k] : 0;
        for (int m = 0; m < G.succ_n[k]; m++) out |= G.live_in[bidx(G.succ_v[G.succ_off[k] + m])];
        G.live_out[k] = (uint8_t)out;
    }
}

static const char *cond_inline(const Insn *prev, const Insn *i, const char *cc)
{
    if (!prev || is_label(i->addr)) return NULL;
    if (prev->addr + prev->size != i->addr) return NULL;
    if (live_out_of(i->addr) && !is_cond(i->mn) && strncmp(i->mn, "set", 3)) return NULL;
    const char *mn = prev->mn;
    static const char *ok[] = { "cmp","test","and","or","xor","sub","add","inc","dec","neg", NULL };
    if (!in_list(mn, ok)) return NULL;
    if (prev->nops < 1) return NULL;
    int sz = prev->x->operands[0].size;
    const char *s = ST(sz);
    if (!strcmp(mn, "cmp")) {
        const char *a = rd(prev, &prev->x->operands[0], 0), *b = rd(prev, &prev->x->operands[1], sz);
        if (!strcmp(cc, "e")) return S("%s == %s", a, b);
        if (!strcmp(cc, "ne")) return S("%s != %s", a, b);
        if (!strcmp(cc, "b")) return S("%s < %s", a, b);
        if (!strcmp(cc, "ae")) return S("%s >= %s", a, b);
        if (!strcmp(cc, "be")) return S("%s <= %s", a, b);
        if (!strcmp(cc, "a")) return S("%s > %s", a, b);
        const char *o = !strcmp(cc, "l") ? "<" : !strcmp(cc, "ge") ? ">=" : !strcmp(cc, "le") ? "<=" : !strcmp(cc, "g") ? ">" : NULL;
        if (o) return S("(%s)%s %s (%s)%s", s, a, o, s, b);
        if (!strcmp(cc, "s")) return S("(%s)(%s - %s) < 0", s, a, b);
        if (!strcmp(cc, "ns")) return S("(%s)(%s - %s) >= 0", s, a, b);
        return NULL;
    }
    if (!strcmp(mn, "test") || !strcmp(mn, "and") || !strcmp(mn, "or") || !strcmp(mn, "xor")) {
        const char *r;
        if (!strcmp(mn, "test")) {
            const char *a = rd(prev, &prev->x->operands[0], 0), *b = rd(prev, &prev->x->operands[1], sz);
            r = !strcmp(a, b) ? a : S("(%s & %s)", a, b);
        } else r = rd(prev, &prev->x->operands[0], 0);
        if (!strcmp(cc, "e") || !strcmp(cc, "be")) return S("%s == 0", r);
        if (!strcmp(cc, "ne") || !strcmp(cc, "a")) return S("%s != 0", r);
        if (!strcmp(cc, "s") || !strcmp(cc, "l")) return S("(%s)%s < 0", s, r);
        if (!strcmp(cc, "ns") || !strcmp(cc, "ge")) return S("(%s)%s >= 0", s, r);
        if (!strcmp(cc, "le")) return S("(%s)%s <= 0", s, r);
        if (!strcmp(cc, "g")) return S("(%s)%s > 0", s, r);
        if (!strcmp(cc, "b")) return "0";
        if (!strcmp(cc, "ae")) return "1";
        return NULL;
    }
    const char *r = rd(prev, &prev->x->operands[0], 0);
    if (!strcmp(cc, "e")) return S("%s == 0", r);
    if (!strcmp(cc, "ne")) return S("%s != 0", r);
    if (!strcmp(cc, "s")) return S("(%s)%s < 0", s, r);
    if (!strcmp(cc, "ns")) return S("(%s)%s >= 0", s, r);
    return NULL;
}
static const char *ccx(const Insn *prev, const Insn *i, const char *cc)
{
    const char *x = cond_inline(prev, i, cc);
    if (x) return x;
    return S("cc_%s()", cc);
}
static int live_out_only_inline(uint32_t nxt)
{
    const Insn *j = G.ins[bidx(nxt)];
    if (!(is_cond(j->mn) || !strncmp(j->mn, "set", 3))) return 0;
    if (!strcmp(j->mn, "loop") || !strcmp(j->mn, "jecxz") || !strcmp(j->mn, "loope") || !strcmp(j->mn, "loopne") || !strcmp(j->mn, "jcxz")) return 0;
    if (live_out_of(nxt)) return 0;
    const char *cc = CC_ALIAS(j->mn[0] == 'j' ? j->mn + 1 : j->mn + 3);
    return cond_inline(G.cur, j, cc) != NULL;
}
static void flags(const char *op, int size, const char *a, const char *b, const char *r, const char *c)
{
    if (!live_out_of(G.cur->addr)) return;
    uint32_t nxt = G.cur->addr + G.cur->size;
    if (in_body(nxt) && live_out_only_inline(nxt)) return;
    E(S("SETF%s(%s%s, %s, %s, %s%s);", c ? "C" : "", op, SZ(size), a, b, r, c ? S(", %s", c) : ""));
}
static const char *jump(uint32_t tgt, int backward_poll)
{
    if (in_body(tgt)) {
        const char *p = (backward_poll && tgt <= G.cur->addr) ? "POLL(); " : "";
        if (*p && is_idle(tgt)) p = "IDLE_WAIT(); ";
        return S("%sgoto L_%05x;", p, tgt);
    }
    if (func_of(tgt) >= 0) return S("%s(); return;", fname(tgt));
    return S("rt_unimpl(0x%x, \"jump outside known code\"); return;", tgt);
}
static int need_flags(const Insn *i)
{
    uint32_t nxt = i->addr + i->size;
    return live_out_of(i->addr) && !(in_body(nxt) && live_out_only_inline(nxt));
}

static void fpu(const Insn *i);
static void insn(const Insn *i, const Insn *prev)
{
    const char *mn = i->mn; const cs_x86_op *ops = i->x->operands; int nops = i->nops;
    uint32_t nxt = i->addr + i->size;
    int size = nops ? ops[0].size : 4;
    if (!strcmp(mn, "nop") || !strcmp(mn, "wait") || !strcmp(mn, "fwait")) return;
    if (!strcmp(mn, "mov")) {
        if (ops[0].type == X86_OP_REG && is_seg_reg_op(i, &ops[0])) { E(wr(i, &ops[0], rd(i, &ops[1], 2), 0)); return; }
        if (ops[1].type == X86_OP_REG && is_seg_reg_op(i, &ops[1])) { const char *v = rd(i, &ops[1], 0); E(wr(i, &ops[0], v, 0)); return; }
        if (ops[0].type == X86_OP_REG && ops[1].type == X86_OP_REG && ops[0].reg == ops[1].reg) return;
        E(wr(i, &ops[0], rd(i, &ops[1], size), 0)); return;
    }
    if (!strcmp(mn, "movzx") || !strcmp(mn, "movsx")) {
        int ss = ops[1].size;
        const char *v = rd(i, &ops[1], 0);
        if (!strcmp(mn, "movsx")) v = S("(%s)(%s)%s", UT(size), ST(ss), v);
        E(wr(i, &ops[0], v, 0)); return;
    }
    if (!strcmp(mn, "lea")) {
        const char *e = ea(i, &ops[1]);
        if (!strncmp(e, "SB[", 3)) { const char *p = strchr(e, '+'); p++; while (*p == ' ') p++; e = S("%s", p); }
        E(wr(i, &ops[0], size == 4 ? e : S("(uint16_t)(%s)", e), 0)); return;
    }
    if (!strcmp(mn, "xchg")) {
        const char *t = T();
        const char *a0 = rd(i, &ops[0], 0);
        const char *w0 = wr(i, &ops[0], rd(i, &ops[1], 0), 0);
        const char *w1 = wr(i, &ops[1], t, 0);
        E(S("{ %s %s = %s; %s %s }", UT(size), t, a0, w0, w1)); return;
    }
    if (!strcmp(mn, "push")) {
        if (ops[0].type == X86_OP_REG && is_seg_reg_op(i, &ops[0])) { E(S("PUSH32(%s);", rd(i, &ops[0], 0))); return; }
        const char *v = rd(i, &ops[0], ops[0].type == X86_OP_IMM ? 4 : 0);
        if (ops[0].type == X86_OP_IMM && ops[0].size != 4 && !ins_has_any_fix(i, i->imm_off)) v = S("0x%x", (uint32_t)ops[0].imm);
        E(S("PUSH%s(%s);", (size == 2 && ops[0].type != X86_OP_IMM) ? "16" : "32", v)); return;
    }
    if (!strcmp(mn, "pop")) {
        if (ops[0].type == X86_OP_REG && is_seg_reg_op(i, &ops[0])) { E(wr(i, &ops[0], "(uint16_t)POP32()", 0)); return; }
        if (size == 2) { E(wr(i, &ops[0], "POP16()", 0)); return; }
        if (ops[0].type == X86_OP_MEM) { const char *t = T(); E(S("{ uint32_t %s = POP32(); %s }", t, wr(i, &ops[0], t, 0))); return; }
        E(wr(i, &ops[0], "POP32()", 0)); return;
    }
    if (!strcmp(mn, "pushal")) { E("PUSHAD();"); return; }
    if (!strcmp(mn, "popal")) { E("POPAD();"); return; }
    if (!strcmp(mn, "pushfd")) { E("PUSH32(get_eflags());"); return; }
    if (!strcmp(mn, "popfd")) { E("set_eflags(POP32());"); return; }
    if (!strcmp(mn, "lahf")) { E("AH = (uint8_t)get_eflags();"); return; }
    if (!strcmp(mn, "sahf")) { E("set_eflags((get_eflags() & ~0xffu) | AH);"); return; }
    if (!strcmp(mn, "cld")) { E("DF = 0;"); return; }
    if (!strcmp(mn, "std")) { E("DF = 1;"); return; }
    if (!strcmp(mn, "cli")) { E("IFLAG = 0;"); return; }
    if (!strcmp(mn, "sti")) { E("IFLAG = 1;"); return; }
    if (!strcmp(mn, "clc")) { E("set_flags_word((get_eflags() & ~1u));"); return; }
    if (!strcmp(mn, "stc")) { E("set_flags_word((get_eflags() | 1u));"); return; }
    if (!strcmp(mn, "cmc")) { E("set_flags_word((get_eflags() ^ 1u));"); return; }
    if (!strcmp(mn, "cwde")) { E("EAX = (uint32_t)(int16_t)AX;"); return; }
    if (!strcmp(mn, "cbw")) { E("AX = (uint16_t)(int8_t)AL;"); return; }
    if (!strcmp(mn, "cdq")) { E("EDX = (uint32_t)((int32_t)EAX >> 31);"); return; }
    if (!strcmp(mn, "cwd")) { E("DX = (uint16_t)((int16_t)AX >> 15);"); return; }
    static const char *arith[] = { "add","sub","and","or","xor","cmp","test","adc","sbb", NULL };
    if (in_list(mn, arith)) {
        const char *a = rd(i, &ops[0], 0), *b = rd(i, &ops[1], size);
        const char *u = UT(size);
        if ((!strcmp(mn, "xor") || !strcmp(mn, "sub")) && ops[0].type == X86_OP_REG && ops[1].type == X86_OP_REG && ops[0].reg == ops[1].reg) {
            E(wr(i, &ops[0], "0", 0)); flags("LOGIC", size, "0", "0", "0", NULL); return;
        }
        if (!strcmp(mn, "cmp") || !strcmp(mn, "test")) {
            if (!need_flags(i)) return;
            const char *ta = T(), *tb = T();
            E(S("{ %s %s = %s, %s = %s;", u, ta, a, tb, b));
            if (!strcmp(mn, "cmp")) E(S("  SETF(SUB%s, %s, %s, (%s)(%s - %s)); }", SZ(size), ta, tb, u, ta, tb));
            else E(S("  SETF(LOGIC%s, %s, %s, (%s)(%s & %s)); }", SZ(size), ta, tb, u, ta, tb));
            return;
        }
        int need = need_flags(i);
        if (!strcmp(mn, "adc") || !strcmp(mn, "sbb")) {
            const char *t = T(), *tb = T(), *tc = T();
            E(S("{ %s %s = %s, %s = %s; uint32_t %s = get_cf();", u, t, a, tb, b, tc));
            const char *o = !strcmp(mn, "adc") ? "+" : "-";
            E(S("  %s", wr(i, &ops[0], S("(%s)(%s %s %s %s %s)", u, t, o, tb, o, tc), 0)));
            E(S("  SETFC(%s%s, %s, %s, (%s)(%s %s %s %s %s), %s); }", !strcmp(mn, "adc") ? "ADC" : "SBB", SZ(size), t, tb, u, t, o, tb, o, tc, tc));
            return;
        }
        const char *o = !strcmp(mn, "add") ? "+" : !strcmp(mn, "sub") ? "-" : !strcmp(mn, "and") ? "&" : !strcmp(mn, "or") ? "|" : "^";
        if (!need) {
            if (ops[0].type == X86_OP_REG && size == 4) E(S("%s %s= %s;", a, o, b));
            else E(wr(i, &ops[0], size == 4 ? S("%s %s %s", a, o, b) : S("(%s)(%s %s %s)", u, a, o, b), 0));
            return;
        }
        const char *t = T(), *tb = T();
        E(S("{ %s %s = %s, %s = %s;", u, t, a, tb, b));
        E(S("  %s", wr(i, &ops[0], S("(%s)(%s %s %s)", u, t, o, tb), 0)));
        const char *kind = !strcmp(mn, "add") ? "ADD" : !strcmp(mn, "sub") ? "SUB" : "LOGIC";
        E(S("  SETF(%s%s, %s, %s, (%s)(%s %s %s)); }", kind, SZ(size), t, tb, u, t, o, tb));
        return;
    }
    if (!strcmp(mn, "inc") || !strcmp(mn, "dec") || !strcmp(mn, "neg") || !strcmp(mn, "not")) {
        const char *a = rd(i, &ops[0], 0); const char *u = UT(size);
        if (!strcmp(mn, "not")) { E(wr(i, &ops[0], S("(%s)~%s", u, a), 0)); return; }
        int need = need_flags(i);
        const char *fmt = !strcmp(mn, "inc") ? "(%s)(%s + 1)" : !strcmp(mn, "dec") ? "(%s)(%s - 1)" : "(%s)(0 - %s)";
        const char *expr = S(fmt, u, a);
        if (!need) {
            if (ops[0].type == X86_OP_REG && size == 4) {
                if (!strcmp(mn, "inc")) E(S("%s++;", a)); else if (!strcmp(mn, "dec")) E(S("%s--;", a)); else E(S("%s = -%s;", a, a));
            } else E(wr(i, &ops[0], expr, 0));
            return;
        }
        const char *t = T();
        E(S("{ %s %s = %s;", u, t, a));
        /* expr.replace(a, t) */
        char buf[1024]; char *w = buf; size_t la = strlen(a);
        for (const char *p = expr; *p;) { if (la && !strncmp(p, a, la)) { strcpy(w, t); w += strlen(t); p += la; } else *w++ = *p++; }
        *w = 0;
        E(S("  %s", wr(i, &ops[0], S("%s", buf), 0)));
        if (!strcmp(mn, "neg")) E(S("  SETF(SUB%s, 0, %s, (%s)(0 - %s)); }", SZ(size), t, u, t));
        else E(S("  SETFC(%s%s, %s, 1, (%s)(%s %s 1), %s); }", !strcmp(mn, "inc") ? "INC" : "DEC", SZ(size), t, u, t, !strcmp(mn, "inc") ? "+" : "-",
                 (G.live_out[bidx(i->addr)] & 1) ? "get_cf()" : "0"));
        return;
    }
    static const char *shifts[] = { "shl","sal","shr","sar","rol","ror","rcl","rcr", NULL };
    if (in_list(mn, shifts)) {
        const char *a = rd(i, &ops[0], 0); const char *u = UT(size);
        const char *cnt = nops > 1 ? rd(i, &ops[1], 1) : "1";
        int need = need_flags(i);
        int immc = nops > 1 ? ops[1].type == X86_OP_IMM : 1;
        if (immc) {
            int n = nops > 1 ? (int)(ops[1].imm & 31) : 1;
            if (n == 0) return;
            int isshift = !strcmp(mn, "shl") || !strcmp(mn, "sal") || !strcmp(mn, "shr") || !strcmp(mn, "sar");
            if (isshift && !need) {
                const char *v;
                if (!strcmp(mn, "shl") || !strcmp(mn, "sal")) v = S("%s << %d", a, n);
                else if (!strcmp(mn, "shr")) v = S("%s >> %d", a, n);
                else v = S("(%s)((%s)%s >> %d)", u, ST(size), a, n);
                if (ops[0].type == X86_OP_REG && size == 4 && strcmp(mn, "sar"))
                    E(S("%s %s= %d;", a, (!strcmp(mn, "shl") || !strcmp(mn, "sal")) ? "<<" : ">>", n));
                else E(wr(i, &ops[0], size == 4 ? v : S("(%s)(%s)", u, v), 0));
                return;
            }
        }
        const char *t = T();
        const char *fn = !strcmp(mn, "sal") ? "shl" : mn;
        E(S("{ %s %s = %s_%s(%s, %s); %s }", u, t, fn, SZ(size), a, cnt, wr(i, &ops[0], t, 0)));
        return;
    }
    if (!strcmp(mn, "shld") || !strcmp(mn, "shrd")) {
        const char *a = rd(i, &ops[0], 0), *b = rd(i, &ops[1], 0), *c = rd(i, &ops[2], 1);
        const char *t = T();
        E(S("{ uint32_t %s = %s_32(%s, %s, %s); %s }", t, mn, a, b, c, wr(i, &ops[0], t, 0))); return;
    }
    if (!strcmp(mn, "imul")) {
        if (nops == 1) {
            if (size == 4) E(S("IMUL1_32(%s);", rd(i, &ops[0], 0)));
            else if (size == 2) E(S("IMUL1_16(%s);", rd(i, &ops[0], 0)));
            else E(S("IMUL1_8(%s);", rd(i, &ops[0], 0)));
            return;
        }
        const char *a, *b;
        if (nops == 2) { a = rd(i, &ops[0], 0); b = rd(i, &ops[1], 0); }
        else { a = rd(i, &ops[1], 0); b = rd(i, &ops[2], size); }
        if (live_out_of(i->addr)) E(wr(i, &ops[0], S("imul2_%s(%s, %s)", SZ(size), a, b), 0));
        else E(wr(i, &ops[0], S("(%s)((%s)%s * (%s)%s)", UT(size), ST(size), a, ST(size), b), 0));
        return;
    }
    if (!strcmp(mn, "mul")) { E(S("MUL1_%s(%s);", SZ(size), rd(i, &ops[0], 0))); return; }
    if (!strcmp(mn, "div")) { E(S("DIV1_%s(%s);", SZ(size), rd(i, &ops[0], 0))); return; }
    if (!strcmp(mn, "idiv")) { E(S("IDIV1_%s(%s);", SZ(size), rd(i, &ops[0], 0))); return; }
    if (!strncmp(mn, "set", 3)) {
        const char *cc = CC_ALIAS(mn + 3);
        E(wr(i, &ops[0], S("(%s) ? 1 : 0", ccx(prev, i, cc)), 0)); return;
    }
    if (!strcmp(mn, "bt") || !strcmp(mn, "bts") || !strcmp(mn, "btr") || !strcmp(mn, "btc")) {
        const char *a = rd(i, &ops[0], 0), *b = rd(i, &ops[1], size);
        E(S("set_flags_word((get_eflags() & ~1u) | ((%s >> (%s & 31)) & 1));", a, b));
        if (strcmp(mn, "bt")) {
            const char *o = !strcmp(mn, "bts") ? "|" : !strcmp(mn, "btr") ? "& ~" : "^";
            E(wr(i, &ops[0], S("%s %s (1u << (%s & 31))", a, o, b), 0));
        }
        return;
    }
    if (!strcmp(mn, "bsr") || !strcmp(mn, "bsf")) {
        const char *b = rd(i, &ops[1], 0); const char *t = T();
        E(S("{ uint32_t %s = %s; set_flags_word((get_eflags() & ~0x40u) | (%s ? 0 : 0x40)); if (%s) %s }",
            t, b, t, t, wr(i, &ops[0], !strcmp(mn, "bsr") ? S("31 - __builtin_clz(%s)", t) : S("__builtin_ctz(%s)", t), 0)));
        return;
    }
    if (is_cond(mn)) {
        uint32_t tgt = (uint32_t)ops[0].imm;
        if (!strcmp(mn, "loop")) { E(S("if (--ECX != 0) { %s }", jump(tgt, 1))); return; }
        if (!strcmp(mn, "loope")) { E(S("if (--ECX != 0 && cc_e()) { %s }", jump(tgt, 1))); return; }
        if (!strcmp(mn, "loopne")) { E(S("if (--ECX != 0 && !cc_e()) { %s }", jump(tgt, 1))); return; }
        if (!strcmp(mn, "jecxz")) { E(S("if (ECX == 0) { %s }", jump(tgt, 1))); return; }
        if (!strcmp(mn, "jcxz")) { E(S("if (CX == 0) { %s }", jump(tgt, 1))); return; }
        const char *cc = CC_ALIAS(mn + 1);
        const char *c = ccx(prev, i, cc);
        E(S("if (%s) { %s }", c, jump(tgt, 1))); return;
    }
    if (!strcmp(mn, "jmp")) {
        const cs_x86_op *op = &ops[0];
        if (op->type == X86_OP_IMM) { E(jump((uint32_t)op->imm, 1)); return; }
        JT *jt = jtables[i->addr - img_lo];
        if (jt) {
            const char *idx = reg(i, op->mem.index);
            E(S("switch (%s) {", idx));
            for (int k = 0; k < jt->n; k++) E(S("  case %d: %s", k, jump(jt->t[k], 0)));
            E(S("  default: rt_bad_switch(0x%x, %s); return;", i->addr, idx));
            E("}"); return;
        }
        CJ *cj = cjump_sites[i->addr - img_lo];
        if (cj) {
            const char *r = reg(i, cj->reg);
            E(S("switch ((%s - %s) / %u) {  /* computed jump into unrolled loop */", r, addr_s(cj->base), cj->stride));
            for (uint32_t k = 0; k <= cj->count; k++) E(S("  case %u: %s", k, jump(cj->base + k * cj->stride, 0)));
            E(S("  default: rt_bad_switch(0x%x, %s); return;", i->addr, r));
            E("}"); return;
        }
        E(S("JUMP_INDIRECT(%s); return;", rd(i, op, 0))); return;
    }
    if (!strcmp(mn, "call")) {
        const cs_x86_op *op = &ops[0];
        const char *ret = addr_s(nxt);
        if (op->type == X86_OP_IMM) {
            uint32_t tgt = (uint32_t)op->imm;
            if (func_of(tgt) >= 0) E(S("CALL(%s, %s);", fname(tgt), ret));
            else E(S("PUSH32(%s); rt_unimpl(0x%x, \"call to unknown\"); return;", ret, tgt));
            return;
        }
        const char *t = T();
        E(S("{ uint32_t %s = %s; PUSH32(%s); CALL_INDIRECT(%s); }", t, rd(i, op, 0), ret, t)); return;
    }
    if (!strcmp(mn, "ret")) {
        long long n = nops ? ops[0].imm : 0;
        const char *h = hook_at(G.entry);
        if (h) E(S("hook_%s_exit();", h));
        E(S("RET(%lld);", n)); return;
    }
    if (!strcmp(mn, "iretd")) { E("ESP += 12; return; /* iretd */"); return; }
    if (!strcmp(mn, "retf")) { long long n = nops ? ops[0].imm : 0; E(S("ESP += %lld; return; /* retf */", 8 + n)); return; }
    if (!strcmp(mn, "leave")) { E("ESP = EBP; EBP = POP32();"); return; }
    if (!strcmp(mn, "enter")) {
        long long n = ops[0].imm, lvl = ops[1].imm;
        if (lvl) unsupported("enter level");
        E(S("PUSH32(EBP); EBP = ESP; ESP -= %lld;", n)); return;
    }
    if (!strcmp(mn, "int")) { E(S("rt_int(0x%x);", (unsigned)(ops[0].imm & 0xff))); return; }
    if (!strcmp(mn, "in")) {
        int sz = ops[0].size; const char *port = rd(i, &ops[1], 2);
        E(S("%s = rt_in%s(%s);", reg(i, ops[0].reg), SZ(sz), port)); return;
    }
    if (!strcmp(mn, "out")) {
        int sz = ops[1].size; const char *port = rd(i, &ops[0], 2);
        E(S("rt_out%s(%s, %s);", SZ(sz), port, reg(i, ops[1].reg))); return;
    }
    if (!strcmp(mn, "lds") || !strcmp(mn, "les") || !strcmp(mn, "lfs") || !strcmp(mn, "lgs") || !strcmp(mn, "lss")) {
        const char *e = ea(i, &ops[1]); const char *t = T();
        E(S("{ uint32_t %s = %s; %s set_seg(%c%c, RD16(%s + 4)); }", t, e, wr(i, &ops[0], S("RD32(%s)", t), 0), toupper(mn[1]), toupper(mn[2]), t)); return;
    }
    if (!strcmp(mn, "lsl") || !strcmp(mn, "lar")) { E(wr(i, &ops[0], S("rt_%s(%s)", mn, rd(i, &ops[1], 2)), 0)); return; }
    if (!strcmp(mn, "xlatb")) { E("AL = RD8(EBX + AL);"); return; }
    /* string ops: ^(rep |repe |repne )?(movs|stos|lods|cmps|scas|ins|outs)([bwd])$ */
    {
        const char *p = mn; const char *rep = NULL;
        if (!strncmp(p, "rep ", 4)) { rep = "rep "; p += 4; }
        else if (!strncmp(p, "repe ", 5)) { rep = "repe "; p += 5; }
        else if (!strncmp(p, "repne ", 6)) { rep = "repne "; p += 6; }
        static const char *sops[] = { "movs","stos","lods","cmps","scas","ins","outs", NULL };
        for (int k = 0; sops[k]; k++) {
            size_t l = strlen(sops[k]);
            if (!strncmp(p, sops[k], l) && p[l] && strchr("bwd", p[l]) && !p[l + 1]) {
                const char *op = sops[k]; char w = p[l];
                const uint8_t *raw = i->ci->bytes; int nraw = i->ci->size;
                int has_f2 = 0, has_f3 = 0;
                for (int b = 0; b < nraw - 1; b++) { if (raw[b] == 0xf2) has_f2 = 1; if (raw[b] == 0xf3) has_f3 = 1; }
                int cs_or_sc = !strcmp(op, "cmps") || !strcmp(op, "scas");
                if (!rep && (has_f2 || has_f3)) rep = (has_f2 && cs_or_sc) ? "repne " : cs_or_sc ? "repe " : "rep ";
                if ((!strcmp(op, "movs") || !strcmp(op, "stos") || !strcmp(op, "lods")) && rep) rep = "rep ";
                char name[32]; const char *rp = rep ? rep : "";
                char rs[8]; snprintf(rs, sizeof rs, "%s", rp); { size_t q = strlen(rs); while (q && rs[q - 1] == ' ') rs[--q] = 0; }
                snprintf(name, sizeof name, "%s_%s%c", rs[0] ? rs : "once", op, w);
                for (char *c = name; *c; c++) *c = (char)toupper((unsigned char)*c);
                E(S("%s();", name)); return;
            }
        }
    }
    if (mn[0] == 'f' || !strcmp(mn, "wait")) { fpu(i); return; }
    unsupported("%s", mn);
}

static int streg(x86_reg r) { return (int)r - (int)X86_REG_ST0; }
static const char *rdf(int sz) { return sz == 4 ? "rdf32" : sz == 8 ? "rdf64" : sz == 10 ? "rdf80" : (fail("fpu operand size %d", sz), ""); }
static const char *wrf(int sz) { return sz == 4 ? "wrf32" : sz == 8 ? "wrf64" : sz == 10 ? "wrf80" : (fail("fpu operand size %d", sz), ""); }
static void fpu(const Insn *i)
{
    const char *mn = i->mn; const cs_x86_op *ops = i->x->operands; int nops = i->nops;
    if (!strcmp(mn, "fninit")) { E("fpu_init();"); return; }
    if (!strcmp(mn, "fldz")) { E("fpu_push(0.0);"); return; }
    if (!strcmp(mn, "fld1")) { E("fpu_push(1.0);"); return; }
    if (!strcmp(mn, "fldl2e")) { E("fpu_push(1.4426950408889634);"); return; }
    if (!strcmp(mn, "fild")) { int sz = ops[0].size; E(S("fpu_push((double)(%s)RD%s(%s));", ST(sz), SZ(sz), ea(i, &ops[0]))); return; }
    if (!strcmp(mn, "fld")) {
        if (ops[0].type == X86_OP_REG) { E(S("fpu_push(ST(%d));", streg(ops[0].reg))); return; }
        E(S("fpu_push(%s(%s));", rdf(ops[0].size), ea(i, &ops[0]))); return;
    }
    if (!strcmp(mn, "fstp") || !strcmp(mn, "fst")) {
        if (ops[0].type == X86_OP_REG) E(S("ST(%d) = ST(0);", streg(ops[0].reg)));
        else E(S("%s(%s, ST(0));", wrf(ops[0].size), ea(i, &ops[0])));
        if (!strcmp(mn, "fstp")) E("fpu_pop();");
        return;
    }
    if (!strcmp(mn, "fistp")) { int sz = ops[0].size; E(S("WR%s(%s, (%s)fpu_round(ST(0))); fpu_pop();", SZ(sz), ea(i, &ops[0]), ST(sz))); return; }
    static const char *ar[] = { "fmul","fadd","fsub","fdiv","fmulp","faddp","fsubp","fdivp","fsubr","fdivr","fsubrp","fdivrp", NULL };
    if (in_list(mn, ar)) {
        char base[16]; snprintf(base, sizeof base, "%s", mn);
        size_t l = strlen(mn);
        if (mn[l - 1] == 'p' && l > 4) { /* mn.rstrip('p') */ while (l && base[l - 1] == 'p') base[--l] = 0; }
        const char *o = !strncmp(base, "fmul", 4) ? "*" : !strncmp(base, "fadd", 4) ? "+" : !strncmp(base, "fsub", 4) ? "-" : "/";
        int rev = base[strlen(base) - 1] == 'r';
        if (nops == 1 && ops[0].type == X86_OP_MEM) {
            const char *v = S("%s(%s)", ops[0].size == 4 ? "rdf32" : ops[0].size == 8 ? "rdf64" : (fail("fpu size"), ""), ea(i, &ops[0]));
            if (rev) E(S("ST(0) = %s %s ST(0);", v, o)); else E(S("ST(0) = ST(0) %s %s;", o, v));
            return;
        }
        int d, s;
        if (nops == 2) { d = streg(ops[0].reg); s = streg(ops[1].reg); } else { d = 1; s = 0; }
        E(S("ST(%d) = ST(%d) %s ST(%d);", d, rev ? s : d, o, rev ? d : s));
        if (mn[strlen(mn) - 1] == 'p') E("fpu_pop();");
        return;
    }
    static const char *ia[] = { "fiadd","fisubr","fimul","fidivr","fisub","fidiv", NULL };
    if (in_list(mn, ia)) {
        int sz = ops[0].size; const char *v = S("(double)(%s)RD%s(%s)", ST(sz), SZ(sz), ea(i, &ops[0]));
        const char *r = !strcmp(mn, "fiadd") ? S("ST(0) + %s", v) : !strcmp(mn, "fisub") ? S("ST(0) - %s", v) :
                        !strcmp(mn, "fisubr") ? S("%s - ST(0)", v) : !strcmp(mn, "fimul") ? S("ST(0) * %s", v) :
                        !strcmp(mn, "fidiv") ? S("ST(0) / %s", v) : S("%s / ST(0)", v);
        E(S("ST(0) = %s;", r)); return;
    }
    if (!strcmp(mn, "fchs")) { E("ST(0) = -ST(0);"); return; }
    if (!strcmp(mn, "frndint")) { E("ST(0) = fpu_round(ST(0));"); return; }
    if (!strcmp(mn, "fnstcw")) { E(S("WR16(%s, FPU_CW);", ea(i, &ops[0]))); return; }
    if (!strcmp(mn, "fldcw")) { E(S("FPU_CW = RD16(%s);", ea(i, &ops[0]))); return; }
    static const char *fc[] = { "fcom","fcomp","fcompp","fucom","fucomp","fucompp", NULL };
    if (in_list(mn, fc)) {
        const char *v;
        if (nops && ops[0].type == X86_OP_MEM) v = S("%s(%s)", ops[0].size == 4 ? "rdf32" : ops[0].size == 8 ? "rdf64" : (fail("fpu size"), ""), ea(i, &ops[0]));
        else if (nops) v = S("ST(%d)", streg(ops[0].reg));
        else v = "ST(1)";
        E(S("fpu_compare(ST(0), %s);", v));
        int n = 0; for (const char *c = mn; *c; c++) if (*c == 'p') n++;
        for (int k = 0; k < n; k++) E("fpu_pop();");
        return;
    }
    static const char *fci[] = { "fcomi","fucomi","fcomip","fucomip", NULL };
    if (in_list(mn, fci)) {
        const char *v = nops > 1 ? S("ST(%d)", streg(ops[1].reg)) : "ST(1)";
        E(S("fpu_comi(ST(0), %s);", v));
        if (mn[strlen(mn) - 1] == 'p') E("fpu_pop();");
        return;
    }
    if (!strcmp(mn, "fnstsw")) {
        if (ops[0].type == X86_OP_REG) E("AX = FPU_SW;"); else E(S("WR16(%s, FPU_SW);", ea(i, &ops[0])));
        return;
    }
    unsupported("%s", mn);
}

static void gen(void)
{
    Succ sc;
    liveness();
    label_gen++;
    for (int k = 0; k < G.n; k++) {
        const Insn *i = G.ins[k];
        succs(i, &sc);
        if (is_cond(i->mn)) { uint32_t t = (uint32_t)i->x->operands[0].imm; if (in_body(t)) add_label(t); }
        else if (!strcmp(i->mn, "jmp")) { for (int m = 0; m < sc.ns; m++) if (in_body(sc.s[m])) add_label(sc.s[m]); }
    }
    for (int k = 0; k < G.n; k++) {
        const Insn *i = G.ins[k]; uint32_t a = G.order[k];
        succs(i, &sc);
        if (!sc.term && strcmp(i->mn, "jmp")) {
            uint32_t nxt = a + i->size;
            if (in_body(nxt) && (k + 1 >= G.n || G.order[k + 1] != nxt)) add_label(nxt);
        }
    }
    add_label(G.entry);
    const Insn *prev = NULL;
    if (G.n && G.order[0] != G.entry) { emit_raw(S("    goto L_%05x;", G.entry)); add_label(G.entry); }
    for (int k = 0; k < G.n; k++) {
        const Insn *i = G.ins[k]; uint32_t a = G.order[k];
        if (is_label(a) && (a != G.entry || G.order[0] != G.entry)) emit_raw(S("L_%05x:", a));
        else if (a == G.entry) {
            int any = 0;
            for (int x = 0; x < G.n && !any; x++) for (int m = 0; m < G.succ_n[x]; m++) if (G.succ_v[G.succ_off[x] + m] == a) { any = 1; break; }
            if (any) emit_raw(S("L_%05x:", a));
        }
        G.cur = i;
        if (setjmp(unsup_jb)) {
            E(S("rt_unimpl(0x%x, \"%s %s\"); return; /* %s */", a, i->mn, i->ci->op_str, unsup_msg));
        } else insn(i, prev);
        succs(i, &sc);
        if (!sc.term && strcmp(i->mn, "jmp")) {
            uint32_t nxt = a + i->size;
            int last = k + 1 >= G.n || G.order[k + 1] != nxt;
            if (!in_body(nxt)) {
                if (strcmp(i->mn, "ret")) {
                    if (func_of(nxt) >= 0) E(S("%s(); return; /* falls into next function */", fname(nxt)));
                    else E(S("rt_unimpl(0x%x, \"fell off function\"); return;", nxt));
                }
            } else if (last) E(S("goto L_%05x;", nxt));
        }
        prev = i;
    }
}

/* FLAG_RETURNING */
static void find_flag_returning(void)
{
    size_t isz = img_hi - img_lo;
    flag_ret = xmalloc(isz);
    flag_ret_all = 1;
    int indirect = 0;
    for (int f = 0; f < nfuncs; f++) {
        gen_setup(funcs[f].entry); arena_n = 0;
        liveness();
        for (int k = 0; k < G.n; k++) {
            const Insn *i = G.ins[k];
            if (strcmp(i->mn, "call")) continue;
            uint32_t nxt = G.order[k] + i->size;
            if (in_body(nxt) && G.live_in[bidx(nxt)]) {
                if (i->x->operands[0].type == X86_OP_IMM) { uint32_t t = (uint32_t)i->x->operands[0].imm; if (IN_IMG(t)) flag_ret[t - img_lo] = 1; }
                else indirect = 1;
            }
        }
        gen_free();
    }
    flag_ret_all = 0;
    if (indirect)
        for (int k = 0; k < g_ptr_entries.n; k++) flag_ret[g_ptr_entries.v[k] - img_lo] = 1;
    int changed = 1;
    while (changed) {
        changed = 0;
        for (uint32_t e = img_lo; e < img_hi; e++) {
            if (!flag_ret[e - img_lo]) continue;
            int f = func_of(e); if (f < 0) continue;
            for (int k = 0; k < funcs[f].n; k++) {
                Insn *i = decode(funcs[f].body[k]);
                if (!strcmp(i->mn, "jmp") && i->x->operands[0].type == X86_OP_IMM) {
                    uint32_t t = (uint32_t)i->x->operands[0].imm;
                    if (func_of(t) >= 0 && !flag_ret[t - img_lo]) { flag_ret[t - img_lo] = 1; changed = 1; }
                }
            }
        }
    }
}

/* ------------------------------------------------------------ output */
static FILE *xfopen(const char *dir, const char *name)
{
    char p[1200]; snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "wb");
    if (!f) fail("cannot write %s", p);
    return f;
}
static int cmp_sym(const void *a, const void *b) { return cmp_u32(&((const Sym *)a)->addr, &((const Sym *)b)->addr); }

static int game_version_11(void)
{
    const char *k = "Pray for Death V1.1"; size_t l = strlen(k);
    for (size_t o = 0; o + l <= exe_size; o++) if (exe_data[o] == 'P' && !memcmp(exe_data + o, k, l)) return 1;
    return 0;
}
static void write_version(const char *outdir, int v11, const char *mapfile)
{
    FILE *f = xfopen(outdir, "game_version.c");
    fprintf(f, "/* generated by tools/recomp.py */\n#include <stdint.h>\n\n");
    fprintf(f, "const char pfd_game_version[] = \"%s\";\n\n", v11 ? "1.1" : "1.0");
    uint32_t sa[256], se[256]; long sd[256]; int ns = 0;
    if (mapfile) {
        FILE *m = fopen(mapfile, "rb");
        if (!m) fail("cannot read %s", mapfile);
        char line[128];
        while (fgets(line, sizeof line, m) && ns < 256) {
            unsigned long a, e; long d;
            if (sscanf(line, "%lx %lx %ld", &a, &e, &d) == 3) { sa[ns] = (uint32_t)a; se[ns] = (uint32_t)e; sd[ns] = d; ns++; }
        }
        fclose(m);
    }
    if (!ns) { fprintf(f, "uint32_t pfd_gv(uint32_t a) { return a; }\n"); fclose(f); return; }
    fprintf(f, "static const struct { uint32_t s, e; int32_t d; } seg[%d] = {\n", ns);
    for (int k = 0; k < ns; k++) fprintf(f, "    { 0x%05x, 0x%05x, %ld },\n", sa[k], se[k], sd[k]);
    fprintf(f, "};\n\nuint32_t pfd_gv(uint32_t a)\n{\n"
               "    int lo = 0, hi = %d;\n"
               "    while (lo < hi) { int m = (lo + hi) / 2; if (seg[m].e <= a) lo = m + 1; else hi = m; }\n"
               "    return lo < %d && seg[lo].s <= a ? (uint32_t)((int32_t)a + seg[lo].d) : a;\n}\n", ns, ns);
    fclose(f);
}

static void report(const char *fmt, ...)
{
    char b[512]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    if (logf_) logf_(b); else { fputs(b, stdout); fputc('\n', stdout); }
}

int pfd_recomp(const char *exe, const char *outdir, const char *symdir, void (*log)(const char *), char *err, size_t errn)
{
    logf_ = log;
    if (setjmp(fail_jb)) {
        if (err) snprintf(err, errn, "%s", errbuf);
        return 0;
    }
    FILE *f = fopen(exe, "rb");
    if (!f) fail("cannot open %s", exe);
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n <= 0 || n > 64 << 20) { fclose(f); fail("%s: unexpected size", exe); }
    exe_data = xmalloc((size_t)n); exe_size = fread(exe_data, 1, (size_t)n, f); fclose(f);
    int v11 = game_version_11();
    char symfile[1200], mapfile[1200];
    snprintf(symfile, sizeof symfile, "%s/%s", symdir, v11 ? "pray11.sym" : "pray.sym");
    snprintf(mapfile, sizeof mapfile, "%s/pray11.map", symdir);
    report("PRAY.EXE %s - %s", v11 ? "1.1" : "1.0", v11 ? "pray11.sym" : "pray.sym");
    load_symbols(symfile);
    le_load();
    if (cs_open(CS_ARCH_X86, CS_MODE_32, &cs) != CS_ERR_OK) fail("capstone");
    cs_option(cs, CS_OPT_DETAIL, CS_OPT_ON);
    size_t isz = img_hi - img_lo;
    cache = xmalloc(isz * sizeof *cache); table_base_set = xmalloc(isz);
    jtables = xmalloc(isz * sizeof *jtables); cjump_sites = xmalloc(isz * sizeof *cjump_sites);
    func_idx = xmalloc(isz * sizeof *func_idx); for (size_t k = 0; k < isz; k++) func_idx[k] = -1;
    skip_set = xmalloc(isz); seen_stamp = xmalloc(isz * 4);
    body_stamp = xmalloc(isz * 4); idx_of = xmalloc(isz * 4); label_stamp = xmalloc(isz * 4);
    arena_cap = 64 << 20; arena = xmalloc(arena_cap);
    discover();
    find_flag_returning();
    MKDIR(outdir);
    write_version(outdir, v11, v11 ? mapfile : NULL);
    /* functions, sorted */
    uint32_t *fl = xmalloc(nfuncs * 4);
    for (int k = 0; k < nfuncs; k++) fl[k] = funcs[k].entry;
    qsort(fl, nfuncs, 4, cmp_u32);
    /* header */
    FILE *h = xfopen(outdir, "game_funcs.h");
    fprintf(h, "/* generated by tools/recomp.py -- do not edit, edit symbols/pray.sym instead */\n#pragma once\n");
    Sym *ds = xmalloc((ndsym + 1) * sizeof *ds); int nds = 0;
    for (int k = 0; k < ndsym; k++) if (dsym_at(dsym[k].addr) == &dsym[k]) ds[nds++] = dsym[k];   /* dict: last wins */
    qsort(ds, nds, sizeof *ds, cmp_sym);
    for (int k = 0; k < nds; k++) {
        if (ds[k].cmt[0]) fprintf(h, "#define A_%s A(0x%05x)  /* %s */\n", ds[k].name, ds[k].addr, ds[k].cmt);
        else fprintf(h, "#define A_%s A(0x%05x)\n", ds[k].name, ds[k].addr);
    }
    for (int k = 0; k < nfuncs; k++) { arena_n = 0; fprintf(h, "void %s(void);\n", fname(fl[k])); }
    {
        uint32_t ha[32]; const char *hn[32]; int nh = 0;
        for (int k = 0; k < nhook; k++) {
            int dup = 0; for (int m = 0; m < nh; m++) if (ha[m] == hook_addr[k]) dup = 1;
            if (!dup) { ha[nh] = hook_addr[k]; hn[nh] = hook_at(hook_addr[k]); nh++; }
        }
        for (int a = 0; a < nh; a++) for (int b = a + 1; b < nh; b++) if (ha[b] < ha[a]) { uint32_t t = ha[a]; ha[a] = ha[b]; ha[b] = t; const char *s = hn[a]; hn[a] = hn[b]; hn[b] = s; }
        for (int k = 0; k < nh; k++) fprintf(h, "void hook_%s(void);\nvoid hook_%s_exit(void);\n", hn[k], hn[k]);
    }
    fclose(h);
    /* game_00.c .. game_15.c */
    const int NFILES = 16;
    int chunk = (nfuncs + NFILES - 1) / NFILES, nfile = 0;
    for (int k = 0; k < chunk * NFILES; k += chunk) {
        char nm[32]; snprintf(nm, sizeof nm, "game_%02d.c", nfile);
        FILE *o = xfopen(outdir, nm);
        fprintf(o, "/* generated by tools/recomp.py from PRAY.EXE */\n#include \"cpu.h\"\n#include \"game_funcs.h\"\n\n");
        for (int q = k; q < k + chunk && q < nfuncs; q++) {
            uint32_t e = fl[q];
            Sym *s = fsym_at(e);
            arena_n = 0;
            if (s && s->hle) { fprintf(o, "/* g_%s (0x%05x) is implemented natively in runtime/hle.c */\n\n", s->name, e); continue; }
            gen_setup(e);
            gen();
            const char *nmf = fname(e);
            if (s && s->cmt[0]) fprintf(o, "/* %s */\n", s->cmt);
            fprintf(o, "void %s(void) /* 0x%05x */\n{\n    FN_ENTER(0x%05x);\n", nmf, e, e);
            const char *hk = hook_at(e);
            if (hk) fprintf(o, "    hook_%s();   /* native observer, see symbols/pray.sym */\n", hk);
            for (int l = 0; l < G.nout; l++) { if (l) fputc('\n', o); fputs(G.out[l], o); }
            fputs("\n}\n\n", o);
            gen_free();
        }
        fclose(o);
        nfile++;
    }
    /* dispatch */
    FILE *d = xfopen(outdir, "game_dispatch.c");
    fprintf(d, "/* generated */\n#include \"cpu.h\"\n#include \"game_funcs.h\"\n\nconst dispatch_entry_t game_dispatch[] = {\n");
    for (int k = 0; k < nfuncs; k++) { arena_n = 0; fprintf(d, "    { A(0x%05x), %s },\n", fl[k], fname(fl[k])); }
    fprintf(d, "};\nconst int game_dispatch_count = %d;\n", nfuncs);
    fprintf(d, "const uint32_t game_entry = A(0x%05x);\nconst uint32_t game_stack = A(0x%05x);\n", le_entry, le_stack);
    fclose(d);
    report("functions %d files %d", nfuncs, nfile);
    return nfuncs;
}

#ifndef PFD_RECOMP_LIB
int main(int argc, char **argv)
{
    if (argc < 4) { fprintf(stderr, "usage: recomp <PRAY.EXE> <outdir> <symbols dir>\n"); return 2; }
    char err[512];
    if (!pfd_recomp(argv[1], argv[2], argv[3], NULL, err, sizeof err)) { fprintf(stderr, "recomp: %s\n", err); return 1; }
    return 0;
}
#endif
