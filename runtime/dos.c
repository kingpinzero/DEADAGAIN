/* dos.c - DOS (int 21h), DOS/4GW + DPMI (int 31h) and MSCDEX (int 2Fh) emulation. */
#include "runtime.h"
#include "iso9660.h"
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>
#include <time.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#else
#include <dirent.h>
#include <unistd.h>
#endif

char game_dir[1024];
typedef struct { FILE *f; int iso; iso_entry_t e; uint32_t pos; char path[1100]; const uint8_t *vdata; uint32_t vsize; } handle_t;
static handle_t H[64];
#define handles_f(h) (H[h].f)
static uint32_t dta = LIN_DTA_DEF;
static int cur_drive = 2;   /* 0 = A: ... 2 = C: (game folder), 3 = D: (CD) */
static uint32_t heap_top = LIN_HEAP;
static uint32_t dosmem_top = LIN_DOSMEM;

static void clc(void) { set_flags_word(get_eflags() & ~1u); }
static void stc(void) { set_flags_word(get_eflags() | 1u); }
static void dos_err(int code) { AX = (uint16_t)code; stc(); }

static void rdstr(uint32_t a, char *buf, int n)
{
    int i = 0;
    for (; i < n - 1; i++) { buf[i] = (char)RD8(a + i); if (!buf[i]) break; }
    buf[i] = 0;
}

/* --------------------------------------------------------- path mapping */
static int ci_find(const char *dir, const char *name, char *out, int outn)
{
#ifdef _WIN32
    snprintf(out, outn, "%s/%s", dir, name);
    struct stat st; return stat(out, &st) == 0;
#else
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *e; int ok = 0;
    while ((e = readdir(d))) {
        if (!strcasecmp(e->d_name, name)) { snprintf(out, outn, "%s/%s", dir, e->d_name); ok = 1; break; }
    }
    closedir(d);
    if (!ok) snprintf(out, outn, "%s/%s", dir, name);
    return ok;
#endif
}

/* Map a DOS path to a host path inside the game folder.  Every drive maps to
 * the game folder (the CD-ROM included: the installed game has all data). */
static void map_path(const char *dos, char *out, int outn)
{
    char p[512]; strncpy(p, dos, sizeof p - 1); p[sizeof p - 1] = 0;
    char *s = p;
    if (s[0] && s[1] == ':') s += 2;
    for (char *c = s; *c; c++) if (*c == '\\') *c = '/';
    while (*s == '/') s++;
    /* walk components case-insensitively; if a directory is missing (e.g. the
     * CD's own folder layout) fall back to the basename in the game folder */
    char cur[1024]; strncpy(cur, game_dir, sizeof cur);
    char *tok = s, *slash;
    while ((slash = strchr(tok, '/'))) {
        *slash = 0;
        char nx[1024];
        if (!strcmp(tok, ".") || !*tok) { tok = slash + 1; continue; }
        if (ci_find(cur, tok, nx, sizeof nx)) strncpy(cur, nx, sizeof cur);
        tok = slash + 1;
    }
    if (!ci_find(cur, tok, out, outn)) {
        char alt[1024];
        if (ci_find(game_dir, tok, alt, sizeof alt)) { strncpy(out, alt, outn); return; }
    }
}

static int new_handle(FILE *f)
{
    for (int i = 5; i < 64; i++) if (!H[i].f && !H[i].iso && !H[i].vdata) { H[i].f = f; H[i].iso = 0; H[i].pos = 0; return i; }
    return -1;
}
static int new_iso_handle(const iso_entry_t *e)
{
    for (int i = 5; i < 64; i++) if (!H[i].f && !H[i].iso && !H[i].vdata) { H[i].f = 0; H[i].iso = 1; H[i].e = *e; H[i].pos = 0; return i; }
    return -1;
}
/* SOUND.CFG is served with "no digital device" until the HMI SOS layer is
 * emulated: the game then skips loading HMIDRV.386 (x86 code that cannot be
 * recompiled ahead of time). CD music does not depend on it. */
static const uint8_t no_sound_cfg[16];
static int virtual_file(const char *path)
{
    const char *b = strrchr(path, '\\'); b = b ? b + 1 : path;
    if (b[0] && b[1] == ':') b += 2;
    if (!strcasecmp(b, "SOUND.CFG") && getenv("PFD_VIRTUAL_SOUNDCFG")) {
        for (int i = 5; i < 64; i++) if (!H[i].f && !H[i].iso && !H[i].vdata) {
            H[i].vdata = no_sound_cfg; H[i].vsize = sizeof no_sound_cfg; H[i].pos = 0; return i; }
    }
    return -1;
}

