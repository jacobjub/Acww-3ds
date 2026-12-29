"""patchtest.py <old save point> <new save point> [rounds]: runs game routines as they were (hardware = plain memory) and as patched by the
port, on the same random input, and compares every display register and the registers a caller may rely on."""
import os, pickle, random, struct, sys, zlib
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); sys.path.insert(0, os.path.join(root, "tools", "pylib"))
from unicorn import *; from unicorn.arm_const import *
elf = open(os.path.join(root, "src/port/test/core.elf"), "rb").read(); S = {}
shoff, = struct.unpack_from("<I", elf, 32); shes, shn = struct.unpack_from("<HH", elf, 46)
secs = [struct.unpack_from("<10I", elf, shoff + shes * i) for i in range(shn)]
for s in secs:
    if s[1] == 2:
        st = secs[s[6]]
        for o in range(s[4], s[4] + s[5], 16):
            n, v = struct.unpack_from("<II", elf, o); S[elf[st[4] + n:elf.index(b"\0", st[4] + n)].decode()] = v
R = [UC_ARM_REG_R0 + i for i in range(13)] + [UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_CPSR]
STOP = 0x02000660
def machine(name, plain):
    uc = Uc(UC_ARCH_ARM, UC_MODE_ARM); uc.ctl_set_cpu_model(UC_CPU_ARM_11MPCORE)
    for a, z in pickle.load(open(os.path.join(root, "build", f"state_{name}.bin"), "rb"))[4]:
        d = zlib.decompress(z); uc.mem_map(a, len(d)); uc.mem_write(a, d)
    if plain: # put the original instructions back (build 13's site list: pc, op, stub)
        uc.mem_map(0x04000000, 0x2000)
        at = struct.unpack("<I", uc.mem_read(0x01F8000C, 4))[0]
        while (q := struct.unpack("<3I", uc.mem_read(at, 12)))[0]:
            if q[2]: uc.mem_write(q[0] & ~1, struct.pack("<I", q[1]))
            at += 12
    else: uc.mem_write(S["core_mask"], struct.pack("<I", 0x80))
    uc.reg_write(UC_ARM_REG_C1_C0_2, 0xF << 20); uc.reg_write(UC_ARM_REG_FPEXC, 0x40000000)
    return uc
old, new = machine(sys.argv[1], True), machine(sys.argv[2], False); bad = {}; count = [0, 0]
clean = {}
def svc(uc, no, _):
    n = int.from_bytes(uc.mem_read(uc.reg_read(UC_ARM_REG_PC) - 4, 4), "little") & 0xFFFFFF
    if n == 0x70: uc.ctl_flush_tb()
    elif n in (0x72, 0x73): uc.reg_write(UC_ARM_REG_R0, 0); uc.reg_write(UC_ARM_REG_R1, 0)
    elif n != 0x75: print("svc", hex(n)); uc.emu_stop()
new.hook_add(UC_HOOK_INTR, svc); new.hook_add(UC_HOOK_MEM_INVALID, lambda uc, t, a, s, v, _: bad.update(a=a) or False)
def run(uc, fn, args, keep, plain):
    for r, v in zip(R[:12], args + keep): uc.reg_write(r, v)
    uc.reg_write(UC_ARM_REG_CPSR, 0x30); uc.reg_write(UC_ARM_REG_SP, 0x027E2F00); uc.reg_write(UC_ARM_REG_LR, STOP | 1); pc = fn | 1
    for _ in range(500):
        try: uc.emu_start(pc, STOP, count=200000); break
        except UcError as e:
            if plain or bad.get("a", 0) >> 24 != 4: raise SystemExit(f"!! {e} pc {uc.reg_read(UC_ARM_REG_PC):08x} at {bad}")
            count[1] += 1; regs = [uc.reg_read(x) for x in R]; top = 0x0F020000 - 68
            uc.mem_write(top, struct.pack("<17I", *regs)); uc.mem_write(top - 24, struct.pack("<6I", 1, 0, bad["a"], 0, 0, 0))
            uc.reg_write(UC_ARM_REG_CPSR, 0x10); uc.reg_write(UC_ARM_REG_SP, top - 24); uc.reg_write(UC_ARM_REG_R0, top - 24); uc.reg_write(UC_ARM_REG_R1, top); pc = S["trap_entry"]
    assert uc.reg_read(UC_ARM_REG_PC) & ~1 == STOP, hex(uc.reg_read(UC_ARM_REG_PC))
    io = bytes(uc.mem_read(0x04000000 if plain else S["io"], 0x70) + uc.mem_read(0x04001000 if plain else S["io"] + 0x1000, 0x70))
    return io, [uc.reg_read(x) for x in R[4:12] + [UC_ARM_REG_SP]], bytes(uc.mem_read(0x05000000, 2) + uc.mem_read(0x05000400, 2)), bytes(uc.mem_read(0x0213C6F0, 0xA0))
rng = random.Random(5); fails = 0; N = int(sys.argv[3]) if len(sys.argv) > 3 else 300
for i in range(N):
    fn = (0x0200187C, 0x0200187C, 0x0200187C, 0x02001D04, 0x0200226C, 0x02002398, 0x020AB448, 0x020B9678)[i % 8]
    blob = bytearray(rng.randbytes(0xA0))                     # the scroll values and the flags that say which changed
    if i % 8 == 0: blob[0x81] = 1 << rng.randrange(8)       # one thing changed, as when a single layer scrolls
    for u in (old, new): u.mem_write(0x0213C6F0, bytes(blob)); u.mem_write(0x021EFC0C, bytes(blob[:2])); u.mem_write(0x021EFA8A, bytes(blob[2:4]))
    regs = bytearray(rng.randbytes(0x70)), bytearray(rng.randbytes(0x70)); regs[0][4:8] = regs[1][4:8] = bytes(4)
    for k in (0, 1):
        old.mem_write(0x04000000 + 0x1000 * k, bytes(regs[k])); new.mem_write(S["io"] + 0x1000 * k, bytes(regs[k]))
    args = [rng.randrange(9), rng.randrange(4), rng.randrange(32), rng.randrange(8)]; keep = [rng.getrandbits(32) for _ in range(8)]
    a, b = run(old, fn, args, keep, True), run(new, fn, args, keep, False); count[0] += 1
    if a != b:
        fails += 1
        if fails < 6: print(f"DIFFERENT {fn:08x} args {args}", [k for k in range(4) if a[k] != b[k]], [(hex(k), a[0][k], b[0][k]) for k in range(len(a[0])) if a[0][k] != b[0][k]][:8])
print(f"{count[0]} runs, {fails} different, {count[1]} first-time catches")
