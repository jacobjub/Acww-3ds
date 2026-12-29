// Pictures in between: the game draws 20 per second, the 3DS shows 60. Every piece of the new picture is looked up in
// the one before by its untransformed shape, so camera and object movement can be filled in. Freestanding.
#include "gx.h"

#define N_HASH 2048
static u16 head[N_HASH], next[GX_PIECES]; // pieces of the previous picture by shape; 0xFFFF = end

static float dist(const struct Vertex *a, const struct Vertex *b) // how far apart on the screen, squared; big if unclear
{
    if (a->w < 0.01f || b->w < 0.01f) { // behind the viewer: compare in space instead
        float x = a->x - b->x, y = a->y - b->y, w = a->w - b->w;
        return (x * x + y * y + w * w) * 0.1f;
    }
    float ia = 1 / a->w, ib = 1 / b->w, x = a->x * ia - b->x * ib, y = a->y * ia - b->y * ib, w = (a->w - b->w) * (ia < ib ? ia : ib);
    return x * x + y * y + w * w;
}

// A steady beat. The game means to make a picture every `every` refreshes, but some come a refresh sooner or later, and in a busy town one
// takes three or four refreshes until it can be shown. Each is due one beat after the one before, and as long after its coming as the slowest
// of late needed (`need`). One that would be late moves the beat back at once; it moves forward again, by one refresh, after 40 with time to spare.
u32 tween_pace(struct Pace *p, u32 came, u32 every, u32 *gap)
{
    u32 raw = came - p->came, beat = every < 1 ? 1 : every > 4 ? 4 : every;
    raw = raw > 4 ? 4 : raw;
    if (raw > beat && p->raw > beat) // it cannot keep up: go by what it does
        beat = raw < p->raw ? raw : p->raw;
    u32 least = beat > 2 ? 2 : 1, most = beat > 2 ? 5 : beat * 2, need = p->need;
    need = need < least ? least : need > most ? most : need;
    u32 want = came + need, due = p->due + beat;
    s32 off = (s32)(due - want);
    p->slack = off > 0 ? p->slack + 1 : 0;
    if (off < 0 || off > 3) {
        due = want;
        p->slack = 0;
    } else if (p->slack >= 40) {
        due--;
        p->slack = 0;
    }
    p->came = came;
    p->raw = raw;
    p->due = due;
    *gap = beat;
    return due;
}
void tween_took(struct Pace *p, u32 took)
{
    p->high = took > p->high ? took : p->high;
    if (took > p->need)
        p->need = took;
    if (++p->n >= 60) { // the slowest of the last 60
        p->need = p->high;
        p->high = p->n = 0;
    }
}

// How the camera moved: the one 4x4 matrix that takes every still thing from where it is to where it was. Weighted least squares over
// the pieces that were found, twice more without those that move by themselves. False if there is no clear answer.
static float moved_by(const struct Vertex *v, const struct Place *f, const float m[4][4]) // the error, in halves of the screen
{
    float w = v->w > 0.3f ? v->w : v->w < -0.3f ? -v->w : 0.3f, e = 0, to[4] = {f->x, f->y, f->z, f->w};
    for (int c = 0; c < 4; c++) {
        float d = v->x * m[0][c] + v->y * m[1][c] + v->z * m[2][c] + v->w * m[3][c] - to[c];
        d = d < 0 ? -d : d;
        e = d > e ? d : e;
    }
    return e / w;
}
static bool camera(const struct Scene *is, const struct Place *from, const u8 *found, float m[4][4])
{
    u32 step = is->n_vertex / 800; // some 800 corners are plenty
    step = step < 2 ? 2 : step;
    for (int round = 0; round < 4; round++) {
        double a[4][8] = {{0}};
        u32 used = 0, seen = 0;
        float limit = round == 1 ? 0.1f : 0.015f; // 12 pixels, then 2
        for (u32 i = 0; i < is->n_piece; i++) {
            const struct Piece *p = &is->piece[i];
            for (u32 j = p->first; found[i] && j < (u32)p->first + p->count; j += step) {
                const struct Vertex *v = &is->vertex[j];
                const struct Place *f = &from[j];
                seen++;
                if (round && moved_by(v, f, m) > limit)
                    continue;
                used++;
                float w = v->w > 0.3f ? v->w : v->w < -0.3f ? -v->w : 0.3f, k = 1 / (w * w), x[4] = {v->x, v->y, v->z, v->w}, y[4] = {f->x, f->y, f->z, f->w};
                for (int r = 0; r < 4; r++)
                    for (int c = 0; c < 4; c++) {
                        a[r][c] += x[r] * x[c] * k;
                        a[r][4 + c] += x[r] * y[c] * k;
                    }
            }
        }
        if (used < 40 || used * 4 < seen)
            return false;
        for (int c = 0; c < 4; c++) { // Gauss-Jordan
            int best = c;
            for (int r = c + 1; r < 4; r++)
                if (__builtin_fabs(a[r][c]) > __builtin_fabs(a[best][c]))
                    best = r;
            if (__builtin_fabs(a[best][c]) < 1e-9)
                return false;
            for (int k = 0; k < 8; k++) {
                double t = a[c][k];
                a[c][k] = a[best][k], a[best][k] = t;
            }
            for (int r = 0; r < 4; r++) {
                double f = r == c ? 0 : a[r][c] / a[c][c];
                for (int k = c; f != 0 && k < 8; k++)
                    a[r][k] -= a[c][k] * f;
            }
        }
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++)
                m[r][c] = a[r][4 + c] / a[r][r];
    }
    return true;
}

