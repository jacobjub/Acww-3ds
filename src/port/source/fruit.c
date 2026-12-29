// Fruit in stacks, which the game does not have: 2-9 of a kind as items of their own, in unused places of its item tables
// (1536 places, 1390 used). Merged by dropping one on another, like bags of bells; sold, dropped, kept and saved like any item.
// Dropped on the player one is eaten. With R held one is put in an empty place and the rest goes back.
#include <string.h>
#include "core.h"

#define R8(a) (*(volatile u8 *)(a))
#define R16(a) (*(volatile u16 *)(a))
#define R32(a) (*(volatile u32 *)(a))
#define FIRST 0x1570
#define KINDS 6
#define LAST  (FIRST + KINDS * 8 - 1)
#define ICONS 336            // the game's own end at 334
#define G(ret, at, ...) ((ret (*)(__VA_ARGS__))((at) | 1))
static const u16 single[KINDS] = {0x1518, 0x1519, 0x151A, 0x151B, 0x151C, 0x1548};
static const char *const many[KINDS] = {"apples", "oranges", "pears", "peaches", "cherries", "coconuts"};

static int kind_of(u16 it, int *n) // -1 = no fruit
{
    if (it >= FIRST && it <= LAST) {
        *n = (it - FIRST) % 8 + 2;
        return (it - FIRST) / 8;
    }
    *n = 1;
    for (int k = 0; k < KINDS; k++)
        if (single[k] == it)
            return k;
    return -1;
}
static u16 fruit(int kind, int n) { return n < 1 ? NO_ITEM : n == 1 ? single[kind] : FIRST + kind * 8 + n - 2; }
static bool is_stack(u16 it) { return it >= FIRST && it <= LAST; }

