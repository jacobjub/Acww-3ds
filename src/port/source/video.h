#pragma once
#include "gx.h"
extern struct VideoStats { u64 wait, layers, scene, paint, ready, big; u32 frames, converted, painted, late, held, missed, lead, slowest, longest, chip; } video_stats; // times in system ticks; the last three: the worst since they were set to 0, in refreshes, us, us
#include <3ds.h>
// Builds 16 (two cores) and 17 (one) crashed the 3DS's kernel at start-up, inside svc 94. New in both: the drawing thread flushed the big
// textures and could do so in the middle of the game thread's svc 94. So: one thread at a time does cache work, whatever the core.
// spare_on: use the New 3DS's spare core. The normal way since build 22; not if L was held at the start.
extern bool spare_on;
extern LightLock cache_lock;
static inline void cache_begin(void) { LightLock_Lock(&cache_lock); }
static inline void cache_end(void) { LightLock_Unlock(&cache_lock); }
// A thread on the New 3DS's spare processor core if that is on and allowed; else on the game's own.
Thread spare_core(ThreadFunc f, void *arg, size_t stack, int prio, int *core);
extern int video_core;           // where the drawing thread runs; -2 = with the game
bool video_init(void);
void video_draw(const struct Scene *s);
void video_stop(void);           // draw nothing more; the screens can be used for text
void video_exit(void);
bool video_hold(void);         // HOME or closed lid: wait until nothing is being drawn; false if it does not stop
void video_go(void);
