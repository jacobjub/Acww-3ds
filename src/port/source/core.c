#include "sound.h"
#include "core.h"
#include "gx.h"
#include "ui.h"

#define R16(a) (*(volatile u16 *)(a))
#define R32(a) (*(volatile u32 *)(a))

const u8 *core_rom;
u8 core_save[SAVE_SIZE];
static u8 firmware[0x200]; // last 0x600 bytes matter; see fw_read
static u8 fw_user[0x600];
volatile u32 core_kick;
volatile u32 core_mask = 0x80, core_mode = 0x1F; // stand-ins for the CPSR interrupt bit and mode
struct Stats core_stats;

void irq_stub(void);
void resume_regs(Regs *r) __attribute__((noreturn));
void enter_game(u32 entry, u32 sp) __attribute__((noreturn));

static u8 io[0x2000] __attribute__((aligned(8))); // 0x04000000-0x04001FFF
#define IO16(o) (*(u16 *)(io + (o)))
#define IO32(o) (*(u32 *)(io + (o)))
#define IO64(o) (*(u64 *)(io + (o)))
static u32 irq_flags;
volatile u32 core_step; // how far the handler has got, for the stuck report
u32 core_irq_state(int what) { return what == 0 ? irq_flags : what == 1 ? IO32(0x210) : IO32(0x208); }

enum { IRQ_VBLANK = 1, IRQ_TIMER0 = 1 << 3, IRQ_DMA0 = 1 << 8, IRQ_FIFO = 1 << 18, IRQ_CARD = 1 << 19 };

// ------------------------------------------------------------- timers
static struct { u64 start, fired; } timer[4];

static u32 timer_shift(int n) { static const u8 s[4] = {0, 6, 8, 10}; return s[IO16(0x102 + 4 * n) & 3]; }
static u16 timer_reload[4];

static u32 timer_count(int n)
{
    if (!(IO16(0x102 + 4 * n) & 0x80))
        return timer_reload[n];
    u64 t = (plat_ticks() - timer[n].start) >> timer_shift(n);
    u32 span = 0x10000 - timer_reload[n];
    if (t >> 32)
        return timer_reload[n] + (u32)(t % span);
    return timer_reload[n] + (u32)t % span;
}

static void timer_poll(void)
{
    u64 now = 0;
    for (int n = 0; n < 4; n++) {
        u16 ctl = IO16(0x102 + 4 * n);
        if ((ctl & 0xC0) != 0xC0)
            continue;
        if (!now)
            now = plat_ticks();
        u64 period = (u64)(0x10000 - timer_reload[n]) << timer_shift(n);
        if (now - timer[n].fired >= period) {
            u64 late = (now - timer[n].fired) / period;
            timer[n].fired += late * period;
            irq_flags |= IRQ_TIMER0 << n;
        }
    }
}

// ------------------------------------------------------------- 3D command stream (not drawn yet)
#ifdef GX_LOG // bench only: raw record of the stream and of the VRAM bank settings
u32 gx_log[0x100000][2], gx_log_n, bank_log[0x4000][3], bank_log_n;
#endif
static void gx_send(u32 reg, u32 v)
{
#ifdef GX_LOG
    gx_log[gx_log_n & 0xFFFFF][0] = reg;
    gx_log[gx_log_n++ & 0xFFFFF][1] = v;
#endif
    core_stats.gx_words++;
    gx_word(reg, v);
}
static void gx_send_all(u32 reg, const u32 *p, u32 n)
{
#ifdef GX_LOG
    for (u32 i = 0; i < n; i++) {
        gx_log[gx_log_n & 0xFFFFF][0] = reg;
        gx_log[gx_log_n++ & 0xFFFFF][1] = p[i];
    }
#endif
    core_stats.gx_words += n;
    gx_words(reg, p, n);
}
void plat_scene_done(void) { core_stats.swaps++; }

// ------------------------------------------------------------- video memory banks
// Every bank lives at its fixed 068xxxxx address. While the game has one mapped as background or sprite
// memory its contents are moved to that address, and moved back when the mapping changes. Banks used for
// textures and texture palettes are read from their fixed address by the renderer.
static u32 bank_at[9];
u32 core_tex_version;
const u8 *core_io(void) { return io; }
static u32 bank_home(int n) { static const u32 a[9] = {0, 0x20000, 0x40000, 0x60000, 0x80000, 0x90000, 0x94000, 0x98000, 0xA0000}; return 0x06800000 + a[n]; }
static u32 bank_size(int n) { return n < 4 ? 0x20000 : n == 4 ? 0x10000 : n == 7 ? 0x8000 : 0x4000; }
static u32 bank_target(int n, u32 ctl)
{
    u32 use = ctl & 7, ofs = ctl >> 3 & 3, small = (ofs & 1) * 0x4000 + (ofs >> 1) * 0x10000;
    if (!(ctl & 0x80))
        return 0;
    if (n < 4) {
        if (use == 1) return 0x06000000 + ofs * 0x20000;
        if (use == 2 && n < 2) return 0x06400000 + (ofs & 1) * 0x20000;
        if (use == 4) return n == 2 ? 0x06200000 : n == 3 ? 0x06600000 : 0;
        return 0;
    }
    if (n == 4) return use == 1 ? 0x06000000 : use == 2 ? 0x06400000 : 0;
    if (n < 7) return use == 1 ? 0x06000000 + small : use == 2 ? 0x06400000 + small : 0;
    if (n == 7) return use == 1 ? 0x06200000 : 0;
    return use == 1 ? 0x06208000 : use == 2 ? 0x06600000 : 0;
}
static void bank_set(int n, u32 ctl)
{
    u32 to = bank_target(n, ctl);
    if (to == bank_at[n])
        return;
    if (bank_at[n])
        memcpy((void *)bank_home(n), (void *)bank_at[n], bank_size(n));
    if (to)
        memcpy((void *)to, (void *)bank_home(n), bank_size(n));
    bank_at[n] = to;
}

// ------------------------------------------------------------- DMA
static u32 io_read(u32 a, u32 size);
static void io_write(u32 a, u32 v, u32 size);
static bool is_io(u32 a) { return a >> 24 == 4; }

static void dma_run(int n)
{
    u32 o = 0xB0 + 12 * n, ctl = IO32(o + 8);
    static const s8 dir[4] = {1, -1, 0, 1};
    u32 count = ctl & 0x1FFFFF ? ctl & 0x1FFFFF : 0x200000, w = ctl >> 26 & 1 ? 4 : 2;
    u32 dst = IO32(o + 4) & 0x0FFFFFFF, src = IO32(o) & 0x0FFFFFFF;
    s32 ds = dir[ctl >> 21 & 3] * (s32)w, ss = dir[ctl >> 23 & 3] * (s32)w;
    if (dst >= 0x01000000 && src >= 0x01000000) { // address 0 is the driver's reset transfer
        if (!is_io(dst) && !is_io(src) && ds == (s32)w && ss == (s32)w && !((dst | src) & 3)) {
            memcpy((void *)dst, (void *)src, count * w);
        } else if (dst >= 0x04000400 && dst < 0x04000600 && !is_io(src) && w == 4 && !ds && ss == 4 && !(src & 3)) {
            gx_send_all(dst & 0xFFC, (const u32 *)src, count);
        } else {
            for (; count--; dst += ds, src += ss) {
                u32 v = is_io(src) ? io_read(src, w) : w == 4 ? R32(src) : R16(src);
                if (is_io(dst))
                    io_write(dst, v, w);
                else if (w == 4)
                    R32(dst) = v;
                else
                    R16(dst) = v;
            }
        }
    }
    if (!(ctl >> 25 & 1) || !(ctl >> 27 & 7) || (ctl >> 27 & 7) == 7)
        IO32(o + 8) &= 0x7FFFFFFF;
    if (ctl >> 30 & 1)
        irq_flags |= IRQ_DMA0 << n;
}

static void dma_control(int n)
{
    u32 ctl = IO32(0xB8 + 12 * n), when = ctl >> 27 & 7;
    if (!(ctl >> 31))
        return;
    if (when == 0 || when == 7)
        dma_run(n);
    else if (when != 1 && when != 5)
        plat_log("DMA start mode", when, n);
}

