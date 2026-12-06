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

#define MAXPADS 4
static SDL_GameController *pads[MAXPADS];
static SDL_JoystickID pad_id[MAXPADS];

/* the game's per-player key data */
static const uint32_t key_scan[2] = { 0x91de2, 0x91df6 };   /* 8 x int16 scancodes */
static const uint32_t key_code[2] = { 0x987c8, 0x98840 };   /* 8 x 12-byte entries, code at +0 */
static const uint32_t move_tab[2] = { 0x994d0, 0x997f0 };   /* 25 x 32 bytes */

typedef struct {
    int held[12];          /* logical inputs now: 0-3 directions (keys 0-3), 4-7 attacks, 8 Enter, 9 Esc */
    int sent[12];
    /* macro being played */
    uint32_t codes[8]; int ncodes, step, phase; uint64_t next;
    int macro_key;         /* key index pressed by the current step */
} player_t;
static player_t pl[2];

static int scancode_of(int p, int k)
{
    if (k == 8) return 0x1c;
    if (k == 9) return 0x01;
    return RD16(A(key_scan[p]) + 2 * k) & 0x7f;
}

static void send(int p, int k, int down)
{
    int sc = scancode_of(p, k);
    if (!sc) return;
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
        uint32_t e = A(move_tab[p]) + 32 * i, n = RD32(e), id = RD32(e + 4);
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
    uint32_t e = A(move_tab[p]) + 32 * i, n = RD32(e);
    for (uint32_t k = 0; k < n; k++) codes[k] = RD32(e + 8 + 4 * k);
    return (int)n;
}

/* names from the game's manual, matched by the inputs the fighter's file
 * really has (the manual and the move lists online have some wrong ones) */
static const char *const fighter_names[12] = { "Cthulhu", "Sir Maelstrom", "Painbringer", "Murgan", "Pantera", "Anubis",
                                               "Jan Fun", "Uriel", "Wolfrich", "Xenobius", "Pain", "Death" };
/* chain = 1: the killer chain's opening (id 0x9090), else a special */
static const struct { int fighter; const char *inputs, *name; int chain; } manual[] = {
    { 0, "B D F SP", "Slime Spit" }, { 0, "F D B SK", "Strangler Tentacles", 1 },
    { 1, "B D F D B HP", "Mega Adze" }, { 1, "F D B SK", "Ancient Magic", 1 },
    { 2, "B D F SP", "Laser Smash" }, { 2, "B D F HP", "Thunder Ball" }, { 2, "F D B SP", "Thunder Slash", 1 },
    { 3, "B F B F HK", "Demon Roll" }, { 3, "B D B HK", "Life Mastering" }, { 3, "D F HK", "Astaroth's Rage", 1 },
    { 4, "B D F HP", "Lethal Blades" }, { 4, "B D F SP", "Knife of Doom" }, { 4, "F D B SP", "Psycho Maniac", 1 },
    { 5, "B D F SP", "Will o' the Wisp" }, { 5, "B D F HK", "Jackal Kick" }, { 5, "B D F HP", "Sphinx Enigma", 1 },
    { 6, "B D F SP", "Dragon Flame" }, { 6, "B D F HK HK", "Power of Chi" }, { 6, "B F HP", "Dragon's Tail" },
    { 7, "B D F HP", "Blade's Attack" }, { 7, "F D F HK", "Wings of Death" }, { 7, "B D B SK", "Apocalypse", 1 },
    { 8, "F B F SP", "Hammer Stroke" }, { 8, "D B F SK", "Thunder of Thor", 1 },
    { 9, "D B F HP", "Spectral Globe" }, { 9, "D B F SP", "Holographic Blow" }, { 9, "F D B SP", "Icy Hurricane", 1 },
};

static const char *code_text(uint32_t c)
{
    return c == 1 ? "U" : c == 4 ? "D" : c == 8 ? "B" : c == 2 ? "F" :
           c == 0x1010 ? "SP" : c == 0x1020 ? "HP" : c == 0x1040 ? "SK" : c == 0x1080 ? "HK" : "?";
}

