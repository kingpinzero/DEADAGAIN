/* pad.c - gamepads (SDL GameController: XInput, DirectInput, PlayStation,
 * Switch...) and one-button special moves.
 *
 * A pad plays as a player by pressing that player's own keys, as configured in
 * the game (the key table at 0x91de2 for player 1, 0x91df6 for player 2):
 * d-pad / left stick = the four direction keys, X Y A B = the four attacks,
 * Start = Enter, Back = Esc, right stick click = the F1 menu.
 *
 * The shoulder buttons and triggers play a move of the fighter in one press.
 * The game reads each fighter's moves from its .WCF file into a table (player
 * 1 at 0x994d0, player 2 at 0x997f0: 25 entries of count, move id, up to six
 * input codes) and recognises them from the history of key presses. Input
 * codes: 1 up, 4 down, 8 / 2 the two horizontal directions (the game swaps
 * them with the side the fighter faces, in the per-key code table at 0x987c8
 * / 0x98840), 0x1010 0x1020 0x1040 0x1080 the four attacks. A macro presses,
 * for each code, the key that has that code right now, so moves work facing
 * either way; whether the move comes out is up to the game (distance for
 * finishers, and so on). */
#include "runtime.h"
#include "settings.h"
#include <SDL.h>
#include "pad.h"
#include "moves.h"

#define MAXPADS 4
static SDL_GameController *pads[MAXPADS];
static SDL_JoystickID pad_id[MAXPADS];

/* the game's per-player key data */
static const uint32_t key_scan[2] = { 0x91de2, 0x91df6 };   /* 8 x int16 scancodes */
static const uint32_t key_code[2] = { 0x987c8, 0x98840 };   /* 8 x 12-byte entries, code at +0 */
static const uint32_t move_tab[2] = { 0x994d0, 0x997f0 };   /* 25 x 32 bytes */

typedef struct {
    int held[12];          /* logical inputs now: 0-3 directions (keys 0-3), 4-7 attacks, 8 Enter, 9 Esc, 10 Y, 11 N */
    int sent[12];
    int sent_sc[12];       /* the scancode a held input went out as (released with the same one) */
    /* macro being played */
    uint32_t codes[8]; int ncodes, step, phase; uint64_t next;
    int macro_key;         /* key index pressed by the current step */
} player_t;
static player_t pl[2];

int cheats_in_main_menu(void);
static int scancode_of(int p, int k)
{
    static const int arrows[4] = { 0x48, 0x50, 0x4b, 0x4d };
    if (k == 8) return 0x1c;
    if (k == 9) return 0x01;
    if (k == 10) return 0x15;      /* Y and N: the "Continue? y/n" prompt reads only those */
    if (k == 11) return 0x31;
    /* the main menu (and its OPTIONS) moves with the arrow keys only */
    if (k < 4 && cheats_in_main_menu()) return arrows[k];
    return RD16(GA(key_scan[p]) + 2 * k) & 0x7f;
}

static void send(int p, int k, int down)
{
    int sc = down ? scancode_of(p, k) : pl[p].sent_sc[k];
    if (down) pl[p].sent_sc[k] = sc;
    if (!sc) return;
    static int logged;   /* diagnostics in pfd-log.txt: what the pads send */
    if (logged < 3000) { logged++; fprintf(stderr, "pad: player %d key %d scancode %02x %s (t=%u)\n", p + 1, k, sc, down ? "down" : "up", (unsigned)SDL_GetTicks()); }
    kbd_push((uint8_t)(sc | (down ? 0 : 0x80)));
}

/* ------------------------------------------------------------------ moves */
/* What a shoulder button can play. The game gives each move an id: specials
 * are 0x2000-0x3006 (which ones varies by fighter), 0x9090-0x9092 the killer
 * chain (start, then the 20- and 40-hit continuations), 0x9093 the combo
 * breaker, 0x9094 / 0x9095 the deadly and the idiot move (0x3007 / 0x3008 in
 * the files, renumbered by the game when it allows them). */
enum { M_OFF, M_SPECIAL1, M_SPECIAL6 = M_SPECIAL1 + 5, M_CHAIN, M_CHAIN20, M_CHAIN40, M_BREAKER, M_DEADLY, M_IDIOT };
const char *const pad_move_names[PAD_NMOVES] = {
    "Off", "Special 1", "Special 2", "Special 3", "Special 4", "Special 5", "Special 6",
    "Killer chain", "Killer chain: 20 hits", "Killer chain: 40 hits", "Combo breaker", "Deadly move", "Idiot move" };
