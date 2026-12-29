// Animal Crossing: Wild World port, 3DS side. Reads the user's own ROM from the SD card; contains no game code or data.
// This build boots the game and shows live counters. It does not draw the game yet.
#define _GNU_SOURCE
#include <3ds.h>
#include <dirent.h>
#include <malloc.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include "dspfirm.h"
#include "sound.h"
#include "video.h"

#define DIR_ "sdmc:/3ds/acww-port/"
#define ROM_SIZE 0x2000000u

// Ordinary memory takes everything except 28 MiB for graphics: the default split leaves too little for the ROM.
extern u32 __ctru_heap_size;
u32 __ctru_linear_heap_size = 28 << 20;

static const char *log_name = DIR_ "port.log";
static FILE *logf_;
static Handle proc;
static volatile u32 frames;
static LightEvent frame_event;
static jmp_buf leave;
static volatile bool want_exit, in_game, thread_stop;
static volatile u64 idle_ticks;
static volatile bool game_hold, game_parked, sound_hold; // HOME or closed lid: everything waits, see hold_all
static u64 paused_ticks; // the game's clock stands still meanwhile
static volatile bool video_on; // the screens belong to the game, not to the text console
static struct { u32 type, far; Regs r; } fault;

static struct { const char *text; u32 a, b; } notes[64];
static volatile u32 notes_w;
static u32 notes_r;

// While the game runs nothing may be written to the SD card: both freezes on the console began during a
// log write. Lines wait here and are saved when the game has stopped.
static char held[0x10000];
static u32 held_n;
static void log_flush(void)
{
    if (logf_ && held_n) {
        fwrite(held, 1, held_n, logf_);
        fclose(logf_); // reopen each time so the last line survives a crash
        logf_ = fopen(log_name, "a");
    }
    held_n = 0;
}

static void say(const char *fmt, ...)
{
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (!video_on)
        printf("%s\n", line);
    u32 n = strlen(line);
    if (held_n + n + 1 <= sizeof held) {
        memcpy(held + held_n, line, n);
        held[held_n + n] = '\n';
        held_n += n + 1;
    }
    if (!in_game)
        log_flush();
}

