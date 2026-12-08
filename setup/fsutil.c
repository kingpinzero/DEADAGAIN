/* fsutil.c - files and paths for the setup, UTF-8 everywhere */
#include "fsutil.h"
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <SDL.h>

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
static wchar_t *W(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = malloc((size_t)n * sizeof *w);
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}
static void U(const wchar_t *w, char *out, size_t n) { WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)n, NULL, NULL); }
FILE *u8fopen(const char *path, const char *mode)
{
    wchar_t *p = W(path), *m = W(mode);
    FILE *f = _wfopen(p, m);
    free(p); free(m);
    return f;
}
static int mkdir1(const char *p) { wchar_t *w = W(p); int ok = CreateDirectoryW(w, NULL) || GetLastError() == ERROR_ALREADY_EXISTS; free(w); return ok; }
int u8isdir(const char *path) { wchar_t *w = W(path); DWORD a = GetFileAttributesW(w); free(w); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
int u8isfile(const char *path) { wchar_t *w = W(path); DWORD a = GetFileAttributesW(w); free(w); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
int u8remove(const char *path) { wchar_t *w = W(path); int ok = DeleteFileW(w); free(w); return ok; }
int64_t u8size(const char *path)
{
    WIN32_FILE_ATTRIBUTE_DATA d; wchar_t *w = W(path);
    int ok = GetFileAttributesExW(w, GetFileExInfoStandard, &d); free(w);
    return ok ? ((int64_t)d.nFileSizeHigh << 32 | d.nFileSizeLow) : -1;
}
int64_t u8free_space(const char *path)
{
    ULARGE_INTEGER fb; char probe[1200]; snprintf(probe, sizeof probe, "%s", path);
    for (;;) {
        wchar_t *w = W(probe); int ok = GetDiskFreeSpaceExW(w, &fb, NULL, NULL); free(w);
        if (ok) return (int64_t)fb.QuadPart;
        char *s = strrchr(probe, '\\'); if (!s) s = strrchr(probe, '/');
        if (!s || s == probe) return -1;
        *s = 0;
    }
}
int u8listdir(const char *dir, int (*cb)(const char *, int, void *), void *u)
{
    char pat[1200]; snprintf(pat, sizeof pat, "%s\\*", dir);
    wchar_t *w = W(pat); WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW(w, &fd); free(w);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        char name[600]; U(fd.cFileName, name, sizeof name);
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        if (cb(name, (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0, u)) break;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return 1;
}
void default_install_dir(char *out, size_t n)
{
    wchar_t w[MAX_PATH]; char h[1000];
    if (SHGetFolderPathW(NULL, CSIDL_PROFILE, NULL, 0, w) == S_OK) { U(w, h, sizeof h); snprintf(out, n, "%s\\Games\\Pray for Death Dead Again", h); }
    else snprintf(out, n, "C:\\Games\\Pray for Death Dead Again");
}
#else
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <dirent.h>
#include <unistd.h>
FILE *u8fopen(const char *path, const char *mode) { return fopen(path, mode); }
static int mkdir1(const char *p) { return mkdir(p, 0755) == 0 || u8isdir(p); }
int u8isdir(const char *path) { struct stat s; return stat(path, &s) == 0 && S_ISDIR(s.st_mode); }
int u8isfile(const char *path) { struct stat s; return stat(path, &s) == 0 && S_ISREG(s.st_mode); }
int u8remove(const char *path) { return remove(path) == 0; }
int64_t u8size(const char *path) { struct stat s; return stat(path, &s) == 0 ? (int64_t)s.st_size : -1; }
int64_t u8free_space(const char *path)
{
    char probe[1200]; snprintf(probe, sizeof probe, "%s", path);
    for (;;) {
        struct statvfs v;
        if (statvfs(probe, &v) == 0) return (int64_t)v.f_bavail * (int64_t)v.f_frsize;
        char *s = strrchr(probe, '/');
        if (!s) return -1;
        if (s == probe) { probe[1] = 0; if (statvfs(probe, &v) == 0) return (int64_t)v.f_bavail * (int64_t)v.f_frsize; return -1; }
        *s = 0;
    }
}
int u8listdir(const char *dir, int (*cb)(const char *, int, void *), void *u)
{
    DIR *d = opendir(dir); if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char p[1200]; path_join(p, sizeof p, dir, e->d_name);
        if (cb(e->d_name, u8isdir(p), u)) break;
    }
    closedir(d);
    return 1;
}
void default_install_dir(char *out, size_t n)
{
    const char *h = getenv("HOME");
    snprintf(out, n, "%s/Games/Pray for Death Dead Again", h ? h : ".");
}
#endif

int u8mkdirs(const char *path)
{
    char p[1200]; snprintf(p, sizeof p, "%s", path);
    size_t l = strlen(p);
    while (l > 1 && (p[l - 1] == '/' || p[l - 1] == '\\')) p[--l] = 0;
    for (char *s = p + 1; *s; s++) {
        if (*s == '/' || *s == '\\') {
#ifdef _WIN32
            if (s[-1] == ':') continue;     /* C:\ */
#endif
            char c = *s; *s = 0; mkdir1(p); *s = c;
        }
    }
    return mkdir1(p);
}

int u8copy(const char *from, const char *to, void (*progress)(int64_t, void *), void *u)
{
    FILE *a = u8fopen(from, "rb"); if (!a) return 0;
    FILE *b = u8fopen(to, "wb"); if (!b) { fclose(a); return 0; }
    static char buf[1 << 20]; size_t n; int ok = 1;
    while ((n = fread(buf, 1, sizeof buf, a)) > 0) {
        if (fwrite(buf, 1, n, b) != n) { ok = 0; break; }
        if (progress) progress((int64_t)n, u);
    }
    fclose(a); if (fclose(b)) ok = 0;
    return ok;
}

void path_join(char *out, size_t n, const char *a, const char *b)
{
    size_t l = strlen(a);
    if (!l) { snprintf(out, n, "%s", b); return; }
    int sep = a[l - 1] == '/' || a[l - 1] == '\\';
    snprintf(out, n, "%s%s%s", a, sep ? "" : (char[]){ PATHSEP, 0 }, b);
}
const char *path_base(const char *p)
{
    const char *s = strrchr(p, '/'), *t = strrchr(p, '\\');
    if (t > s) s = t;
    return s ? s + 1 : p;
}
void path_dir(char *out, size_t n, const char *p)
{
    const char *b = path_base(p);
    size_t l = (size_t)(b - p);
    if (l > 1 && (p[l - 1] == '/' || p[l - 1] == '\\')) l--;
    snprintf(out, n, "%.*s", (int)l, p);
    if (!l) snprintf(out, n, ".");
}
const char *path_ext(const char *p) { const char *b = path_base(p), *d = strrchr(b, '.'); return d ? d : ""; }
int str_ieq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
    return !*a && !*b;
}
int str_iends(const char *s, const char *suf)
{
    size_t a = strlen(s), b = strlen(suf);
    return a >= b && str_ieq(s + a - b, suf);
}
void exe_dir(char *out, size_t n)
{
    char *b = SDL_GetBasePath();
    snprintf(out, n, "%s", b ? b : ".");
    if (b) SDL_free(b);
    size_t l = strlen(out);
    while (l > 1 && (out[l - 1] == '/' || out[l - 1] == '\\')) out[--l] = 0;
}