static int entry_text(int p, int i, char *in, size_t n)
{
    uint32_t e = A(move_tab[p]) + 32 * i, k = RD32(e);
    size_t len = 0; in[0] = 0;
    if (k == 0 || k > 6) return 0;
    for (uint32_t j = 0; j < k; j++) len += (size_t)snprintf(in + len, n - len, "%s%s", j ? " " : "", code_text(RD32(e + 8 + 4 * j)));
    return 1;
}

/* which fighter player p is: the one whose manual moves the table holds (the
 * game's own index variable isn't reliable in every mode); -1 if unknown */
/* does player p's table hold this manual move, in the right role? */
static int has_manual(int p, size_t m)
{
    char in[48];
    for (int i = 0; i < 25; i++) {
        uint32_t id = RD32(A(move_tab[p]) + 32 * i + 4);
        if ((manual[m].chain ? id == 0x9090 : is_special(id)) && entry_text(p, i, in, sizeof in) && !strcmp(in, manual[m].inputs)) return 1;
    }
    return 0;
}

/* which fighter player p is: the one whose manual moves the table holds (the
 * game's own index variable isn't reliable in every mode); -1 if unknown */
static int fighter_of(int p)
{
    int best = -1, bn = 1;
    for (int f = 0; f < 12; f++) {
        int n = 0;
        for (size_t m = 0; m < sizeof manual / sizeof *manual; m++) if (manual[m].fighter == f) n += has_manual(p, m);
        if (n > bn) { bn = n; best = f; }
    }
    if (best < 0) {   /* Pain and Death have no names in the manual */
        int f = (int16_t)RD16(A(p ? 0xa7ee6 : 0xa7ee8));
        if (f == 10 || f == 11) best = f;
    }
    return best;
}

/* "Will o' the Wisp   B D F SP" for the menu (directions as when facing right) */
int pad_move_text(int p, int m, char *out, size_t n)
{
    uint32_t c[8]; int k = m > 0 && m < NMOVES ? move_codes(p, m, c) : 0;
    out[0] = 0;
    if (!k) return 0;
    char in[48]; size_t len = 0;
    for (int i = 0; i < k; i++) len += (size_t)snprintf(in + len, sizeof in - len, "%s%s", i ? " " : "", code_text(c[i]));
    const char *name = NULL; int f = fighter_of(p);
    int ent = move_entry(p, m); uint32_t id = ent >= 0 ? RD32(A(move_tab[p]) + 32 * ent + 4) : 0;
    for (size_t i = 0; i < sizeof manual / sizeof *manual; i++)
        if (manual[i].fighter == f && !strcmp(manual[i].inputs, in) && (manual[i].chain ? id == 0x9090 : is_special(id))) name = manual[i].name;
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
    snprintf(out, n, "%s: %d specials%s%s%s%s", fighter_names[f], sp, move_entry(p, M_CHAIN) >= 0 ? ", killer chain" : "",
             ", combo breaker", move_entry(p, M_DEADLY) >= 0 ? ", deadly move" : "", move_entry(p, M_IDIOT) >= 0 ? ", idiot move" : "");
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
            if (RD32(A(key_code[p]) + 12 * k) == q->codes[q->step]) { q->macro_key = k; break; }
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

void pad_update(void)
{
    uint64_t now = plat_ticks_us();
    int want[2][12] = { { 0 } }, used[2] = { 0, 0 };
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
            for (int k = 0; k < 10; k++) if (q->sent[k]) { send(p, k, 0); q->sent[k] = 0; }
            continue;
        }
        for (int k = 0; k < 10; k++)
            if (want[p][k] != q->sent[k]) { send(p, k, want[p][k]); q->sent[k] = want[p][k]; }
    }
}

/* automated tests (PFD_SCRIPT codes f0-f3: player 1 plays the move of L1 R1 L2 R2) */
void pad_test_move(int slot)
{
    const int m[4] = { cfg.move_l1, cfg.move_r1, cfg.move_l2, cfg.move_r2 };
    macro_start(0, m[slot & 3]);
}
