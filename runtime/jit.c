/* jit.c - the game code compiled at startup (PFD_JIT builds, the ones the
 * setup program installs).
 *
 * The released executable holds only the runtime: no code of the game. The
 * setup translates the user's PRAY.EXE into C (tools/recomp/recomp.c) and puts
 * the sources in the "game" folder next to the executable; at every start this
 * file compiles them in memory with libtcc (TinyCC, LGPL; a few tenths of a
 * second) and links them with the runtime both ways: the runtime symbols the
 * code uses (jit_syms.inc) and the four the runtime takes from it (dispatch
 * table, entry point, stack, address map). Nothing executable is written to
 * disk. */
#ifdef PFD_JIT
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "libtcc.h"

typedef void (*guest_fn)(void);
typedef struct { uint32_t addr; guest_fn fn; } dispatch_entry_t;

const dispatch_entry_t *pfd_jit_dispatch;
int pfd_jit_dispatch_count;
uint32_t pfd_jit_entry, pfd_jit_stack;
uint32_t (*pfd_jit_gv)(uint32_t);
const char *pfd_jit_version = "?";

/* runtime symbols for the generated code */
#define FN(n) extern void n(void);
#define DATA(n) extern char n[];
#include "jit_syms.inc"
#undef FN
#undef DATA
static const struct { const char *name; const void *addr; } syms[] = {
#define FN(n) { #n, (const void *)n },
#define DATA(n) { #n, (const void *)n },
#include "jit_syms.inc"
#undef FN
#undef DATA
};

static char *slurp(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)l + 1);
    if (!b) { fclose(f); return NULL; }
    *n = fread(b, 1, (size_t)l, f); b[*n] = 0; fclose(f);
    return b;
}

/* one translation unit: cpu.h, game_funcs.h and every generated file, with
   their #include "..." lines dropped (the headers are already in front) */
static char *unit; static size_t unit_n, unit_cap;
static void add(const char *s, size_t n)
{
    if (unit_n + n + 1 > unit_cap) { unit_cap = (unit_n + n + 1) * 2; unit = realloc(unit, unit_cap); }
    memcpy(unit + unit_n, s, n); unit_n += n; unit[unit_n] = 0;
}
static int add_file(const char *dir, const char *name, char *err, size_t en)
{
    char p[1200]; snprintf(p, sizeof p, "%s/%s", dir, name);
    size_t n; char *b = slurp(p, &n);
    if (!b) { snprintf(err, en, "missing %s", p); return 0; }
    char line[64]; snprintf(line, sizeof line, "\n#line 1 \"%s\"\n", name); add(line, strlen(line));
    for (char *s = b; *s;) {
        char *e = strchr(s, '\n'); size_t l = e ? (size_t)(e - s + 1) : strlen(s);
        if (!strncmp(s, "#include ", 9)) add("\n", 1);   /* headers are in front; keep line numbers */
        else add(s, l);
        s += l;
    }
    free(b);
    return 1;
}

static char tcc_err[1024];
static void on_error(void *o, const char *msg) { (void)o; if (!tcc_err[0]) snprintf(tcc_err, sizeof tcc_err, "%s", msg); fprintf(stderr, "tcc: %s\n", msg); }

/* dir: the folder with the generated sources; libdir: where libtcc1.a is */
int jit_load(const char *dir, const char *libdir, const char *cpu_h, size_t cpu_n, char *err, size_t en)
{
    unit_n = 0;
    add(cpu_h, cpu_n);
    if (!add_file(dir, "game_funcs.h", err, en)) return 0;
    char nm[32];
    for (int i = 0; i < 16; i++) { snprintf(nm, sizeof nm, "game_%02d.c", i); if (!add_file(dir, nm, err, en)) return 0; }
    if (!add_file(dir, "game_dispatch.c", err, en) || !add_file(dir, "game_version.c", err, en)) return 0;

    TCCState *s = tcc_new();
    if (!s) { snprintf(err, en, "libtcc: cannot start"); return 0; }
    tcc_set_error_func(s, NULL, on_error);
    if (libdir) tcc_set_lib_path(s, libdir);
    tcc_set_options(s, "-w");
    tcc_define_symbol(s, "PFD_JIT_GUEST", "1");
    tcc_set_output_type(s, TCC_OUTPUT_MEMORY);
    for (size_t k = 0; k < sizeof syms / sizeof *syms; k++) tcc_add_symbol(s, syms[k].name, syms[k].addr);
    tcc_add_symbol(s, "memcpy", (const void *)memcpy);
    tcc_add_symbol(s, "memset", (const void *)memset);
    tcc_add_symbol(s, "memmove", (const void *)memmove);
    tcc_err[0] = 0;
    if (tcc_compile_string(s, unit) < 0 || tcc_relocate(s) < 0) {
        snprintf(err, en, "compiling the game code: %s", tcc_err[0] ? tcc_err : "error");
        tcc_delete(s); return 0;
    }
    pfd_jit_dispatch = tcc_get_symbol(s, "game_dispatch");
    const int *cnt = tcc_get_symbol(s, "game_dispatch_count");
    const uint32_t *e = tcc_get_symbol(s, "game_entry"), *st = tcc_get_symbol(s, "game_stack");
    pfd_jit_gv = (uint32_t (*)(uint32_t))tcc_get_symbol(s, "pfd_gv");
    const char *v = tcc_get_symbol(s, "pfd_game_version");
    if (!pfd_jit_dispatch || !cnt || !e || !st || !pfd_jit_gv) { snprintf(err, en, "the game code is incomplete"); tcc_delete(s); return 0; }
    pfd_jit_dispatch_count = *cnt; pfd_jit_entry = *e; pfd_jit_stack = *st;
    if (v) pfd_jit_version = v;
    free(unit); unit = NULL; unit_cap = 0;
    /* the state stays: its memory holds the code */
    return 1;
}
#endif
