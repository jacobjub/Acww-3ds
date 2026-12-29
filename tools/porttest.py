"""Run the 3DS port's own core (src/port/test/core.elf) on the PC, as a user-mode ARM11 program.
usage: python -I porttest.py <rom.nds> [frames] [seconds]"""
import collections, os, struct, sys, time
here = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, os.path.join(here, "pylib"))
from unicorn import *
from unicorn.arm_const import *
rom = open(sys.argv[1], "rb").read()
FRAMES = int(sys.argv[2]) if len(sys.argv) > 2 else 300
SECONDS = float(sys.argv[3]) if len(sys.argv) > 3 else 50
elf = open(os.environ.get("ELF") or os.path.join(here, "..", "src", "port", "test", "core.elf"), "rb").read()
S = {}
def load_elf(uc):
    phoff, shoff = struct.unpack_from("<II", elf, 28); phn, shes, shn = struct.unpack_from("<HHH", elf, 44)
    for i in range(phn):
        t, off, va, _, fs, ms, _, _ = struct.unpack_from("<8I", elf, phoff + 32 * i)
        if t == 1: uc.mem_write(va, elf[off:off + fs])
    secs = [struct.unpack_from("<10I", elf, shoff + shes * i) for i in range(shn)]
    for s in secs:
        if s[1] == 2:
            st = secs[s[6]]
            for o in range(s[4], s[4] + s[5], 16):
                n, v = struct.unpack_from("<II", elf, o)
                S[elf[st[4] + n:elf.index(b"\0", st[4] + n)].decode()] = v
    return struct.unpack_from("<I", elf, 24)[0]
uc = Uc(UC_ARCH_ARM, UC_MODE_ARM); uc.ctl_set_cpu_model(UC_CPU_ARM_11MPCORE)
for a, n in ((0x00100000, 0xE00000), (0x01F80000, 0x40000), (0x01FF8000, 0x408000), (0x027E0000, 0x20000), (0x05000000, 0x1000),
             (0x06000000, 0x80000), (0x06200000, 0x20000), (0x06400000, 0x40000), (0x06600000, 0x20000),
             (0x06800000, 0xA4000), (0x07000000, 0x1000), (0x10000000, 0x2000000), (0x0F000000, 0x20000)):
    uc.mem_map(a, n)
entry = load_elf(uc); uc.mem_write(0x10000000, rom)
rd = lambda a: struct.unpack("<I", uc.mem_read(a, 4))[0]
wr = lambda a, v: uc.mem_write(a, struct.pack("<I", v & 0xFFFFFFFF))
wr(S["core_rom"], 0x10000000); uc.mem_write(S["core_save"], open(os.environ["SAV"], "rb").read() if os.environ.get("SAV") else b"\xFF" * 0x40000)
GR = [UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7,
      UC_ARM_REG_R8, UC_ARM_REG_R9, UC_ARM_REG_R10, UC_ARM_REG_R11, UC_ARM_REG_R12, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_CPSR]