// ------------------------------------------------------------- the tables, in our copy of the ROM
static u32 get32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32)p[3] << 24; }
static void put32(u8 *p, u32 v) { p[0] = v, p[1] = v >> 8, p[2] = v >> 16, p[3] = v >> 24; }
static void number(u8 *tile4[4], int n, int light, int dark) // bottom right in a 16x16 picture
{
    static const u16 digit[8] = {0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF}; // 2-9, 3x5, first row on top
    for (int y = 9; y < 16; y++)
        for (int x = 11; x < 16; x++) {
            bool on = x > 11 && x < 15 && y > 9 && y < 15 && digit[n - 2] >> (14 - (y - 10) * 3 - (x - 12)) & 1;
            u8 *p = tile4[(y >> 3) * 2 + (x >> 3)] + (y & 7) * 4 + (x & 7) / 2;
            int c = on ? light : dark, s = (x & 1) * 4;
            *p = (*p & ~(15 << s)) | c << s;
        }
}
bool fruit_tables(void)
{
    u8 *rom = (u8 *)core_rom, *always = rom + 0xD8039C, *names = rom + 0xD84B9C;
    const u32 fnt = get32(rom + 0x40), fnt_n = get32(rom + 0x44), fat = get32(rom + 0x48), fat_n = get32(rom + 0x4C), room = 0x1F99000;
    if (fnt == room) // done already
        return true;
    if (memcmp(names + 0x518 * 20 + 2, "apple", 6) || memcmp(names + 0x548 * 20 + 2, "coconut", 8) || get32(names + 0x570 * 20) ||
        get32(rom + 0x80) > room || fnt_n > 0x20000 || fat_n > 0x20000)
        return false;
    // The folder menu/icon gets three more files: a new list of names and places, behind the end of the ROM's contents.
    u32 dir = 0;
    const u8 *q = NULL;
    for (const char *path = "menu\0icon\0"; *path; path += strlen(path) + 1) {
        u32 n = strlen(path);
        for (q = rom + fnt + get32(rom + fnt + dir * 8); *q; q += 1 + (*q & 127) + (*q >> 7) * 2)
            if (*q == (128 | n) && !memcmp(q + 1, path, n))
                break;
        if (!*q)
            return false;
        dir = (q[n + 1] | q[n + 2] << 8) & 0xFFF;
    }
    const u8 *list = rom + fnt + get32(rom + fnt + dir * 8);
    u32 id = rom[fnt + dir * 8 + 4] | rom[fnt + dir * 8 + 5] << 8, files = 0, len = 0, icon0 = 0;
    for (; list[len]; len += 1 + list[len], files++) {
        if (list[len] & 128)
            return false;
        if (list[len] == 10 && !memcmp(list + len + 1, "icon00.bch", 10))
            icon0 = id + files;
    }
    if (!icon0)
        return false;
    u8 *f = rom + room, *a = rom + room + 0x20000, *pic = rom + room + 0x40000, *end = f + ((fnt_n + 3) & ~3u);
    memcpy(f, rom + fnt, fnt_n);
    memcpy(a, rom + fat, fat_n);
    put32(f + dir * 8, end - f);
    u32 fresh = fat_n / 8;
    f[dir * 8 + 4] = fresh, f[dir * 8 + 5] = fresh >> 8;
    memcpy(a + fat_n, rom + fat + id * 8, files * 8);
    memcpy(end, list, len);
    end += len;
    for (int i = 0; i < 3; i++) {
        memcpy(end, "\x0Aicon21.bch", 11);
        end[6] = '1' + i;
        end += 11;
        put32(a + fat_n + (files + i) * 8, room + 0x40000 + i * 2048);
        put32(a + fat_n + (files + i) * 8 + 4, room + 0x40000 + (i + 1) * 2048);
    }
    *end++ = 0;
    memset(pic, 0, 3 * 2048);
    const u8 *colours = NULL;
    for (u32 l = 0, i = 0; list[l]; l += 1 + list[l], i++)
        if (list[l] == 13 && !memcmp(list + l + 1, "b_obj_itm.bpl", 13))
            colours = rom + get32(rom + fat + (id + i) * 8) + 32; // its second palette
    int light = 1, dark = 1, most = -1, least = 999;
    for (int c = 1; colours && c < 16; c++) {
        int v = colours[c * 2] | colours[c * 2 + 1] << 8, sum = (v & 31) + (v >> 5 & 31) + (v >> 10 & 31);
        if (sum > most)
            most = sum, light = c;
        if (sum < least)
            least = sum, dark = c;
    }
    for (int k = 0; k < KINDS; k++) {
        const u8 *rec = always + (single[k] & 0xFFF) * 12;
        u32 icon = rec[2] | rec[3] << 8, price = rec[0] | rec[1] << 8;
        const u8 *from = rom + get32(rom + fat + (icon0 + icon / 16) * 8) + icon % 16 * 64;
        for (int n = 2; n < 10; n++) {
            u32 at = fruit(k, n) & 0xFFF, new = (at - (FIRST & 0xFFF));
            u8 *r = always + at * 12, *s = names + at * 20, *to = pic + new / 16 * 2048 + new % 16 * 64;
            memcpy(r, rec, 12);
            r[0] = price * n, r[1] = price * n >> 8;
            r[2] = ICONS + new, r[3] = (ICONS + new) >> 8;
            s[0] = s[1] = 0xFF; // no "a" in front, as with bells
            s[2] = '0' + n, s[3] = ' ';
            strcpy((char *)s + 4, many[k]);
            memcpy(to, from, 64);
            memcpy(to + 1024, from + 1024, 64);
            number((u8 *[]){to, to + 32, to + 1024, to + 1056}, n, light, dark);
        }
    }
    put32(rom + 0x40, room), put32(rom + 0x44, end - f);
    put32(rom + 0x48, room + 0x20000), put32(rom + 0x4C, fat_n + (files + 3) * 8);
    return true;
}

