/* moves.c - the fighters' moves: read from their .WCF files, named.
 *
 * Every fighter file holds its move table at 0x3fba: 25 entries of 32 bytes
 * (count, id, up to 6 codes). Codes: 1 up, 4 down, 8 back, 2 forward (as when
 * facing right), 0x1010 / 0x1020 fast / strong punch, 0x1040 / 0x1080 fast /
 * strong kick. Ids: 0x2000-0x3006 specials, 0x9090 the killer chain's opening,
 * 0x9091 / 0x9092 its 20 and 40 hit continuations, 0x9093 the combo breaker,
 * 0x3007 / 0x3008 the deadly and the idiot move (0x9094 / 0x9095 once the game
 * allows them). The game copies the table to memory for the fight (pad.c reads
 * it there); the move panels read the file, so they work on the select screen.
 *
 * Names: the manual's, and for the moves it leaves out the game's own hint
 * screens (FLICK.INS / FLOCK.INS, shortened to a name). */
#include "runtime.h"
#include "moves.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>

const char *const moves_fighter_name[12] = { "Chtulhu", "Sir Maelstrom", "Painbringer", "Murgan", "Pantera", "Anubi",
                                             "Jan Fun", "Uriel", "Wolfrich", "Xenobius", "Pain", "Death" };
static const char *const files[12] = { "CTULU", "MAEL", "PAINB", "MURGAN", "PANT", "ANUBI", "JANFUN", "URIEL", "WOLF", "XENO", "PAIN", "DEATH" };
/* from the fighter cards (SCHEDE.INS) */
const char *const moves_fighter_title[2][12] = {
    { "Great Ancient", "Knight", "Robot", "Succubus to Astaroth", "Ex rock star", "Egyptian God", "Master of martial arts",
      "Renegade angel", "Viking", "Wizard", "Elemental of Pain", "Final character" },
    { "Grande Antico", "Cavaliere", "Robot", "Succube di Astaroth", "Ex rock star", "Dio egizio", "Maestro di arti marziali",
      "Angelo rinnegato", "Vichingo", "Mago", "Elementale del Dolore", "Boss finale" },
};

