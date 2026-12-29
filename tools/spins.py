"""Find loops that only wait for memory to change (no stores, calls or progress): the game can hang there
unless interrupts get in. usage: python -I spins.py"""
import glob, json, os, sys
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(root, "tools", "pylib"))
from capstone import *
from capstone.arm import *
cmap = json.load(open(os.path.join(root, "build", "codemap.json")))
BASE = {"arm9": 0x02000000, "autoload0": 0x01FF8000, "autoload2": 0x020E7500}
mods = {}
for p in glob.glob(os.path.join(root, "build", "extracted", "*.bin")):
    n = os.path.basename(p)[:-4]
    if n in BASE: mods[n] = (BASE[n], open(p, "rb").read())
    elif n.startswith("ov"): mods[n[:5]] = (int(n[-8:], 16), open(p, "rb").read())
starts = {}
for k in cmap:
    m, a = k.split(":"); starts.setdefault(m, []).append(int(a, 16))
A, T = Cs(CS_ARCH_ARM, CS_MODE_ARM), Cs(CS_ARCH_ARM, CS_MODE_THUMB); A.detail = T.detail = True
for m, ss in sorted(starts.items()):
    if m not in mods: continue
    base, d = mods[m]; ss.sort()
    for i, s in enumerate(ss):
        e = min(ss[i + 1] if i + 1 < len(ss) else base + len(d), s + 0x4000); th = cmap[f"{m}:{s:08x}"]["thumb"]
        ins = list((T if th else A).disasm(d[s - base:e - base], s)); at = {x.address: j for j, x in enumerate(ins)}
        for j, x in enumerate(ins):
            if not (x.mnemonic[0] == "b" and x.mnemonic[:2] not in ("bl", "bx", "bi", "bk") or x.mnemonic in ("blt", "ble", "bls", "blo")) or not x.op_str.startswith("#"): continue
            t = int(x.op_str[1:], 16)
            if t > x.address or t not in at or j - at[t] > 14: continue
            body = ins[at[t]:j + 1]
            if any(y.mnemonic.startswith(("str", "stm", "push", "pop", "bl ", "bx", "blx", "svc", "mcr", "vst")) or y.mnemonic in ("bl", "blx") for y in body): continue
            if not any(y.mnemonic.startswith("ldr") for y in body) and len(body) > 1: continue
            # progress = a register both read and written in the loop by something other than a load
            prog = False
            for q, y in enumerate(body):
                r, w = y.regs_access(); r = set(r) - {ARM_REG_CPSR, ARM_REG_PC}; w = set(w) - {ARM_REG_CPSR, ARM_REG_PC}
                before = set()
                for z in body[:q]: before |= set(z.regs_access()[1])
                if (r & w) - before or y.writeback: prog = True
                # value carried round the loop
                later = set()
                for z in body[q:]: later |= set(z.regs_access()[1]) - {ARM_REG_CPSR, ARM_REG_PC}
                if (r - before) & later: prog = True
            if not prog: print(f"{m}:{s:08x} {'T' if th else 'A'} loop {t:08x}-{x.address:08x}: " + "; ".join(f"{y.mnemonic} {y.op_str}" for y in body))
