/* moves.h - the fighters' moves (moves.c) */
#pragma once
#include <stdint.h>
#include <stddef.h>

enum { MR_SPECIAL, MR_CHAIN, MR_CHAIN20, MR_CHAIN40, MR_BREAKER, MR_DEADLY, MR_IDIOT };
typedef struct { uint32_t id; int role, n; uint32_t codes[6]; const char *name; } move_t;

extern const char *const moves_fighter_name[12];
extern const char *const moves_fighter_title[2][12];
int moves_role(uint32_t id);                       /* -1 = not a move to list */
const char *moves_code_text(uint32_t code);        /* U D B F SP HP SK HK */
void moves_inputs_text(const move_t *m, char *out, size_t n);
const char *moves_name(int fighter, int role, const char *inputs);
int moves_named(int i, int *fighter, int *role, const char **inputs, const char **name);
int moves_of(int fighter, move_t *out, int max);  /* from the fighter's .WCF */
int moves_panel_fighter(int player);               /* panels: who player 0/1 is now, -1 = nobody yet */
