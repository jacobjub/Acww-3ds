"""Disassemble named functions using codemap.json.
usage: python -I dis.py <extracted dir> <codemap.json> <module:addr> [...]"""
import glob
import json
import os
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "pylib"))
from capstone import CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB, Cs

src, cmap = sys.argv[1], json.load(open(sys.argv[2]))
BASE = {"arm9": 0x02000000, "autoload0": 0x01FF8000,
        "autoload1": 0x027E0000, "autoload2": 0x020E7500}
starts = {}
for k in cmap:
    m, a = k.split(":")
    starts.setdefault(m, []).append(int(a, 16))

for key in sys.argv[3:]:
    mod, a = key.split(":")
    addr = int(a, 16)
    if mod in BASE:
        base, path = BASE[mod], os.path.join(src, mod + ".bin")
    else:
        path = glob.glob(os.path.join(src, mod + "_*.bin"))[0]
        base = int(path[-12:-4], 16)
    data = open(path, "rb").read()
    f = cmap[key]
    end = min([s for s in starts[mod] if s > addr] + [addr + 0x400, base + len(data)])
    print(f"\n== {key} {'thumb' if f['thumb'] else 'arm'} callers={f['callers'][:6]}")
    md = Cs(CS_ARCH_ARM, CS_MODE_THUMB if f["thumb"] else CS_MODE_ARM)
    md.skipdata = True
    for i in md.disasm(data[addr - base:end - base], addr):
        note = ""
        if i.mnemonic.startswith("ldr") and "[pc" in i.op_str:
            imm = int(i.op_str.split("#")[1].rstrip("]"), 0) if "#" in i.op_str else 0
            t = (i.address + (4 if f["thumb"] else 8) & ~3) + imm - base
            if 0 <= t <= len(data) - 4:
                note = f"   ; ={struct.unpack_from('<I', data, t)[0]:08x}"
        print(f"  {i.address:08x} {i.mnemonic:7} {i.op_str}{note}")
