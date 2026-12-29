// The DS sound driver (sequences, instruments, envelopes) and a 16-channel mixer, done natively. Checked against
// the ROM's own ARM7 program (tools/a7dis.py, SEG=37f7d74). Freestanding.
// snd_message: called by the game's side. snd_render: called by the audio thread, which owns everything else here.
#include "sound.h"
#define RD8(a)  (*(const u8 *)(a))
#define RD16(a) (*(const u16 *)(a))
#define RD32(a) (*(const u32 *)(a))
static bool in_ram(u32 a, u32 n) { return a >= 0x02000000 && a < 0x02400000 && n <= 0x02400000 - a; }

static s16 squares[128];   // 400 * log10(i / 127): tenths of a decibel
static u8 volumes[724];    // attenuation -> channel volume, before the divider
static u32 pitches[768];   // 2^(i / 768) * 65536
static const s8 sine[33] = {0, 6, 12, 19, 25, 31, 37, 43, 49, 54, 60, 65, 71, 76, 81, 85, 90, 94, 98, 102, 106, 109, 112, 115, 117, 120, 122, 123, 125, 126, 126, 127, 127};

// ------------------------------------------------------------- the 16 hardware channels
static struct Hw {
    volatile bool on;
    bool loop;
    u8 fmt, shift, pan, vol, duty; // fmt: 0 8-bit, 1 16-bit, 2 ADPCM, 3 square, 4 noise
    u32 data, loop_at, end, pos; // positions in samples
    u32 frac, timer, part; // timer ticks into the current sample, ticks per sample, 2^30 / timer
    s32 now, old, pred, index, loop_pred, loop_index;
    u32 decoded, lfsr;
} hw[16];
static u32 master = 127;
#define TICKS 512 // timer ticks per output sample: counting them whole keeps streams from drifting
static void hw_timer(int c, u32 t)
{
    t = t < 16 ? 16 : t;
    if (t != hw[c].timer)
        hw[c].timer = t, hw[c].part = (1u << 30) / t;
}
static void hw_volume(int c, u32 vol, u32 div)
{
    static const u8 shift[4] = {0, 1, 2, 4};
    hw[c].vol = vol == 127 ? 128 : vol;
    hw[c].shift = shift[div & 3];
}
static void hw_pcm(int c, u32 data, u32 fmt, u32 repeat, u32 loop_words, u32 len_words, u32 vol, u32 div, u32 timer, u32 pan)
{
    struct Hw *h = &hw[c];
    u32 per = fmt == 0 ? 4 : fmt == 1 ? 2 : 8;
    memset(h, 0, sizeof *h);
    if (fmt > 2 || !in_ram(data, (loop_words + len_words) * 4) || loop_words + len_words == 0)
        return;
    h->data = data;
    h->fmt = fmt;
    h->loop = repeat == 1;
    h->loop_at = loop_words * per;
    h->end = (loop_words + len_words) * per;
    if (fmt == 2) { // the first word is the decoder's starting state
        h->loop_at = loop_words ? h->loop_at - 8 : 0;
        h->end -= 8;
        h->pred = (s16)RD16(data);
        h->index = RD8(data + 2) & 127;
        if (h->index > 88)
            h->index = 88;
        h->loop_pred = h->pred, h->loop_index = h->index;
    }
    hw_volume(c, vol, div);
    hw_timer(c, timer);
    h->pan = pan;
    h->pos = ~0u; // the first step loads sample 0
    h->frac = h->timer;
}
static void hw_tone(int c, u32 fmt, u32 duty, u32 vol, u32 div, u32 timer, u32 pan)
{
    struct Hw *h = &hw[c];
    memset(h, 0, sizeof *h);
    h->fmt = fmt;
    h->duty = duty & 7;
    h->lfsr = 0x7FFF;
    h->pos = ~0u;
    hw_volume(c, vol, div);
    hw_timer(c, timer);
    h->frac = h->timer;
    h->pan = pan;
}