static void place(const struct Vertex *v, const float m[4][4], struct Vertex *out) // where the camera says it was
{
    float *f = &out->x;
    for (int c = 0; c < 4; c++)
        f[c] = v->x * m[0][c] + v->y * m[1][c] + v->z * m[2][c] + v->w * m[3][c];
}

// Two rounds. First every piece goes to the nearest one of its shape, which is right for most and tells how the camera moved. But all
// trees have the same shape, and so do footprints: one that is new has no place in the picture before, and would glide in from its
// neighbour's. So then, with the camera known: what stands still takes its own old place, each old place is taken only once, and what is
// left without one is new and goes the way the camera says.
#define FAR 0.3f
u32 tween_match(const struct Scene *was, const struct Scene *is, struct Place *from)
{
    static u8 found[GX_PIECES], taken[GX_PIECES];
    static u16 mate[GX_PIECES]; // in the picture before; 0xFFFF = none
    static float m[4][4];
    memset(found, 0, sizeof found);
    memset(taken, 0, sizeof taken);
    memset(head, 0xFF, sizeof head);
    for (u32 i = was->n_piece; i--;) {
        u32 h = (was->piece[i].shape ^ was->piece[i].shape >> 15) % N_HASH;
        next[i] = head[h];
        head[h] = i;
    }
    u32 done = 0, near = 0, seen = 0;
    for (u32 i = 0; i < is->n_vertex; i++) {
        const struct Vertex *v = &is->vertex[i];
        from[i] = (struct Place){v->x, v->y, v->z, v->w, v->s, v->t};
    }
    bool known = false;
    memset(mate, 0xFF, sizeof mate);
    for (int round = 0; round < 3; round++) { // 0: a first guess; 1: what stands still; 2: what moves by itself
        u32 every = round == 0 && is->n_piece > 300 ? 3 : 1; // a third is enough to tell the camera
        for (u32 i = 0; i < is->n_piece; i += every) {
            const struct Piece *p = &is->piece[i];
            u32 last = p->count ? p->count - 1 : 0, tries = 0, best = 0xFFFF;
            if (!p->count || (round == 2 && mate[i] != 0xFFFF))
                continue;
            const struct Vertex *v = &is->vertex[p->first];
            struct Vertex a = *v, b = v[last];
            float d = 1e9f;
            if (round && known)
                place(v, m, &a), place(v + last, m, &b);
            bool twins = false;
            for (u32 k = head[(p->shape ^ p->shape >> 15) % N_HASH]; k != 0xFFFF && tries < 200; k = next[k], tries++) {
                const struct Piece *q = &was->piece[k];
                if (q->shape != p->shape || q->count != p->count)
                    continue;
                twins |= best != 0xFFFF || taken[k];
                if (taken[k])
                    continue;
                const struct Vertex *o = &was->vertex[q->first];
                if (round == 1 && a.w > 0.01f) { // nowhere near: most of the twins
                    float x = o->x - a.x, w = o->w - a.w, room = 0.05f * a.w;
                    if (x > room || x < -room || w > room || w < -room)
                        continue;
                }
                float e = dist(o, &a) + dist(o + last, &b);
                if (round == 2) { // or it kept its place on the screen
                    float g = dist(o, v) + dist(o + last, v + last);
                    e = g < e ? g : e;
                }
                if (e < d) {
                    d = e;
                    best = k;
                }
            }
            if (round == 0) {
                seen += p->count;
                if (d < 0.08f)
                    near += p->count;
            }
            // Too far for one step: something else of the same shape, or a jump. Standing still: within a pixel. One of many: a short step.
            if (best == 0xFFFF || d > (round == 0 ? FAR : round == 1 ? 1.5e-4f : twins ? 0.03f : FAR))
                continue;
            mate[i] = best;
            if (round)
                taken[best] = 1;
            if (round == 0) {
                found[i] = 1;
                const struct Vertex *o = &was->vertex[was->piece[best].first];
                for (u32 j = 0; j < p->count; j++)
                    memcpy(&from[p->first + j], &o[j], 16);
            }
        }
        if (round == 0) {
            if (near * 2 < seen)
                return 0; // most of the picture jumped: a new place or camera, so show it at once
            known = camera(is, from, found, m);
            memset(mate, 0xFF, sizeof mate);
            if (!known)
                round = 1;
        }
    }
    for (u32 i = 0; i < is->n_piece; i++) {
        const struct Piece *p = &is->piece[i];
        const struct Vertex *v = &is->vertex[p->first], *o = mate[i] != 0xFFFF ? &was->vertex[was->piece[mate[i]].first] : NULL;
        struct Place *f = &from[p->first];
        if (!p->count)
            continue;
        // Moving textures (water) step back by whole pictures now and then: only small steps are filled in.
        float ds = o ? v->s - o->s : 99, dt = o ? v->t - o->t : 99;
        bool slide = ds < 12 && ds > -12 && dt < 12 && dt > -12;
        for (u32 j = 0; j < p->count; j++) {
            if (o)
                memcpy(&f[j], &o[j], 16);
            else if (known) {
                struct Vertex t;
                place(v + j, m, &t);
                memcpy(&f[j], &t, 16);
            } else
                memcpy(&f[j], &v[j], 16);
            if (slide)
                f[j].s = o[j].s, f[j].t = o[j].t;
        }
        if (o || known)
            done += p->count;
    }
    return done;
}

