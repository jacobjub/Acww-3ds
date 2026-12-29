// Stage 2 probe: can a 3DS app stand in for DS hardware at the DS's own addresses?
// Needs no ROM. Results go to sdmc:/3ds/acww-port/probe.log.
#include <3ds.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define LOG "sdmc:/3ds/acww-port/probe.log"
static FILE *logf_;
static int passed, failed;
static Handle proc;

static void say(const char *fmt, ...)
{
    char line[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    printf("%s\n", line);
    if (logf_) { // reopen each time so the last line survives a crash
        fprintf(logf_, "%s\n", line);
        fclose(logf_);
        logf_ = fopen(LOG, "a");
    }
    gfxFlushBuffers();
    gspWaitForVBlank();
}

static void check(const char *name, bool ok)
{
    say("%s %s", ok ? "PASS" : "FAIL", name);
    ok ? passed++ : failed++;
}

static Result map(u32 at, void *mem, u32 size)
{
    return svcControlProcessMemory(proc, at, (u32)mem, size, MEMOP_MAP, MEMPERM_READWRITE);
}
static Result unmap(u32 at, void *mem, u32 size)
{
    return svcControlProcessMemory(proc, at, (u32)mem, size, MEMOP_UNMAP, 0);
}

static struct { const char *name; u32 at, size; void *mem; bool ok; } regions[] = {
    {"fast RAM + shared", 0x027E0000, 0x20000, 0, 0},
    {"registers", 0x04000000, 0x2000, 0, 0},
    {"palettes", 0x05000000, 0x1000, 0, 0},
    {"video memory", 0x06000000, 0x80000, 0, 0},
    {"video memory (direct)", 0x06800000, 0xA4000, 0, 0},
    {"sprites", 0x07000000, 0x1000, 0, 0},
};
#define N_REGIONS (sizeof regions / sizeof *regions)

// ---- Catching accesses to addresses with nothing behind them ----
static volatile u32 trap_count, trap_far, trap_pc, trap_cpsr, trap_type, trap_written;

// Two one-instruction accesses at known places, so the handler can check where it was called from.
u32 probe_read(u32 addr);
void probe_write(u32 addr, u32 value);
extern const u8 probe_read_at[], probe_write_at[];
__asm__(".text\n.arm\n.align 2\n"
        ".global probe_read, probe_write, probe_read_at, probe_write_at, trap_entry\n"
        ".type probe_read, %function\n.type probe_write, %function\n.type trap_entry, %function\n"
        "probe_read: mov r1, #0\nprobe_read_at: ldr r0, [r0]\n bx lr\n"
        "probe_write:\nprobe_write_at: str r1, [r0]\n bx lr\n"
        // r0 = exception info, r1 = saved registers. Fix things up, then resume the game code.
        "trap_entry:\n"
        " mov r4, r1\n"
        " bl trap_c\n"
        " ldr r2, [r4, #64]\n msr cpsr_f, r2\n"
        " ldr r3, [r4, #52]\n ldr r2, [r4, #60]\n str r2, [r3, #-4]!\n str r3, [r4, #52]\n"
        " ldr lr, [r4, #56]\n ldr sp, [r4, #52]\n"
        " mov r1, r4\n ldmia r1, {r0-r12}\n"
        " ldr pc, [sp], #4\n");
void trap_entry(ERRF_ExceptionInfo *info, CpuRegisters *regs);

void __attribute__((used)) trap_c(ERRF_ExceptionInfo *info, CpuRegisters *regs)
{
    trap_count++;
    trap_type = info->type;
    trap_far = info->far;
    trap_pc = regs->pc;
    trap_cpsr = regs->cpsr;
    // Where a real fault is reported may be off by 0, 4 or 8: accept those, refuse anything else.
    u32 rd = (u32)probe_read_at, wr = (u32)probe_write_at;
    if (info->type == ERRF_EXCEPTION_DATA_ABORT && regs->lr && info->far == 0x04100010) {
        bool write = regs->r[1] == 0xCAFE0001;
        if (write)
            trap_written = regs->r[1];
        else
            regs->r[0] = 0x1234ABCD;
        regs->pc = (write ? wr : rd) + 4;
        return;
    }
    // Not ours: record it and stop cleanly instead of looping forever.
    if (logf_) {
        fprintf(logf_, "UNEXPECTED fault type %d address %08lx pc %08lx\n", info->type, info->far, regs->pc);
        fclose(logf_);
    }
    svcExitProcess();
}

static u8 trap_stack[0x4000] __attribute__((aligned(8)));

static u32 usec(u64 t) { return (u32)(t / CPU_TICKS_PER_USEC); }

int main(void)
{
    gfxInitDefault();
    consoleInit(GFX_TOP, NULL);
    osSetSpeedupEnable(true);
    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/acww-port", 0777);
    logf_ = fopen(LOG, "w");
    say("ACWW port, hardware probe (build 1)");
    Result r = svcDuplicateHandle(&proc, CUR_PROCESS_HANDLE);
    if (R_FAILED(r))
        say("handle %08lx", r);

    say("1. memory at the DS addresses");
    for (u32 i = 0; i < N_REGIONS; i++) {
        regions[i].mem = memalign(0x1000, regions[i].size);
        if (!regions[i].mem) {
            check(regions[i].name, false);
            continue;
        }
        memset(regions[i].mem, 0, regions[i].size);
        r = map(regions[i].at, regions[i].mem, regions[i].size);
        regions[i].ok = R_SUCCEEDED(r);
        bool ok = regions[i].ok;
        if (ok) {
            volatile u32 *a = (u32 *)regions[i].at, *b = a + regions[i].size / 4 - 1;
            *a = 0x11223344;
            *b = 0x55667788;
            ok = *a == 0x11223344 && *b == 0x55667788;
        } else {
            say("  %08lx gave %08lx", regions[i].at, r);
        }
        check(regions[i].name, ok);
    }

    say("2. moving a 128 KiB video bank");
    u8 *bank = memalign(0x1000, 0x20000);
    bool ok = bank != NULL;
    u64 t = svcGetSystemTick();
    for (int i = 0; i < 100 && ok; i++) {
        ok = R_SUCCEEDED(map(0x06200000, bank, 0x20000));
        if (ok) {
            if (i)
                ok = *(vu32 *)0x06200000 == (u32)i - 1; // contents must follow the bank
            *(vu32 *)0x06200000 = i;
            ok &= R_SUCCEEDED(unmap(0x06200000, bank, 0x20000));
        }
    }
    t = svcGetSystemTick() - t;
    check("bank switching", ok);
    if (ok)
        say("  %lu us per switch", usec(t) / 100);

    say("3. catching a hardware access...");
    threadOnException((ExceptionHandler)trap_entry, trap_stack + sizeof trap_stack,
                      WRITE_DATA_TO_HANDLER_STACK);
    u32 v = probe_read(0x04100010);
    say("  type %lu far %08lx pc+%ld", trap_type, trap_far, (s32)(trap_pc - (u32)probe_read_at));
    check("caught read", trap_count == 1 && v == 0x1234ABCD);
    probe_write(0x04100010, 0xCAFE0001);
    check("caught write", trap_count == 2 && trap_written == 0xCAFE0001);
    t = svcGetSystemTick();
    for (int i = 0; i < 1000; i++)
        probe_read(0x04100010);
    t = svcGetSystemTick() - t;
    say("  1000 catches took %lu us", usec(t));

    say("%d passed, %d failed", passed, failed);
    say("Press START to exit");
    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & KEY_START)
            break;
        gspWaitForVBlank();
    }
    for (u32 i = 0; i < N_REGIONS; i++) {
        if (regions[i].ok)
            unmap(regions[i].at, regions[i].mem, regions[i].size);
        free(regions[i].mem);
    }
    free(bank);
    if (proc)
        svcCloseHandle(proc);
    if (logf_)
        fclose(logf_);
    gfxExit();
    return 0;
}
