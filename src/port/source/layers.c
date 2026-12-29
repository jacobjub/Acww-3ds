// The two DS 2D engines: backgrounds and sprites, composed into 256x192 images. Freestanding, like core.c.
#include "gx.h"
#define IO16(o) (*(const u16 *)(io + (o)))
#define IO32(o) (*(const u32 *)(io + (o)))

static u32 colors[512]; // this engine's palette as RGBA8: backgrounds, then sprites
static u32 rgba(u16 c)
{
    u32 r = c & 31, g = c >> 5 & 31, b = c >> 10 & 31;
    return (r << 3 | r >> 2) << 24 | (g << 3 | g >> 2) << 16 | (b << 3 | b >> 2) << 8 | 255;
}
static u32 mix(u32 a, u32 ka, u32 b, u32 kb) // (a * ka + b * kb) / 16, opaque
{
    u32 out = 255;
    for (int s = 8; s < 32; s += 8) {
        u32 v = ((a >> s & 255) * ka + (b >> s & 255) * kb) >> 4;
        out |= (v > 255 ? 255 : v) << s;
    }
    return out;
}

static void fill(u32 *p, u32 c, u32 n) // n: a multiple of 8
{
    for (u32 *e = p + n; p < e; p += 8)
        p[0] = p[1] = p[2] = p[3] = p[4] = p[5] = p[6] = p[7] = c;
}

// Most backgrounds are empty over most of the screen. Looked at once per row of tiles: nothing at all in it? All 32 or 64 tiles count.
static u32 row_seen[4]; // the row last looked at, + 1; its answer in bit 31
static bool empty_row(int n, u32 v, u32 c, const u8 *vram, u32 mask, u32 cb, const u16 *row, const u16 *far)
{
    u32 key = (v >> 3) + 1;
    if ((row_seen[n] & 0xFFFF) == key)
        return row_seen[n] >> 31;
    u32 last = 1024, words = c & 0x80 ? 16 : 8;
    bool empty = true;
    for (u32 i = 0; empty && i < (c >> 14 & 1 ? 64u : 32u); i++) {
        u32 e = (i < 32 ? row : far)[i & 31] & 1023;
        if (e == last)
            continue;
        last = e;
        const u32 *t = (const u32 *)(vram + ((cb + e * words * 4) & mask));
        for (u32 k = 0; k < words; k += 4)
            if (t[k] | t[k + 1] | t[k + 2] | t[k + 3])
                empty = false;
    }
    row_seen[n] = key | (u32)empty << 31;
    return empty;
}

static bool text_line(const u8 *io, const u8 *vram, u32 mask, u32 cbase, u32 sbase, int n, u32 y, u32 *out, int side)
{
    u32 c = IO16(8 + 2 * n), hx = IO16(0x10 + 4 * n), v = y + IO16(0x12 + 4 * n);
    u32 cb = (c >> 2 & 15) * 0x4000 + cbase, sb = (c >> 8 & 31) * 0x800 + sbase;
    v &= c >> 15 ? 511 : 255;
    if (v >= 256)
        sb += c >> 14 & 1 ? 0x1000 : 0x800;
    const u16 *row = (const u16 *)(vram + ((sb + (v >> 3 & 31) * 64) & mask));
    const u16 *far = (const u16 *)(vram + (((const u8 *)row - vram + 0x800) & mask));
    if (empty_row(n, v, c, vram, mask, cb, row, far))
        return false;
    bool some = false;
    for (s32 x = -side, end = 256 + side; x < end;) { // tile by tile; most are empty
        u32 h = (x + hx) & (c >> 14 & 1 ? 511 : 255), e = (h >= 256 ? far : row)[h >> 3 & 31], fx = h & 7;
        u32 fy = e >> 11 & 1 ? 7 - (v & 7) : v & 7;
        s32 stop = x + 8 - (s32)fx < end ? x + 8 - (s32)fx : end;
        const u32 *t = (const u32 *)(vram + ((cb + (e & 1023) * (c & 0x80 ? 64 : 32) + fy * (c & 0x80 ? 8 : 4)) & mask));
        u32 flip = e >> 10 & 1 ? 7 : 0;
        if (!(c & 0x80 ? t[0] | t[1] : t[0])) {
            while (x < stop)
                out[x++] = 0;
            continue;
        }
        some = true;
        if (c & 0x80)
            for (; x < stop; x++, fx++) {
                u32 i = ((const u8 *)t)[fx ^ flip];
                out[x] = i ? colors[i] : 0;
            }
        else {
            const u32 *bank = colors + (e >> 12 << 4);
            for (; x < stop; x++, fx++) {
                u32 i = t[0] >> (fx ^ flip) * 4 & 15;
                out[x] = i ? bank[i] : 0;
            }
        }
    }
    return some;
}