void tween_blend(const struct Scene *is, const struct Place *from, float k, struct Vertex *out)
{
    float j = 1 - k;
    for (u32 i = 0; i < is->n_vertex; i++) {
        const struct Vertex *v = &is->vertex[i];
        const struct Place *f = &from[i];
        out[i].x = f->x * j + v->x * k;
        out[i].y = f->y * j + v->y * k;
        out[i].z = f->z * j + v->z * k;
        out[i].w = f->w * j + v->w * k;
        out[i].s = f->s * j + v->s * k;
        out[i].t = f->t * j + v->t * k;
        memcpy(out[i].rgba, v->rgba, 4);
    }
}

// The 3DS's chip works with 17-digit numbers: (z - w) worked out there loses so much that a door and the dark behind it trade places
// from one picture to the next. Worked out here it does not.
// Two pieces in the very same plane (a door and the dark behind it): on the DS the one drawn first stays, or the later one if it is marked
// as passing on a tie. Here rounding would decide, line by line, so each piece goes back by a hair more than the one before.
static bool see_through(const struct Batch *b)
{
    u32 a = b->attr >> 16 & 31, f = b->teximage >> 26 & 7;
    return (a && a < 31) || f == 1 || f == 6;
}
void tween_depth(const struct Scene *is, struct Vertex *out)
{
    u32 n[2] = {0, 0};
    for (u32 i = 0; i < is->n_batch; i++)
        n[1] += !see_through(&is->batch[i]);
    for (u32 i = 0; i < is->n_batch; i++) {
        const struct Batch *b = &is->batch[i];
        const u16 *e = &is->index[b->first + b->count];
        u32 end = e[-1] > e[-2] ? e[-1] : e[-2], at = n[see_through(b)]++;
        float k = 0.5f * (b->attr >> 14 & 1 ? 1 + 6e-6f : 1 - 6e-6f * at);
        for (u32 v = is->index[b->first]; v <= end; v++)
            out[v].z = (out[v].z - out[v].w) * k;
    }
}

