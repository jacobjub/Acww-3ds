// New Leaf-style bottom screen. The map is worked out the way the game's own map menu does it (ov code at 02292360),
// by asking the game's own functions; icons and lettering come from the user's ROM. Freestanding, like core.c.
#include "ui.h"
#include "gx.h"
#define R8(a)  (*(volatile u8 *)(a))
#define R16(a) (*(volatile u16 *)(a))
#define R32(a) (*(volatile u32 *)(a))
#define GAME(type, at, ...) ((type (*)(__VA_ARGS__))((at) | 1)) // Thumb functions of the game
extern const u8 *core_io(void);

#define PLAYER   R32(0x021D085C)      // the player; position at +5C: x, y, z, 8192 per square; none on the title screen
#define OUTDOORS (R32(0x021BFAC4) != 0) // a town has more than one block of land; rooms have one
#define TOWN_NAME 0x021D7354u         // 8 letters: 1 = A, 27 = a, 53 = 0

// ------------------------------------------------------------- files in the ROM
static u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static const u8 *rom_file(const char *path, u32 *size)
{
    const u8 *fnt = core_rom + rd32(core_rom + 0x40), *fat = core_rom + rd32(core_rom + 0x48);
    u32 dir = 0;
    for (;;) {
        const u8 *d = fnt + dir * 8, *q = fnt + rd32(d);
        u32 id = d[4] | d[5] << 8, n = 0;
        while (path[n] && path[n] != '/')
            n++;
        for (;; ) {
            u32 k = *q & 127, sub = *q >> 7;
            if (!*q++)
                return NULL;
            if (k == n && !memcmp(q, path, n) && sub == (path[n] == '/')) {
                if (!sub) {
                    u32 a = rd32(fat + id * 8);
                    *size = rd32(fat + id * 8 + 4) - a;
                    return core_rom + a;
                }
                dir = (q[k] | q[k + 1] << 8) & 0xFFF;
                path += n + 1;
                break;
            }
            q += k + (sub ? 2 : 0);
            id += !sub;
        }
    }
}
static u32 unpack(const u8 *s, u8 *out, u32 room) // "LZ77", then the DS's usual packing
{
    if (s[4] != 0x10)
        return 0;
    u32 n = s[5] | s[6] << 8 | s[7] << 16, o = 0;
    n = n > room ? room : n;
    s += 8;
    while (o < n) {
        u32 f = *s++;
        for (int b = 0; b < 8 && o < n; b++, f <<= 1) {
            if (!(f & 128)) {
                out[o++] = *s++;
                continue;
            }
            u32 len = (s[0] >> 4) + 3, back = ((s[0] & 15) << 8 | s[1]) + 1;
            s += 2;
            for (; len-- && o < n && back <= o; o++)
                out[o] = out[o - back];
        }
    }
    return o;
}

static const u8 *icons, *circles;  // 4-bit tiles, 32 across
static const u8 *map_pal, *obj_pal;
static u8 font[7168], widths[896];
static bool art_ok, art_tried;
static void art_load(void)
{
    u32 n;
    const u8 *a = rom_file("font/fontA_img.bin", &n), *b = rom_file("font/fontA_attr.bin", &n);
    icons = rom_file("menu/map/b_map_obj_0.bch", &n);
    circles = rom_file("menu/map/b_map_obj_1.bch", &n);
    map_pal = rom_file("menu/map/b_map_bg.bpl", &n);
    obj_pal = rom_file("menu/map/b_map_obj.bpl", &n);
    art_ok = a && b && icons && circles && map_pal && obj_pal && unpack(a, font, sizeof font) == sizeof font && unpack(b, widths, sizeof widths) == sizeof widths;
    art_tried = true;
}

