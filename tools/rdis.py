"""Raw disassembly of loaded code. usage: python -I rdis.py addr[t] [length] (t = Thumb)"""
import os, struct, sys
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(root, "tools", "pylib"))
from capstone import CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB, Cs
BASE = (("arm9", 0x02000000), ("autoload0", 0x01FF8000), ("autoload1", 0x027E0000), ("autoload2", 0x020E7500))
t = sys.argv[1].endswith("t"); addr = int(sys.argv[1].rstrip("t"), 16)
n = int(sys.argv[2], 0) if len(sys.argv) > 2 else 0x80
for m, b in reversed(BASE):
    d = open(os.path.join(root, "build", "extracted", m + ".bin"), "rb").read()
    if b <= addr < b + len(d): break
else: sys.exit("not in a loaded module")
md = Cs(CS_ARCH_ARM, CS_MODE_THUMB if t else CS_MODE_ARM); md.skipdata = True
for i in md.disasm(d[addr - b:addr - b + n], addr):
    note = ""
    if i.mnemonic.startswith("ldr") and "[pc, #" in i.op_str:
        try:
            a = (i.address + (4 if t else 8) & ~3) + int(i.op_str.split("#")[1].rstrip("]"), 0) - b
            note = f"   ; ={struct.unpack_from('<I', d, a)[0]:08x}"
        except Exception: pass
    print(f"{i.address:08x} {i.mnemonic:7} {i.op_str}{note}")
