// Twice the size for the DS's 2D pictures, with the stairs in slanted edges cut off, so that stretching them to the 3DS's screen looks
// smooth. Only what changed since the last time is done again. Freestanding.
#include "scale.h"

static u32 premultiplied(u32 c) // the edges of see-through pictures would darken otherwise
{
    u32 a = c & 255;
    if (a == 255 || !c)
        return c;
    return ((c >> 24) * a / 255) << 24 | ((c >> 16 & 255) * a / 255) << 16 | ((c >> 8 & 255) * a / 255) << 8 | a;
}

static bool differ(const u32 *a, const u32 *b) // 1024 pixels
{
    for (const u32 *e = a + 1024; a < e; a += 8, b += 8)
        if ((a[0] ^ b[0]) | (a[1] ^ b[1]) | (a[2] ^ b[2]) | (a[3] ^ b[3]) | (a[4] ^ b[4]) | (a[5] ^ b[5]) | (a[6] ^ b[6]) | (a[7] ^ b[7]))
            return true;
    return false;
}

// src, was: 256x256, lines one after the other; lines 192-223 and 224-255 are pictures of their own. out: a 512x512 texture.
u32 scale_plane(const u32 *src, u32 *was, u32 *out, bool all)
{
    static const u8 spread[8] = {0, 1, 4, 5, 16, 17, 20, 21};
    u8 dirty[66] = {0};
    u32 done = 0;
    for (u32 b = 0; b < 64; b++)
        if (all || differ(src + b * 1024, was + b * 1024)) {
            dirty[b] = dirty[b + 1] = dirty[b + 2] = 1; // the lines next to it look at it
            memcpy(was + b * 1024, src + b * 1024, 4096);
        }
    for (u32 b = 0; b < 64; b++) {
        if (!dirty[b + 1])
            continue;
        done++;
        for (u32 k = 0; k < 4; k++) {
            u32 y = b * 4 + k;
            const u32 *p = src + y * 256, *up = y == 0 || y == 192 || y == 224 ? p : p - 256, *dn = y == 191 || y == 223 || y == 255 ? p : p + 256;
            u32 *o = out + b * 4096, a = spread[k * 2] * 2, z = spread[k * 2 + 1] * 2;
            for (u32 x = 0; x < 256; x++) {
                if (!(x & 3) && !((p[x] ^ p[x + 1]) | (p[x] ^ p[x + 2]) | (p[x] ^ p[x + 3]) | (up[x] ^ dn[x]) | (up[x + 1] ^ dn[x + 1]) |
                                  (up[x + 2] ^ dn[x + 2]) | (up[x + 3] ^ dn[x + 3]))) { // nothing slanted: four pixels of one colour
                    u32 *t = o + (x >> 2) * 64 + a, *v = o + (x >> 2) * 64 + z, c = premultiplied(p[x]);
                    t[0] = t[1] = t[4] = t[5] = t[16] = t[17] = t[20] = t[21] = c;
                    v[0] = v[1] = v[4] = v[5] = v[16] = v[17] = v[20] = v[21] = c;
                    x += 3;
                    continue;
                }
                u32 c = p[x], u = up[x], d = dn[x], l = x ? p[x - 1] : c, r = x < 255 ? p[x + 1] : c, tl = c, tr = c, bl = c, br = c;
                if (u != d && l != r) {
                    tl = l == u ? l : c;
                    tr = r == u ? r : c;
                    bl = l == d ? l : c;
                    br = r == d ? r : c;
                }
                u32 *t = o + (x >> 2) * 64 + spread[(x & 3) * 2];
                if (c == tl && c == tr && c == bl && c == br)
                    t[a] = t[a + 1] = t[z] = t[z + 1] = premultiplied(c);
                else {
                    t[a] = premultiplied(tl), t[a + 1] = premultiplied(tr);
                    t[z] = premultiplied(bl), t[z + 1] = premultiplied(br);
                }
            }
        }
    }
    return done;
}
