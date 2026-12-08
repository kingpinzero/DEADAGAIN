/* recomp.h - the static recompiler as a library (tools/recomp/recomp.c) */
#pragma once
#include <stddef.h>
/* Translates exe (PRAY.EXE 1.0 or 1.1) into C files in outdir, with the
   symbols of symdir (pray.sym, pray11.sym, pray11.map). log receives progress
   lines (NULL: stdout). Returns the number of functions, 0 on error (err). */
int pfd_recomp(const char *exe, const char *outdir, const char *symdir, void (*log)(const char *), char *err, size_t errn);
