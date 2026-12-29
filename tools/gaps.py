"""gaps.py file.wav: finds stretches of exact silence cut into the sound, and sudden jumps. A clean recording has nearly none."""
import sys, wave, numpy as np
w = wave.open(sys.argv[1]); a = np.frombuffer(w.readframes(w.getnframes()), "<i2").reshape(-1, 2).astype(int)
z = np.concatenate([[0], (a == 0).all(1).astype(int), [0]]); s = np.where(np.diff(z) == 1)[0]; e = np.where(np.diff(z) == -1)[0]; n = e - s
k = (n > 20) & (n < 2000); u, c = np.unique(n[k], return_counts=True); o = np.argsort(-c)[:8]
print(len(a), "samples; silent cuts:", int(k.sum()), "lengths", [(int(u[i]), int(c[i])) for i in o], "starts", s[k][:14].tolist())
d = np.abs(np.diff(a, axis=0)).max(1); print("jumps > 1500:", int((d > 1500).sum()), "largest", int(d.max()))