#define NMOVES PAD_NMOVES

static int is_special(uint32_t id) { return id >= 0x2000 && id <= 0x3006; }

/* the table entry of a move of player p's fighter; -1 if none */
static int move_entry(int p, int m)
{
    int nspecial = 0;
    for (int i = 0; i < 25; i++) {
        uint32_t e = GA(move_tab[p]) + 32 * i, n = RD32(e), id = RD32(e + 4);
        if (n == 0 || n > 6) continue;
        if (is_special(id) && m >= M_SPECIAL1 && m <= M_SPECIAL6 && nspecial++ == m - M_SPECIAL1) return i;
        if ((m == M_CHAIN && id == 0x9090) || (m == M_CHAIN20 && id == 0x9091) || (m == M_CHAIN40 && id == 0x9092) ||
            (m == M_BREAKER && id == 0x9093) || (m == M_DEADLY && (id == 0x9094 || id == 0x3007)) ||
            (m == M_IDIOT && (id == 0x9095 || id == 0x3008))) return i;
    }
    return -1;
}

static int move_codes(int p, int m, uint32_t *codes)
{
    int i = move_entry(p, m);
    if (i < 0) return 0;
    uint32_t e = GA(move_tab[p]) + 32 * i, n = RD32(e);
    for (uint32_t k = 0; k < n; k++) codes[k] = RD32(e + 8 + 4 * k);
    return (int)n;
}

static const char *code_text(uint32_t c) { return moves_code_text(c); }
#define fighter_names moves_fighter_name

static int entry_text(int p, int i, char *in, size_t n)
{
    uint32_t e = GA(move_tab[p]) + 32 * i, k = RD32(e);
    size_t len = 0; in[0] = 0;
    if (k == 0 || k > 6) return 0;
    for (uint32_t j = 0; j < k; j++) len += (size_t)snprintf(in + len, n - len, "%s%s", j ? " " : "", code_text(RD32(e + 8 + 4 * j)));
    return 1;
}

/* does player p's table hold this named move, in the right role? */
static int has_named(int p, int f, int role, const char *inputs)
{
    char in[48];
    for (int i = 0; i < 25; i++) {
        uint32_t id = RD32(GA(move_tab[p]) + 32 * i + 4);
        if (moves_role(id) == role && entry_text(p, i, in, sizeof in) && !strcmp(in, inputs)) return 1;
    }
    (void)f;
    return 0;
}

/* which fighter player p is: the one whose named moves the table holds (the
 * game's own index variable isn't reliable in every mode); -1 if unknown */
static int fighter_of(int p)
{
    int score[12] = { 0 }, f, role; const char *in, *nm;
    for (int i = 0; moves_named(i, &f, &role, &in, &nm); i++) score[f] += has_named(p, f, role, in);
    int best = -1, bn = 2;
    for (f = 0; f < 12; f++) if (score[f] > bn) { bn = score[f]; best = f; }
    return best;
}

/* the panels' fighter for player p: the cursor of the select screen while it
 * is there, else the fighter whose moves are loaded for the fight; the last
 * one stays (VS screen, between rounds) */
int moves_panel_fighter(int p)
{
    static int last[2] = { -1, -1 };
    if (p < 0 || p > 1) return -1;
    /* select screen: each player's cursor is kept twice (P1 0xb1210 / 0xb1248,
     * P2 0xb1244 / 0xb126c), with -1 at 0xb1220; out of VS mode P2's is -1 */
    if ((int32_t)RD32(GA(0xb1220)) == -1) {
        int32_t p2 = (int32_t)RD32(GA(0xb1244)), p2b = (int32_t)RD32(GA(0xb126c));
        int p2ok = p2 == p2b && p2 >= 0 && p2 < 12;
        if (p == 0) {
            int32_t c = (int32_t)RD32(GA(0xb1210)), c2 = (int32_t)RD32(GA(0xb1248));
            if (c == c2 && c >= 0 && c < 12 && (p2 == -1 || p2ok)) return last[p] = c;
        } else if (p2ok) {
            int32_t c = (int32_t)RD32(GA(0xb1210)), c2 = (int32_t)RD32(GA(0xb1248));
            if (c == c2 && c >= 0 && c < 12) return last[p] = p2;
        }
    }
    int f = fighter_of(p);
    if (f >= 0) last[p] = f;
    return last[p];
}

