/* install.h - what the setup does (setup/install.c) */
#pragma once
#include <stdint.h>
#include <stddef.h>

enum { LANG_EN, LANG_IT, LANG_FR, LANG_DE, LANG_ES, LANG_IT_PROJECT, LANG_COUNT };

typedef struct {
    /* source chosen by the user: an image file or a folder (installed game, GOG/Steam) */
    char src[1100];
    /* found */
    char game_dir[1100];     /* folder with PRAY.EXE and the data, "" = take everything from the CD */
    char image[1100];        /* CD image */
    char image_kind[16];
    int exe_ver;             /* 10 or 11 (0: not recognised) */
    unsigned langs;          /* official languages on the CD, bit = LANG_* */
    int64_t cd_bytes;
    /* patch 1.1: P4DEATH1.ZIP chosen by the user ("" = none) */
    char patch[1100]; int patch_ok;
    /* choices */
    char dest[1100];
    int lang;
    int copy_cd;             /* copy the CD image into the game folder */
    int shortcut;
} setup_t;

/* fills game_dir, image, exe_ver, langs; 0 + err when the source cannot be used */
int setup_detect(setup_t *s, char *err, size_t en);
/* checks P4DEATH1.ZIP */
int setup_check_patch(setup_t *s, char *err, size_t en);
/* progress: stage 0..5, fraction 0..1 of the whole job, a line for the log */
typedef void (*setup_progress)(float frac, const char *line, void *u);
int setup_install(setup_t *s, setup_progress cb, void *u, char *err, size_t en);
/* the game executable inside dest */
void setup_game_exe(const setup_t *s, char *out, size_t n);
