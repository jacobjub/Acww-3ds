// Draws the game with the 3DS's graphics chip.
#include <3ds.h>
#include <citro3d.h>
#include <stdlib.h>
#include <math.h>
#include "gx.h"
#include "video.h"
#include "ui.h"
#include "scale.h"
#include "shader_shbin.h"

static C3D_RenderTarget *screen[2]; // top, bottom
static DVLB_s *dvlb;
static shaderProgram_s program;
static int u_texscale, u_wide;
static struct Vertex *vbo;
static u16 *ibo;
static u32 n_extra;
// One picture as the game made it. The game's thread fills one while the drawing thread shows the other, 60 times a
// second, moving everything from where it was (`from`) to where it is.
struct Shot {
    const struct Scene *scene, *top; // `top`: the 3D picture to draw; NULL = leave the top screen alone
    struct Place *from;
    C3D_Tex *tex[GX_BATCHES], plane[3]; // engine A behind the 3D picture, in front of it; engine B
    u32 at, gap, back;                  // vblank it arrived at, vblanks since the one before
    s32 fade[2], fade_was[2];
    float ring, ring_was; // a round wipe's hole now and before; none if below 0
    u32 ring_color;
    const struct Scene *was; // the 3D picture before, to fill in from
    volatile bool todo, flat; // not prepared yet; its 2D pictures have not even been fetched from `flat`
    u32 came;
    bool big[3];             // planes to enlarge
    u32 horizon;                        // the colour behind the town
    struct Fog fog;
    bool world, a_on_top, front, ui, tween, sky; // sky: engine B's picture is wanted above the town
};
#define SHOTS 3
static struct Shot shots[SHOTS];
// All under `lock`. New pictures wait in `line` until the drawing thread takes them at their time (`at`). With a second core a thread of its own
// prepares it meanwhile, behind the drawing thread, which goes on moving the one before: it used to do both and came too late for the screen.
static int shown_shot = -1, line[SHOTS - 1], n_line;
static struct Pace pace;
static volatile int busy_shot = -1, chip_shot = -1; // what the drawing thread is reading; what the graphics chip may still be reading
static LightLock lock;
static LightEvent let_go, prepared, to_do;
#define EXTRA 256 // corners for flat pictures and wipes
int video_core = -2;
bool spare_on;
LightLock cache_lock;
static volatile bool stop, holding, parked;
static Thread painter, preparer;
// Counted by the graphics library as the refresh comes in. Up to build 32 a thread on the game's core counted: the drawing thread, woken by
// the same refresh on another core, could read the number before it had been raised, and drew the same moment twice.
#define vblanks C3D_FrameCounter(0)
static u16 xs[256]; // the 2D pictures are made in plain memory, then enlarged into textures
static u32 ys[256];
static u32 *flat[3], *had[SHOTS][3]; // the new picture; what each texture was made from
static bool filled[SHOTS][3];
static float pan; // looking up: 0 = the town, 1 = the sky; the drawing thread's
static C3D_Tex panel; // 512x256; the bottom screen's own picture
static u32 panel_xs[UI_W], ys_panel[UI_H];
struct VideoStats video_stats;

// ---- Textures: converted once and kept until the game changes the data they came from ----
#define N_TEX 256
#define OLD_LOOK 0xFFFFFFFFu // key of one that is only kept for pictures already made
static struct Tex { u32 key, palette, version, hash, used; bool live; C3D_Tex t; } cache[N_TEX];
static u32 frame_no;
#define TEX_AT 0x06800000u // banks A-D, then E with the palettes
static const u16 *tex_pal(u32 at) { return (const u16 *)(0x06880000 + (at & 0xFFFF)); }

static u32 color(u32 c, u32 a)
{
    u32 r = c & 31, g = c >> 5 & 31, b = c >> 10 & 31;
    return (r << 3 | r >> 2) << 24 | (g << 3 | g >> 2) << 16 | (b << 3 | b >> 2) << 8 | a;
}
static u32 half(u32 a, u32 b, u32 ka, u32 kb) // weights out of 8
{
    u32 out = 0;
    for (int s = 0; s < 32; s += 8)
        out |= (((a >> s & 255) * ka + (b >> s & 255) * kb) >> 3) << s;
    return out;
}
static u32 morton(u32 x, u32 y)
{
    return (x & 1) | (y & 1) << 1 | (x & 2) << 1 | (y & 2) << 2 | (x & 4) << 2 | (y & 4) << 3;
}

