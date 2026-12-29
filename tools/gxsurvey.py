"""Summarise what a graphics dump uses. usage: python -I gxsurvey.py dump..."""
import collections, pickle, struct, sys
NP = {0x10:1,0x11:0,0x12:1,0x13:1,0x14:1,0x15:0,0x16:16,0x17:12,0x18:16,0x19:12,0x1A:9,0x1B:3,0x1C:3,0x20:1,0x21:1,0x22:1,0x23:2,0x24:1,0x25:1,0x26:1,0x27:1,0x28:1,0x29:1,0x2A:1,0x2B:1,0x30:1,0x31:1,0x32:1,0x33:1,0x34:32,0x40:1,0x41:0,0x50:1,0x60:1,0x70:3,0x71:2,0x72:1}
def commands(gx):
    q, need, args, single = [], 0, [], None
    for i in range(0, len(gx), 8):
        r, v = struct.unpack_from("<II", gx, i)
        if r >= 0x440:
            c = (r - 0x400) >> 2
            if single is None or single[0] != c: single = (c, [])
            if NP.get(c, 0): single[1].append(v)
            if len(single[1]) >= NP.get(c, 0): yield single; single = None
            continue
        if not q: q = [c for c in v.to_bytes(4, "little")]; args = []
        else: args.append(v)
        while q and (q[0] not in NP or len(args) >= NP[q[0]]):
            if q[0] in NP: yield q[0], args
            elif q[0]: yield -q[0], []
            q.pop(0); args = []
if __name__ == "__main__":
    for p in sys.argv[1:]:
        d = pickle.load(open(p, "rb")); io = d["io"]; r = lambda o: struct.unpack_from("<I", io, o)[0]; h = lambda o: struct.unpack_from("<H", io, o)[0]
        print("==", p); fr = [[]]
        for c in commands(d["gx"]):
            fr[-1].append(c)
            if c[0] == 0x50: fr.append([])
        f = fr[-2] if len(fr) > 1 else []
        for e, b in (("A", 0), ("B", 0x1000)):
            print(f"engine {e}: DISPCNT {r(b):08x} mode {r(b)&7} layers {r(b)>>8&31:05b} BGCNT", *[f"{h(b+8+2*i):04x}" for i in range(4)], f"blend {h(b+0x50):04x}/{h(b+0x52):04x}/{h(b+0x54):04x} bright {h(b+0x6C):04x} win {h(b+0x48):04x}/{h(b+0x4A):04x}")
        print("DISP3DCNT %04x clear %08x fog %08x powcnt %04x VRAMCNT %s" % (h(0x60), r(0x350), r(0x358), h(0x304), " ".join(f"{x:02x}" for x in io[0x240:0x24A])))
        n = collections.Counter(c for c, a in f); print("frames in log", len(fr) - 1, "commands", {hex(k): v for k, v in sorted(n.items())})
        tf = collections.Counter(a[0] >> 26 & 7 for c, a in f if c == 0x2A); pm = collections.Counter(((a[0] >> 4 & 3), (a[0] >> 16 & 31) not in (0, 31)) for c, a in f if c == 0x29)
        print("texture formats", dict(tf), "textures", len({a[0] for c, a in f if c == 0x2A}), "poly mode/translucent", dict(pm), "begin", dict(collections.Counter(a[0] & 3 for c, a in f if c == 0x40)), "tex transform", dict(collections.Counter(a[0] >> 30 for c, a in f if c == 0x2A)), "swap", [hex(a[0]) for c, a in f if c == 0x50], "viewport", {hex(a[0]) for c, a in f if c == 0x60})
    b = d["banks"]; w = [struct.unpack_from("<3I", b, i) for i in range(0, len(b), 12)]
    last = None; print("bank writes", len(w))
    seq = collections.Counter((hex(a >> 4 & 0xFFF), a & 15, hex(v)) for f, a, v in w); print(seq.most_common(50))
    print(" ".join(f"{f}:{a>>4&0xFFF:x}={v:x}" for f, a, v in w[-40:]))