static const u16 adpcm_step[89] = {7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
static const s8 adpcm_move[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

static void hw_advance(struct Hw *h) // one sample further
{
    h->pos++;
    if (h->fmt >= 3) {
        if (h->fmt == 3)
            h->now = (h->pos & 7) + h->duty < 7 ? -32767 : 32767;
        else {
            bool low = h->lfsr & 1;
            h->lfsr = low ? h->lfsr >> 1 ^ 0x6000 : h->lfsr >> 1;
            h->now = low ? -32767 : 32767;
        }
        return;
    }
    if (h->pos >= h->end) {
        if (!h->loop) {
            h->on = false;
            h->now = 0;
            return;
        }
        h->pos = h->loop_at;
        h->pred = h->loop_pred, h->index = h->loop_index;
    }
    if (h->fmt == 0)
        h->now = (s8)RD8(h->data + h->pos) * 256;
    else if (h->fmt == 1)
        h->now = (s16)RD16(h->data + h->pos * 2);
    else {
        if (h->pos == h->loop_at)
            h->loop_pred = h->pred, h->loop_index = h->index;
        u32 n = RD8(h->data + 4 + (h->pos >> 1)) >> (h->pos & 1) * 4 & 15, s = adpcm_step[h->index];
        s32 d = (s >> 3) + (n & 1 ? s >> 2 : 0) + (n & 2 ? s >> 1 : 0) + (n & 4 ? s : 0);
        h->pred = n & 8 ? (h->pred - d < -32767 ? -32767 : h->pred - d) : (h->pred + d > 32767 ? 32767 : h->pred + d);
        h->index += adpcm_move[n & 7];
        h->index = h->index < 0 ? 0 : h->index > 88 ? 88 : h->index;
        h->now = h->pred;
    }
}

bool snd_silent; // the bench: keep the driver's timing right, but make no samples
static void mix(s16 *out, u32 n)
{
    for (int c = 0; snd_silent && c < 16; c++) {
        struct Hw *h = &hw[c];
        if (!h->on)
            continue;
        u32 f = h->frac + TICKS * n;
        h->frac = f % h->timer;
        h->pos += f / h->timer;
        if (h->on && h->fmt < 3 && h->pos != ~0u && h->pos >= h->end) {
            h->on = h->loop;
            h->pos = h->loop_at;
        }
    }
    if (snd_silent)
        return;
    static s32 sum[256][2];
    memset(sum, 0, n * sizeof *sum);
    for (int c = 0; c < 16; c++) {
        struct Hw *h = &hw[c];
        if (!h->on)
            continue;
        s32 l = h->vol * (128 - (h->pan == 127 ? 128 : h->pan)), r = h->vol * (h->pan == 127 ? 128 : h->pan);
        for (u32 i = 0; i < n && h->on; i++) {
            while (h->frac >= h->timer && h->on) {
                h->frac -= h->timer;
                h->old = h->now;
                hw_advance(h);
            }
            // Glide from sample to sample (the DS jumps, which adds harshness).
            s32 x = h->old + ((h->now - h->old) * (s32)(h->frac * h->part >> 16) >> 14);
            h->frac += TICKS;
            sum[i][0] += x * l >> (14 + h->shift);
            sum[i][1] += x * r >> (14 + h->shift);
        }
    }
    for (u32 i = 0; i < n; i++)
        for (int k = 0; k < 2; k++) {
            s32 v = (sum[i][k] * (s32)master >> 7) * 25 / 16, a = v < 0 ? -v : v; // the user wants it 30% louder, then 20% more
            if (a > 24000) { // loud moments bend instead of being cut off
                s32 over = a - 24000;
                a = 24000 + over * 8767 / (over + 8767);
            }
            out[i * 2 + k] = v < 0 ? -a : a;
        }
}

// ------------------------------------------------------------- voices: envelope, vibrato, sweep
typedef struct { u8 target, speed, depth, range; u16 delay; } LfoParam;
enum { ATTACK, DECAY, SUSTAIN, RELEASE };
struct Track;
typedef struct Voice {
    u8 id, type, env, active, start, auto_sweep, pan_range, root, key, velocity, attack, sustain, prio, locked;
    s8 init_pan, user_pan;
    s16 user_decay, user_decay2, user_pitch, sweep_pitch;
    u16 decay, release, volume, timer, wave_timer, lfo_delay;
    u32 lfo_count;
    s32 level, sweep_count, sweep_len, length;
    LfoParam lfo;
    u32 data, duty, loop_at, loop_len;
    u8 fmt, loop;
    struct Track *owner;
    struct Voice *next;
} Voice;
static Voice voices[16];

// Same layout as the DS driver's: the game changes fields by their offset (commands 6 and 7).
typedef struct Track {
    u8 active : 1, note_wait : 1, muted : 1, tie : 1, finish_wait : 1, porta : 1, cmp : 1, masked : 1;
    u8 pan_range;
    u16 program;
    u8 volume, expression;
    s8 bend;
    u8 bend_range;
    s8 pan, ext_pan;
    s16 ext_fader, ext_pitch;
    u8 attack, decay, sustain, release, prio;
    s8 transpose;
    u8 porta_key, porta_time;
    s16 sweep_pitch;
    LfoParam mod;
    u16 channel_mask;
    s32 wait;
    u32 base, cur, stack[3];
    u8 loops[3], depth;
    Voice *voices;
} Track;
typedef struct {
    u8 active : 1, prepared : 1, paused : 1;
    u8 id, unknown[2], prio, volume;
    s16 ext_fader;
    u8 tracks[16];
    u16 tempo, tempo_ratio, tempo_count, pad;
    u32 bank;
} Player;
_Static_assert(sizeof(Track) == 0x40 && sizeof(Player) == 0x24, "driver layout");
static Player players[16];
static Track tracks[32];
static u32 work; // shared with the game: +0 commands done, +4 players, +8 channels, +20 per player, +260 variables
static u32 seed = 0x12345678;
static u32 random16(void) { return (seed = seed * 1664525 + 1013904223) >> 16; }

static u32 fall(u32 v) { return v == 127 ? 0xFFFF : v == 126 ? 0x3C00 : v < 50 ? v * 2 + 1 : 0x1E00 / (126 - v); }
static u32 rise(u32 v)
{
    static const u8 fast[19] = {0, 1, 5, 14, 26, 38, 51, 63, 73, 84, 92, 100, 109, 116, 123, 127, 132, 137, 143};
    return v < 109 ? 255 - v : fast[127 - (v & 127)];
}
static u32 channel_volume(s32 a)
{
    a = a < -723 ? -723 : a > 0 ? 0 : a;
    return volumes[a + 723] | (a < -240 ? 3 : a < -120 ? 2 : a < -60 ? 1 : 0) << 8;
}
static u32 channel_timer(u32 timer, s32 pitch)
{
    s32 octave = 0, p = -pitch;
    while (p < 0) octave--, p += 768;
    while (p >= 768) octave++, p -= 768;
    u64 t = (u64)timer * pitches[p];
    s32 s = octave - 16;
    if (s <= 0)
        t = s < -63 ? 0 : t >> -s;
    else if (s < 32)
        t <<= s;
    else
        return 0xFFFF;
    return t < 16 ? 16 : t > 0xFFFF ? 0xFFFF : (u32)t;
}
static s32 sine128(u32 i)
{
    return i < 32 ? sine[i] : i < 64 ? sine[64 - i] : i < 96 ? -sine[i - 64] : -sine[128 - i];
}

static void unlink_voice(Voice *v)
{
    Track *t = v->owner;
    v->owner = NULL;
    if (!t)
        return;
    for (Voice **p = &t->voices; *p; p = &(*p)->next)
        if (*p == v) {
            *p = v->next;
            break;
        }
    v->next = NULL;
}

static Voice *voice_alloc(u32 mask, u32 prio)
{
    static const u8 order[16] = {4, 5, 6, 7, 2, 0, 3, 1, 8, 9, 10, 11, 14, 12, 15, 13}, shift[4] = {0, 1, 2, 4};
    Voice *best = NULL;
    for (int i = 0; i < 16; i++) {
        Voice *v = &voices[order[i]];
        if (!(mask >> order[i] & 1) || v->locked)
            continue;
        if (best && (v->prio > best->prio || (v->prio == best->prio &&
            (v->volume & 255) << 4 >> shift[v->volume >> 8 & 3] >= (best->volume & 255) << 4 >> shift[best->volume >> 8 & 3])))
            continue;
        best = v;
    }
    if (!best || prio < best->prio)
        return NULL;
    unlink_voice(best);
    u8 id = best->id;
    memset(best, 0, sizeof *best);
    hw[id].on = false;
    best->id = id;
    best->prio = prio;
    best->volume = 127;
    best->auto_sweep = 1;
    best->key = best->root = 60;
    best->velocity = best->pan_range = best->sustain = 127;
    best->attack = rise(127);
    best->decay = best->release = fall(127);
    best->lfo.range = 1;
    best->lfo.speed = 16;
    return best;
}

static bool instrument(u32 bank, u32 program, u32 key, u32 *type, u32 *param) // param: 10 bytes at that address
{
    if (!in_ram(bank, 0x40) || program >= RD32(bank + 0x38) || !in_ram(bank + 0x3C + program * 4, 4))
        return false;
    u32 e = RD32(bank + 0x3C + program * 4), at = bank + (e >> 8);
    *type = e & 255;
    if (!in_ram(at, 16))
        return false;
    if (*type >= 1 && *type <= 5) {
        *param = at;
        return true;
    }
    if (*type == 16) {
        if (key < RD8(at) || key > RD8(at + 1))
            return false;
        at += 2 + 12 * (key - RD8(at));
    } else if (*type == 17) {
        u32 i = 0;
        while (i < 8 && key > RD8(at + i))
            i++;
        if (i == 8)
            return false;
        at += 8 + 12 * i;
    } else
        return false;
    if (!in_ram(at, 12))
        return false;
    *type = RD16(at) & 255;
    *param = at + 2;
    return true;
}

static bool voice_start(Voice *v, u32 key, u32 velocity, s32 length, u32 bank, u32 type, u32 p)
{
    u32 release = RD8(p + 8);
    if (release == 255) {
        length = -1;
        release = 0;
    }
    if (type == 1 || type == 4) {
        u32 w = RD16(p) | RD16(p + 2) << 16;
        if (type == 1) {
            u32 arc = RD32(bank + 0x18 + (RD16(p + 2) & 3) * 8), n = RD16(p);
            if (!in_ram(arc, 0x40) || n >= RD32(arc + 0x38) || !in_ram(arc + 0x3C + n * 4, 4))
                return false;
            w = RD32(arc + 0x3C + n * 4);
            if (w && w < 0x02000000)
                w += arc;
        }
        if (!w || !in_ram(w, 12))
            return false;
        v->type = 0;
        v->fmt = RD8(w);
        v->loop = RD8(w + 1);
        v->wave_timer = RD16(w + 4);
        v->loop_at = RD16(w + 6);
        v->loop_len = RD32(w + 8);
        v->data = w + 12;
    } else if (type == 2 && v->id >= 8 && v->id <= 13) {
        v->type = 1;
        v->duty = RD16(p);
        v->wave_timer = 8006;
    } else if (type == 3 && v->id >= 14) {
        v->type = 2;
        v->wave_timer = 8006;
    } else
        return false;
    v->level = -92544;
    v->env = ATTACK;
    v->length = length;
    v->start = v->active = 1;
    v->lfo_count = v->lfo_delay = 0;
    v->key = key;
    v->root = RD8(p + 4);
    v->velocity = velocity;
    v->attack = rise(RD8(p + 5));
    v->decay = fall(RD8(p + 6));
    v->sustain = RD8(p + 7) & 127;
    v->release = fall(release);
    v->init_pan = RD8(p + 9) - 64;
    return true;
}

static void voice_end(Voice *v)
{
    hw[v->id].on = false;
    if (v->owner) {
        v->prio = 0;
        unlink_voice(v);
    } else
        v->prio = 0;
    v->volume = 0;
    v->active = v->start = 0;
}

static void voices_step(void)
{
    for (int i = 0; i < 16; i++) {
        Voice *v = &voices[i];
        if (!v->active)
            continue;
        bool begin = v->start;
        v->start = 0;
        if (!begin && !hw[i].on) {
            voice_end(v);
            continue;
        }
        s32 vol = squares[v->velocity & 127], pitch = (v->key - v->root) * 64, pan = 0;
        if (v->env == ATTACK) {
            v->level = -(-v->level * v->attack >> 8);
            if (!v->level)
                v->env = DECAY;
        } else if (v->env == DECAY) {
            s32 s = squares[v->sustain] * 128;
            v->level -= v->decay;
            if (v->level <= s)
                v->level = s, v->env = SUSTAIN;
        } else if (v->env == RELEASE)
            v->level -= v->release;
        vol += v->level >> 7;
        if (v->sweep_pitch && v->sweep_count < v->sweep_len) {
            pitch += (s32)((s64)v->sweep_pitch * (v->sweep_len - v->sweep_count) / v->sweep_len);
            if (v->auto_sweep)
                v->sweep_count++;
        }
        s32 lfo = 0;
        if (v->lfo.depth && v->lfo_delay >= v->lfo.delay)
            lfo = (s32)((s64)(sine128(v->lfo_count >> 8 & 127) * v->lfo.depth * v->lfo.range) * (v->lfo.target == 1 ? 60 : 64) >> 14);
        if (v->lfo_delay < v->lfo.delay)
            v->lfo_delay++;
        else
            v->lfo_count = (v->lfo_count + (v->lfo.speed << 6)) & 0x7FFF;
        if (v->lfo.target == 0) pitch += lfo;
        else if (v->lfo.target == 1) vol += lfo;
        else if (v->lfo.target == 2) pan += lfo;
        pan += v->init_pan;
        if (v->pan_range != 127)
            pan = (pan * v->pan_range + 64) >> 7;
        pan += v->user_pan;
        vol += v->user_decay2 + v->user_decay;
        pitch += v->user_pitch;
        if (v->env == RELEASE && vol <= -723) {
            voice_end(v);
            continue;
        }
        v->volume = channel_volume(vol);
        v->timer = channel_timer(v->wave_timer, pitch);
        if (v->type == 1)
            v->timer &= 0xFFFC;
        pan += 64;
        pan = pan < 0 ? 0 : pan > 127 ? 127 : pan;
        if (begin) {
            if (v->type == 0)
                hw_pcm(i, v->data, v->fmt, v->loop ? 1 : 2, v->loop_at, v->loop_len, 0, 0, v->timer, pan);
            else
                hw_tone(i, v->type == 1 ? 3 : 4, v->duty, 0, 0, v->timer, pan);
            hw[i].on = v->type || hw[i].data;
        }
        hw_volume(i, v->volume & 255, v->volume >> 8);
        hw_timer(i, v->timer);
        hw[i].pan = pan;
    }
}

// ------------------------------------------------------------- sequences
static Track *track_of(Player *p, int i) { return p->tracks[i] == 255 ? NULL : &tracks[p->tracks[i] & 31]; }
static int track_new(void)
{
    for (int i = 0; i < 32; i++)
        if (!tracks[i].active) {
            Track *t = &tracks[i];
            memset(t, 0, sizeof *t);
            t->active = t->note_wait = t->cmp = 1;
            t->volume = t->expression = t->pan_range = 127;
            t->bend_range = 2;
            t->attack = t->decay = t->sustain = t->release = 255;
            t->prio = 64;
            t->porta_key = 60;
            t->mod.speed = 16;
            t->mod.range = 1;
            t->channel_mask = 0xFFFF;
            return i;
        }
    return -1;
}

static void track_update(Track *t, Player *p, bool release)
{
    s32 vol = squares[t->volume & 127] + squares[t->expression & 127] + squares[p->volume & 127], fader = t->ext_fader + p->ext_fader;
    s32 pitch = t->ext_pitch + (t->bend * (t->bend_range << 6) >> 7), pan = t->pan;
    if (t->pan_range != 127)
        pan = (pan * t->pan_range + 64) >> 7;
    pan += t->ext_pan;
    vol = vol < -32768 ? -32768 : vol;
    fader = fader < -32768 ? -32768 : fader > 32767 ? 32767 : fader;
    pan = pan < -128 ? -128 : pan > 127 ? 127 : pan;
    for (Voice *v = t->voices; v; v = v->next) {
        v->user_decay2 = fader;
        if (v->env == RELEASE)
            continue;
        v->user_decay = vol;
        v->user_pitch = pitch;
        v->user_pan = pan;
        v->pan_range = t->pan_range;
        v->lfo = t->mod;
        if (v->length == 0 && release) {
            v->prio = 1;
            v->env = RELEASE;
        }
    }
}
static void track_release(Track *t, Player *p, int release)
{
    track_update(t, p, false);
    for (Voice *v = t->voices; v; v = v->next)
        if (v->active) {
            if (release >= 0)
                v->release = fall(release & 127);
            v->prio = 1;
            v->env = RELEASE;
        }
}
static void track_free_voices(Track *t)
{
    for (Voice *v = t->voices, *n; v; v = n) {
        n = v->next;
        v->owner = NULL;
        v->next = NULL;
    }
    t->voices = NULL;
}
static void track_close(Player *p, int i)
{
    Track *t = track_of(p, i);
    if (!t)
        return;
    track_release(t, p, -1);
    track_free_voices(t);
    t->active = 0;
    p->tracks[i] = 255;
}
static void player_stop(Player *p)
{
    for (int i = 0; i < 16; i++)
        track_close(p, i);
    p->active = 0;
}

static void track_note(Track *t, Player *p, u32 key, u32 velocity, s32 length)
{
    Voice *v = t->tie ? t->voices : NULL;
    if (v) {
        v->key = key;
        v->velocity = velocity;
    } else {
        u32 type, at;
        if (!instrument(p->bank, t->program, key, &type, &at))
            return;
        u32 mask = type == 1 || type == 4 ? 0xFFFF : type == 2 ? 0x3F00 : type == 3 ? 0xC000 : 0, prio = p->prio + t->prio;
        if (!mask || !(v = voice_alloc(mask & t->channel_mask, prio > 255 ? 255 : prio)))
            return;
        if (!voice_start(v, key, velocity, t->tie ? -1 : length, p->bank, type, at)) {
            v->prio = 0;
            return;
        }
        v->owner = t;
        v->next = t->voices;
        t->voices = v;
    }
    if (t->attack != 255) v->attack = rise(t->attack);
    if (t->decay != 255) v->decay = fall(t->decay);
    if (t->sustain != 255) v->sustain = t->sustain & 127;
    if (t->release != 255) v->release = fall(t->release);
    v->sweep_pitch = t->sweep_pitch;
    if (t->porta)
        v->sweep_pitch += (t->porta_key - key) * 64;
    if (!t->porta_time) {
        v->sweep_len = length;
        v->auto_sweep = 0;
    } else {
        s32 s = v->sweep_pitch < 0 ? -v->sweep_pitch : v->sweep_pitch;
        v->sweep_len = t->porta_time * t->porta_time * s >> 11;
        v->auto_sweep = 1;
    }
    v->sweep_count = 0;
}

static u32 read1(Track *t)
{
    u32 a = t->cur++;
    return in_ram(a, 1) ? RD8(a) : 0xFF;
}
static u32 read2(Track *t) { u32 a = read1(t); return a | read1(t) << 8; }
static u32 read3(Track *t) { u32 a = read2(t); return a | read1(t) << 16; }
static s16 *variable(Player *p, u32 i)
{
    if (!work || i >= 32)
        return NULL;
    return (s16 *)(i >= 16 ? work + 0x260 + (i - 16) * 2 : work + 0x20 + p->id * 0x24 + i * 2);
}
enum { U8, S16, VLV, VAR, RAND };
static s32 argument(Track *t, Player *p, int how)
{
    switch (how) {
    case U8: return read1(t);
    case S16: return read2(t); // the reader's caller narrows it
    case VLV: {
        u32 v = 0, b;
        int n = 0;
        do {
            b = read1(t);
            v = v << 7 | (b & 127);
        } while (b & 128 && ++n < 5);
        return v;
    }
    case VAR: {
        s16 *v = variable(p, read1(t));
        return v ? *v : 0;
    }
    default: {
        s32 lo = (s16)read2(t), hi = (s16)read2(t);
        return ((s32)(random16() * (hi - lo + 1)) >> 16) + lo;
    }
    }
}

static void track_mute(Track *t, Player *p, int how)
{
    if (how >= 2) {
        track_release(t, p, how == 3 ? 127 : -1);
        track_free_voices(t);
    }
    t->muted = how != 0;
}

static bool track_step(Track *t, Player *p, bool play) // one tick; false = the track has ended
{
    for (Voice *v = t->voices; v; v = v->next) {
        if (v->length > 0)
            v->length--;
        if (!v->auto_sweep && v->sweep_count < v->sweep_len)
            v->sweep_count++;
    }
    if (t->finish_wait) {
        if (t->voices)
            return true;
        t->finish_wait = 0;
    }
    if (t->wait > 0 && --t->wait > 0)
        return true;
    for (int guard = 0; t->wait == 0 && !t->finish_wait; guard++) {
        if (guard > 4096)
            return false; // runaway data
        bool run = true;
        int how = -1;
        u32 c = read1(t);
        if (c == 0xA2) { run = t->cmp; c = read1(t); }
        if (c == 0xA0) { how = RAND; c = read1(t); }
        if (c == 0xA1) { how = VAR; c = read1(t); }
        if (c < 0x80) {
            u32 velocity = read1(t);
            s32 length = argument(t, p, how < 0 ? VLV : how), key = (s32)c + t->transpose;
            if (!run)
                continue;
            key = key < 0 ? 0 : key > 127 ? 127 : key;
            if (!t->muted && play)
                track_note(t, p, key, velocity & 127, length <= 0 ? -1 : length);
            t->porta_key = key;
            if (t->note_wait) {
                t->wait = length;
                if (!length)
                    t->finish_wait = 1;
            }
            continue;
        }
        switch (c & 0xF0) {
        case 0x80: {
            s32 a = argument(t, p, how < 0 ? VLV : how);
            if (run && c == 0x80) t->wait = a;
            else if (run && c == 0x81 && a < 0x10000) t->program = a;
            break;
        }
        case 0x90:
            if (c == 0x93) {
                u32 n = read1(t), at = read3(t);
                Track *o = n < 16 ? track_of(p, n) : NULL;
                if (run && o && o != t) {
                    track_release(o, p, -1);
                    track_free_voices(o);
                    o->base = t->base;
                    o->cur = t->base + at;
                }
            } else if (c == 0x94 || c == 0x95) {
                u32 at = read3(t);
                if (!run || (c == 0x95 && t->depth >= 3))
                    break;
                if (c == 0x95)
                    t->stack[t->depth++] = t->cur;
                t->cur = t->base + at;
            }
            break;
        case 0xB0: {
            s16 *v = variable(p, read1(t));
            s32 a = (s16)argument(t, p, how < 0 ? S16 : how);
            if (!run || !v)
                break;
            switch (c) {
            case 0xB0: *v = a; break;
            case 0xB1: *v += a; break;
            case 0xB2: *v -= a; break;
            case 0xB3: *v *= a; break;
            case 0xB4: if (a) *v /= a; break;
            case 0xB5: *v = a >= 0 ? *v << (a & 31) : *v >> (-a & 31); break;
            case 0xB6: {
                s32 n = a < 0 ? -a : a, r = random16() * (n + 1) >> 16;
                *v = a < 0 ? -r : r;
                break;
            }
            case 0xB8: t->cmp = *v == a; break;
            case 0xB9: t->cmp = *v >= a; break;
            case 0xBA: t->cmp = *v > a; break;
            case 0xBB: t->cmp = *v <= a; break;
            case 0xBC: t->cmp = *v < a; break;
            case 0xBD: t->cmp = *v != a; break;
            }
            break;
        }
        case 0xC0:
        case 0xD0: {
            u32 a = argument(t, p, how < 0 ? U8 : how) & 255;
            if (!run)
                break;
            switch (c) {
            case 0xC0: t->pan = a - 64; break;
            case 0xC1: t->volume = a; break;
            case 0xC2: p->volume = a; break;
            case 0xC3: t->transpose = a; break;
            case 0xC4: t->bend = a; break;
            case 0xC5: t->bend_range = a; break;
            case 0xC6: t->prio = a; break;
            case 0xC7: t->note_wait = a; break;
            case 0xC8: t->tie = a; track_release(t, p, -1); track_free_voices(t); break;
            case 0xC9: t->porta_key = a + t->transpose; t->porta = 1; break;
            case 0xCA: t->mod.depth = a; break;
            case 0xCB: t->mod.speed = a; break;
            case 0xCC: t->mod.target = a; break;
            case 0xCD: t->mod.range = a; break;
            case 0xCE: t->porta = a; break;
            case 0xCF: t->porta_time = a; break;
            case 0xD0: t->attack = a; break;
            case 0xD1: t->decay = a; break;
            case 0xD2: t->sustain = a; break;
            case 0xD3: t->release = a; break;
            case 0xD4:
                if (t->depth < 3) {
                    t->stack[t->depth] = t->cur;
                    t->loops[t->depth++] = a;
                }
                break;
            case 0xD5: t->expression = a; break;
            case 0xD7: track_mute(t, p, a); break;
            }
            break;
        }
        case 0xE0: {
            s32 a = (s16)argument(t, p, how < 0 ? S16 : how);
            if (!run)
                break;
            if (c == 0xE0) t->mod.delay = a;
            else if (c == 0xE1) p->tempo = a;
            else if (c == 0xE3) t->sweep_pitch = a;
            break;
        }
        case 0xF0:
            if (!run)
                break;
            if (c == 0xFC && t->depth) {
                u8 *n = &t->loops[t->depth - 1];
                if (*n && --*n == 0)
                    t->depth--;
                else
                    t->cur = t->stack[t->depth - 1];
            } else if (c == 0xFD && t->depth)
                t->cur = t->stack[--t->depth];
            else if (c == 0xFF)
                return false;
            break;
        }
    }
    return true;
}

static bool player_tick(Player *p, bool play) // false = every track has ended
{
    bool any = false;
    for (int i = 0; i < 16; i++) {
        Track *t = track_of(p, i);
        if (!t || !t->cur)
            continue;
        if (track_step(t, p, play))
            any = true;
        else
            track_close(p, i);
    }
    return any;
}
static void player_count(Player *p, u32 n)
{
    if (work)
        *(u32 *)(work + 0x40 + p->id * 0x24) += n;
}
static void players_step(void)
{
    u32 mask = 0;
    for (int i = 0; i < 16; i++) {
        Player *p = &players[i];
        if (!p->active)
            continue;
        if (p->prepared) {
            if (!p->paused) {
                u32 n = 0, done = 0;
                while (p->tempo_count >= 240)
                    p->tempo_count -= 240, n++;
                for (; done < n; done++)
                    if (!player_tick(p, true)) {
                        player_stop(p);
                        break;
                    }
                player_count(p, done);
                p->tempo_count += p->tempo * p->tempo_ratio >> 8;
            }
            for (int k = 0; k < 16; k++) {
                Track *t = track_of(p, k);
                if (t)
                    track_update(t, p, true);
            }
        }
        if (p->active)
            mask |= 1u << i;
    }
    if (work)
        *(volatile u32 *)(work + 4) = mask;
}

static void seq_prepare(u32 n, u32 base, u32 offset, u32 bank)
{
    Player *p = &players[n & 15];
    if (p->active)
        player_stop(p);
    memset(p, 0, sizeof *p);
    memset(p->tracks, 255, sizeof p->tracks);
    p->id = n & 15;
    p->bank = bank;
    p->tempo = 120;
    p->tempo_ratio = 256;
    p->tempo_count = 240;
    p->volume = 127;
    p->prio = 64;
    if (work)
        *(u32 *)(work + 0x40 + p->id * 0x24) = 0;
    int first = track_new();
    if (first < 0)
        return;
    Track *t = &tracks[first];
    t->base = base;
    t->cur = base + offset;
    p->tracks[0] = first;
    if (in_ram(t->cur, 3) && RD8(t->cur) == 0xFE) {
        t->cur++;
        u32 mask = read2(t);
        for (int i = 1; i < 16; i++)
            if (mask >> i & 1) {
                int k = track_new();
                if (k < 0)
                    break;
                p->tracks[i] = k;
            }
    }
    p->active = 1;
    if (work)
        *(volatile u32 *)(work + 4) |= 1u << p->id;
}

// ------------------------------------------------------------- commands from the game
static struct { bool on; u8 id; u64 due; u32 period; } alarms[8]; // times in 1/16 samples
static u32 alarm_first[8];
#define LATE (8 * 16) // a DS needs about this long to pass an alarm on; sooner, and the block's last sample is overwritten unheard
static u64 now; // samples made so far
static volatile u32 alarm_ring[16], alarm_w, alarm_r;
static volatile u32 taken_at;
// Music streams from the game are a ring of three short blocks, refilled on each alarm. Go on only when the game has
// taken the last alarm and has had a moment to refill, or old sound (or silence) gets played.
bool snd_ready(void) { return alarm_r == alarm_w && (u32)plat_ticks() - taken_at > 50000; }
bool snd_alarm(u32 *message)
{
    if (alarm_r == alarm_w)
        return false;
    *message = alarm_ring[alarm_r & 15];
    taken_at = plat_ticks();
    __sync_synchronize();
    alarm_r++;
    return true;
}
static void field(void *at, u32 room, u32 offset, u32 value, u32 size)
{
    if (offset + size > room)
        return;
    if (size == 1) *((u8 *)at + offset) = value;
    else if (size == 2) *(u16 *)((u8 *)at + offset) = value;
    else if (size == 4) *(u32 *)((u8 *)at + offset) = value;
}
static void voice_kill(u32 mask, bool locked_too)
{
    for (int i = 0; i < 16; i++)
        if (mask >> i & 1 && (locked_too || !voices[i].locked)) {
            unlink_voice(&voices[i]);
            hw[i].on = false;
            voices[i].prio = voices[i].active = voices[i].start = 0;
        }
}
u32 snd_unknown;
struct SndStats snd_stats;

static void command(u32 id, const u32 *a)
{
    Player *p = &players[a[0] & 15];
    snd_stats.commands[id < 34 ? id : 34]++;
    switch (id) {
    case 0: seq_prepare(a[0], a[1], a[2], a[3]); p->prepared = 1; break;
    case 1: if (p->active) player_stop(p); if (work) *(volatile u32 *)(work + 4) &= ~(1u << (a[0] & 15)); break;
    case 2: seq_prepare(a[0], a[1], a[2], a[3]); break;
    case 3: p->prepared = 1; break;
    case 4:
        p->paused = a[1];
        for (int i = 0; a[1] && i < 16; i++)
            if (track_of(p, i)) {
                track_release(track_of(p, i), p, 127);
                track_free_voices(track_of(p, i));
            }
        break;
    case 5: {
        for (int i = 0; i < 16; i++)
            if (track_of(p, i)) {
                track_release(track_of(p, i), p, 127);
                track_free_voices(track_of(p, i));
            }
        u32 i = 0;
        for (; i < a[1] && i < 100000; i++)
            if (!player_tick(p, false)) {
                player_stop(p);
                break;
            }
        player_count(p, i);
        break;
    }
    case 6: field(p, sizeof *p, a[1], a[2], a[3]); break;
    case 7:
    case 8:
    case 9:
        for (int i = 0; i < 16; i++) {
            Track *t = a[1] >> i & 1 ? track_of(p, i) : NULL;
            if (!t)
                continue;
            if (id == 7)
                field(t, 0x3C, a[2], a[3], a[0] >> 24);
            else if (id == 8)
                track_mute(t, p, a[2]);
            else
                t->channel_mask = a[2], t->masked = 1;
        }
        break;
    case 10: if (work && a[1] < 16) *(s16 *)(work + 0x20 + (a[0] & 15) * 0x24 + a[1] * 2) = a[2]; break;
    case 11: if (work && a[0] < 16) *(s16 *)(work + 0x260 + a[0] * 2) = a[1]; break;
    case 12:
        for (int i = 0; i < 16; i++)
            if (a[0] >> i & 1)
                hw[i].on = hw[i].fmt >= 3 || hw[i].data;
        for (int i = 0; i < 8; i++)
            if (a[2] >> i & 1)
                alarms[i].on = true, alarms[i].due = now * 16 + alarm_first[i];
        break;
    case 13:
        for (int i = 0; i < 16; i++)
            if (a[0] >> i & 1)
                hw[i].on = false;
        for (int i = 0; i < 8; i++)
            if (a[2] >> i & 1)
                alarms[i].on = false;
        break;
    case 14: hw_pcm(a[0] & 15, a[1] & 0x7FFFFFF, a[3] >> 24 & 3, a[3] >> 26 & 3, a[3] & 0xFFFF, a[2] & 0x3FFFFF, a[2] >> 24 & 127, a[2] >> 22 & 3, a[0] >> 16, a[3] >> 16 & 127); break;
    case 15: hw_tone(a[0] & 15, 3, a[3], a[1] & 127, a[1] >> 8 & 3, a[2] >> 8 & 0xFFFF, a[2] & 127); break;
    case 16: hw_tone(a[0] & 15, 4, 0, a[1] & 127, a[1] >> 8 & 3, a[2] >> 8 & 0xFFFF, a[2] & 127); break;
    case 18:
        alarms[a[0] & 7].on = false;
        alarm_first[a[0] & 7] = a[1]; // bus / 64 = 16 per sample
        alarms[a[0] & 7].period = a[2];
        alarms[a[0] & 7].id = a[3];
        break;
    case 19: for (int i = 0; i < 16; i++) if (a[0] >> i & 1) hw_timer(i, a[1]); break;
    case 20: for (int i = 0; i < 16; i++) if (a[0] >> i & 1) hw_volume(i, a[1] & 127, a[2]); break;
    case 21: for (int i = 0; i < 16; i++) if (a[0] >> i & 1) hw[i].pan = a[1] & 127; break;
    case 23: master = a[0] & 127; break;
    case 26: voice_kill(a[0], false); for (int i = 0; i < 16; i++) if (a[0] >> i & 1) voices[i].locked = 1; break;
    case 27: for (int i = 0; i < 16; i++) if (a[0] >> i & 1) voices[i].locked = 0; break;
    case 28: voice_kill(a[0], false); break;
    case 29: work = in_ram(a[0], 0x280) || (a[0] >= 0x027E0000 && a[0] < 0x027FF000) ? a[0] : 0; break;
    case 30:
        for (int i = 0; i < 16; i++)
            for (int k = 0; players[i].active && k < 16; k++) {
                Track *t = track_of(&players[i], k);
                if (t && t->cur >= a[0] && t->cur <= a[1])
                    player_stop(&players[i]);
            }
        break;
    case 31: for (int i = 0; i < 16; i++) if (players[i].active && players[i].bank >= a[0] && players[i].bank <= a[1]) player_stop(&players[i]); break;
    case 32:
        for (int i = 0; i < 16; i++)
            if (hw[i].on && hw[i].fmt < 3 && hw[i].data >= a[0] && hw[i].data <= a[1])
                voice_kill(1u << i, true);
        break;
    default: snd_unknown |= id < 32 ? 1u << id : 1u << 31; // 17 capture, 22 surround, 24 pan, 25 outputs, 33 report
    }
}

static volatile u32 lists[16], lists_w, lists_r;
bool snd_message(u32 list) // a list of commands to run; it stays put until the count in the shared area goes up
{
    if (!list)
        return true;
    if (lists_w - lists_r >= 16)
        return false;
    lists[lists_w & 15] = list;
    __sync_synchronize();
    lists_w++;
    return true;
}

static void commands_run(void)
{
    while (lists_r != lists_w) {
        __sync_synchronize();
        u32 at = lists[lists_r & 15];
        for (int n = 0; at && n < 1024 && in_ram(at, 24); n++) {
            command(RD32(at + 4), (const u32 *)(at + 8));
            at = RD32(at);
        }
        __sync_synchronize();
        if (work)
            ++*(volatile u32 *)work;
        lists_r++;
    }
}

// Make n stereo samples at 32728.5 Hz (the DS bus clock / 1024).
void snd_render(s16 *out, u32 n)
{
    static u32 left; // samples until the next driver step, in 1/64ths; a step is 2728 * 64 bus cycles
    commands_run();
    while (n) {
        if (left < 64) {
            left += 2728 * 64 / 16;
            commands_run();
            players_step();
            voices_step();
        }
        u32 k = left / 64;
        k = k > n ? n : k > 256 ? 256 : k;
        for (int i = 0; i < 8; i++) // stop exactly at the next alarm
            if (alarms[i].on && alarms[i].due + LATE > now * 16 && alarms[i].due + LATE < (now + k) * 16)
                k = (alarms[i].due + LATE - now * 16 + 15) / 16;
        mix(out, k);
        out += k * 2;
        n -= k;
        left -= k * 64;
        now += k;
        for (int i = 0; i < 8; i++)
            while (alarms[i].on && now * 16 >= alarms[i].due + LATE) {
                if (alarm_w - alarm_r < 16) {
                    alarm_ring[alarm_w & 15] = i | alarms[i].id << 8;
                    __sync_synchronize(); // the game reads this on another processor core
                    alarm_w++;
                }
                if (alarms[i].period)
                    alarms[i].due += alarms[i].period;
                else
                    alarms[i].on = false;
            }
        if (work) {
            u32 m = 0;
            for (int i = 0; i < 16; i++)
                m |= (u32)hw[i].on << i;
            *(volatile u16 *)(work + 8) = m;
        }
    }
}

void snd_init(void)
{
    // 2^(1/768) and 10^(1/200) by repeated multiplication: no maths library here.
    double p = 65536, v = 1;
    for (int i = 0; i < 768; i++, p *= 1.000902943180574)
        pitches[i] = (u32)(p + 0.5);
    for (int i = 723; i >= 0; i--, v /= 1.0115794542598986) {
        s32 a = i - 723;
        double x = v * 127 * (a < -240 ? 16 : a < -120 ? 4 : a < -60 ? 2 : 1);
        volumes[i] = x > 127 ? 127 : (u32)(x + 0.5);
    }
    // squares: count how many tenths of a decibel down (i / 127)^2 is
    squares[0] = -723;
    for (int i = 1; i < 128; i++) {
        double want = (double)i / 127 * ((double)i / 127), y = 1;
        s32 a = 0;
        while (a > -722 && y * 0.99425994 > want) // 10^(-1/400): round to the nearest step
            y /= 1.0115794542598986, a--;
        squares[i] = a;
    }
    for (int i = 0; i < 16; i++)
        voices[i].id = players[i].id = i, memset(players[i].tracks, 255, 16);
}
const s16 *snd_squares(void) { return squares; }