static u32 hash_words(u32 h, const u32 *p, u32 bytes)
{
    for (const u32 *e = p + bytes / 4; p < e; p++)
        h = (h ^ *p) * 16777619u;
    return h;
}
static u32 tex_hash(u32 key, u32 palette)
{
    static const u8 bits[8] = {0, 8, 2, 4, 8, 2, 8, 16};
    static const u16 colors[8] = {0, 64, 8, 32, 512, 0, 16, 0};
    u32 f = key >> 26 & 7, n = 64u << ((key >> 20 & 7) + (key >> 23 & 7)), at = (key & 0xFFFF) * 8;
    u32 h = hash_words(2166136261u, (const u32 *)(TEX_AT + at), n * bits[f] / 8);
    if (f == 5) { // block colours: the palette use is spread out, so check a fixed stretch of it
        h = hash_words(h, (const u32 *)(TEX_AT + 0x20000 + ((at & 0x1FFFF) >> 1) + (at >> 17 == 2 ? 0x10000 : 0)), n / 8);
        return hash_words(h, (const u32 *)tex_pal(palette * 16), 256);
    }
    return hash_words(h, (const u32 *)tex_pal(palette * (f == 2 ? 8 : 16)), colors[f]);
}

static void tex_convert(u32 key, u32 palette, u32 *out)
{
    u32 f = key >> 26 & 7, w = 8u << (key >> 20 & 7), h = 8u << (key >> 23 & 7), at = (key & 0xFFFF) * 8;
    const u8 *src = (const u8 *)(TEX_AT + at);
    const u16 *pal = tex_pal(palette * (f == 2 ? 8 : 16));
    bool clear0 = key >> 29 & 1;
    if (f == 5) {
        const u16 *extra = (const u16 *)(TEX_AT + 0x20000 + ((at & 0x1FFFF) >> 1) + (at >> 17 == 2 ? 0x10000 : 0));
        for (u32 by = 0; by < h / 4; by++)
            for (u32 bx = 0; bx < w / 4; bx++, src += 4, extra++) {
                const u16 *p = tex_pal(palette * 16 + (*extra & 0x3FFF) * 4);
                u32 m = *extra >> 14, c[4] = {color(p[0], 255), color(p[1], 255), 0, 0};
                if (m == 0) c[2] = color(p[2], 255);
                else if (m == 1) c[2] = half(c[0], c[1], 4, 4);
                else if (m == 2) c[2] = color(p[2], 255), c[3] = color(p[3], 255);
                else c[2] = half(c[0], c[1], 5, 3), c[3] = half(c[0], c[1], 3, 5);
                for (u32 y = 0; y < 4; y++)
                    for (u32 x = 0; x < 4; x++) {
                        u32 px = bx * 4 + x, py = by * 4 + y;
                        out[(py >> 3) * w * 8 + (px >> 3) * 64 + morton(px, py)] = c[src[y] >> (2 * x) & 3];
                    }
            }
        return;
    }
    u32 i = 0;
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++, i++) {
            u32 v, c = 0;
            switch (f) {
            case 1: v = src[i]; c = color(pal[v & 31], ((v >> 5) * 4 + (v >> 6)) * 255 / 31); break;
            case 2: v = src[i >> 2] >> (i & 3) * 2 & 3; c = color(pal[v], v || !clear0 ? 255 : 0); break;
            case 3: v = src[i >> 1] >> (i & 1) * 4 & 15; c = color(pal[v], v || !clear0 ? 255 : 0); break;
            case 4: v = src[i]; c = color(pal[v], v || !clear0 ? 255 : 0); break;
            case 6: v = src[i]; c = color(pal[v & 7], (v >> 3) * 255 / 31); break;
            case 7: v = ((const u16 *)src)[i]; c = color(v, v >> 15 ? 255 : 0); break;
            }
            out[(y >> 3) * w * 8 + (x >> 3) * 64 + morton(x, y)] = c;
        }
}