// Smoothing mixes neighbouring texels, and at the edge of a repeating texture the neighbour is the opposite edge: a stray line above a
// fence. Batches whose pieces each stay inside one repeat do not need the repeating.
void tween_edges(struct Scene *s)
{
    u32 p = 0;
    for (u32 i = 0; i < s->n_batch; i++) {
        struct Batch *b = &s->batch[i];
        const u16 *e = &s->index[b->first + b->count];
        u32 first = s->index[b->first], end = e[-1] > e[-2] ? e[-1] : e[-2];
        while (p < s->n_piece && (u32)s->piece[p].first + s->piece[p].count <= first)
            p++;
        for (int axis = 0; axis < 2 && b->teximage >> 26 & 7; axis++) {
            float size = 8 << (b->teximage >> (20 + 3 * axis) & 7);
            if ((b->teximage >> (16 + axis) & 5) != 1) // repeating, and not mirrored
                continue;
            for (int go = 0; go < 2; go++) { // look first, then move all into the first repeat
                bool ok = true;
                u32 q = p;
                for (; ok && q < s->n_piece && s->piece[q].first <= end; q++) {
                    u32 a = s->piece[q].first, z = a + s->piece[q].count;
                    if (a < first || z > end + 1) {
                        ok = false;
                        break;
                    }
                    float lo = 1e9f, hi = -1e9f;
                    for (u32 v = a; v < z; v++) {
                        float t = (&s->vertex[v].s)[axis];
                        lo = t < lo ? t : lo, hi = t > hi ? t : hi;
                    }
                    if (a == z)
                        continue;
                    float turn = ((s32)((lo + 0.05f) / size + 4096) - 4096) * size; // rounded down
                    ok = hi <= turn + size + 0.05f;
                    for (u32 v = a; go && v < z; v++)
                        (&s->vertex[v].s)[axis] -= turn;
                }
                if (!ok)
                    break;
                if (go)
                    b->teximage &= ~(1u << (16 + axis));
            }
        }
    }
}

// Fog. The game uses it to let the far ground fade into the sky behind it.
void fog_read(struct Fog *f)
{
    const u8 *io = core_io();
    u32 c = *(const u16 *)(io + 0x60), col = c >> 6 & 1 ? *(const u16 *)0x05000000 : *(const u16 *)(io + 0x358);
    f->on = c >> 7 & 1;
    f->from = (*(const u16 *)(io + 0x35C) & 0x7FFF) * 0.125f;       // in units of w
    f->step = (float)(1 << (c >> 8 & 15)) * (1.0f / 128);           // table entries per unit
    for (int i = 0; i < 34; i++)
        f->table[i] = io[0x360 + (i == 0 ? 0 : i > 32 ? 31 : i - 1)] & 127;
    u32 r = col & 31, g = col >> 5 & 31, b = col >> 10 & 31;
    f->color = (r << 3 | r >> 2) << 24 | (g << 3 | g >> 2) << 16 | (b << 3 | b >> 2) << 8 | 255;
}

void tween_fog(const struct Scene *is, const struct Fog *f, struct Vertex *out)
{
    u32 v = 0;
    for (u32 i = 0; i < is->n_batch; i++) {
        const struct Batch *b = &is->batch[i];
        const u16 *e = &is->index[b->first + b->count];
        u32 end = e[-1] > e[-2] ? e[-1] : e[-2], a = b->attr >> 16 & 31, t = b->teximage >> 26 & 7;
        bool solid = !((a && a < 31) || t == 1 || t == 6), fog = f->on && b->attr >> 15 & 1;
        for (v = is->index[b->first]; v <= end; v++) {
            float at = (out[v].w - f->from) * f->step, clear = 1;
            if (fog && at > 0) {
                u32 k = at > 32 ? 32 : (u32)at;
                float part = at > 32 ? 1 : at - k;
                clear = 1 - (f->table[k] + (f->table[k + 1] - (float)f->table[k]) * part) * (1.0f / 127);
            }
            out[v].rgba[3] = (solid ? 255 : out[v].rgba[3]) * clear;
        }
    }
}

