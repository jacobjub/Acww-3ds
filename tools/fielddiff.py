"""fielddiff.py addr len save1 save2 ...: words that differ between save points."""
import sys, os, pickle, zlib, struct
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
a, n = int(sys.argv[1], 16), int(sys.argv[2], 16); M = []
for s in sys.argv[3:]:
    m = {x: zlib.decompress(y) for x, y in pickle.load(open(f"{root}/build/state_{s}.bin", "rb"))[4]}; M.append(m[0x1ff8000])
print("off", *sys.argv[3:])
for o in range(0, n, 4):
    v = [struct.unpack_from("<I", m, a + o - 0x1ff8000)[0] for m in M]
    if len(set(v)) > 1: print(f"+{o:x}", *[f"{x:08x}" for x in v])