static int is_cd_path(const char *p)
{
    if (!iso_ok) return 0;
    if (p[0] && p[1] == ':') return p[0] == 'D' || p[0] == 'd';
    return cur_drive == 3;
}

/* -------------------------------------------------------- find first/next */
typedef struct { char pattern[64]; char dir[1024]; int index; int iso; iso_entry_t isodir; } find_t;
static find_t finder;
static int wild_match(const char *pat, const char *name);
static int iso_match(const char *name) { return wild_match(finder.pattern, name); }
static int iso_find_next(void)
{
    iso_entry_t e;
    while (iso_dir_entry(&finder.isodir, finder.index++, iso_match, &e)) {
        char nm[13] = { 0 }; snprintf(nm, 13, "%s", e.name);
        WR8(dta + 0x15, e.dir ? 0x10 : 0x20); WR16(dta + 0x16, 0); WR16(dta + 0x18, 0x2121);
        WR32(dta + 0x1a, e.size);
        for (int k = 0; k < 13; k++) WR8(dta + 0x1e + k, (uint8_t)nm[k]);
        return 1;
    }
    return 0;
}

static int wild_match(const char *pat, const char *name)
{
    /* DOS 8.3 wildcard semantics, case-insensitive */
    char pb[2][16], nb[2][16];
    for (int k = 0; k < 2; k++) {
        const char *src = k ? name : pat; char (*dst)[16] = k ? nb : pb;
        const char *dot = strrchr(src, '.');
        int bl = dot ? (int)(dot - src) : (int)strlen(src);
        snprintf(dst[0], 16, "%.*s", bl > 15 ? 15 : bl, src);
        snprintf(dst[1], 16, "%s", dot ? dot + 1 : "");
    }
    for (int part = 0; part < 2; part++) {
        const char *p = pb[part], *n = nb[part];
        for (;;) {
            if (*p == '*') break;
            if (!*p) { if (*n) return 0; break; }
            if (*p != '?' && toupper((unsigned char)*p) != toupper((unsigned char)*n)) return 0;
            p++; if (*n) n++;
        }
    }
    return 1;
}

static int find_next(void)
{
#ifdef _WIN32
    char spec[1100]; snprintf(spec, sizeof spec, "%s/*", finder.dir);
    struct _finddata_t fd; intptr_t h = _findfirst(spec, &fd);
    if (h == -1) return 0;
    int idx = 0, found = 0;
    do {
        if (fd.attrib & _A_SUBDIR) continue;
        if (!wild_match(finder.pattern, fd.name)) continue;
        if (idx++ < finder.index) continue;
        finder.index++;
        char nm[13]; snprintf(nm, 13, "%s", fd.name);
        for (char *c = nm; *c; c++) *c = (char)toupper((unsigned char)*c);
        WR8(dta + 0x15, 0x20); WR16(dta + 0x16, 0); WR16(dta + 0x18, 0x2121);
        WR32(dta + 0x1a, (uint32_t)fd.size);
        for (int i = 0; i < 13; i++) WR8(dta + 0x1e + i, (uint8_t)nm[i]);
        found = 1; break;
    } while (_findnext(h, &fd) == 0);
    _findclose(h);
    return found;
#else
    DIR *d = opendir(finder.dir);
    if (!d) return 0;
    struct dirent *e; int idx = 0, found = 0;
    /* stable order: collect & sort names */
    char names[512][64]; int n = 0;
    while ((e = readdir(d)) && n < 512) {
        if (e->d_name[0] == '.') continue;
        if (strlen(e->d_name) > 12) continue;
        if (!wild_match(finder.pattern, e->d_name)) continue;
        snprintf(names[n++], 64, "%s", e->d_name);
    }
    closedir(d);
    qsort(names, n, 64, (int (*)(const void *, const void *))strcasecmp);
    for (int i = 0; i < n; i++) {
        if (idx++ < finder.index) continue;
        finder.index++;
        char full[1200]; snprintf(full, sizeof full, "%s/%s", finder.dir, names[i]);
        struct stat st; if (stat(full, &st)) continue;
        if (S_ISDIR(st.st_mode)) continue;
        char nm[13] = {0}; snprintf(nm, 13, "%s", names[i]);
        for (char *c = nm; *c; c++) *c = (char)toupper((unsigned char)*c);
        WR8(dta + 0x15, 0x20); WR16(dta + 0x16, 0); WR16(dta + 0x18, 0x2121);
        WR32(dta + 0x1a, (uint32_t)st.st_size);
        for (int k = 0; k < 13; k++) WR8(dta + 0x1e + k, (uint8_t)nm[k]);
        found = 1; break;
    }
    return found;
#endif
}

/* ------------------------------------------------------------- int 21h */
static uint32_t dosptr(uint32_t off) { return SB[DS] + off; }

