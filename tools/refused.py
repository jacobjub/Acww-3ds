"""refused.py <save points...>: hardware accesses in Thumb code that patch_site() could not patch (the rules of core.c, on the code in
memory). Finds `ldr rX, =04xxxxxx` followed by a load or store through rX. A place listed here goes through the kernel every time."""
import os, pickle, struct, sys, zlib
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
B = 0x1FF8000
def scan(name, m=None, lo=0x2000000, hi=0x2300000):
    m = m or {a: zlib.decompress(b) for a, b in pickle.load(open(os.path.join(root, "build", f"state_{name}.bin"), "rb"))[4]}[B]
    H = struct.unpack(f"<{len(m)//2}H", m); R = lambda a: H[(a - B) >> 1]; W = lambda a: R(a) | R(a + 2) << 16
    def lrpc(op):
        rm, rd = op >> 3 & 15, (op & 7) | (op >> 4 & 8)
        return op >> 10 == 0x11 and (rm >= 14 or (op >> 7 & 1 if op >> 8 & 3 == 3 else rd >= 14))
    def saved(a):
        for p in range(a - 2, max(a - 0x1000, 0x2000000), -2):
            h = R(p)
            if h >> 8 == 0xB5: return True
            if h >> 8 == 0xBD or h & 0xFF87 == 0x4700 or h == 0x4487: return False
            if h >> 10 == 0x11 and h >> 8 != 0x47 and (h >> 3 & 15 == 14 or (h & 7 | h >> 4 & 8) == 14): return False
        return False
    def joined(a):
        for p in range(a - 0x900, a + 0x900, 2):
            h = R(p)
            if h >> 12 == 13 and h >> 8 & 15 < 14 and p + 4 + ((h & 255 ^ 128) - 128) * 2 == a: return True
            if h >> 11 == 0x1C and p + 4 + ((h & 0x7FF ^ 0x400) - 0x400) * 2 == a: return True
        return False
    def after(a):
        n = R(a + 2); t, h = n >> 11, n >> 8
        return not (lrpc(n) or t in (0x14, 0x1D, 0x1F) or h in (0xB5, 0xB6, 0xBE, 0xDE, 0xDF)) and saved(a) and not joined(a + 2)
    def before(a):
        p = R(a - 2)
        return (p >> 13 <= 1 or p >> 10 == 0x10 or p >> 10 == 0x11 and p >> 8 != 0x47 or p >> 11 == 9) and not lrpc(p) and saved(a - 2) and not joined(a)
    out = {}; total = 0
    for a in range(lo, hi, 2):
        h = R(a)
        if h >> 11 != 9: continue
        lit = (a + 4 & ~3) + (h & 255) * 4
        if lit > 0x23FFFF0: continue
        v = W(lit)
        if v >> 24 != 4 or v & 0xFFFFFF > 0x1070: continue
        rx = h >> 8 & 7
        for p in range(a + 2, a + 40, 2):
            o = R(p)
            if o >> 13 == 3 or o >> 12 == 8:
                if o >> 3 & 7 == rx:
                    total += 1
                    if not after(p) and not before(p): out[p] = (v, o)
                if o >> 11 & 1 and o & 7 == rx: break
            elif o >> 12 in (13, 14, 15) or o >> 8 in (0x47, 0xBD): break
            elif (o >> 11 in (4, 6, 7, 9) and o >> 8 & 7 == rx) or (o >> 13 == 0 and o & 7 == rx) or (o >> 10 == 0x10 and o & 7 == rx): break
    return total, out
if __name__ == "__main__":
    al = {}
    for n in sys.argv[1:]:
        t, o = scan(n); print(n, "accesses", t, "refused", len(o))
        for p, x in o.items(): al.setdefault((p, x), []).append(n)
    for (p, (v, o)), s in sorted(al.items()): print(f"{p:08x} {v:08x} op {o:04x}", len(s))