recent = collections.deque(maxlen=25)
msgs = []; callers = collections.Counter()
clock = dict(ticks=0, frames=0, stop=False); logs = collections.Counter(); traps = collections.Counter()
FRAME = 560190     # DS bus cycles per frame
def advance(n):
    clock["ticks"] += n; f = clock["ticks"] // FRAME
    if f != clock["frames"]:
        b = t = 0; sx = sy = 0
        for a, n, v in INPUT:
            if a <= f < a + n:
                if isinstance(v, int): b |= v
                elif v[0] == "S":  # the circle pad, with the direction pad main.c makes of it
                    _, sx, sy = v
                    if sx * sx + sy * sy > 900:
                        if abs(sx) * 5 > abs(sy) * 2: b |= 16 if sx > 0 else 32
                        if abs(sy) * 5 > abs(sx) * 2: b |= 64 if sy > 0 else 128
                else: t = v[0] | v[1] << 8 | 1 << 31
        if "core_stick" in S: wr(S["core_stick"], sx & 0xFFFF | (sy & 0xFFFF) << 16)
        wr(S["core_buttons"], b); wr(S["core_touch"], t)
        if any(x - 6 <= f <= x for x in DUMPS): wr(S["bench_draw"], 1)
        elif DUMPS: wr(S["bench_draw"], 0)
        for x in DUMPS:
            if clock["frames"] < x <= f: dump(x)
        clock["frames"] = f; wr(S["core_kick"], 1)
        if PEEK and f % int(os.environ.get("PN", 5)) == 0: print("peek", f, *(k + "=%x" % rd(S.get(k) or int(k, 16)) for k in PEEK), "talk %x" % (rd(rd(0x021D085C) + 0x7EC) if 0x2000000 < rd(0x021D085C) < 0x2400000 else 0), flush=True)
        if TRACK and f % TRACK == 0 and 0x2000000 < rd(0x021D085C) < 0x2400000:  # TRACK=n: the player, every n frames
            q = rd(0x021D085C); g = [struct.unpack("<i", uc.mem_read(q + o, 4))[0] for o in (0x5C, 0x60, 0x64, 0x98, 0x130)]
            print("track", f, *g, *struct.unpack("<HB", uc.mem_read(q + 0x134, 3)), struct.unpack("<H", uc.mem_read(q + 0x94, 2))[0], flush=True)
        if f % 30 == 0:
            io = S["io"]; d = (rd(io), rd(io + 0x1000), rd(S["core_stats"] + 8), rd(S["core_stats"] + 12), rd(S["core_stats"] + 16))
            if d[:2] != clock.get("d", (0, 0))[:2] or f % 150 == 0: print("  frame %d: display %08x/%08x swaps %d 3D words %d card %d" % ((f,) + d), flush=True)
            clock["d"] = d
# DUMP=frame,frame: save the graphics state (registers, palettes, sprites, VRAM, 3D stream) to build/dump_<frame>.bin
DUMPS = [int(x) for x in os.environ.get("DUMP", "").split(",") if x]
def dump(x):
    import pickle
    n = rd(S["gx_log_n"]); start = max(0, n - 0x40000); g = bytes(uc.mem_read(S["gx_log"], 0x800000))
    m = min(rd(S["bank_log_n"]), 0x4000)
    pickle.dump(dict(vbo=bytes(uc.mem_read(S["bench_vbo"], 12288 * 28)) if "bench_vbo" in S else b"", hold=rd(S["bench_hold"]) if "bench_hold" in S else 0, was=bytes(uc.mem_read(S["bench_from"], 12288 * 24)) if "bench_from" in S else b"", ui=bytes(uc.mem_read(S["bench_ui"], 320 * 240 * 4)) if "bench_ui" in S and rd(S["bench_ui_on"]) else b"", img=bytes(uc.mem_read(S["bench_img"], 3 * 262144)), io=bytes(uc.mem_read(S["io"], 0x2000)), pal=bytes(uc.mem_read(0x05000000, 0x1000)), oam=bytes(uc.mem_read(0x07000000, 0x1000)),
        vram={a: bytes(uc.mem_read(a, s)) for a, s in ((0x06000000, 0x80000), (0x06200000, 0x20000), (0x06400000, 0x40000), (0x06600000, 0x20000), (0x06800000, 0xA4000))},
        gx=b"".join(g[(i & 0xFFFFF) * 8:(i & 0xFFFFF) * 8 + 8] for i in range(start, n)), scene=bytes(uc.mem_read(rd(S["gx_ready"]), 20 + 12288 * 28 + 65536 + 1024 * 20)) if rd(S["gx_ready"]) else b"", banks=bytes(uc.mem_read(S["bank_log"], m * 12))),
        open(os.path.join(here, "..", "build", f"dump_{os.environ.get('TAG', '')}{x}.bin"), "wb"))
