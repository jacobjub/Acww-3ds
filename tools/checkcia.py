"""checkcia.py <cia> <elf>: take a .cia apart without makerom: hashes, permissions, and whether the program in it is the .elf's."""
import sys, struct, hashlib
b = open(sys.argv[1], "rb").read(); elf = open(sys.argv[2], "rb").read(); U = struct.unpack_from; al = lambda x: x + -x % 64; sha = lambda x: hashlib.sha256(x).digest()
hs, ty, ver, cert, tik, tmd, meta, clen = U("<IHHIIIIQ", b); ok = lambda n, c: print("OK  " if c else "BAD ", n)
a = al(hs); a = al(a + cert); T = b[a:a + tik]; a = al(a + tik); M = b[a:a + tmd]; a = al(a + tmd); N = b[a:a + clen]; m = al(a + clen); print("header", hs, "content", clen, "meta", meta)
t = M[0x140:]; tid = t[0x4C:0x54].hex(); print("title", tid, "ticket", T[0x140 + 0x9C:0x140 + 0xA4].hex(), "version", U(">H", t, 0x9C)[0], "contents", U(">H", t, 0x9E)[0])
rec = t[0xC4 + 64 * 36:][:0x30]; ok("content size", U(">Q", rec, 8)[0] == clen); ok("content hash", rec[16:48] == sha(N)); ok("info hash", t[0xA4:0xC4] == sha(t[0xC4:0xC4 + 64 * 36])); ok("chunk hash", t[0xC4 + 4:0xC4 + 36] == sha(rec)); ok("content not encrypted (cia)", not U(">H", rec, 6)[0] & 1)
ok("NCCH", N[0x100:0x104] == b"NCCH"); print("product", N[0x150:0x160].rstrip(b"\0"), "program", N[0x118:0x120][::-1].hex(), "flags", N[0x188:0x190].hex()); ok("not encrypted", N[0x18F] & 4)
E = N[0x200:0xA00]; ok("exheader hash", N[0x160:0x180] == sha(E[:0x400])); L0, L1 = U("<II", N, 0x198); logo = N[L0 * 512:(L0 + L1) * 512]; 
if logo: ok("logo hash", N[0x130:0x150] == sha(logo))
eo, es, eh = U("<III", N, 0x1A0); X = N[eo * 512:(eo + es) * 512]; ok("exefs hash", N[0x1C0:0x1E0] == sha(X[:eh * 512])); F = {}
for i in range(10):
    n, o, s = U("<8sII", X, i * 16)
    if s: d = X[0x200 + o:0x200 + o + s]; F[n.rstrip(b"\0").decode()] = d; ok("file %s %d" % (n.rstrip(b"\0").decode(), s), X[0x200 - 32 * (i + 1):0x200 - 32 * i] == sha(d))
print("name", E[:8], "code packed", E[13] & 1, "SD", E[13] >> 1 & 1)
seg = {n: U("<III", E, o) for n, o in (("text", 16), ("ro", 32), ("data", 48))}; stack, bss = U("<I", E, 28)[0], U("<I", E, 60)[0]; print({k: tuple(map(hex, v)) for k, v in seg.items()}, "stack", hex(stack), "bss", hex(bss))
c = bytearray(F[".code"])
if E[13] & 1:
    more, body = U("<I", c, len(c) - 4)[0], U("<I", c, len(c) - 8)[0]; size = len(c); c += b"\0" * more; i = size - (body >> 24); stop = size - (body & 0xFFFFFF); o = len(c)
    while i > stop:
        i -= 1; f = c[i]
        for _ in range(8):
            if i <= stop: break
            if f & 128:
                i -= 2; v = c[i] | c[i + 1] << 8; n = (v >> 12) + 3; d = (v & 0xFFF) + 3
                for _ in range(n): c[o - 1] = c[o - 1 + d]; o -= 1
            else: i -= 1; o -= 1; c[o] = c[i]
            f <<= 1
