/* fsutil.h - files and paths for the setup, UTF-8 everywhere (wide APIs on Windows) */
#pragma once
#include <stdio.h>
#include <stdint.h>
#include <stddef.h>

#ifdef _WIN32
#define PATHSEP '\\'
#else
#define PATHSEP '/'
#endif

FILE *u8fopen(const char *path, const char *mode);
int u8mkdirs(const char *path);                 /* like mkdir -p; 1 on success */
int u8isdir(const char *path);
int u8isfile(const char *path);
int64_t u8size(const char *path);
int u8copy(const char *from, const char *to, void (*progress)(int64_t done, void *), void *u);
int u8remove(const char *path);
int64_t u8free_space(const char *path);         /* bytes free on the volume, -1 unknown */

/* directory listing: calls cb(name, is_dir, u) for each entry; stops when cb returns nonzero */
int u8listdir(const char *dir, int (*cb)(const char *name, int is_dir, void *u), void *u);

void path_join(char *out, size_t n, const char *a, const char *b);
const char *path_base(const char *p);
void path_dir(char *out, size_t n, const char *p);
const char *path_ext(const char *p);           /* ".cue", "" */
int str_ieq(const char *a, const char *b);
int str_iends(const char *s, const char *suffix);

void default_install_dir(char *out, size_t n);
void exe_dir(char *out, size_t n);