// ---- What the core asks of the platform ----
// With two cores: svc 94 makes every core of the 3DS stop and refresh, through one shared piece of the kernel that the system's own services use
// as well, and no lock of ours holds those back. Only core 0 ever runs the game's code, so refresh that core alone. Luma's svc 80 runs this
// function in the kernel's mode, on the core that calls it. It touches nothing but this core's caches.
static void __attribute__((naked, noinline, target("arm"))) refresh_core(void)
{
    __asm__ volatile(
        "mrs r3, cpsr\n"
        "cpsid i\n"
        "mov r0, #0\n"
        "mcr p15, 0, r0, c7, c10, 0\n" // write back the data cache
        "mcr p15, 0, r0, c7, c10, 4\n" // and wait for it
        "mcr p15, 0, r0, c7, c5, 0\n"  // empty the instruction cache
        "mcr p15, 0, r0, c7, c5, 6\n"  // and the remembered branches
        "mcr p15, 0, r0, c7, c10, 4\n"
        "mcr p15, 0, r0, c7, c5, 4\n"  // and what was already fetched
        "msr cpsr_c, r3\n"
        "bx lr\n");
}
static void refresh(void)
{
    register void (*f)(void) __asm__("r0") = refresh_core;
    __asm__ volatile("svc 0x80" : "+r"(f) : : "r1", "r2", "r3", "r12", "lr", "cc", "memory");
}
void plat_sync_icache(void)
{
    if (spare_on) {
        refresh();
        return;
    }
    cache_begin();
    svcFlushProcessDataCache(proc, RAM_AT, RAM_SIZE);
    register u32 r0 __asm__("r0");
    __asm__ volatile("svc 0x94" : "=r"(r0) : : "r1", "r2", "r3", "r12", "lr", "cc", "memory");
    (void)r0;
    cache_end();
}
void plat_sync_code(u32 a, u32 b)
{
    if (spare_on) {
        refresh();
        return;
    }
    cache_begin();
    svcFlushProcessDataCache(proc, a & ~31u, 96);
    svcFlushProcessDataCache(proc, b & ~31u, 96);
    // Never svc 93 (a range): every core does it with this address, in whatever process it is running, and the 3DS crashes (dump 19).
    register u32 r0 __asm__("r0");
    __asm__ volatile("svc 0x94" : "=r"(r0) : : "r1", "r2", "r3", "r12", "lr", "cc", "memory");
    (void)r0;
    cache_end();
}
void plat_scene_done(void);
void call_on(void (*f)(void *), void *arg);
static void draw(void *s) { video_draw(s); }
void plat_scene(struct Scene *s)
{
    if (video_on)
        call_on(draw, s);
    plat_scene_done();
}
static void text_screen(void)
{
    if (!gspHasGpuRight()) // closed from the HOME Menu: the screens are not ours, and waiting for them never ends
        return;
    video_on = false;
    gfxSetDoubleBuffering(GFX_TOP, false);
    consoleInit(GFX_TOP, NULL);
}
static void park(void) // the game's thread stops here while the HOME Menu is up
{
    if (!game_hold)
        return;
    game_parked = true;
    while (game_hold)
        svcSleepThread(4000000);
    game_parked = false;
}
void plat_check(void)
{
    park();
    if (want_exit && in_game)
        longjmp(leave, 1);
}
u32 plat_frames(void) { return frames; }
u64 plat_ticks(void) { return (svcGetSystemTick() - paused_ticks) >> 3; } // 268 MHz / 8 = the DS bus clock
void plat_wait(void)
{
    park();
    if (want_exit)
        longjmp(leave, 1);
    u64 t = svcGetSystemTick();
    LightEvent_Wait(&frame_event);
    idle_ticks += svcGetSystemTick() - t;
}
void plat_log(const char *text, u32 a, u32 b) // called from the game's side: only queue it
{
    u32 i = notes_w;
    if (i - notes_r < 64) {
        notes[i & 63].text = text;
        notes[i & 63].a = a;
        notes[i & 63].b = b;
        notes_w = i + 1;
    }
}
static struct tm start_tm;
static u64 start_ms;
void plat_clock(u8 bcd[8])
{
    // Worked out from the time at start-up: no C library calls from inside the game.
    u32 s = (u32)((osGetTime() - start_ms) / 1000) + start_tm.tm_sec + 60 * start_tm.tm_min + 3600 * start_tm.tm_hour;
    u32 days = s / 86400, y = start_tm.tm_year - 100, m = start_tm.tm_mon, d = start_tm.tm_mday + days;
    s %= 86400;
    static const u8 len[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    for (;;) {
        u32 n = len[m] + (m == 1 && y % 4 == 0);
        if (d <= n)
            break;
        d -= n;
        if (++m == 12) {
            m = 0;
            y++;
        }
    }
    u32 v[8] = {y, m + 1, d, (start_tm.tm_wday + days) % 7, s / 3600, s / 60 % 60, s % 60, 0};
    for (int i = 0; i < 8; i++)
        bcd[i] = v[i] / 10 << 4 | v[i] % 10;
    if (v[4] >= 12)
        bcd[4] |= 0x40; // the clock chip's afternoon flag
}

// ---- Fault handling: runs on the game's thread, on its own stack ----
void trap_entry(ERRF_ExceptionInfo *info, CpuRegisters *regs);
void plat_trap(ERRF_ExceptionInfo *info, Regs *r)
{
    core_step = 1;
    if (want_exit && in_game)
        longjmp(leave, 1);
    if (info->type == ERRF_EXCEPTION_DATA_ABORT && core_trap(info->far, r)) {
        core_step = 20;
        return;
    }
    fault.type = info->type;
    fault.far = info->far;
    fault.r = *r;
    longjmp(leave, 2);
}
static u8 trap_stack[0x8000] __attribute__((aligned(8)));

// Runs below the game's priority: it only gets time if the game's thread is not running at all.
static volatile u32 spare;
static volatile bool spare_stop;
static void spare_thread(void *arg)
{
    (void)arg;
    while (!spare_stop)
        spare++;
}

// The game has touched no hardware for two seconds. Only reads memory, so it is safe while the game runs.
static void stuck_report(void)
{
    video_stop();
    text_screen();
    say("STUCK: last access %08lx, mask %lx", core_stats.last_pc, core_mask);
    say("irq pending %lx enabled %lx master %lx", core_irq_state(0), core_irq_state(1), core_irq_state(2));
    MemInfo mi = {0};
    PageInfo pi = {0};
    svcQueryMemory(&mi, &pi, 0x04000000);
    say("DS registers: at %08lx size %lx state %lu perm %lu", mi.base_addr, mi.size, mi.state, mi.perm);
    const Regs *r = core_regs;
    say("step %lu, caught by the system %lu", core_step, core_stats.slow);
    if (r) {
        say("pc %08lx sp %08lx lr %08lx", r->pc, r->sp, r->lr);
        for (int i = 0; i < 12; i += 4)
            say("r%d %08lx %08lx %08lx %08lx", i, r->r[i], r->r[i + 1], r->r[i + 2], r->r[i + 3]);
    }
    Thread t = threadCreate(spare_thread, NULL, 0x1000, 0x3F, -2, false);
    if (t) {
        svcSleepThread(300000000);
        u32 n = spare;
        spare_stop = true;
        say("game thread %s (%lu)", n ? "NOT RUNNING" : "spinning", n);
    }
    // Return addresses on the interrupt stack, then on the main stack.
    for (int stack = 0; stack < 2; stack++)
    for (int lines = 0, n = 0; lines < 2 && n < 0x300; lines++) {
        static const u32 *w;
        if (!n)
            w = (const u32 *)(stack ? 0x027E2F78 : 0x027E3F7C);
        u32 v[4] = {0};
        for (int k = 0; k < 4 && n < 0x300; n++) {
            u32 x = *--w;
            if ((x - RAM_AT < 0x2A4000 && x > RAM_AT + 0x100) || x - 0x100000 < 0x10000)
                v[k++] = x;
        }
        say("stk%d %08lx %08lx %08lx %08lx", stack, v[0], v[1], v[2], v[3]);
    }
}

// ---- Saving ----
// The game's thread waits while the second thread writes, so the two never use the system at once.
#define SAV DIR_ "acww.sav"
static LightEvent save_done;
static volatile bool save_wanted;
static bool save_read(const char *name)
{
    FILE *f = fopen(name, "rb");
    if (!f)
        return false;
    bool ok = fread(core_save, 1, sizeof core_save, f) == sizeof core_save;
    if (ok) // the tool chest comes after it; files from before build 29 end here
        core_chest_load(fread(&core_chest_saved, 1, sizeof core_chest_saved, f) == sizeof core_chest_saved);
    fclose(f);
    if (ok)
        say("save: %s", name);
    return ok;
}
static void save_load(void)
{
    // .new is only there when the last write was cut off; it is used only if there is no proper save beside it.
    if (save_read(SAV) || save_read(SAV ".new") || save_read(SAV ".bak"))
        return;
    memset(core_save, 0xFF, sizeof core_save); // a blank save chip
    core_chest_load(false);
    say("no save yet: starting a new town");
}
static void save_store(void)
{
    FILE *f = fopen(SAV ".new", "wb");
    bool ok = f && fwrite(core_save, 1, sizeof core_save, f) == sizeof core_save &&
              fwrite(&core_chest_saved, 1, sizeof core_chest_saved, f) == sizeof core_chest_saved;
    if (f && fclose(f))
        ok = false;
    if (ok) {
        remove(SAV ".bak");
        rename(SAV, SAV ".bak");
        ok = !rename(SAV ".new", SAV);
    }
    say(ok ? "saved to the SD card" : "FAIL saving to the SD card");
}
void plat_save(void)
{
    save_wanted = true;
    LightEvent_Wait(&save_done);
}

// ---- Sound: a thread of its own keeps the buffers filled, a small step at a time ----
#define SND_BUF 256
#define SND_N 8 // 63 ms in all: enough to sit out a picture being drawn
#define SND_STEP 64
static LightEvent sound_event;
static volatile bool sound_stop;
static bool sound_out; // false: no DSP program on the SD card; the driver still runs, because the game waits for it
static void sound_ready(void *arg)
{
    (void)arg;
    LightEvent_Signal(&sound_event);
}
static void sound_step(s16 *out)
{
    for (int ms = 0; (sound_hold || (!snd_ready() && ms < 20)) && !sound_stop; ms++) { // the game is refilling its music
        if (sound_hold) { // the music waits with the game
            svcSleepThread(10000000);
            ms = -1;
            continue;
        }
        core_kick = 1;
        LightEvent_Signal(&frame_event);
        svcSleepThread(1000000);
    }
    snd_render(out, SND_STEP);
}
static void sound_thread(void *arg)
{
    static ndspWaveBuf buf[SND_N];
    s16 *mem = arg;
    for (int i = 0; sound_out && i < SND_N; i++)
        buf[i].data_pcm16 = mem + i * SND_BUF * 2, buf[i].nsamples = SND_BUF;
    u64 due = svcGetSystemTick();
    for (int i = 0; !sound_stop;) {
        if (!sound_out) { // nothing to wait for but the clock
            sound_step(mem);
            due += SND_STEP * 8192;
            s64 left = due - svcGetSystemTick();
            if (left > 0)
                svcSleepThread(left * 1000 / 268);
            else if (left < -26800000)
                due = svcGetSystemTick();
            continue;
        }
        while (buf[i].status != NDSP_WBUF_FREE && buf[i].status != NDSP_WBUF_DONE && !sound_stop)
            LightEvent_Wait(&sound_event);
        for (int at = 0; at < SND_BUF && !sound_stop; at += SND_STEP)
            sound_step(buf[i].data_pcm16 + at * 2);
        cache_begin();
        DSP_FlushDataCache(buf[i].data_pcm16, SND_BUF * 4);
        cache_end();
        ndspChnWaveBufAdd(0, &buf[i]);
        i = (i + 1) % SND_N;
    }
}
static Thread sound_start(s32 prio)
{
    s16 *mem = linearAlloc(SND_N * SND_BUF * 4);
    if (!mem)
        return NULL;
    memset(mem, 0, SND_N * SND_BUF * 4);
    LightEvent_Init(&sound_event, RESET_ONESHOT);
    int firm = dsp_firmware();
    if (firm)
        say(firm > 0 ? "Sound set up from this 3DS's own Home Menu" : "Could not get the sound firmware from the Home Menu");
    Result r = ndspInit();
    sound_out = R_SUCCEEDED(r);
    if (sound_out) {
        ndspSetOutputMode(NDSP_OUTPUT_STEREO);
        ndspChnSetInterp(0, NDSP_INTERP_LINEAR);
        ndspChnSetRate(0, SND_RATE);
        ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
        ndspSetCallback(sound_ready, NULL);
    } else
        say("NO SOUND (%08lx): %s", r, firm < 0 ? "/3ds/dspfirm.cdc is missing. Run the DSP1 app once" : "the sound chip did not start");
    int core;
    Thread t = spare_core(sound_thread, mem, 0x4000, prio - 3, &core);
    say("processor cores: game 0, sound %d, drawing %d", core, video_core);
    return t;
}

// ---- HOME button and closed lid ----
// All from the second thread, inside aptMainLoop: the game, then its music, then the drawing. citro3d's own hook comes after ours and waits
// for the graphics chip; ndsp puts the sound chip to sleep itself. Going on is not done from the hook, where citro3d is not ready yet.
static bool all_held;
static u64 held_at;
static void save_if_asked(void)
{
    if (save_wanted) {
        save_store();
        save_wanted = false;
        LightEvent_Signal(&save_done);
    }
}
static void apt_hook(APT_HookType what, void *arg)
{
    (void)arg;
    if ((what != APTHOOK_ONSUSPEND && what != APTHOOK_ONSLEEP) || all_held)
        return;
    u64 t = svcGetSystemTick();
    all_held = game_hold = true;
    for (int i = 0; i < 2000 && in_game && !game_parked; i++) {
        save_if_asked(); // it may be waiting for this
        LightEvent_Signal(&frame_event);
        svcSleepThread(1000000);
    }
    held_at = svcGetSystemTick();
    sound_hold = true;
    bool drawn = video_hold();
    say("%s: game %s, drawing %s, %lu ms", what == APTHOOK_ONSLEEP ? "lid closed" : "HOME", game_parked ? "waits" : "DID NOT STOP", drawn ? "waits" : "DID NOT STOP",
        (u32)((svcGetSystemTick() - t) / 268111));
    if (game_parked)
        log_flush();
}
static void go_on(void)
{
    if (!all_held)
        return;
    u64 t = svcGetSystemTick() - held_at;
    say("back after %lu s", (u32)(t / SYSCLOCK_ARM11));
    paused_ticks += t;
    video_go();
    sound_hold = false;
    game_hold = false;
    for (int i = 0; i < 100 && game_parked; i++)
        svcSleepThread(1000000);
    all_held = false;
}

// ---- Second thread: counts frames, reads the exit buttons, shows progress ----
static void frame_thread(void *arg)
{
    (void)arg;
    struct Stats old = core_stats;
    u64 old_idle = 0;
    struct VideoStats old_v = {0};
    u32 asked = 0, quiet = 0, last_traps = 0;
    while (!thread_stop) {
        gspWaitForVBlank();
        frames++;
        core_kick = 1;
        LightEvent_Signal(&frame_event);
        save_if_asked();
        if (!in_game)
            continue;
        bool stay = aptMainLoop(); // in here for as long as the HOME Menu is up or the lid is closed
        if (!stay) { // closed there, or the 3DS is being switched off: only the game goes on, to leave; drawing and sound just end
            want_exit = true;
            game_hold = false;
            for (int i = 0; i < 500 && in_game; i++) {
                save_if_asked();
                LightEvent_Signal(&frame_event);
                svcSleepThread(10000000);
            }
            if (in_game)
                svcExitProcess();
            break;
        }
        go_on();
        if (core_stats.traps != last_traps) {
            last_traps = core_stats.traps;
            quiet = 0;
        } else if (++quiet == 120) {
            stuck_report();
            log_flush();
        }
        hidScanInput();
        u32 held = hidKeysHeld();
        touchPosition tp;
        hidTouchRead(&tp);
        core_touch = held & KEY_TOUCH ? tp.px * 256 / 320 | (tp.py * 192 / 240) << 8 | 1u << 31 : 0;
        // The 3DS numbers its first twelve buttons as the DS does. The Circle Pad counts as the +Control Pad;
        // the real one goes along in bits 16-19, for ui_touch to decide.
        circlePosition pad;
        hidCircleRead(&pad);
        core_stick[0] = pad.dx;
        core_stick[1] = pad.dy;
        core_buttons = (held & 0xF0F) | (held >> 4 & 15) << 16 | (held & KEY_CSTICK_UP ? 1 << 14 : 0) | (held & KEY_CSTICK_DOWN ? 1 << 15 : 0) |
                       (held & KEY_CSTICK_LEFT ? 1 << 12 : 0) | (held & KEY_CSTICK_RIGHT ? 1 << 13 : 0);
        int ax = abs(pad.dx), ay = abs(pad.dy);
        if (ax * ax + ay * ay > 30 * 30) { // also a direction pad: the nearest of eight directions
            if (ax * 5 > ay * 2) core_buttons |= pad.dx > 0 ? KEY_DRIGHT : KEY_DLEFT;
            if (ay * 5 > ax * 2) core_buttons |= pad.dy > 0 ? KEY_DUP : KEY_DDOWN;
        }
        if ((held & (KEY_START | KEY_SELECT)) == (KEY_START | KEY_SELECT))
            want_exit = true;
        if (want_exit && asked++ > 180) { // the game never gave control back
            say("stuck at %08lx, closing", core_stats.last_pc);
            log_flush();
            svcExitProcess();
        }
        while (notes_r != notes_w) {
            u32 i = notes_r & 63;
            say("note: %s %lx %lx", notes[i].text, notes[i].a, notes[i].b);
            notes_r++;
        }
        if (frames % 60 == 0 && quiet < 60) { // when stuck, leave the report on screen
            struct Stats s = core_stats;
            u64 idle = idle_ticks;
            u32 busy = 100 - (u32)((idle - old_idle) * 100 / SYSCLOCK_ARM11);
            say("%lus draw %lu 3D %lu hw %lu sys %lu cpu %lu%%", frames / 60, s.swaps - old.swaps,
                (s.gx_words - old.gx_words) / (s.swaps != old.swaps ? s.swaps - old.swaps : 1),
                s.traps - old.traps, s.slow - old.slow, busy > 100 ? 100 : busy);
            struct VideoStats v = video_stats;
            u32 n = v.frames != old_v.frames ? v.frames - old_v.frames : 1;
            say("   per picture: wait %lu us, 2D %lu us, 3D %lu us; textures converted %lu; held %lu", (u32)((v.wait - old_v.wait) / n / 268),
                (u32)((v.layers - old_v.layers) / n / 268), (u32)((v.scene - old_v.scene) / n / 268), v.converted - old_v.converted, v.held - old_v.held);
            u32 m = v.painted != old_v.painted ? v.painted - old_v.painted : 1;
            say("   shown %lu per second, %lu us each, new ones %lu us more (2D %lu); late %lu; every %lu", v.painted - old_v.painted, (u32)((v.paint - old_v.paint) / m / 268),
                (u32)((v.ready - old_v.ready) / n / 268), (u32)((v.big - old_v.big) / n / 268), v.late - old_v.late, *(volatile u32 *)0x020DC520);
            say("   refreshes missed %lu; shown after %lu.%lu, slowest ready after %lu; longest drawing %lu us, chip %lu us", v.missed - old_v.missed,
                (v.lead - old_v.lead) / n, (v.lead - old_v.lead) * 10 / n % 10, v.slowest, v.longest, v.chip);
            video_stats.slowest = video_stats.longest = video_stats.chip = 0;
            old_v = v;
            old = s;
            old_idle = idle;
        }
    }
}

// ---- Finding and loading the ROM ----
static char path_[1024];
static FILE *search(int depth)
{
    size_t base = strlen(path_);
    FILE *rom = NULL;
    DIR *d = opendir(path_);
    if (!d)
        return NULL;
    for (struct dirent *e; !rom && (e = readdir(d));) {
        size_t n = strlen(e->d_name);
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || base + n + 2 > sizeof path_)
            continue;
        memcpy(path_ + base, e->d_name, n + 1);
        if (e->d_type == DT_DIR) {
            if (depth < 10 && strcasecmp(e->d_name, "Nintendo 3DS")) {
                strcpy(path_ + base + n, "/");
                rom = search(depth + 1);
            }
        } else if (n > 4 && !strcasecmp(e->d_name + n - 4, ".nds")) {
            u8 h[0x20];
            FILE *f = fopen(path_, "rb");
            if (f && fread(h, 1, sizeof h, f) == sizeof h && !memcmp(h + 12, "ADME", 4) && h[0x1E] == 1) {
                say("ROM: %.90s", path_);
                rom = f;
            } else if (f) {
                fclose(f);
            }
        }
        path_[base] = 0;
    }
    closedir(d);
    return rom;
}

