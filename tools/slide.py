"""slide.py pair_x_*.bin (in order): which pieces glide against the still world between two pictures, and were they matched to a twin's old place?
'twin' = two pieces of the new picture come from the very same place in the old one: one of them is certainly wrong."""
import sys, struct, numpy as np
V, I, B = 20, 20 + 12288 * 28, 20 + 12288 * 28 + 65536
tot = [0, 0, 0]; show = 12
for p in sys.argv[1:]:
    s = open(p, "rb").read(); nv = struct.unpack_from("<I", s)[0]; e = B + 1024 * 20; k = struct.unpack_from("<I", s, e)[0]
    X = np.frombuffer(s, "<f4", nv * 7, V).reshape(nv, 7)[:, :4].astype(float); pc = np.frombuffer(s, "<u4,<u2,<u2", k, e + 4); Y = np.frombuffer(s, "<f4", nv * 6, e + 4 + 4096 * 8).reshape(nv, 6)[:, :4].astype(float)
    ok = ~(X == Y).all(1) if (X != Y).any() else np.ones(nv, bool)
    if ok.sum() < 100: continue
    for it in range(8):
        w = 1 / np.maximum(np.abs(X[ok, 3]), .3); M = np.linalg.lstsq(X[ok] * w[:, None], Y[ok] * w[:, None], rcond=None)[0]
        err = np.abs(X @ M - Y).max(1) / np.maximum(np.abs(X[:, 3]), .3) * 120; ok = err < max(.5, np.median(err) * 4)
    seen = {}
    for i, (h, a, c) in enumerate(pc):
        if c: seen.setdefault((int(h), Y[a:a + c].tobytes()), []).append(i)
    twins = {i for v in seen.values() if len(v) > 1 and len({X[pc[i][1]:pc[i][1] + pc[i][2]].tobytes() for i in v}) > 1 for i in v}
    n = 0
    for i, (h, a, c) in enumerate(pc):
        if not c: continue
        er = err[a:a + c].max(); x, y, z, W = X[a]; vis = W > .3 and abs(x) < 1.3 * W and abs(y) < 1.1 * W
        if vis and i in twins and er > 1.5:
            n += 1
            if show: show -= 1; print(p[-8:-4], "piece", i, "shape %08x" % h, "corners", c, "at %.0f,%.0f w %.1f" % (200 + x / W * 160, 120 - y / W * 120, W), "slides %.1f px" % er)
    vis_slide = sum(1 for h, a, c in pc if c and err[a:a + c].max() > 1.5 and X[a][3] > .3 and abs(X[a][0]) < 1.3 * X[a][3] and abs(X[a][1]) < 1.1 * X[a][3])
    tot[0] += 1; tot[1] += n; tot[2] += vis_slide
print("pictures", tot[0], "| wrong twins on screen", tot[1], "| everything moving against the world", tot[2])
