"""a7dis.py <addr>[t] <len>: disassemble the ROM's ARM7 program. a7dis.py find: list where the sound tables are."""
import sys, struct, capstone, math, os
rom = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "rom", "acww.nds"), "rb").read()
off, ent, ram, size = struct.unpack_from("<4I", rom, 0x30); a7 = rom[off:off + size]
# start code copies parts elsewhere: autoload list
def words(o, n): return struct.unpack_from(f"<{n}I", a7, o)
segs = [(ram, a7)]
if __name__ == "__main__" and sys.argv[1] == "find":
    print(f"file {off:x} entry {ent:x} ram {ram:x} size {size:x}"); print("start:", [hex(x) for x in words(ent - ram, 8)])
    t = bytes([0, 6, 12, 19, 25, 31, 37, 43, 49, 54, 60, 65]); print("sine at", hex(a7.find(t)))
    p = struct.pack("<8H", *[round(65536 * 2 ** (i / 768)) - 65536 for i in range(8)]); print("pitch at", hex(a7.find(p)), p.hex())
    d = struct.pack("<4h", -651, -601, -562, -530); print("squares at", hex(a7.find(d))); d = struct.pack("<h", -32768); 
    k = bytes([143, 137, 132, 127]); print("attack at", hex(a7.find(k)), hex(a7.find(bytes([132, 137, 143])))); print("chan order", hex(a7.find(bytes([4, 5, 6, 7, 2, 0, 3, 1]))))
    for s in (b"SBNK", b"SEQ"): print(s, a7.find(s))
elif __name__ == "__main__":
    a = sys.argv[1]; th = a.endswith("t"); a = int(a.rstrip("t"), 16); n = int(sys.argv[2], 0); segs_ = os.environ.get("SEG")
    base = int(segs_, 16) if segs_ else ram  # SEG=<address the start of the file is mapped to>
    b = a7[a - base:a - base + n]; md = capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB if th else capstone.CS_MODE_ARM); md.skipdata = True
    for i in md.disasm(b, a):
        x = ""
        if "[pc" in i.op_str:
            try: im = int(i.op_str.split("#")[1].rstrip("]"), 0); q = (i.address + (4 if th else 8) & ~3) + im - base; x = f"   ; ={struct.unpack_from('<I', a7, q)[0]:08x}"
            except Exception: pass
        print(f"{i.address:08x} {i.mnemonic:7s} {i.op_str}{x}")