static C3D_Tex *tex_get(u32 teximage, u32 palette)
{
    static const u8 bits[8] = {0, 8, 2, 4, 8, 2, 8, 16};
    u32 key = teximage & 0x3FF0FFFF;
    if ((key & 0xFFFF) * 8 + (64u << ((key >> 20 & 7) + (key >> 23 & 7))) * bits[key >> 26 & 7] / 8 > 0x80000)
        return NULL; // runs past the end of texture memory
    struct Tex *t = NULL, *oldest = NULL;
    for (int i = 0; i < N_TEX; i++) {
        struct Tex *c = &cache[i];
        if (c->live && c->key == key && c->palette == palette) {
            t = c;
            if (c->version == core_tex_version)
                break;
            continue; // it may have changed: then a free place is wanted as well
        }
        if (c->live && c->key == OLD_LOOK && c->used + SHOTS + 1 <= frame_no) {
            C3D_TexDelete(&c->t);
            c->live = false;
        }
        if (!oldest || !c->live || (oldest->live && c->used < oldest->used))
            oldest = c;
    }
    if (!t && oldest->live && oldest->used + SHOTS + 1 > frame_no)
        return NULL; // all of them may still be on the screen
    u32 h = 0;
    bool looked = t && t->version != core_tex_version;
    if (looked && (h = tex_hash(key, palette)) != t->hash && t->used + SHOTS + 1 > frame_no && !oldest->live) {
        t->key = OLD_LOOK; // pictures still waiting for their time need it as it was: the new one gets a place of its own
        t = NULL;
    }
    bool fresh = !t;
    if (fresh) {
        t = oldest;
        if (t->live)
            C3D_TexDelete(&t->t);
        t->live = C3D_TexInit(&t->t, 8 << (key >> 20 & 7), 8 << (key >> 23 & 7), GPU_RGBA8);
        for (int i = 0; !t->live && i < N_TEX; i++) // out of memory: drop everything not used this frame
            if (cache[i].live && cache[i].used + SHOTS + 1 <= frame_no) { // older ones may still be on the screen
                C3D_TexDelete(&cache[i].t);
                cache[i].live = false;
            }
        if (!t->live && !(t->live = C3D_TexInit(&t->t, 8 << (key >> 20 & 7), 8 << (key >> 23 & 7), GPU_RGBA8)))
            return NULL;
        C3D_TexSetFilter(&t->t, GPU_LINEAR, GPU_LINEAR);
        t->key = key;
        t->palette = palette;
    }
    t->used = frame_no;
    if (fresh || t->version != core_tex_version) {
        if (!looked)
            h = tex_hash(key, palette);
        if (fresh || h != t->hash) {
            tex_convert(key, palette, t->t.data);
            cache_begin();
            C3D_TexFlush(&t->t);
            cache_end();
            video_stats.converted++;
        }
        t->hash = h;
        t->version = core_tex_version;
    }
    return &t->t;
}
static void tex_wrap(C3D_Tex *t, u32 teximage)
{
    C3D_TexSetWrap(t, teximage >> 16 & 1 ? teximage >> 18 & 1 ? GPU_MIRRORED_REPEAT : GPU_REPEAT : GPU_CLAMP_TO_EDGE,
                   teximage >> 17 & 1 ? teximage >> 19 & 1 ? GPU_MIRRORED_REPEAT : GPU_REPEAT : GPU_CLAMP_TO_EDGE);
}

// ---- Drawing ----
enum { PLAIN, MODULATE, DECAL };
// fog: NULL, or the colour far things turn into; the vertices' alpha then says how much of their own is left.
static void combine(int how, const u32 *fog)
{
    C3D_TexEnv *e = C3D_GetTexEnv(1);
    C3D_TexEnvInit(e);
    if (fog) {
        C3D_TexEnvSrc(e, C3D_RGB, GPU_PREVIOUS, GPU_CONSTANT, GPU_PRIMARY_COLOR);
        C3D_TexEnvOpRgb(e, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_ALPHA);
        C3D_TexEnvFunc(e, C3D_RGB, GPU_INTERPOLATE);
        C3D_TexEnvColor(e, __builtin_bswap32(*fog));
    }
    e = C3D_GetTexEnv(0);
    C3D_TexEnvInit(e);
    if (how == PLAIN) {
        C3D_TexEnvSrc(e, C3D_Both, GPU_PRIMARY_COLOR, 0, 0);
        C3D_TexEnvFunc(e, C3D_Both, GPU_REPLACE);
    } else if (how == MODULATE) {
        C3D_TexEnvSrc(e, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
        C3D_TexEnvFunc(e, C3D_Both, GPU_MODULATE);
    } else { // texture over the vertex colour, by the texture's alpha
        C3D_TexEnvSrc(e, C3D_RGB, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_TEXTURE0);
        C3D_TexEnvOpRgb(e, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_ALPHA);
        C3D_TexEnvFunc(e, C3D_RGB, GPU_INTERPOLATE);
        C3D_TexEnvSrc(e, C3D_Alpha, GPU_PRIMARY_COLOR, 0, 0);
        C3D_TexEnvFunc(e, C3D_Alpha, GPU_REPLACE);
    }
    if (fog) { // the vertices' alpha is not the picture's here
        C3D_TexEnvSrc(e, C3D_Alpha, how == MODULATE ? GPU_TEXTURE0 : GPU_CONSTANT, 0, 0);
        C3D_TexEnvFunc(e, C3D_Alpha, GPU_REPLACE);
        C3D_TexEnvColor(e, 0xFFFFFFFF);
    }
}

// A flat rectangle over the DS picture area: textured, or plain grey/black/white with an alpha.
// part 0: the DS picture; 1 and 2: the strips left and right of it, kept sideways below the picture in the texture.
static void rect(C3D_Tex *t, u8 shade, u8 alpha, int part)
{
    if (n_extra + 4 > EXTRA)
        return;
    struct Vertex *v = vbo + GX_VERTICES + n_extra;
    static const s8 at[4][2] = {{-1, 1}, {1, 1}, {-1, -1}, {1, -1}};
    for (int i = 0; i < 4; i++) {
        bool right = at[i][0] > 0, low = at[i][1] < 0;
        float x = at[i][0] * (t ? 1.0f : 1.25f); // plain ones also cover the sides
        float across = right ? 256 : 0, down = low ? 191.5f : 0;
        if (part) {
            x = part == 1 ? (right ? -1.0f : -1.25f) : (right ? 1.25f : 1.0f);
            across = down;
            down = 192 + 32 * (part - 1) + (right ? 31.5f : 0.5f);
        }
        if (t && right && !part)
            across = 255.75f;
        v[i] = (struct Vertex){x, at[i][1], -0.5f, 1, across, down, {shade, shade, shade, alpha}};
    }
    if (t)
        C3D_TexBind(0, t);
    combine(t ? MODULATE : PLAIN, NULL);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, u_texscale, 1.0f / 256, -1.0f / 256, 0, 1);
    C3D_CullFace(GPU_CULL_NONE);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    if (t) // the enlarged pictures have their alpha multiplied in
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE, GPU_ONE_MINUS_SRC_ALPHA);
    C3D_DrawArrays(GPU_TRIANGLE_STRIP, GX_VERTICES + n_extra, 4);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE, GPU_ONE_MINUS_SRC_ALPHA);
    n_extra += 4;
}