// ------------------------------------------------------------- drawing into a plain picture
static u32 base[UI_H][UI_W];
static u32 *canvas = base[0]; // what is drawn on: this, or the label over the map
static int canvas_w = UI_W, canvas_h = UI_H;
static u32 blend(u32 a, u32 b, u32 k) // k of 256 parts b
{
    u32 out = 255;
    for (int s = 8; s < 32; s += 8)
        out |= (((a >> s & 255) * (256 - k) + (b >> s & 255) * k) >> 8) << s;
    return out;
}
static u32 color15(const u8 *p, u32 i)
{
    u32 c = p[i * 2] | p[i * 2 + 1] << 8, r = c & 31, g = c >> 5 & 31, b = c >> 10 & 31;
    return (r << 3 | r >> 2) << 24 | (g << 3 | g >> 2) << 16 | (b << 3 | b >> 2) << 8 | 255;
}
static void dot(int x, int y, u32 c, u32 k)
{
    if (x >= 0 && y >= 0 && x < canvas_w && y < canvas_h && k) {
        u32 *p = canvas + y * canvas_w + x;
        *p = k >= 256 ? c : blend(*p, c, k);
    }
}
// Smooth edges for the ROM's small pictures: enlarged four times with the stairs in slanted edges cut off, then every 4x4 made one again.
#define ART 24
static u32 art[ART * ART]; // the picture, 0 = clear
static u32 pick(const u32 *a, int n, int x, int y) { return x < 0 || y < 0 || x >= n || y >= n ? 0 : a[y * n + x]; }
static void twice(const u32 *a, int n, u32 *out)
{
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            u32 c = a[y * n + x], u = pick(a, n, x, y - 1), d = pick(a, n, x, y + 1), l = pick(a, n, x - 1, y), r = pick(a, n, x + 1, y);
            bool cut = u != d && l != r;
            u32 *o = out + y * 2 * n * 2 + x * 2;
            o[0] = cut && l == u ? l : c;
            o[1] = cut && r == u ? r : c;
            o[n * 2] = cut && l == d ? l : c;
            o[n * 2 + 1] = cut && r == d ? r : c;
        }
}
static u32 soft[ART * ART]; // the colour, with how much of it (0-255) in the lowest byte
static void soften(int n)
{
    static u32 b[ART * 2 * ART * 2], c[ART * 4 * ART * 4];
    twice(art, n, b);
    twice(b, n * 2, c);
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            u32 k = 0, red = 0, green = 0, blue = 0;
            for (int j = 0; j < 4; j++)
                for (int i = 0; i < 4; i++) {
                    u32 p = c[(y * 4 + j) * n * 4 + x * 4 + i];
                    if (p)
                        k++, red += p >> 24, green += p >> 16 & 255, blue += p >> 8 & 255;
                }
            soft[y * n + x] = k ? (red / k) << 24 | (green / k) << 16 | (blue / k) << 8 | (k * 255 / 16) : 0;
        }
}
static void put_soft(int x, int y, int n)
{
    for (int j = 0; j < n; j++)
        for (int i = 0; i < n; i++) {
            u32 p = soft[j * n + i], k = p & 255;
            dot(x + i, y + j, p | 255, k + (k >> 7));
        }
}
static u32 inside(int x, int y, int w, int h, int r) // 0..256: how much of a pixel a rounded box covers; x, y from its corner
{
    int cx = x < r ? r : x >= w - r ? w - r : -1, cy = y < r ? r : y >= h - r ? h - r : -1;
    if (cx < 0 || cy < 0)
        return 256;
    u32 n = 0;
    for (int j = 1; j < 8; j += 2)
        for (int i = 1; i < 8; i += 2) {
            int dx = (x - cx) * 8 + i, dy = (y - cy) * 8 + j;
            n += dx * dx + dy * dy <= r * r * 64;
        }
    return n * 16;
}
static void box(int x, int y, int w, int h, int r, u32 top, u32 bottom)
{
    for (int j = 0; j < h; j++) {
        u32 c = top == bottom ? top : blend(top, bottom, j * 256 / h);
        for (int i = 0; i < w; i++)
            dot(x + i, y + j, c, inside(i, j, w, h, r));
    }
}
static int glyph_of(u32 c)
{
    for (int i = 0; i < 224; i++)
        if ((widths[i * 4] | widths[i * 4 + 1] << 8) == (int)c)
            return i;
    return -1;
}
static int text(int x, int y, const char *s, u32 c, bool draw)
{
    for (; *s; s++) {
        int g = glyph_of((u8)*s);
        if (g < 0)
            continue;
        if (draw) {
            for (int j = 0; j < 256; j++)
                art[j] = font[g * 32 + j / 16 * 2 + (j >> 3 & 1)] >> (7 - (j & 7)) & 1 ? c : 0;
            soften(16);
            put_soft(x, y, 16);
        }
        x += widths[g * 4 + 2] + (*s != 0 ? 1 : 0);
    }
    return x;
}
static void centered(int x, int y, const char *s, u32 c) { text(x - (text(0, 0, s, 0, false) - 1) / 2, y, s, c, true); }
static u32 tile_pixel(const u8 *t, int x, int y) // 4-bit tiles, 32 across
{
    return t[(y / 8 * 32 + x / 8) * 32 + y % 8 * 4 + x % 8 / 2] >> (x & 1) * 4 & 15;
}
static u32 sprite(const u8 *t, int sx, int sy, int x, int y, u32 pal) // 0 = clear
{
    u32 i = tile_pixel(t, sx + x, sy + y);
    return i ? color15(obj_pal, pal * 16 + i) : 0;
}

// ------------------------------------------------------------- the map
#define SIDE 192 // the town on the screen: 64 squares, 3 pixels each
#define MAP_X 14
#define MAP_Y 38
static u8 ground[128][128], ground_shown[128][128]; // map colour of each quarter square
typedef struct { s16 x, y; u8 icon; } Place; // in half squares from the map's corner
#define MIRRORED 32 // the second slanted bridge is the first one the other way round
static Place places[17], places_shown[17];
static char town[9], town_shown[9];

static void look_ground(int row) // one row of squares
{
    GAME(void, 0x02030598, int)(1); // the town, even from inside a house
    for (int x = 0; x < 64; x++) {
        u8 a[4];
        if (!GAME(int, 0x02031098, u8 *, int, int)(a, x + 16, row + 16))
            memset(a, 0, 4);
        ground[row * 2][x * 2] = a[0] & 15;
        ground[row * 2][x * 2 + 1] = a[1] & 15;
        ground[row * 2 + 1][x * 2] = a[2] & 15;
        ground[row * 2 + 1][x * 2 + 1] = a[3] & 15;
    }
    GAME(void, 0x02030598, int)(0);
}
static void add_offset(const void *thing, int *x, int *y) // a building's middle, from its corner
{
    s32 v[4];
    const void *b = GAME(const void *, 0x020B27A4, const void *)(thing);
    *x = *x * 2 + 1;
    *y = *y * 2 + 1;
    if (b) {
        GAME(void, 0x020B28AC, const void *, s32 *, s32 *, s32 *, s32 *)(b, &v[0], &v[1], &v[2], &v[3]);
        *x += v[0] >> 11;
        *y += v[1] >> 11;
    }
}
static void look_places(void)
{
    Place *p = places;
    for (int i = 0; i < 17; i++)
        places[i].icon = 255;
    u32 land = GAME(u32, 0x0204DA0C, void)();
    if (!land)
        return;
    GAME(void, 0x02030598, int)(1);
    for (int y = 1; y < 5; y++)
        for (int x = 1; x < 5 && p < places + 3; x++) {
            u32 w = R32(land + 4), at = R32(land);
            if ((u32)x >= w || (u32)y >= R32(land + 8) || !at || !(GAME(u32, 0x020374E8, u32)(at + (x + w * y) * 0x28) & 4))
                continue;
            int bx, by;
            u32 kind = GAME(u32, 0x02030BE4, int *, int *, int, int)(&bx, &by, x, y);
            if (kind > 3)
                continue;
            static const u8 dx[4] = {2, 4, 1, 3}, dy[4] = {4, 2, 5, 5}, icon[4] = {8, 7, 9, MIRRORED};
            *p++ = (Place){bx * 2 + dx[kind] - 32, by * 2 + dy[kind] - 32, icon[kind]};
        }
    GAME(void, 0x02030598, int)(0);
    p = places + 3;
    for (int i = 0; i < 8; i++, p++) { // neighbours
        u32 a = GAME(u32, 0x0207BF60, u32, int)(0x021DFD8C, i);
        const u8 *home = (const u8 *)GAME(u32, 0x0207F170, u32)(a);
        if (!GAME(int, 0x02081038, const u8 *)(home))
            continue;
        u16 id = GAME(u32, 0x0204B1B4, int)(i);
        int x = home[0], y = home[1];
        add_offset(&id, &x, &y);
        *p = (Place){x - 32, y - 32, 0};
    }
    static const struct { u16 from, to, mask; u8 icon; } find[6] = {
        {0x5014, 0x501A, 1, 1}, {0x5000, 0x5000, 0x200, 2}, {0x5011, 0x5011, 0x800, 3}, // home, town hall, museum
        {0x500D, 0x5010, 2, 4}, {0x500C, 0x500C, 2, 5}, {0x500B, 0x500B, 0, 6}}; // Nook's shop, tailor, gate
    for (int i = 0; i < 6; i++, p++) {
        u16 from = find[i].from, to = find[i].to;
        int a, b, c, d, x, y;
        if (!GAME(int, 0x0204E9DC, u32, int *, int *, int *, int *, u16 *, u16 *, u32, u32)(land, &a, &b, &c, &d, &from, &to, find[i].mask, 0))
            continue;
        GAME(void, 0x0204EDF8, int *, int *, int, int, int, int)(&x, &y, a, b, c, d);
        const void *thing = &from;
        if (from != to)
            thing = GAME(const void *, 0x0204EBD8, u32, int, int, int, int, int)(land, x >> 4, y >> 4, x & 15, y & 15, 0);
        add_offset(thing, &x, &y);
        *p = (Place){x - 32, y - 32, find[i].icon};
    }
}

