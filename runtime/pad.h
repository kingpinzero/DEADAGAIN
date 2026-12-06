/* pad.h - gamepads and one-button moves (pad.c) */
#pragma once
#include <SDL.h>
#define PAD_NMOVES 13
extern const char *const pad_move_names[PAD_NMOVES];
void pad_init(void);
int  pad_event(const SDL_Event *ev);    /* 1 = a pad event, handled */
void pad_update(void);                  /* each pump: pad state -> the players' keys */
int  pad_move_text(int player, int move, char *out, size_t n);
int  pad_count(void);
int  pad_fighter_summary(int player, char *out, size_t n);