typedef struct { int fighter, role; const char *inputs, *name; } named_t;
static const named_t names[] = {
    { 0, MR_SPECIAL, "B D F SP", "Slime Spit" }, { 0, MR_CHAIN, "F D B SK", "Strangler Tentacles" },
    { 0, MR_CHAIN20, "F D B HP", "Worm Bite" }, { 0, MR_CHAIN40, "B D F HK", "External Gods" },
    { 0, MR_SPECIAL, "B D F HP", "Touchless Stun" }, { 0, MR_SPECIAL, "D F D HK", "Invisible God" },
    { 0, MR_DEADLY, "B F B F SP SK", "Fishy Smell" }, { 0, MR_IDIOT, "B F B F HP HK", "Tentacle Makeover" },

    { 1, MR_SPECIAL, "B D F D B HP", "Mega Adze" }, { 1, MR_CHAIN, "F D B SK", "Ancient Magic" },
    { 1, MR_CHAIN20, "D F D B SP", "Knight of Hell" }, { 1, MR_SPECIAL, "D B SP SP", "Electrified" },
    { 1, MR_SPECIAL, "B F B HP", "Ghost Punches" }, { 1, MR_DEADLY, "F B SK SK HK HK", "Killer Ghost" },
    { 1, MR_IDIOT, "HP HP HP HP HP HP", "Head in his Hands" },

    { 2, MR_SPECIAL, "B D F SP", "Laser Smash" }, { 2, MR_SPECIAL, "B D F HP", "Thunder Ball" },
    { 2, MR_CHAIN, "F D B SP", "Thunder Slash" }, { 2, MR_SPECIAL, "F B F SK", "Thunder Kick" },
    { 2, MR_SPECIAL, "F D F HK", "Quake Kick" }, { 2, MR_CHAIN20, "F D B SK", "Shocking Electro Death" },
    { 2, MR_CHAIN40, "B F B F HK", "Total K.O." }, { 2, MR_DEADLY, "D D D SK SK SK", "Painbringer Rules" },
    { 2, MR_IDIOT, "D D SP HP SK HK", "Dumping" },

    { 3, MR_SPECIAL, "B F B F HK", "Demon Roll" }, { 3, MR_SPECIAL, "B D B HK", "Life Mastering" },
    { 3, MR_CHAIN, "D F HK", "Astaroth's Rage" }, { 3, MR_SPECIAL, "B D F HP", "Blow out of Hell" },
    { 3, MR_SPECIAL, "F D F HP", "Big Big Punch" }, { 3, MR_CHAIN20, "B D F SK", "Lucifer's Curse" },
    { 3, MR_CHAIN40, "D B D F SP", "Satan's Revenge" }, { 3, MR_DEADLY, "F D B SP SP SP", "Greater Demons" },
    { 3, MR_IDIOT, "SP SP SP HP HP HP", "Groucho from Hell" },

    { 4, MR_SPECIAL, "B D F HP", "Lethal Blades" }, { 4, MR_SPECIAL, "B D F SP", "Knife of Doom" },
    { 4, MR_CHAIN, "F D B SP", "Psycho Maniac" }, { 4, MR_SPECIAL, "F D F HK", "Spin Me Round" },
    { 4, MR_SPECIAL, "D D F SK", "Traitress Slide" }, { 4, MR_SPECIAL, "B F SP", "Sharp Claws" },
    { 4, MR_CHAIN20, "B D F SK", "Killer Heart" }, { 4, MR_CHAIN40, "D D B F HK", "Blood Bath" },
    { 4, MR_DEADLY, "F D B HP HP HP", "Rip Ya in Pieces" }, { 4, MR_IDIOT, "F D B SK SK SK", "Musik Kan Kill" },

    { 5, MR_SPECIAL, "B D F SP", "Will o' the Wisp" }, { 5, MR_SPECIAL, "B D F HK", "Jackal Kick" },
    { 5, MR_CHAIN, "B D F HP", "Sphinx Enigma" }, { 5, MR_SPECIAL, "F D B SP", "Pyramid Spin" },
    { 5, MR_SPECIAL, "F D F HK", "Where the Nile Forks" }, { 5, MR_CHAIN20, "D F D F HP", "Black Pyramid" },
    { 5, MR_CHAIN40, "D F D F HK", "Buried Alive" }, { 5, MR_DEADLY, "B F SK HK SK HK", "Call of Ra" },
    { 5, MR_IDIOT, "B F SP HP SP HP", "Death from Above" },

    { 6, MR_SPECIAL, "B D F SP", "Dragon Flame" }, { 6, MR_SPECIAL, "B D F HK HK", "Power of Chi" },
    { 6, MR_SPECIAL, "B F HP", "Dragon's Tail" }, { 6, MR_SPECIAL, "F D D F HK", "Little Dragons" },
    { 6, MR_CHAIN20, "B F B F HK", "Tiger Roar" }, { 6, MR_CHAIN40, "F B HP HP HP", "Dragon's Breath" },
    { 6, MR_DEADLY, "F B SK SK HK HK", "Five Fingers of Violence" }, { 6, MR_IDIOT, "HP HP HP HP HP HP", "Foot Elephantiasis" },

    { 7, MR_SPECIAL, "B D F HP", "Blade's Attack" }, { 7, MR_SPECIAL, "F D F HK", "Wings of Death" },
    { 7, MR_CHAIN, "B D B SK", "Apocalypse" }, { 7, MR_SPECIAL, "D D F B SP", "Gabriel's Spirit" },
    { 7, MR_SPECIAL, "B F B HK", "Angel Kick" }, { 7, MR_CHAIN20, "D F D HK", "Wrath of God" },
    { 7, MR_CHAIN40, "B D B HK HK", "Armageddon" }, { 7, MR_DEADLY, "B F B F HP HP", "Talk with Gabriel" },
    { 7, MR_IDIOT, "SK SK SP SP HP HK", "AngelBra" },

    { 8, MR_SPECIAL, "F B F SP", "Hammer Stroke" }, { 8, MR_CHAIN, "D B F SK", "Thunder of Thor" },
    { 8, MR_SPECIAL, "B D F SP", "Viking's Spirit" }, { 8, MR_SPECIAL, "F D B SK", "Viking Slide" },
    { 8, MR_CHAIN20, "F D B HP", "Odin's Wrath" }, { 8, MR_CHAIN40, "D F D B HK", "Asgard's Revenge" },
    { 8, MR_DEADLY, "B F SK SK HK HK", "Viking Wit" }, { 8, MR_IDIOT, "SP HP SK HK SP HP", "Hammer Play" },

    { 9, MR_SPECIAL, "D B F HP", "Spectral Globe" }, { 9, MR_SPECIAL, "D B F SP", "Holographic Blow" },
    { 9, MR_CHAIN, "F D B SP", "Icy Hurricane" }, { 9, MR_SPECIAL, "B F B HK", "Odin's Key" },
    { 9, MR_SPECIAL, "F D F HP", "Magical Ascension" }, { 9, MR_SPECIAL, "B F B F SK", "Deceiving Kick" },
    { 9, MR_CHAIN20, "D D B F HP", "Magical Projection" }, { 9, MR_CHAIN40, "D D B F HK", "Eternal Strike" },
    { 9, MR_DEADLY, "HK SK HP SP SP SP", "Mage's Punishment" }, { 9, MR_IDIOT, "D F D F SK SK", "Rabbit in the Hat" },

    { 10, MR_SPECIAL, "F B F SP HP", "Feel the Pain" }, { 10, MR_SPECIAL, "B D F SK", "Agony" },
    { 10, MR_SPECIAL, "F D B HP", "Suffering" }, { 10, MR_CHAIN, "F D F B SP", "Slow Agony" },
    { 10, MR_CHAIN20, "D F B HK", "Distance of Death" }, { 10, MR_CHAIN40, "B F B SK", "Eternal Pain" },
    { 10, MR_BREAKER, "F D F HP", "Breaking the Rules" },

    { 11, MR_SPECIAL, "B D F HP", "Rock'n Roll Death" }, { 11, MR_SPECIAL, "D B F SP", "Deadly Slide" },
    { 11, MR_SPECIAL, "F D B HP", "Smoking Kills" }, { 11, MR_SPECIAL, "F D B SP", "Beam Me Up" },
    { 11, MR_CHAIN, "F D B HK", "Damned Crypt" }, { 11, MR_CHAIN20, "D D F SP", "Worms of Earth" },
    { 11, MR_CHAIN40, "B D F HK", "The Final Scythe" }, { 11, MR_BREAKER, "F B F SK", "Break!" },
};

