// Stands in for the DS geometry engine: turns the game's 3D command stream into lists of triangles in clip
// space, one list per drawn frame. Drawing them is the platform's job. Freestanding, like core.c.
#include "gx.h"

static struct Scene scenes[4]; // one on the screen, two waiting for their time, one being made
static struct Scene *cur = &scenes[0];
struct Scene *volatile gx_ready; // last complete scene; stays untouched until the next one is complete

typedef struct { float m[16]; } Mtx; // row vectors: v' = v * M, translation in m[12..14]
static const Mtx identity = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}};
static Mtx proj, pos, vec, tex, clip, proj_stack, tex_stack, pos_stack[32], vec_stack[32];
static u32 mode, level, clip_old = 1;
static bool started, lit_old = true; // lit_old: see lamps()

static u32 attr_next, attr, teximage, palette;
static u32 prim, prim_n;          // primitive type and vertices since BEGIN
static u16 last[4];               // most recent vertices of the current primitive
static s16 vx, vy, vz;
static float s_in, t_in, s_out, t_out;
static float light_dir[4][3], light_half[4][3], light_col[4][3];
static float mat_dif[3], mat_amb[3], mat_spec[3], mat_emi[3];
static bool shiny_table;
static u8 shiny[128], color[4] = {255, 255, 255, 255};

static void mul(Mtx *out, const Mtx *a, const Mtx *b) // out = a * b
{
    Mtx r;
    for (int i = 0; i < 16; i += 4)
        for (int j = 0; j < 4; j++)
            r.m[i + j] = a->m[i] * b->m[j] + a->m[i + 1] * b->m[4 + j] + a->m[i + 2] * b->m[8 + j] + a->m[i + 3] * b->m[12 + j];
    *out = r;
}
static float fx(u32 v) { return (float)(s32)v * (1.0f / 4096); }

static void load(const Mtx *m)
{
    if (mode == 0) proj = *m;
    else if (mode == 3) tex = *m;
    else {
        pos = *m;
        if (mode == 2) vec = *m, lit_old = true;
    }
    clip_old = 1;
}
static void apply(const Mtx *m, bool vectors)
{
    if (mode == 0) mul(&proj, m, &proj);
    else if (mode == 3) mul(&tex, m, &tex);
    else {
        mul(&pos, m, &pos);
        if (mode == 2 && vectors) mul(&vec, m, &vec), lit_old = true;
    }
    clip_old = 1;
}

static u8 to8(float c) { return c <= 0 ? 0 : c >= 1 ? 255 : (u8)(c * 255); }
static void rgb(float *c, u32 v)
{
    for (int i = 0; i < 3; i++)
        c[i] = (float)(v >> (5 * i) & 31) * (1.0f / 31);
}

// Lighting. A busy town has 4000 directions a picture under four lamps, but only some 200 changes of lamps, material or joint, and half of the
// directions come again before the next change. So everything that does not depend on the direction is worked out once per change, with the
// lamps turned into the shape's own space, and finished colours are kept until then.

static u32 lit_n, lit_attr, lit_round = 1;
static float lit_base[3];
static struct { float d[3], h[3], dif[3], spec[3]; } lit[4];
static struct { u32 v, round; u8 c[4]; } lit_kept[256];

static void lamps(void)
{
    lit_old = false;
    lit_attr = attr & 15;
    lit_round++;
    lit_n = 0;
    for (int i = 0; i < 3; i++)
        lit_base[i] = mat_emi[i];
    for (int l = 0; l < 4; l++) {
        if (!(attr >> l & 1))
            continue;
        float any = 0;
        for (int i = 0; i < 3; i++) {
            lit_base[i] += light_col[l][i] * mat_amb[i];
            any += lit[lit_n].dif[i] = light_col[l][i] * mat_dif[i];
            any += lit[lit_n].spec[i] = light_col[l][i] * mat_spec[i];
        }
        if (any == 0)
            continue; // a black lamp, or nothing that it could light
        for (int i = 0; i < 3; i++) {
            const float *a = light_dir[l], *b = light_half[l], *m = &vec.m[4 * i];
            lit[lit_n].d[i] = (a[0] * m[0] + a[1] * m[1] + a[2] * m[2]) * (-1.0f / 512);
            lit[lit_n].h[i] = (b[0] * m[0] + b[1] * m[1] + b[2] * m[2]) * (-1.0f / 512);
        }
        lit_n++;
    }
}