static void affine_line(const u8 *io, const u8 *vram, u32 mask, u32 cbase, u32 sbase, int n, u32 y, u32 *out, int side)
{
    u32 c = IO16(8 + 2 * n), o = 0x20 + 16 * (n - 2), size = 128u << (c >> 14);
    u32 cb = (c >> 2 & 15) * 0x4000 + cbase, sb = (c >> 8 & 31) * 0x800 + sbase;
    s32 u = ((s32)(IO32(o + 8) << 4) >> 4) + (s16)IO16(o + 2) * (s32)y, v = ((s32)(IO32(o + 12) << 4) >> 4) + (s16)IO16(o + 6) * (s32)y;
    u -= side * (s16)IO16(o);
    v -= side * (s16)IO16(o + 4);
    for (s32 x = -side; x < 256 + side; x++, u += (s16)IO16(o), v += (s16)IO16(o + 4)) {
        u32 px = u >> 8, py = v >> 8;
        out[x] = 0;
        if (px >= size || py >= size) {
            if (!(c >> 13 & 1))
                continue;
            px &= size - 1;
            py &= size - 1;
        }
        u32 t = vram[(sb + (py >> 3) * (size >> 3) + (px >> 3)) & mask], i = vram[(cb + t * 64 + (py & 7) * 8 + (px & 7)) & mask];
        if (i)
            out[x] = colors[i];
    }
}

