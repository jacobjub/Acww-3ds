// Stage 1: can the DS game's own ARM9 code run natively in a 3DS process?
// Reads the user's ROM (USA Rev 1 only): any name, anywhere on the SD card.
// Contains no game code or data. Results go to sdmc:/3ds/acww-port/stage1.log.
#define _GNU_SOURCE // strcasestr
#include <3ds.h>
#include <dirent.h>
#include <errno.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define DIR_ "sdmc:/3ds/acww-port/"
#define MAP_BASE 0x01FF8000u // ITCM block, directly below DS main RAM
#define MAP_END 0x02400000u  // end of DS main RAM (4 MiB)
#define MAP_SIZE (MAP_END - MAP_BASE)
#define ARM9_BASE 0x02000000u
#define PARAMS_OFF 0xB48u // module params for USA Rev 1

// SVC 0x94, not wrapped by libctru. Homebrew Launcher apps may call it under Luma3DS.
static void __attribute__((noinline)) invalidate_icache(void)
{
    register u32 r0 __asm__("r0");
    __asm__ volatile("svc 0x94" : "=r"(r0) : : "r1", "r2", "r3", "r12", "lr", "cc", "memory");
    (void)r0;
}

static FILE *logf_;

static void say(const char *fmt, ...)
{
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    printf("%s\n", line);
    if (logf_) {
        // Reopen each time so the last line survives a crash.
        fprintf(logf_, "%s\n", line);
        fclose(logf_);
        logf_ = fopen(DIR_ "stage1.log", "a");
    }
    gfxFlushBuffers();
    gspWaitForVBlank();
}

static u32 rd32(const u8 *p)
{
    u32 v;
    memcpy(&v, p, 4);
    return v;
}

// Nintendo backwards LZ, in place. buf must have room for the output.
static u32 blz(u8 *buf, u32 len, u32 cap)
{
    u32 info = rd32(buf + len - 8), extra = rd32(buf + len - 4);
    u32 hdr = info >> 24, clen = info & 0xFFFFFF;
    if (!extra || hdr < 8 || hdr > 11 || clen > len || clen < hdr || len + extra > cap)
        return 0;
    u32 src = len - hdr, dst = len + extra, stop = len - clen;
    while (src > stop) {
        u8 flags = buf[--src];
        for (int bit = 7; bit >= 0 && src > stop; bit--) {
            if (flags >> bit & 1) {
                if (src < stop + 2)
                    return 0;
                src -= 2;
                u32 v = buf[src + 1] << 8 | buf[src];
                u32 disp = (v & 0xFFF) + 3, n = (v >> 12) + 3;
                if (dst < n || dst + disp > len + extra)
                    return 0;
                while (n--) {
                    dst--;
                    buf[dst] = buf[dst + disp];
                }
            } else {
                if (!dst)
                    return 0;
                buf[--dst] = buf[--src];
            }
        }
    }
    return len + extra;
}

static bool in_map(u32 addr, u32 size)
{
    return addr >= MAP_BASE && addr <= MAP_END && size <= MAP_END - addr;
}

static char path_[1024]; // shared by the whole search
static u32 dirs_seen, files_seen, shown;

static bool has_ext(const char *name, const char *ext)
{
    size_t n = strlen(name), e = strlen(ext);
    return n >= e && !strcasecmp(name + n - e, ext);
}