void dos_int21(void)
{
    char path[512], host[1100];
    uint8_t ah = AH;
    TRACE("int21 ax=%04x bx=%04x cx=%04x edx=%08x\n", AX, BX, CX, EDX);
    switch (ah) {
    case 0x02: putchar(DL); clc(); return;
    case 0x06: if (DL == 0xff) { set_flags_word(get_eflags() | 0x40); AL = 0; } else putchar(DL); return;
    case 0x07: case 0x08: AL = 13; return;
    case 0x09: { uint32_t a = dosptr(EDX); while (RD8(a) != '$') putchar(RD8(a++)); return; }
    case 0x0b: AL = 0; return;
    case 0x0c: AL = 0; return;
    case 0x0e: if (DL == 2 || (DL == 3 && iso_ok)) cur_drive = DL; AL = 26; return;
    case 0x19: AL = (uint8_t)cur_drive; return;
    case 0x1a: dta = dosptr(EDX); return;
    case 0x25: irq_vec[AL] = EDX; irq_sel[AL] = SEG[DS]; TRACE("set vector %02x -> %08x\n", AL, EDX); return;
    case 0x35: EBX = irq_vec[AL] ? irq_vec[AL] : 0x7000 + AL; set_seg(ES, SEL_CODE); return;
    case 0x2a: { time_t t = time(0); struct tm *tm = localtime(&t);
                 CX = (uint16_t)(tm->tm_year + 1900); DH = (uint8_t)(tm->tm_mon + 1); DL = (uint8_t)tm->tm_mday; AL = (uint8_t)tm->tm_wday; return; }
    case 0x2c: { time_t t = time(0); struct tm *tm = localtime(&t); uint64_t us = plat_ticks_us();
                 CH = (uint8_t)tm->tm_hour; CL = (uint8_t)tm->tm_min; DH = (uint8_t)tm->tm_sec; DL = (uint8_t)((us / 10000) % 100); return; }
    case 0x2f: EBX = dta; set_seg(ES, SEL_DATA); return;
    case 0x30: EAX = 0x0006; EBX = 0; ECX = 0; return;  /* DOS 6.0 */
    case 0x3b: clc(); return;
    case 0x47: WR8(dosptr(ESI), 0); clc(); return;      /* cwd = root of C: (the game folder) */
    case 0x3c: case 0x5b: {
        rdstr(dosptr(EDX), path, sizeof path); map_path(path, host, sizeof host);
        FILE *f = fopen(host, "wb+");
        TRACE("create %s -> %s %s\n", path, host, f ? "ok" : "FAIL");
        if (!f) { dos_err(3); return; }
        int h = new_handle(f); EAX = h; clc(); return;
    }
    case 0x3d: {
        rdstr(dosptr(EDX), path, sizeof path);
        { int vh = virtual_file(path); if (vh >= 0) { TRACE("open \"%s\" -> virtual\n", path); EAX = vh; clc(); return; } }
        if (is_cd_path(path)) {
            iso_entry_t e;
            if (iso_lookup(path, &e) && !e.dir) { int h = new_iso_handle(&e); TRACE("open \"%s\" -> CD lba %u size %u\n", path, e.lba, e.size); EAX = h; clc(); return; }
            TRACE("open \"%s\" -> not on CD\n", path); dos_err(2); return;
        }
        map_path(path, host, sizeof host);
        {   /* the game's texts in another language (lang.c) */
            int lang_ins(const char *, const char *, const uint8_t **, uint32_t *);
            int patch11_file(const char *, const uint8_t **, uint32_t *);
            void patch11_fix_names(void);
            const uint8_t *vd; uint32_t vs;
            patch11_fix_names();
            if ((AL & 3) == 0 && (lang_ins(path, host, &vd, &vs) || patch11_file(path, &vd, &vs)))
                for (int i = 5; i < 64; i++) if (!H[i].f && !H[i].iso && !H[i].vdata) {
                    H[i].vdata = vd; H[i].vsize = vs; H[i].pos = 0;
                    TRACE("open \"%s\" -> translated\n", path); EAX = i; clc(); return; }
        }
        const char *mode = (AL & 3) == 0 ? "rb" : "rb+";
        FILE *f = fopen(host, mode);
        if (!f && (AL & 3)) f = fopen(host, "rb");
        TRACE("open \"%s\" -> %s %s\n", path, host, f ? "ok" : "FAIL");
        if (!f) { dos_err(2); return; }
        int h = new_handle(f); snprintf(H[h].path, sizeof H[h].path, "%s", host); EAX = h; clc(); return;
    }
    case 0x3e:
        if (BX >= 5 && BX < 64) { if (H[BX].f) fclose(H[BX].f); H[BX].f = 0; H[BX].iso = 0; H[BX].vdata = 0; }
        clc(); return;
    case 0x3f: {
        if (BX == 0) { EAX = 0; clc(); return; }
        uint32_t dst = dosptr(EDX), n = ECX, got = 0;
        if (BX < 64 && H[BX].vdata) {
            while (got < n && H[BX].pos < H[BX].vsize) WR8(dst + got++, H[BX].vdata[H[BX].pos++]);
            EAX = got; clc(); return;
        }
        if (BX < 64 && H[BX].iso) {
            uint8_t buf[16384];
            while (got < n) {
                uint32_t want = n - got > sizeof buf ? sizeof buf : n - got;
                uint32_t r = iso_pread(&H[BX].e, H[BX].pos, buf, want);
                for (uint32_t k = 0; k < r; k++) WR8(dst + got + k, buf[k]);
                got += r; H[BX].pos += r;
                if (r < want) break;
            }
            EAX = got; clc(); return;
        }
        FILE *f = BX < 64 ? H[BX].f : 0;
        if (!f) { dos_err(6); return; }
        uint8_t buf[16384];
        while (got < n) {
            size_t want = n - got > sizeof buf ? sizeof buf : n - got;
            size_t r = fread(buf, 1, want, f);
            for (size_t k = 0; k < r; k++) WR8(dst + got + k, buf[k]);
            got += (uint32_t)r;
            if (r < want) break;
        }
        EAX = got; clc(); return;
    }
    case 0x40: {
        uint32_t src = dosptr(EDX), n = ECX;
        if (BX == 1 || BX == 2) { for (uint32_t k = 0; k < n; k++) fputc(RD8(src + k), BX == 1 ? stdout : stderr); EAX = n; clc(); return; }
        FILE *f = BX < 64 ? H[BX].f : 0;
        if (!f) { dos_err(6); return; }
        if (n == 0) { fflush(f); EAX = 0; clc(); return; }  /* truncate: ignore */
        for (uint32_t k = 0; k < n; k++) fputc(RD8(src + k), f);
        fflush(f);
        EAX = n; clc(); return;
    }
    case 0x41: rdstr(dosptr(EDX), path, sizeof path); map_path(path, host, sizeof host); remove(host); clc(); return;
    case 0x42: {
        if (BX < 3) { AX = 0; DX = 0; clc(); return; }
        long off = (long)(int32_t)(((uint32_t)CX << 16) | DX);
        if (BX < 64 && H[BX].vdata) { long np = AL == 0 ? off : AL == 1 ? (long)H[BX].pos + off : (long)H[BX].vsize + off;
            H[BX].pos = np < 0 ? 0 : (uint32_t)np; DX = (uint16_t)(H[BX].pos >> 16); AX = (uint16_t)H[BX].pos; clc(); return; }
        if (BX < 64 && H[BX].iso) {
            long np = AL == 0 ? off : AL == 1 ? (long)H[BX].pos + off : (long)H[BX].e.size + off;
            if (np < 0) np = 0;
            H[BX].pos = (uint32_t)np; DX = (uint16_t)(np >> 16); AX = (uint16_t)np; clc(); return;
        }
        FILE *f = BX < 64 ? H[BX].f : 0;
        if (!f) { dos_err(6); return; }
        fseek(f, off, AL == 0 ? SEEK_SET : AL == 1 ? SEEK_CUR : SEEK_END);
        long p = ftell(f); DX = (uint16_t)(p >> 16); AX = (uint16_t)p; clc(); return;
    }
    case 0x43: {
        rdstr(dosptr(EDX), path, sizeof path); map_path(path, host, sizeof host);
        struct stat st;
        if (stat(host, &st)) { dos_err(2); return; }
        CX = S_ISDIR(st.st_mode) ? 0x10 : 0x20; clc(); return;
    }
    case 0x44:
        if (AL == 0) { DX = BX < 3 ? 0x80d3 : 0x0002; clc(); return; }
        if (AL == 8) { AX = 1; clc(); return; }
        if (AL == 9) { DX = 0; clc(); return; }
        clc(); return;
    case 0x48: {
        uint32_t paras = BX;
        uint32_t seg = dos_alloc_paras(paras);
        if (!seg) { dos_err(8); BX = 0; return; }
        EAX = seg << 4; clc(); return;
    }
    case 0x49: clc(); return;
    case 0x4a: clc(); return;
    case 0x4c: { void rt_dump_trace(void); rt_dump_trace(); } fprintf(stderr, "program exit code %d\n", AL); plat_quit(); exit(AL);
    case 0x4e: {
        rdstr(dosptr(EDX), path, sizeof path);
        char tmp[512]; strcpy(tmp, path);
        for (char *c = tmp; *c; c++) if (*c == '\\') *c = '/';
        char *slash = strrchr(tmp, '/');
        const char *pat = slash ? slash + 1 : (tmp[1] == ':' ? tmp + 2 : tmp);
        snprintf(finder.pattern, sizeof finder.pattern, "%s", pat);
        if (slash) { *slash = 0; map_path(tmp, finder.dir, sizeof finder.dir); }
        else strcpy(finder.dir, game_dir);
        finder.index = 0; finder.iso = 0;
        if (is_cd_path(path)) {
            char d[512]; snprintf(d, sizeof d, "%s", path);
            char *sl = strrchr(d, '\\'); if (sl) *sl = 0; else if (d[1] == ':') d[2] = 0; else d[0] = 0;
            finder.iso = 1;
            if (!iso_lookup(d, &finder.isodir)) { dos_err(3); return; }
            TRACE("findfirst \"%s\" on CD\n", path);
            if (iso_find_next()) { EAX = 0; clc(); } else dos_err(18);
            return;
        }
        TRACE("findfirst \"%s\" -> %s in %s\n", path, finder.pattern, finder.dir);
        if (find_next()) { EAX = 0; clc(); } else dos_err(18);
        return;
    }
    case 0x4f: if (finder.iso ? iso_find_next() : find_next()) { EAX = 0; clc(); } else dos_err(18); return;
    case 0x56: {
        char p2[512], h2[1100];
        rdstr(dosptr(EDX), path, sizeof path); rdstr(SB[ES] + EDI, p2, sizeof p2);
        map_path(path, host, sizeof host); map_path(p2, h2, sizeof h2);
        if (rename(host, h2)) dos_err(5); else clc(); return;
    }
    case 0x57: if (AL == 0) { CX = 0; DX = 0x2121; } clc(); return;
    case 0x62: EBX = SEL_PSP; return;
    case 0xff:
        if (AL == 0x00 && DX == 0x78) { AL = 1; return; }  /* DOS/4G API check: present */
        AL = 0; return;
    }
    rt_fatal("int 21h ah=%02x al=%02x not implemented", AH, AL);
}

