/* cheats.c - the game's own cheats, and a few more, from F1 > Cheats.
 *
 * Pray for Death has eleven cheat codes, typed during the credits (the
 * table is at 0x10232, 20 scan codes each; g_credits sets a flag for each).
 * Only some are in the game's hint screen; the developers' own (Italian) ones
 * are not. What they set, and what reads it:
 *   MEETTHEGUYS        starts a mini game in the credits (not here)
 *   YEOLDEGAME         [91e27] = 1: Pong over the arena in the pause (P)
 *   TOONSOUND          [91d50] = 18000: the sample rate of the effects (11904)
 *   NEEDNOBATTERIES    [91d37] = 1: the fight on a handheld ("Death Boy",
 *                      OHNO.BKG from the CD)
 *   WIZARDRULES        [91e26] = 1, [91e24] = 1: Death in the select screen
 *   GREATWHITEGUY      [91e26] = 2: Pain in the select screen (both saved
 *                      in PRAY.DEF as the bits [91e25])
 *   ETERNALCOINS       [91d34] = 1: continues are not used up ([91e28])
 *   MENACHENONMIDOLE   [91d35] = 1: player 1's health kept full ([9bd1f] = 91)
 *   SENDMEFASTER       [91d38] = 1: ticks per frame (4) -> a faster game
 *   BLOOBABLOOBA       [91d38] = 8: underwater (blue, wobbling, slower;
 *                      OHNO1.BKG from the CD)
 *   VOLEMOSEBBENE      [91d36] = 1: both players' health kept full
 * Plus, from the remaster: player 2's health alone, the clock stopped
 * (digits [a806a] [a8069]) and a knock-out at the first hit.
 * The flags are only written while a cheat is on, and put back once when it
 * is turned off, so a code typed in the credits still works as in 1996. */
#include "runtime.h"
#include "cpu.h"
#include "settings.h"
#include <SDL.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define HP1   0x9bd1f      /* int16, 91 = full */
#define HP2   0x9b3cb
#define FULL  0x5b

void cheats_apply(void);
static settings_t last;
static int in_game;        /* from the loading of the fighters to the main menu */
void hook_fighter_load(void) { in_game = 1; cheats_apply(); }
void hook_fighter_load_exit(void) { }
static int main_menu_on;
void hook_main_menu(void) { in_game = 0; main_menu_on = 1; cheats_apply(); if (getenv("PFD_MENULOG")) fprintf(stderr, "main menu: enter (t=%u)\n", (unsigned)SDL_GetTicks()); }
int cheats_in_main_menu(void) { return main_menu_on; }
int cheats_in_game(void) { return in_game; }
void hook_main_menu_exit(void) { main_menu_on = 0; if (getenv("PFD_MENULOG")) fprintf(stderr, "main menu: exit (t=%u)\n", (unsigned)SDL_GetTicks()); }    /* the cheats as they were at the last call */

static void flag(int on, int was, uint32_t a, uint8_t v_on, uint8_t v_off)
{
    if (on) { if (MEM[GA(a)] != v_on) MEM[GA(a)] = v_on; }
    else if (was) MEM[GA(a)] = v_off;
}

/* every frame, from the event pump */
void cheats_apply(void)
{
    const settings_t *c = &cfg;
    /* health: the game's own flags for "player 1" and "both" */
    flag(c->ch_health == 1 || c->ch_health == 3, last.ch_health == 1 || last.ch_health == 3, 0x91d35, 1, 0);
    flag(c->ch_health == 3, last.ch_health == 3, 0x91d36, 1, 0);
    if (c->ch_health == 1) MEM[GA(0x91d36)] = 0;
    if (c->ch_health == 2) { int16_t h = (int16_t)RD16(GA(HP2)); if (h > 0 && h < FULL) WR16(GA(HP2), FULL); }
    flag(c->ch_credits, last.ch_credits, 0x91d34, 1, 0);
    /* the portable picture and the speed only in fights: the game's other
     * screens don't expect them (with them on from the start, the menus come
     * out grey): from the loading of the fighters to the main menu */
    int fight = in_game;
    static int was_fight;
    flag(c->ch_portable && fight, last.ch_portable && was_fight, 0x91d37, 1, 0);
    flag(c->ch_pause, last.ch_pause, 0x91e27, 1, 0);
    /* speed: ticks per frame */
    {
        static const uint8_t v[3] = { 4, 1, 8 };
        if (c->ch_speed && fight) { if (MEM[GA(0x91d38)] != v[c->ch_speed]) MEM[GA(0x91d38)] = v[c->ch_speed]; }
        else if (last.ch_speed && was_fight) MEM[GA(0x91d38)] = 4;
    }
    /* toon sounds: the effects' sample rate */
    if (c->ch_toon) { if (RD32(GA(0x91d50)) != 0x4650) WR32(GA(0x91d50), 0x4650); }
    else if (last.ch_toon) WR32(GA(0x91d50), 11904);
    /* the clock: kept at the value of the round's start */
    if (c->ch_time) {
        static uint8_t hi = 9, lo = 0;
        uint8_t t = MEM[GA(0xa806a)], u = MEM[GA(0xa8069)];
        if (t * 10 + u > hi * 10 + lo || !last.ch_time) { hi = t; lo = u; }   /* a new round */
        if (t <= 9 && u <= 9 && (t != hi || u != lo)) { MEM[GA(0xa806a)] = hi; MEM[GA(0xa8069)] = lo; }
    }
    /* one hit: whoever gets hit (by player 1, or by anyone) goes to zero */
    if (c->ch_onehit) {
        int16_t h2 = (int16_t)RD16(GA(HP2)), h1 = (int16_t)RD16(GA(HP1));
        if (h2 > 0 && h2 < FULL) WR16(GA(HP2), 0);
        if (c->ch_onehit == 2 && h1 > 0 && h1 < FULL) WR16(GA(HP1), 0);
    }
    last = *c;
    was_fight = fight;
    /* diagnostics in pfd-log.txt: the game's pause */
    static uint8_t pause_was;
    uint8_t ps = MEM[GA(0x91d11)];
    if ((ps == 3) != (pause_was == 3)) fprintf(stderr, "game: %s (last key %02x, t=%u)\n", ps == 3 ? "paused" : "pause over", RD16(GA(0x91e12)), (unsigned)SDL_GetTicks());
    pause_was = ps;
}

/* the select screen's two hidden cells: Pain (GREATWHITEGUY, bit 1) and
 * Death (WIZARDRULES, bit 2). The game keeps them in PRAY.DEF (10 words, then
 * the bits, then [91e23]) and reads it back at the main menu, so the file is
 * written too. */
int cheats_unlock(void)
{
    MEM[GA(0x91e25)] |= 3; MEM[GA(0x91e23)] = 1;
    char p[1100]; size_t l = strlen(game_dir);
    snprintf(p, sizeof p, "%s%spray.def", game_dir, l && (game_dir[l - 1] == '/' || game_dir[l - 1] == '\\') ? "" : "/");
    FILE *f = fopen(p, "r+b");
    if (!f) { snprintf(p, sizeof p, "%s%sPRAY.DEF", game_dir, l && (game_dir[l - 1] == '/' || game_dir[l - 1] == '\\') ? "" : "/"); f = fopen(p, "r+b"); }
    if (!f) return 0;
    uint8_t d[22];
    int ok = fread(d, 1, 22, f) == 22;
    if (ok) { d[20] |= 3; d[21] = 1; fseek(f, 0, SEEK_SET); ok = fwrite(d, 1, 22, f) == 22; }
    fclose(f);
    return ok;
}