/* "Will o' the Wisp   B D F SP" for the menu (directions as when facing right) */
int pad_move_text(int p, int m, char *out, size_t n)
{
    uint32_t c[8]; int k = m > 0 && m < NMOVES ? move_codes(p, m, c) : 0;
    out[0] = 0;
    if (!k) return 0;
    char in[48]; size_t len = 0;
    for (int i = 0; i < k; i++) len += (size_t)snprintf(in + len, sizeof in - len, "%s%s", i ? " " : "", code_text(c[i]));
    int f = fighter_of(p);
    int ent = move_entry(p, m); uint32_t id = ent >= 0 ? RD32(GA(move_tab[p]) + 32 * ent + 4) : 0;
    const char *name = f >= 0 ? moves_name(f, moves_role(id), in) : NULL;
    if (name) snprintf(out, n, "%s   %s", name, in); else snprintf(out, n, "%s", in);
    return 1;
}

/* "Anubis: 4 specials, killer chain, combo breaker, deadly and idiot move" */
int pad_fighter_summary(int p, char *out, size_t n)
{
    int f = fighter_of(p);
    out[0] = 0;
    if (f < 0 || move_entry(p, M_BREAKER) < 0) return 0;
    int sp = 0; while (sp < 6 && move_entry(p, M_SPECIAL1 + sp) >= 0) sp++;
    const char *ui_tr(const char *);
    size_t l = (size_t)snprintf(out, n, ui_tr("%s: %d specials"), fighter_names[f], sp);
    if (l < n) snprintf(out + l, n - l, "%s%s%s%s", move_entry(p, M_CHAIN) >= 0 ? ui_tr(", killer chain") : "", ui_tr(", combo breaker"),
                        move_entry(p, M_DEADLY) >= 0 ? ui_tr(", deadly move") : "", move_entry(p, M_IDIOT) >= 0 ? ui_tr(", idiot move") : "");
    return 1;
}

static void macro_start(int p, int slot_move)
{
    player_t *q = &pl[p];
    if (q->ncodes || slot_move <= 0 || slot_move >= NMOVES) return;
    int n = move_codes(p, slot_move, q->codes);
    if (!n) return;
    /* let go of everything the pad holds first */
    for (int k = 0; k < 10; k++) if (q->sent[k]) { send(p, k, 0); q->sent[k] = 0; }
    q->ncodes = n; q->step = 0; q->phase = 0; q->next = plat_ticks_us() + 30000;
}

static void macro_run(int p, uint64_t now)
{
    player_t *q = &pl[p];
    if (!q->ncodes || now < q->next) return;
    if (q->phase == 0) {                      /* press the key that has this code now */
        q->macro_key = -1;
        for (int k = 0; k < 8; k++)
            if (RD32(GA(key_code[p]) + 12 * k) == q->codes[q->step]) { q->macro_key = k; break; }
        if (q->macro_key >= 0) send(p, q->macro_key, 1);
        q->phase = 1; q->next = now + 45000;
    } else {                                  /* release, next code */
        if (q->macro_key >= 0) send(p, q->macro_key, 0);
        q->phase = 0; q->next = now + 35000;
        if (++q->step >= q->ncodes) q->ncodes = 0;
    }
}

/* ------------------------------------------------------------------ pads */
void pad_init(void)
{
    SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER);
    /* extra mappings for pads SDL doesn't know (community file, optional) */
    char *base = SDL_GetBasePath(); char path[1100];
    snprintf(path, sizeof path, "%sgamecontrollerdb.txt", base ? base : "");
    SDL_free(base);
    int n = SDL_GameControllerAddMappingsFromFile(path);
    if (n > 0) fprintf(stderr, "pads: %d mappings from %s\n", n, path);
    SDL_GameControllerEventState(SDL_ENABLE);
}

static void pad_open(int device)
{
    if (!SDL_IsGameController(device)) return;
    for (int i = 0; i < MAXPADS; i++) if (!pads[i]) {
        pads[i] = SDL_GameControllerOpen(device);
        if (pads[i]) {
            pad_id[i] = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pads[i]));
            fprintf(stderr, "pad %d: %s\n", i + 1, SDL_GameControllerName(pads[i]));
        }
        return;
    }
}

