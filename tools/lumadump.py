"""Decode Luma3DS crash dumps. usage: python -I lumadump.py file.dmp..."""
import os, struct, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "pylib"))
from capstone import *
for p in sys.argv[1:]:
    d = open(p, "rb").read(); m = struct.unpack_from("<2I4H6I", d, 0)
    print(f"\n{os.path.basename(p)} {len(d)} bytes, magic {m[0]:08x} {m[1]:08x} v{m[3]}.{m[2]} ARM{m[4]} core {m[5]} type {m[6]} ({['FIQ','undefined instruction','prefetch abort','data abort'][m[6]] if m[6] < 4 else '?'})")
    total, rs, cs, ss, ads = m[7:12]; print("sizes total/regs/code/stack/extra:", total, rs, cs, ss, ads)
    o = 40; r = struct.unpack_from(f"<{rs//4}I", d, o); o += rs
    names = [f"r{i}" for i in range(13)] + ["sp", "lr", "pc", "cpsr", "dfsr", "ifsr", "far", "fpexc", "fpinst", "fpinst2"]
    print("  ".join(f"{n}={v:08x}" for n, v in zip(names, r)))
    code = d[o:o + cs]; o += cs; stack = d[o:o + ss]; o += ss; print("extra:", d[o:o + ads])
    th = r[16] >> 5 & 1
    if cs:
        base = r[15] - cs + (2 if th else 4); print("code dump", code.hex())
        for i in Cs(CS_ARCH_ARM, CS_MODE_THUMB if th else CS_MODE_ARM).disasm(code, base): print(f"  {i.address:08x} {i.mnemonic} {i.op_str}")
    print("stack:", " ".join(f"{x:08x}" for x in struct.unpack_from(f"<{min(ss, 256)//4}I", stack)))
