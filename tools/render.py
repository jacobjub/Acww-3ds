"""Draw a graphics dump on the PC, to check the port's 3D front end and the 2D layers.
usage: python -I render.py dump.bin out.png [width height]"""
import pickle, struct, sys
import numpy as np
from PIL import Image
d = pickle.load(open(sys.argv[1], "rb")); io = d["io"]
W, H = (int(sys.argv[3]), int(sys.argv[4])) if len(sys.argv) > 4 else (256, 192)
r32 = lambda o: struct.unpack_from("<I", io, o)[0]
r16 = lambda o: struct.unpack_from("<H", io, o)[0]
lcdc = np.frombuffer(d["vram"][0x06800000], np.uint8)
pal = np.frombuffer(d["pal"], "<u2"); texpal = lcdc[0x80000:0x90000].view("<u2")
def rgb(c):
    c = np.asarray(c).astype(np.int32); f = lambda x: (x << 3) | (x >> 2)
    return np.stack([f(c & 31), f(c >> 5 & 31), f(c >> 10 & 31)], -1).astype(np.float32) / 255
def texture(tp, pl):
    fmt = tp >> 26 & 7; w, h = 8 << (tp >> 20 & 7), 8 << (tp >> 23 & 7); at = (tp & 0xFFFF) * 8; n = w * h
    a = np.ones(n, np.float32); base = pl * (8 if fmt == 2 else 16) // 2
    look = lambda i: rgb(texpal[(base + i) & 0x7FFF])
    if fmt == 1: b = lcdc[at:at + n]; c = look((b & 31).astype(int)); a = ((b >> 5) * 4 + (b >> 5) // 2) / 31
    elif fmt == 6: b = lcdc[at:at + n]; c = look((b & 7).astype(int)); a = (b >> 3) / 31
    elif fmt in (2, 3, 4):
        bits = {2: 2, 3: 4, 4: 8}[fmt]; b = lcdc[at:at + n * bits // 8]
        i = np.stack([(b >> s) & ((1 << bits) - 1) for s in range(0, 8, bits)], -1).reshape(-1).astype(int); c = look(i)
        if tp >> 29 & 1: a = (i != 0).astype(np.float32)
    elif fmt == 7: b = lcdc[at:at + n * 2].view("<u2"); c = rgb(b); a = (b >> 15).astype(np.float32)
    elif fmt == 5:
        c = np.zeros((h, w, 3), np.float32); al = np.ones((h, w), np.float32); m = n // 16
        blk = lcdc[at:at + n // 4].reshape(-1, 4); sl = at >> 17; e = 0x20000 + ((at & 0x1FFFF) >> 1) + (0x10000 if sl == 2 else 0)
        ex = lcdc[e:e + m * 2].view("<u2")
        for k in range(m):
            p = base + (int(ex[k]) & 0x3FFF) * 2; md = int(ex[k]) >> 14; q = rgb(texpal[(p + np.arange(4)) & 0x7FFF]); aa = [1, 1, 1, 1]
            if md == 0: aa[3] = 0
            elif md == 1: q[2] = (q[0] + q[1]) / 2; aa[3] = 0
            elif md == 3: q[2], q[3] = (q[0] * 5 + q[1] * 3) / 8, (q[0] * 3 + q[1] * 5) / 8
            y, x = k // (w // 4) * 4, k % (w // 4) * 4
            for j in range(4):
                for i in range(4): t = blk[k, j] >> (2 * i) & 3; c[y + j, x + i] = q[t]; al[y + j, x + i] = aa[t]
        return np.dstack([c, al])
    else: return None
    return np.dstack([c.reshape(h, w, 3), np.asarray(a, np.float32).reshape(h, w)])
import os; LINEAR = os.environ.get('LINEAR')
def wrap(c, n, rep, flip):
    c = np.floor(c).astype(int)
    if not rep: return np.clip(c, 0, n - 1)
    if flip: c = c % (2 * n); return np.where(c >= n, 2 * n - 1 - c, c)
    return c % n
def scene3d():
    s = d["scene"]; cc = r32(0x350); img = np.zeros((H, W, 4), np.float32); img[..., :3] = rgb(cc & 0x7FFF); img[..., 3] = (cc >> 16 & 31) / 31
    if len(s) < 20: return img
    nv, ni, nb, drop, sw = struct.unpack_from("<5I", s, 0)
    v = np.frombuffer(s, np.float32, nv * 7, 20).reshape(nv, 7); col = np.frombuffer(s, np.uint8, nv * 28, 20).reshape(nv, 28)[:, 24:27] / 255.0
    v = v.copy(); v[:, 0] *= (4 / 3) / (W / H)  # wider picture: show more at the sides
    idx = np.frombuffer(s, "<u2", ni, 20 + 12288 * 28); bt = np.frombuffer(s, "<u4", nb * 5, 20 + 12288 * 28 + 65536).reshape(nb, 5)
    A = np.concatenate([v[:, :6], col], 1).astype(np.float64); depth = np.full((H, W), 1e30); ids = np.zeros((H, W), int); cache = {}; drawn = 0
    order = [b for b in bt if (b[0] >> 16 & 31) == 31 and (b[1] >> 26 & 7) not in (1, 6)]; order += [b for b in bt if not ((b[0] >> 16 & 31) == 31 and (b[1] >> 26 & 7) not in (1, 6))]
    for attr, tp, pl, first, cnt in order:
        attr, tp, pl = int(attr), int(tp), int(pl); key = (tp, pl)
        if key not in cache: cache[key] = texture(tp, pl)
        tx = cache[key]; al = (attr >> 16 & 31) / 31 or 1.0; mode = attr >> 4 & 3
        for t in idx[first:first + cnt].reshape(-1, 3):
            P = [A[t[0]], A[t[1]], A[t[2]]]
            for pl_ in (lambda q: q[3] - 1e-4, lambda q: q[3] + q[2]):
                O = []
                for i in range(len(P)):
                    a, b = P[i - 1], P[i]; da, db = pl_(a), pl_(b)
                    if (da >= 0) != (db >= 0): O.append(a + (b - a) * (da / (da - db)))
                    if db >= 0: O.append(b)
                P = O
                if not P: break
            for k in range(1, len(P) - 1):
                T = np.array([P[0], P[k], P[k + 1]]); w = T[:, 3]; X = (T[:, 0] / w + 1) * W / 2; Y = (1 - T[:, 1] / w) * H / 2
                ar = (X[1] - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Y[1] - Y[0])
                if abs(ar) < 1e-9: continue
                if not (attr >> 7 & 1 if ar < 0 else attr >> 6 & 1): continue
                x0, x1, y0, y1 = max(int(np.floor(X.min())), 0), min(int(np.ceil(X.max())), W), max(int(np.floor(Y.min())), 0), min(int(np.ceil(Y.max())), H)
                if x0 >= x1 or y0 >= y1: continue
                gx, gy = np.meshgrid(np.arange(x0, x1) + .5, np.arange(y0, y1) + .5)
                b1 = ((gx - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (gy - Y[0])) / ar; b2 = ((X[1] - X[0]) * (gy - Y[0]) - (gx - X[0]) * (Y[1] - Y[0])) / ar; b0 = 1 - b1 - b2
                iw = b0 / w[0] + b1 / w[1] + b2 / w[2]; ok = (b0 >= 0) & (b1 >= 0) & (b2 >= 0) & (iw > 0)
                if not ok.any(): continue
                iw = np.where(iw == 0, 1, iw); z = 1 / iw; D = depth[y0:y1, x0:x1]; ok &= (z <= D * 1.0002) if attr >> 14 & 1 else (z < D)
                at = lambda n: (b0 * T[0, n] / w[0] + b1 * T[1, n] / w[1] + b2 * T[2, n] / w[2]) * z
                c = np.stack([at(6), at(7), at(8)], -1); aa = np.full(ok.shape, al)
                if tx is not None:
                    if LINEAR:  # as the 3DS smooths: the four texels around, each wrapped by itself
                        su, tv = at(4) - .5, at(5) - .5; fu, fv = (su - np.floor(su))[..., None], (tv - np.floor(tv))[..., None]
                        def one(c, k, n, rep, flip):  # LINEAR=2: a piece inside a single repeat stops at that repeat's border
                            U = A[t][:, k]; b = np.floor((U.min() + .05) / n) * n
                            return wrap(np.clip(np.floor(c), b, b + n - 1) if LINEAR == '2' and rep and not flip and U.max() <= b + n + .05 else c, n, rep, flip)
                        g = lambda j, i: tx[one(tv + j, 5, tx.shape[0], tp >> 17 & 1, tp >> 19 & 1), one(su + i, 4, tx.shape[1], tp >> 16 & 1, tp >> 18 & 1)]
                        q = (g(0, 0) * (1 - fu) + g(0, 1) * fu) * (1 - fv) + (g(1, 0) * (1 - fu) + g(1, 1) * fu) * fv
                    else: q = tx[wrap(at(5), tx.shape[0], tp >> 17 & 1, tp >> 19 & 1), wrap(at(4), tx.shape[1], tp >> 16 & 1, tp >> 18 & 1)]
                    if mode == 1: c = c * (1 - q[..., 3:]) + q[..., :3] * q[..., 3:]
                    else: c = c * q[..., :3]; aa = aa * q[..., 3]
                if r16(0x60) >> 7 & 1 and attr >> 15 & 1:  # fog into the backdrop
                    tb = np.array([io[0x360]] + list(io[0x360:0x380]) + [io[0x37F]]) & 127; k = np.clip((z - (r16(0x35C) & 0x7FFF) / 8) * 2 ** ((r16(0x60) >> 8 & 15) - 7), 0, 32.999)
                    k0 = k.astype(int); fg = np.minimum((tb[k0] + (tb[k0 + 1] - tb[k0]) * (k - k0)) / 127, 1)
                    if al == 1 and (tp >> 26 & 7) not in (1, 6): c = c * (1 - fg[..., None]) + rgb(pal[0]) * fg[..., None]
                    else: aa = aa * (1 - fg)
                once = 0 < (attr >> 16 & 31) < 31 and mode != 3 and (tp or (attr | 0x1F0000) != 0x3D1F00C0) and not os.environ.get('TWICE')  # same number: only once (video.c)
                ok &= aa > 0.02
                if once: J = ids[y0:y1, x0:x1]; ok &= J != (attr >> 24 & 63) + 1; J[ok] = (attr >> 24 & 63) + 1
                I = img[y0:y1, x0:x1]; f = np.where(I[..., 3] > 0, aa, 1)[..., None]
                n = np.concatenate([c * f + I[..., :3] * (1 - f), np.maximum(aa, I[..., 3])[..., None]], -1); I[ok] = n[ok]; drawn += 1
                wr = ok & ((aa >= 0.98) | bool(attr >> 11 & 1)); D[wr] = z[wr]
    print(f"3D: {nv} vertices, {ni//3} triangles, {nb} batches, dropped {drop}, drawn {drawn}")
    return img
def engine(base, bgmem, objmem, three):
    dc = r32(base); mode = dc & 7; P = pal[base and 0x200 or 0:][:0x200]; bgv = np.frombuffer(d["vram"][bgmem], np.uint8); obv = np.frombuffer(d["vram"][objmem], np.uint8)
    layers = []; cb0, sb0 = ((dc >> 24 & 7) * 0x10000, (dc >> 27 & 7) * 0x10000) if not base else (0, 0); hc = lambda o: r16(base + o)
    big = lambda im: np.asarray(im)
    yy, xx = np.mgrid[0:192, 0:256]
    for n in range(4):
        if not dc >> (8 + n) & 1: continue
        c = hc(8 + 2 * n); pr = c & 3; cb, sb = (c >> 2 & 15) * 0x4000 + cb0, (c >> 8 & 31) * 0x800 + sb0; sz = c >> 14
        if n == 0 and dc >> 3 & 1 and not base: layers.append((pr, n, three)); continue
        affine = (n == 3 and mode in (1, 2)) or (n >= 2 and mode in (2, 4)) ; ext = (n == 3 and mode in (3, 4, 5)) or (n == 2 and mode == 5)
        if ext: print("engine", base, "BG", n, "extended, not drawn"); continue
        if affine:
            o = 0x20 + 16 * (n - 2); pa, pb, pc, pd = struct.unpack_from("<4h", io, base + o); X, Y = [((v & 0xFFFFFFF) ^ 0x8000000) - 0x8000000 for v in struct.unpack_from("<2I", io, base + o + 8)]
            u, v = (X + pa * xx + pb * yy) >> 8, (Y + pc * xx + pd * yy) >> 8; s = 128 << sz; ok = np.ones(u.shape, bool) if c >> 13 & 1 else (u >= 0) & (v >= 0) & (u < s) & (v < s); u, v = u % s, v % s
            t = bgv[(sb + v // 8 * (s // 8) + u // 8) % len(bgv)].astype(int); i = bgv[(cb + t * 64 + v % 8 * 8 + u % 8) % len(bgv)].astype(int)
        else:
            w, h = 256 << (sz & 1), 256 << (sz >> 1); u, v = (xx + (hc(0x10 + 4 * n) & 511)) % w, (yy + (hc(0x12 + 4 * n) & 511)) % h
            scr = u // 256 + v // 256 * (w // 256); e = bgv.view("<u2")[((sb + scr * 0x800) // 2 + v % 256 // 8 * 32 + u % 256 // 8) % (len(bgv) // 2)].astype(int)
            fx, fy = np.where(e >> 10 & 1, 7 - u % 8, u % 8), np.where(e >> 11 & 1, 7 - v % 8, v % 8); t = e & 1023
            if c >> 7 & 1: i = bgv[(cb + t * 64 + fy * 8 + fx) % len(bgv)].astype(int)
            else: i = bgv[(cb + t * 32 + fy * 4 + fx // 2) % len(bgv)].astype(int) >> (fx % 2 * 4) & 15; i = np.where(i, i + (e >> 12) * 16, 0)
            ok = np.ones(u.shape, bool)
        layers.append((pr, n, np.dstack([rgb(P[i]), ((i != 0) & ok).astype(np.float32)])))
    if dc >> 12 & 1:
        O = np.frombuffer(d["oam"], "<u2")[base and 0x200 or 0:][:0x200]; OP = pal[(base and 0x200 or 0) + 0x100:][:0x100]; step = 32 << (dc >> 20 & 3) if dc >> 4 & 1 else 32; count = 0
        im = {p: np.zeros((192, 256, 4), np.float32) for p in range(4)}
        for k in range(127, -1, -1):
            a0, a1, a2 = map(int, O[k * 4:k * 4 + 3])
            if not a0 >> 8 & 1 and a0 >> 9 & 1: continue
            sh, s = a0 >> 14, a1 >> 14
            if sh == 3 or (a0 >> 10 & 3) == 2: continue
            w, h = [[(8, 8), (16, 16), (32, 32), (64, 64)], [(16, 8), (32, 8), (32, 16), (64, 32)], [(8, 16), (8, 32), (16, 32), (32, 64)]][sh][s]
            y0, x0 = a0 & 255, a1 & 511; y0 -= 256 if y0 >= 192 else 0; x0 -= 512 if x0 >= 256 else 0; aff = a0 >> 8 & 1; dbl = aff and a0 >> 9 & 1; bw, bh = w << dbl, h << dbl
            yy2, xx2 = np.mgrid[0:bh, 0:bw]
            if aff:
                g = (a1 >> 9 & 31) * 16; pa, pb, pc, pd = [int(np.int16(O[g + 3 + 4 * j])) for j in range(4)]
                u, v = ((pa * (xx2 - bw // 2) + pb * (yy2 - bh // 2)) >> 8) + w // 2, ((pc * (xx2 - bw // 2) + pd * (yy2 - bh // 2)) >> 8) + h // 2
            else: u, v = (w - 1 - xx2 if a1 >> 12 & 1 else xx2), (h - 1 - yy2 if a1 >> 13 & 1 else yy2)
            ok = (u >= 0) & (v >= 0) & (u < w) & (v < h) & (xx2 + x0 >= 0) & (xx2 + x0 < 256) & (yy2 + y0 >= 0) & (yy2 + y0 < 192); u, v = np.clip(u, 0, w - 1), np.clip(v, 0, h - 1)
            b8 = a0 >> 13 & 1; tile = v // 8 * (w // 8 if dc >> 4 & 1 else (16 if b8 else 32)) + u // 8; ad = (a2 & 1023) * step + tile * (64 if b8 else 32)
            i = obv[(ad + v % 8 * 8 + u % 8) % len(obv)].astype(int) if b8 else obv[(ad + v % 8 * 4 + u % 8 // 2) % len(obv)].astype(int) >> (u % 2 * 4) & 15
            ok &= i != 0; i = i if b8 else i + (a2 >> 12) * 16; count += 1
            T = im[a2 >> 10 & 3]; T[yy2[ok] + y0, xx2[ok] + x0] = np.concatenate([rgb(OP[i[ok]]), np.ones((ok.sum(), 1))], 1)
        print("engine", "B" if base else "A", "sprites", count)
        for p in im: layers.append((p, -1, im[p]))
    out = np.zeros((192, 256, 3), np.float32) + rgb(P[0])
    if three is not None and three.shape[:2] != (192, 256):
        def fit(a):  # 2D layers keep their shape, centred
            w = H * 4 // 3; b = np.asarray(Image.fromarray((a * 255).clip(0, 255).astype(np.uint8)).resize((w, H), Image.NEAREST)) / 255.0
            o = np.zeros((H, W, a.shape[2])); o[..., :3] = rgb(P[0]) if a.shape[2] == 3 else 0; o[:, (W - w) // 2:(W - w) // 2 + w] = b; return o
    else: fit = lambda a: a
    out = fit(out)
    for pr, n, l in sorted(layers, key=lambda x: (-x[0], -x[1])):
        l = l if l is three else fit(l); out = out * (1 - l[..., 3:]) + l[..., :3] * l[..., 3:]
    if W > 256 and three is not None and "img" in d:  # the sides as the port draws them (layers.c)
        S = np.frombuffer(d["img"], "<u4").reshape(3, 256, 256)[1][192:, :192].T; S = np.stack([S >> s & 255 for s in (24, 16, 8, 0)], -1) / 255.0
        w = H * 4 // 3; m = (W - w) // 2; yy = np.arange(H) * 192 // H
        for at, s0 in ((0, 0), (W - m, 32)): l = S[yy][:, s0 + np.arange(m) * 32 // m]; out[:, at:at + m] = out[:, at:at + m] * (1 - l[..., 3:]) + l[..., :3] * l[..., 3:]
    if W > 256 and three is not None and "img" in d:  # and the middle too, windows and all: behind the 3D picture, the 3D picture, in front of it
        M = np.frombuffer(d["img"], "<u4").reshape(3, 256, 256)[:2]; M = np.stack([M >> s & 255 for s in (24, 16, 8, 0)], -1) / 255.0
        w = H * 4 // 3; m = (W - w) // 2; ix = np.concatenate([np.arange(m) * 0, np.arange(w) * 256 // w, np.arange(m) * 0]); yy = np.arange(H) * 192 // H
        L = [M[k][yy][:, ix].copy() for k in (0, 1)]
        for k in (0, 1):
            for at, s0 in ((0, 0), (W - m, 32)): L[k][:, at:at + m] = np.swapaxes(M[k][192:, :192], 0, 1)[yy][:, s0 + np.arange(m) * 32 // m]
        out = L[0][..., :3] * (1 - three[..., 3:]) + three[..., :3] * three[..., 3:]; out = out * (1 - L[1][..., 3:]) + L[1][..., :3] * L[1][..., 3:]
    return out
A = engine(0, 0x06000000, 0x06400000, scene3d()); B = engine(0x1000, 0x06200000, 0x06600000, None)
top, bot = (A, B) if r16(0x304) >> 15 or W > 256 else (B, A)  # wide: the port puts the 3D picture on top
to = lambda a: Image.fromarray((a * 255).clip(0, 255).astype(np.uint8))
t, b = to(top), to(bot)
if W > 256: b = b.resize((320, 240), Image.BILINEAR)
if W > 256 and d.get("ui"): U = np.frombuffer(d["ui"], "<u4").reshape(240, 320); b = Image.fromarray(np.stack([U >> s & 255 for s in (24, 16, 8)], -1).astype(np.uint8))
im = Image.new("RGB", (max(t.width, b.width), t.height + b.height + 4), (90, 90, 90)); im.paste(t, ((im.width - t.width) // 2, 0)); im.paste(b, ((im.width - b.width) // 2, t.height + 4)); im.save(sys.argv[2])