static void dma_vblank(void)
{
    for (int n = 0; n < 4; n++)
        if ((IO32(0xB8 + 12 * n) >> 27 & 0x17) == 0x11)
            dma_run(n);
}

// ------------------------------------------------------------- game card
static struct { const u8 *data; u32 len, pos; u32 id; } card;

static void card_done(void)
{
    if (IO16(0x1A0) & 0x4000)
        irq_flags |= IRQ_CARD;
}

static void card_start(u32 ctl)
{
    static const u8 blank[4] = {0xC2, 0x7F, 0, 0};
    u32 bs = ctl >> 24 & 7, at;
    const u8 *c = io + 0x1A8;
    at = (u32)c[1] << 24 | c[2] << 16 | c[3] << 8 | c[4];
    card.len = bs == 0 ? 0 : bs == 7 ? 4 : 0x100u << bs;
    card.pos = 0;
    card.data = c[0] == 0xB7 ? core_rom + (at & 0x1FFFFFF) : NULL;
    if (c[0] == 0xB8)
        memcpy(&card.id, blank, 4);
    else if (c[0] != 0xB7)
        plat_log("card command", c[0], at);
    core_stats.card_reads++;
    for (int n = 0; n < 4; n++) {
        u32 o = 0xB0 + 12 * n;
        if (IO32(o + 8) >> 31 && (IO32(o + 8) >> 27 & 7) == 5) {
            u32 dst = IO32(o + 4) & 0x0FFFFFFF;
            if (card.data)
                memcpy((void *)dst, card.data, card.len);
            IO32(o + 4) = dst + card.len;
            card.pos = card.len;
            card_done();
        }
    }
}

// Direct copy used in place of the game's word-by-word page read.
void card_page(u32 at, void *dst)
{
    core_stats.card_reads++;
    memcpy(dst, core_rom + (at & 0x1FFFE00), 0x200);
}

static u32 card_word(void)
{
    u32 v = card.id;
    if (card.pos >= card.len)
        return 0xFFFFFFFF;
    if (card.data)
        memcpy(&v, card.data + card.pos, 4);
    card.pos += 4;
    if (card.pos == card.len)
        card_done();
    return v;
}

// ------------------------------------------------------------- the DS's second CPU (ARM7)
static u32 fifo[64], fifo_r, fifo_w, sync_step;
static struct { u16 w[8]; u32 n; } packet[16];
static u32 save_args;
static bool save_wants_args, fw_wel;

static void reply(u32 tag, u32 data, u32 err)
{
    fifo[fifo_w++ & 63] = (data & 0x3FFFFFF) << 6 | err << 5 | tag;
    if (IO16(0x184) & 0x400)
        irq_flags |= IRQ_FIFO;
}

// ------------------------------------------------------------- buttons and touch
volatile u32 core_buttons, core_touch;
static u32 touch_rate; // samples per frame the game asked for; 0 = off
static u32 held_buttons; // the real ones and those pressed on the touch panel
static void input_frame(void)
{
    held_buttons = core_buttons;
    u32 t = ui_touch(core_touch, &held_buttons), down = t >> 31;
    R16(0x027FFFA8) = 0x2C00 & ~(held_buttons & 0xC00); // X and Y; lid open
    // The settings chip says raw touch values are 16 times the pixel.
    u32 s = down ? (t & 255) * 16 | (t >> 8 & 255) * 16 << 12 | 1 << 24 : 0;
    R16(0x027FFFAA) = s;
    R16(0x027FFFAC) = s >> 16;
    for (u32 i = 0; i < touch_rate; i++)
        reply(6, 0x9000 | i, 0);
}

// Save chip answers must not arrive instantly: the game starts a read, then checks at once that it
// is still busy, and starts over if it is not. Held for 1 ms, or until the game has nothing to do.
static struct { bool waiting; u32 data; u64 due; } save_reply;

static void save_reply_poll(bool idle)
{
    if (save_reply.waiting && (idle || plat_ticks() >= save_reply.due)) {
        save_reply.waiting = false;
        reply(11, save_reply.data, 1);
    }
}

static u16 crc16(const u8 *p, u32 n)
{
    u32 c = 0xFFFF;
    while (n--) {
        c ^= *p++;
        for (int i = 0; i < 8; i++)
            c = c >> 1 ^ (c & 1 ? 0xA001 : 0);
    }
    return c;
}

// DS system settings: only the pointer at 0x20 and the last 0x600 bytes hold anything.
#define FW_SIZE 0x40000u
#define FW_TAIL (FW_SIZE - sizeof fw_user)
static void fw_init(void)
{
    memset(firmware, 0xFF, sizeof firmware);
    memset(fw_user, 0xFF, sizeof fw_user);
    firmware[0x20] = 0xC0; // 0x3FE00 / 8
    firmware[0x21] = 0x7F;
    u8 u[0x74] = {5, 0, 3, 6, 15};
    static const char name[] = "Player";
    for (u32 i = 0; i < sizeof name - 1; i++)
        u[6 + 2 * i] = name[i];
    u[0x1A] = sizeof name - 1;
    static const u8 calib[12] = {0x00, 0x02, 0x00, 0x02, 0x20, 0x20, 0x00, 0x0E, 0x00, 0x08, 0xE0, 0x80};
    memcpy(u + 0x58, calib, sizeof calib);
    u[0x64] = 1; // English
    for (u32 i = 0; i < 2; i++) {
        u16 crc = crc16(u, 0x70);
        u[0x70] = i;
        u[0x72] = crc;
        u[0x73] = crc >> 8;
        memcpy(fw_user + 0x3FE00 - FW_TAIL + 0x100 * i, u, sizeof u);
    }
}

static u8 *fw_byte(u32 at)
{
    static u8 none;
    none = 0xFF;
    if (at < sizeof firmware)
        return firmware + at;
    if (at < FW_TAIL || at >= FW_SIZE)
        return &none;
    at -= FW_TAIL;
    __asm__("" : "+r"(at)); // keep the compiler from forming an address outside the program (3dsx cannot hold it)
    return fw_user + at;
}

static bool spi_message(u32 tag, const u16 *w)
{
    u32 cmd = w[0] >> 8;
    if (tag == 8)
        return cmd >= 0x60 && cmd <= 0x73; // power management: nothing to do
    if (tag == 6)
    {
        if (cmd == 1)
            touch_rate = (w[0] & 255) > 4 ? 4 : w[0] & 255;
        else if (cmd == 2)
            touch_rate = 0;
        return cmd <= 3;
    }
    if (tag != 4)
        return false;
    u32 at = (w[0] & 0xFFu) << 16 | w[1];
    if (cmd == 0x23) {
        u32 n = (u32)w[2] << 16 | w[3];
        for (u8 *d = (u8 *)((u32)w[4] << 16 | w[5]); n--;)
            *d++ = *fw_byte(at++);
    } else if (cmd == 0x22) {
        *(u8 *)((w[0] & 0xFFu) << 24 | (u32)w[1] << 8 | w[2] >> 8) = fw_wel ? 2 : 0;
    } else if (cmd == 0x20 || cmd == 0x21) {
        fw_wel = cmd == 0x20;
    } else if (cmd == 0x25 || cmd == 0x26) {
        u32 n = w[2];
        for (const u8 *s = (const u8 *)((u32)w[3] << 16 | w[4]); n--;)
            *fw_byte(at++) = *s++;
        fw_wel = false;
    } else {
        return cmd == 0x2D;
    }
    return true;
}

