"""listen.py file.wav: what is in a recording, second by second (nobody can hear it here)."""
import wave, sys, numpy as np
w = wave.open(sys.argv[1]); a = np.frombuffer(w.readframes(w.getnframes()), "<i2").reshape(-1, 2).astype(float); R = 32728
N = "C C# D D# E F F# G G# A A# B".split()
def note(f): m = round(69 + 12 * np.log2(f / 440)); return N[m % 12] + str(m // 12 - 1)
print("seconds", round(len(a) / R, 1), "peak", int(abs(a).max()), "clipped", int((abs(a) > 32700).sum()))
for s in range(len(a) // R):
    x = a[s * R:(s + 1) * R]; f = np.abs(np.fft.rfft(x.mean(1) * np.hanning(R))); f[:40] = 0; f[4000:] = 0; out = []
    for _ in range(5):
        k = int(f.argmax())
        if f[k] < 1000: break
        out.append(note(k)); f[max(0, k - k // 25 - 2):k + k // 25 + 3] = 0
    print(s, "rms L/R", x.std(0).round().astype(int), " ".join(out))
