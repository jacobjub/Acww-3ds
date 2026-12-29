"""Map functions, call graph and hardware access in the extracted modules.
usage: python -I mapcode.py <extracted dir> <report.json>
Overlays share addresses, so functions are keyed by (module, address)."""
import json
import os
import re
import struct
import sys
from collections import Counter, defaultdict

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "pylib"))
from capstone import CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB, Cs
from capstone.arm import ARM_OP_IMM, ARM_OP_MEM, ARM_REG_PC

src, report = sys.argv[1:3]
AUTO = {"autoload0": 0x01FF8000, "autoload1": 0x027E0000, "autoload2": 0x020E7500}
mods = {}
for f in sorted(os.listdir(src)):
    name = f[:-4]
    data = open(os.path.join(src, f), "rb").read()
    if name == "arm9":
        # Past 0x020E7500 the image only holds the autoload blocks' source copy.
        mods[name] = (0x02000000, data[:0xE7500])
    elif name in AUTO:
        if data:
            mods[name] = (AUTO[name], data)
    elif m := re.fullmatch(r"(ov\d+)_([0-9a-f]{8})", name):
        mods[m[1]] = (int(m[2], 16), data)

STATIC = [m for m in mods if not m.startswith("ov")]
md = {0: Cs(CS_ARCH_ARM, CS_MODE_ARM), 1: Cs(CS_ARCH_ARM, CS_MODE_THUMB)}
for c in md.values():
    c.detail = True


def find(addr, prefer):
    for m in [prefer] + STATIC:
        b, d = mods[m]
        if b <= addr < b + len(d):
            return m
    return None


def block(a):
    r = a & 0xFFFFFF
    if a >= 0x04001000:
        return "2D-B"
    for end, n in ((0x04, "DISPCNT"), (0x08, "DISPSTAT/VCOUNT"), (0x60, "2D-A"),
                   (0x64, "DISP3DCNT"), (0xB0, "2D-A"), (0x100, "DMA"),
                   (0x130, "timers"), (0x180, "keys"), (0x1A0, "IPC"),
                   (0x204, "card"), (0x208, "EXMEM"), (0x240, "IRQ"),
                   (0x280, "VRAM"), (0x2C0, "math"), (0x320, "power/other"),
                   (0x700, "3D")):
        if r < end:
            return n
    return "other"


funcs = {}


def walk(mod, addr, thumb):
    """Recursive descent through one function."""
    base, data = mods[mod]
    seen, work = set(), [addr]
    calls, lits, special, swis = set(), set(), Counter(), Counter()
    bound = None
    while work:
        pc = work.pop()
        prev = ''
        while pc not in seen and base <= pc < base + len(data) - 1:
            ins = next(md[thumb].disasm(data[pc - base:pc - base + 4], pc, 1), None)
            if ins is None:
                special["undecodable"] += 1
                break
            seen.add(pc)
            mn, ops = ins.mnemonic, ins.operands
            if mn == "cmp" and ops[1].type == ARM_OP_IMM:
                bound = (pc, ops[1].imm)
            # Thumb switch: add rX, pc / bx rX, then signed halfword offsets.
            if thumb and mn == "bx" and ins.op_str != "lr" and prev == "add " + ins.op_str + ", pc":
                if bound and pc - bound[0] < 0x20 and bound[1] < 512:
                    special["switch"] += 1
                    for i in range(bound[1] + 1):
                        o = pc + 2 - base + 2 * i
                        if o + 2 <= len(data):
                            work.append(pc + 2 + struct.unpack_from("<h", data, o)[0] & ~1)
                else:
                    special["switch_unresolved"] += 1
            # ARM switch: addls pc, pc, rX, lsl #2, then a table of branches.
            if not thumb and mn.startswith("add") and ins.op_str.startswith("pc, pc,"):
                if bound and pc - bound[0] < 0x20 and bound[1] < 512:
                    special["switch"] += 1
                    work.extend(pc + 8 + 4 * i for i in range(bound[1] + 1))
                else:
                    special["switch_unresolved"] += 1
            prev = mn + " " + ins.op_str
            nxt = pc + ins.size
            cond = ins.cc not in (0, 15)
            if mn.startswith(("mcr", "mrc")):
                special["cp15"] += 1
            elif mn.startswith("msr"):
                special["msr"] += 1
            elif mn.startswith("svc"):
                swis[ops[0].imm] += 1
            elif mn.startswith("ldr"):
                o = ops[1]
                if o.type == ARM_OP_MEM and o.mem.base == ARM_REG_PC and not o.mem.index:
                    t = (pc + (4 if thumb else 8) & ~3) + o.mem.disp
                    if base <= t <= base + len(data) - 4:
                        lits.add(struct.unpack_from("<I", data, t - base)[0])
            elif mn == "mov" and len(ops) == 2 and ops[1].type == ARM_OP_IMM:
                v = ops[1].imm & 0xFFFFFFFF
                if 0x04000000 <= v < 0x04001100:
                    lits.add(v)
            if mn[:2] == "bl" and mn[:3] not in ("blt", "ble", "bls", "blo") and ops[0].type == ARM_OP_IMM:
                x = mn.startswith("blx")
                calls.add((ops[0].imm & 0xFFFFFFFF, thumb ^ x))
            elif mn[0] == "b" and ops and ops[0].type == ARM_OP_IMM and mn[:3] not in ("bic", "bkp"):
                t = ops[0].imm & 0xFFFFFFFF
                if base <= t < base + len(data) and abs(t - addr) < 0x8000:
                    work.append(t)
                else:
                    calls.add((t, thumb))
                if not cond:
                    break
            elif not cond and (mn == "bx" or (mn.startswith(("pop", "ldm")) and "pc" in ins.op_str)
                               or (mn.startswith(("mov", "ldr")) and ins.op_str.startswith("pc"))):
                break
            pc = nxt
    return dict(size=len(seen), calls=calls, lits=lits, special=special, swi=swis)