static u32 at(int x, int y) { return ground_shown[y < 0 ? 0 : y > 127 ? 127 : y][x < 0 ? 0 : x > 127 ? 127 : x]; }
static u32 smooth(int x, int y) // the map at twice the size, with the stairs in slanted edges cut off
{
    int mx = x >> 1, my = y >> 1, sx = x & 1 ? 1 : -1, sy = y & 1 ? 1 : -1;
    u32 h = at(mx + sx, my), v = at(mx, my + sy);
    return h == v && h != at(mx - sx, my) && v != at(mx, my - sy) ? h : at(mx, my);
}
static void draw_ground(int row) // one line of the screen
{
    for (int x = 0; x < SIDE; x++) {
        u32 r = 0, g = 0, b = 0;
        for (int j = 0; j < 3; j++)
            for (int i = 0; i < 3; i++) {
                u32 c = color15(map_pal, 16 + smooth((x * 3 + i) * 256 / (SIDE * 3), (row * 3 + j) * 256 / (SIDE * 3)));
                r += c >> 24, g += c >> 16 & 255, b += c >> 8 & 255;
            }
        dot(MAP_X + x, MAP_Y + row, (r / 9) << 24 | (g / 9) << 16 | (b / 9) << 8 | 255, inside(x, row, SIDE, SIDE, 8));
    }
}
static u32 icon_pixel(int icon, int x, int y)
{
    if (icon == MIRRORED) {
        icon = 9;
        x = 15 - x;
    }
    return (u32)x < 16 && (u32)y < 16 ? sprite(icons, icon * 16, 0, x, y, 1) : 0;
}
static void draw_places(void)
{
    for (int i = 0; i < 17; i++)
        if (places[i].icon != 255) {
            for (int j = 0; j < 256; j++)
                art[j] = icon_pixel(places[i].icon, j & 15, j >> 4);
            soften(16);
            put_soft(MAP_X + places[i].x * 3 / 2 - 8, MAP_Y + places[i].y * 3 / 2 - 8, 16);
        }
}

// ------------------------------------------------------------- the panel
#define WHITE  0xFFFFFFFFu
#define CREAM  0xFFF9E0FFu
#define TAN    0xF0CE92FFu
#define LEAF   0x4FB93CFFu
#define DARK   0x5A3B1EFFu
enum { ITEMS, MAP, TOOLS, SAVE, N_BUTTONS };
#define BX 218
#define BW 88
#define BH 44
#define BY(i) (38 + (i) * 49)
static const char *const labels[N_BUTTONS] = {"Items", "Map", "Tools", "Save"};
static int pressed = -1, pressed_shown = -1;

