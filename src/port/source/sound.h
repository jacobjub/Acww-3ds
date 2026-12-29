// Native replacement for the DS sound processor's program.
#pragma once
#include "core.h"
#define SND_RATE 32728.498f
void snd_init(void);
bool snd_message(u32 list);           // from the game: a command list; false = queue full
void snd_render(s16 *out, u32 n);     // audio thread: n stereo samples
bool snd_ready(void);                 // audio thread: has the game answered the last timer message?
bool snd_alarm(u32 *message);         // to the game: the next timer message
extern u32 snd_unknown;               // commands met that do nothing here
extern struct SndStats { u32 commands[35]; } snd_stats;
const s16 *snd_squares(void);