// ------------------------------------------------------------- what the game asks. -1 = the game's own way
int fruit_price(const u16 *it) // depends on the town for each fruit, so not from the table
{
    int n, k = kind_of(*it, &n);
    if (k < 0 || n == 1)
        return -1;
    u16 one = single[k];
    return G(int, 0x0204BE70, const u16 *)(&one) * n;
}
int fruit_merge(u32 menu, u16 *held, u32 state, u32 *saved) // one dropped on another
{
    (void)menu;
    u16 *other = (u16 *)saved[3];
    int a, b, k = kind_of(*held, &a);
    if (k < 0 || state || (u8)saved[6] || kind_of(*other, &b) != k)
        return -1;
    if (a == 9 || b == 9)
        return 3; // a full one: change places, as with bells
    *held = fruit(k, a + b > 9 ? 9 : a + b);
    *other = fruit(k, a + b - 9);
    return 0;
}
#define HELD(m)  R16((m) + 0xAC)
#define STATE(m) R8((m) + 0xB0)
#define FROM(m)  R8((m) + 0xB4)
#define HOLDS(m) (R8((m) + 0xB1) == 2 && !STATE(m) && is_stack(HELD(m)))
int fruit_use(u32 menu) { return HOLDS(menu) ? 7 : -1; } // on the player: food
int fruit_do(u32 menu, u32 what, u32 it, u32 *saved)
{
    int n;
    (void)menu;
    if (what == 7 && is_stack(it))
        saved[2] = single[kind_of(it, &n)];
    return -1;
}
int fruit_left(u32 menu, u32 what, u32 it) // what is in the hand then
{
    int n, k = kind_of(it, &n);
    (void)menu;
    return what == 7 && is_stack(it) ? fruit(k, n - 1) : -1;
}
int fruit_put(u32 menu, u32 place)
{
    u32 from = FROM(menu);
    if (!(core_buttons & 0x100) || !HOLDS(menu) || place == from || !G(int, 0x022982F0, u32, u32)(menu, place) ||
        !G(int, 0x022982F0, u32, u32)(menu, from) || G(u16, 0x02297B9C, u32, u32)(menu, place) != NO_ITEM ||
        G(u16, 0x02297B9C, u32, u32)(menu, from) != NO_ITEM)
        return -1;
    int n, k = kind_of(HELD(menu), &n);
    G(void, 0x022980A0, u32, u32, u32, u32)(menu, from, fruit(k, n - 1), 0);
    HELD(menu) = single[k];
    return -1;
}

static u32 fruit_colours(u32 table, u32 icon) // which palette a picture has: those of the stacks as the single one
{
    (void)table;
    if (icon >= ICONS && icon < ICONS + KINDS * 8)
        icon = (icon - ICONS) / 8 == KINDS - 1 ? 0xBC : 0x88 + (icon - ICONS) / 8;
    return R8(0x022946F8 + icon);
}

// ------------------------------------------------------------- putting it in
static void hook(u32 at, u32 w0, u32 w1, void (*to)(void))
{
    if (R32(at) != w0 || R32(at + 4) != w1)
        return;
    R32(at) = 0x47184B00; // ldr r3, [pc]; bx r3
    R32(at + 4) = (u32)to;
}
void price_hook(void), merge_hook(void), use_hook(void), do_hook(void), left_hook(void), put_hook(void);
static bool there;
void fruit_start(void) // the main program is in memory
{
    there = fruit_tables();
    if (!there) {
        plat_log("no room for stacks of fruit", 0, 0);
        return;
    }
    memcpy((void *)0x027FFE40, core_rom + 0x40, 16); // the header the game was given: where the list of files is now
    static const u16 limit[] = {0x1944, 0x1980, 0x1A4C, 0x1B18, 0x1BE4, 0x1CB0, 0x1D78, 0x1DC4, 0x1E00, 0x1EB4, 0x1EF0, 0x1FDC,
                                0x2018, 0x2054, 0x2090, 0x20D4, 0x2188};
    for (u32 i = 0; i < sizeof limit / 2; i++)
        if (R32(0x02060000 + limit[i]) == 0x56E)
            R32(0x02060000 + limit[i]) = (LAST & 0xFFF) + 1;
    hook(0x0204BE70, 0xB084B510, 0xA8001C04, price_hook);
}
void fruit_overlay(void) // the Items menu may just have been loaded
{
    if (!there)
        return;
    if (R32(0x02293AC4) == 0x022946F8) // the part that draws comes by itself
        hook(0x02293ABC, 0x5C404801, 0x46C04770, (void (*)(void))fruit_colours);
    static const u16 was[6] = {0xB5F0, 0xB083, 0x1C0F, 0x1C1D, 0x2A00, 0xD103};
    if (!memcmp((void *)0x022969BC, was, 12)) {
        R32(0x022969BC) = 0x46C04778; // bx pc; nop
        R32(0x022969C0) = 0xE51FF004; // ldr pc, [pc, #-4]
        R32(0x022969C4) = (u32)merge_hook;
        hook(0x02296FB8, 0xB082B510, 0x31B11C01, use_hook);
        hook(0x02296DBC, 0xB081B500, 0x8002A800, do_hook);
        hook(0x02296E70, 0xB083B5F0, 0x1C0D1C07, left_hook);
        hook(0x02297358, 0xB081B530, 0x1C141C05, put_hook);
    }
}
