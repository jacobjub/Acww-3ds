"""makecia.py: build/cia/banner.gltf + banner.bcwav + the port's .elf -> build/cia/acww-port.cia. Uses tools/pycgfx (read through first) and tools/makerom."""
import glob, json, os, struct, subprocess, sys, types
import numpy as np
from PIL import Image
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); C = os.path.join(root, "build", "cia"); P = os.path.join(root, "src", "port")
# ---- a small stand-in for gltflib: the JSON as objects; whatever is missing is None
class Obj:
    def __init__(self, **k): self.__dict__.update(k)
    def __getattr__(self, n):
        if n.startswith("__"): raise AttributeError(n)
        return None
wrap = lambda v: Obj(**{k: wrap(x) for k, x in v.items()}) if isinstance(v, dict) else [wrap(x) for x in v] if isinstance(v, list) else v
class GLTF:
    def __init__(self, path): self.dir = os.path.dirname(path); self.model = wrap(json.load(open(path)))
    def get_resource(self, uri): return Obj(data=open(os.path.join(self.dir, uri), "rb").read())
m = types.ModuleType("gltflib"); m.GLTF = GLTF; m.Accessor = m.Sampler = m.Material = m.PBRMetallicRoughness = Obj; sys.modules["gltflib"] = m
sys.dont_write_bytecode = True; sys.path.insert(0, glob.glob(os.path.join(root, "tools", "pycgfx", "pycgfx-*"))[0])
import main as pycgfx
cg = pycgfx.write(pycgfx.convert_gltf(GLTF(os.path.join(C, "banner.gltf")))); open(os.path.join(C, "banner.cgfx"), "wb").write(cg); print("CGFX", len(cg), "of", 0x80000); assert len(cg) <= 0x80000 and struct.unpack_from("<I", cg, 12)[0] == len(cg)
def lz11(d):
    o = bytearray(struct.pack("<I", 0x11 | len(d) << 8)); seen = {}; i = 0; n = len(d)
    while i < n:
        at = len(o); o.append(0); f = 0
        for b in range(8):
            if i >= n: break
            best = 0
            for p in reversed(seen.get(d[i:i + 3], ())[-24:]):
                if i - p > 4096: break
                if i - p < 2: continue
                k = 0
                while k < 0x110 and i + k < n and d[p + k] == d[i + k]: k += 1
                if k > best: best, src = k, p
            step = best if best >= 3 else 1
            if best >= 3:
                f |= 128 >> b; ds = i - src - 1
                if best <= 16: o += bytes([(best - 1) << 4 | ds >> 8, ds & 255])
                else: v = best - 17; o += bytes([v >> 4, (v & 15) << 4 | ds >> 8, ds & 255])
            else: o.append(d[i])
            for j in range(i, i + step): seen.setdefault(d[j:j + 3], []).append(j)
            i += step
        o[at] = f
    return bytes(o + b"\0" * (-len(o) % 4))
def unlz11(b):
    n = struct.unpack_from("<I", b)[0] >> 8; o = bytearray(); i = 4
    while len(o) < n:
        f = b[i]; i += 1
        for k in range(8):
            if len(o) >= n: break
            if f & 128 >> k:
                h = b[i] >> 4
                if h == 0: l = ((b[i] & 15) << 4 | b[i + 1] >> 4) + 17; i += 1
                elif h == 1: l = ((b[i] & 15) << 12 | b[i + 1] << 4 | b[i + 2] >> 4) + 273; i += 2
                else: l = h + 1
                ds = ((b[i] & 15) << 8 | b[i + 1]) + 1; i += 2
                for _ in range(l): o.append(o[-ds])
            else: o.append(b[i]); i += 1
    return bytes(o)
z = lz11(cg); assert unlz11(z) == cg
wav = open(os.path.join(C, "banner.bcwav"), "rb").read(); at = 0x88 + len(z); at += -at % 32
bnr = (b"CBMD" + struct.pack("<II", 0, 0x88)).ljust(0x84, b"\0") + struct.pack("<I", at) + z; bnr = bnr.ljust(at, b"\0") + wav
open(os.path.join(C, "banner.bnr"), "wb").write(bnr); print("banner", len(bnr), "packed model", len(z))
cia = os.path.join(C, "acww-port.cia"); ver = int(sys.argv[1]) if len(sys.argv) > 1 else 25
if os.path.exists(cia): os.remove(cia)
r = subprocess.run([os.path.join(root, "tools", "makerom", "makerom.exe"), "-f", "cia", "-target", "t", "-exefslogo", "-o", cia, "-elf", os.path.join(P, "acww-port.elf"), "-rsf", os.path.join(P, "cia", "acww-port.rsf"), "-icon", os.path.join(P, "cia", "acww.smdh"), "-banner", os.path.join(C, "banner.bnr"), "-DROMFS=" + os.path.join(C, "romfs"), "-major", str(ver), "-minor", "0", "-micro", "0"], capture_output=True, text=True)
print("makerom", r.returncode, r.stdout, r.stderr); print(os.path.getsize(cia) if os.path.exists(cia) else "NO FILE")