# DATE=yymmddwwhhmmss00: the clock the game sees, ww = weekday
PEEK = [k for k in os.environ.get("PEEK", "").split(",") if k]  # PEEK=name,name: these words, every 5 frames
TRACK = int(os.environ.get("TRACK", 0))
SCENE = 20 + 12288 * 28 + 65536 + 1024 * 20 + 4 + 4096 * 8
def cracks(frame, matched):  # CRACKS=1: corners shared by two pieces that the picture in between would pull apart
    import numpy as np
    if not matched: return print("cracks", frame, "cut")
    q = rd(S["gx_ready"]); n = rd(q)
    if os.environ["CRACKS"] != "1": open(os.path.join(here, "..", "build", f"pair_{os.environ['CRACKS']}_{frame}.bin"), "wb").write(bytes(uc.mem_read(q, SCENE)) + bytes(uc.mem_read(S["bench_from"], n * 24)))
    v = np.frombuffer(bytes(uc.mem_read(q + 20, n * 28)), "<f4").reshape(n, 7)[:, :4]
    f = np.frombuffer(bytes(uc.mem_read(S["bench_from"], n * 24)), "<f4").reshape(n, 6)[:, :4]
    ok = (v[:, 3] > .05) & (f[:, 3] > .05) & (np.abs(v[:, 0]) < 1.3 * v[:, 3]) & (np.abs(v[:, 1]) < 1.1 * v[:, 3]); v, f = v[ok], f[ok]
    if not len(v): return
    k = np.round(v * 2048).astype(np.int64); _, g = np.unique(k, axis=0, return_inverse=True); g = g.ravel()
    m = (v + f) / 2; px = np.stack([m[:, 0] / m[:, 3] * 160, m[:, 1] / m[:, 3] * 120], 1)
    lo, hi = np.full((g.max() + 1, 2), 1e9), np.full((g.max() + 1, 2), -1e9)
    np.minimum.at(lo, g, px); np.maximum.at(hi, g, px); d = (hi - lo).max(1)
    mv = np.abs(v[:, :2] / v[:, 3:] - f[:, :2] / f[:, 3:]).max(1) * 120
    print("cracks", frame, "corners", len(d), "apart >0.5px", int((d > .5).sum()), ">3px", int((d > 3).sum()), "worst %.1f" % d.max(), "moved median %.1f max %.1f" % (np.median(mv), mv.max()))
# frame:length:Sx_y is the circle pad, about 150 at the rim
# INPUT="frame:length:A,frame:length:x/y": hold a button or touch a DS pixel
KEYS = "A B SELECT START RIGHT LEFT UP DOWN R L X Y CLEFT CRIGHT CUP CDOWN PRIGHT PLEFT PUP PDOWN".split(); INPUT = []
for x in os.environ.get("INPUT", "").split(","):
    if x: a, n, v = x.split(":"); INPUT.append((int(a), int(n), tuple(map(int, v.split("/"))) if "/" in v else ("S", *map(int, v[1:].split("_"))) if "_" in v else 1 << KEYS.index(v)))
def symbol(a):
    n = max((v, k) for k, v in S.items() if v <= a and not k.startswith("$")) if a >= 0x100000 and a < 0xF00000 else (a, hex(a))
    return f"{n[1]}+{a - n[0]:x}"