/* debugging aid for tools/difftest.py: dump open handles */
void dos_dump_handles(const char *path)
{
    FILE *o = fopen(path, "w"); if (!o) return;
    for (int i = 5; i < 64; i++) {
        if (H[i].iso) fprintf(o, "%d iso %u %u %u\n", i, H[i].e.lba, H[i].e.size, H[i].pos);
        else if (H[i].f) fprintf(o, "%d fd %ld %s\n", i, ftell(H[i].f), H[i].path);
    }
    fclose(o);
}

uint32_t dos_alloc_paras(uint32_t paras)
{
    uint32_t a = (dosmem_top + 15) & ~15u;
    if (a + paras * 16 > LIN_DOSMEM_END) return 0;
    dosmem_top = a + paras * 16;
    memset(MEM + a, 0, paras * 16);
    return a >> 4;
}

/* ---------------------------------------------------------- int 31h DPMI */
typedef struct { uint32_t base, size; int used; } memblk_t;
static memblk_t blocks[256];

void dpmi_int31(void)
{
    uint16_t ax = AX;
    TRACE("DPMI %04x bx=%04x cx=%04x dx=%04x\n", ax, BX, CX, DX);
    switch (ax) {
    case 0x0000: { uint16_t s = sel_alloc(0, 0); for (int i = 1; i < CX; i++) sel_alloc(0, 0); AX = s; clc(); return; }
    case 0x0001: clc(); return;
    case 0x0002: { uint16_t s = sel_alloc((uint32_t)BX << 4, 0xffff); AX = s; clc(); return; }
    case 0x0003: AX = 8; clc(); return;
    case 0x0006: { uint32_t b = sel_base(BX); CX = (uint16_t)(b >> 16); DX = (uint16_t)b; clc(); return; }
    case 0x0007: sel_set_base(BX, ((uint32_t)CX << 16) | DX); for (int s = 0; s < 6; s++) if (SEG[s] == BX) SB[s] = sel_base(BX); clc(); return;
    case 0x0008: sel_set_limit(BX, ((uint32_t)CX << 16) | DX); clc(); return;
    case 0x0009: clc(); return;
    case 0x000a: AX = sel_alloc(sel_base(BX), sel_limit(BX)); clc(); return;
    case 0x000b: { uint32_t b = sel_base(BX), l = sel_limit(BX), d = SB[ES] + EDI;
        uint32_t lim = l > 0xfffff ? l >> 12 : l;
        WR16(d, (uint16_t)lim); WR16(d + 2, (uint16_t)b); WR8(d + 4, (uint8_t)(b >> 16));
        WR8(d + 5, 0xf2); WR8(d + 6, (uint8_t)(((lim >> 16) & 0xf) | 0x40 | (l > 0xfffff ? 0x80 : 0))); WR8(d + 7, (uint8_t)(b >> 24));
        clc(); return; }
    case 0x000c: { uint32_t d = SB[ES] + EDI;
        uint32_t b = RD16(d + 2) | RD8(d + 4) << 16 | (uint32_t)RD8(d + 7) << 24;
        uint32_t l = RD16(d) | (RD8(d + 6) & 0xf) << 16; if (RD8(d + 6) & 0x80) l = (l << 12) | 0xfff;
        sel_set_base(BX, b); sel_set_limit(BX, l); clc(); return; }
    case 0x0100: {
        uint32_t seg = dos_alloc_paras(BX);
        if (!seg) { AX = 8; BX = 0; stc(); return; }
        AX = (uint16_t)seg; DX = sel_alloc(seg << 4, BX * 16 - 1); clc(); return;
    }
    case 0x0101: clc(); return;
    case 0x0102: clc(); return;
    case 0x0200: CX = 0xf000; DX = (uint16_t)(0x1000 + BL * 4); clc(); return;
    case 0x0201: clc(); return;
    case 0x0202: CX = SEL_CODE; EDX = 0x7000 + 0x80 + BL; clc(); return;
    case 0x0203: clc(); return;
    case 0x0204: CX = irq_vec[BL] ? irq_sel[BL] : SEL_CODE; EDX = irq_vec[BL] ? irq_vec[BL] : 0x7000 + BL; clc(); return;
    case 0x0205:
        TRACE("set PM vector %02x -> %04x:%08x\n", BL, CX, EDX);
        if (EDX >= 0x7000 && EDX < 0x7100) irq_vec[BL] = 0; else { irq_vec[BL] = EDX; irq_sel[BL] = CX; }
        clc(); return;
    case 0x0300: case 0x0301: case 0x0302:
        realmode_int(ax == 0x0300 ? BL : -1, SB[ES] + EDI); clc(); return;
    case 0x0303: CX = 0xf000; DX = 0x2000; clc(); return;
    case 0x0304: clc(); return;
    case 0x0400: AX = 0x005a; BX = 0x0005; CL = 4; DX = 0x0870; clc(); return;
    case 0x0500: { uint32_t d = SB[ES] + EDI;
        for (int i = 0; i < 48; i += 4) WR32(d + i, 0xffffffff);
        uint32_t free_b = MEM_SIZE - heap_top;
        WR32(d, free_b); WR32(d + 4, free_b / 4096); WR32(d + 8, free_b / 4096);
        WR32(d + 0x14, MEM_SIZE / 4096); WR32(d + 0x18, free_b / 4096); WR32(d + 0x20, 0);
        clc(); return; }
    case 0x0501: {
        uint32_t size = ((uint32_t)BX << 16) | CX;
        uint32_t a = (heap_top + 0xfff) & ~0xfffu;
        if (a + size > MEM_SIZE) { AX = 0x8013; stc(); return; }
        heap_top = a + size;
        int h = 1; while (h < 256 && blocks[h].used) h++;
        blocks[h] = (memblk_t){ a, size, 1 };
        BX = (uint16_t)(a >> 16); CX = (uint16_t)a; SI = 0; DI = (uint16_t)h;
        TRACE("  alloc %u bytes at %08x\n", size, a);
        clc(); return;
    }
    case 0x0502: clc(); return;
    case 0x0503: {
        uint32_t size = ((uint32_t)BX << 16) | CX, h = DI;
        uint32_t a = (heap_top + 0xfff) & ~0xfffu;
        if (a + size > MEM_SIZE) { AX = 0x8013; stc(); return; }
        if (h < 256 && blocks[h].used) memmove(MEM + a, MEM + blocks[h].base, blocks[h].size < size ? blocks[h].size : size);
        heap_top = a + size;
        if (h < 256) blocks[h] = (memblk_t){ a, size, 1 };
        BX = (uint16_t)(a >> 16); CX = (uint16_t)a; clc(); return;
    }
    case 0x0600: case 0x0601: case 0x0602: case 0x0603: clc(); return;
    case 0x0604: BX = 0; CX = 4096; clc(); return;
    case 0x0800: {   /* physical address mapping (linear frame buffer) */
        uint32_t phys = ((uint32_t)BX << 16) | CX;
        TRACE("  map physical %08x\n", phys);
        uint32_t lin = phys == 0xe0000000u ? 0x03000000u : phys;  /* LFB lives at 48 MB in guest memory */
        BX = (uint16_t)(lin >> 16); CX = (uint16_t)lin; clc(); return;
    }
    case 0x0801: clc(); return;
    case 0x0900: AL = (uint8_t)IFLAG; IFLAG = 0; clc(); return;
    case 0x0901: AL = (uint8_t)IFLAG; IFLAG = 1; clc(); return;
    case 0x0902: AL = (uint8_t)IFLAG; clc(); return;
    case 0x0a00: stc(); return;
    case 0x0e00: AX = 0x4d; clc(); return;
    case 0x0e01: clc(); return;
    }
    rt_fatal("DPMI function %04x not implemented", ax);
}