static void whole_panel(void)
{
    struct Vertex *v = vbo + GX_VERTICES + n_extra;
    for (int i = 0; i < 4; i++) // texture places count in 256ths here
        v[i] = (struct Vertex){i & 1 ? 1 : -1, i & 2 ? -1 : 1, -0.5f, 1, i & 1 ? UI_W / 2 : 0, i & 2 ? UI_H : 0, {255, 255, 255, 255}};
    C3D_TexBind(0, &panel);
    combine(MODULATE, NULL);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, u_texscale, 1.0f / 256, -1.0f / 256, 0, 1);
    C3D_CullFace(GPU_CULL_NONE);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_DrawArrays(GPU_TRIANGLE_STRIP, GX_VERTICES + n_extra, 4);
    n_extra += 4;
}

// The sky's picture turns into the colour behind the town towards its lower edge: the DS shows the two on different screens.
static void horizon(u32 c)
{
    struct Vertex *v = vbo + GX_VERTICES + n_extra;
    for (int i = 0; i < 4; i++)
        v[i] = (struct Vertex){i & 1 ? 1.25f : -1.25f, i & 2 ? -1 : 0.4f, -0.5f, 1, 0, 0, {c >> 24, c >> 16, c >> 8, i & 2 ? 255 : 0}};
    combine(PLAIN, NULL);
    C3D_CullFace(GPU_CULL_NONE);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_DrawArrays(GPU_TRIANGLE_STRIP, GX_VERTICES + n_extra, 4);
    n_extra += 4;
}

static void quad(C3D_Tex *t, u8 shade, u8 alpha)
{
    rect(t, shade, alpha, 0);
}

static bool see_through(const struct Batch *b)
{
    u32 a = b->attr >> 16 & 31, f = b->teximage >> 26 & 7;
    return (a && a < 31) || f == 1 || f == 6;
}

static void draw_scene(const struct Scene *s, C3D_Tex *const *tex, const u32 *fog)
{
    for (int pass = 0; pass < 2; pass++)
        for (u32 i = 0; i < s->n_batch; i++) {
            const struct Batch *b = &s->batch[i];
            if (see_through(b) != pass || !(b->attr >> 6 & 3))
                continue;
            C3D_Tex *t = tex[i];
            if (t) {
                tex_wrap(t, b->teximage);
                C3D_TexBind(0, t);
            }
            combine(!t ? PLAIN : (b->attr >> 4 & 3) == 1 ? DECAL : MODULATE, pass ? NULL : fog);
            C3D_FVUnifSet(GPU_VERTEX_SHADER, u_texscale, 1.0f / (8 << (b->teximage >> 20 & 7)), -1.0f / (8 << (b->teximage >> 23 & 7)), 0, 1);
            C3D_CullFace((b->attr >> 6 & 3) == 3 ? GPU_CULL_NONE : b->attr >> 7 & 1 ? GPU_CULL_BACK_CCW : GPU_CULL_FRONT_CCW);
            C3D_DepthTest(true, b->attr >> 14 & 1 ? GPU_GEQUAL : GPU_GREATER, !pass || b->attr >> 11 & 1 ? GPU_WRITE_ALL : GPU_WRITE_COLOR);
            // On a DS a see-through polygon leaves out what one with the same number has already covered: the strips of the river overlap a
            // little, and were drawn twice there, as bright lines. The stencil keeps the number. Shadows (mode 3) have rules of their own,
            // and the soft ones that gx.c makes under things in the air are layers meant to add up.
            bool once = (b->attr >> 16 & 31) - 1 < 30 && (b->attr >> 4 & 3) != 3 && (b->teximage || (b->attr | 0x1F0000) != 0x3D1F00C0);
            C3D_StencilTest(once, GPU_NOTEQUAL, (b->attr >> 24 & 63) + 1, 0xFF, 0xFF);
            C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, once ? GPU_STENCIL_REPLACE : GPU_STENCIL_KEEP);
            C3D_DrawElements(GPU_TRIANGLES, b->count, C3D_UNSIGNED_SHORT, ibo + b->first);
        }
    C3D_StencilTest(false, GPU_ALWAYS, 0, 0xFF, 0);
}