// Sprites on this line. pri: 0-3, 4 = none; +8 = see-through sprite. mark: NULL, or the sprites that only cut a window are looked at instead
// and set `mark` where they are. side: out and pri also reach that far past both edges. Only rain and snow go there: the ones near one
// edge fall past the other as well, as the game makes no others.
// Returns which of the priorities 0-3 are there, as bits; bit 4: some are see-through.
static u32 here[192][4]; // which sprites touch each line
// The arrow in the corner above the town: on a DS it is touched to look at the sky. Here that is a button on the panel. Two sprites side by side.
static bool arrow(const u16 *o)
{
    return (o[0] & 0xDF00) == 0 && (o[1] & 0xC1FF) == (0x4000 | 231) && ((o[0] & 255) <= 16 || (o[0] & 255) >= 240) &&
           (o[4] & 0xDFFF) == (0x8000 | (o[0] & 255)) && (o[5] & 0xC1FF) == 247 && o[6] == o[2] + 2;
}
static void sprites_sort(const u16 *oam, bool town)
{
    static const u8 high[3][4] = {{8, 16, 32, 64}, {8, 8, 16, 32}, {16, 32, 32, 64}};
    memset(here, 0, sizeof here);
    for (u32 k = 0; k < 128; k++) {
        u32 a0 = oam[k * 4], shape = a0 >> 14, twice = a0 >> 9 & 1;
        if (town && k < 127 && arrow(oam + k * 4)) {
            k++;
            continue;
        }
        if (shape == 3 || (!(a0 >> 8 & 1) && twice))
            continue;
        u32 h = high[shape][oam[k * 4 + 1] >> 14] << twice;
        for (u32 i = 0, y = a0 & 255; i < h; i++, y = (y + 1) & 255)
            if (y < 192)
                here[y][k >> 5] |= 1u << (k & 31);
    }
}
static u32 sprite_line(const u16 *oam, const u8 *vram, u32 mask, u32 dispcnt, s32 y, u32 *out, u8 *pri, u8 *mark, int side)
{
    static const u8 size[3][4][2] = {{{8, 8}, {16, 16}, {32, 32}, {64, 64}}, {{16, 8}, {32, 8}, {32, 16}, {64, 32}}, {{8, 16}, {8, 32}, {16, 32}, {32, 64}}};
    bool linear = dispcnt >> 4 & 1;
    u32 found = 0, step = linear ? 32u << (dispcnt >> 20 & 3) : 32;
    if (mark)
        memset(mark, 0, 256);
    else
        memset(pri - side, 4, 256 + 2 * side);
    for (int g = 0; g < 4; g++)
    for (u32 bits = here[y][g]; bits; bits &= bits - 1) {
        int k = g * 32 + __builtin_ctz(bits);
        u32 a0 = oam[k * 4], a1 = oam[k * 4 + 1], a2 = oam[k * 4 + 2], shape = a0 >> 14, kind = a0 >> 10 & 3;
        bool affine = a0 >> 8 & 1, twice = a0 >> 9 & 1;
        if ((!affine && twice) || shape == 3 || (mark ? kind != 2 : kind >= 2))
            continue;
        s32 w = size[shape][a1 >> 14][0], h = size[shape][a1 >> 14][1], bw = affine && twice ? w * 2 : w, bh = affine && twice ? h * 2 : h;
        s32 top = a0 & 255, left = (s32)(a1 << 23) >> 23, row = y - top;
        if (top + bh > 256 && y < top + bh - 256)
            row += 256;
        if (row < 0 || row >= bh || left <= -bw || left >= 256)
            continue;
        int sky = side && affine && twice && shape == 2 && a2 >> 12 == 12 && (a2 >> 10 & 3) == 2 ? side : 0;
        bool c256 = a0 >> 13 & 1;
        u32 p = a2 >> 10 & 3, base = (a2 & 1023) * step, pitch = (linear ? (u32)w >> 3 : c256 ? 16 : 32) * (c256 ? 64 : 32), bank = (a2 >> 12) * 16;
        s32 pa = 256, pb = 0, pc = 0, pd = 256;
        if (affine) {
            const u16 *g = oam + (a1 >> 9 & 31) * 16;
            pa = (s16)g[3], pb = (s16)g[7], pc = (s16)g[11], pd = (s16)g[15];
        }
        if (!affine && !mark) { // the usual case, tile by tile
            u32 v = a1 >> 13 & 1 ? h - 1 - row : row, at = base + (v >> 3) * pitch + (v & 7) * (c256 ? 8 : 4), flip = a1 >> 12 & 1 ? 7 : 0;
            const u32 *look = colors + 256 + (c256 ? 0 : bank);
            u8 mine = p | (kind == 1) << 3;
            for (s32 c = left < 0 ? -left : 0, to = left + w > 256 ? 256 - left : w; c < to;) {
                u32 u = flip ? w - 1 - c : c;
                s32 stop = c + 8 - (c & 7) < to ? c + 8 - (c & 7) : to; // widths are whole tiles, so flipping keeps the borders
                const u32 *t = (const u32 *)(vram + ((at + (u >> 3) * (c256 ? 64 : 32)) & mask));
                if (!(c256 ? t[0] | t[1] : t[0])) {
                    c = stop;
                    continue;
                }
                for (; c < stop; c++) {
                    u32 fx = (c & 7) ^ flip, i = c256 ? ((const u8 *)t)[fx] : t[0] >> fx * 4 & 15;
                    s32 x = left + c;
                    if (!i || (pri[x] & 7) <= p)
                        continue;
                    out[x] = look[i];
                    pri[x] = mine;
                    found |= 1 << p | (kind == 1) << 4;
                }
            }
            continue;
        }
        s32 left0 = left - (sky ? 256 : 0);
        for (s32 at0 = left0; at0 <= left + (sky ? 256 : 0); at0 += 256) {
            s32 from = at0 < -sky ? -sky - at0 : 0, to = at0 + bw > 256 + sky ? 256 + sky - at0 : bw;
            for (s32 c = from; c < to; c++) {
                s32 x = at0 + c;
                if (!mark && (pri[x] & 7) <= p)
                    continue;
                s32 u = c, v = row;
                if (affine) {
                    u = ((pa * (c - bw / 2) + pb * (row - bh / 2)) >> 8) + w / 2;
                    v = ((pc * (c - bw / 2) + pd * (row - bh / 2)) >> 8) + h / 2;
                    if (u < 0 || v < 0 || u >= w || v >= h)
                        continue;
                } else {
                    if (a1 >> 12 & 1) u = w - 1 - u;
                    if (a1 >> 13 & 1) v = h - 1 - v;
                }
                u32 at = base + (v >> 3) * pitch, i;
                if (c256)
                    i = vram[(at + (u >> 3) * 64 + (v & 7) * 8 + (u & 7)) & mask];
                else if ((i = vram[(at + (u >> 3) * 32 + (v & 7) * 4 + (u >> 1 & 3)) & mask] >> (u & 1) * 4 & 15))
                    i += bank;
                if (!i)
                    continue;
                if (mark) {
                    mark[x] = 1;
                    continue;
                }
                out[x] = colors[256 + i];
                pri[x] = p | (kind == 1) << 3;
                found |= 1 << p | (kind == 1) << 4;
            }
        }
    }
    return found;
}

