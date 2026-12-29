"""PC test bench: run the game's ARM9 startup in Unicorn and log what DS hardware it needs.
usage: python -I bench.py <rom.nds> [million instructions]"""
import collections, os, struct, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "pylib"))
from unicorn import *
from unicorn.arm_const import *

rom = open(sys.argv[1], "rb").read()
LIMIT = int(float(sys.argv[2]) * 1e6) if len(sys.argv) > 2 else 20_000_000
u32 = lambda b, o=0: struct.unpack_from("<I", b, o)[0]
off, entry, load, size = struct.unpack_from("<4I", rom, 0x20)

uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
uc.ctl_set_cpu_model(UC_CPU_ARM_946)
uc.mem_map(0x01FF8000, 0x8000)
uc.mem_map(0x02000000, 0x800000)     # main RAM; upper part covers DTCM and shared area
for a, s in ((0x04000000, 0x200000), (0x05000000, 0x1000), (0x06000000, 0x900000),
             (0x07000000, 0x1000), (0x08000000, 0x20000), (0xFFFF0000, 0x10000)):
    uc.mem_map(a, s)
uc.mem_write(load, rom[off:off + size])
uc.mem_write(0x027FFE00, rom[:0x170])  # header copy the firmware leaves in RAM

io_count = collections.Counter(); io_first = {}
swi_count = collections.Counter(); calls = []
state = dict(vcount=0, iflag=0, frames=0, halt=False)
fifo_out = []; fifo_in = collections.deque()

def rd(a, n=4): return int.from_bytes(uc.mem_read(a, n), "little")
def wr(a, v, n=4): uc.mem_write(a, (v & (1 << 8 * n) - 1).to_bytes(n, "little"))

def note(kind, addr, size):
    pc = uc.reg_read(UC_ARM_REG_PC); k = (kind, addr & ~1 if size < 4 else addr)
    if k not in io_first:
        io_first[k] = pc
    io_count[k] += 1

# CP15 instructions do not exist for a 3DS app either: the port must patch the same ones.
WFI = 0xE1200070  # BKPT 0, stands in for wait-for-interrupt
def patch_cp15(lo, hi):
    out = []
    d = uc.mem_read(lo, hi - lo)
    for i in range(0, hi - lo, 4):
        w = u32(d, i)
        if w >> 28 == 0xE and w & 0x0F000F10 == 0x0E000F10 and (w >> 21 & 7) == 0 and (w >> 16 & 15) in (0,1,2,3,5,6,7,9,13):
            crn, crm, op2, rt = w >> 16 & 15, w & 15, w >> 5 & 7, w >> 12 & 15
            if rt == 15 or (crn == 7) != (crm in (0, 5, 6, 10, 14) and crn == 7): continue
            wfi = crn == 7 and crm == 0 and op2 == 4
            wr(lo + i, WFI if wfi else 0xE3A00000 | rt << 12 if w >> 20 & 1 else 0xE1A00000)
            out.append((lo + i, crn, crm, op2, "read" if w >> 20 & 1 else "write"))
    return out

def raise_irq(bits): state["iflag"] |= bits
def deliver():
    """Take an interrupt the way the CPU + DS BIOS would, if enabled."""
    pend = state["iflag"] & rd(0x04000210)
    if pend: state["halt"] = False
    cpsr = uc.reg_read(UC_ARM_REG_CPSR)
    if not pend or not rd(0x04000208) & 1 or cpsr & 0x80: return
    pc = uc.reg_read(UC_ARM_REG_PC)
    uc.reg_write(UC_ARM_REG_CPSR, 0x92)
    uc.reg_write(UC_ARM_REG_SPSR, cpsr)
    uc.reg_write(UC_ARM_REG_LR, pc + 4)
    uc.reg_write(UC_ARM_REG_PC, 0xFFFF0018)
for i, w in enumerate((0xE92D500F, 0xE59F000C, 0xE28FE000, 0xE590F000, 0xE8BD500F, 0xE25EF004, 0x027E3FFC)):
    wr(0xFFFF0018 + 4 * i, w)

IRQ_VBLANK, IRQ_FIFO, IRQ_CARD = 1, 1 << 18, 1 << 19
card = dict(data=b"", pos=0, dma=None)
card_log = []
def reply(tag, data, err=0):
    """Queue a message from the ARM7 (tag 0-31, 26-bit data)."""
    fifo_in.append((data & 0x3FFFFFF) << 6 | err << 5 | tag); raise_irq(IRQ_FIFO)

