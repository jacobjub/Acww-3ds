"""Compare the C 2D engines (layers.c) with render.py on dumps, 3D left out. usage: python -I cmp2d.py out.png dump..."""
import pickle, sys, os, io as sio, contextlib
import numpy as np
from PIL import Image
src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "render.py"), encoding="utf8").read().split("A = engine(0,")[0]
rows = []
for p in sys.argv[2:]:
    g = {}; sys.argv = ["render.py", p, "x"]; exec(src, g)
    a = np.frombuffer(g["d"]["img"], ">u4" if 0 else "<u4").reshape(3, 256, 256)[:, :192]; f = lambda i: np.stack([a[i] >> s & 255 for s in (24, 16, 8, 0)], -1).astype(float) / 255
    U, O, B = f(0), f(1), f(2); mine = U[..., :3] * (1 - O[..., 3:]) + O[..., :3] * O[..., 3:]
    with contextlib.redirect_stdout(sio.StringIO()):
        z = np.zeros((192, 256, 4), np.float32); ra = g["engine"](0, 0x06000000, 0x06400000, z); rb = g["engine"](0x1000, 0x06200000, 0x06600000, None)
    bl = g["r16"](0x50), g["r16"](0x52), g["r16"](0x1050), g["r32"](0) >> 13 & 7, g["r32"](0x1000) >> 13 & 7
    print(os.path.basename(p), "differing pixels: A", int((abs(mine - ra).max(-1) > .02).sum()), "B", int((abs(B[..., :3] - rb).max(-1) > .02).sum()), "blend/windows", [hex(x) for x in bl])
    rows.append(np.concatenate([B[..., :3], rb, mine, ra], 1))
Image.fromarray((np.concatenate(rows) * 255).clip(0, 255).astype(np.uint8)).save(sys.argv and "build/cmp2d.png")
