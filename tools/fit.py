"""fit.py pair_x_*.bin (in order): does one 4x4 matrix carry the whole still world from one picture to the one before? And which corners come apart?"""
import sys, struct, numpy as np
V, I, B = 20, 20 + 12288 * 28, 20 + 12288 * 28 + 65536
def load(p):
    s = open(p, "rb").read(); nv = struct.unpack_from("<I", s)[0]; e = B + 1024 * 20; np_ = struct.unpack_from("<I", s, e)[0]
    return np.frombuffer(s, "<f4", nv * 7, V).reshape(nv, 7)[:, :6].astype(float), np.frombuffer(s, "<u4,<u2,<u2", np_, e + 4), np.frombuffer(s, "<f4", nv * 6, e + 4 + 4096 * 8).reshape(nv, 6).astype(float), struct.unpack_from("<I", s, 16)[0]
for p in sys.argv[1:]:
    v, pc, f, swap = load(p); X, Y = v[:, :4], f[:, :4]; n = len(v)
    piece = np.zeros(n, int)
    for i, (h, a, c) in enumerate(pc): piece[a:a + c] = i
    same = (X == Y).all(1); un = np.array([same[a:a + c].all() for h, a, c in pc]) if (~same).mean() > .3 else np.zeros(len(pc), bool)
    ok = ~un[piece]; M = None
    for it in range(6):
        w = 1 / np.maximum(np.abs(X[ok, 3]), .3); M = np.linalg.lstsq(X[ok] * w[:, None], Y[ok] * w[:, None], rcond=None)[0]
        err = np.abs(X @ M - Y).max(1) / np.maximum(np.abs(X[:, 3]), .3) * 120; ok = ~un[piece] & (err < max(1, np.median(err[~un[piece]]) * 4))
    k = np.round(X * 2048).astype(np.int64); _, g = np.unique(k, axis=0, return_inverse=True); g = g.ravel(); cnt = np.bincount(g)
    def apart(Z):
        q = (X + Z)[:, :3] / 2 / np.maximum((X + Z)[:, 3:] / 2, .3) * 120
        lo = np.full((g.max() + 1, 2), 1e9); hi = -lo; np.minimum.at(lo, g, q[:, :2]); np.maximum.at(hi, g, q[:, :2]); return (hi - lo).max(1)
    Z = np.where((un[piece] | (err < 3))[:, None], X @ M, Y); d0, d1 = apart(Y), apart(Z)
    print(p[-8:-4], "swap", swap, "vertices", n, "shared corners", (cnt > 1).sum(), "pieces", len(pc), "unmatched", un.sum(), "| still world: median err %.3fpx, on it %.0f%%" % (np.median(err), (err < 1).mean() * 100),
          "| apart now >0.5px", (d0 > .5).sum(), "worst %.1f" % d0.max(), "| with the matrix", (d1 > .5).sum(), "worst %.1f" % d1.max())