static void fade(float k)
{
    int a = (k > 0 ? k : -k) * (255 / 16.0f) + 0.5f;
    if (a)
        quad(NULL, k > 0 ? 255 : 0, a > 255 ? 255 : a);
}

#define RING_OPEN 210.0f // the whole screen, in DS pixels from its middle
static void ring(float r, u32 c)
{
    #define ROUND 64
    if (n_extra + 2 * ROUND + 2 > EXTRA || r >= RING_OPEN)
        return;
    struct Vertex *v = vbo + GX_VERTICES + n_extra;
    for (int i = 0; i <= ROUND; i++) {
        static float dir[ROUND + 1][2];
        if (!dir[0][0])
            for (int k = 0; k <= ROUND; k++)
                dir[k][0] = cosf(k * (6.2831853f / ROUND)), dir[k][1] = sinf(k * (6.2831853f / ROUND));
        for (int k = 0; k < 2; k++) {
            float d = k ? RING_OPEN * 1.1f : r < 0 ? 0 : r;
            v[i * 2 + k] = (struct Vertex){dir[i][0] * d / 128, dir[i][1] * d / 96, -0.5f, 1, 0, 0, {c >> 24, c >> 16, c >> 8, 255}};
        }
    }
    combine(PLAIN, NULL);
    C3D_CullFace(GPU_CULL_NONE);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_DrawArrays(GPU_TRIANGLE_STRIP, GX_VERTICES + n_extra, 2 * ROUND + 2);
    n_extra += 2 * ROUND + 2;
}

static void enlarge(int shot, int i)
{
    if (scale_plane(flat[i], had[shot][i], shots[shot].plane[i].data, !filled[shot][i])) {
        cache_begin();
        C3D_TexFlush(&shots[shot].plane[i]);
        cache_end();
    }
    filled[shot][i] = true;
}

// The drawing thread's share of a new picture, if it has a core of its own: what does not need the game's memory, so the game can go on meanwhile.
static void prepare(int n)
{
    struct Shot *p = &shots[n];
    for (int i = 0; i < 40 && chip_shot == n; i++) // its textures are still being drawn from
        svcSleepThread(1000000);
    u64 t = svcGetSystemTick();
    for (int i = 0; i < 3; i++)
        if (p->big[i])
            enlarge(n, i);
    __sync_synchronize();
    p->flat = false;
    LightEvent_Signal(&prepared);
    video_stats.big += svcGetSystemTick() - t;
    if (p->world && p->top) {
        tween_edges((struct Scene *)p->top); // before the pieces are looked up
        tween_inset((struct Scene *)p->top);
        p->tween = p->was && tween_match(p->was, p->top, p->from);
    }
    video_stats.ready += svcGetSystemTick() - t;
}

