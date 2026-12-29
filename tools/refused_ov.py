"""refused_ov.py: refused.py for every overlay, read straight from the ROM (needs a save point for the main program)."""
import os, struct, sys, pickle, zlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import refused as F
rom = open(os.path.join(F.root, "rom", "acww.nds"), "rb").read()
def unpack(b):
    b = bytearray(b); info, extra = struct.unpack_from("<II", b, len(b) - 8); hdr, clen = info >> 24, info & 0xFFFFFF
    if not extra: return b
    n = len(b); src, dst, stop = n - hdr, n + extra, n - clen; b += bytes(extra)
    while src > stop:
        src -= 1; fl = b[src]
        for bit in range(7, -1, -1):
            if src <= stop: break
            if fl >> bit & 1:
                src -= 2; v = b[src + 1] << 8 | b[src]; d, k = (v & 0xFFF) + 3, (v >> 12) + 3
                for _ in range(k): dst -= 1; b[dst] = b[dst + d]
            else: src -= 1; dst -= 1; b[dst] = b[src]
    return b
base = {a: zlib.decompress(b) for a, b in pickle.load(open(os.path.join(F.root, "build", "state_load1.bin"), "rb"))[4]}[F.B]
fat, = struct.unpack_from("<I", rom, 0x48); ov, n = struct.unpack_from("<II", rom, 0x50)
seen = set(); total = 0
for i in range(n // 32):
    oid, ram, size, bss, _, _, fid, fl = struct.unpack_from("<8I", rom, ov + 32 * i)
    s, e = struct.unpack_from("<II", rom, fat + 8 * fid); d = rom[s:e]
    if fl >> 24 & 1: d = unpack(d[:fl & 0xFFFFFF])
    m = bytearray(base); m[ram - F.B:ram - F.B + len(d)] = d
    t, o = F.scan(None, bytes(m), ram, ram + len(d)); total += t
    for p, (v, op) in o.items(): print(f"overlay {i} at {ram:08x}: {p:08x} {v:08x} op {op:04x}")
print("overlays", n // 32, "accesses", total)