def crc16(d, c=0xFFFF):
    for x in d:
        c ^= x
        for _ in range(8): c = c >> 1 ^ (0xA001 if c & 1 else 0)
    return c

def make_firmware():
    """Stand-in for the DS system settings chip (name, language, touch calibration)."""
    f = bytearray(b"\xFF" * 0x40000); struct.pack_into("<H", f, 0x20, 0x3FE00 // 8)
    u = bytearray(0x70); u[0] = 5; u[2] = 3; u[3] = 6; u[4] = 15
    u[6:6 + 8] = "Test".encode("utf-16le"); u[0x1A] = 4
    struct.pack_into("<HHBBHHBB", u, 0x58, 0x200, 0x200, 0x20, 0x20, 0xE00, 0x800, 0xE0, 0x80)
    struct.pack_into("<H", u, 0x64, 1)   # English
    for i in range(2):
        f[0x3FE00 + 0x100 * i:0x3FE74 + 0x100 * i] = u + struct.pack("<HH", i, crc16(u))
    return f
firmware, save = make_firmware(), bytearray(b"\xFF" * 0x40000)
spi = {}       # tag -> 16-bit words of the message being received
backup = dict(ptr=0, want=False)

def arm7(word):
    tag, data = word & 31, word >> 6
    unk = True
    if tag == 15: reply(15, data); unk = False          # wireless VRAM hand-over: done
    elif tag in (4, 6, 8, 9):                           # settings / touch / power / mic, sent in 16-bit parts
        if data >> 25 & 1: spi[tag] = []
        spi.setdefault(tag, []).append(data & 0xFFFF)
        unk = False
        if data >> 24 & 1:
            w = spi[tag]; cmd = w[0] >> 8
            if tag == 4:
                if cmd == 0x23:
                    at = (w[0] & 0xFF) << 16 | w[1]; n = w[2] << 16 | w[3]; dst = w[4] << 16 | w[5]
                    uc.mem_write(dst, bytes(firmware[at:at + n]))
                elif cmd == 0x22: wr((w[0] & 0xFF) << 24 | w[1] << 8 | (w[2] >> 8 if w[2] > 0xFF else w[2]), 2 if state.get("wel") else 0, 1)
                elif cmd in (0x20, 0x21): state["wel"] = cmd == 0x20
                else:
                    unk = cmd not in (0x2D, 0x25, 0x26)
                    nv_log.append(" ".join(f"{x:04x}" for x in w))
                    if cmd in (0x25, 0x26):              # write: 16-bit length
                        at = (w[0] & 0xFF) << 16 | w[1]; n = w[2]
                        firmware[at:at + n] = uc.mem_read(w[3] << 16 | w[4], n); state["wel"] = False
            elif tag == 6: touch["auto"] = cmd == 1 or touch["auto"] and cmd != 2
            elif not (tag == 8 and 0x60 <= cmd <= 0x73): unk = True
            reply(tag, 0x03000000 | (cmd | 0x80 if tag != 8 else cmd) << 8)
    elif tag == 7:                                      # sound: walk the command lists, play nothing
        unk = False
        if data:
            at, n = data | 0x02000000, 0
            while at and n < 512:
                snd_ids[rd(at + 4)] += 1; at = rd(at); n += 1
            work = rd(0x021FEA60)                       # shared block; first word = finished lists
            if work: wr(work, rd(work) + 1)
    elif tag == 5:                                      # clock: answer in BCD at 0x027FFDE8
        cmd = data >> 8 & 0x7F; unk = False
        if cmd in (0x10, 0x11, 0x12):                   # fixed time keeps runs repeatable
            uc.mem_write(0x027FFDE8, bytes.fromhex("0606150410300000"))
        elif not 0x13 <= cmd <= 0x2F: unk = True
        reply(5, (cmd | 0x80) << 8)
    elif tag == 11:                                     # save chip
        unk = False
        if backup["want"]: backup.update(ptr=data | 0x02000000 if data < 0x02000000 else data, want=False)
        elif data == 0: backup["want"] = True; msgs.append((tag, data, False)); return
        if data in range(1, 16):
            src, dst, n = (rd(backup["ptr"] + 4 * i) for i in (3, 4, 5))
            save_log.append((data, src, dst, n))
            if data == 6: uc.mem_write(dst, bytes(save[src & 0x3FFFF:][:n]))
            elif data in (7, 8): save[dst & 0x3FFFF:(dst & 0x3FFFF) + n] = uc.mem_read(src, n)
            elif data not in (2, 9, 10, 11, 12, 13, 14, 15): unk = True
            wr(backup["ptr"], 0)
        reply(11, data if data < 16 else 0, 1)
    msgs.append((tag, data, unk))
snd_ids = collections.Counter(); touch = dict(auto=False)
save_log = []; nv_log = []
msgs = []

def card_start(ctl):
    c = bytes(uc.mem_read(0x040001A8, 8)); bs = ctl >> 24 & 7
    n = 0 if bs == 0 else 4 if bs == 7 else 0x100 << bs
    a = int.from_bytes(c[1:5], "big")
    if c[0] == 0xB7: d = rom[a:a + n]; card_log.append((a, n))
    elif c[0] == 0xB8: d = b"\xC2\x7F\x00\x00" * (n // 4)
    else: d = b"\xFF" * n; print(f"!! card command {c.hex()}")
    card.update(data=d.ljust(n, b"\xFF"), pos=0)
    if card["dma"]:
        dst = card["dma"]; uc.mem_write(dst, card["data"]); card["dma"] = dst + n; card["pos"] = n
        card_done()

def card_done():
    if rd(0x040001A0, 2) & 0x4000: raise_irq(IRQ_CARD)

def math():
    m = rd(0x04000280, 2) & 3
    s = lambda v, b: v - (1 << b) if v >> b - 1 & 1 else v
    nb = 32 if m == 0 else 64; db = 64 if m == 2 else 32
    num = s(rd(0x04000290, nb // 8), nb); den = s(rd(0x04000298, db // 8), db)
    if den:
        q = abs(num) // abs(den) * (1 if (num < 0) == (den < 0) else -1); r = num - q * den
    else:
        q, r = (1 if num < 0 else -1), num
    wr(0x040002A0, q, 8); wr(0x040002A8, r, 8)
    import math as M
    wr(0x040002B4, M.isqrt(rd(0x040002B8, 8 if rd(0x040002B0, 2) & 1 else 4)))

def on_read(uc, access, addr, size, value, _):
    note("R", addr, size)
    a = addr & ~3
    if a == 0x04000004:                    # DISPSTAT / VCOUNT: let the beam move
        state["vcount"] = v = (state["vcount"] + 1) % 263
        wr(0x04000004, (rd(0x04000004, 2) & ~7) | (1 if 192 <= v < 262 else 0), 2)
        wr(0x04000006, v, 2)
    elif 0x04000280 <= a < 0x040002C0:
        math(); wr(0x04000280, rd(0x04000280, 2) & 0x7FFF, 2); wr(0x040002B0, rd(0x040002B0, 2) & 0x7FFF, 2)
    elif a == 0x04000180:                  # IPCSYNC
        # Start-up handshake: ARM7 counts 15..0, the ARM9 echoes, then both rest at 0.
        state["sync"] = n = state.get("sync", 0) + 1
        wr(0x04000180, rd(0x04000180, 2) & 0xFFF0 | max(0, 15 - n // 4), 2)
        wr(0x027FFF8C, 0xFFFFFFFF)         # ARM7 side: every message channel ready
    elif a == 0x04000184:
        wr(0x04000184, (rd(0x04000184, 2) & ~0x4303) | 1 | (0 if fifo_in else 0x100), 2)
    elif a == 0x04100000 and fifo_in:
        wr(0x04100000, fifo_in.popleft())
    elif a == 0x040001A4:
        busy = card["pos"] < len(card["data"])
        wr(a, rd(a) & 0x7F7FFFFF | (0x80800000 if busy else 0))
    elif a == 0x04100010:
        i = card["pos"]; wr(a, u32(card["data"], i) if i < len(card["data"]) else 0xFFFFFFFF)
        card["pos"] = i + 4
        if i + 4 == len(card["data"]): card_done()
    elif 0x040000B0 <= a < 0x040000E0 and (a - 0x040000B0) % 12 == 8:
        wr(a, rd(a) & 0x7FFFFFFF)
    elif a == 0x04000214: wr(a, state["iflag"])
    elif a == 0x04000600:                  # 3D chip: always idle, FIFO empty
        wr(a, 0x06000002 | rd(a) & 0xC0000000)

gx = collections.Counter()
def on_write(uc, access, addr, size, value, _):
    if 0x04000440 <= addr < 0x04000600: gx[addr & 0x7FF] += 1
    note("W", addr, size)
    if addr == 0x04000188 and len(fifo_out) < 5000:
        fifo_out.append((value & 0xFFFFFFFF, uc.reg_read(UC_ARM_REG_PC)))
        arm7(value & 0xFFFFFFFF)
    elif addr & ~3 == 0x040001A4 and value << 8 * (addr & 3) & 0x80000000:
        card_start(value if size == 4 else value << 8 * (addr & 3) | rd(0x040001A4) & 0xFFFFFF)
    elif addr & ~3 == 0x04000214:
        state["iflag"] &= ~(value << 8 * (addr & 3))
    elif 0x040000B0 <= addr < 0x040000E0:  # immediate DMA
        n = (addr - 0x040000B0) // 12; base = 0x040000B0 + n * 12
        if size == 4 and addr == base + 8:
            if value >> 31 and value >> 27 & 7 == 5: card["dma"] = rd(base + 4)
            elif n == state.get("cdma"): card["dma"] = None
            if value >> 31 and value >> 27 & 7 == 5: state["cdma"] = n
        if size == 4 and addr == base + 8 and value & 0x80000000 and not value >> 27 & 7:
            src, dst, cnt = rd(base), rd(base + 4), value & 0x1FFFFF or 0x200000
            if os.environ.get("DMA"): print(f"dma{n} {src:08x}->{dst:08x} ctl {value:08x}")
            if dst < 0x01000000: return     # driver reset transfer to address 0
            w = 4 if value >> 26 & 1 else 2; ds, ss = value >> 21 & 3, value >> 23 & 3
            step = (w, -w, 0, w)
            if (step[ds], step[ss]) == (w, w):
                uc.mem_write(dst, bytes(uc.mem_read(src, cnt * w)))
            else:
                for i in range(cnt):
                    wr(dst + i * step[ds], rd(src + i * step[ss], w), w)

def on_intr(uc, no, _):
    cpsr = uc.reg_read(UC_ARM_REG_CPSR); pc = uc.reg_read(UC_ARM_REG_PC)
    if no == 7:                            # our wait-for-interrupt marker
        uc.reg_write(UC_ARM_REG_PC, pc + (4 if rd(pc) == WFI else 0)); state["halt"] = True; uc.emu_stop(); return
    if no != 2:
        print(f"!! exception {no} at {pc:08x}"); uc.emu_stop(); return
    op = rd(pc - 2, 2) & 0xFF if cpsr & 0x20 else rd(pc - 4) >> 16 & 0xFF
    swi_count[op] += 1
    r0, r1, r2 = (uc.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2))
    if op in (0x0B, 0x0C):
        w = 4 if op == 0x0C or r2 >> 26 & 1 else 2; n = r2 & 0x1FFFFF
        uc.mem_write(r1, bytes(uc.mem_read(r0, w)) * n if r2 >> 24 & 1 else bytes(uc.mem_read(r0, w * n)))
    elif op == 0x0E:
        crc = r0 & 0xFFFF
        for b in uc.mem_read(r1, r2):
            crc ^= b
            for _i in range(8): crc = crc >> 1 ^ (0xA001 if crc & 1 else 0)
        uc.reg_write(UC_ARM_REG_R0, crc)
    elif op not in (3,):
        print(f"!! unhandled SWI {op:02x} at {pc:08x}"); uc.emu_stop()

def on_bad(uc, access, addr, size, value, _):
    print(f"!! bad memory access {addr:08x} size {size} at pc {uc.reg_read(UC_ARM_REG_PC):08x} lr {uc.reg_read(UC_ARM_REG_LR):08x}")
    return False

uc.hook_add(UC_HOOK_MEM_READ, on_read, begin=0x04000000, end=0x041FFFFF)
uc.hook_add(UC_HOOK_MEM_WRITE, on_write, begin=0x04000000, end=0x041FFFFF)
uc.hook_add(UC_HOOK_INTR, on_intr)
uc.hook_add(UC_HOOK_MEM_INVALID, on_bad)
seen = {}
def on_block(uc, addr, size, _):
    seen[addr] = seen.get(addr, 0) + 1
    recent.append(addr)
recent = collections.deque(maxlen=400)
uc.hook_add(UC_HOOK_BLOCK, on_block)
uc.reg_write(UC_ARM_REG_CPSR, 0xDF); uc.reg_write(UC_ARM_REG_SP, 0x027E3F00)

patch_cp15(0x02000800, 0x02000B48)
def after_autoload(uc, *_):
    found = patch_cp15(0x01FF8000, 0x01FFDAE0) + patch_cp15(0x02000B48, 0x0213C6C0)
    print(len(found), "CP15 instructions patched")
    wr(0x01FFD6A0, rd(0x01FFD6A0) & ~(1 << 21))  # thread switch: LDM^ with writeback is unpredictable on ARM11
    uc.ctl_remove_cache(0x01FF8000, 0x0213C6C0)
uc.hook_add(UC_HOOK_CODE, after_autoload, begin=0x0200088C, end=0x0200088C)

QUIET = int(os.environ.get("QUIET", 60))
SLICE, FRAME = 20_000, 1_100_000   # rough instructions per slice / per 60 Hz frame
pc, done, t, quiet, nseen = entry, 0, time.time(), 0, 0
while done < LIMIT and quiet < QUIET and time.time() - t < 50:  # QUIET frames without new code = stuck
    if not state["halt"]:
        try:
            uc.emu_start(pc, 0xFFFFFFFC, count=SLICE)
        except UcError as e:
            print("!! stopped:", e, f"pc {uc.reg_read(UC_ARM_REG_PC):08x}"); break
    done += SLICE
    if state["halt"] and not state["iflag"] & rd(0x04000210): done += FRAME - done % FRAME      # idle: jump to the next frame
    if done % FRAME < SLICE:
        state["frames"] += 1
        if rd(0x04000004, 2) & 8: raise_irq(1)
        quiet = 0 if len(seen) > nseen else quiet + 1; nseen = len(seen)
        frame_hot = sorted(set(recent)); recent.clear()
    deliver()
    pc = uc.reg_read(UC_ARM_REG_PC) | (1 if uc.reg_read(UC_ARM_REG_CPSR) & 0x20 else 0)
print("last blocks:", " ".join(f"{a:08x}" for a in sorted(set(recent) | set(frame_hot))[:60]), "| halted" if state["halt"] else "")
print(f"ran ~{done/1e6:.0f}M instructions in {time.time()-t:.1f}s; {len(seen)} code blocks reached; "
      f"main reached: {0x02000C2C in seen}; main loop reached: {0x0206D610 in seen}")
print(f"pc {pc:08x} lr {uc.reg_read(UC_ARM_REG_LR):08x} sp {uc.reg_read(UC_ARM_REG_SP):08x} cpsr {uc.reg_read(UC_ARM_REG_CPSR):08x}")
print("SWI:", {hex(k): v for k, v in swi_count.items()})
print("to ARM7 (tag:data, ? = unanswered):", " ".join(f"{t}:{d:x}{'?' if u else ''}" for t, d, u in msgs[-14:]), len(msgs), "unanswered kinds:", sorted({(t, d if t != 4 else 0) for t, d, u in msgs if u})[:12])
print("card reads:", len(card_log), [f"{a:x}+{n:x}" for a, n in card_log[-6:]], "frames:", state["frames"], "main loop passes:", seen.get(0x0206D62C, 0))
if os.environ.get("REGS"): print("hardware registers, in order of first use:")
for k, p in io_first.items() if os.environ.get("REGS") else ():
    print(f"  {k[0]} {k[1]:08x} x{io_count[k]:<7} first pc {p:08x}")
runs = []
for c, a, b, n in save_log:
    if runs and runs[-1][0] == c and runs[-1][2] + 0x100 == a: runs[-1][2] = a
    else: runs.append([c, a, a])
print("save chip runs:", " ".join(f"{c}:{a:x}-{b:x}" for c, a, b in runs[:14]), len(runs))
print("save chip:", [f"{c}:{a:x}>{b:x}+{n:x}" for c, a, b, n in save_log[:8]], len(save_log))
print("sound commands:", dict(snd_ids))
print("settings writes:", nv_log[:10], len(nv_log))
print("display: main %08x sub %08x power %04x  banks %s  3D commands %d" % (rd(0x04000000), rd(0x04001000), rd(0x04000304, 2),
      uc.mem_read(0x04000240, 10).hex(), sum(v for k, v in io_count.items() if k[0] == "W" and 0x04000400 <= k[1] < 0x04000600)))
hot = sorted(seen.items(), key=lambda kv: -kv[1])[:8]
print("3D commands:", {hex(k): v for k, v in sorted(gx.items())})
print("busiest blocks:", " ".join(f"{a:08x}x{n}" for a, n in hot))
print("ARM9 message handlers:", " ".join(f"{i}:{rd(0x027E0394+4*i):08x}" for i in range(32) if rd(0x027E0394+4*i)))
print("irq: pending %x enabled %x master %x, queued messages %d, fifo ctl %04x, timers %s" % (state["iflag"], rd(0x04000210), rd(0x04000208), len(fifo_in), rd(0x04000184,2), uc.mem_read(0x04000100,16).hex()))
