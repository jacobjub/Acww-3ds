"""depthfight.py dump.bin...: pixels where the 3DS chip's rounding would show another surface than exact depth does. Draws only which batch wins,
at 400x240: exact, as in build 14 (z and w rounded to 16-bit mantissas before z - w), and with z - w worked out first."""
import pickle, struct, sys
import numpy as np
from PIL import Image
import os; PUSH = float(os.environ.get('PUSH', 1.5e-5))
W, H = 400, 240
def f24(x):
    x = np.asarray(x, np.float64); m, e = np.frexp(x); return np.ldexp(np.trunc(m * 131072) / 131072, e)
def run(path, save=None):
    d = pickle.load(open(path, "rb")); s = d["scene"]; nv, ni, nb, _, _ = struct.unpack_from("<5I", s, 0)
    v = np.frombuffer(s, np.float32, nv * 7, 20).reshape(nv, 7)[:, :4].astype(np.float64)
    idx = np.frombuffer(s, "<u2", ni, 20 + 12288 * 28); bt = np.frombuffer(s, "<u4", nb * 5, 20 + 12288 * 28 + 65536).reshape(nb, 5)
    x, y, z, w = v.T; x = x * 0.8
    n24 = (z.astype(np.float32) - w.astype(np.float32)) * .5; order = n24.copy()
    clear = lambda b: 0 < (bt[b][0] >> 16 & 31) < 31 or (bt[b][1] >> 26 & 7) in (1, 6)
    for k, b in enumerate(sorted(range(nb), key=lambda b: (clear(b), b))): # as tween_depth: ties go to the piece drawn first, or to one marked 'equal passes'
        attr, _, _, first, cnt = bt[b]
        u = np.unique(idx[first:first + cnt]); order[u] = n24[u] * (1 + PUSH if attr >> 14 & 1 else 1 - PUSH * k)
    zs = [(z - w) * .5, f24((f24(z) - f24(w)) * .5), f24(n24), f24(order)]
    buf = [np.full((H, W), 0.0 if k else -1e9) for k in range(4)]; own = [np.full((H, W), -1) for _ in zs]; over = [np.zeros((H, W), np.int64) for _ in zs]; lost = {}
    clear = lambda b: 0 < (bt[b][0] >> 16 & 31) < 31 or (bt[b][1] >> 26 & 7) in (1, 6)
    for b in sorted(range(nb), key=lambda b: (clear(b), b)): # see-through pieces last, as the port draws them
        attr, tp, pl, first, cnt = bt[b]; see = clear(b); wins = []
        for t in idx[first:first + cnt].reshape(-1, 3):
            ww = w[t]
            if (ww < 0.05).any(): continue
            X, Y = (x[t] / ww + 1) * W / 2, (1 - y[t] / ww) * H / 2
            ar = (X[1] - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Y[1] - Y[0])
            if abs(ar) < 1e-9 or not (attr >> 7 & 1 if ar < 0 else attr >> 6 & 1): continue
            x0, x1, y0, y1 = max(int(X.min()), 0), min(int(X.max()) + 1, W), max(int(Y.min()), 0), min(int(Y.max()) + 1, H)
            if x0 >= x1 or y0 >= y1: continue
            gx, gy = np.meshgrid(np.arange(x0, x1) + .5, np.arange(y0, y1) + .5)
            b1 = ((gx - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (gy - Y[0])) / ar; b2 = ((X[1] - X[0]) * (gy - Y[0]) - (gx - X[0]) * (Y[1] - Y[0])) / ar; b0 = 1 - b1 - b2
            ok = (b0 >= 0) & (b1 >= 0) & (b2 >= 0)
            for k, q in enumerate(zs):
                if k == 0: # the DS: distances in 4096ths, 16 bits of them, rounded down again per pixel
                    i = np.floor(ww * 4096); sh = 1
                    while i.max() / sh > 65535: sh *= 16
                    i = np.maximum(np.floor(i / sh), 1); dep = -np.floor(1 / (b0 / i[0] + b1 / i[1] + b2 / i[2]) + 1e-6) * sh
                else: n = q[t] / f24(ww); dep = -(b0 * n[0] + b1 * n[1] + b2 * n[2])
                if k: dep = np.floor(dep * 16777215) / 16777215
                D = buf[k][y0:y1, x0:x1]; e = 512 if k == 0 and attr >> 14 & 1 else 0 # the DS lets 'equal' ones be 200h apart
                win = ok & (dep >= D - e if attr >> 14 & 1 else dep > D + e)
                if see: over[k][y0:y1, x0:x1][win] += (b * 2654435761) % 1000003; wins.append(win)
                else: own[k][y0:y1, x0:x1][win] = b
                if not see or attr >> 11 & 1: D[win] = dep[win]
            if see:
                for k in (1, 2, 3):
                    c = int((wins[k] != wins[0]).sum())
                    if c: lost.setdefault(b, [0, 0, 0])[k - 1] += c
    print(path.split("dump_")[-1], "wrong solid pixels (build 14, z - w here, + draw order):", [int((own[k] != own[0]).sum()) for k in (1, 2, 3)],
          "| see-through:", [int((over[k] != over[0]).sum()) for k in (1, 2, 3)], "| worst see-through pieces:", sorted(lost.items(), key=lambda t: -t[1][0])[:4])
    run.over = over
    return own, bt
if __name__ == "__main__":
    for p in sys.argv[1:]: run(p)