static void draw_button(int i)
{
    static const u32 tint[N_BUTTONS] = {0xFFB347FF, 0x7ED957FF, 0x6EC6FFFF, 0xFF9EB5FF};
    int x = BX, y = BY(i), low = pressed == i ? 2 : 0;
    for (int j = -2; j < BH + 3; j++) // clear what was there
        for (int k = -2; k < BW + 2; k++)
            dot(x + k, y + j, CREAM, 256);
    box(x, y + 3, BW, BH, 14, blend(tint[i], DARK, 90), blend(tint[i], DARK, 90));
    box(x, y + low, BW, BH, 14, blend(tint[i], WHITE, 90), tint[i]);
    box(x + 5, y + 5 + low, 34, 34, 17, WHITE, WHITE);
    for (int j = 0; j < 24 && i < TOOLS; j++) // the game's own round buttons, without their rims
        for (int k = 0; k < 24; k++)
            art[j * 24 + k] = sprite(circles, 16 + i * 24, 8, k, j, i ? 5 : 7);
    if (i < TOOLS) {
        soften(24);
        put_soft(x + 10, y + 10 + low, 24);
    }
    if (i == TOOLS) { // the four slots
        for (int j = 0; j < 4; j++)
            box(x + 18 + 8 * (j == 1) - 8 * (j == 3), y + 18 + low + 8 * (j == 2) - 8 * (j == 0), 8, 8, 3, tint[i], tint[i]);
    } else if (i == SAVE) {
        box(x + 12, y + 12 + low, 20, 20, 3, tint[i], tint[i]);
        box(x + 16, y + 12 + low, 12, 7, 1, WHITE, WHITE);
        box(x + 15, y + 22 + low, 14, 10, 1, WHITE, WHITE);
    }
    centered(x + 62, y + 14 + low, labels[i], DARK);
}
// Touch a place on the map and a label says what it is.
#define LABEL_H 22
static u32 label[LABEL_H * 160];
static int label_x, label_y, label_w, named = -1, label_left; // which place; pictures until it goes away
static const char *place_name(int i)
{
    static const char *const names[10] = {"", "Your home", "Town Hall", "Museum", "Nook's shop", "Able Sisters", "Town gate", "Bridge", "Bridge", "Bridge"};
    static char whose[24];
    int icon = places_shown[i].icon;
    if (icon == MIRRORED)
        return "Bridge";
    if (icon)
        return icon < 10 ? names[icon] : "";
    u32 villager = GAME(u32, 0x0207BF60, u32, int)(0x021DFD8C, i - 3), size, n = 0; // 0 is a neighbour's house
    const u8 *list = rom_file("ftr_info/dma.bin", &size); // "Rocco's pic": 28 bytes each
    if (villager && R8(villager + 0x6CB) < 150 && list && size > 0xA6F3 + 150 * 28)
        for (const u8 *s = list + 0xA6F3 + R8(villager + 0x6CB) * 28; n < 12 && *s >= ' ' && *s < 127 && *s != '\''; s++)
            whose[n++] = *s;
    if (!n)
        return "Neighbour's house";
    memcpy(whose + n, "'s house", 9);
    return whose;
}
static void draw_label(void)
{
    const char *s = place_name(named);
    int w = text(0, 0, s, 0, false) + 15, x = MAP_X + places_shown[named].x * 3 / 2, y = MAP_Y + places_shown[named].y * 3 / 2;
    label_w = w = w > 160 ? 160 : w;
    x -= w / 2;
    label_x = x < 10 ? 10 : x + w > MAP_X + SIDE + 2 ? MAP_X + SIDE + 2 - w : x;
    label_y = y - 32 < MAP_Y ? y + 10 : y - 32;
    for (int j = 0; j < LABEL_H; j++)
        memcpy(label + j * w, &base[label_y + j][label_x], w * 4);
    canvas = label, canvas_w = w, canvas_h = LABEL_H;
    box(0, 0, w, LABEL_H, 10, DARK, DARK);
    box(2, 2, w - 4, LABEL_H - 4, 8, WHITE, CREAM);
    text(8, 3, s, DARK, true);
    canvas = base[0], canvas_w = UI_W, canvas_h = UI_H;
}
static void draw_frame(void)
{
    for (int y = 0; y < UI_H; y++)
        for (int x = 0; x < UI_W; x++)
            base[y][x] = TAN;
    for (int y = -1; y < 13; y++) // spots, every other row shifted
        for (int x = -1; x < 18; x++)
            box(x * 20 + (y & 1) * 10, y * 20, 12, 12, 6, 0xF7DDAEFF, 0xF7DDAEFF);
    box(4, 29, 312, 208, 16, LEAF, LEAF);
    box(8, 32, 304, 202, 13, CREAM, CREAM);
    int w = text(0, 0, town_shown, 0, false) + 36;
    w = w < 120 ? 120 : w;
    box(160 - w / 2, 3, w, 23, 11, LEAF, LEAF);
    box(160 - w / 2 + 2, 5, w - 4, 19, 9, WHITE, CREAM);
    centered(160, 6, town_shown, DARK);
    for (int i = 0; i < N_BUTTONS; i++)
        draw_button(i);
}

// ------------------------------------------------------------- the tool chest, where the map is
// Four slots round the player's hands. Touching a tool in the pockets puts it into the chest, touching one in the chest takes it back; the
// C-stick takes a tool out, and the one before goes back to its own slot. The game does that itself, on its own time (02094B78 is what its Items menu asks), so the slot changes
// only once the tool really is in the hands: nothing is lost or doubled if the player is busy and the game turns it down.
#define PEOPLE 0x021D735Cu // the town's four, 228C bytes each
#define IS_TOOL(i) ((u32)(i) - 0x1369 <= 0x13A7 - 0x1369)
#define N_POCKET 10
#define SLOT 38
#define SWAPPING 0x3F // what the player is doing, at +7EC; requests waiting: +C78
#define IN_MENU  5
#define KEPT 0xFFF2   // in a slot: empty, its tool is in the hands
static const u8 slot_at[5][2] = {{77, 2}, {129, 50}, {77, 98}, {25, 50}, {77, 50}}; // up, right, down, left; the hands
static struct Tools { u16 item[5], pocket[N_POCKET]; s8 aim; bool here; } tools_now, tools_shown; // item[4]: in the hands
static u8 pocket_at[N_POCKET];
static bool tools, tools_new; // the page is open; draw it again
static int tool_touch = -1, tool_flick = -1, tool_wait, wait_slot, wait_to, aim = -1;
static bool tool_free; // let the player go when the swap is over
static u16 wait_want, wait_old;
static int pocket_x(int i) { return MAP_X + 3 + i % 5 * 38; }
static int pocket_y(int i) { return MAP_Y + 139 + i / 5 * 27; }

