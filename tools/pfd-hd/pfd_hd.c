/* pfd_hd.c - makes the HD sprites from the sprites the game collected.
 *
 * Put this program next to PrayForDeath.exe and run it (double click):
 *   - reads dump/<fp>.idx (F1 > Remaster > Collect sprites for HD)
 *   - makes each sprite 4x larger: with Real-ESRGAN when its folder is next to
 *     the program (realesrgan-ncnn-vulkan.exe and its models: AI upscaling on
 *     the graphics card), otherwise with the built-in Scale4x
 *   - brings the result back to the sprite's own colours (the HD files keep
 *     colour indices, so the game can still fade, flash and light them)
 *   - writes hd/<fp>.png, hd/<fp>_ref.png and hd/index.txt, read by the game
 * Already made sprites are skipped (--force redoes them). Other options:
 *   --builtin        don't use Real-ESRGAN even if it is there
 *   --model NAME     Real-ESRGAN model (default realesrgan-x4plus-anime)
 *   --tile N         Real-ESRGAN tile size (default 128; smaller if the GPU resets)
 *   --dump DIR, --out DIR
 * The HD sprites come from your copy of the game: keep them for yourself. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#ifdef _WIN32
#include <direct.h>
#include <process.h>
#include <windows.h>
#define SEP "\\"
#define mkdir_(p) _mkdir(p)
#else
#include <unistd.h>
#include <sys/wait.h>
#define SEP "/"
#define mkdir_(p) mkdir(p, 0755)
#endif

#define S 4

/* everything said goes to the console and to pfd-hd-log.txt next to the program */
#include <stdarg.h>
static FILE *logfp;
static char log_path[1200];
static void say(const char *fmt, ...)
{
    va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a);
    if (logfp) { va_start(a, fmt); vfprintf(logfp, fmt, a); va_end(a); fflush(logfp); }
}
static void logonly(const char *fmt, ...)
{
    if (!logfp) return;
    va_list a; va_start(a, fmt); vfprintf(logfp, fmt, a); va_end(a); fflush(logfp);
}
static int bias = 2500;            /* preference for the Scale4x index (colour distance units) */

typedef struct { char fp[16]; int w, h, debug; uint8_t *idx, *alpha, pal[768]; } sprite_t;

static int exists(const char *p) { struct stat st; return stat(p, &st) == 0; }

static void exe_dir(char *out, size_t n, const char *argv0)
{
#ifdef _WIN32
    GetModuleFileNameA(NULL, out, (DWORD)n);
#else
    ssize_t k = readlink("/proc/self/exe", out, n - 1);
    if (k > 0) out[k] = 0; else snprintf(out, n, "%s", argv0);
#endif
    char *s = strrchr(out, '/'), *b = strrchr(out, '\\');
    if (b > s) s = b;
    if (s) *s = 0; else snprintf(out, n, ".");
}

static int read_idx(const char *path, sprite_t *sp)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    char magic[4]; int16_t wh[2];
    int ok = fread(magic, 1, 4, f) == 4 && !memcmp(magic, "PFDI", 4) && fread(wh, 2, 2, f) == 2 && wh[0] > 0 && wh[1] > 0;
    if (ok) {
        sp->w = wh[0]; sp->h = wh[1];
        size_t n = (size_t)sp->w * sp->h;
        sp->idx = malloc(n); sp->alpha = malloc(n);
        ok = fread(sp->idx, 1, n, f) == n && fread(sp->alpha, 1, n, f) == n && fread(sp->pal, 1, 768, f) == 768;
    }
    fclose(f);
    return ok;
}