// Search the folder in path_ (ends with '/') and everything below it for the
// ROM, whatever it is called. Shows near misses so a wrong file is visible.
static FILE *search(int depth)
{
    size_t base = strlen(path_);
    FILE *rom = NULL;
    DIR *d = opendir(path_);
    if (!d) {
        say("note: cannot read %.60s (error %d)", path_, errno);
        return NULL;
    }
    dirs_seen++;
    for (struct dirent *e; !rom && (e = readdir(d));) {
        size_t n = strlen(e->d_name);
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || base + n + 2 > sizeof path_)
            continue;
        memcpy(path_ + base, e->d_name, n + 1);
        if (e->d_type == DT_DIR) {
            // Installed 3DS titles live here: thousands of files, never a ROM.
            if (depth < 10 && strcasecmp(e->d_name, "Nintendo 3DS")) {
                strcpy(path_ + base + n, "/");
                rom = search(depth + 1);
            }
        } else {
            files_seen++;
            bool nds = has_ext(e->d_name, ".nds");
            if (nds || has_ext(e->d_name, ".zip") || has_ext(e->d_name, ".7z")
                || has_ext(e->d_name, ".rar") || strcasestr(e->d_name, "acww")) {
                u8 h[0x20] = {0};
                FILE *f = fopen(path_, "rb");
                size_t got = f ? fread(h, 1, sizeof h, f) : 0;
                if (got == sizeof h && !memcmp(h + 12, "ADME", 4) && h[0x1E] == 1) {
                    say("ROM: %.90s", path_);
                    rewind(f);
                    rom = f;
                } else {
                    if (shown++ < 12) {
                        if (!f)
                            say("- %.70s: cannot open (%d)", path_, errno);
                        else if (nds && got == sizeof h)
                            say("- %.70s: code %.4s rev %d", path_, (char *)h + 12, h[0x1E]);
                        else
                            say("- %.70s: not a ROM", path_);
                    }
                    if (f)
                        fclose(f);
                }
            }
        }
        path_[base] = 0;
    }
    closedir(d);
    return rom;
}

static FILE *find_rom(void)
{
    say("searching the SD card for the ROM...");
    strcpy(path_, "sdmc:/");
    FILE *f = search(0);
    if (!f)
        say("looked at %lu files in %lu folders", files_seen, dirs_seen);
    return f;
}

// Fill `ram` (which will appear at MAP_BASE) the way the DS startup code would.
static bool load_program(u8 *ram)
{
    u8 h[0x200];
    FILE *f = find_rom();
    if (!f) {
        say("FAIL no USA Rev 1 .nds file found on the SD card");
        return false;
    }
    bool ok = false;
    u8 *img = NULL;
    const u32 cap = 0x200000;
    if (fread(h, 1, sizeof h, f) != sizeof h || memcmp(h + 12, "ADME", 4) || h[0x1E] != 1) {
        say("FAIL not the USA Rev 1 ROM");
        goto out;
    }
    u32 off = rd32(h + 0x20), load = rd32(h + 0x28), size = rd32(h + 0x2C);
    img = malloc(cap);
    if (!img || load != ARM9_BASE || size > cap || size < PARAMS_OFF + 0x1C
        || fseek(f, off, SEEK_SET) || fread(img, 1, size, f) != size) {
        say("FAIL reading the main program");
        goto out;
    }
    u32 p[6];
    memcpy(p, img + PARAMS_OFF, sizeof p);
    u32 len = p[5] - ARM9_BASE;
    if (len > size || len < 8 || !(len = blz(img, len, cap))) {
        say("FAIL decompressing the main program");
        goto out;
    }
    u32 list = p[0] - ARM9_BASE, end = p[1] - ARM9_BASE, src = p[2] - ARM9_BASE;
    if (list > end || end > len || src > len) {
        say("FAIL autoload table");
        goto out;
    }
    memcpy(ram + (ARM9_BASE - MAP_BASE), img, src);
    for (; list < end; list += 12) {
        u32 a = rd32(img + list), s = rd32(img + list + 4), b = rd32(img + list + 8);
        if (s > len - src) {
            say("FAIL autoload size");
            goto out;
        }
        if (in_map(a, s) && b <= MAP_END - a - s) {
            memcpy(ram + (a - MAP_BASE), img + src, s);
            memset(ram + (a - MAP_BASE) + s, 0, b);
        } else {
            say("note: block %08lx (%lx bytes) left out", a, s); // DTCM, not needed here
        }
        src += s;
    }
    ok = true;
out:
    free(img);
    fclose(f);
    return ok;
}

static int passed, failed;

static void check(const char *name, bool ok)
{
    say("%s %s", ok ? "PASS" : "FAIL", name);
    ok ? passed++ : failed++;
}

