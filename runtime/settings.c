/* settings.c - user settings, kept in pfd.ini next to the executable. */
#include "runtime.h"
#include "settings.h"
#include <SDL.h>

settings_t cfg = {
    .fullscreen = 0, .aspect = 0, .filter = 1, .scanline = 50, .curvature = 30,
    .mask = 1, .glow = 1, .vignette = 1, .vsync = 1,
    .widescreen = 0, .xbr = 1, .hd = 0, .music = 100, .sound = 100, .classic = 0, .pad1 = 1, .pad2 = 2, .move_l1 = 1, .move_r1 = 2, .move_l2 = 11, .move_r2 = 12, .rumble = 1,
    .panels = 1, .art = "pray_for_death_panels.png", .patch11 = 1,
};

const settings_t *settings_effective(void)
{
    static settings_t plain;
    if (!cfg.classic) return &cfg;
    plain = cfg;
    plain.filter = 0; plain.xbr = 0; plain.widescreen = 0; plain.hd = 0;
    if (plain.aspect == 2) plain.aspect = 0;
    return &plain;
}

static const struct { const char *key; int *val; int lo, hi; } keys[] = {
    { "fullscreen", &cfg.fullscreen, 0, 1 }, { "aspect", &cfg.aspect, 0, 2 }, { "filter", &cfg.filter, 0, 3 },
    { "scanlines", &cfg.scanline, 0, 100 }, { "curvature", &cfg.curvature, 0, 100 }, { "mask", &cfg.mask, 0, 1 },
    { "glow", &cfg.glow, 0, 1 }, { "vignette", &cfg.vignette, 0, 1 }, { "vsync", &cfg.vsync, 0, 1 },
    { "widescreen", &cfg.widescreen, 0, 2 }, { "xbr", &cfg.xbr, 0, 1 }, { "music", &cfg.music, 0, 100 },
    { "sound", &cfg.sound, 0, 100 }, { "classic", &cfg.classic, 0, 1 },
    { "pad1", &cfg.pad1, 0, 2 }, { "pad2", &cfg.pad2, 0, 2 },
    { "pad_l1", &cfg.move_l1, 0, 12 }, { "pad_r1", &cfg.move_r1, 0, 12 }, { "pad_l2", &cfg.move_l2, 0, 12 }, { "pad_r2", &cfg.move_r2, 0, 12 }, { "pad_vibration", &cfg.rumble, 0, 1 },
    { "game_texts", &cfg.lang, 0, 1 }, { "cheat_health", &cfg.ch_health, 0, 3 }, { "cheat_continues", &cfg.ch_credits, 0, 1 }, { "cheat_speed", &cfg.ch_speed, 0, 2 }, { "cheat_portable", &cfg.ch_portable, 0, 1 }, { "cheat_toon", &cfg.ch_toon, 0, 1 }, { "cheat_pause_game", &cfg.ch_pause, 0, 1 }, { "cheat_clock", &cfg.ch_time, 0, 1 }, { "cheat_one_hit", &cfg.ch_onehit, 0, 2 }, { "patch_1_1_texts", &cfg.patch11, 0, 1 }, { "move_panels", &cfg.panels, 0, 2 },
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
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char k[64]; int v; char sv[128];
        if (sscanf(line, " artwork = %127[^\r\n]", sv) == 1) { snprintf(cfg.art, sizeof cfg.art, "%s", sv); continue; }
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
        if (!strcmp(keys[i].key, "classic")) fprintf(f, "[remaster]\n");
        if (!strcmp(keys[i].key, "pad1")) fprintf(f, "[controls]\n");
        fprintf(f, "%s = %d\n", keys[i].key, *keys[i].val);
    }
    fprintf(f, "artwork = %s\n", cfg.art);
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