static bool load_rom(void)
{
    static const char *const first[] = {"romfs:/acww.nds", DIR_ "acww.nds", "sdmc:/3ds/ACWW-3DS/rom/acww.nds"};
    bool inside = R_SUCCEEDED(romfsInit()); // the HOME Menu version can carry the ROM itself
    FILE *f = NULL;
    for (u32 i = inside ? 0 : 1; i < 3 && !f; i++)
        if ((f = fopen(first[i], "rb")))
            say("ROM: %s", first[i]);
    if (!f) {
        say("searching the SD card for the ROM...");
        strcpy(path_, "sdmc:/");
        f = search(0);
    }
    u8 *rom = f ? malloc(ROM_SIZE) : NULL;
    bool ok = false;
    if (!f) {
        say("FAIL no USA Rev 1 ROM found");
    } else if (!rom) {
        say("FAIL not enough memory for the ROM");
    } else {
        say("reading the ROM...");
        setvbuf(f, NULL, _IONBF, 0);
        rewind(f);
        ok = true;
        for (u32 at = 0; ok && at < ROM_SIZE; at += 0x100000)
            ok = fread(rom + at, 1, 0x100000, f) == 0x100000;
        if (!ok)
            say("FAIL reading the ROM");
    }
    if (f)
        fclose(f);
    if (inside)
        romfsExit();
    core_rom = rom;
    return ok;
}

