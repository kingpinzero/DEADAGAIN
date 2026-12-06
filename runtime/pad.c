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
/* the moves a shoulder button can play, by the game's move id (the same ids
 * for every fighter; the names are ours: the game has none) */
static const uint32_t move_ids[PAD_NMOVES] = { 0, 0x9090, 0x9091, 0x9092, 0x9093, 0x2000, 0x2001, 0x3000, 0x3001, 0x3002, 0x9094, 0x9095 };
const char *const pad_move_names[PAD_NMOVES] = {
    "Off", "Special 1", "Special 2", "Special 3", "Special 4", "Move 2000", "Move 2001",
    "Move 3000", "Move 3001", "Move 3002", "Finisher 1", "Finisher 2" };
#define NMOVES PAD_NMOVES

/* the input codes of a move of player p's fighter; 0 if it has none */
static int move_codes(int p, uint32_t id, uint32_t *codes)
{
    for (int i = 0; i < 25; i++) {
        uint32_t e = A(move_tab[p]) + 32 * i;
        uint32_t n = RD32(e);
        if (n == 0 || n > 6 || RD32(e + 4) != id) continue;
        for (uint32_t k = 0; k < n; k++) codes[k] = RD32(e + 8 + 4 * k);
        return (int)n;
    }
    return 0;
}

/* "B D F + WK" style text for the menu (directions as seen facing right) */
int pad_move_text(int p, int slot_move, char *out, size_t n)
{
    uint32_t c[8]; int k = slot_move > 0 && slot_move < NMOVES ? move_codes(p, move_ids[slot_move], c) : 0;
    out[0] = 0;
    if (!k) return 0;
    size_t len = 0;
    for (int i = 0; i < k && len + 6 < n; i++) {
        const char *t = c[i] == 1 ? "U" : c[i] == 4 ? "D" : c[i] == 8 ? "B" : c[i] == 2 ? "F" :
                        c[i] == 0x1010 ? "1" : c[i] == 0x1020 ? "2" : c[i] == 0x1040 ? "3" : c[i] == 0x1080 ? "4" : "?";
        len += (size_t)snprintf(out + len, n - len, "%s%s", i ? " " : "", t);
    }
    return 1;
}

static void macro_start(int p, int slot_move)
{
    player_t *q = &pl[p];
    if (q->ncodes || slot_move <= 0 || slot_move >= NMOVES) return;
    int n = move_codes(p, move_ids[slot_move], q->codes);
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
