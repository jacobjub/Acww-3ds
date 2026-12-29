#include "../source/gx.h"
void plat_scene_done(void);
void call_on(void *f, void *arg);
volatile u32 bench_draw; // set by the bench shortly before it saves the graphics state
u32 bench_img[3][256 * 256];
#include "../source/ui.h"
u32 bench_ui[UI_H][UI_W], bench_ui_on, bench_hold;
static void draw_ui(void *s)
{
    static u32 xs[UI_W], ys[UI_H];
    (void)s;
    for (int i = 0; i < UI_W; i++) xs[i] = i;
    for (int i = 0; i < UI_H; i++) ys[i] = i * UI_W;
    bench_hold = ui_hold();
    if ((bench_ui_on = ui_update()))
        ui_paint(bench_ui[0], xs, ys);
}
struct Place bench_from[GX_VERTICES];
struct Vertex bench_vbo[GX_VERTICES];
u32 bench_tween[4]; // matched, vertices, pieces, pictures
static void draw_tween(void *s)
{
    static struct Scene *was;
    struct Scene *is = s;
    tween_edges(is);
    tween_inset(is);
    bench_tween[0] = was ? tween_match(was, is, bench_from) : 0;
    bench_tween[1] = is->n_vertex;
    bench_tween[2] = is->n_piece;
    bench_tween[3]++;
    static struct Fog fog;
    static const struct Place none[GX_VERTICES];
    tween_blend(is, none, 1, bench_vbo);
    fog_read(&fog);
    tween_fog(is, &fog, bench_vbo);
    tween_depth(is, bench_vbo);
    was = is;
}
static void draw(void *s)
{
    static u16 xs[256];
    static u32 ys[256];
    (void)s;
    for (int i = 0; i < 256; i++) xs[i] = i;
    for (int i = 0; i < 256; i++) ys[i] = i * 256;
    bool title = layers_title();
    layers_swap(title);
    layers_draw(0, bench_img[0], bench_img[1], xs, ys, *(const u32 *)core_io() >> 3 & 1);
    layers_draw(1, bench_img[2], 0, xs, ys, false);
    if (title) {
        layers_logo(bench_img[1], xs, ys);
        layers_words(bench_img[2], xs, ys);
    }
}
#define CHUNK 64
bool snd_ready(void);
void plat_tween(u32 *t);
static s16 bench_pcm[CHUNK * 2];
void plat_audio(s16 *pcm, u32 n);
void snd_render(s16 *out, u32 n);
static void render(void *n) { snd_render(bench_pcm, (u32)n); }
void bench_audio(void) // the game may be on the tiny stack of its idle task here
{
    static u64 made; // like the console: small steps in real time, waiting for the game after each alarm
    static u64 waiting;
    u64 t = plat_ticks();
    if (!made || t - made > 40 * 560190ull)
        made = t;
    while (made + CHUNK * 1024 <= t) {
        if (!snd_ready() && waiting < 670000) { // 20 ms at most
            static u64 last;
            waiting += t - last < 670000 ? t - last : 0;
            last = t;
            return;
        }
        waiting = 0;
        made += CHUNK * 1024;
        call_on(render, (void *)CHUNK);
        plat_audio(bench_pcm, CHUNK);
    }
}
void plat_scene(struct Scene *s)
{
    call_on(draw_ui, s);
    call_on(draw_tween, s);
    plat_tween(bench_tween);
    if (bench_draw)
        call_on(draw, s);
    plat_scene_done();
}
void plat_fail(u32 type, u32 far, Regs *r);
void plat_trap(u32 *info, Regs *r)
{
    if ((info[0] & 0xFF) == 0 && r->pc - RAM_AT < RAM_SIZE) {
        core_interrupt(r);
        return;
    }
    if ((info[0] & 0xFF) != 1 || !core_trap(info[2], r))
        plat_fail(info[0] & 0xFF, info[2], r);
}
