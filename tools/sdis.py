"""sdis.py <save point> addr[t] [length]: disassemble the game's memory as it was at a save point (overlays included)."""
import os, pickle, struct, sys, zlib
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); sys.path.insert(0, os.path.join(root, "tools", "pylib"))
from capstone import CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB, Cs
m = {a: zlib.decompress(b) for a, b in pickle.load(open(os.path.join(root, "build", f"state_{sys.argv[1]}.bin"), "rb"))[4]}
def rd(a, n=4):
    for b, d in m.items():
        if b <= a < b + len(d): return int.from_bytes(d[a - b:a - b + n], "little")
if __name__ == "__main__":
    t = sys.argv[2].endswith("t"); addr = int(sys.argv[2].rstrip("t"), 16); n = int(sys.argv[3], 0) if len(sys.argv) > 3 else 0x80
    d = m[0x1ff8000][addr - 0x1ff8000:][:n]; md = Cs(CS_ARCH_ARM, CS_MODE_THUMB if t else CS_MODE_ARM); md.skipdata = True
    for i in md.disasm(d, addr):
        note = ""
        if i.mnemonic.startswith("ldr") and "[pc, #" in i.op_str:
            try: note = f"   ; ={rd((i.address + (4 if t else 8) & ~3) + int(i.op_str.split('#')[1].rstrip(']'), 0)):08x}"
            except Exception: pass
        print(f"{i.address:08x} {i.mnemonic:7} {i.op_str}{note}")
