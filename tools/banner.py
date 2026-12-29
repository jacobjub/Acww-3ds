"""banner.py: the HOME Menu's 3D logo. Cuts src/port/cia/logo.png into a board, raised letters and a hanging plank, gives them depth, and writes
build/cia/banner.gltf (+ .bin, .png) for pycgfx, and preview pictures through the HOME Menu's camera."""
import json, math, os, sys
import numpy as np
from PIL import Image
from scipy import ndimage as nd
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); out = os.path.join(root, "build", "cia")
im = Image.open(os.path.join(root, "src", "port", "cia", "logo.png")).convert("RGBA"); W, H = im.size
A = np.asarray(im).astype(np.float32); rgb, al = A[..., :3].copy(), A[..., 3]; r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
yy, xx = np.mgrid[0:H, 0:W]; solid = al > 127
def big(m, n): l, k = nd.label(m); s = nd.sum(m, l, range(1, k + 1)); return np.isin(l, 1 + np.nonzero(s >= n)[0])
low = yy > 541 + (xx - 130) * .052
chain = ((abs(xx - 293) < 14) & (yy > 488) | (abs(xx - 656) < 14) & (yy > 549)) & ~low
plank = solid & (low | chain); board = solid & ~plank
board = nd.binary_closing(np.pad(board, 20), iterations=12)[20:-20, 20:-20] & ~low | board  # where the chain was
yellow = big((r > 190) & (g > 135) & (b < 130) & (r - b > 90) & board, 700)
yellow = nd.binary_closing(yellow, iterations=2); yellow = nd.binary_dilation(yellow, iterations=2) & board
white = big((r > 185) & (g > 180) & (b > 165) & plank, 40); white = nd.binary_dilation(nd.binary_closing(white, iterations=2), iterations=1) & plank
print("letters", nd.label(yellow)[1], "plank letters", nd.label(white)[1])
raised = yellow | white
hide = nd.binary_dilation(raised, iterations=9) & solid  # their painted shadows go too: they get real sides
near = nd.distance_transform_edt(hide | ~solid, return_distances=False, return_indices=True)
base = rgb.copy(); f = rgb[near[0], near[1]]; soft = np.stack([nd.gaussian_filter(f[..., c], 9) for c in range(3)], -1)
grain = nd.gaussian_filter(np.random.default_rng(3).normal(size=(H, W)), (1.2, 26)); soft += (grain / grain.std() * 5)[..., None]
base[hide] = soft[hide]
fill = nd.distance_transform_edt(~solid, return_distances=False, return_indices=True); base = np.where(solid[..., None], base, base[fill[0], fill[1]])
near = nd.distance_transform_edt(~nd.binary_erosion(raised, iterations=2), return_distances=False, return_indices=True); top = rgb[near[0], near[1]]
SIZE = 256
def tex(c, m, name):  # half-see-through edges decide the outline
    t = np.dstack([c, nd.gaussian_filter(m.astype(np.float32), 1.2) * 255]).clip(0, 255).astype(np.uint8)
    p = Image.fromarray(t, "RGBA"); q = p.convert("RGB").resize((SIZE, SIZE), Image.LANCZOS); q.putalpha(p.getchannel("A").resize((SIZE, SIZE), Image.BOX)); q.save(os.path.join(out, name)); return q
# one picture each: the wood (board and plank), the letters. The bottom right corners are empty: plain colours for the sides.
PAD = 24; T = [tex(np.pad(c, ((0, PAD), (0, 0), (0, 0)), "edge"), np.pad(m, ((0, PAD), (0, 0))), n) for c, m, n in ((base, board | plank, "wood.png"), (top, raised, "letters.png"))]
def swatch(t, n, cols):
    for i, c in enumerate(cols):
        for y in range(SIZE - 6, SIZE):
            for x in range(i * 8, i * 8 + 8): t.putpixel((x, y), (*c, 255))
    t.save(os.path.join(out, n))