queue = []


def add(addr, thumb, prefer):
    m = find(addr, prefer)
    if m and (m, addr) not in funcs:
        funcs[m, addr] = None
        queue.append((m, addr, thumb))
    return m


def drain():
    while queue:
        m, a, t = queue.pop()
        f = funcs[m, a] = walk(m, a, t)
        f["thumb"] = t
        f["to"] = {(add(x, th, m), x) for x, th in f["calls"]}
        # Code pointers loaded from literal pools (callbacks, thread entries).
        for v in f["lits"]:
            looks_like_entry(v, m)


def looks_like_entry(v, prefer):
    th = v & 1
    m = find(v & ~1, prefer)
    if not m or (not th and v & 3):
        return
    b, d = mods[m]
    o = (v & ~1) - b
    if th and o + 2 <= len(d) and d[o + 1] == 0xB5:
        add(v & ~1, 1, prefer)
    elif not th and o + 4 <= len(d) and d[o + 2:o + 4] == b"\x2d\xe9":
        add(v, 0, prefer)


add(0x02000800, 0, "arm9")
drain()
from_entry = len(funcs)
# Everything reached only through tables: seed from prologues ARM/Thumb.
for m, (b, d) in mods.items():
    for o in range(0, len(d) - 3, 4):
        w = struct.unpack_from("<I", d, o)[0]
        if w & 1 or w >> 24 in (1, 2):
            looks_like_entry(w, m)
drain()

callers = defaultdict(set)
for k, f in funcs.items():
    for t in f["to"]:
        if t[0]:
            callers[t].add(k)

hw = {}
for k, f in funcs.items():
    regs = sorted(v for v in f["lits"] if 0x04000000 <= v < 0x04001100)
    if regs:
        hw[k] = regs


def nm(k):
    return f"{k[0]}:{k[1]:08x}"


n = len(funcs)
print(f"modules {len(mods)}, functions {n} ({from_entry} reached from the entry point)")
print(f"instructions {sum(f['size'] for f in funcs.values())}; "
      f"Thumb functions {sum(f['thumb'] for f in funcs.values())}")
print(f"functions naming I/O registers: {len(hw)} ({100 * len(hw) / n:.1f}%)")
by_mod = Counter(k[0] for k in hw)
print("  by module:", dict(by_mod.most_common()))
bl = defaultdict(set)
for k, regs in hw.items():
    for r in regs:
        bl[block(r)].add(k)
for b_, s in sorted(bl.items(), key=lambda x: -len(x[1])):
    print(f"  {b_:16} {len(s):4} functions")
for s in ("cp15", "msr", "undecodable", "switch", "switch_unresolved"):
    ks = [k for k, f in funcs.items() if f["special"][s]]
    print(f"{s}: {len(ks)} functions, modules {dict(Counter(k[0] for k in ks))}")
sw = defaultdict(set)
for k, f in funcs.items():
    for i in f["swi"]:
        sw[i].add(k)
print("BIOS calls:", {hex(i): [nm(k) for k in sorted(s)][:3] for i, s in sorted(sw.items())})
print("most-called hardware functions:")
for k in sorted(hw, key=lambda k: -len(callers[k]))[:25]:
    print(f"  {nm(k)} callers {len(callers[k]):4}  " + ",".join(sorted({block(r) for r in hw[k]})))

json.dump({nm(k): dict(thumb=f["thumb"], size=f["size"],
                       calls=[nm(t) if t[0] else f"?:{t[1]:08x}" for t in sorted(f["to"], key=str)],
                       callers=[nm(c) for c in sorted(callers[k])],
                       lits=[f"{v:08x}" for v in sorted(f["lits"])],
                       special=dict(f["special"]), swi=dict(f["swi"]))
           for k, f in sorted(funcs.items())}, open(report, "w"), indent=0)
print("wrote", report)
