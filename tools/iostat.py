"""iostat.py tag...: the 2D settings in each dump of a run, to see when something opens, fades or wipes."""
import pickle, struct, glob, sys
for tag in sys.argv[1:]:
    for f in sorted(glob.glob(f"build/dump_{tag}_*.bin")):
        d = pickle.load(open(f, "rb")); io = d["io"]; r = lambda o, n="H": struct.unpack_from("<" + n, io, o)[0]
        print(tag, f[-8:-4], "A %08x B %08x win %04x %04x in %04x out %04x bld %04x a %04x y %04x bright %04x/%04x pow %04x bg" % (r(0, "I"), r(0x1000, "I"), r(0x40), r(0x44), r(0x48), r(0x4a), r(0x50), r(0x52), r(0x54), r(0x6c), r(0x106c), r(0x304)), [hex(r(8 + 2 * i)) for i in range(4)])