/* SDL events for pads; returns 1 if it was one */
int pad_event(const SDL_Event *ev)
{
    if (ev->type == SDL_CONTROLLERDEVICEADDED) { pad_open(ev->cdevice.which); return 1; }
    if (ev->type == SDL_CONTROLLERDEVICEREMOVED) {
        for (int i = 0; i < MAXPADS; i++) if (pads[i] && pad_id[i] == ev->cdevice.which) {
            SDL_GameControllerClose(pads[i]); pads[i] = NULL;
            fprintf(stderr, "pad %d removed\n", i + 1);
        }
        return 1;
    }
    if (ev->type == SDL_CONTROLLERBUTTONDOWN) {
        int b = ev->cbutton.button;
        if (b == SDL_CONTROLLER_BUTTON_RIGHTSTICK) { extern void plat_toggle_menu(void); plat_toggle_menu(); return 1; }
        if (menu_open) {
            int sc = b == SDL_CONTROLLER_BUTTON_DPAD_UP ? SDL_SCANCODE_UP : b == SDL_CONTROLLER_BUTTON_DPAD_DOWN ? SDL_SCANCODE_DOWN :
                     b == SDL_CONTROLLER_BUTTON_DPAD_LEFT ? SDL_SCANCODE_LEFT : b == SDL_CONTROLLER_BUTTON_DPAD_RIGHT ? SDL_SCANCODE_RIGHT :
                     b == SDL_CONTROLLER_BUTTON_A ? SDL_SCANCODE_RETURN : b == SDL_CONTROLLER_BUTTON_B ? SDL_SCANCODE_ESCAPE :
                     b == SDL_CONTROLLER_BUTTON_START ? SDL_SCANCODE_ESCAPE :
                     b == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER ? SDL_SCANCODE_TAB : b == SDL_CONTROLLER_BUTTON_LEFTSHOULDER ? SDL_SCANCODE_PAGEUP : 0;
            if (sc) menu_key(sc, 0);
        }
        return 1;
    }
    return ev->type == SDL_CONTROLLERBUTTONUP || ev->type == SDL_CONTROLLERAXISMOTION;
}

int pad_count(void) { int n = 0; for (int i = 0; i < MAXPADS; i++) n += pads[i] != NULL; return n; }

/* which player a pad controls: settings pad1/pad2 (0 off, 1 player 1, 2 player 2) */
static int pad_player(int i)
{
    int v = i == 0 ? cfg.pad1 : i == 1 ? cfg.pad2 : 0;
    return v - 1;
}

/* A player's key that is also one of the game's own keys (P pauses, Esc quits,
 * Enter confirms) can't be used to play: the game reacts to it whoever presses
 * it. Such keys (they come from OPTIONS, saved in KEY.MAP) are moved to free
 * scan codes that no keyboard has, so the pads still play them and the game
 * doesn't pause; on the keyboard that key must be chosen again in OPTIONS. */
static void fix_key_conflicts(void)
{
    static const char *const what[8] = { "up", "down", "left", "right", "attack 1", "attack 2", "attack 3", "attack 4" };
    for (int p = 0; p < 2; p++)
        for (int k = 0; k < 8; k++) {
            uint32_t a = GA(key_scan[p]) + 2 * k;
            int sc = RD16(a);
            if (sc != 0x19 && sc != 0x01 && sc != 0x1c) continue;
            int free_sc = 0x60 + p * 8 + k;   /* not on any keyboard */
            WR16(a, (uint16_t)free_sc);
            fprintf(stderr, "keys: player %d %s was %s, a key the game also uses (%s): moved to a free code; "
                    "on the keyboard choose another key in OPTIONS\n", p + 1, what[k],
                    sc == 0x19 ? "P" : sc == 0x01 ? "Esc" : "Enter", sc == 0x19 ? "pause" : sc == 0x01 ? "quit" : "confirm");
        }
}

/* Vibration: a pad shakes when its player takes a hit, more for a bigger one,
 * and longer for a knock-out. The game keeps each fighter's health as an int16
 * (91 = full): P1 at 0x9bd1f, P2 at 0x9b3cb. */
static void rumble_hits(void)
{
    static const uint32_t hp_addr[2] = { 0x9bd1f, 0x9b3cb };
    static int16_t prev[2] = { -1, -1 };
    int cheats_in_game(void);
    int fight = cheats_in_game();
    for (int p = 0; p < 2; p++) {
        int16_t h = fight ? (int16_t)RD16(GA(hp_addr[p])) : -1;
        if (h < 0 || h > 0x5b) { prev[p] = -1; continue; }
        if (prev[p] > 0 && h < prev[p] && cfg.rumble) {
            int dmg = prev[p] - h, ko = h == 0;
            uint16_t lo = (uint16_t)(ko ? 0xffff : dmg * 0x1400 + 0x2800 > 0xffff ? 0xffff : dmg * 0x1400 + 0x2800);
            uint16_t hi = (uint16_t)(ko ? 0xc000 : lo / 2);
            Uint32 ms = ko ? 700 : (Uint32)(90 + dmg * 12 > 350 ? 350 : 90 + dmg * 12);
            if (getenv("PFD_RUMBLELOG")) fprintf(stderr, "rumble: player %d hit %d -> %d, %04x/%04x %ums\n", p + 1, prev[p], h, lo, hi, (unsigned)ms);
            for (int i = 0; i < MAXPADS; i++)
                if (pads[i] && pad_player(i) == p) SDL_GameControllerRumble(pads[i], lo, hi, ms);
        }
        prev[p] = h;
    }
}

