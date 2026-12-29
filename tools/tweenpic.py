"""tweenpic.py dump k out.dump: replace the 3D picture by the one k (0..1) of the way from the picture before it."""
import pickle, struct, sys, numpy as np
d = pickle.load(open(sys.argv[1], "rb")); k = float(sys.argv[2]); s = bytearray(d["scene"]); n, = struct.unpack_from("<I", s, 0)
v = np.frombuffer(s, np.float32, n * 7, 20).reshape(n, 7).copy(); w = np.frombuffer(d["was"], np.float32, n * 6).reshape(n, 6)
v[:, :6] = w * (1 - k) + v[:, :6] * k; s[20:20 + n * 28] = v.tobytes(); d["scene"] = bytes(s); pickle.dump(d, open(sys.argv[3], "wb"))