int moves_role(uint32_t id)
{
    if (id >= 0x2000 && id <= 0x3006) return MR_SPECIAL;
    switch (id) {
    case 0x9090: return MR_CHAIN;
    case 0x9091: return MR_CHAIN20;
    case 0x9092: return MR_CHAIN40;
    case 0x9093: return MR_BREAKER;
    case 0x3007: case 0x9094: return MR_DEADLY;
    case 0x3008: case 0x9095: return MR_IDIOT;
    }
    return -1;
}

const char *moves_code_text(uint32_t c)
{
    return c == 1 ? "U" : c == 4 ? "D" : c == 8 ? "B" : c == 2 ? "F" :
           c == 0x1010 ? "SP" : c == 0x1020 ? "HP" : c == 0x1040 ? "SK" : c == 0x1080 ? "HK" : "?";
}

void moves_inputs_text(const move_t *m, char *out, size_t n)
{
    size_t len = 0; out[0] = 0;
    for (int j = 0; j < m->n; j++) len += (size_t)snprintf(out + len, n - len, "%s%s", j ? " " : "", moves_code_text(m->codes[j]));
}

const char *moves_name(int fighter, int role, const char *inputs)
{
    for (size_t i = 0; i < sizeof names / sizeof *names; i++)
        if (names[i].fighter == fighter && names[i].role == role && !strcmp(names[i].inputs, inputs)) return names[i].name;
    return NULL;
}

int moves_named(int i, int *fighter, int *role, const char **inputs, const char **name)
{
    if (i < 0 || (size_t)i >= sizeof names / sizeof *names) return 0;
    *fighter = names[i].fighter; *role = names[i].role; *inputs = names[i].inputs; *name = names[i].name;
    return 1;
}

/* the table of fighter f from its file, in table order; cached */
int moves_of(int f, move_t *out, int max)
{
    static move_t cache[12][25]; static int cached[12];   /* count + 1 */
    if (f < 0 || f >= 12) return 0;
    if (!cached[f]) {
        char path[1100];
        size_t l = strlen(game_dir);
        snprintf(path, sizeof path, "%s%s%s.WCF", game_dir, l && (game_dir[l - 1] == '/' || game_dir[l - 1] == '\\') ? "" : "/", files[f]);
        FILE *fp = fopen(path, "rb");
        if (!fp) {   /* lower case names (Linux copies) */
            char *b = strrchr(path, '/'); if (!b) b = path;
            for (char *c = b; *c; c++) if (*c >= 'A' && *c <= 'Z') *c += 32;
            fp = fopen(path, "rb");
        }
        uint8_t raw[25 * 32];
        int n = 0;
        if (fp && !fseek(fp, 0x3fba, SEEK_SET) && fread(raw, 1, sizeof raw, fp) == sizeof raw) {
            for (int i = 0; i < 25; i++) {
                const uint8_t *e = raw + 32 * i;
                uint32_t k, id; memcpy(&k, e, 4); memcpy(&id, e + 4, 4);
                if (k == 0 || k > 6 || moves_role(id) < 0) continue;
                move_t *m = &cache[f][n++];
                m->id = id; m->role = moves_role(id); m->n = (int)k;
                for (uint32_t j = 0; j < k; j++) memcpy(&m->codes[j], e + 8 + 4 * j, 4);
                char in[64]; moves_inputs_text(m, in, sizeof in);
                m->name = moves_name(f, m->role, in);
            }
        }
        if (fp) fclose(fp);
        if (!n) return 0;    /* not cached: tried again later */
        cached[f] = n + 1;
    }
    int n = cached[f] - 1;
    if (n > max) n = max;
    memcpy(out, cache[f], sizeof *out * (size_t)n);
    return n;
}