static void draw_item(int x, int y, u16 item, int size) // the game's own picture of it
{
    static const char sheet[] = "menu/icon/icon00.bch";
    static u32 b[32 * 32], c[64 * 64];
    char name[sizeof sheet];
    u32 n, k = GAME(u32, 0x0204BCB0, const u16 *)(&item);
    memcpy(name, sheet, sizeof name);
    name[14] += k / 160, name[15] += k / 16 % 10;
    const u8 *t = rom_file(name, &n), *colours = rom_file("menu/icon/b_obj_itm.bpl", &n);
    if (!t || !colours || k > 335)
        return;
    static const u8 kind[14] = {0, 1, 0, 0, 0, 1, 2, 1, 0, 1, 0, 1, 5, 1}; // palettes of pictures 13-26, as the game has them
    u32 pal = k >= 13 && k < 27 ? kind[k - 13] : k == 10 ? 3 : k == 331 ? 0 : k == 334 ? 3 : 1;
    for (int j = 0; j < 256; j++) {
        u32 px = j & 15, py = j >> 4, v = t[((k & 15) * 2 + px / 8 + py / 8 * 32) * 32 + py % 8 * 4 + px % 8 / 2] >> (px & 1) * 4 & 15;
        art[j] = v ? color15(colours, pal * 16 + v) : 0;
    }
    twice(art, 16, b);
    twice(b, 32, c);
    for (int j = 0; j < size; j++)
        for (int i = 0; i < size; i++) {
            u32 m = 0, red = 0, green = 0, blue = 0;
            for (int s = 0; s < 16; s++) {
                u32 p = c[(j * 8 + s / 4 * 2 + 1) * 8 / size * 64 + (i * 8 + s % 4 * 2 + 1) * 8 / size];
                if (p)
                    m++, red += p >> 24, green += p >> 16 & 255, blue += p >> 8 & 255;
            }
            if (m)
                dot(x + i, y + j, (red / m) << 24 | (green / m) << 16 | (blue / m) << 8 | 255, m * 16);
        }
}
static void draw_arrow(int way) // from the hands to a slot
{
    int x = MAP_X + slot_at[4][0] + SLOT / 2, y = MAP_Y + slot_at[4][1] + SLOT / 2, far = SLOT / 2 + (way & 1 ? 3 : 2);
    for (int j = 0; j < 7; j++)
        for (int i = -6 + j; i <= 6 - j; i++) {
            int d = far + j;
            dot(x + (way == 1 ? d : way == 3 ? -1 - d : i), y + (way == 2 ? d : way == 0 ? -1 - d : i), LEAF, 256);
        }
}
static void draw_tools(void)
{
    const struct Tools *t = &tools_now;
    for (int y = -6; y < SIDE; y++)
        for (int x = -6; x < SIDE + 6 && y < 0; x++) // icons at the edge of the map stick out
            dot(MAP_X + x, MAP_Y + y, CREAM, 256);
    for (int y = 0; y < SIDE; y++)
        for (int x = 0; x < SIDE; x++)
            dot(MAP_X + x, MAP_Y + y, 0xE4F3C8FF, inside(x, y, SIDE, SIDE, 8));
    for (int i = 0; i < 5; i++) {
        int x = MAP_X + slot_at[i][0], y = MAP_Y + slot_at[i][1];
        u32 rim = i == 4 || t->item[i] == KEPT ? 0xFFB347FF : t->aim == i ? 0xFF6F61FF : LEAF;
        box(x, y, SLOT, SLOT, i == 4 ? SLOT / 2 : 9, rim, rim);
        box(x + 2, y + 2, SLOT - 4, SLOT - 4, i == 4 ? SLOT / 2 - 2 : 7, WHITE, CREAM);
        if (i < 4)
            draw_arrow(i);
        if (IS_TOOL(t->item[i]))
            draw_item(x + 5, y + 5, t->item[i], 28);
    }
    bool any = false;
    for (int i = 0; i < N_POCKET; i++)
        if (t->pocket[i] != NO_ITEM) {
            box(pocket_x(i), pocket_y(i), 34, 25, 8, 0x9BC97AFF, 0x9BC97AFF);
            box(pocket_x(i) + 1, pocket_y(i) + 1, 32, 23, 7, WHITE, WHITE);
            draw_item(pocket_x(i) + 6, pocket_y(i) + 2, t->pocket[i], 21);
            any = true;
        }
    if (!any)
        centered(MAP_X + SIDE / 2, MAP_Y + 156, "No tools in your pockets", DARK);
}
static bool to_pocket(u32 bag, u16 it)
{
    int free = GAME(int, 0x02097EDC, u32)(bag);
    return free >= 0 && GAME(int, 0x02097F30, u32, const u16 *, int, int)(bag, &it, free, 0) == 1;
}
static bool stow(u16 *item, u32 bag, u16 it, int to) // to: a slot, or 4 for the pockets; wherever there is room, if not there
{
    if (it == NO_ITEM)
        return true;
    if (to < 4 && !IS_TOOL(item[to])) {
        item[to] = it;
        return true;
    }
    if (to_pocket(bag, it))
        return true;
    for (int pass = 0; pass < 2; pass++) // rather not in a slot that is kept for another one
        for (int i = 0; i < 4; i++)
            if (item[i] == NO_ITEM || (pass && item[i] == KEPT)) {
                item[i] = it;
                return true;
            }
    return false;
}
static void tools_step(u32 player)
{
    u32 me = GAME(u32, 0x0209750C, void)(), who = (me - PEOPLE) / 0x228C;
    int touched = tool_touch, flick = tool_flick;
    tool_touch = tool_flick = -1;
    struct Tools *t = &tools_now;
    memset(t, 0, sizeof *t);
    if (who > 3 || me != PEOPLE + who * 0x228C) { // a visitor in someone else's town
        tool_wait = 0;
        return;
    }
    u16 *item = core_chest.of[who].item, none = NO_ITEM, hand = R16(me + 0x220A);
    if (memcmp(core_chest.of[who].who, (const void *)(me + 0x2276), 20)) { // someone new lives here
        memcpy(core_chest.of[who].who, (const void *)(me + 0x2276), 20);
        for (int i = 0; i < 4; i++)
            item[i] = NO_ITEM;
        tool_wait = 0;
    }
    u32 bag = GAME(u32, 0x02098750, u32)(me), doing = R32(player + 0x7EC), asked_for = R32(player + 0xC78);
    if (tool_wait) {
        if (hand == wait_want) {
            if (wait_want != NO_ITEM) {
                for (int i = 0; i < 4; i++)
                    if (item[i] == KEPT && i != wait_to)
                        item[i] = NO_ITEM;
                item[wait_slot] = KEPT;
            }
            stow(item, bag, wait_old, wait_to); // there is room: the slot just emptied, if nothing else
            tool_wait = 0;
        } else if (tool_wait > 1) // give the game a few pictures to begin
            tool_wait--;
        else if (!asked_for && doing != SWAPPING) { // turned down or broken off: neither waiting to happen nor happening
            tool_wait = 0;
            if (hand == NO_ITEM && !stow(item, bag, wait_old, wait_to)) { // the old one is out of the hands already, and no room at all
                GAME(int, 0x02094B78, const u16 *)(&wait_want); // ask again
                tool_wait = 4;
            }
        }
    } else if (hand == NO_ITEM) // put away with the game's own menu, or broken: its slot is free
        for (int i = 0; i < 4; i++)
            if (item[i] == KEPT)
                item[i] = NO_ITEM;
    // After a swap the player stands still until told otherwise, as with the Items menu, which does this when it closes.
    if (tool_free && !tool_wait && !asked_for && doing != SWAPPING) {
        if (doing == IN_MENU)
            GAME(int, 0x02094C38, void)();
        tool_free = false;
    }
    int n = 0;
    for (int i = 0; i < N_POCKET; i++)
        t->pocket[i] = NO_ITEM;
    for (int i = 0; i < 15 && n < N_POCKET; i++) { // not what is wrapped up or belongs to someone
        u16 p = *GAME(const u16 *, 0x02097F6C, u32, int)(bag, i);
        if (IS_TOOL(p) && !GAME(u32, 0x02097EB0, u32, int)(bag, i))
            pocket_at[n] = i, t->pocket[n++] = p;
    }
    if (!tool_wait) {
        int room = aim >= 0 && item[aim] == NO_ITEM ? aim : -1, home = 4; // the slot kept for what is in the hands; 4 = none
        for (int i = 0; i < 4; i++) {
            if (item[i] == NO_ITEM && room < 0)
                room = i;
            if (item[i] == KEPT)
                home = i;
        }
        bool place = false; // on the page a tool from the pockets can be given a slot
        if (touched == 4 && hand != NO_ITEM && (home < 4 || room >= 0)) // put away what is in the hands
            flick = home < 4 ? home : room, place = true;
        else if (touched >= 0 && touched < 4 && item[touched] == KEPT)
            flick = touched;
        else if (touched >= 0 && touched < 4 && item[touched] == NO_ITEM)
            aim = aim == touched ? -1 : touched; // the next tool goes here
        else if (touched >= 0 && touched < 4) {
            if (to_pocket(bag, item[touched]))
                item[touched] = NO_ITEM;
        } else if (touched >= 8 && touched - 8 < n && room >= 0) {
            u16 p = t->pocket[touched - 8];
            if (GAME(int, 0x02097F30, u32, const u16 *, int, int)(bag, &none, pocket_at[touched - 8], 0) == 1) {
                item[room] = p;
                aim = -1;
            }
        }
        static int again;
        if (flick >= 0 && (doing == SWAPPING || asked_for || tool_free) && again < 20) { // still putting the last one up: right after it
            tool_flick = flick, again++;
            flick = -1;
        } else
            again = 0;
        // Every tool keeps its slot: what was in the hands goes back to its own, or to the pockets if it has none.
        if (flick >= 0 && OUTDOORS && doing != 0x10 && !asked_for && (hand == NO_ITEM || IS_TOOL(hand))) {
            wait_slot = flick, wait_old = hand, wait_to = home;
            wait_want = IS_TOOL(item[flick]) ? item[flick] : NO_ITEM;
            if (wait_want == NO_ITEM && place && home == 4)
                wait_to = flick;
            bool fits = hand == NO_ITEM || wait_to < 4 || wait_want != NO_ITEM || GAME(int, 0x02097EDC, u32)(bag) >= 0 || room >= 0;
            if (wait_want != hand && fits && GAME(int, 0x02094B78, const u16 *)(&wait_want)) {
                tool_wait = 4;
                tool_free = true;
            }
            aim = -1;
        }
    }
    memcpy(t->item, item, 8);
    t->item[4] = hand;
    t->aim = aim;
    t->here = true;
}