pages = 0; mem = {}
for n in ("text", "ro", "data"): ad, pg, sz = seg[n]; mem[n] = (ad, bytes(c[pages * 4096:pages * 4096 + sz])); pages += pg
pho = U("<I", elf, 28)[0]
for i in range(U("<H", elf, 44)[0]):
    pt, off, va, _, fs, ms, fl, _ = U("<8I", elf, pho + 32 * i)
    if pt == 1:
        hit = [n for n, (ad, d) in mem.items() if ad <= va < ad + max(len(d), 1)]; ok("program part %08x file %x memory %x flags %d in %s" % (va, fs, ms, fl, hit), bool(hit) and (lambda ad, d: d[va - ad:va - ad + fs] == elf[off:off + fs])(*mem[hit[0]]))
ok("entry is text start", U("<I", elf, 24)[0] == seg["text"][0])
A = E[0x200:]; print("core version", U("<I", A, 8)[0], "L2 cache", A[12] & 1, "804 MHz", A[12] >> 1 & 1, "New 3DS memory mode", A[13] & 15, "(1 = 124 MB) old mode", A[14] >> 4, "affinity", A[14] >> 2 & 3, "ideal core", A[14] & 3, "priority", A[15])
print("file access", A[0x48:0x50].hex(), "services", [A[0x50 + 8 * i:0x58 + 8 * i].rstrip(b"\0").decode() for i in range(34) if A[0x50 + 8 * i]])
svc = set()
for i in range(28):
    v = U("<I", A, 0x170 + 4 * i)[0]
    if v >> 27 == 0x1E: k = v >> 24 & 7; svc |= {k * 24 + j for j in range(24) if v >> j & 1}
    elif v != 0xFFFFFFFF: print("  kernel word %08x" % v)
print("system calls", len(svc), "missing", [hex(i) for i in range(1, 0x7E) if i not in svc])
caps = [v for v in U("<28I", A, 0x170) if v != 0xFFFFFFFF and v >> 27 != 0x1E]; print("kernel words", ["%08x" % v for v in caps])
want = [0xFC00022C, 0xFF81FF00, 0xFF81FF80, 0xFF91F000, 0xFF91F600, 0xFF81EC00, 0xFF81F000, 0xFF002109, 0xFE000200]  # Luma's hbldr.c
ok("same kernel words as the Homebrew Launcher gives; missing %s extra %s" % (["%08x" % v for v in want if v not in caps], ["%08x" % v for v in caps if v not in want]), sorted(want) == sorted(caps))
dep = [v for v in U("<48Q", E, 0x40) if v]; ok("system modules %d" % len(dep), len(dep) == 36 and all(v >> 32 == 0x40130 for v in dep))
ro, rs, rh = U("<III", N, 0x1B0); I = N[ro * 512:(ro + rs) * 512]
if rs:
    ok("romfs top hash", N[0x1E0:0x200] == sha(I[:rh * 512])); mh, = U("<I", I, 8); l1, l1n, _, _, l2, l2n, _, _, l3, l3n, _, _ = U("<QQIIQQIIQQII", I, 12); al2 = lambda x: x + -x % 4096
    D = I[0x1000:0x1000 + al2(l3n)]; h2 = b"".join(sha(D[i:i + 4096]) for i in range(0, len(D), 4096)); ok("romfs block hashes %d" % (len(D) // 4096), h2 in I[0x1000 + len(D):])
    rom = open(sys.argv[3], "rb").read(); at = I.find(rom); ok("ROM inside, whole and unchanged (%d bytes)" % len(rom), at > 0); ok("named acww.nds", "acww.nds".encode("utf-16-le") in I[:at])
s = F["icon"]; print("SMDH", s[:4], s[8 + 0x200:8 + 0x280].decode("utf-16-le").rstrip("\0")); print("meta" , b[m:m + 8].hex())