bool core_save_dirty;
struct Chest core_chest, core_chest_saved;
static u32 chest_sum(const struct Chest *c)
{
    u32 h = 2166136261u;
    for (const u8 *p = (const u8 *)c->of; p < (const u8 *)&c->sum; p++)
        h = (h ^ *p) * 16777619u;
    return h;
}
void core_chest_load(bool found)
{
    struct Chest *c = &core_chest_saved;
    if (!found || c->magic != CHEST_MAGIC || c->sum != chest_sum(c)) {
        memset(c, 0, sizeof *c);
        for (int i = 0; i < 16; i++)
            c->of[i / 4].item[i % 4] = NO_ITEM;
    }
    core_chest = *c;
}
static u32 save_frame; // when the game last wrote to the save chip
static void save_command(u32 cmd)
{
    u32 src = R32(save_args + 0xC), dst = R32(save_args + 0x10), n = R32(save_args + 0x14);
    if (cmd == 6 && src + n <= SAVE_SIZE)
        memcpy((void *)dst, core_save + src, n);
    else if ((cmd == 7 || cmd == 8) && dst + n <= SAVE_SIZE) {
        memcpy(core_save + dst, (void *)src, n);
        core_chest.magic = CHEST_MAGIC;
        core_chest.sum = chest_sum(&core_chest);
        core_chest_saved = core_chest;
        core_save_dirty = true;
        save_frame = plat_frames();
    }
    else if (cmd < 2 || cmd > 15 || (cmd >= 6 && cmd <= 8) || (cmd >= 10 && cmd <= 12))
        plat_log("save command", cmd, src);
    R32(save_args) = 0;
}

static void arm7_message(u32 word)
{
    u32 tag = word & 31, data = word >> 6;
    bool known = true;
    if (tag == 15) {
        reply(15, data, 0);
    } else if (tag == 4 || tag == 6 || tag == 8) {
        if (data >> 25 & 1)
            packet[tag].n = 0;
        if (packet[tag].n < 8)
            packet[tag].w[packet[tag].n++] = data;
        if (data >> 24 & 1) {
            known = spi_message(tag, packet[tag].w);
            u32 cmd = packet[tag].w[0] >> 8;
            u32 answer = (tag == 8 ? cmd : cmd | 0x80) << 8;
            if (tag == 8 && cmd == 0x65) { // read a power register: 0 = switches (sound and lights on), 1 = bit 0: battery low
                u32 r = packet[tag].w[0] & 3;
                answer = (0x70 | r) << 8 | (r ? 0 : 0x0D);
            }
            reply(tag, 0x03000000 | answer, 0);
        }
    } else if (tag == 5) {
        u32 cmd = data >> 8 & 0x7F;
        if (cmd >= 0x10 && cmd <= 0x12)
            plat_clock((u8 *)0x027FFDE8);
        else
            known = cmd > 0x12 && cmd < 0x30;
        reply(5, (cmd | 0x80) << 8, 0);
    } else if (tag == 7) {
        if (data >= 0x02000000 && !snd_message(data))
            plat_log("sound queue full", data, 0);
    } else if (tag == 11) {
        if (save_wants_args) {
            save_args = data < 0x02000000 ? data | 0x02000000 : data;
            save_wants_args = false;
            reply(11, 0, 1);
        } else if (data == 0) {
            save_wants_args = true;
        } else {
            save_command(data);
            save_reply.waiting = true;
            save_reply.data = data;
            save_reply.due = plat_ticks() + 33514;
        }
    } else {
        known = false;
    }
    if (!known)
        plat_log("message to second CPU", tag, data);
}

// ------------------------------------------------------------- maths unit
static void divide(void)
{
    u32 mode = IO16(0x280) & 3;
    s64 num = mode ? (s64)IO64(0x290) : (s32)IO32(0x290), den = mode == 2 ? (s64)IO64(0x298) : (s32)IO32(0x298);
    s64 q, r;
    if (!den) {
        q = num < 0 ? 1 : -1;
        r = num;
        if (!mode)
            q ^= 0xFFFFFFFF00000000ll; // 32-bit quirk of the real unit
    } else if (den == -1) {
        q = (s64)(0 - (u64)num);
        r = 0;
    } else if (!mode) {
        q = (s32)num / (s32)den;
        r = (s32)num % (s32)den;
    } else {
        q = num / den;
        r = num % den;
    }
    IO64(0x2A0) = q;
    IO64(0x2A8) = r;
}

