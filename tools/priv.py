"""List instructions a 3DS app cannot run as-is: CP15, MSR/MRS, LDM^/STM^, SVC. usage: python -I priv.py"""
import glob, json, os, re, struct, sys
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(root, "tools", "pylib"))
from capstone import *
cmap = json.load(open(os.path.join(root, "build", "codemap.json")))
BASE = {"arm9": 0x02000000, "autoload0": 0x01FF8000, "autoload1": 0x027E0000, "autoload2": 0x020E7500}
mods = {}
for p in glob.glob(os.path.join(root, "build", "extracted", "*.bin")):
    n = os.path.basename(p)[:-4]
    if n in BASE: mods[n] = (BASE[n], open(p, "rb").read())
    elif n.startswith("ov"): mods[n[:5]] = (int(n[-8:], 16), open(p, "rb").read())
starts = {}
for k in cmap:
    m, a = k.split(":"); starts.setdefault(m, []).append(int(a, 16))
A, T = Cs(CS_ARCH_ARM, CS_MODE_ARM), Cs(CS_ARCH_ARM, CS_MODE_THUMB)
for m, ss in sorted(starts.items()):
    if m not in mods: print("no module", m); continue
    base, d = mods[m]; ss.sort()
    for i, s in enumerate(ss):
        e = min(ss[i + 1] if i + 1 < len(ss) else base + len(d), s + 0x2000); th = cmap[f"{m}:{s:08x}"]["thumb"]
        out = []
        for ins in (T if th else A).disasm(d[s - base:e - base], s):
            mn = ins.mnemonic
            if mn[:3] in ("mcr", "mrc", "msr", "mrs", "svc", "swp") or ins.op_str.endswith("^"):
                out.append(f"{ins.address:08x} {mn} {ins.op_str}")
            if (mn == "bx" and ins.op_str == "lr") and out and th: break
        if out: print(f"{m}:{s:08x} {'T' if th else 'A'} callers={len(cmap[f'{m}:{s:08x}']['callers'])} | " + "; ".join(out[:9]))
