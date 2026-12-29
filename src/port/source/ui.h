// The bottom screen while walking around: town map, player marker and touch buttons, drawn at 320x240.
#pragma once
#include "core.h"
#define UI_W 320
#define UI_H 240
bool ui_hold(void);              // the game is sliding a menu in or out: keep the town picture on top as it is
bool ui_sky(void);               // the player looks up at the sky
bool ui_update(void);            // game's thread, once per picture; true = show the panel instead of the game's screen
void ui_paint(u32 *out, const u32 *xs, const u32 *ys); // bring a picture up to date; pixel (x, y) is out[xs[x] + ys[y]]
u32 ui_touch(u32 touch, u32 *buttons); // touch in DS form; returns what the game may see of it, adds held buttons