static void square_root(void)
{
    u64 v = IO16(0x2B0) & 1 ? IO64(0x2B8) : IO32(0x2B8), root = 0;
    for (u64 bit = 1ull << 62; bit; bit >>= 2) {
        if (v >= root + bit) {
            v -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
    }
    IO32(0x2B4) = (u32)root;
}

void math_save(u32 *ctx)
{
    memcpy(ctx + 0x48 / 4, io + 0x290, 16);
    memcpy(ctx + 0x58 / 4, io + 0x2B8, 8);
    ctx[0x60 / 4] = (IO16(0x280) & 3) | (IO16(0x2B0) & 1) << 16;
}

static void math_load(const u32 *ctx)
{
    memcpy(io + 0x290, ctx + 0x48 / 4, 16);
    memcpy(io + 0x2B8, ctx + 0x58 / 4, 8);
    IO16(0x280) = ctx[0x60 / 4];
    IO16(0x2B0) = ctx[0x60 / 4] >> 16;
}

// ------------------------------------------------------------- register reads and writes
static u32 frame_seen;
static u64 frame_start;

static u32 io_read(u32 a, u32 size)
{
    u32 o = a & 0xFFFFFF;
    if (o == 0x100010)
        return card_word();
    if (o == 0x100000)
        return fifo_r != fifo_w ? fifo[fifo_r++ & 63] : 0;
    if (o >= sizeof io) {
        if (a == 0x04FFFFF0)
            core_stats.waits++;
        return 0;
    }
    if (o >= 0x640 && o < 0x6A4)
        IO32(o & ~3u) = gx_matrix(o & ~3u);
    switch (o & ~3u) {
    case 0x004: { // the DS draws 263 lines of 2130 bus cycles per frame
        u32 line = (u32)((plat_ticks() - frame_start) / 2130) + 192;
        line = line >= 263 ? line - 263 : line;
        line = line >= 192 && frame_seen != plat_frames() ? 191 : line >= 263 ? 191 : line;
        IO16(4) = (IO16(4) & ~7) | (line >= 192 && line < 262);
        IO16(6) = line;
        break;
    }
    case 0x100: case 0x104: case 0x108: case 0x10C:
        IO16(o & ~3u) = timer_count((o >> 2) & 3);
        break;
    case 0x130:
        IO16(0x130) = ~held_buttons & 0x3FF;
        break;
    case 0x180: // start-up handshake: the ARM7 counts 15..0
        sync_step++;
        IO16(0x180) = (IO16(0x180) & 0xFFF0) | (sync_step / 4 < 15 ? 15 - sync_step / 4 : 0);
        R32(0x027FFF8C) = 0xFFFFFFFF; // every message channel is ready on the ARM7 side
        break;
    case 0x184:
        IO16(0x184) = (IO16(0x184) & ~0x4303) | 1 | (fifo_r == fifo_w ? 0x100 : 0);
        break;
    case 0x1A4:
        IO32(0x1A4) = (IO32(0x1A4) & 0x7F7FFFFF) | (card.pos < card.len ? 0x80800000 : 0);
        break;
    case 0x214:
        IO32(0x214) = irq_flags;
        break;
    case 0x280: IO16(0x280) &= 3; break;
    case 0x2B0: IO16(0x2B0) &= 1; break;
    case 0x2A0: case 0x2A4: case 0x2A8: case 0x2AC: divide(); break;
    case 0x2B4: square_root(); break;
    case 0x600: IO32(0x600) = (IO32(0x600) & 0xC0000000) | 0x06000002; break;
    }
    return size == 4 ? IO32(o & ~3u) : size == 2 ? IO16(o & ~1u) : io[o];
}

static void io_write(u32 a, u32 v, u32 size)
{
    u32 o = a & 0xFFFFFF, reg = o & ~3u;
    if (o >= sizeof io)
        return;
    if (reg == 0x214) { // acknowledge interrupts
        irq_flags &= ~(v << 8 * (o & 3));
        return;
    }
    if (o >= 0x400 && o < 0x600) {
        gx_send(reg, v);
        return;
    }
    if (reg >= 0x100 && reg < 0x110) {
        int n = reg >> 2 & 3;
        if (size == 4 || !(o & 2))
            timer_reload[n] = v;
        if (size == 4 || o & 2) {
            u16 ctl = size == 4 ? v >> 16 : v, old = IO16(reg + 2);
            IO16(reg + 2) = ctl;
            if (ctl & 0x80 && !(old & 0x80))
                timer[n].start = timer[n].fired = plat_ticks();
            if (ctl & 0x84 && (ctl & 0x84) == 0x84 && n)
                plat_log("cascaded timer", n, ctl);
        }
        return;
    }
    if (size == 4)
        IO32(reg) = v;
    else if (size == 2)
        IO16(o & ~1u) = v;
    else
        io[o] = v;
    switch (reg) {
    case 0x188: arm7_message(v); break;
    case 0x1A4:
        if (IO32(0x1A4) >> 31)
            card_start(IO32(0x1A4));
        break;
    case 0xB8: case 0xC4: case 0xD0: case 0xDC:
        if (size == 4 || o & 2)
            dma_control((reg - 0xB8) / 12);
        break;
    case 0x240: case 0x244: case 0x248:
        for (u32 k = o; k < o + size; k++)
            if (k != 0x247 && k < 0x24A)
                core_tex_version++, bank_set(k < 0x247 ? k - 0x240 : k - 0x241, io[k]);
        core_stats.bank_writes++;
#ifdef GX_LOG
        bank_log[bank_log_n & 0x3FFF][0] = plat_frames();
        bank_log[bank_log_n & 0x3FFF][1] = a << 4 | size;
        bank_log[bank_log_n++ & 0x3FFF][2] = v;
#endif
        break;
    }
}

// ------------------------------------------------------------- interrupts and task switching
static Regs irq_frame, load_frame;
#define IRQ_STACK 0x027E3F7Cu
#define SCHED     0x021FCC2Cu // u16 reschedule wanted; +4 current; +8 list; +C switch callback
#define IRQ_QUEUE 0x027E0450u

static void poll(bool idle)
{
    core_step = 10;
    save_reply_poll(idle);
    core_step = 11;
    core_kick = 0; // before looking at the frame count, or a frame starting in between is missed
    u32 f = plat_frames();
    if (f != frame_seen) {
        frame_seen = f;
        frame_start = plat_ticks();
        core_stats.frames_seen++;
        core_step = 12;
        dma_vblank();
        input_frame();
        if (core_save_dirty && f - save_frame > 30) { // a save is many small writes: store it when they stop
            core_save_dirty = false;
            plat_save();
        }
        if (IO16(4) & 8)
            irq_flags |= IRQ_VBLANK;
    }
#ifdef GX_LOG // the bench has no audio thread
    extern void bench_audio(void);
    bench_audio();
#endif
    core_step = 13;
    timer_poll();
    for (u32 m; snd_alarm(&m);)
        reply(7, m, 0);
    core_step = 14;
    if (IO32(0x600) >> 30) // the 3D chip's queue is always empty, so its interrupt is always due
        irq_flags |= 1u << 21;
    if (irq_flags & IO32(0x210) && IO32(0x208) & 1)
        core_kick = 1;
}

// If an interrupt is due, save r and point it at the interrupt entry instead.
static void maybe_irq(Regs *r)
{
    poll(false);
    if (!core_kick || core_mask)
        return;
    irq_frame = *r;
    core_mask = 0x80;
    core_mode = 0x12;
    r->sp = IRQ_STACK;
    r->pc = (u32)irq_stub;
    r->cpsr &= ~0x20u;
}

static void frame_from_ctx(Regs *f, const u32 *ctx)
{
    memcpy(f->r, ctx + 1, 13 * 4);
    f->sp = ctx[0x38 / 4];
    f->lr = ctx[0x3C / 4];
    f->cpsr = ctx[0];
    f->pc = (ctx[0x40 / 4] - 4) | (ctx[0] >> 5 & 1);
    core_mask = ctx[0] & 0x80;
    core_mode = 0x1F;
    math_load(ctx);
}

Regs *load_context(const u32 *ctx)
{
    core_stats.switches++;
    frame_from_ctx(&load_frame, ctx);
    return &load_frame;
}

Regs *irq_main(void)
{
    u32 due;
    while ((due = irq_flags & IO32(0x210)) && IO32(0x208) & 1) {
        u32 n = __builtin_ctz(due);
        irq_flags &= ~(1u << n);
        core_stats.irqs++;
        ((void (*)(void))R32(DTCM_AT + 4 * n))();
        // Wake tasks waiting for any interrupt (as the original dispatcher does).
        u32 t = R32(IRQ_QUEUE);
        if (t) {
            while (t) {
                u32 next = R32(t + 0x80);
                R32(t + 0x64) = 1;
                R32(t + 0x78) = R32(t + 0x7C) = R32(t + 0x80) = 0;
                t = next;
            }
            R32(IRQ_QUEUE) = R32(IRQ_QUEUE + 4) = 0;
            R16(SCHED) = 1;
        }
        poll(false); // the handler may have fed the 3D chip, which then wants more straight away
    }
    Regs *f = &irq_frame;
    core_mask = 0;
    core_mode = 0x1F;
    if (R16(SCHED)) {
        R16(SCHED) = 0;
        u32 t = R32(SCHED + 8), cur = R32(SCHED + 4);
        while (t && R16(t + 0x64) != 1)
            t = R32(t + 0x68);
        if (t && t != cur) {
            u32 cb = R32(SCHED + 0xC);
            if (cb)
                ((void (*)(u32, u32))cb)(cur, t);
            R32(SCHED + 4) = t;
            u32 *c = (u32 *)cur;
            c[0] = (f->cpsr & 0xF8000000) | (f->cpsr & 0x20) | (f->pc & 1) << 5 | 0x1F;
            memcpy(c + 1, f->r, 13 * 4);
            c[0x38 / 4] = f->sp;
            c[0x3C / 4] = f->lr;
            c[0x40 / 4] = (f->pc & ~1u) + 4;
            math_save(c);
            core_stats.switches++;
            frame_from_ctx(f, (u32 *)t);
        }
    }
    return f;
}

void wait_irq(void)
{
    for (poll(true); !core_kick; poll(true))
        plat_wait();
}

// ------------------------------------------------------------- catching hardware accesses
static u32 any_read(u32 a, u32 size)
{
    if (is_io(a))
        return io_read(a, size);
    return size == 4 ? R32(a) : size == 2 ? R16(a) : *(volatile u8 *)a;
}
static void any_write(u32 a, u32 v, u32 size)
{
    if (is_io(a))
        io_write(a, v, size);
    else if (size == 4)
        R32(a) = v;
    else if (size == 2)
        R16(a) = v;
    else
        *(volatile u8 *)a = v;
}

static void block(Regs *r, u32 list, u32 a, bool load, u32 *back, u32 back_value)
{
    // Write-back goes first so that a loaded base register wins.
    if (back)
        *back = back_value;
    for (u32 i = 0; i < 16; i++) {
        if (!(list >> i & 1))
            continue;
        u32 *reg = &(&r->r[0])[i];
        if (load)
            *reg = any_read(a, 4);
        else
            any_write(a, *reg, 4);
        a += 4;
    }
}

static bool emulate_thumb(Regs *r, u32 op)
{
    u32 *g = r->r, rd = op & 7, rn = op >> 3 & 7, a, size;
    bool load, sign = false;
    if (op >> 12 == 5) {
        static const struct { u8 size, load, sign; } k[8] = {
            {4, 0, 0}, {2, 0, 0}, {1, 0, 0}, {1, 1, 1}, {4, 1, 0}, {2, 1, 0}, {1, 1, 0}, {2, 1, 1}};
        u32 i = op >> 9 & 7;
        a = g[rn] + g[op >> 6 & 7];
        size = k[i].size, load = k[i].load, sign = k[i].sign;
    } else if (op >> 13 == 3) {
        load = op >> 11 & 1;
        size = op >> 12 & 1 ? 1 : 4;
        a = g[rn] + (op >> 6 & 31) * size;
    } else if (op >> 12 == 8) {
        load = op >> 11 & 1;
        size = 2;
        a = g[rn] + (op >> 6 & 31) * 2;
    } else if (op >> 12 == 0xC) {
        u32 b = op >> 8 & 7, list = op & 0xFF, base = g[b], n = __builtin_popcount(list);
        load = op >> 11 & 1;
        u32 keep = g[b];
        for (u32 i = 0, at = base; i < 8; i++)
            if (list >> i & 1) {
                if (load)
                    g[i] = any_read(at, 4);
                else
                    any_write(at, i == b ? keep : g[i], 4);
                at += 4;
            }
        if (!load || !(list >> b & 1))
            g[b] = base + 4 * n;
        r->pc += 2;
        return true;
    } else {
        return false;
    }
    if (load) {
        u32 v = any_read(a, size);
        g[rd] = sign ? (size == 1 ? (u32)(s8)v : (u32)(s16)v) : v;
    } else {
        any_write(a, size == 4 ? g[rd] : size == 2 ? g[rd] & 0xFFFF : g[rd] & 0xFF, size);
    }
    r->pc += 2;
    return true;
}

static bool emulate_arm(Regs *r, u32 op)
{
    u32 *g = r->r, n = op >> 16 & 15, d = op >> 12 & 15;
    bool pre = op >> 24 & 1, up = op >> 23 & 1, wb = op >> 21 & 1, load = op >> 20 & 1;
    u32 base = n == 15 ? r->pc + 8 : g[n], off, a;
    if (d == 15 && (op >> 25 & 7) != 4)
        return false;
    if ((op >> 26 & 3) == 1) { // word or byte
        off = op & 0xFFF;
        if (op >> 25 & 1) {
            u32 m = g[op & 15], s = op >> 7 & 31;
            switch (op >> 5 & 3) {
            case 0: off = m << s; break;
            case 1: off = s ? m >> s : 0; break;
            case 2: off = (u32)((s32)m >> (s ? s : 31)); break;
            default: return false;
            }
        }
        u32 size = op >> 22 & 1 ? 1 : 4, moved = up ? base + off : base - off;
        a = pre ? moved : base;
        u32 v = g[d];
        if (!load)
            any_write(a, size == 1 ? v & 0xFF : v, size);
        if (!pre || wb)
            g[n] = moved;
        if (load)
            g[d] = any_read(a, size);
    } else if ((op >> 25 & 7) == 0 && (op & 0x90) == 0x90) { // halfword, signed, double, swap
        u32 sh = op >> 5 & 3;
        if (!sh) {
            if ((op & 0x0FB00FF0) != 0x01000090)
                return false;
            u32 size = op >> 22 & 1 ? 1 : 4, v = any_read(base, size);
            any_write(base, g[op & 15], size);
            g[d] = v;
        } else {
            off = op >> 22 & 1 ? (op >> 4 & 0xF0) | (op & 15) : g[op & 15];
            u32 moved = up ? base + off : base - off;
            a = pre ? moved : base;
            u32 v = 0;
            if (load)
                v = sh == 1 ? any_read(a, 2) : sh == 2 ? (u32)(s8)any_read(a, 1) : (u32)(s16)any_read(a, 2);
            else if (sh == 1)
                any_write(a, g[d] & 0xFFFF, 2);
            else if (sh == 3) {
                any_write(a, g[d], 4);
                any_write(a + 4, g[d + 1], 4);
            }
            if (!pre || wb)
                g[n] = moved;
            if (load)
                g[d] = v;
            else if (sh == 2) {
                g[d] = any_read(a, 4);
                g[d + 1] = any_read(a + 4, 4);
            }
        }
    } else if ((op >> 25 & 7) == 4) { // several registers at once
        u32 list = op & 0xFFFF, c = 4 * __builtin_popcount(list);
        if (op >> 22 & 1 || list >> 15 || n == 15)
            return false;
        a = up ? base + (pre ? 4 : 0) : base - c + (pre ? 0 : 4);
        u32 moved = up ? base + c : base - c;
        if (load) {
            block(r, list, a, true, wb ? &g[n] : NULL, moved);
        } else {
            block(r, list, a, false, NULL, 0);
            if (wb)
                g[n] = moved;
        }
    } else {
        return false;
    }
    r->pc += 4;
    return true;
}

void core_interrupt(Regs *r)
{
    r->pc |= r->cpsr >> 5 & 1;
    maybe_irq(r);
}

// ------------------------------------------------------------- turning caught accesses into direct calls
// The 3DS kernel does not survive tens of thousands of faults per second. So each instruction is caught
// once, then replaced by a jump to a small stub that calls soft_trap() directly.
//   ARM:   the instruction becomes a branch with the same condition.
//   Thumb: it and the next one become a BLX. That destroys LR, so only where LR is already saved and
//          nothing branches to the second instruction. If something does, the pair is the instruction
//          before it and itself. Other places stay caught by the kernel, every time: build 13 crashed on
//          the 3DS at one of those, so patch_thumb() replaces the ones that are known.
typedef struct { u32 pc, op, stub, prev; } Site; // pc bit 0 = Thumb; op = original code; stub 0 = leave alone;
                                                 // prev = the instruction before | 0x10000 if that one went along
#define MAX_SITES 4096u
#define STUB_WORDS 10u
static Site sites[MAX_SITES];
static u16 site_hash[MAX_SITES * 2];
static u32 n_sites;
Regs *volatile core_regs;
extern char soft_entry[];

static bool thumb_mem(u32 op) { return op >> 12 == 5 || op >> 13 == 3 || op >> 12 == 8 || op >> 12 == 0xC; }

static u32 thumb_call(u32 pc, u32 prefix, u32 suffix) // target of the BL/BLX pair at pc
{
    u32 t = pc + 4 + (u32)((s32)(prefix << 21) >> 9) + (suffix & 0x7FF) * 2;
    return suffix >> 11 == 0x1D ? t & ~3u : t;
}

static bool uses_lr_pc(u32 op) // high registers and BX
{
    u32 rm = op >> 3 & 15, rd = (op & 7) | (op >> 4 & 8);
    return op >> 10 == 0x11 && (rm >= 14 || ((op >> 8 & 3) == 3 ? op >> 7 & 1 : rd >= 14));
}

static bool lr_saved(u32 a) // has the function that a is in stored LR by then?
{
    for (u32 p = a - 2; p > a - 0x1000 && p > 0x02000000; p -= 2) {
        u32 h = R16(p);
        if (h >> 8 == 0xB5)
            return true;
        if (h >> 8 == 0xBD || (h & 0xFF87) == 0x4700 || h == 0x4487)
            return false; // an earlier return or a jump table: cannot be sure whose code this is
        if (h >> 10 == 0x11 && h >> 8 != 0x47 && ((h >> 3 & 15) == 14 || ((h & 7) | (h >> 4 & 8)) == 14))
            return false;
    }
    return false;
}

static bool branched_to(u32 a)
{
    for (u32 p = a - 0x900; p < a + 0x900; p += 2) {
        if (p < 0x02000000 || p >= RAM_AT + RAM_SIZE)
            continue;
        u32 h = R16(p);
        if ((h >> 12 == 0xD && (h >> 8 & 15) < 14 && p + 4 + (s32)(s8)h * 2 == a) ||
            (h >> 11 == 0x1C && p + 4 + (u32)((s32)(h << 21) >> 20) == a))
            return true;
    }
    return false;
}

static bool thumb_pair_ok(u32 a, u32 next)
{
    u32 top = next >> 11, hi = next >> 8;
    if (uses_lr_pc(next) || top == 0x14 || top == 0x1D || top == 0x1F || hi == 0xB5 || hi == 0xB6 || hi == 0xBE ||
        hi == 0xDE || hi == 0xDF)
        return false;
    if (top == 0x1E) {
        u32 suffix = R16(a + 4);
        if ((suffix >> 11 != 0x1D && suffix >> 11 != 0x1F) || thumb_call(a + 2, next, suffix) - STUB_AT < STUB_SIZE)
            return false;
    }
    return lr_saved(a) && !branched_to(a + 2);
}

// Can the instruction before the access at a move into the stub? Only plain arithmetic and constants: no other
// memory access (it might be hardware too), stack change, branch or half of a call.
static bool thumb_before_ok(u32 a)
{
    u32 prev = R16(a - 2);
    bool plain = prev >> 13 <= 1 || (prev >> 10 == 0x10) || (prev >> 10 == 0x11 && prev >> 8 != 0x47) || prev >> 11 == 9;
    return plain && !uses_lr_pc(prev) && lr_saved(a - 2) && !branched_to(a);
}

static bool ahead; // patching many: the caller makes them take effect
static Site *patch_site(u32 pc, u32 op)
{
    bool thumb = pc & 1;
    u32 a = pc & ~1u, h = ((pc >> 1) * 0x9E3779B1u ^ op * 0x85EBCA6Bu) >> 19;
    Site *s = NULL;
    for (; site_hash[h]; h = (h + 1) % (MAX_SITES * 2)) {
        s = &sites[site_hash[h] - 1];
        if (s->pc == pc && s->op == op && (!s->prev || s->prev == (0x10000 | R16(a - 2))))
            break;
        s = NULL;
    }
    if (!s) {
        if (n_sites == MAX_SITES)
            return NULL;
        s = &sites[n_sites];
        site_hash[h] = ++n_sites;
        *s = (Site){pc, op, 0, 0};
        if (!thumb || thumb_pair_ok(a, op >> 16)) {
            u32 at = s->stub = STUB_AT + (n_sites - 1) * STUB_WORDS * 4;
            R32(at) = 0xE52D0004;      // push {r0}
            R32(at + 4) = 0xE59F0000;  // ldr r0, [pc]      = s
            R32(at + 8) = 0xE59FF000;  // ldr pc, [pc]      = soft_entry
            R32(at + 12) = (u32)s;
            R32(at + 16) = (u32)soft_entry;
            if (thumb) { // the displaced second instruction, then back into the game
                R32(at + 20) = op >> 16 | 0x46C00000;
                R32(at + 24) = 0x46C04778; // bx pc; nop
                R32(at + 28) = 0xE51FF004; // ldr pc, [pc, #-4]
                R32(at + 32) = (a + 4) | 1;
            }
        } else if (thumb_before_ok(a)) {
            u32 at = s->stub = STUB_AT + (n_sites - 1) * STUB_WORDS * 4, prev = R16(a - 2);
            s->prev = 0x10000 | prev;
            R32(at) = 0xE51FF004; // ldr pc, [pc, #-4]: the instruction before, as Thumb
            R32(at + 4) = (at + 8) | 1;
            if (prev >> 11 == 9) { // a constant: it moves along
                R32(at + 36) = R32(((a + 2) & ~3u) + (prev & 0xFF) * 4);
                prev = (prev & 0xFF00) | 6; // [pc, #24]
            }
            R32(at + 8) = prev | 0x46C00000;
            R32(at + 12) = 0x46C04778; // bx pc; nop
            R32(at + 16) = 0xE52D0004; // then as above; none of it changes the flags
            R32(at + 20) = 0xE59F0000;
            R32(at + 24) = 0xE59FF000;
            R32(at + 28) = (u32)s;
            R32(at + 32) = (u32)soft_entry;
        }
    }
    if (!s->stub)
        return NULL;
    if (s->prev)
        a -= 2;
    if (thumb) {
        u32 off = s->stub - ((a + 4) & ~3u);
        R16(a) = 0xF000 | (off >> 12 & 0x7FF);
        R16(a + 2) = 0xE800 | (off >> 1 & 0x7FE);
    } else {
        R32(a) = (op & 0xF0000000) | 0x0A000000 | ((s->stub - a - 8) >> 2 & 0xFFFFFF);
    }
    if (!ahead)
        plat_sync_code(a, s->stub);
    return s;
}

// Every catch by the 3DS's kernel is a small risk: build 22 crashed in one (dump 21), with more threads about than before. So the places that
// are known are patched before they ever run: the main program's before the start, an overlay's when it has been loaded.
#include "known.h"
// Overlay 147, 02292D6C: sets up background 3 in three steps and goes on elsewhere. It has not saved LR, so its accesses cannot be
// patched one by one: the whole routine is replaced.
static void bg3_setup(void)
{
    any_write(0x0400000E, (R32(0x02292D9C) & 0xFFBF) | 1, 2);
    ((void (*)(u32, u32))R32(0x02292DA0))(0, 0);
}
static void patch_known(void)
{
    static const u32 was[] = {0x8802480A, 0x438A2103, 0x430A2101, 0x88028002, 0x400A2143, 0x430A4906, 0x88028002, 0x438A2140, 0x20008002};
    if (!memcmp((void *)0x02292D6C, was, sizeof was)) {
        R32(0x02292D6C) = 0x46C04778; // bx pc; nop
        R32(0x02292D70) = 0xE51FF004; // ldr pc, [pc, #-4]
        R32(0x02292D74) = (u32)bg3_setup;
    }
    ahead = true;
    for (u32 i = 0; i < sizeof known / sizeof *known; i++) {
        u32 pc = known[i][0], op = known[i][1], prev = known[i][2], a = pc & ~1u;
        if ((pc & 1 ? R16(a) | (u32)R16(a + 2) << 16 : R32(a)) == op && (!prev || prev == (0x10000 | R16(a - 2))))
            patch_site(pc, op);
    }
    ahead = false;
}
void core_icache(void) // the game has loaded code
{
    patch_known();
    fruit_overlay();
    plat_sync_icache();
}
struct Caught core_caught[N_CAUGHT];

// Run the instruction after a patched Thumb access; r->pc points at where it was.
static void thumb_next(Regs *r, const Site *s)
{
    u32 op = s->op >> 16, pc = r->pc, f = r->cpsr;
    if (thumb_mem(op)) {
        emulate_thumb(r, op);
    } else if (op >> 11 == 9) { // load a constant
        r->r[op >> 8 & 7] = R32(((pc + 4) & ~3u) + (op & 0xFF) * 4);
        r->pc = pc + 2;
    } else if (op >> 12 == 0xD) {
        bool n = f >> 31, z = f >> 30 & 1, c = f >> 29 & 1, v = f >> 28 & 1, yes;
        switch (op >> 9 & 7) {
        case 0: yes = z; break;
        case 1: yes = c; break;
        case 2: yes = n; break;
        case 3: yes = v; break;
        case 4: yes = c && !z; break;
        case 5: yes = n == v; break;
        default: yes = !z && n == v; break;
        }
        r->pc = yes != (op >> 8 & 1) ? pc + 4 + (s32)(s8)op * 2 : pc + 2;
    } else if (op >> 11 == 0x1C) {
        r->pc = pc + 4 + (u32)((s32)(op << 21) >> 20);
    } else if (op >> 11 == 0x1E) { // call
        u32 suffix = R16(pc + 2);
        r->pc = thumb_call(pc, op, suffix);
        r->lr = (pc + 4) | 1;
        if (suffix >> 11 == 0x1D)
            r->cpsr &= ~0x20u;
    } else {
        r->pc = s->stub + 20; // anything else runs as a copy in the stub
    }
}

// Called from a stub (or from poll_point with no site): the same work as core_trap, without the kernel.
void soft_trap(Regs *r, const Site *s)
{
    plat_check();
    core_stats.traps++;
    core_regs = r;
    core_step = 3;
    if (!s) {
        core_stats.waits++;
        r->pc = r->lr & ~1u;
        r->cpsr = (r->cpsr & ~0x20u) | (r->lr & 1) << 5;
    } else {
        r->pc = core_stats.last_pc = s->pc & ~1u;
        if (s->pc & 1) {
            r->cpsr |= 0x20;
            emulate_thumb(r, s->op & 0xFFFF);
            if (!s->prev)
                thumb_next(r, s);
        } else {
            emulate_arm(r, s->op);
        }
    }
    r->pc |= r->cpsr >> 5 & 1;
    maybe_irq(r);
    core_step = 20;
}

bool core_trap(u32 far, Regs *r)
{
    if (!is_io(far))
        return false;
    core_stats.traps++;
    core_stats.slow++;
    core_stats.last_pc = r->pc;
    core_regs = r;
    core_step = 2;
    bool thumb = r->cpsr >> 5 & 1, game = r->pc - RAM_AT < RAM_SIZE - 8;
    u32 pc = r->pc, op = !thumb ? R32(pc) : R16(pc) | (u32)R16(pc + 2) << 16;
    if (!(thumb ? emulate_thumb(r, op & 0xFFFF) : emulate_arm(r, op)))
        return false;
    if (core_stats.slow <= N_CAUGHT) // for the log: these belong into known.h
        core_caught[core_stats.slow - 1] = (struct Caught){pc | thumb, op, far};
    Site *s = game ? patch_site(pc | thumb, op) : NULL;
    if (thumb && s && !s->prev) // the second instruction is gone from the game's code: run it here too
        thumb_next(r, s);
    r->pc |= r->cpsr >> 5 & 1; // resume_regs picks ARM or Thumb from this bit
    maybe_irq(r);
    return true;
}

// ------------------------------------------------------------- busy routines, done directly
// These would work through caught accesses too, but run thousands of times per frame.
void fast_send_words(const u32 *src, u32 port, u32 size)
{
    if (port >= 0x04000400 && port < 0x04000600) {
        gx_send_all(port & 0xFFC, src, size / 4);
    } else {
        for (const u32 *end = src + size / 4; src < end; src++)
            any_write(port, *src, 4);
    }
}

void fast_dma_stop(u32 n)
{
    if (n < 4)
        IO16(0xBA + 12 * n) &= ~0xBA00;
}

// ------------------------------------------------------------- BIOS calls
void bios_copy(const void *src, void *dst, u32 ctl)
{
    u32 n = ctl & 0x1FFFFF;
    bool fill = ctl >> 24 & 1;
    if (ctl >> 26 & 1) {
        const u32 *s = src;
        for (u32 *d = dst; n--; s += !fill)
            *d++ = *s;
    } else {
        const u16 *s = src;
        for (u16 *d = dst; n--; s += !fill)
            *d++ = *s;
    }
}

// ------------------------------------------------------------- loading and patching the game
extern char os_irq_disable[], os_irq_enable[], os_irq_restore[], os_mode[], os_wait_irq[], os_icache[],
    os_dtcm[], os_save_context[], os_load_context[], fast_card_page[];

static void jump(u32 at, const void *to)
{
    R32(at) = 0xE51FF004; // ldr pc, [pc, #-4]
    R32(at + 4) = (u32)to;
}

static u32 unpack(u8 *buf, u32 len) // Nintendo backwards LZ, in place
{
    u32 info, extra;
    memcpy(&info, buf + len - 8, 4);
    memcpy(&extra, buf + len - 4, 4);
    u32 hdr = info >> 24, clen = info & 0xFFFFFF;
    if (!extra || hdr < 8 || hdr > 11 || clen > len || clen < hdr || len + extra > 0x200000)
        return 0;
    u32 src = len - hdr, dst = len + extra, stop = len - clen;
    while (src > stop) {
        u8 flags = buf[--src];
        for (int bit = 7; bit >= 0 && src > stop; bit--) {
            if (flags >> bit & 1) {
                if (src < stop + 2)
                    return 0;
                src -= 2;
                u32 v = buf[src + 1] << 8 | buf[src], disp = (v & 0xFFF) + 3, n = (v >> 12) + 3;
                if (dst < n || dst + disp > len + extra)
                    return 0;
                while (n--) {
                    dst--;
                    buf[dst] = buf[dst + disp];
                }
            } else {
                buf[--dst] = buf[--src];
            }
        }
    }
    return len + extra;
}

// Per-frame Thumb accesses that patch_site has to refuse, rearranged so that none is left to the kernel.
static void window_regs(void) // was 02041788
{
    const u16 *w = (const u16 *)R32(0x021C3CBC);
    io_write(0x04000040, w[0], 2);
    io_write(0x04001040, w[0], 2);
    io_write(0x04000044, 0xC0, 2);
    io_write(0x04001044, 0xC0, 2);
}
// Whole routines that keep LR in the register, or pick their code from a table.
static u32 bg_reg(u32 n) { return n < 3 ? 0x0400000A + 2 * n : 0x04001008 + 2 * (n - 3); } // A1-A3, B0-B3
static void bg_layout(u32 n, u32 size, u32 map, u32 tiles) // was 0200226C
{
    if (n > 6)
        return;
    u32 at = bg_reg(n);
    io_write(at, ((io_read(at, 2) & 0x43) | size << 14 | map << 7 | (n < 3 ? 0x500 + n * 0x100 : 0xC00 + (n - 3) * 0x100) | tiles << 2) & 0xFFFF, 2);
}
static void bg_priority(u32 n, u32 v) // was 02002398
{
    if (n > 6)
        return;
    u32 at = bg_reg(n);
    io_write(at, ((io_read(at, 2) & ~3u) | v) & 0xFFFF, 2);
}
static void bg1_reset(void) { io_write(0x0400000A, 0x500, 2); } // was 020AB448
static void backdrops(void) // was 020B9678
{
    R16(0x05000400) = R16(0x021EFC0C);
    R16(0x05000000) = R16(0x021EFA8A);
    io_write(0x04000000, io_read(0x04000000, 4) & 0xFFFFF5FF, 4);
}
static void next_frame(void) // was 02000E4C: watched the scanline go round
{
    for (u32 f = plat_frames(); plat_frames() == f;)
        plat_wait();
}
// The user wants running a fifth faster. Speed = strength * RUN, at most RUN (6E2 on the DS, see patch_thumb); walking keeps its speed.
#define RUN 0x842
#define WALK(push) ((push) * 0x6E2 / RUN)
static void patch_thumb(void)
{
    static const struct { u32 at; u16 was, now; } k[] = {
        {0x020B98DE, 0x8001, 0xE002}, // both ways of an if store the same register: share one store
        {0x020B98E0, 0xE002, 0x46C0},
        {0x020B844E, 0xD800, 0x46C0}, // read the scanline again in either case
    };
    for (u32 i = 0; i < sizeof k / sizeof *k; i++) {
        if (R16(k[i].at) == k[i].was)
            R16(k[i].at) = k[i].now;
        else
            plat_log("code not as expected", k[i].at, R16(k[i].at));
    }
    R32(0x02041788) = 0x46C04778; // bx pc; nop
    jump(0x0204178C, window_regs);
    const struct { u32 at, was; const void *now; } whole[] = {
        {0x0200226C, 0xB081B530, bg_layout}, {0x02002398, 0xD83D2806, bg_priority},
        {0x020AB448, 0x88114A07, bg1_reset}, {0x020B9678, 0x4809B082, backdrops}, {0x02000E4C, 0x88084904, next_frame},
    };
    static const struct { u32 at, was, now; } number[] = { // running speed; the last: from walking to running, for the pose
        {0x0201013C, 0x6E2, RUN}, {0x0200C760, 0x6E2, RUN}, {0x0200CA44, 0x6E2, RUN}, {0x0200C7D4, 0x6E2 - 0x53F, RUN - 0x53F},
    };
    for (u32 i = 0; i < sizeof number / sizeof *number; i++) {
        if (R32(number[i].at) == number[i].was)
            R32(number[i].at) = number[i].now;
        else
            plat_log("number not as expected", number[i].at, R32(number[i].at));
    }
    for (u32 i = 0; i < sizeof whole / sizeof *whole; i++) {
        if (R32(whole[i].at) != whole[i].was) {
            plat_log("routine not as expected", whole[i].at, R32(whole[i].at));
            continue;
        }
        R32(whole[i].at) = 0x46C04778; // bx pc; nop
        jump(whole[i].at + 4, whole[i].now);
    }
}

// Loops that wait for an interrupt handler to change ordinary memory. Nothing in them is caught, so on
// their own they would never let the interrupt in. Each closing branch goes through a small stub that
// makes one caught access per turn. (Complete list from tools/spins.py; the rest poll registers.)
// The circle pad moves the player in any direction. The game keeps a strength and an angle anyway, and only fills them in from
// eight directions: 0 = towards the viewer, 4000 = right. Tilting sets the walking speed; B, L or R runs, as with the pad's buttons.
volatile s16 core_stick[2];
u32 stick_walk(u32 player, u32 run)
{
    float x = core_stick[0], y = core_stick[1], ax = x < 0 ? -x : x, ay = y < 0 ? -y : y, far = x * x + y * y;
    s32 push = run ? 0x1000 : WALK(0xC32);
    s16 angle = R16(0x021F47DC);
    if (far > 24 * 24) {
        float big = ax > ay ? ax : ay, small = ax > ay ? ay : ax, k = small / big, len = big * (1 + k * k * (0.485f - 0.071f * k)); // about the length
        float turn = k * (0.9724f - 0.1919f * k * k) * 10430.378f; // atan, 65536 = a full turn
        s32 a = ax > ay ? 0x4000 - (s32)turn : (s32)turn; // from "towards" to the side
        if (y > 0)
            a = 0x8000 - a;
        angle = x < 0 ? -a : a;
        if (!run) {
            float part = (len - 24) / (130 - 24);
            push = WALK(0x500) + (s32)((part > 1 ? 1 : part) * (WALK(0xC32) - WALK(0x500)));
        }
    }
    R32(player + 0x130) = push;
    R16(player + 0x134) = angle;
    return run;
}
void stick_hook(void);
void shadow_hook(void);
static void patch_waits(void)
{
    static const u32 loops[][2] = { // closing branch, loop start
        {0x01FF8E24, 0x01FF8E1C}, {0x01FF9FB0, 0x01FF9FA4}, {0x02115DAC, 0x02115DA0}, {0x01FFD9A8, 0x01FFD9A0},
        {0x0211B6AC, 0x0211B6A4}, {0x0211CB74, 0x0211CB6C}, {0x0211CBDC, 0x0211CBD4},
    };
    const u32 magic_at = 0x02000670; // filler bytes between unused BIOS stubs
    u32 at = magic_at + 4;
    R32(magic_at) = 0x04FFFFF0;
    for (u32 i = 0; i < sizeof loops / sizeof *loops; i++, at += 20) {
        u32 from = loops[i][0], back = loops[i][1], op = R32(from);
        if ((op & 0x0F000000) != 0x0A000000 || from + 8 + ((s32)(op << 8) >> 6) != back) {
            plat_log("wait loop not as expected", from, op);
            continue;
        }
        R32(from) = (op & 0xFF000000) | ((at - from - 8) >> 2 & 0xFFFFFF);
        R32(at) = 0xE52D0004;                              // push {r0}
        R32(at + 4) = 0xE51F0000 | (at + 4 + 8 - magic_at); // ldr r0, [pc, #-n]
        R32(at + 8) = 0xE5900000;                          // ldr r0, [r0]   (caught)
        R32(at + 12) = 0xE49D0004;                         // pop {r0}
        R32(at + 16) = 0xEA000000 | ((back - (at + 16) - 8) >> 2 & 0xFFFFFF);
    }
}

bool core_load(void)
{
    u32 off, size, p[6];
    memcpy(&off, core_rom + 0x20, 4);
    memcpy(&size, core_rom + 0x2C, 4);
    u8 *ram = (u8 *)0x02000000;
    if (memcmp(core_rom + 12, "ADME", 4) || core_rom[0x1E] != 1 || size > 0x200000)
        return false;
    memcpy(ram, core_rom + off, size);
    memcpy(p, ram + 0xB48, sizeof p);
    u32 len = unpack(ram, p[5] - 0x02000000);
    if (!len)
        return false;
    // Hand each autoload block to its address, in the order the original start-up does.
    u32 list[8][3], n = (p[1] - p[0]) / 12;
    if (n > 8)
        return false;
    memcpy(list, (void *)p[0], n * 12);
    const u8 *src = (const u8 *)p[2];
    for (u32 i = 0; i < n; i++) {
        memmove((void *)list[i][0], src, list[i][1]);
        memset((void *)(list[i][0] + list[i][1]), 0, list[i][2]);
        src += list[i][1];
    }
    memset((void *)p[3], 0, p[4] - p[3]);

    // Values the console's own start-up leaves in shared memory.
    memcpy((void *)0x027FFE00, core_rom, 0x170);
    R16(0x027FFFA8) = 0x2C00; // X, Y and debug buttons up, lid open

    // Privileged routines, replaced one for one.
    jump(0x01FFA2EC, os_irq_disable);
    jump(0x01FFA300, os_irq_disable);
    jump(0x01FFA314, os_irq_enable);
    jump(0x01FFA3D4, os_irq_restore);
    jump(0x01FFA3EC, os_irq_restore);
    jump(0x01FFA3B4, os_mode);
    jump(0x01FFA3C0, os_wait_irq);
    jump(0x01FF81DC, os_save_context);
    jump(0x01FF8164, os_load_context);
    jump(0x021145FC, os_icache);
    jump(0x02114608, os_icache);
    jump(0x02114B10, os_dtcm);
    jump(0x0211E354, fast_card_page);
    jump(0x02115E90, fast_send_words);
    jump(0x021159A8, fast_dma_stop);
    // Cache and memory-protection control that a 3DS app neither has nor needs.
    static const u32 nothing[] = {0x02114528, 0x02114534, 0x02114560, 0x02114594, 0x021145B0, 0x021145CC,
                                  0x021145F0, 0x02114B00, 0x02114B24, 0x02114B34, 0x02114B44, 0x02114B4C};
    for (u32 i = 0; i < sizeof nothing / 4; i++)
        R32(nothing[i]) = 0xE12FFF1E; // bx lr
    fruit_start();
    // Nookington's: the game also wants a buyer from another town (020AE888). The sales alone are enough here.
    if (*(volatile u32 *)0x020AE8B0 == 0xD0032800) // cmp r0, #0; beq
        *(volatile u32 *)0x020AE8B0 = 0x46C02800;
    patch_waits();
    patch_thumb();
    R32(0x0200DCEC) = 0x47904A01; // ldr r2, [pc, #4]; blx r2
    R16(0x0200DCF0) = 0xE00E;     // b 0200DD10
    R32(0x0200DCF4) = (u32)stick_hook;
    R32(0x020AC23C) = 0x47184B00; // ldr r3, [pc]; bx r3
    R32(0x020AC240) = (u32)shadow_hook;
    // The overlay unpacker ends by making its output visible as code. Keep that step, our way.
    R32(0x020009B8) = 0xE8BD00F0; // pop {r4-r7}
    jump(0x020009BC, os_icache);
    // BIOS calls would reach the 3DS kernel instead: never let one through.
    static const u16 bios[] = {0x08E, 0x0FA, 0x15A, 0x1BC, 0x232, 0x28C, 0x30E, 0x38C, 0x3FA,
                               0x4C6, 0x538, 0x60E, 0x664, 0x73A, 0x7A4};
    for (u32 i = 0; i < sizeof bios / 2; i++)
        R16(0x02000000 + bios[i]) = 0xDEFF; // undefined instruction: reported as a fault
    R16(0x02000470) = 0x46C0;               // delay loop: no wait
    R32(0x020005A8) = 0x46C04778;           // bx pc; nop (into ARM code, over filler bytes)
    jump(0x020005AC, bios_copy);

    fw_init();
    snd_init();
    // The DS start-up code leaves the user settings here; the game takes the touch calibration from this copy.
    memcpy((void *)0x027FFC80, fw_user + 0x3FE00 - FW_TAIL, 0x70);
    core_icache();
    return true;
}

static void begin(void)
{
    ((void (*)(void))0x02133ACC)();
    ((void (*)(void))0x020B0A81)();
    ((void (*)(void))0x02135310)();
    ((void (*)(void))0x02000C2D)();
    plat_log("main returned", 0, 0);
    for (;;)
        plat_wait();
}

void core_run(void)
{
    frame_seen = plat_frames();
    frame_start = plat_ticks();
    core_mask = 0;
    enter_game((u32)begin, 0x027E2F78);
}
