"""Stage 1 feasibility: unpack ARM9 + overlays from the user's own ROM and
measure what stands between the code and a 3DS user-mode process.
usage: python -I analyze.py <rom.nds> <outdir>"""
import os
import struct
import sys
from collections import Counter

rom = open(sys.argv[1], "rb").read()
out = sys.argv[2]
os.makedirs(out, exist_ok=True)


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def blz(data):
    """Nintendo backwards LZ. Returns data unchanged if there is no valid footer."""
    if len(data) < 8:
        return data
    info, extra = struct.unpack_from("<II", data, len(data) - 8)
    hdr, clen = info >> 24, info & 0xFFFFFF
    if extra == 0 or not 8 <= hdr <= 11 or clen > len(data) or clen < hdr:
        return data
    buf = bytearray(data) + bytearray(extra)
    src, dst, stop = len(data) - hdr, len(buf), len(data) - clen
    while src > stop:
        src -= 1
        flags = buf[src]
        for bit in range(7, -1, -1):
            if src <= stop:
                break
            if flags >> bit & 1:
                src -= 2
                v = buf[src + 1] << 8 | buf[src]
                disp = (v & 0xFFF) + 3
                for _ in range((v >> 12) + 3):
                    dst -= 1
                    buf[dst] = buf[dst + disp]
            else:
                src -= 1
                dst -= 1
                buf[dst] = buf[src]
    return bytes(buf)


off, entry, load, size = struct.unpack_from("<4I", rom, 0x20)
raw = rom[off:off + size]

# Module params sit just before the 0xDEC00621 / 0x2106C0DE marker pair.
m = raw.find(struct.pack("<II", 0xDEC00621, 0x2106C0DE))
print("module params marker:", hex(m))
arm9 = raw
if m >= 0:
    p = struct.unpack_from("<7I", raw, m - 0x1C)
    names = ("autoload_list", "autoload_end", "autoload_start",
             "bss_start", "bss_end", "compressed_end", "sdk_version")
    for n, v in zip(names, p):
        print(f"  {n:15} {v:#010x}")
    if p[5]:
        end = p[5] - load
        arm9 = blz(raw[:end])
print(f"arm9: {size:#x} -> {len(arm9):#x}, entry {entry:#x}")
open(os.path.join(out, "arm9.bin"), "wb").write(arm9)

mods = [("arm9", load, arm9)]
if m >= 0:
    pos = p[2] - load
    for i, o in enumerate(range(p[0] - load, p[1] - load, 12)):
        a, s, b = struct.unpack_from("<3I", arm9, o)
        print(f"autoload {i}: addr {a:#010x} size {s:#x} bss {b:#x}")
        blob = arm9[pos:pos + s]
        pos += s
        mods.append((f"autoload{i}", a, blob))
        open(os.path.join(out, f"autoload{i}.bin"), "wb").write(blob)

oo, os_ = struct.unpack_from("<2I", rom, 0x50)
fat = u32(rom, 0x48)
hi, bad, bases = 0, 0, Counter()
for o in range(oo, oo + os_, 32):
    i, ram, rs, bs, _, _, fid, fl = struct.unpack_from("<8I", rom, o)
    s, e = struct.unpack_from("<2I", rom, fat + 8 * fid)
    blob = rom[s:e]
    if fl >> 24 & 1:
        blob = blz(blob[:fl & 0xFFFFFF])
    if len(blob) != rs:
        bad += 1
    bases[ram] += 1
    hi = max(hi, ram + rs + bs)
    mods.append((f"ov{i:03}", ram, blob))
    open(os.path.join(out, f"ov{i:03}_{ram:08x}.bin"), "wb").write(blob)
print(f"overlays: {os_ // 32}, size mismatches: {bad}, highest end {hi:#x}")
print("overlay slots:", ", ".join(f"{k:#x} x{v}" for k, v in sorted(bases.items())))
print(f"total code+data: {sum(len(b) for _, _, b in mods) / 1048576:.2f} MiB")

# Aligned words only. These are upper bounds: data can look like either pattern.
regs, cop, irq = Counter(), Counter(), Counter()
regions = Counter()
for name, _, b in mods:
    for (w,) in struct.iter_unpack("<I", b[:len(b) & ~3]):
        if 0x04000000 <= w < 0x04001100:
            regs[name] += 1
            r = w & 0xFFFFFF
            regions["2D-A/disp" if r < 0xB0 else "DMA/timer/keys" if r < 0x180
                    else "IPC/card" if r < 0x204 else "IRQ/VRAM/power" if r < 0x280
                    else "math" if r < 0x2C0 else "3D engine" if r < 0x700
                    else "2D-B" if r >= 0x1000 else "other"] += 1
        if w >> 28 == 0xE and w & 0x0F000F10 == 0x0E000F10:
            cop[name] += 1
        if w & 0xFFB0FFF0 in (0xE120F000, 0xE121F000):
            irq[name] += 1
for t, c in (("I/O register literals", regs), ("CP15 candidates", cop),
             ("MSR cpsr candidates", irq)):
    print(f"{t}: {sum(c.values())} in {len(c)} modules; top {c.most_common(6)}")
print("I/O by block:", dict(regions))