static void normal(u32 v)
{
    v &= 0x3FFFFFFF;
    bool ball = teximage >> 30 == 2; // the direction moves the texture
    if (lit_old || lit_attr != (attr & 15))
        lamps();
    u32 k = (v ^ v >> 8 ^ v >> 17) & 255;
    bool kept = lit_kept[k].v == v && lit_kept[k].round == lit_round;
    if (kept) {
        memcpy(color, lit_kept[k].c, 3);
        if (!ball)
            return;
    }
    float n[3];
    for (int i = 0; i < 3; i++)
        n[i] = (float)((s32)(v << (22 - 10 * i)) >> 22);
    if (ball) {
        s_out = s_in + (n[0] * tex.m[0] + n[1] * tex.m[4] + n[2] * tex.m[8]) * (1.0f / 8192);
        t_out = t_in + (n[0] * tex.m[1] + n[1] * tex.m[5] + n[2] * tex.m[9]) * (1.0f / 8192);
        if (kept)
            return;
    }
    float c[3] = {lit_base[0], lit_base[1], lit_base[2]};
    for (u32 l = 0; l < lit_n; l++) {
        float d = n[0] * lit[l].d[0] + n[1] * lit[l].d[1] + n[2] * lit[l].d[2];
        float h = n[0] * lit[l].h[0] + n[1] * lit[l].h[1] + n[2] * lit[l].h[2];
        d = d < 0 ? 0 : d > 1 ? 1 : d;
        h = h < 0 ? 0 : h > 1 ? 1 : h;
        h = 2 * h * h - 1;
        h = h < 0 ? 0 : h;
        if (shiny_table)
            h = (float)shiny[(int)(h * 127)] * (1.0f / 255);
        for (int i = 0; i < 3; i++)
            c[i] += lit[l].dif[i] * d + lit[l].spec[i] * h;
    }
    for (int i = 0; i < 3; i++)
        color[i] = to8(c[i]);
    lit_kept[k].v = v;
    lit_kept[k].round = lit_round;
    memcpy(lit_kept[k].c, color, 3);
}

static void texcoord(u32 v)
{
    s_in = (float)(s16)v * (1.0f / 16);
    t_in = (float)(s16)(v >> 16) * (1.0f / 16);
    s_out = s_in;
    t_out = t_in;
    if (teximage >> 30 == 1) {
        s_out = s_in * tex.m[0] + t_in * tex.m[4] + (tex.m[8] + tex.m[12]) * (1.0f / 16);
        t_out = s_in * tex.m[1] + t_in * tex.m[5] + (tex.m[9] + tex.m[13]) * (1.0f / 16);
    }
}

static void triangle(u32 a, u32 b, u32 c)
{
    struct Scene *s = cur;
    if (s->n_index + 3 > GX_INDICES)
        return;
    struct Batch *t = s->n_batch ? &s->batch[s->n_batch - 1] : NULL;
    if (!t || t->attr != attr || t->teximage != teximage || t->palette != palette) {
        if (s->n_batch == GX_BATCHES)
            return;
        t = &s->batch[s->n_batch++];
        *t = (struct Batch){attr, teximage, palette, s->n_index, 0};
    }
    s->index[s->n_index++] = a;
    s->index[s->n_index++] = b;
    s->index[s->n_index++] = c;
    t->count += 3;
}