// ------------------------------------------------------------- keeping it up to date, a little per picture
static u32 version;        // of `base`
static int stage;          // 0-63 reading the ground, 64 the buildings, 65-256 drawing, 257+ resting
static bool shown, sky, built, on_foot; // on_foot: in the town or a room, not in a menu; there may be someone talking
static int asked = -1; // a place just touched; -2 = none, so the label goes
bool ui_sky(void) { return sky; }
static s32 me_x = -1, me_y;
static bool frame_ok;

bool ui_update(void)
{
    const u8 *io = core_io();
    u32 b = *(const u32 *)(io + 0x1000), player = PLAYER;
    bool walking = player - 0x02000000 < 0x3FFF00 && (b & 7) == 1 && !(io[0x305] >> 7);
    on_foot = walking;
    // The game draws every third refresh and moves everything one step per picture. Menus feel slow that way: every second one there.
    volatile u32 *every = &R32(0x020DC520);
    bool menu = built && !walking && player - 0x02000000 < 0x3FFF00;
    // The waits before them too: from the touch of a button until the menu is there, and from talking to someone until the speech bubble is.
    static int hurry;
    if (pressed >= 0 && pressed != 2)
        hurry = 45;
    else if (hurry)
        hurry--;
    menu |= built && walking && (hurry || (R32(player + 0x7EC) == 0x10 && !(*(const u32 *)io >> 10 & 1)));
    if (*every == (menu ? 3 : 2))
        *every = menu ? 2 : 3;
    if (!walking) {
        built = built && player;
        sky = false;
        tool_touch = tool_flick = -1;
        if (!player && layers_title()) // back at the title without saving: the chest is as it was, like everything else
            core_chest = core_chest_saved, tool_wait = 0;
        return shown = false;
    }
    if (!art_tried)
        art_load();
    if (!art_ok)
        return shown = false;
    u32 mask = core_mask; // the game's functions must not be interrupted: another task could need this stack
    core_mask = 0x80;
    if (stage < 64) {
        for (int i = 0; i < (built ? 1 : 16) && stage < 64; i++)
            look_ground(stage++);
    } else if (stage == 64) {
        look_places();
        for (int i = 0; i < 8; i++) {
            u32 c = R8(TOWN_NAME + i);
            town[i] = c >= 1 && c <= 26 ? 'A' + c - 1 : c >= 27 && c <= 52 ? 'a' + c - 27 : c >= 53 && c <= 62 ? '0' + c - 53 : c ? ' ' : 0;
        }
        bool same = built && !memcmp(ground, ground_shown, sizeof ground) && !memcmp(places, places_shown, sizeof places);
        if (!frame_ok || memcmp(town, town_shown, sizeof town)) {
            memcpy(town_shown, town, sizeof town);
            draw_frame();
            frame_ok = tools_new = true;
            same = false;
        }
        memcpy(ground_shown, ground, sizeof ground);
        memcpy(places_shown, places, sizeof places);
        stage = same || tools ? 257 : 65;
        built |= tools;
    } else if (stage < 65 + SIDE) {
        for (int i = 0; i < 24 && stage < 65 + SIDE; i++)
            draw_ground(stage++ - 65);
        if (stage == 65 + SIDE) {
            draw_places();
            built = true;
            version++;
        }
    } else if (++stage > 257 + 40)
        stage = 0;
    tools_step(player);
    if (tools && built && (tools_new || memcmp(&tools_now, &tools_shown, sizeof tools_now))) {
        tools_shown = tools_now;
        tools_new = false;
        draw_tools();
        version++;
    }
    core_mask = mask;
    if (OUTDOORS) { // inside, the marker stays at the door
        me_x = (s32)R32(player + 0x5C) / 64 * 3 / 128 - 16 * 3;
        me_y = (s32)R32(player + 0x64) / 64 * 3 / 128 - 16 * 3;
    }
    if (built && pressed != pressed_shown) {
        int old = pressed_shown;
        pressed_shown = pressed;
        if (old >= 0)
            draw_button(old);
        if (pressed >= 0)
            draw_button(pressed);
        version++;
    }
    if (label_left && !--label_left)
        asked = -2;
    if (asked != -1 && built) {
        named = asked < 0 ? -1 : asked;
        asked = -1;
        label_left = named < 0 ? 0 : 70; // some three seconds
        version++;
    }
    if (named >= 0 && built)
        draw_label();
    return shown = built;
}