// Game's thread: everything that needs the game's memory happens here, before the game changes it again.
void video_draw(const struct Scene *s)
{
    static const struct Scene *was;
    static u32 last_at;
    u64 t0 = svcGetSystemTick();
    static int last = -1;
    for (int i = 0; last >= 0 && shots[last].flat && i < 10; i++) // it still needs `flat`
        LightEvent_WaitTimeout(&prepared, 20000000);
    int next = 0;
    for (int i = 0;; i++) { // a place for this one: normally there is one
        LightLock_Lock(&lock);
        bool full = n_line == SHOTS - 1;
        if (full && (i >= 20 || (i >= 4 && !shots[line[0]].todo))) { // its time has come, whatever the clock says
            shown_shot = line[0];
            line[0] = line[1];
            n_line--;
            full = false;
        }
        for (next = 0; next == shown_shot || (n_line && next == line[0]);)
            next++;
        LightLock_Unlock(&lock);
        if (!full)
            break;
        LightEvent_WaitTimeout(&let_go, 10000000);
    }
    u32 came = vblanks;
    for (int i = 0; busy_shot == next && i < 10; i++) // still being drawn; this call writes over it, and the game over its corners
        LightEvent_WaitTimeout(&let_go, 5000000);
    struct Shot *p = &shots[next];
    u64 t1 = svcGetSystemTick();
    frame_no++;
    const u8 *io = core_io();
    u32 a = *(const u32 *)io;
    // The town goes on the top screen and fills it. Screens without a 3D picture stay where the game has them.
    p->world = a >> 3 & 1 && a >> 8 & 1;
    bool hold = ui_hold();
    p->a_on_top = hold || p->world || io[0x305] >> 7;
    p->scene = s;
    p->top = hold ? NULL : s;
    bool title = !hold && layers_title();
    layers_swap(title);
    if (!hold)
        p->front = layers_draw(0, flat[0], flat[1], xs, ys, p->world);
    if (title)
        p->front |= layers_logo(flat[1], xs, ys);
    p->ui = ui_update() && p->a_on_top;
    p->sky = p->ui && p->world && !hold && (ui_sky() || pan > 0);
    if (p->ui) {
        ui_paint(panel.data, panel_xs, ys_panel);
        cache_begin();
        C3D_TexFlush(&panel);
        cache_end();
    }
    if (!p->ui || p->sky)
        layers_draw(1, flat[2], NULL, xs, ys, p->sky);
    if (title)
        layers_words(flat[2], xs, ys);
    for (int i = 0; i < 3; i++)
        p->big[i] = i == 2 ? !p->ui || p->sky : !hold && (i == 0 || p->front);
    u64 t2 = svcGetSystemTick();
    if (p->world && !hold)
        for (u32 i = 0; i < s->n_batch; i++)
            p->tex[i] = s->batch[i].teximage >> 26 & 7 ? tex_get(s->batch[i].teximage, s->batch[i].palette) : NULL;
    p->tween = false;
    p->was = was;
    was = hold ? NULL : s;
    fog_read(&p->fog);
    p->back = p->world && (a >> 16 & 3) == 1 ? color(*(const u16 *)0x05000000, 255) : 0xFF;
    p->horizon = flat[0][0];
    static float ring_last = -1;
    static u32 ring_color;
    static s32 fade_last[2];
    for (int i = 0; i < 2; i++) {
        p->fade_was[i] = fade_last[i];
        fade_last[i] = p->fade[i] = layers_fade(i);
    }
    if (!hold) {
        bool on = p->world && layers_ring.on;
        if (on)
            ring_color = layers_ring.color;
        // The first one of a wipe comes from the open screen, unless it starts small; the last one may still have to open.
        p->ring = on ? layers_ring.r : p->world && ring_last > 100 ? RING_OPEN : -1;
        p->ring_was = ring_last >= 0 ? ring_last : p->ring > 100 ? RING_OPEN : p->ring;
        p->ring_color = ring_color;
        ring_last = on ? layers_ring.r : -1;
    } else
        p->ring = p->ring_was = -1;
    u32 now = vblanks;
    p->gap = now - last_at;
    p->gap = p->gap < 1 ? 1 : p->gap > 4 ? 4 : p->gap;
    last_at = now;
    p->at = now;
    p->came = came;
    if (spare_on) {
        u32 before = pace.due;
        p->at = tween_pace(&pace, came, *(volatile u32 *)0x020DC520, &p->gap);
        LightLock_Lock(&lock); // the one before moves until this one takes over, if it has not begun
        if (n_line && (s32)(before - vblanks) > 0 && p->at - before - 1 < 6)
            shots[line[n_line - 1]].gap = p->at - before;
        LightLock_Unlock(&lock);
        video_stats.lead += p->at - came;
    }
    video_stats.held += hold;
    if (!spare_on)
        prepare(next); // on one core there is nothing to gain from leaving it to the drawing thread
    LightEvent_Clear(&prepared);
    LightLock_Lock(&lock);
    p->todo = p->flat = spare_on;
    line[n_line++] = last = next;
    LightLock_Unlock(&lock);
    LightEvent_Signal(&to_do);
    u64 t3 = svcGetSystemTick();
    video_stats.wait += t1 - t0;
    video_stats.layers += t2 - t1;
    video_stats.scene += t3 - t2;
    video_stats.frames++;
}

#define RISE 1.5f // how far the town goes down for the sky, in halves of the screen
static void paint(struct Shot *p, u32 now)
{
    n_extra = 0;
    s32 age = now - p->at, gap = p->gap; // age: below 0 if it had to come early
    float part = age < 0 ? 0 : age < gap ? (float)age / gap : 1;
    float to = p->sky && ui_sky() ? 1 : 0;
    pan = !p->sky ? 0 : to > pan ? (pan + 0.045f > 1 ? 1 : pan + 0.045f) : (pan - 0.045f < 0 ? 0 : pan - 0.045f); // a third of a second
    float down = -RISE * pan * pan * (3 - 2 * pan);
    if (p->world && p->top) {
        if (p->tween && part < 1)
            tween_blend(p->top, p->from, part, vbo);
        else
            memcpy(vbo, p->top->vertex, p->top->n_vertex * sizeof *vbo);
        tween_fog(p->top, &p->fog, vbo);
        tween_depth(p->top, vbo);
        memcpy(ibo, p->top->index, p->top->n_index * sizeof *ibo);
    }
    for (int k = 0; k < 2; k++) {
        if ((k == 0) == p->a_on_top && !p->top)
            continue; // not drawn: the screen keeps its last picture
        C3D_RenderTarget *t = screen[k];
        C3D_RenderTargetClear(t, C3D_CLEAR_ALL, k ? 0xFF : p->back, 0);
        C3D_FrameDrawOn(t);
        C3D_SetViewport(0, 0, 240, k ? 320 : 400);
        bool rise = p->sky && down < 0 && (k == 0) == p->a_on_top;
        C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wide, k ? 1.0f : 0.8f, rise ? down : 0, 0, 0); // top: same height, more at the sides
        if ((k == 0) == p->a_on_top) {
            int parts = p->world ? 3 : 1;
            for (int i = 0; i < parts; i++)
                rect(&p->plane[0], 255, 255, i);
            if (rise) { // the DS has the sky on the screen above: here it comes down from there, behind roofs and trees
                C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wide, k ? 1.0f : 0.8f, down + 2, 0, 0);
                for (int i = 0; i < 3; i++)
                    rect(&p->plane[2], 255, 255, i);
                horizon(p->horizon);
                C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wide, k ? 1.0f : 0.8f, down, 0, 0);
            }
            if (p->world)
                draw_scene(p->top, p->tex, &p->fog.color);
            for (int i = 0; p->front && i < parts; i++)
                rect(&p->plane[1], 255, 255, i);
            C3D_FVUnifSet(GPU_VERTEX_SHADER, u_wide, k ? 1.0f : 0.8f, 0, 0, 0);
            if (p->ring >= 0)
                ring(p->ring_was + (p->ring - p->ring_was) * part, p->ring_color);
            fade(p->fade_was[0] + (p->fade[0] - p->fade_was[0]) * part);
        } else {
            if (p->ui)
                whole_panel();
            else
                quad(&p->plane[2], 255, 255);
            fade(p->fade_was[1] + (p->fade[1] - p->fade_was[1]) * part);
        }
    }
    cache_begin();
    if (p->world && p->top) {
        GSPGPU_FlushDataCache(vbo, p->top->n_vertex * sizeof *vbo + 32);
        GSPGPU_FlushDataCache(ibo, p->top->n_index * sizeof *ibo + 32);
    }
    GSPGPU_FlushDataCache(vbo + GX_VERTICES, EXTRA * sizeof *vbo);
    cache_end();
}