import wave
HWSIZE = int(os.environ.get('HWSIZE', 72))
WAV = wave.open(os.environ["WAV"], "wb") if os.environ.get("WAV") else None  # WAV=file: record the sound
if WAV: WAV.setnchannels(2); WAV.setsampwidth(2); WAV.setframerate(32728)
def on_svc(uc, no, _):
    pc = uc.reg_read(UC_ARM_REG_PC)
    if no != 2: print("!! exception", no, f"at {pc:08x}"); clock["stop"] = True; uc.emu_stop(); return
    n = rd(pc - 4) & 0xFFFFFF; r = [uc.reg_read(x) for x in GR[:3]]
    if n == 0x70:
        uc.ctl_flush_tb(); clock["syncs"] = clock.get("syncs", 0) + 1
        if STALE: snap[:] = uc.mem_read(0x01FF8000, 0x408000)
    elif n == 0x71: advance(min(FRAME - clock["ticks"] % FRAME, 32768))
    elif n == 0x72: uc.reg_write(UC_ARM_REG_R0, clock["frames"])
    elif n == 0x73: uc.reg_write(UC_ARM_REG_R0, clock["ticks"] & 0xFFFFFFFF); uc.reg_write(UC_ARM_REG_R1, clock["ticks"] >> 32)
    elif n == 0x74: uc.mem_write(r[0], bytes.fromhex(os.environ.get("DATE", "0606150410300000")))
    elif n == 0x75:
        s = bytes(uc.mem_read(r[0], 60)).split(b"\0")[0].decode(); logs[(s, r[1], r[2])] += 1
    elif n == 0x78:
        open(os.path.join(here, "..", "build", f"{os.environ.get('TAG', '')}acww.sav"), "wb").write(uc.mem_read(S["core_save"], 0x40000)); print("save written at frame", clock["frames"])
    elif n == 0x79:
        if WAV: WAV.writeframes(bytes(uc.mem_read(r[0], r[1] * 4)))
        clock["made"] = clock.get("made", 0) + r[1]
        if os.environ.get("RINGLOG") and clock["frames"] > int(os.environ["RINGLOG"]):  # looping channels near their wrap
            for c in range(16):
                h = struct.unpack("<8B7I", uc.mem_read(S["hw"] + c * HWSIZE, 36)); on, loop, fmt = h[0], h[1], h[2]
                data, la, end, pos, frac, tim = h[8:14]
                if on and loop and fmt < 2 and end < 4000 and (pos < 40 or pos > end - 40):
                    b = 1 + fmt; g = lambda i: int.from_bytes(uc.mem_read(data + i * b, b), "little", signed=True)
                    print("ring", clock["made"], "ch", c, "fmt", fmt, "loop", la, "end", end, "pos", pos, "frac", frac, tim, "tail", [g(i) for i in range(end - 4, end + 2)], "head", [g(i) for i in range(la, la + 5)])
    elif n == 0x7a:
        if os.environ.get("CRACKS"): cracks(clock["frames"], struct.unpack("<4I", uc.mem_read(r[0], 16))[0])
        if os.environ.get("HOLD"): io = S["io"]; print("hold", clock["frames"], rd(S["bench_hold"]), "A %08x B %08x pow %04x bright %04x win %08x" % (rd(io), rd(io + 0x1000), rd(io + 0x304) & 0xFFFF, rd(io + 0x6C) & 0xFFFF, rd(io + 0x48)), "player %08x talk %x cntA %08x %08x cntB %08x %08x bld %08x %08x" % (rd(0x021D085C), rd(rd(0x021D085C) + 0x7EC) if 0x2000000 < rd(0x021D085C) < 0x23F0000 else 0, rd(io + 8), rd(io + 12), rd(io + 0x1008), rd(io + 0x100C), rd(io + 0x50), rd(io + 0x1050)))
        if os.environ.get("TWEEN"): m, v, p, _ = struct.unpack("<4I", uc.mem_read(r[0], 16)); print("tween", clock["frames"], "matched", m, "of", v, "pieces", p)
    elif n == 0x77: print("loaded:", r[0])
    else:
        if n == 0x76:
            g = struct.unpack("<17I", uc.mem_read(r[2], 68))
            print(f"!! real fault: address {r[1]:08x} pc {g[15]:08x} lr {g[14]:08x} sp {g[13]:08x} regs", " ".join(f"{x:x}" for x in g[:13]))
        else: print(f"!! game reached 3DS kernel call {n:#x} at {pc:08x}")
        clock["stop"] = True; uc.emu_stop()
uc.hook_add(UC_HOOK_INTR, on_svc)
# STALE=1: act like a real instruction cache. Report code that runs after changing without a cache sync.
STALE = bool(os.environ.get("STALE")); snap = bytearray(0x408000); stale = {}
def on_code(uc, a, n, _):
    o = a - 0x01FF8000
    if a not in stale and uc.mem_read(a, n) != snap[o:o + n]:
        stale[a] = (clock["frames"], uc.reg_read(UC_ARM_REG_LR))