/* ------------------------------------------- real-mode interrupt emulation */
#define RM_EDI 0x00
#define RM_ESI 0x04
#define RM_EBP 0x08
#define RM_EBX 0x10
#define RM_EDX 0x14
#define RM_ECX 0x18
#define RM_EAX 0x1c
#define RM_FLAGS 0x20
#define RM_ES 0x22
#define RM_DS 0x24

static void mscdex(uint32_t rm);

void realmode_int(int n, uint32_t rm)
{
    uint16_t ax = RD16(rm + RM_EAX);
    TRACE("RM int %02x ax=%04x bx=%04x cx=%04x es=%04x\n", n, ax, RD16(rm + RM_EBX), RD16(rm + RM_ECX), RD16(rm + RM_ES));
    WR16(rm + RM_FLAGS, RD16(rm + RM_FLAGS) & ~1);
    switch (n) {
    case 0x10: video_realmode_int10(rm); return;
    case 0x2f: mscdex(rm); return;
    case 0x33: WR16(rm + RM_EAX, 0); return;
    case 0x21:
        if ((ax >> 8) == 0x44) { WR16(rm + RM_FLAGS, RD16(rm + RM_FLAGS) | 1); return; }
        break;
    }
    if (n < 0) { TRACE("real-mode far call ignored\n"); return; }
    fprintf(stderr, "warning: real-mode int %02x ax=%04x ignored\n", n, ax);
    WR16(rm + RM_FLAGS, RD16(rm + RM_FLAGS) | 1);
}