static void prepare_thread(void *arg)
{
    (void)arg;
    while (!stop) {
        LightEvent_WaitTimeout(&to_do, 100000000);
        LightLock_Lock(&lock);
        int n = -1;
        for (int i = n_line; i--;) // the oldest
            if (shots[line[i]].todo)
                n = line[i];
        LightLock_Unlock(&lock);
        if (n < 0)
            continue;
        prepare(n);
        __sync_synchronize();
        LightLock_Lock(&lock);
        shots[n].todo = false;
        u32 took = vblanks - shots[n].came + 1; // the refresh after this one can have it
        tween_took(&pace, took);
        LightLock_Unlock(&lock);
        video_stats.slowest = took > video_stats.slowest ? took : video_stats.slowest;
        LightEvent_Signal(&prepared);
        LightEvent_Signal(&to_do); // there may be another
    }
}

static void paint_thread(void *arg)
{
    (void)arg;
    u32 painted_at = vblanks;
    while (!stop) {
        if (holding) {
            svcSleepThread(50000000); // the chip finishes the last picture and shows it
            parked = true;
            while (holding && !stop)
                svcSleepThread(4000000);
            parked = false;
            continue;
        }
        C3D_FrameBegin(C3D_FRAME_SYNCDRAW); // the next vblank, once the chip has finished the last picture
        u64 t0 = svcGetSystemTick();
        LightLock_Lock(&lock);
        u32 now = vblanks;
        while (n_line && !shots[line[0]].todo && (s32)(now - shots[line[0]].at) >= 0) {
            shown_shot = line[0];
            line[0] = line[1];
            n_line--;
            video_stats.late += now != shots[shown_shot].at;
        }
        if (now - painted_at > 1 && now - painted_at < 60)
            video_stats.missed += now - painted_at - 1;
        painted_at = now;
        int n = shown_shot;
        busy_shot = chip_shot = n; // the chip has finished the one before
        LightLock_Unlock(&lock);
        if (n >= 0)
            paint(&shots[n], now);
        u64 t1 = svcGetSystemTick();
        LightLock_Lock(&lock);
        busy_shot = -1;
        LightLock_Unlock(&lock);
        LightEvent_Signal(&let_go);
        cache_begin();
        C3D_FrameEnd(0);
        cache_end();
        u32 chip = C3D_GetDrawingTime() * 1000; // of the one before, in us
        video_stats.chip = chip > video_stats.chip ? chip : video_stats.chip;
        u32 took = (svcGetSystemTick() - t0) / 268;
        video_stats.longest = took > video_stats.longest ? took : video_stats.longest;
        if (n >= 0) {
            video_stats.paint += t1 - t0;
            video_stats.painted++;
        }
    }
}

Thread spare_core(ThreadFunc f, void *arg, size_t stack, int prio, int *core)
{
    bool new3ds = false;
    if (spare_on)
        APT_CheckNew3DS(&new3ds);
    Thread t = new3ds ? threadCreate(f, arg, stack, prio, 2, false) : NULL;
    *core = t ? 2 : -2;
    return t ? t : threadCreate(f, arg, stack, prio, -2, false);
}