static struct { u32 at, size; void *mem; bool ok; } regions[] = {
    {RAM_AT, RAM_SIZE, 0, 0}, {STUB_AT, STUB_SIZE, 0, 0}, {DTCM_AT, DTCM_SIZE, 0, 0}, {PAL_AT, 0x1000, 0, 0}, {OAM_AT, 0x1000, 0, 0},
    {0x06000000, 0x80000, 0, 0}, {0x06200000, 0x20000, 0, 0}, {0x06400000, 0x40000, 0, 0},
    {0x06600000, 0x20000, 0, 0}, {0x06800000, 0xA4000, 0, 0},
};
#define N_REGIONS (sizeof regions / sizeof *regions)

static bool map_all(void)
{
    if (R_FAILED(svcDuplicateHandle(&proc, CUR_PROCESS_HANDLE)))
        return false;
    for (u32 i = 0; i < N_REGIONS; i++) {
        void *m = regions[i].mem = memalign(0x1000, regions[i].size);
        if (!m) {
            say("FAIL out of memory for %08lx", regions[i].at);
            return false;
        }
        memset(m, 0, regions[i].size);
        Result r = svcControlProcessMemory(proc, regions[i].at, (u32)m, regions[i].size, MEMOP_MAP, MEMPERM_READWRITE);
        if (R_FAILED(r)) {
            say("FAIL mapping %08lx: %08lx", regions[i].at, r);
            return false;
        }
        regions[i].ok = true;
    }
    Result r = svcControlProcessMemory(proc, RAM_AT, 0, RAM_SIZE, MEMOP_PROT, MEMPERM_READWRITE | MEMPERM_EXECUTE);
    if (R_SUCCEEDED(r))
        r = svcControlProcessMemory(proc, STUB_AT, 0, STUB_SIZE, MEMOP_PROT, MEMPERM_READWRITE | MEMPERM_EXECUTE);
    if (R_FAILED(r))
        say("FAIL making memory runnable: %08lx", r);
    return R_SUCCEEDED(r);
}

