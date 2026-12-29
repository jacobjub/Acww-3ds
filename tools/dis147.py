"""dis147.py: the overlay 147 routine whose hardware accesses cannot be patched one by one (from save t2)."""
import sys, os, pickle, zlib
H = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(H, "pylib"))
from capstone import *
a0, a1 = 0x02292D40, 0x02292DD0
for a, z in pickle.load(open(os.path.join(H, "..", "build", "state_t2.bin"), "rb"))[4]:
    d = zlib.decompress(z)
    if a <= a0 < a + len(d):
        c = d[a0 - a:a1 - a]
        print(c.hex())
        for i in range(0, len(c), 2):
            for x in Cs(CS_ARCH_ARM, CS_MODE_THUMB).disasm(c[i:i + 4], a0 + i, 1):
                print(f"{x.address:08x} {x.bytes.hex():8} {x.mnemonic} {x.op_str}")