if STALE: uc.hook_add(UC_HOOK_BLOCK, on_code, begin=0x01FF8000, end=0x023FFFFF)
bad = {}
uc.hook_add(UC_HOOK_MEM_INVALID, lambda uc, t, a, s, v, _: bad.update(a=a) or False)
seen = collections.Counter()
PROF = os.environ.get("PROF")  # PROF=1: instructions by function of the port and by region of the game, printed at the end
if PROF:
    import bisect, atexit
    prof = collections.Counter(); fn = sorted((v & ~1, k) for k, v in S.items() if 0x100000 <= v < 0x180000 and not k.startswith("$")); fa = [x[0] for x in fn]
    uc.hook_add(UC_HOOK_BLOCK, lambda uc, a, n, _: prof.__setitem__(a, prof[a] + n))
    def report():
        c = collections.Counter(); f0 = clock["frames"]
        for a, n in prof.items():
            if 0x100000 <= a < 0x180000: c[fn[max(bisect.bisect_right(fa, a) - 1, 0)][1]] += n // 4
            else: c["GAME " + ("stubs" if a < 0x1ff8000 else "itcm" if a < 0x2000000 else "ram")] += n // 3
        t = c.total(); print("PROF total", t)
        for k, n in c.most_common(22): print("PROF %5.1f%% %9d %s" % (n * 100 / t, n, k))
    atexit.register(report)
if os.environ.get("BLOCKS"): uc.hook_add(UC_HOOK_BLOCK, lambda uc, a, n, _: seen.update((a,)))
uc.reg_write(UC_ARM_REG_C1_C0_2, 0xF << 20); uc.reg_write(UC_ARM_REG_FPEXC, 0x40000000)  # floating point on
uc.reg_write(UC_ARM_REG_CPSR, 0x10); uc.reg_write(UC_ARM_REG_SP, 0x0F010000)
SPEED = int(os.environ.get("SPEED", 2))   # instructions per DS bus cycle; about 20 matches a New 3DS
import random; JITTER = int(os.environ.get("JITTER", 0)); rng = random.Random(JITTER)
masks = collections.Counter()
NUDGE = os.environ.get("NUDGE", "1") == "1"
def fault(kind, far):
    """What the 3DS kernel does: save state on the handler stack and enter the handler."""
    regs = [uc.reg_read(x) for x in GR]
    top = 0x0F020000 - 68; uc.mem_write(top, struct.pack("<17I", *regs)); uc.mem_write(top - 24, struct.pack("<6I", kind, 0, far, 0, 0, 0))
    uc.reg_write(UC_ARM_REG_CPSR, 0x10); uc.reg_write(UC_ARM_REG_SP, top - 24)
    uc.reg_write(UC_ARM_REG_R0, top - 24); uc.reg_write(UC_ARM_REG_R1, top); uc.reg_write(UC_ARM_REG_PC, S["trap_entry"])
spin = collections.Counter(); clock["tf"] = 0
pc, t0, SLICE = entry, time.time(), int(os.environ.get("SLICE", 40000))
# SAVE=frame:name keeps the whole machine in build/state_<name>.bin; LOAD=name goes on from there (same core.elf only)
SAVE = os.environ.get("SAVE", "").split(":"); LOAD = os.environ.get("LOAD")
REGIONS = [(a, b + 1 - a) for a, b, _ in uc.mem_regions() if a != 0x10000000]
XR = GR[:16] + [UC_ARM_REG_CPSR, UC_ARM_REG_FPSCR] + [UC_ARM_REG_D0 + i for i in range(16)]
import hashlib, pickle, zlib
def state(name): return os.path.join(here, "..", "build", f"state_{name}.bin")
def rom_changes():  # what the port has written into its copy of the ROM
    now = bytes(uc.mem_read(0x10000000, len(rom)))
    return [(0x10000000 + i, zlib.compress(now[i:i + 0x4000], 1)) for i in range(0, len(rom), 0x4000) if now[i:i + 0x4000] != rom[i:i + 0x4000]]
def save_state(name):
    pickle.dump((hashlib.md5(elf).digest(), {k: clock[k] for k in ("ticks", "frames")}, pc, [uc.reg_read(x) for x in XR],
                 [(a, zlib.compress(bytes(uc.mem_read(a, n)), 1)) for a, n in REGIONS] + rom_changes()), open(state(name), "wb")); print("saved", name, "at frame", clock["frames"])