bool video_init(void)
{
    if (!C3D_Init(C3D_DEFAULT_CMDBUF_SIZE))
        return false;
    screen[0] = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    screen[1] = C3D_RenderTargetCreate(240, 320, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    dvlb = DVLB_ParseFile((u32 *)shader_shbin, shader_shbin_size);
    vbo = linearAlloc((GX_VERTICES + EXTRA) * sizeof *vbo);
    ibo = linearAlloc(GX_INDICES * sizeof *ibo);
    if (!screen[0] || !screen[1] || !dvlb || !vbo || !ibo)
        return false;
    u32 flags = GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8);
    gfxSetScreenFormat(GFX_TOP, GSP_BGR8_OES);
    gfxSetScreenFormat(GFX_BOTTOM, GSP_BGR8_OES);
    gfxSetDoubleBuffering(GFX_TOP, true);
    gfxSetDoubleBuffering(GFX_BOTTOM, true);
    C3D_RenderTargetSetOutput(screen[0], GFX_TOP, GFX_LEFT, flags);
    C3D_RenderTargetSetOutput(screen[1], GFX_BOTTOM, GFX_LEFT, flags);
    shaderProgramInit(&program);
    shaderProgramSetVsh(&program, &dvlb->DVLE[0]);
    C3D_BindProgram(&program);
    u_texscale = shaderInstanceGetUniformLocation(program.vertexShader, "texscale");
    u_wide = shaderInstanceGetUniformLocation(program.vertexShader, "wide");
    C3D_AttrInfo *a = C3D_GetAttrInfo();
    AttrInfo_Init(a);
    AttrInfo_AddLoader(a, 0, GPU_FLOAT, 4);
    AttrInfo_AddLoader(a, 1, GPU_FLOAT, 2);
    AttrInfo_AddLoader(a, 2, GPU_UNSIGNED_BYTE, 4);
    C3D_BufInfo *b = C3D_GetBufInfo();
    BufInfo_Init(b);
    BufInfo_Add(b, vbo, sizeof *vbo, 3, 0x210);
    C3D_AlphaTest(true, GPU_GREATER, 0);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE, GPU_ONE_MINUS_SRC_ALPHA);
    for (int k = 0; k < SHOTS; k++) {
        if (!(shots[k].from = malloc(GX_VERTICES * sizeof(struct Place))))
            return false;
        for (int i = 0; i < 3; i++) {
            C3D_Tex *t = &shots[k].plane[i];
            if (!C3D_TexInit(t, 512, 512, GPU_RGBA8) || !(had[k][i] = malloc(256 * 256 * 4)) || (!flat[i] && !(flat[i] = calloc(256 * 256, 4))))
                return false;
            C3D_TexSetFilter(t, GPU_LINEAR, GPU_LINEAR);
            memset(t->data, 0, t->size);
        }
    }
    if (!C3D_TexInit(&panel, 512, 256, GPU_RGBA8))
        return false;
    C3D_TexSetFilter(&panel, GPU_NEAREST, GPU_NEAREST);
    memset(panel.data, 0, panel.size);
    for (u32 x = 0; x < UI_W; x++)
        panel_xs[x] = (x >> 3) * 64 + morton(x, 0);
    for (u32 y = 0; y < UI_H; y++)
        ys_panel[y] = (y >> 3) * 4096 + morton(0, y);
    for (u32 i = 0; i < 256; i++) {
        xs[i] = i;
        ys[i] = i * 256;
    }
    LightLock_Init(&lock);
    LightEvent_Init(&let_go, RESET_ONESHOT);
    LightEvent_Init(&prepared, RESET_ONESHOT);
    LightEvent_Init(&to_do, RESET_ONESHOT);
    layers_rings = true;
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    painter = spare_core(paint_thread, NULL, 0x8000, prio - 1, &video_core); // before the game's own thread, if they share a core
    if (spare_on) {
        int core;
        preparer = spare_core(prepare_thread, NULL, 0x8000, prio, &core); // behind the drawing thread
        if (!preparer)
            return false;
    }
    return painter;
}

void video_stop(void)
{
    stop = true;
    if (preparer) {
        LightEvent_Signal(&to_do);
        if (R_SUCCEEDED(threadJoin(preparer, 1000000000)))
            threadFree(preparer);
        preparer = NULL;
    }
    if (painter) {
        if (R_SUCCEEDED(threadJoin(painter, 1000000000))) // it never ends if the graphics chip hangs
            threadFree(painter);
        painter = NULL;
    }
}

bool video_hold(void)
{
    holding = true;
    for (int i = 0; painter && !parked && i < 1000; i++)
        svcSleepThread(1000000);
    return !painter || parked;
}
void video_go(void)
{
    // The HOME Menu had the screens. A screen that is not redrawn (the town behind a menu) has to be shown again: twice, for the same one of its two pictures.
    for (int i = 0; painter && i < 2; i++) {
        gfxScreenSwapBuffers(GFX_TOP, false);
        gfxScreenSwapBuffers(GFX_BOTTOM, false);
    }
    holding = false;
    for (int i = 0; painter && parked && i < 100; i++) // so that the next video_hold does not see the old answer
        svcSleepThread(1000000);
}

void video_exit(void)
{
    video_stop();
    C3D_Fini();
}