// Many things are cut out of one picture: a table's top and its edge are patches of the same texture. Smoothing takes in half a texel from
// beyond a patch, which belongs to something else: dark lines along the shelves in the shop. So where a patch ends, meaning no triangle goes on
// with the texture on the other side, its corners move half a texel inwards. Only edges along the texture's rows and columns; the others hardly show.
#define PATCH 2048 // corners in a batch, at most
static u16 twin_at[PATCH * 2], twin[PATCH], edge_at[PATCH * 4];
static struct Edge { u16 a, b; s8 side; u8 axis; float room; } edges[PATCH * 2];
static float inset[PATCH][2];
void tween_inset(struct Scene *s)
{
    for (u32 i = 0; i < s->n_batch; i++) {
        const struct Batch *b = &s->batch[i];
        if (!(b->teximage >> 26 & 7) || b->count < 3)
            continue;
        const u16 *e = &s->index[b->first + b->count];
        u32 first = s->index[b->first], end = e[-1] > e[-2] ? e[-1] : e[-2], n = end + 1 - first, n_edge = 0;
        if (n > PATCH)
            continue;
        struct Vertex *v = &s->vertex[first];
        u32 mask = 63; // tables as large as this batch needs
        while (mask < n * 2)
            mask = mask * 2 + 1;
        memset(twin_at, 0, (mask + 1) * 2);
        memset(edge_at, 0, (mask * 2 + 2) * 2);
        memset(inset, 0, n * sizeof *inset);
        for (u32 k = 0; k < n; k++) { // corners at the same place, showing the same spot of the texture, are one
            u32 w[6];
            memcpy(w, &v[k], sizeof w);
            u32 h = (((w[0] * 31 ^ w[1]) * 31 ^ w[3]) * 31 ^ w[4]) * 31 ^ w[5];
            for (h = (h ^ h >> 13 ^ h >> 22) & mask; twin_at[h] && memcmp(&v[twin_at[h] - 1], w, sizeof w); h = (h + 1) & mask)
                ;
            if (!twin_at[h])
                twin_at[h] = k + 1;
            twin[k] = twin_at[h] - 1;
        }
        for (const u16 *t = &s->index[b->first]; t < e; t += 3)
            for (int j = 0; j < 3; j++) {
                u32 p = twin[t[j] - first], q = twin[t[(j + 1) % 3] - first], r = t[(j + 2) % 3] - first;
                float ds = v[p].s - v[q].s, dt = v[p].t - v[q].t;
                ds = ds < 0 ? -ds : ds, dt = dt < 0 ? -dt : dt;
                int axis = ds * 8 < dt ? 0 : dt * 8 < ds ? 1 : -1;
                if (axis < 0 || p == q)
                    continue;
                float room = (&v[r].s)[axis] - (&v[p].s)[axis];
                int side = room > 0.1f ? 1 : room < -0.1f ? -1 : 0;
                if (!side)
                    continue;
                if (p > q) {
                    u32 x = p;
                    p = q, q = x;
                }
                u32 h = (p * 40503u ^ q * 30011u), m = mask * 2 + 1;
                for (h = (h ^ h >> 9) & m; edge_at[h] && (edges[edge_at[h] - 1].a != p || edges[edge_at[h] - 1].b != q); h = (h + 1) & m)
                    ;
                room = room < 0 ? -room : room;
                if (edge_at[h]) {
                    struct Edge *o = &edges[edge_at[h] - 1];
                    if (o->side != side)
                        o->side = 0; // it goes on beyond
                    if (room < o->room)
                        o->room = room;
                } else if (n_edge < PATCH * 2) {
                    edges[n_edge++] = (struct Edge){p, q, side, axis, room};
                    edge_at[h] = n_edge;
                }
            }
        bool any = false;
        for (u32 k = 0; k < n_edge; k++) {
            const struct Edge *o = &edges[k];
            if (!o->side)
                continue;
            u32 wrap = b->teximage >> (16 + o->axis) & 5;
            float size = 8 << (b->teximage >> (20 + 3 * o->axis) & 7), at = (&v[o->a].s)[o->axis] / size + 4096;
            float off = at - (s32)(at + 0.5f);
            if (wrap != 1 && off * size < 0.05f && off * size > -0.05f)
                continue; // the texture's own edge: beyond it is the same colour again
            float move = o->room > 1 ? 0.5f : o->room * 0.5f;
            move = o->side < 0 ? -move : move;
            for (int j = 0; j < 2; j++) {
                float *to = &inset[j ? o->b : o->a][o->axis];
                *to = *to * move < 0 ? 0 : *to * *to > move * move ? *to : move;
            }
            any = true;
        }
        for (u32 k = 0; any && k < n; k++) {
            v[k].s += inset[twin[k]][0];
            v[k].t += inset[twin[k]][1];
        }
    }
}