static void run_tests(void)
{
    // Self-contained functions in the game image; no hardware, no globals.
    void (*g_copy)(const void *, void *, u32) = (void *)0x02116048;
    void (*g_fill)(void *, u32, u32) = (void *)0x02115FB4;
    int (*g_cmp)(const void *, const void *, u32) = (void *)0x02128930;
    void (*g_tile)(s32 *, s32 *, s32, s32, s32, s32) = (void *)(0x0204EDF8 | 1);
    static u8 a[4096], b[4096];

    say("calling ARM fill...");
    g_fill(a, 0x5A, sizeof a);
    bool ok = true;
    for (u32 i = 0; i < sizeof a; i++)
        ok &= a[i] == 0x5A;
    check("ARM fill", ok);

    for (u32 i = 0; i < sizeof a; i++)
        a[i] = i * 7 + (i >> 8);
    say("calling ARM copy (aligned and unaligned)...");
    ok = true;
    for (u32 s = 0; s < 4; s++)
        for (u32 d = 0; d < 4; d++) {
            memset(b, 0xEE, sizeof b);
            g_copy(a + s, b + d, 1001);
            ok &= !memcmp(a + s, b + d, 1001) && b[d + 1001] == 0xEE;
        }
    check("ARM copy", ok);

    say("calling ARM compare...");
    memcpy(b, a, sizeof b);
    ok = g_cmp(a, b, 512) == 0;
    a[100] = 1;
    b[100] = 2;
    ok &= g_cmp(a, b, 512) < 0 && g_cmp(b, a, 512) > 0;
    check("ARM compare", ok);

    say("calling Thumb coordinate function...");
    s32 x = 0, y = 0;
    g_tile(&x, &y, 5, 9, 3, 7);
    check("Thumb call", x == 5 * 16 + 3 && y == 9 * 16 + 7);

    say("timing 1000 x 4 KiB copies...");
    u64 t = svcGetSystemTick();
    for (int i = 0; i < 1000; i++)
        g_copy(a, b, sizeof a);
    t = svcGetSystemTick() - t;
    say("took %lu us", (u32)(t / CPU_TICKS_PER_USEC));
}

int main(void)
{
    gfxInitDefault();
    consoleInit(GFX_TOP, NULL);
    osSetSpeedupEnable(true);
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/acww-port", 0777);
    logf_ = fopen(DIR_ "stage1.log", "w");
    say("ACWW port, stage 1 test (build 3)");

    bool isnew = false;
    APT_CheckNew3DS(&isnew);
    say("New 3DS: %s", isnew ? "yes" : "no");

    Handle proc = 0;
    bool mapped = false;
    u8 *ram = memalign(0x1000, MAP_SIZE);
    if (!ram) {
        say("FAIL out of memory");
        goto done;
    }
    memset(ram, 0, MAP_SIZE);
    if (!load_program(ram))
        goto done;
    say("program loaded, mapping at %08x...", MAP_BASE);

    Result r = svcDuplicateHandle(&proc, CUR_PROCESS_HANDLE);
    if (R_SUCCEEDED(r))
        r = svcControlProcessMemory(proc, MAP_BASE, (u32)ram, MAP_SIZE, MEMOP_MAP,
                                    MEMPERM_READWRITE);
    say("map result  %08lx", r);
    if (R_FAILED(r)) {
        failed++;
        goto done;
    }
    mapped = true; // `ram` itself is inaccessible until unmapped
    r = svcControlProcessMemory(proc, MAP_BASE, 0, MAP_SIZE, MEMOP_PROT,
                                MEMPERM_READWRITE | MEMPERM_EXECUTE);
    say("exec result %08lx", r);
    if (R_FAILED(r)) {
        failed++;
        goto done;
    }
    svcFlushProcessDataCache(proc, MAP_BASE, MAP_SIZE);
    invalidate_icache();
    run_tests();

done:
    say("%d passed, %d failed%s", passed, failed,
        passed == 4 && !failed ? " - SHORTCUT WORKS" : "");
    say("Press START to exit");
    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & KEY_START)
            break;
        gspWaitForVBlank();
    }
    if (mapped)
        svcControlProcessMemory(proc, MAP_BASE, (u32)ram, MAP_SIZE, MEMOP_UNMAP, 0);
    if (proc)
        svcCloseHandle(proc);
    free(ram);
    if (logf_)
        fclose(logf_);
    gfxExit();
    return 0;
}