bool ui_hold(void) // on a DS the town moves from the lower screen to the upper one here, behind a pattern and the sky
{
    static u32 since;
    const u8 *io = core_io();
    u32 a = *(const u32 *)io, player = PLAYER;
    // Window 1, or the pattern's layout with the pattern or the screens still swapped. The layout alone stays on after a menu has closed,
    // and window 0 belongs to doors and speech bubbles: neither may freeze the picture. (Up to build 23 window 0 in that layout did: once
    // a menu had been open, every talk began with two seconds of a still picture.)
    bool slide = player - 0x02000000 < 0x3FFF00 && built && (a >> 14 & 1 || ((a & 7) == 1 && (a & 0x800 || io[0x305] >> 7)));
    // Inside a house the layout stays mode 0 and the room itself moves away, by the game's camera. The screens are swapped then, and the menu's
    // screen has its window on or its picture not there yet; at the end the pattern comes, before window 1 does.
    static bool was;
    if (!slide && player - 0x02000000 < 0x3FFF00 && built && (a & 15) == 8) {
        u32 b = *(const u32 *)(io + 0x1000);
        slide = io[0x305] >> 7 ? b >> 13 & 1 || !(b >> 11 & 1) : was && (a >> 10 & 1) && !(a >> 13 & 1);
    }
    was = slide;
    if (!slide)
        since = 0;
    return slide && since++ < 40; // two seconds at most
}

static void copy(u32 *out, const u32 *xs, const u32 *ys, int x0, int y0, int x1, int y1)
{
    x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0, x1 = x1 > UI_W ? UI_W : x1, y1 = y1 > UI_H ? UI_H : y1;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
            out[xs[x] + ys[y]] = base[y][x];
}
void ui_paint(u32 *out, const u32 *xs, const u32 *ys)
{
    static u32 done, beat;
    static int px, py;
    if (done != version)
        copy(out, xs, ys, 0, 0, UI_W, UI_H);
    else
        copy(out, xs, ys, px, py, px + 16, py + 16);
    done = version;
    for (int y = 0; named >= 0 && y < LABEL_H; y++)
        for (int x = 0; x < label_w; x++)
            out[xs[label_x + x] + ys[label_y + y]] = label[y * label_w + x];
    if (me_x < 0 || tools)
        return;
    int hop = beat++ / 8 & 1; // the marker bobs, its foot on the player's spot
    px = MAP_X + me_x - 8;
    py = MAP_Y + me_y - 14 - hop;
    static u32 me[256];
    static bool ready;
    if (!ready) {
        for (int j = 0; j < 256; j++)
            art[j] = icon_pixel(10, j & 15, j >> 4);
        soften(16);
        memcpy(me, soft, sizeof me);
        ready = true;
    }
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            u32 c = me[y * 16 + x], k = c & 255;
            if (k && px + x >= 0 && py + y >= 0 && px + x < UI_W && py + y < UI_H) {
                u32 *o = &out[xs[px + x] + ys[py + y]];
                *o = blend(*o, c, k + (k >> 7));
            }
        }
}