static void vertex(void)
{
    struct Scene *s = cur;
    if (s->n_vertex == GX_VERTICES) {
        s->dropped++;
        return;
    }
    if (clip_old) {
        mul(&clip, &pos, &proj);
        clip_old = 0;
    }
    float x = (float)vx * (1.0f / 4096), y = (float)vy * (1.0f / 4096), z = (float)vz * (1.0f / 4096);
    const float *m = clip.m;
    u32 id = s->n_vertex++;
    struct Vertex *v = &s->vertex[id];
    v->x = x * m[0] + y * m[4] + z * m[8] + m[12];
    v->y = x * m[1] + y * m[5] + z * m[9] + m[13];
    v->z = x * m[2] + y * m[6] + z * m[10] + m[14];
    v->w = x * m[3] + y * m[7] + z * m[11] + m[15];
    if (teximage >> 30 == 3) {
        s_out = s_in + (x * tex.m[0] + y * tex.m[4] + z * tex.m[8]) * (1.0f / 16);
        t_out = t_in + (x * tex.m[1] + y * tex.m[5] + z * tex.m[9]) * (1.0f / 16);
    }
    if (s->n_piece) {
        struct Piece *p = &s->piece[s->n_piece - 1];
        p->shape = (p->shape ^ ((u16)vx | (u32)(u16)vy << 16)) * 16777619u;
        p->shape = (p->shape ^ (u16)vz) * 16777619u;
        p->count = id + 1 - p->first;
    }
    v->s = s_out;
    v->t = t_out;
    memcpy(v->rgba, color, 4);

    u32 n = prim_n++;
    switch (prim) {
    case 0: // separate triangles
        last[n % 3] = id;
        if (n % 3 == 2)
            triangle(last[0], last[1], last[2]);
        break;
    case 1: // separate four-sided shapes
        last[n % 4] = id;
        if (n % 4 == 3) {
            triangle(last[0], last[1], last[2]);
            triangle(last[0], last[2], last[3]);
        }
        break;
    case 2: // triangle strip: every second one is wound the other way
        if (n >= 2) {
            if (n & 1) triangle(last[1], last[0], id);
            else triangle(last[0], last[1], id);
        }
        last[0] = n ? last[1] : id;
        last[1] = id;
        break;
    case 3: // four-sided strip: 0 1 3 2, 2 3 5 4, ...
        if (n >= 3 && n & 1) {
            triangle(last[0], last[1], id);
            triangle(last[0], id, last[2]);
        }
        if (n < 2)
            last[n] = id;
        else if (n & 1) {
            last[0] = last[2];
            last[1] = id;
        } else
            last[2] = id;
        break;
    }
}

u32 gx_count;
static void swap(u32 v)
{
    gx_count++;
    cur->swap = v;
    gx_ready = cur;
    plat_scene(cur);
    cur = cur == &scenes[3] ? &scenes[0] : cur + 1;
    cur->n_vertex = cur->n_index = cur->n_batch = cur->dropped = cur->n_piece = 0;
}