/* EPX / Scale2x on 16-bit values (-1 = transparent) */
static int16_t *scale2x(const int16_t *a, int w, int h)
{
    int16_t *o = malloc((size_t)w * h * 8);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int16_t E = a[y * w + x];
            int16_t B = y ? a[(y - 1) * w + x] : E, H = y < h - 1 ? a[(y + 1) * w + x] : E;
            int16_t D = x ? a[y * w + x - 1] : E, F = x < w - 1 ? a[y * w + x + 1] : E;
            int16_t e0 = E, e1 = E, e2 = E, e3 = E;
            if (B != H && D != F) {
                if (D == B) e0 = D;
                if (B == F) e1 = F;
                if (D == H) e2 = D;
                if (H == F) e3 = F;
            }
            int W = w * 2;
            o[(2 * y) * W + 2 * x] = e0; o[(2 * y) * W + 2 * x + 1] = e1;
            o[(2 * y + 1) * W + 2 * x] = e2; o[(2 * y + 1) * W + 2 * x + 1] = e3;
        }
    return o;
}

static int16_t *scale4x(const sprite_t *sp)
{
    size_t n = (size_t)sp->w * sp->h;
    int16_t *a = malloc(n * 2);
    for (size_t i = 0; i < n; i++) a[i] = sp->alpha[i] ? sp->idx[i] : -1;
    int16_t *b = scale2x(a, sp->w, sp->h), *c = scale2x(b, sp->w * 2, sp->h * 2);
    free(a); free(b);
    return c;
}

/* the picture given to the upscaler: transparent pixels take the colour of
 * their neighbours, so no dark fringe creeps into the edges */
static uint8_t *rgb_for_upscaler(const sprite_t *sp)
{
    int w = sp->w, h = sp->h;
    uint8_t *rgb = calloc((size_t)w * h, 3), *have = calloc((size_t)w * h, 1);
    for (int i = 0; i < w * h; i++) if (sp->alpha[i]) { memcpy(rgb + i * 3, sp->pal + sp->idx[i] * 3, 3); have[i] = 1; }
    for (int pass = 0; pass < 6; pass++) {
        uint8_t *nh = malloc((size_t)w * h); memcpy(nh, have, (size_t)w * h);
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            int i = y * w + x; if (have[i]) continue;
            int sum[3] = { 0, 0, 0 }, k = 0;
            for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
                int X = x + dx, Y = y + dy;
                if (X < 0 || Y < 0 || X >= w || Y >= h || !have[Y * w + X]) continue;
                for (int c = 0; c < 3; c++) sum[c] += rgb[(Y * w + X) * 3 + c];
                k++;
            }
            if (k) { for (int c = 0; c < 3; c++) rgb[i * 3 + c] = (uint8_t)(sum[c] / k); nh[i] = 1; }
        }
        free(have); have = nh;
    }
    free(have);
    return rgb;
}

static int write_la(const char *path, const uint8_t *idx, const uint8_t *alpha, int w, int h)
{
    uint8_t *la = malloc((size_t)w * h * 2);
    for (int i = 0; i < w * h; i++) { la[i * 2] = idx[i]; la[i * 2 + 1] = alpha[i]; }
    int ok = stbi_write_png(path, w, h, 2, la, w * 2);
    free(la);
    return ok;
}