int main(void)
{
    gfxInitDefault();
    consoleInit(GFX_TOP, NULL);
    osSetSpeedupEnable(true);
    aptSetHomeAllowed(false); // until the game runs: nothing answers before that
    aptSetSleepAllowed(false);
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/acww-port", 0777);
    APT_CheckNew3DS(&spare_on);
    for (int i = 0; i < 45 && spare_on; i++) { // build 19 looked once, right away, and missed it
        gspWaitForVBlank();
        hidScanInput();
        spare_on = !(hidKeysHeld() & KEY_L);
    }
    // One log for each way of starting; the one before is kept beside it.
    log_name = spare_on ? DIR_ "port.log" : DIR_ "port1.log";
    const char *old = spare_on ? DIR_ "port-old.log" : DIR_ "port1-old.log";
    remove(old);
    rename(log_name, old);
    logf_ = fopen(log_name, "w");
    say("Wild World port, build 35");
    LightLock_Init(&cache_lock);
    say(spare_on ? "Two processor cores (hold L at the start for one)" : "One processor core");
    say(envIsHomebrew() ? "Started from the Homebrew Launcher" : "Started from the HOME Menu");
    say("Your town is saved in /3ds/acww-port/acww.sav");

    save_load();
    LightEvent_Init(&save_done, RESET_ONESHOT);
    time_t now = time(NULL);
    start_tm = *gmtime(&now); // the 3DS keeps local time in this clock
    start_ms = osGetTime();
    LightEvent_Init(&frame_event, RESET_ONESHOT);

    Thread thread = NULL;
    volatile int why = -1;
    say("memory: %lu MiB ordinary, %lu MiB graphics", __ctru_heap_size >> 20, __ctru_linear_heap_size >> 20);
    if (map_all() && load_rom()) {
        if (!core_load()) {
            say("FAIL unpacking the game");
        } else if (video_on = true, !video_init()) { // from here the console's screen memory is gone
            text_screen();
            say("FAIL starting the graphics chip");
        } else {
            s32 prio = 0x30;
            svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
            thread = threadCreate(frame_thread, NULL, 0x4000, prio - 2, -2, false);
            static Thread sound; // static: it has to survive the longjmp
            sound = sound_start(prio);
            if (!thread) {
                video_exit();
                text_screen();
                say("FAIL starting the frame thread");
            } else {
                say("starting the game (START+SELECT to quit)");
                threadOnException((ExceptionHandler)trap_entry, trap_stack + sizeof trap_stack, WRITE_DATA_TO_HANDLER_STACK);
                static aptHookCookie hook;
                aptHook(&hook, apt_hook, NULL); // after video_init: the last one in is called first
                why = setjmp(leave);
                if (!why) {
                    // libctru hears the HOME button on this core at priority 31 (hex): the game has to let it through.
                    svcSetThreadPriority(CUR_THREAD_HANDLE, 0x32);
                    in_game = true;
                    aptSetHomeAllowed(true);
                    aptSetSleepAllowed(true);
                    core_run();
                }
                in_game = false;
                svcSetThreadPriority(CUR_THREAD_HANDLE, 0x30);
                if (video_on) {
                    if (gspHasGpuRight())
                        gspWaitForVBlank();
                    video_exit();
                    text_screen();
                }
                if (core_save_dirty) // left right after saving
                    save_store();
                thread_stop = true;
                threadJoin(thread, U64_MAX);
                threadFree(thread);
                aptUnhook(&hook);
                sound_stop = true;
                if (sound) {
                    LightEvent_Signal(&sound_event);
                    threadJoin(sound, U64_MAX);
                    threadFree(sound);
                }
                if (sound_out)
                    ndspExit();
            }
        }
    }
    if (why == 2) {
        say("STOPPED fault %lu address %08lx", fault.type, fault.far);
        say("pc %08lx lr %08lx sp %08lx cpsr %08lx", fault.r.pc, fault.r.lr, fault.r.sp, fault.r.cpsr);
        for (int i = 0; i < 12; i += 4)
            say("r%d %08lx %08lx %08lx %08lx", i, fault.r.r[i], fault.r.r[i + 1], fault.r.r[i + 2], fault.r.r[i + 3]);
        // The code around the caller and the top of the stack, where those addresses are really mapped.
        u32 at[2] = {(fault.r.lr & ~3u) - 16, fault.r.sp & ~3u};
        for (int k = 0; k < 2; k++) {
            bool ok = (at[k] >= RAM_AT && at[k] + 64 <= RAM_AT + RAM_SIZE) || (at[k] >= DTCM_AT && at[k] + 64 <= DTCM_AT + DTCM_SIZE);
            for (int i = 0; ok && i < (k ? 16 : 8); i += 4) {
                const u32 *w = (const u32 *)at[k] + i;
                say("%s %08lx %08lx %08lx %08lx", k ? "stk" : "lr ", w[0], w[1], w[2], w[3]);
            }
        }
    }
    say("frames %lu drawn %lu caught %lu (system %lu) interrupts %lu", frames, core_stats.swaps, core_stats.traps, core_stats.slow, core_stats.irqs);
            for (u32 i = 0; i < core_stats.slow && i < N_CAUGHT; i++)
                say("caught at %08lx: %08lx, %08lx", core_caught[i].pc, core_caught[i].op, core_caught[i].far);
    if (why != 1) // left with START+SELECT: straight back to where the game was started from
        say("Press START to exit");
    while (why != 1 && aptMainLoop()) {
        gspWaitForVBlank();
        hidScanInput();
        if (hidKeysDown() & KEY_START)
            break;
    }
    for (u32 i = 0; i < N_REGIONS; i++)
        if (regions[i].ok)
            svcControlProcessMemory(proc, regions[i].at, (u32)regions[i].mem, regions[i].size, MEMOP_UNMAP, 0);
    if (proc)
        svcCloseHandle(proc);
    if (logf_)
        fclose(logf_);
    gfxExit();
    return 0;
}