static void command(u32 c, const u32 *p)
{
    Mtx m;
    switch (c) {
    case 0x10: mode = p[0] & 3; break;
    case 0x11: // push
        if (mode == 0) proj_stack = proj;
        else if (mode == 3) tex_stack = tex;
        else {
            pos_stack[level & 31] = pos;
            vec_stack[level & 31] = vec;
            level++;
        }
        break;
    case 0x12: // pop
        if (mode == 0) proj = proj_stack;
        else if (mode == 3) tex = tex_stack;
        else {
            level -= (u32)((s32)(p[0] << 26) >> 26);
            pos = pos_stack[level & 31];
            vec = vec_stack[level & 31];
            lit_old = true;
        }
        clip_old = 1;
        break;
    case 0x13: // store
        if (mode == 0) proj_stack = proj;
        else if (mode == 3) tex_stack = tex;
        else {
            pos_stack[p[0] & 31] = pos;
            vec_stack[p[0] & 31] = vec;
        }
        break;
    case 0x14: // restore
        if (mode == 0) proj = proj_stack;
        else if (mode == 3) tex = tex_stack;
        else {
            pos = pos_stack[p[0] & 31];
            vec = vec_stack[p[0] & 31];
            lit_old = true;
        }
        clip_old = 1;
        break;
    case 0x15: load(&identity); break;
    case 0x16: case 0x18:
        for (int i = 0; i < 16; i++)
            m.m[i] = fx(p[i]);
        if (c == 0x16) load(&m);
        else apply(&m, true);
        break;
    case 0x17: case 0x19: case 0x1A:
        m = identity;
        for (int i = 0, k = 0; i < (c == 0x1A ? 3 : 4); i++)
            for (int j = 0; j < 3; j++)
                m.m[i * 4 + j] = fx(p[k++]);
        if (c == 0x17) load(&m);
        else apply(&m, true);
        break;
    case 0x1B: case 0x1C:
        m = identity;
        for (int i = 0; i < 3; i++)
            m.m[c == 0x1B ? i * 5 : 12 + i] = fx(p[i]);
        apply(&m, c == 0x1C);
        break;
    case 0x20:
        for (int i = 0; i < 3; i++) {
            u32 k = p[0] >> (5 * i) & 31;
            color[i] = k << 3 | k >> 2;
        }
        break;
    case 0x21: normal(p[0]); break;
    case 0x22: texcoord(p[0]); break;
    case 0x23: vx = p[0]; vy = p[0] >> 16; vz = p[1]; vertex(); break;
    case 0x24: vx = p[0] << 6; vy = p[0] >> 10 << 6; vz = p[0] >> 20 << 6; vertex(); break;
    case 0x25: vx = p[0]; vy = p[0] >> 16; vertex(); break;
    case 0x26: vx = p[0]; vz = p[0] >> 16; vertex(); break;
    case 0x27: vy = p[0]; vz = p[0] >> 16; vertex(); break;
    case 0x28:
        vx += (s32)(p[0] << 22) >> 22;
        vy += (s32)(p[0] << 12) >> 22;
        vz += (s32)(p[0] << 2) >> 22;
        vertex();
        break;
    case 0x29: attr_next = p[0]; break;
    case 0x2A: teximage = p[0]; break;
    case 0x2B: palette = p[0] & 0x1FFF; break;
    case 0x30:
        lit_old = true;
        rgb(mat_dif, p[0]);
        rgb(mat_amb, p[0] >> 16);
        if (p[0] >> 15 & 1)
            for (int i = 0; i < 3; i++)
                color[i] = to8(mat_dif[i]);
        break;
    case 0x31:
        lit_old = true;
        rgb(mat_spec, p[0]);
        rgb(mat_emi, p[0] >> 16);
        shiny_table = p[0] >> 15 & 1;
        break;
    case 0x32: {
        lit_old = true;
        float d[3], *o = light_dir[p[0] >> 30];
        for (int i = 0; i < 3; i++)
            d[i] = (float)((s32)(p[0] << (22 - 10 * i)) >> 22) * (1.0f / 512);
        for (int i = 0; i < 3; i++) {
            o[i] = d[0] * vec.m[i] + d[1] * vec.m[4 + i] + d[2] * vec.m[8 + i];
            light_half[p[0] >> 30][i] = (o[i] - (i == 2)) * 0.5f; // the viewer looks along -Z
        }
        break;
    }
    case 0x33: lit_old = true; rgb(light_col[p[0] >> 30], p[0]); break;
    case 0x34: lit_old = true; memcpy(shiny, p, 128); break;
    case 0x40:
        prim = p[0] & 3;
        prim_n = 0;
        if (cur->n_piece && !cur->piece[cur->n_piece - 1].count)
            cur->n_piece--; // it had no corners
        if (cur->n_piece < GX_PIECES)
            cur->piece[cur->n_piece++] = (struct Piece){2166136261u + prim, cur->n_vertex, 0};
        attr = attr_next;
        color[3] = attr >> 16 & 31 ? (attr >> 16 & 31) * 255 / 31 : 255; // 0 means outlines only: drawn solid
        break;
    case 0x50: swap(p[0]); break;
    }
}

static const u8 n_params[0x80] = {
    [0x10] = 1, [0x12] = 1, 1, 1, [0x16] = 16, 12, 16, 12, 9, 3, 3, [0x20] = 1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1,
    [0x30] = 1, 1, 1, 1, 32, [0x40] = 1, [0x50] = 1, [0x60] = 1, [0x70] = 3, 2, 1,
};
static u32 args[32], n_args, packed, single;

void gx_word(u32 reg, u32 v)
{
    if (!started) {
        started = true;
        proj = pos = vec = tex = clip = identity;
    }
    if (reg >= 0x440) { // one address per command
        u32 c = (reg - 0x400) >> 2 & 0x7F;
        if (single != c) {
            single = c;
            n_args = 0;
        }
        args[n_args++] = v;
        if (n_args >= n_params[c]) {
            n_args = 0;
            single = 0;
            command(c, args);
        }
        return;
    }
    if (!packed) { // up to four commands in one word, then their numbers
        packed = v;
        n_args = 0;
        single = 0;
    } else {
        args[n_args++] = v;
    }
    while (packed && n_args >= n_params[packed & 0x7F]) {
        u32 c = packed & 0x7F;
        packed >>= 8;
        n_args = 0;
        if (c)
            command(c, args);
    }
}