def dither(t):  # the HOME Menu wants 4 bits a colour: spread the rounding so the wood stays smooth
    a = np.asarray(t).astype(float).copy(); b = np.array([[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]) / 16 - .47
    a[..., :3] = ((a[..., :3] / 17 + np.tile(b, (SIZE // 4, SIZE // 4))[..., None] * .8).round() * 17).clip(0, 255); return Image.fromarray(a.astype(np.uint8), "RGBA")
T = [dither(t) for t in T]
swatch(T[0], "wood.png", [(74, 48, 20), (58, 40, 26)]); swatch(T[1], "letters.png", [(158, 98, 16), (150, 138, 118)])
S = 23.0 / W; X = lambda x: (x - W / 2) * S; Y = lambda y: (H / 2 - y) * S + .4
def loops(m, step=2, tol=.8):
    m = np.pad(nd.zoom(m.astype(np.float32), 1 / step, order=1) > .5, 1); nxt = {}
    h, w = m.shape
    for y, x in zip(*np.nonzero(m)):  # solid on the left hand... every edge once, going round
        if not m[y - 1, x]: nxt.setdefault((x, y), []).append((x + 1, y))
        if not m[y, x + 1]: nxt.setdefault((x + 1, y), []).append((x + 1, y + 1))
        if not m[y + 1, x]: nxt.setdefault((x + 1, y + 1), []).append((x, y + 1))
        if not m[y, x - 1]: nxt.setdefault((x, y + 1), []).append((x, y))
    res = []
    while nxt:
        s = next(iter(nxt)); p = s; L = []
        while p in nxt:
            q = nxt[p].pop(); L.append(p)
            if not nxt[p]: del nxt[p]
            p = q
        L = (np.array(L, float) - 1) * step
        if len(L) < 24: continue
        L = nd.gaussian_filter1d(L, 1.6, axis=0, mode="wrap"); keep = simplify(L, tol); res.append(L[keep])
    return res
def simplify(L, tol):
    n = len(L); far = int(np.argmax(((L - L[0]) ** 2).sum(1))); keep = {0, far}; st = [(0, far), (far, n)]
    while st:
        a, b = st.pop()
        if b - a < 2: continue
        P, Q = L[a], L[b % n]; d = Q - P; l = math.hypot(*d) or 1; k = L[a + 1:b]; e = abs(d[0] * (k[:, 1] - P[1]) - d[1] * (k[:, 0] - P[0])) / l; i = int(np.argmax(e))
        if e[i] > tol: keep.add(a + 1 + i); st += [(a, a + 1 + i), (a + 1 + i, b)]
    return sorted(keep)
def part(mask, z0, z1, sw, back=None):  # front face (picture with a cut-out outline) and sides
    v, n, t, ix = [], [], [], []
    ys, xs = np.nonzero(mask); x0, x1, y0, y1 = xs.min() - 3, xs.max() + 4, ys.min() - 3, ys.max() + 4; x0, y0, x1 = max(x0, 0), max(y0, 0), min(x1, W)
    def quad(z, s):
        k = len(v)
        for x, y in ((x0, y0), (x1, y0), (x1, y1), (x0, y1)): v.append((X(x), Y(y), z)); n.append((0, 0, s)); t.append((x / W, y / (H + PAD)))
        ix.extend([k, k + 3, k + 2, k, k + 2, k + 1] if s > 0 else [k, k + 2, k + 3, k, k + 1, k + 2])
    quad(z1, 1)
    if back is not None: quad(back, -1)
    uv = ((sw * 8 + 4) / SIZE, (SIZE - 3) / SIZE); count = 0
    for L in loops(mask):
        m = len(L); e = np.roll(L, -1, 0) - L; en = np.stack([e[:, 1], -e[:, 0]], 1); en /= np.linalg.norm(en, axis=1)[:, None] + 1e-9; count += m
        for i in range(m):  # the outward direction on the screen is (ey, -ex) with y down
            a, c = L[i], L[(i + 1) % m]; k = len(v)
            for p, j in ((a, i - 1), (c, (i + 1) % m)):
                q = en[i] + en[j] if en[i] @ en[j] > .6 else en[i]; q = q / np.linalg.norm(q)
                for z in (z1 - .02, z0): v.append((X(p[0]), Y(p[1]), z)); n.append((q[0], -q[1], 0)); t.append(uv)
            ix.extend([k, k + 2, k + 1, k + 2, k + 3, k + 1])
    print("part: %d corners, %d triangles" % (len(v), len(ix) // 3)); return [np.array(a, np.float32) for a in (v, n, t)] + [np.array(ix, np.uint16)]
parts = [("board", 0, part(board, -.9, .9, 0, -.9)), ("letters", 1, part(yellow, .8, 2.1, 0)), ("plank", 0, part(plank, -.5, .5, 1, -.5)), ("world", 1, part(white, .4, 1.2, 1))]
# ---- glTF ----
# gentle turning of the whole sign, and the plank swinging behind it from its chains
PIV = (0., Y(505), 0.); blob = b""; views, acc = [], []
def add(a, ty, target=None, lim=False):
    global blob
    blob += b"\0" * (-len(blob) % 4); views.append(dict(buffer=0, byteOffset=len(blob), byteLength=a.nbytes)); blob += a.tobytes()
    acc.append(dict(bufferView=len(views) - 1, componentType=5123 if a.dtype == np.uint16 else 5126, count=len(a), type=ty, **(dict(min=np.atleast_1d(a.min(0)).tolist(), max=np.atleast_1d(a.max(0)).tolist()) if lim else {}))); return len(acc) - 1
def moved(p): v, n, t, i = p; return v - np.array(PIV, np.float32), n, t, i
meshes = []
for name, mat, p in parts:
    v, n, t, i = moved(p) if name in ("plank", "world") else p
    meshes.append(dict(name=name, primitives=[dict(attributes=dict(POSITION=add(v, "VEC3", lim=True), NORMAL=add(n, "VEC3"), TEXCOORD_0=add(t, "VEC2")), indices=add(i, "SCALAR"), material=mat)]))
LONG = 6.0; tt = np.linspace(0, LONG, 25, dtype=np.float32)
sign_turn = lambda s: math.radians(16) * math.sin(2 * math.pi * s / LONG); plank_swing = lambda s: (math.radians(9) * math.sin(2 * math.pi * s / LONG * 2 - .9), math.radians(2.5) * math.sin(2 * math.pi * s / LONG - .7))
qy = lambda a: (0, math.sin(a / 2), 0, math.cos(a / 2))
def qxz(a, c): return (math.sin(a / 2) * math.cos(c / 2), -math.sin(a / 2) * math.sin(c / 2), math.cos(a / 2) * math.sin(c / 2), math.cos(a / 2) * math.cos(c / 2))
ti = add(tt, "SCALAR", lim=True); o1 = add(np.array([qy(sign_turn(s)) for s in tt], np.float32), "VEC4"); o2 = add(np.array([qxz(*plank_swing(s)) for s in tt], np.float32), "VEC4")
mats = [dict(name=n, alphaMode="MASK", alphaCutoff=.5, pbrMetallicRoughness=dict(baseColorTexture=dict(index=i), roughnessFactor=ro, metallicFactor=0)) for i, (n, ro) in enumerate((("wood", 1), ("letters", .8)))]
G = dict(asset=dict(version="2.0"), scene=0, scenes=[dict(nodes=[0])], buffers=[dict(uri="banner.bin", byteLength=len(blob))], bufferViews=views, accessors=acc, meshes=meshes, materials=mats,
    nodes=[dict(name="Sign", children=[1, 2, 3]), dict(name="Board", mesh=0), dict(name="Letters", mesh=1), dict(name="Hang", translation=list(PIV), children=[4, 5]), dict(name="Plank", mesh=2), dict(name="World", mesh=3)],
    images=[dict(name="wood", uri="wood.png"), dict(name="letters", uri="letters.png")], samplers=[dict(magFilter=9729, minFilter=9729, wrapS=33071, wrapT=33071)], textures=[dict(source=0, sampler=0), dict(source=1, sampler=0)],
    animations=[dict(name="COMMON", samplers=[dict(input=ti, output=o1, interpolation="LINEAR"), dict(input=ti, output=o2, interpolation="LINEAR")], channels=[dict(sampler=0, target=dict(node=0, path="rotation")), dict(sampler=1, target=dict(node=3, path="rotation"))])])
open(os.path.join(out, "banner.bin"), "wb").write(blob); json.dump(G, open(os.path.join(out, "banner.gltf"), "w")); print("model", len(blob), "bytes")
# ---- preview: the HOME Menu's camera (0, 1, 44.786), 30 degrees high ----
def rot(q):
    x, y, z, w = q; return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)], [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)], [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])
def view(s, ss=2):
    w, h = 400 * ss, 240 * ss; pic = np.zeros((h, w, 3)) + (225, 232, 238); dep = np.full((h, w), 1e9); R = rot(qy(sign_turn(s))); Q = rot(qxz(*plank_swing(s))); TT = [np.asarray(t).astype(float) for t in T]; k = h / 2 / math.tan(math.pi / 12); light = np.array([.35, .5, .8]); light /= np.linalg.norm(light)
    for name, mat, (v, n, t, ix) in parts:
        v, n = v.astype(float), n.astype(float)
        if name in ("plank", "world"): v = (v - PIV) @ Q.T + PIV; n = n @ Q.T
        v, n = v @ R.T, n @ R.T; z = 44.786 - v[:, 2]; px, py = w / 2 + v[:, 0] / z * k, h / 2 - (v[:, 1] - 1) / z * k
        for a, bb, c in ix.reshape(-1, 3).astype(int):
            area = (px[bb] - px[a]) * (py[c] - py[a]) - (px[c] - px[a]) * (py[bb] - py[a])
            if area >= 0: continue
            q = [a, bb, c]; x0, x1 = max(int(px[q].min()), 0), min(int(px[q].max()) + 2, w); y0, y1 = max(int(py[q].min()), 0), min(int(py[q].max()) + 2, h)
            if x0 >= x1 or y0 >= y1: continue
            gy, gx = np.mgrid[y0:y1, x0:x1] + .5
            w1 = ((gx - px[a]) * (py[c] - py[a]) - (px[c] - px[a]) * (gy - py[a])) / area; w2 = ((px[bb] - px[a]) * (gy - py[a]) - (gx - px[a]) * (py[bb] - py[a])) / area; w0 = 1 - w1 - w2
            ins = (w0 >= 0) & (w1 >= 0) & (w2 >= 0); w0, w1, w2 = w0 / z[a], w1 / z[bb], w2 / z[c]; zz = 1 / (w0 + w1 + w2); w0, w1, w2 = w0 * zz, w1 * zz, w2 * zz
            uu = ((w0 * t[a, 0] + w1 * t[bb, 0] + w2 * t[c, 0]) * SIZE).astype(int).clip(0, SIZE - 1); vv = ((w0 * t[a, 1] + w1 * t[bb, 1] + w2 * t[c, 1]) * SIZE).astype(int).clip(0, SIZE - 1); tx = TT[mat][vv, uu]
            ok = ins & (tx[..., 3] > 127) & (zz < dep[y0:y1, x0:x1]); nn = n[a] * 1.0; lit = .55 + .5 * max(0, nn @ light)
            dep[y0:y1, x0:x1][ok] = zz[ok]; pic[y0:y1, x0:x1][ok] = (tx[..., :3] * lit)[ok]
    return Image.fromarray(pic.clip(0, 255).astype(np.uint8)).resize((400, 240), Image.LANCZOS)
pv = Image.new("RGB", (808, 488), (90, 90, 90))
for i, s in enumerate((0, 1.5, 3.4, 4.5)): pv.paste(view(s), (i % 2 * 408, i // 2 * 248))
pv.save(os.path.join(root, "build", "banner_preview.png"))
view(1.5, 3).crop((70, 10, 330, 235)).resize((1040, 900), Image.LANCZOS).save(os.path.join(root, "build", "banner_big.png"))
for name, mat, (v, n, t, ix) in parts:  # every triangle must turn the way its light direction says, or the 3DS leaves it out
    q = ix.reshape(-1, 3); c = np.cross(v[q[:, 1]] - v[q[:, 0]], v[q[:, 2]] - v[q[:, 0]]); d = (c * n[q].mean(1)).sum(1); print(name, "right way round", int((d > 0).sum()), "wrong", int((d < 0).sum()))
    w = q[2 if name in ("letters", "world") else 4:]; a = v[w]; mid = a.mean(1); area = np.linalg.norm(np.cross(a[:, 1] - a[:, 0], a[:, 2] - a[:, 0]), axis=1) / 2; m = n[w].mean(1); print("   sides point", "OUT" if (area * (m * mid).sum(1)).sum() > 0 else "IN")