/* -------------------------------------------------------- MSCDEX / CD-ROM */
static uint32_t rm_ptr(uint32_t segoff) { return ((segoff >> 16) << 4) + (segoff & 0xffff); }
static void lba_to_msf(uint32_t lba, uint8_t *m, uint8_t *s, uint8_t *f)
{ lba += 150; *m = (uint8_t)(lba / 4500); *s = (uint8_t)((lba / 75) % 60); *f = (uint8_t)(lba % 75); }
static uint32_t redbook(uint32_t lba) { uint8_t m, s, f; lba_to_msf(lba, &m, &s, &f); return f | s << 8 | (uint32_t)m << 16; }
static uint32_t paused_pos, play_end;
static int paused;

static void cd_request(uint32_t req)
{
    uint8_t cmd = RD8(req + 2);
    uint16_t status = 0x0100;
    switch (cmd) {
    case 0x03: {  /* IOCTL input */
        uint32_t cb = rm_ptr(RD32(req + 0x0e));
        uint8_t fn = RD8(cb);
        int first, last; cd_tracks(&first, &last);
        switch (fn) {
        case 0x00: WR32(cb + 1, 0xf0000000); break;
        case 0x01: { uint32_t p = cd_position(); WR8(cb + 1, RD8(cb + 1)); WR32(cb + 2, RD8(cb + 1) ? redbook(p) : p); break; }
        case 0x04: for (int i = 0; i < 4; i++) { WR8(cb + 1 + i * 2, (uint8_t)i); WR8(cb + 2 + i * 2, 0xff); } break;
        case 0x06: WR32(cb + 1, 0x00000390 | (cd_playing() ? 0 : 0)); break;
        case 0x07: WR16(cb + 2, 2048); break;
        case 0x08: WR32(cb + 1, cd_leadout()); break;
        case 0x09: WR8(cb + 1, 1); break;
        case 0x0a: WR8(cb + 1, (uint8_t)first); WR8(cb + 2, (uint8_t)last); WR32(cb + 3, redbook(cd_leadout())); break;
        case 0x0b: { int t = RD8(cb + 1); WR32(cb + 2, redbook(cd_track_start(t))); WR8(cb + 6, cd_track_is_audio(t) ? 0x01 : 0x41); break; }
        case 0x0c: {
            uint32_t p = cd_position(); int t = first;
            for (int k = first; k <= last; k++) if (cd_track_start(k) <= p) t = k;
            uint8_t m, s, f; uint32_t rel = p - cd_track_start(t);
            WR8(cb + 1, cd_track_is_audio(t) ? 0x01 : 0x41); WR8(cb + 2, (uint8_t)(((t / 10) << 4) | (t % 10))); WR8(cb + 3, 1);
            rel += 0; m = (uint8_t)(rel / 4500); s = (uint8_t)((rel / 75) % 60); f = (uint8_t)(rel % 75);
            WR8(cb + 4, m); WR8(cb + 5, s); WR8(cb + 6, f); WR8(cb + 7, 0);
            lba_to_msf(p, &m, &s, &f); WR8(cb + 8, m); WR8(cb + 9, s); WR8(cb + 10, f);
            break; }
        case 0x0f: WR16(cb + 1, paused ? 1 : 0); WR32(cb + 3, redbook(paused_pos)); WR32(cb + 7, redbook(play_end)); break;
        default: TRACE("MSCDEX ioctl in %02x\n", fn);
        }
        break;
    }
    case 0x0c: break;  /* IOCTL output: eject/lock/volume - ignore */
    case 0x0d: case 0x0e: break;
    case 0x84: {
        uint32_t start = RD32(req + 0x0e), n = RD32(req + 0x12);
        if (RD8(req + 0x0d) == 1) { start = ((start >> 16) & 0xff) * 4500 + ((start >> 8) & 0xff) * 75 + (start & 0xff) - 150; }
        TRACE("CD play lba %u len %u\n", start, n);
        cd_play(start, n); paused = 0; play_end = start + n;
        break;
    }
    case 0x85: if (cd_playing()) { paused_pos = cd_position(); paused = 1; cd_stop(); } else paused = 0; break;
    case 0x88: if (paused) { cd_resume(); paused = 0; } break;
    case 0x80: case 0x82: case 0x83: break;
    default: TRACE("MSCDEX request %02x\n", cmd);
    }
    if (cd_playing()) status |= 0x0200;
    WR16(req + 3, status);
}