static char tile[16] = "128";   /* small tiles: big pictures in one go make the driver reset the GPU (vkQueueSubmit -4) */
static int run_upscaler(const char *exe, const char *in, const char *out, const char *model)
{
    char modeldir[1200];
    snprintf(modeldir, sizeof modeldir, "%s", exe);
    char *s = strrchr(modeldir, SEP[0]); if (s) *s = 0;
    strncat(modeldir, SEP "models", sizeof modeldir - strlen(modeldir) - 1);
    say("Real-ESRGAN (%s) at work on the graphics card...\n", model);
    fflush(stdout);
    logonly("command: %s -i %s -o %s -n %s -s 4 -t %s -f png -m %s\n--- Real-ESRGAN output ---\n", exe, in, out, model, tile, modeldir);
    if (logfp) fflush(logfp);
#ifdef _WIN32
    char cmd[6000];
    snprintf(cmd, sizeof cmd, "\"%s\" -i \"%s\" -o \"%s\" -n %s -s 4 -t %s -f png -m \"%s\"", exe, in, out, model, tile, modeldir);
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE lh = CreateFileA(log_path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    STARTUPINFOA si; PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si); si.cb = sizeof si;
    if (lh != INVALID_HANDLE_VALUE) { si.dwFlags = STARTF_USESTDHANDLES; si.hStdOutput = lh; si.hStdError = lh; si.hStdInput = GetStdHandle(STD_INPUT_HANDLE); }
    if (logfp) { fclose(logfp); logfp = NULL; }
    BOOL okp = CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi);
    DWORD code = 1;
    if (okp) { WaitForSingleObject(pi.hProcess, INFINITE); GetExitCodeProcess(pi.hProcess, &code); CloseHandle(pi.hProcess); CloseHandle(pi.hThread); }
    if (lh != INVALID_HANDLE_VALUE) CloseHandle(lh);
    logfp = fopen(log_path, "a");
    logonly("--- end of Real-ESRGAN output (exit code %lu%s) ---\n", (unsigned long)code, okp ? "" : ", could not start");
    return okp && code == 0;
#else
    if (logfp) fflush(logfp);
    pid_t pid = fork();
    if (pid == 0) {
        if (logfp) { dup2(fileno(logfp), 1); dup2(fileno(logfp), 2); }
        execl(exe, exe, "-i", in, "-o", out, "-n", model, "-s", "4", "-t", tile, "-f", "png", "-m", modeldir, (char *)NULL); _exit(127);
    }
    int st = 0; waitpid(pid, &st, 0);
    logonly("--- end of Real-ESRGAN output (status %d) ---\n", st);
    return WIFEXITED(st) && WEXITSTATUS(st) == 0;
#endif
}

/* realesrgan-ncnn-vulkan(.exe) next to the program, or in a folder whose
 * name starts with "realesrgan" */
static int find_upscaler(const char *dir, char *out, size_t n)
{
#ifdef _WIN32
    const char *name = "realesrgan-ncnn-vulkan.exe";
#else
    const char *name = "realesrgan-ncnn-vulkan";
#endif
    snprintf(out, n, "%s" SEP "%s", dir, name);
    if (exists(out)) return 1;
    DIR *d = opendir(dir); struct dirent *e;
    if (!d) return 0;
    while ((e = readdir(d))) {
        if (strncmp(e->d_name, "realesrgan", 10) && strncmp(e->d_name, "Real-ESRGAN", 11)) continue;
        snprintf(out, n, "%s" SEP "%s" SEP "%s", dir, e->d_name, name);
        if (exists(out)) { closedir(d); return 1; }
    }
    closedir(d);
    return 0;
}

/* a sprite in its dump colours, for hd-debug */
static void save_rgb(const char *dir, const char *fp, const char *what, const uint8_t *idx, const uint8_t *alpha, const uint8_t *pal, int w, int h)
{
    uint8_t *o = malloc((size_t)w * h * 4);
    for (int i = 0; i < w * h; i++) { memcpy(o + i * 4, pal + idx[i] * 3, 3); o[i * 4 + 3] = alpha[i] ? 255 : 0; }
    char p[1400]; snprintf(p, sizeof p, "%s" SEP "%s_%s.png", dir, fp, what);
    stbi_write_png(p, w, h, 4, o, w * 4);
    free(o);
}

/* is the Real-ESRGAN picture at path usable for sp (right size, close to the original once reduced)? */
static long ai_diff(const sprite_t *sp, const uint8_t *big)
{
    int W = sp->w * S;
    long diff = 0, n = 0;
    for (int y = 0; y < sp->h; y++) for (int x = 0; x < sp->w; x++) {
        if (!sp->alpha[y * sp->w + x]) continue;
        const uint8_t *o = sp->pal + sp->idx[y * sp->w + x] * 3;
        for (int c = 0; c < 3; c++) {
            int s = 0;
            for (int j = 0; j < S; j++) for (int i2 = 0; i2 < S; i2++) s += big[((y * S + j) * W + x * S + i2) * 3 + c];
            diff += labs((long)(s / (S * S)) - o[c]);
        }
        n += 3;
    }
    return n ? diff / n : 0;
}
/* spoiled by a GPU reset: Real-ESRGAN then writes black. A picture is
 * spoiled when most of the sprite comes out pure black where the original
 * isn't dark (a picture that is just different, the AI's own look, is fine) */
