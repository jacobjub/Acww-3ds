// Wild World port core: stands in for the DS hardware around the game's own ARM9 code.
// Freestanding: runs in the 3DS app and, unchanged, in the PC bench (tools/porttest.py).
#pragma once
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;

// Same layout as libctru's CpuRegisters.
typedef struct { u32 r[13], sp, lr, pc, cpsr; } Regs;

// Memory the platform must map (zeroed, read/write; the first one executable too).
#define RAM_AT    0x01FF8000u
#define RAM_SIZE  0x00408000u  // ITCM + 4 MiB main RAM
#define STUB_AT   0x01F80000u  // executable; within Thumb BLX reach (4 MiB) of the game code
#define STUB_SIZE 0x00040000u
#define DTCM_AT   0x027E0000u
#define DTCM_SIZE 0x00020000u  // DTCM, then the area shared with the ARM7
#define PAL_AT    0x05000000u
#define OAM_AT    0x07000000u
#define SAVE_SIZE 0x40000u
// 0x04000000-0x04FFFFFF must stay unmapped: every access there is caught.

extern const u8 *core_rom;       // whole ROM image
extern u8 core_save[SAVE_SIZE];  // save chip contents
extern volatile u32 core_buttons; // held, in DS order: A B Select Start Right Left Up Down R L X Y
extern volatile u32 core_touch;   // DS pixel x | y << 8 | touched << 31
#define NO_ITEM 0xFFF1
#define CHEST_MAGIC 0x54534843 // "CHST"
struct Chest { u32 magic; struct { u8 who[20]; u16 item[4]; } of[4]; u32 sum; }; // four tools for each of a town's people: up, right, down, left
extern struct Chest core_chest, core_chest_saved; // now; as it was when the game last saved, which goes into the same file
void core_chest_load(bool found); // core_chest_saved has been read, or is not there
extern bool core_save_dirty;     // the game has written to the save chip since plat_save
extern volatile u32 core_kick;   // platform sets to 1 when a new frame has started
extern struct Stats { u32 traps, frames_seen, swaps, gx_words, card_reads, irqs, switches, bank_writes, last_pc, waits, slow; } core_stats;

extern volatile s16 core_stick[2]; // circle pad: right, up; about 150 at the rim
void fruit_start(void);          // fruit.c: stacks of fruit
void fruit_overlay(void);
bool core_load(void);            // unpack the game from core_rom into mapped memory
void core_run(void) __attribute__((noreturn));
#define N_CAUGHT 256u
extern struct Caught { u32 pc, op, far; } core_caught[N_CAUGHT]; // the first ones the kernel had to catch
bool core_trap(u32 far, Regs *r); // data abort at `far`: emulate and fix up r; false = not ours

extern Regs *volatile core_regs;  // for reports: registers of the last access
extern volatile u32 core_step;   // for reports: 1-14 inside the handler, 20 handed back to the game
void core_interrupt(Regs *r);    // bench only: the game was stopped at an arbitrary point
u32 core_irq_state(int what);    // for reports: 0 pending, 1 enabled, 2 master
extern volatile u32 core_mask;   // nonzero while the game has interrupts disabled

// Provided by the platform.
void plat_sync_icache(void);
void plat_sync_code(u32 a, u32 b); // up to 40 bytes at each address were changed
void plat_check(void);           // called often from the game thread: leave the game here if asked to
void plat_wait(void);            // sleep until roughly the next frame
u32 plat_frames(void);           // 60 Hz frame counter
u64 plat_ticks(void);            // DS bus clock, 33.513982 MHz
void plat_clock(u8 bcd[8]);      // year month day weekday hour minute second 0
void plat_save(void);           // store core_save; the game waits meanwhile
void plat_log(const char *what, u32 a, u32 b);