void pad_update(void)
{
    uint64_t now = plat_ticks_us();
    fix_key_conflicts();
    rumble_hits();
    int want[2][12] = { { 0 } }, used[2] = { 0, 0 };
    int cheats_in_game(void);
    int fight = cheats_in_game();
    if (!menu_open) for (int i = 0; i < MAXPADS; i++) {
        SDL_GameController *c = pads[i];
        int p = pad_player(i);
        if (!c || p < 0) continue;
        used[p] = 1;
        int *w = want[p];
        int lx = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTX), ly = SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTY);
        const int dz = 14000;
        w[0] |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_UP) || ly < -dz;
        w[1] |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_DOWN) || ly > dz;
        w[2] |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_LEFT) || lx < -dz;
        w[3] |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_RIGHT) || lx > dz;
        /* X Y = the first two attacks, A B = the other two (punches above, kicks below) */
        w[4] |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_X);
        w[5] |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_Y);
        w[6] |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_A);
        w[7] |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_B);
        w[8] |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_START);
        w[9] |= SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_BACK);
        /* during a game Start and Back also answer the continue prompt (Y / N);
           they go out after Enter / Esc, so they are the last key pressed */
        if (fight) { w[10] |= w[8]; w[11] |= w[9]; }
        /* one-button moves, on press */
        static int prev[MAXPADS][4];
        int sh[4] = {
            SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_LEFTSHOULDER),
            SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER),
            SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 16000,
            SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 16000 };
        const int slot[4] = { cfg.move_l1, cfg.move_r1, cfg.move_l2, cfg.move_r2 };
        for (int s = 0; s < 4; s++) {
            if (sh[s] && !prev[i][s]) macro_start(p, slot[s]);
            prev[i][s] = sh[s];
        }
    }
    for (int p = 0; p < 2; p++) {
        player_t *q = &pl[p];
        if (q->ncodes) { macro_run(p, now); continue; }
        if (!used[p] && !menu_open) {
            /* no pad for this player: release what a pad held */
            for (int k = 0; k < 12; k++) if (q->sent[k]) { send(p, k, 0); q->sent[k] = 0; }
            continue;
        }
        for (int k = 0; k < 12; k++)
            if (want[p][k] != q->sent[k]) { send(p, k, want[p][k]); q->sent[k] = want[p][k]; }
    }
}

/* automated tests (PFD_SCRIPT codes f0-f3: player 1 plays the move of L1 R1 L2 R2) */
void pad_test_move(int slot)
{
    const int m[4] = { cfg.move_l1, cfg.move_r1, cfg.move_l2, cfg.move_r2 };
    macro_start(0, m[slot & 3]);
}

/* automated tests: a virtual pad driven by PFD_SCRIPT codes e0-ee, each one
   toggling SDL game controller button (code - 0xe0) */
void pad_test_button(int b)
{
    static int jid = -1; static SDL_Joystick *vj; static int state[16];
    if (jid < 0) {
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");   /* no window focus in tests */
        if (!SDL_WasInit(SDL_INIT_GAMECONTROLLER)) pad_init();           /* headless runs skip it */
        SDL_VirtualJoystickDesc d; SDL_zero(d);
        d.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION; d.type = SDL_JOYSTICK_TYPE_GAMECONTROLLER;
        d.naxes = SDL_CONTROLLER_AXIS_MAX; d.nbuttons = SDL_CONTROLLER_BUTTON_MAX; d.name = "PFD test pad";
        jid = SDL_JoystickAttachVirtualEx(&d);
        if (jid < 0) { fprintf(stderr, "test pad: %s\n", SDL_GetError()); return; }
        vj = SDL_JoystickOpen(jid);
        pad_open(jid);
        fprintf(stderr, "test pad attached\n");
    }
    if (b < 0 || b >= 16 || !vj) return;
    state[b] = !state[b];
    SDL_JoystickSetVirtualButton(vj, b, (Uint8)state[b]);
    SDL_JoystickUpdate();
    fprintf(stderr, "test pad: button %d %s\n", b, state[b] ? "down" : "up");
}