static int ai_black(const sprite_t *sp, const uint8_t *big)
{
    int W = sp->w * S; long dark = 0, n = 0;
    for (int y = 0; y < sp->h; y++) for (int x = 0; x < sp->w; x++) {
        if (!sp->alpha[y * sp->w + x]) continue;
        const uint8_t *o = sp->pal + sp->idx[y * sp->w + x] * 3;
        if (o[0] + o[1] + o[2] < 60) continue;
        const uint8_t *b = big + ((y * S + S / 2) * W + x * S + S / 2) * 3;
        dark += b[0] + b[1] + b[2] < 6; n++;
    }
    return n > 8 && dark * 2 > n;
}
static int ai_ok(const sprite_t *sp, const char *path)
{
    int w, h, c;
    uint8_t *big = stbi_load(path, &w, &h, &c, 3);
    if (!big) return 0;
    int ok = w == sp->w * S && h == sp->h * S && !ai_black(sp, big);
    stbi_image_free(big);
    return ok;
}

static int cmp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

int main(int argc, char **argv)
{
    char dir[1024], dump[1100], out[1100], model[64] = "realesrgan-x4plus-anime";
    int force = 0, builtin = 0;
    exe_dir(dir, sizeof dir, argv[0]);
    snprintf(dump, sizeof dump, "%s" SEP "dump", dir);
    snprintf(out, sizeof out, "%s" SEP "hd", dir);
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--force")) force = 1;
        else if (!strcmp(argv[i], "--builtin")) builtin = 1;
        else if (!strcmp(argv[i], "--bias") && i + 1 < argc) bias = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--tile") && i + 1 < argc) snprintf(tile, sizeof tile, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--model") && i + 1 < argc) snprintf(model, sizeof model, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc) snprintf(dump, sizeof dump, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--out") && i + 1 < argc) snprintf(out, sizeof out, "%s", argv[++i]);
    }
    snprintf(log_path, sizeof log_path, "%s" SEP "pfd-hd-log.txt", dir);
    logfp = fopen(log_path, "w");
    say("Pray for Death - HD sprites\n  sprites from: %s\n  HD sprites to: %s\n", dump, out);
    logonly("options: force %d builtin %d model %s tile %s bias %d\n", force, builtin, model, tile, bias);

    /* the sprites to do */
    DIR *d = opendir(dump);
    if (!d) { say("\nNo dump folder. In the game: F1 > Remaster > Collect sprites for HD: On, then play.\n"); goto end; }
    char **names = NULL; int nn = 0, cap = 0; struct dirent *e;
    while ((e = readdir(d))) {
        size_t l = strlen(e->d_name);
        if (l < 5 || strcmp(e->d_name + l - 4, ".idx")) continue;
        if (nn == cap) { cap = cap ? cap * 2 : 256; names = realloc(names, cap * sizeof *names); }
        names[nn] = malloc(l - 3); memcpy(names[nn], e->d_name, l - 4); names[nn][l - 4] = 0; nn++;
    }
    closedir(d);
    if (names) qsort(names, nn, sizeof *names, cmp);
    mkdir_(out);
    /* sprites made by an older version of this program are made again */
    {
        char vp[1300]; snprintf(vp, sizeof vp, "%s" SEP "pfd-hd-version.txt", out);
        FILE *vf = fopen(vp, "r"); int ver = 0;
        if (vf) { if (fscanf(vf, "%d", &ver) != 1) ver = 0; fclose(vf); }
        if (ver != 6) { if (!force) say("  HD sprites from an older version: making them all again\n"); force = 1; }
        vf = fopen(vp, "w"); if (vf) { fprintf(vf, "6\n"); fclose(vf); }
    }
    sprite_t *todo = calloc(nn ? nn : 1, sizeof *todo); int nt = 0;
    for (int i = 0; i < nn; i++) {
        char p[1300]; snprintf(p, sizeof p, "%s" SEP "%s.png", out, names[i]);
        if (!force && exists(p)) continue;
        sprite_t sp = { 0 };
        snprintf(p, sizeof p, "%s" SEP "%s.idx", dump, names[i]);
        if (!read_idx(p, &sp)) continue;
        int opaque = 0; for (int k = 0; k < sp.w * sp.h; k++) opaque += sp.alpha[k] != 0;
        if (sp.w < 8 || sp.h < 8 || !opaque) { free(sp.idx); free(sp.alpha); continue; }
        snprintf(sp.fp, sizeof sp.fp, "%s", names[i]);
        todo[nt++] = sp;
    }
    say("  %d sprites collected, %d to make\n", nn, nt);
    /* the 6 largest go to hd-debug as well (input, Real-ESRGAN, result, Scale4x) */
    char dbg[1200]; snprintf(dbg, sizeof dbg, "%s" SEP "hd-debug", dir);
    if (nt) {
        mkdir_(dbg);
        for (int m = 0; m < 6 && m < nt; m++) {
            int bi = -1;
            for (int i = 0; i < nt; i++) if (!todo[i].debug && (bi < 0 || todo[i].w * todo[i].h > todo[bi].w * todo[bi].h)) bi = i;
            if (bi >= 0) todo[bi].debug = 1;
        }
    }

    char upscaler[1300] = "", tin[1200], tout[1200];
    int ai = !builtin && nt && find_upscaler(dir, upscaler, sizeof upscaler);
    if (ai) {
        snprintf(tin, sizeof tin, "%s" SEP "hd-work-in", dir); snprintf(tout, sizeof tout, "%s" SEP "hd-work-out", dir);
        mkdir_(tin); mkdir_(tout);
        /* in batches, each a new Real-ESRGAN process: after a GPU reset
         * ("vkQueueSubmit failed -4") everything it still makes is black, so a
         * batch's spoiled pictures are made again one at a time */
        char t1in[1300], t1out[1300];
        snprintf(t1in, sizeof t1in, "%s" SEP "hd-work-in1", dir); snprintf(t1out, sizeof t1out, "%s" SEP "hd-work-out1", dir);
        mkdir_(t1in); mkdir_(t1out);
        int batch = 64, retried = 0, still = 0, runs_ok = 0;
        for (int b0 = 0; b0 < nt; b0 += batch) {
            int b1 = b0 + batch < nt ? b0 + batch : nt;
            for (int i = b0; i < b1; i++) {
                uint8_t *rgb = rgb_for_upscaler(&todo[i]);
                if (todo[i].debug) { char q[1400]; snprintf(q, sizeof q, "%s" SEP "%s_1_input.png", dbg, todo[i].fp); stbi_write_png(q, todo[i].w, todo[i].h, 3, rgb, todo[i].w * 3); }
                char p[1300]; snprintf(p, sizeof p, "%s" SEP "%s.png", tin, todo[i].fp);
                stbi_write_png(p, todo[i].w, todo[i].h, 3, rgb, todo[i].w * 3);
                free(rgb);
            }
            printf("\r  Real-ESRGAN: %d / %d   ", b1, nt); fflush(stdout);
            logonly("batch %d-%d\n", b0, b1 - 1);
            runs_ok += run_upscaler(upscaler, tin, tout, model);
            for (int i = b0; i < b1; i++) {
                char p[1300]; snprintf(p, sizeof p, "%s" SEP "%s.png", tout, todo[i].fp);
                if (ai_ok(&todo[i], p)) continue;
                /* once more, alone */
                retried++;
                char q[1300]; snprintf(q, sizeof q, "%s" SEP "%s.png", tin, todo[i].fp);
                char q1[1300]; snprintf(q1, sizeof q1, "%s" SEP "%s.png", t1in, todo[i].fp);
                rename(q, q1);
                logonly("retry %s (%dx%d) alone\n", todo[i].fp, todo[i].w, todo[i].h);
                run_upscaler(upscaler, t1in, t1out, model);
                char r1[1300]; snprintf(r1, sizeof r1, "%s" SEP "%s.png", t1out, todo[i].fp);
                remove(p); rename(r1, p);
                if (!ai_ok(&todo[i], p)) { still++; logonly("  %s still spoiled: Scale4x\n", todo[i].fp); }
                remove(q1); rename(q1, q);
            }
            for (int i = b0; i < b1; i++) { char p[1300]; snprintf(p, sizeof p, "%s" SEP "%s.png", tin, todo[i].fp); remove(p); }
        }
        rmdir(t1in); rmdir(t1out);
        say("\n  Real-ESRGAN: %d batches, %d pictures made again alone, %d still wrong\n", (nt + batch - 1) / batch, retried, still);
        if (!runs_ok) { say("Real-ESRGAN failed: using the built-in Scale4x\n"); ai = 0; }
    } else if (nt) say("  Real-ESRGAN not found next to this program: built-in Scale4x\n");

    int made = 0, bad = 0;
    for (int i = 0; i < nt; i++) {
        sprite_t *sp = &todo[i];
        int W = sp->w * S, H = sp->h * S;
        int16_t *sx = scale4x(sp);                 /* shape (and colours without AI) */
        uint8_t *idx = calloc((size_t)W * H, 1), *alpha = calloc((size_t)W * H, 1);
        for (int k = 0; k < W * H; k++) if (sx[k] >= 0) { idx[k] = (uint8_t)sx[k]; alpha[k] = 255; }
        if (ai) {
            char p[1300]; snprintf(p, sizeof p, "%s" SEP "%s.png", tout, sp->fp);
            int w, h, c;
            uint8_t *big = stbi_load(p, &w, &h, &c, 3);
            /* a picture spoiled by a GPU reset (black, or far from the
             * original once reduced) is ignored: Scale4x for this sprite */
            if (big && w == W && h == H) {
                long dv = ai_diff(sp, big), n = 1, diff = dv;
                int spoiled = ai_black(sp, big);
                logonly("%s %dx%d: difference %ld%s\n", sp->fp, sp->w, sp->h, dv, spoiled ? " -> black (GPU reset), Scale4x" : "");
                if (sp->debug) { char q[1400]; snprintf(q, sizeof q, "%s" SEP "%s_2_realesrgan.png", dbg, sp->fp); stbi_write_png(q, W, H, 3, big, W * 3); }
                (void)n; (void)diff;
                if (spoiled) { bad++; stbi_image_free(big); big = NULL; }
            } else if (big) { logonly("%s: Real-ESRGAN picture %dx%d, expected %dx%d -> Scale4x\n", sp->fp, w, h, W, H); bad++; stbi_image_free(big); big = NULL; }
            else { logonly("%s: no Real-ESRGAN picture -> Scale4x\n", sp->fp); bad++; }
            if (big && w == W && h == H) {
                /* each HD pixel takes the closest colour among the indices of
                 * the original pixels around it: the palette can hold the same
                 * colour at several indices (the game changes them while
                 * playing), and only the sprite's own, nearby ones are safe */
                for (int k = 0; k < W * H; k++) {
                    if (!alpha[k]) continue;
                    int hx = k % W, hy = k / W, x = hx / S, y = hy / S;
                    const uint8_t *px = big + k * 3;
                    int best = idx[k], be = 1 << 30;
                    for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
                        int X = x + dx, Y = y + dy;
                        if (X < 0 || Y < 0 || X >= sp->w || Y >= sp->h || !sp->alpha[Y * sp->w + X]) continue;
                        int c = sp->idx[Y * sp->w + X];
                        const uint8_t *q = sp->pal + c * 3;
                        int dr = q[0] - px[0], dg = q[1] - px[1], db = q[2] - px[2], e = 2 * dr * dr + 4 * dg * dg + 3 * db * db;
                        if (c != idx[k]) e += bias;   /* keep Scale4x's colour unless the AI one is clearly another */
                        if (e < be || (e == be && c == idx[k])) { be = e; best = c; }
                    }
                    idx[k] = (uint8_t)best;
                }
            }
            {   /* the AI picture itself, in true colour, for the game (hd.c) */
                char q[1300], r[1300];
                snprintf(q, sizeof q, "%s" SEP "%s_rgb.png", out, sp->fp); snprintf(r, sizeof r, "%s" SEP "%s.pal", out, sp->fp);
                if (big) {
                    uint8_t *o = malloc((size_t)W * H * 4);
                    for (int k = 0; k < W * H; k++) { memcpy(o + k * 4, big + k * 3, 3); o[k * 4 + 3] = alpha[k]; }
                    stbi_write_png(q, W, H, 4, o, W * 4);
                    free(o);
                    FILE *pf = fopen(r, "wb"); if (pf) { fwrite(sp->pal, 1, 768, pf); fclose(pf); }
                } else { remove(q); remove(r); }
            }
            if (big) stbi_image_free(big);
            remove(p);
            snprintf(p, sizeof p, "%s" SEP "%s.png", tin, sp->fp); remove(p);
        }
        if (sp->debug) {
            save_rgb(dbg, sp->fp, "3_result", idx, alpha, sp->pal, W, H);
            uint8_t *s4 = calloc((size_t)W * H, 1);
            for (int k = 0; k < W * H; k++) if (sx[k] >= 0) s4[k] = (uint8_t)sx[k];
            save_rgb(dbg, sp->fp, "4_scale4x", s4, alpha, sp->pal, W, H);
            free(s4);
        }
        char p[1300];
        snprintf(p, sizeof p, "%s" SEP "%s.png", out, sp->fp);
        int ok = write_la(p, idx, alpha, W, H);
        snprintf(p, sizeof p, "%s" SEP "%s_ref.png", out, sp->fp);
        ok &= write_la(p, sp->idx, sp->alpha, sp->w, sp->h);
        made += ok;
        free(sx); free(idx); free(alpha);
        if ((i + 1) % 50 == 0 || i + 1 == nt) { printf("\r  %d / %d", i + 1, nt); fflush(stdout); }
    }
    if (ai) { rmdir(tin); rmdir(tout); }
    if (ai && bad) say("\n  %d sprites came out wrong from Real-ESRGAN (GPU reset?): made with Scale4x.\n"
                          "  See pfd-hd-log.txt; --force --tile 64 redoes everything with smaller tiles.", bad);

    /* index.txt: every HD sprite in the folder */
    char p[1300]; snprintf(p, sizeof p, "%s" SEP "index.txt", out);
    FILE *f = fopen(p, "w"); int total = 0;
    d = opendir(out);
    if (f && d) {
        while ((e = readdir(d))) {
            size_t l = strlen(e->d_name);
            if (l < 5 || strcmp(e->d_name + l - 4, ".png") || (l > 8 && !strcmp(e->d_name + l - 8, "_ref.png")) || (l > 8 && !strcmp(e->d_name + l - 8, "_rgb.png"))) continue;
            fprintf(f, "%.*s\n", (int)(l - 4), e->d_name); total++;
        }
    }
    if (d) closedir(d);
    if (f) fclose(f);
    say("\n\nDone: %d new HD sprites, %d in total. Start the game: F1 > Remaster > HD sprites.\n", made, total);
    say("Log: %s%s\n", log_path, nt ? " (and a few examples in hd-debug)" : "");
end:
#ifdef _WIN32
    say("\nPress Enter to close.\n"); getchar();
#endif
    return 0;
}