// Things flying over the town: the game shows them only on the sky screen, but keeps where they are west to east. They
// all cross at its north edge, and a slingshot reaches them from the northern row only, so their shadow falls there.
#ifdef GX_LOG
volatile u32 bench_spawn; // the bench asks for one: its type, bit 31 = above the player
#endif
void sky_shadows(void) // on the game's thread, before each shadow the game draws
{
    static u32 last;
    if (last == gx_count || !*(const u32 *)0x021BFAC4)
        return;
    last = gx_count;
#ifdef GX_LOG
    if (bench_spawn) {
        u8 *o = ((u8 *(*)(u32, u32, u32, u32, u32))0x020BC755)(0x021F14E0, bench_spawn & 15, 60, 0, 0);
        if (o && bench_spawn >> 31)
            *(s32 *)(o + 0x28) = *(const s32 *)(PLAYER + 0x5C) - 0x3000;
        bench_spawn = 0;
    }
#endif
    for (const u8 *o = (const u8 *)0x021F14E0; o < (const u8 *)0x021F3010; o += 0x74) {
        const u32 *w = (const u32 *)o;
        if (w[0] < 5 || w[0] > 7 || w[1] != 2 || w[24]) // a present, a flying saucer or the pelican; flying, not hit
            continue;
        s32 place[3] = {w[10], 0x200, 0x29000}, far = *(const s32 *)0x021C30A4 - place[2]; // from the camera's target
        // The game lets shadows fade out completely 5.5 squares to the north. This one has to be seen from further away.
        volatile u8 *dark = (volatile u8 *)0x020E2DE8;
        u8 was = *dark;
        if (far > 0xB000)
            *dark = 255; // it divides by 32 here
        else if (far <= 0)
            *dark = 31;
        else
            *dark = (31 - 16 * far / 0xB000) * 0xB000 / (0xB000 - far * 31 / 32);
        u32 mark = gx_mark();
        ((void (*)(const s32 *))0x020AC22D)(place); // a square strip, meant for the foot of a wall
        gx_round(mark, w[0] == 5 ? 1 : 1.6f);
        *dark = was;
    }
}

enum { BTN_B = 1 << 1, BTN_R = 1 << 8, BTN_L = 1 << 9, BTN_X = 1 << 10, BTN_Y = 1 << 11 };
u32 ui_touch(u32 touch, u32 *buttons) // once per frame
{
    static u32 held, keep, key;
    static bool mine;
    bool down = touch >> 31;
    int x = (touch & 255) * 5 / 4, y = (touch >> 8 & 255) * 5 / 4;
    if (down && !held && shown) {
        mine = true;
        if (tools && x < MAP_X + SIDE) {
            for (int i = 0; i < 5; i++)
                if ((u32)(x - MAP_X - slot_at[i][0]) < SLOT && (u32)(y - MAP_Y - slot_at[i][1]) < SLOT)
                    tool_touch = i;
            for (int i = 0; i < N_POCKET; i++)
                if ((u32)(x - pocket_x(i) + 2) < 38 && (u32)(y - pocket_y(i) + 1) < 27)
                    tool_touch = 8 + i;
        } else if (x >= MAP_X && x < MAP_X + SIDE && y >= MAP_Y && y < MAP_Y + SIDE) {
            int best = 15 * 15;
            asked = -2;
            for (int i = 0; i < 17; i++) {
                int dx = MAP_X + places_shown[i].x * 3 / 2 - x, dy = MAP_Y + places_shown[i].y * 3 / 2 - y;
                if (places_shown[i].icon != 255 && dx * dx + dy * dy < best) {
                    best = dx * dx + dy * dy;
                    asked = i;
                }
            }
        } else
            for (int i = 0; i < N_BUTTONS; i++)
                if (x >= BX && x < BX + BW && y >= BY(i) - 2 && y < BY(i) + BH + 3) {
                    static const u16 keys[N_BUTTONS] = {1 << 11, 1 << 10, 0, 1 << 3};
                    pressed = i;
                    key = keys[i];
                    keep = 8; // the game looks only every few frames
                    sky = false;
                    if (i == TOOLS) { // again: back to the map
                        tools = !tools;
                        tools_new = tools;
                        asked = -2;
                        if (!tools)
                            stage = 65;
                    }
                }
    }
    held = down;
    // The +Control Pad (right, left, up, down) does not walk: up looks at the sky, and again or down looks back. In menus and for
    // choosing an answer it is the game's as ever.
    static u32 pad_was;
    u32 pad = *buttons >> 16 & 15, hit = pad & ~pad_was;
    pad_was = pad;
    // On foot: B runs, Y picks up, X opens the Items. The game does the first two both with B, but runs with L as well, and that picks nothing
    // up. Elsewhere B is the game's (back), X closes the Items and Y is the map, which was on X. A button keeps its meaning until it is let go:
    // whoever runs into a talk or a menu must not have pressed "back" there.
    static u32 was, b_is, y_is;
    u32 now = *buttons & (BTN_B | BTN_X | BTN_Y), fresh = now & ~was;
    was = now;
    bool talk = *(const u32 *)core_io() >> 10 & 1 || (PLAYER - 0x02000000 < 0x3FFF00 && R32(PLAYER + 0x7EC) == 0x10);
    if (fresh & BTN_B)
        b_is = on_foot && !talk ? BTN_L : BTN_B;
    if (fresh & BTN_Y)
        y_is = on_foot ? BTN_B : BTN_X;
    *buttons = (*buttons & ~(BTN_B | BTN_X | BTN_Y)) | (now & BTN_Y ? y_is : 0) | (now & BTN_X ? BTN_Y : 0);
    // In a room the game's X is the camera, and nobody runs there: L and R do that.
    static u32 side_was, side_is;
    u32 side = *buttons & (BTN_L | BTN_R);
    if (side & ~side_was)
        side_is = on_foot && !OUTDOORS; // also while `talk`: the camera counts as that, and the same button ends it
    side_was = side;
    if (side && side_is)
        *buttons = (*buttons & ~side) | BTN_X;
    *buttons |= now & BTN_B ? b_is : 0;
    static u32 stick_was;
    u32 stick = *buttons >> 12 & 15, push = stick & ~stick_was; // the C-stick: left, right, up, down
    stick_was = stick;
    *buttons &= 0xFFF;
    if (!shown || talk)
        *buttons |= pad << 4;
    else if (hit & 12)
        sky = hit & 4 && !sky;
    if (push && shown && !(stick & (stick - 1))) // one way only
        tool_flick = push & 4 ? 0 : push & 2 ? 1 : push & 8 ? 2 : 3;
    if (keep)
        *buttons |= key, keep--;
    else if (!down)
        pressed = -1;
    if ((tool_wait || tool_free) && shown) // a swap takes under a second; no saving, talking or menus in the middle of it
        *buttons &= 0xF0;
    if (!down && mine) {
        mine = false;
        return 0;
    }
    return mine || shown ? 0 : touch;
}
