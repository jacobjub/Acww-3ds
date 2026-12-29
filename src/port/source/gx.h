#pragma once
#include "core.h"
#define GX_VERTICES 12288
#define GX_INDICES  32768
#define GX_BATCHES  1024
struct Vertex { float x, y, z, w, s, t; u8 rgba[4]; };             // clip space; s, t in texels
struct Batch { u32 attr, teximage, palette, first, count; };       // DS register values; range of indices
#define GX_PIECES   4096
struct Piece { u32 shape; u16 first, count; };                       // one BEGIN..: hash of its untransformed corners; vertices
struct Scene {
    u32 n_vertex, n_index, n_batch, dropped, swap;
    struct Vertex vertex[GX_VERTICES];
    u16 index[GX_INDICES];
    struct Batch batch[GX_BATCHES];
    u32 n_piece;
    struct Piece piece[GX_PIECES];
};
// tween.c: where each vertex was in the previous picture, for drawing pictures in between.
struct Place { float x, y, z, w, s, t; };
u32 tween_match(const struct Scene *was, const struct Scene *is, struct Place *from); // vertices placed; 0 = a cut
struct Fog { bool on; float from, step; u8 table[34]; u32 color; };   // color: RGBA, R on top
void fog_read(struct Fog *f);                                         // from the registers
void tween_fog(const struct Scene *is, const struct Fog *f, struct Vertex *out); // alpha: solid pieces 255 = no fog; others get thinner
void tween_blend(const struct Scene *is, const struct Place *from, float k, struct Vertex *out); // k: 0 before, 1 now
void tween_depth(const struct Scene *is, struct Vertex *out);         // z from the DS's -w..w to the 3DS's -w..0, ties settled
struct Pace { u32 came, due, raw, slack, need, high, n; };
u32 tween_pace(struct Pace *p, u32 came, u32 every, u32 *gap);           // when to show a new picture, and how long its movement takes
void tween_took(struct Pace *p, u32 took);                             // refreshes from its coming until it can be shown
void tween_edges(struct Scene *s);                                    // once per new picture, before tween_match
void tween_inset(struct Scene *s);                                    // after tween_edges
extern struct Scene *volatile gx_ready;
void gx_word(u32 reg, u32 v);
void gx_words(u32 reg, const u32 *p, u32 n); // n words to one address
u32 gx_level(void);
u32 gx_matrix(u32 o);             // register 640-67F (position to screen) or 680-6A3 (directions)
u32 gx_mark(void);                // vertices so far in this picture
void gx_round(u32 mark, float size); // turn the one square drawn since then into a soft round shadow, `size` = its share of the width
extern u32 gx_count;              // pictures finished
void plat_scene(struct Scene *s); // a frame is complete; stays untouched for the next three
const u8 *core_io(void);          // the DS registers as the game last wrote them
extern u32 core_tex_version;      // changes whenever the game may have written textures
struct Ring { bool on; float r; u32 color; };   // a round wipe: hole in DS pixels around the middle, colour around it (RGBA, R on top)
extern struct Ring layers_ring; // of the last picture of engine A, if
extern bool layers_rings;       // the caller draws them
bool layers_title(void);                                               // the title screen with its logo is on
void layers_swap(bool title);                                          // before layers_draw: leave out what trades screens there
bool layers_logo(u32 *over, const u16 *xs, const u32 *ys);             // after it: the logo over the town; true = there was some
void layers_words(u32 *lower, const u16 *xs, const u32 *ys);           // TOUCH TO START over the lower screen's sky
bool layers_draw(int engine, u32 *under, u32 *over, const u16 *xs, const u32 *ys, bool wide);
int layers_fade(int engine);
