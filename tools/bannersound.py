"""bannersound.py <in.wav> <start s> <out.bcwav>: 2.9 seconds of the title music as the HOME Menu's banner sound (CWAV, PCM16)."""
import sys, wave, struct, numpy as np
w = wave.open(sys.argv[1]); R = w.getframerate(); a = np.frombuffer(w.readframes(w.getnframes()), "<i2").reshape(-1, 2).astype(float)
lv = [int(np.sqrt((a[i:i + R // 4] ** 2).mean())) for i in range(0, len(a) - R // 4, R // 4)]; print("loudness per quarter second", lv)
s = int(float(sys.argv[2]) * R); a = a[s:s + int(2.9 * R)]; f = np.minimum(1, np.arange(len(a))[::-1] / (.7 * R)) * np.minimum(1, np.arange(len(a)) / (.02 * R)); a *= f[:, None]; a *= 16000 / abs(a).max(); a = a.round().astype("<i2"); n = len(a)
chans = [a[:, c].tobytes() for c in range(2)]; chans = [c + b"\0" * (-len(c) % 32) for c in chans]
ref = lambda t, o: struct.pack("<HHI", t, 0, o)
tab = struct.pack("<I", 2) + ref(0x7100, 20) + ref(0x7100, 40)
info = struct.pack("<BBHIIII", 1, 0, 0, R, 0, n, 0) + tab + b"".join(ref(0x1F00, 0x18 + i * len(chans[0])) + ref(0, 0xFFFFFFFF) + b"\0\0\0\0" for i in range(2))
info = b"INFO" + struct.pack("<I", 8 + len(info) + (-(8 + len(info)) % 32)) + info; info += b"\0" * (-len(info) % 32)
data = b"\0" * 0x18 + b"".join(chans); data = b"DATA" + struct.pack("<I", 8 + len(data)) + data
h = b"CWAV" + struct.pack("<HHIIHH", 0xFEFF, 0x40, 0x02010000, 0x40 + len(info) + len(data), 2, 0) + ref(0x7000, 0x40) + struct.pack("<I", len(info)) + ref(0x7001, 0x40 + len(info)) + struct.pack("<I", len(data))
o = h.ljust(0x40, b"\0") + info + data; open(sys.argv[3], "wb").write(o); print("sound", len(o), "bytes", n / R, "s")