// The game's round wipes: an interrupt on every line copies the next left and right edge of window 0 from a table of 96
// entries, used forwards and then backwards. NULL if none is going on.
static const u16 *wipe_table(void)
{
    u32 at = *(const u32 *)0x021C6190; // what the game runs on every line
    for (int i = 0; i < 16 && at - 0x02000000 < 0x3FFFE0 && !(at & 3); i++, at = *(const u32 *)(at + 0x18)) {
        u32 table = *(const u32 *)0x021C3CBC;
        if (*(const u32 *)(at + 12) == 0x020417BD && table - 0x02000000 < 0x3FFF00 && !(table & 1))
            return (const u16 *)table;
    }
    return NULL;
}

static bool in_window(const u8 *io, int n, u32 y)
{
    u32 v = IO16(0x44 + 2 * n), a = v >> 8, b = v & 255;
    return a <= b ? y >= a && y < b : y >= a || y < b;
}

// Compose engine n. Everything behind the 3D picture goes to `under` (opaque), everything in front of it to
// `over` (transparent where empty). Returns true if anything is in `over`. Pixel (x, y) is at xs[x] + ys[y].
// wide: also fill SIDE pixels beyond the left and right edges, for the wide top screen. Only a background that
// reaches an edge goes on past it (wipes, full pictures). Side pixel s (0-31 left, 32-63 right) of line y is at xs[y] + ys[192 + s].
#define SIDE 32
struct Ring layers_ring; // see gx.h
static u32 skip[2]; // backgrounds to leave out of the next pictures, as bits

// One background of engine n put over a finished picture. True if there was anything.
static bool put(int n, int b, u32 *out, const u16 *xs, const u32 *ys)
{
    const u8 *io = core_io() + (n ? 0x1000 : 0), *bg = (const u8 *)(n ? 0x06200000 : 0x06000000);
    const u16 *pal = (const u16 *)(0x05000000 + (n ? 0x400 : 0));
    u32 d = IO32(0), bld = IO16(0x50), k = bld >> 6 & 3, eva = IO16(0x52) & 31;
    bool any = false;
    eva = k != 1 || !(bld >> b & 1) || eva > 16 ? 16 : eva;
    if (!(d >> (8 + b) & 1) || !eva)
        return false;
    for (int i = 0; i < 256; i++)
        colors[i] = rgba(pal[i]);
    memset(row_seen, 0, sizeof row_seen);
    for (u32 y = 0; y < 192; y++) {
        static u32 line[256];
        if (!text_line(io, bg, n ? 0x1FFFF : 0x7FFFF, n ? 0 : (d >> 24 & 7) * 0x10000, n ? 0 : (d >> 27 & 7) * 0x10000, b, y, line, 0))
            continue;
        for (u32 x = 0; x < 256; x++) {
            u32 *o = &out[xs[x] + ys[y]];
            if (line[x])
                *o = eva == 16 ? line[x] : *o & 255 ? mix(line[x], eva, *o, 16 - eva) : (line[x] & ~255u) | eva * 255 / 16;
        }
        any = true;
    }
    return any;
}