static void mscdex(uint32_t rm)
{
    uint16_t ax = RD16(rm + RM_EAX);
    switch (ax) {
    case 0x1500: WR16(rm + RM_EBX, 1); WR16(rm + RM_ECX, 3); return;   /* one drive, D: */
    case 0x150b: WR16(rm + RM_EAX, RD16(rm + RM_ECX) == 3 ? 0x5ad8 : 0); WR16(rm + RM_EBX, 0xadad); return;
    case 0x150c: WR16(rm + RM_EBX, 0x020a); return;
    case 0x150d: WR8(rm_ptr(RD16(rm + RM_ES) << 16 | RD16(rm + RM_EBX)), 3); return;
    case 0x1510: cd_request((RD16(rm + RM_ES) << 4) + RD16(rm + RM_EBX)); return;
    }
    if ((ax >> 8) == 0x15) { TRACE("MSCDEX %04x\n", ax); return; }
    TRACE("int 2f ax=%04x\n", ax);
}

void dos_int2f(void)
{
    if (AX == 0x1687) { AX = 1; return; }    /* no DPMI host to switch into: we are already in PM */
    TRACE("PM int 2f ax=%04x\n", AX);
    if (AH == 0x15) { BX = 1; CX = 3; return; }
}

/* ------------------------------------------------------------------ init */
void dos_init(const char *gamedir, const char *cue)
{
    snprintf(game_dir, sizeof game_dir, "%s", gamedir);
    H[0].f = stdin; H[1].f = stdout; H[2].f = stderr;
    /* BIOS data area */
    WR16(0x410, 0x0021); WR16(0x413, 640); WR8(0x449, 3); WR16(0x44a, 80); WR16(0x44c, 0x1000);
    WR16(0x463, 0x3d4); WR8(0x484, 24); WR16(0x485, 16); WR8(0x487, 0x60); WR8(0x488, 0x09); WR8(0x489, 0x11);
    /* PSP */
    WR16(LIN_PSP, 0x20cd);
    WR16(LIN_PSP + 0x2c, SEL_ENV);
    WR8(LIN_PSP + 0x80, 0); WR8(LIN_PSP + 0x81, 0x0d);
    WR32(LIN_PSP + 0x5c, 0);
    /* environment: COMSPEC, PATH, then the program path */
    const char *env[] = { "COMSPEC=C:\\COMMAND.COM", "PATH=C:\\", "BLASTER=A220 I5 D1 H5 T6", 0 };
    uint32_t a = LIN_ENV;
    for (int i = 0; env[i]; i++) { size_t l = strlen(env[i]); memcpy(MEM + a, env[i], l + 1); a += (uint32_t)l + 1; }
    WR8(a++, 0); WR16(a, 1); a += 2;
    const char *prog = "C:\\PRAY\\PRAY.EXE"; memcpy(MEM + a, prog, strlen(prog) + 1);
    cd_init(cue);
}