if LOAD:
    tag, ck, pc, regs, mem = pickle.load(open(state(LOAD), "rb"))
    if tag != hashlib.md5(elf).digest(): sys.exit("!! this save point belongs to another build of core.elf")
    for a, d in mem: uc.mem_write(a, zlib.decompress(d))
    for x, v in zip(XR, regs): uc.reg_write(x, v)
    clock.update(ck); clock["tf"] = ck["frames"]; uc.ctl_flush_tb()
WATCH = os.environ.get("WATCH")  # WATCH=from-to[r]: which code writes (or reads) there
if WATCH:
    wa, wb = (int(x, 16) for x in WATCH.rstrip("rx").split("-")); wseen = collections.Counter()
    def on_watch(uc, t, a, n, v, _):
        wseen[(uc.reg_read(UC_ARM_REG_PC), uc.reg_read(UC_ARM_REG_LR), n)] += 1
        if wseen.total() <= int(os.environ.get("WN", 6)): print(f"watch frame {clock['frames']} {a:08x} size {n} value {v:x}", " ".join(f"{uc.reg_read(x):x}" for x in GR[:15]))
    uc.hook_add(UC_HOOK_MEM_READ if WATCH.endswith("r") else UC_HOOK_MEM_WRITE, on_watch, begin=wa, end=wb)
if os.environ.get("MTX"):  # MTX=frame: every position matrix used from that frame on, for one picture -> build/mtx.pkl
    mtx = []
    def on_begin(uc, t, a, n, v, _):
        if clock["frames"] >= int(os.environ["MTX"]) and len(mtx) < 6000: mtx.append((rd(S["cur"]), uc.reg_read(UC_ARM_REG_LR), bytes(uc.mem_read(S["pos"], 64)), bytes(uc.mem_read(S["proj"], 64))))
    uc.hook_add(UC_HOOK_MEM_WRITE, on_begin, begin=S["clip"] + 60, end=S["clip"] + 63)