// The title screen. On a DS the logo is on the upper screen, in front of the sky, and TOUCH TO START below, over the town. Here the town is
// on top: the logo (engine B's background 2) goes over it, and the words (engine A's background 3) to the sky on the touch screen.
bool layers_title(void)
{
    const u8 *io = core_io();
    u32 a = IO32(0), b = IO32(0x1000);
    return !*(const u32 *)0x021D085C && (a & 0x10F) == 0x108 && (b & 0x407) == 0x401 && IO16(0x100C) == 0x0E01 && !(io[0x305] >> 7);
}
void layers_swap(bool title) // before the two pictures are made
{
    skip[0] = title ? 1 << 3 : 0;
    skip[1] = title ? 1 << 2 : 0;
}
bool layers_logo(u32 *over, const u16 *xs, const u32 *ys) { return put(1, 2, over, xs, ys); }
void layers_words(u32 *lower, const u16 *xs, const u32 *ys) { put(0, 3, lower, xs, ys); }
bool layers_rings;
bool layers_draw(int n, u32 *under, u32 *over, const u16 *xs, const u32 *ys, bool wide)
{
    const u8 *io = core_io() + (n ? 0x1000 : 0), *bg = (const u8 *)(n ? 0x06200000 : 0x06000000), *obj = (const u8 *)(n ? 0x06600000 : 0x06400000);
    u32 bgmask = n ? 0x1FFFF : 0x7FFFF, objmask = n ? 0x1FFFF : 0x3FFFF, d = IO32(0) & ~(skip[n] << 8), mode = d & 7, bld = IO16(0x50), eva = IO16(0x52) & 31, evb = IO16(0x52) >> 8 & 31, evy = IO16(0x54) & 31;
    const u16 *pal = (const u16 *)(0x05000000 + (n ? 0x400 : 0)), *oam = (const u16 *)(0x07000000 + (n ? 0x400 : 0));
    u32 cbase = n ? 0 : (d >> 24 & 7) * 0x10000, sbase = n ? 0 : (d >> 27 & 7) * 0x10000, blend = bld >> 6 & 3;
    bool three = !n && d >> 3 & 1 && d >> 8 & 1, any = false;
    eva = eva > 16 ? 16 : eva, evb = evb > 16 ? 16 : evb, evy = evy > 16 ? 16 : evy;
    if (blend >= 2 && !evy)
        blend = 0; // brighter or darker by nothing
    if (d >> 12 & 1)
        sprites_sort(oam, !n && wide);
    if (!n)
        layers_ring.on = false;
    bool open = false; // the wipe is left to the graphics chip
    if (blend >= 2 && (three && bld & 1)) // a fade that includes the 3D picture is drawn over everything instead
        blend = 0;
    for (int i = 0; i < 512; i++)
        colors[i] = rgba(pal[i]);
    memset(row_seen, 0, sizeof row_seen);
    const bool plain = xs[1] == 1 && xs[255] == 255; // lines lie in memory as they are
    const u16 *wipe = d >> 13 & 1 && IO16(4 - (n ? 0x1000 : 0)) >> 4 & 1 ? wipe_table() : NULL;
    s32 round = 0; // the wipe's radius squared, for the sides
    for (s32 y = 0; wipe && y < 96; y++) {
        s32 h = ((s32)(wipe[y] & 255) - (s32)(wipe[y] >> 8)) / 2;
        if (h > 0 && (h < 126 || y == 0)) // lines as wide as the DS screen say no more than that
            round = h * h + (95 - y) * (95 - y);
    }
    for (u32 y = 0; y < 192; y++) {
        static u32 sprites_[256 + 2 * SIDE], lines[256 + 2 * SIDE];
        u32 *line = lines + SIDE, *sprite = sprites_ + SIDE;
        int side = wide ? SIDE : 0;
        static u8 pris[256 + 2 * SIDE], win[256] __attribute__((aligned(4))), beside[2 * SIDE] __attribute__((aligned(4)));
        static u8 top[256 + 2 * SIDE]; // the layer each pixel shows so far, only kept if something may blend with it; 5 = none, 0 = the 3D picture
        u8 *pri = pris + SIDE;
        u32 yo = ys[y];
        bool shown = (d >> 16 & 3) == 1;
        const u32 back = !shown ? 0xFFFFFFFF : bld >> 5 & 1 && blend >= 2 ? mix(colors[0], 16 - evy, blend == 2 ? ~0u : 0, evy) : colors[0];
        if (plain)
            fill(under + yo, back, 256);
        else
            for (u32 x = 0; x < 256; x++)
                under[xs[x] + yo] = back;
        if (over && plain)
            fill(over + yo, 0, 256);
        else if (over)
            for (u32 x = 0; x < 256; x++)
                over[xs[x] + yo] = 0;
        for (u32 s = 0; wide && s < 2 * SIDE; s++) {
            under[xs[y] + ys[192 + s]] = under[xs[0] + yo];
            if (over)
                over[xs[y] + ys[192 + s]] = 0;
        }
        if (!shown)
            continue;
        bool windows = d >> 13 & 7;
        if (windows) {
            memset(win, IO16(0x4A) & 63, 256);
            if (d >> 15 & 1 && d >> 12 & 1) { // the window that sprites cut out
                static u8 mark[256];
                sprite_line(oam, obj, objmask, d, y, NULL, NULL, mark, 0);
                for (int x = 0; x < 256; x++)
                    if (mark[x])
                        win[x] = IO16(0x4A) >> 8 & 63;
            }
            for (int k = 1; k >= 0; k--)
                if (open && !k)
                    memset(win, IO16(0x48) & 63, 256);
                else if (d >> (13 + k) & 1 && in_window(io, k, y)) {
                    u32 h = wipe && !k ? wipe[y < 96 ? y : 191 - y] : IO16(0x40 + 2 * k), a = h >> 8, b = h & 255, m = IO16(0x48) >> 8 * k & 63;
                    if (a <= b)
                        memset(win + a, m, b - a);
                    else {
                        memset(win, m, b);
                        memset(win + a, m, 256 - a);
                    }
                }
        }
        if (windows && wide)
            win[255] = win[254]; // a window's right edge cannot go past 255, which leaves a line where the sides join on
        if (windows && wide && !open && !wipe) {
            memset(beside, win[0], SIDE);
            memset(beside + SIDE, win[255], SIDE);
        }
        for (s32 s = 0; windows && wide && (open || wipe) && s < 2 * SIDE; s++) {
            s32 out = 129 + (s < SIDE ? SIDE - 1 - s : s - SIDE), up = y < 96 ? 95 - y : y - 96;
            if (open)
                beside[s] = IO16(0x48) & 63;
            else
                beside[s] = (out * out + up * up <= round ? IO16(0x48) : IO16(0x4A)) & 63;
        }
        u32 same; // the windows' answer, if it is the same all along the line
        if (windows) {
            u32 w = *(const u32 *)win, other = 0;
            for (u32 i = 0; i < 64; i++)
                other |= ((const u32 *)win)[i] ^ w;
            for (u32 i = 0; wide && i < 2 * SIDE / 4; i++)
                other |= ((const u32 *)beside)[i] ^ w;
            other |= (w ^ w >> 8) & 0xFFFFFF;
            windows = other;
            same = w & 63;
        } else
            same = 63;
        bool sprites = d >> 12 & 1;
        u32 found = 0;
        if (sprites)
            found = sprite_line(oam, obj, objmask, d, y, sprite, pri, NULL, side);
        bool track = blend == 1 || found >> 4;
        if (track)
            memset(top, 5, sizeof top);
        u32 *to = under;
        for (int p = 3; p >= 0; p--) {
            for (int b = 4; b >= 0; b--) { // backgrounds 3 to 0, then sprites (as b == -1 below)
                int l = b - 1;
                u32 id = l < 0 ? 4 : (u32)l;
                if (l < 0 ? !(found >> p & 1) : !(d >> (8 + l) & 1) || (IO16(8 + 2 * l) & 3) != p)
                    continue;
                if (!windows && !(same >> id & 1) && !(l == 0 && three))
                    continue; // hidden all along the line
                const u32 *src = line;
                if (l == 0 && three) {
                    to = over;
                    if (track)
                        memset(top, 0, sizeof top);
                    continue;
                }
                if (l < 0)
                    src = sprite;
                else if ((l == 3 && (mode == 1 || mode == 2)) || (l == 2 && (mode == 2 || mode == 4)))
                    affine_line(io, bg, bgmask, cbase, sbase, l, y, line, side);
                else if ((l == 3 && mode >= 3) || (l == 2 && mode >= 5))
                    continue; // extended backgrounds: not met yet
                else if (!text_line(io, bg, bgmask, cbase, sbase, l, y, line, side))
                    continue; // nothing on this line
                bool target = bld >> id & 1 && (windows || same >> 5);
                if (blend == 1 && to == over && !(bld >> 8 & 31))
                    target = false; // nothing in front of the 3D picture to mix with
                if (l < 0 ? !(target && blend) && !(found >> 4) : windows && !(target && blend)) { // sprites, or windows; no effect
                    u32 *o = to + yo;
                    for (u32 x = 0; x < 256; x++)
                        if ((l < 0 ? (pri[x] & 7) == (u32)p : src[x] != 0) && (!windows || win[x] >> id & 1)) {
                            o[xs[x]] = src[x];
                            if (track)
                                top[x] = id;
                            any |= to == over;
                        }
                    for (u32 k = 0; wide && k < 2 * SIDE; k++) {
                        s32 from = k < SIDE ? (s32)k - SIDE : (s32)k + 256 - SIDE;
                        if ((l < 0 ? (pri[from] & 7) == (u32)p : src[from] && src[k < SIDE ? 0 : 255]) && (!windows || beside[k] >> id & 1)) {
                            to[xs[y] + ys[192 + k]] = src[from];
                            if (track)
                                top[256 + k] = id;
                            any |= to == over;
                        }
                    }
                    continue;
                }
                if (l >= 0 && !windows && !(target && blend)) { // the usual case, without any effect
                    u32 *o = to + yo, some = 0;
                    for (u32 x = 0; x < 256; x++)
                        if (src[x]) {
                            o[xs[x]] = src[x];
                            some = 1;
                            if (track)
                                top[x] = id;
                        }
                    for (u32 k = 0; side && k < 2 * SIDE; k++) {
                        u32 c = line[k < SIDE ? (s32)k - SIDE : (s32)k + 256 - SIDE];
                        if (c && src[k < SIDE ? 0 : 255]) {
                            to[xs[y] + ys[192 + k]] = c;
                            if (track)
                                top[256 + k] = id;
                        }
                    }
                    any |= some && to == over;
                    continue;
                }
                for (u32 i = 0; i < (!wide ? 256 : 256 + 2 * SIDE); i++) {
                    // x: the pixel whose window and edge rules count; i from 256 on: the sides
                    u32 x = i < 256 ? i : i < 256 + SIDE ? 0 : 255, at = i < 256 ? xs[i] + yo : xs[y] + ys[i - 64];
                    s32 from = i < 256 ? (s32)i : i < 256 + SIDE ? (s32)i - 256 - SIDE : (s32)i - SIDE;
                    u32 c = l >= 0 && i >= 256 && !src[x] ? 0 : src[from];
                    if (l < 0 ? (pri[from] & 7) != (u32)p : !c)
                        continue;
                    bool effect = target;
                    if (windows) {
                        u32 w = i < 256 ? win[x] : beside[i - 256];
                        if (!(w >> id & 1))
                            continue;
                        effect = effect && w >> 5 & 1;
                    }
                    u32 *o = &to[at], was = *o;
                    // Mixing needs a layer underneath that is marked for it too: the answers' yellow box lies on the speech bubble unmixed.
                    if (((effect && blend == 1) || (l < 0 && pri[from] & 8)) && bld >> (8 + top[i]) & 1)
                        c = was & 255 ? mix(c, eva, was, evb) : (c & ~255u) | eva * 255 / 16;
                    else if (effect && blend >= 2)
                        c = mix(c, 16 - evy, blend == 2 ? ~0u : 0, evy);
                    *o = c;
                    if (track)
                        top[i] = id;
                    any |= to == over;
                }
            }
        }
        // A round wipe with one colour around it: the hole is left open here, and drawn 60 times a second by the graphics chip.
        if (layers_rings && !y && wipe && !open && wide && over && (over[xs[0] + yo] & 255) == 255) {
            layers_ring = (struct Ring){true, __builtin_sqrtf(round), over[xs[0] + yo]};
            open = true;
            any = false;
            y = -1;
        }
    }
    return any;
}

// Fade over the whole picture of engine n: 0-16, positive = towards white, negative = towards black.
int layers_fade(int n)
{
    const u8 *io = core_io() + (n ? 0x1000 : 0);
    u32 m = IO16(0x6C), k = m & 31, bld = IO16(0x50), y = IO16(0x54) & 31;
    k = k > 16 ? 16 : k, y = y > 16 ? 16 : y;
    if (m >> 14 == 1 && k) return k;
    if (m >> 14 == 2 && k) return -(int)k;
    if (!n && bld >> 7 & 1 && bld & 1 && IO32(0) >> 3 & 1)
        return bld >> 6 & 1 ? -(int)y : (int)y;
    return 0;
}
