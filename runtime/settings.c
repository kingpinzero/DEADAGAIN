/* settings.c - user settings, kept in pfd.ini next to the executable. */
#include "runtime.h"
#include "settings.h"
#include <SDL.h>

settings_t cfg = {
    .fullscreen = 0, .aspect = 0, .filter = 1, .scanline = 50, .curvature = 30,
    .mask = 1, .glow = 1, .vignette = 1, .vsync = 1,
    .widescreen = 0, .xbr = 1, .music = 100, .sound = 100, .lang = 0, .classic = 0,
};

const settings_t *settings_effective(void)
{
    static settings_t plain;
    if (!cfg.classic) return &cfg;
    plain = cfg;
    plain.filter = 0; plain.xbr = 0; plain.widescreen = 0;
    if (plain.aspect == 2) plain.aspect = 0;
    return &plain;
}

static const struct { const char *key; int *val; int lo, hi; } keys[] = {
    { "fullscreen", &cfg.fullscreen, 0, 1 }, { "aspect", &cfg.aspect, 0, 2 }, { "filter", &cfg.filter, 0, 3 },
    { "scanlines", &cfg.scanline, 0, 100 }, { "curvature", &cfg.curvature, 0, 100 }, { "mask", &cfg.mask, 0, 1 },
    { "glow", &cfg.glow, 0, 1 }, { "vignette", &cfg.vignette, 0, 1 }, { "vsync", &cfg.vsync, 0, 1 },
    { "widescreen", &cfg.widescreen, 0, 2 }, { "xbr", &cfg.xbr, 0, 1 }, { "music", &cfg.music, 0, 100 },
    { "sound", &cfg.sound, 0, 100 }, { "language", &cfg.lang, 0, 1 }, { "classic", &cfg.classic, 0, 1 },
};

static void ini_path(char *out, size_t n)
{
    char *base = SDL_GetBasePath();
    snprintf(out, n, "%spfd.ini", base ? base : "");
    SDL_free(base);
}

void settings_load(void)
{
    char path[1024]; ini_path(path, sizeof path);
    FILE *f = fopen(path, "r");
    if (!f) {
        /* first start: English unless the system says Italian */
        SDL_Locale *loc = SDL_GetPreferredLocales();
        cfg.lang = loc && loc[0].language && strcmp(loc[0].language, "it") == 0 ? 0 : 1;
        SDL_free(loc);
        return;
    }
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char k[64]; int v;
        if (sscanf(line, " %63[a-z_] = %d", k, &v) != 2) continue;
        for (size_t i = 0; i < sizeof keys / sizeof *keys; i++)
            if (!strcmp(k, keys[i].key)) *keys[i].val = v < keys[i].lo ? keys[i].lo : v > keys[i].hi ? keys[i].hi : v;
    }
    fclose(f);
}

void settings_save(void)
{
    char path[1024]; ini_path(path, sizeof path);
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "; Pray for Death - settings (F1 in game)\n[video]\n");
    for (size_t i = 0; i < sizeof keys / sizeof *keys; i++) {
        if (!strcmp(keys[i].key, "music")) fprintf(f, "[audio]\n");
        if (!strcmp(keys[i].key, "language")) fprintf(f, "[system]\n");
        fprintf(f, "%s = %d\n", keys[i].key, *keys[i].val);
    }
    fclose(f);
}

extern int cd_volume, sfx_volume;
void plat_settings_changed(void);
void settings_apply(void)
{
    cd_volume = cfg.music * 256 / 100;
    sfx_volume = cfg.sound * 256 / 100;
    plat_settings_changed();
}
