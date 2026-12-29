"""xref.py <save point> addr|"text" ...: where the game's memory holds this address (or the address of this text), and who calls it (Thumb bl / ARM bl)."""
import struct, sys, os
q = sys.argv[2:]; sys.argv = sys.argv[:2]; sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from sdis import m
O = 0x1ff8000; M = m[O]
def words(v):
    p = struct.pack("<I", v); o = []; i = M.find(p)
    while i >= 0:
        if i % 4 == 0: o.append(O + i)
        i = M.find(p, i + 1)
    return o
def calls(t):
    o = []
    H = struct.unpack(f"<{len(M)//2}H", M)
    for i in range(len(H) - 1):
        h, l = H[i], H[i + 1]
        if h >> 11 == 0x1E and l >> 11 in (0x1F, 0x1D):
            d = (h & 0x7FF) << 12 | (l & 0x7FF) << 1; d -= (d & 0x400000) << 1; a = O + i * 2
            if ((a + 4 + d) & (~3 if l >> 11 == 0x1D else ~1)) == t: o.append("t%x" % a)
        if i % 2 == 0 and l >> 8 == 0xEB:
            d = (h | (l & 0xFF) << 16) << 2; d -= (d & 0x2000000) << 1
            if O + i * 2 + 8 + d == t: o.append("a%x" % (O + i * 2))
    return o
for x in q:
    if x.startswith("/") or "." in x:
        i = M.find(x.encode()); a = O + i if i >= 0 else 0
        print(x, hex(a), [hex(w) for w in words(a)] if a else "not found")
    else:
        a = int(x, 16); print(x, "words", [hex(w) for w in words(a) + words(a | 1)][:20], "calls", calls(a & ~1)[:40])