if "snd_silent" in S: uc.mem_write(S["snd_silent"], b"\0" if WAV else b"\1")
POKE = [x.split(":") for x in os.environ.get("POKE", "").split(",") if x]  # POKE=frame:symbol or address:value, in hex
while clock["frames"] < FRAMES and time.time() - t0 < SECONDS and not clock["stop"]:
    while POKE and clock["frames"] >= int(POKE[0][0]): _, w, v = POKE.pop(0); uc.mem_write(S.get(w) or int(w, 16), struct.pack("<I", int(v, 16)))
    if len(SAVE) == 2 and clock["frames"] >= int(SAVE[0]): save_state(SAVE[1]); SAVE = []
    try:
        if JITTER and clock["frames"] >= 190: SLICE = rng.randrange(20, 6000)
        if JITTER and clock["frames"] >= 190 and rng.random() < float(os.environ.get("JP", 0.3)): clock["ticks"] += rng.randrange(FRAME)  # a frame may start at any moment
        uc.emu_start(pc, 0xFFFFFFFC, count=SLICE); advance(SLICE // SPEED)
        if rd(S["core_stats"]) == clock.get("t"):
            spin[uc.reg_read(UC_ARM_REG_PC)] += 1
            if clock["frames"] - clock["tf"] >= 20: print("!! STUCK: 20 frames without a hardware access, at", [f"{a:08x}" for a in spin], f"lr {uc.reg_read(UC_ARM_REG_LR):08x}"); break
        else: clock["t"] = rd(S["core_stats"]); clock["tf"] = clock["frames"]; spin.clear()
    except UcError as e:
        p = uc.reg_read(UC_ARM_REG_PC); far = bad.get("a", 0); regs = [uc.reg_read(x) for x in GR]
        if e.errno not in (UC_ERR_READ_UNMAPPED, UC_ERR_WRITE_UNMAPPED):
            print("!!", e, "pc", symbol(p), "lr", symbol(regs[14])); break
        traps[p] += 1; advance(60); recent.append((p, rd(S["core_mask"]), rd(S["core_mode"]), rd(S["irq_flags"])))
        if p in (0x01FFA200, 0x01FFA208, 0x01FFA20C): masks[(hex(p), rd(S["core_mask"]), rd(S["core_mode"]))] += 1
        if p == 0x02117E6C:
            m = regs[2]; msgs.append((m & 31, m >> 6, clock["frames"], rd(rd(S["save_args"]) + 0xC) if m & 31 == 11 and rd(S["save_args"]) else 0))
        if p == 0x02115A14 or p == 0x021159C8: callers[regs[14]] += 1
        fault(1, far)
    p = uc.reg_read(UC_ARM_REG_PC)
    if NUDGE and p >= 0x01FF8000 and p < 0x02400000 and rd(S["core_kick"]) and not rd(S["core_mask"]) and not clock["stop"]:
        fault(0, p); clock["nudges"] = clock.get("nudges", 0) + 1
    pc = uc.reg_read(UC_ARM_REG_PC) | (1 if uc.reg_read(UC_ARM_REG_CPSR) & 0x20 else 0)
if os.environ.get("MTX"): __import__("pickle").dump(mtx, open(os.path.join(here, "..", "build", "mtx.pkl"), "wb")); print("matrices", len(mtx))
st = struct.unpack("<11I", uc.mem_read(S["core_stats"], 44))
print(f"{time.time()-t0:.1f}s, {clock['frames']} frames, at {symbol(pc & ~1)}, lr {uc.reg_read(UC_ARM_REG_LR):08x}, mask {rd(S['core_mask']):x} mode {rd(S['core_mode']):x}")
print("stats:", dict(zip("traps frames swaps gx_words card_reads irqs switches bank_writes last_pc".split(), st[:8] + (hex(st[8]),))), "waits", st[9], "caught by the system", st[10], "sites", rd(S["n_sites"]))
print("game's frame counter:", rd(0x021CB3DC), " IE", hex(rd(S["io"] + 0x210)), "IF", hex(rd(S["irq_flags"])), "IME", rd(S["io"] + 0x208) & 1)
print("nudges:", clock.get("nudges", 0))
print("DMA set-up (pc, mask, mode):", dict(masks))
if clock["frames"] - clock["tf"] >= 15: print("before the hang:", " ".join(f"{a:08x}/{m:x}/{o:x}/{i:x}" for a, m, o, i in recent), "GX state", [hex(rd(0x027E0414 + 4 * i)) for i in range(8)])
print("log:", *[f"\n   {k[0]} {k[1]:x} {k[2]:x} x{v}" for k, v in logs.most_common(15)])
late = sum(n for a, n in traps.items()); print("left with the system:", " ".join(f"{a:08x}x{n}" for a, n in traps.most_common(24) if n > 2))
print("busiest traps:", " ".join(f"{a:08x}x{n}" for a, n in traps.most_common(12)))
print("messages by channel:", dict(collections.Counter(m[0] for m in msgs)), "last:", " ".join(f"{t}:{d:x}@{f}/{x:x}" for t, d, f, x in msgs[-12:]))
runs = []
for t, d, f, x in msgs:
    if t == 11 and d < 16:
        if runs and runs[-1][0] == d and runs[-1][2] + 0x100 == x: runs[-1][2] = x
        else: runs.append([d, x, x, f])
print("save chip runs:", " ".join(f"{d}:{a:x}-{b:x}@{f}" for d, a, b, f in runs[:14]), len(runs))
print("DMA stop callers:", {hex(k): v for k, v in callers.most_common(5)})
if seen: print("main loop passes:", seen[0x0206D62C])
if STALE: print(f"cache syncs {clock.get('syncs')}; blocks run without a sync: {len(stale)}", " ".join(f"{a:08x}@{f}" for a, (f, l) in list(stale.items())[:40]))

if WATCH: print("watch:", *[f"\n   pc {k[0]:08x} lr {k[1]:08x} size {k[2]} x{v}" for k, v in wseen.most_common(25)])