// Many words for one address, straight from where they lie: the numbers of a command need no copying unless it began in an earlier call.
void gx_words(u32 reg, const u32 *p, u32 n)
{
    const u32 *end = p + n;
    while (p < end && (reg >= 0x440 || !started || packed)) // finish what was begun word by word
        gx_word(reg, *p++);
    while (p < end) {
        u32 some = *p++;
        while (some) {
            u32 c = some & 0x7F, k = n_params[c];
            if ((u32)(end - p) < k) { // the rest comes later
                packed = some;
                n_args = single = 0;
                while (p < end)
                    args[n_args++] = *p++;
                return;
            }
            some >>= 8;
            if (c)
                command(c, p);
            p += k;
        }
    }
}
u32 gx_level(void) { return level; }

// The matrices the game reads back (04000640-6A3). It hangs things on joints with them: the head, hats, whatever a hand holds.
u32 gx_matrix(u32 o)
{
    float v;
    if (o < 0x680) {
        if (clip_old) {
            mul(&clip, &pos, &proj);
            clip_old = 0;
        }
        v = clip.m[(o - 0x640) / 4];
    } else {
        u32 i = (o - 0x680) / 4;
        v = vec.m[i / 3 * 4 + i % 3];
    }
    return (u32)(s32)(v * 4096 + (v < 0 ? -0.5f : 0.5f));
}

u32 gx_mark(void) { return cur->n_vertex; }
void gx_round(u32 mark, float size)
{
    // a circle in 16 steps
    static const float round[16][2] = {{1, 0}, {.924f, .383f}, {.707f, .707f}, {.383f, .924f}, {0, 1}, {-.383f, .924f}, {-.707f, .707f}, {-.924f, .383f},
        {-1, 0}, {-.924f, -.383f}, {-.707f, -.707f}, {-.383f, -.924f}, {0, -1}, {.383f, -.924f}, {.707f, -.707f}, {.924f, -.383f}};
    struct Scene *s = cur;
    struct Batch *t = s->n_batch ? &s->batch[s->n_batch - 1] : NULL;
    if (s->n_vertex != mark + 4 || !t || t->count < 6 || !s->n_piece || s->piece[s->n_piece - 1].count != 4 ||
        mark + 48 > GX_VERTICES || s->n_index + 126 > GX_INDICES || s->n_piece + 3 > GX_PIECES)
        return;
    struct Vertex q[4]; // near left, near right, far left, far right
    memcpy(q, &s->vertex[mark], sizeof q);
    u32 old[3] = {attr, teximage, palette}, dark = (t->attr >> 16 & 31) * 9 / 31;
    dark = dark < 3 ? 3 : dark;
    if (!(t->count -= 6))
        s->n_batch--;
    s->n_index -= 6;
    s->n_vertex -= 4;
    s->n_piece--;
    attr = 0x3D0000C0 | dark << 16; // three thin layers, one inside the other, make a soft edge
    teximage = palette = 0;
    for (int k = 0; k < 3; k++) {
        float r = size * (0.5f - 0.1f * k);
        u32 first = s->n_vertex;
        s->piece[s->n_piece++] = (struct Piece){0x5AD0 + k, first, 16};
        for (int i = 0; i < 16; i++) {
            float x = 0.5f + round[i][0] * r, y = 0.5f + round[i][1] * r;
            float w[4] = {(1 - x) * (1 - y), x * (1 - y), (1 - x) * y, x * y};
            struct Vertex *v = &s->vertex[s->n_vertex++];
            *v = (struct Vertex){.rgba = {0, 0, 32, dark * 255 / 31}};
            for (int c = 0; c < 4; c++) {
                v->x += q[c].x * w[c];
                v->y += q[c].y * w[c];
                v->z += q[c].z * w[c];
                v->w += q[c].w * w[c];
            }
        }
        for (int i = 2; i < 16; i++)
            triangle(first, first + i - 1, first + i);
    }
    attr = old[0], teximage = old[1], palette = old[2];
}
