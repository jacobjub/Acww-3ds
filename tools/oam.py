"""oam.py <save>..: engine A's visible sprites in save points, with the 2D registers."""
import sys,os,pickle,zlib,struct
H=os.path.dirname(os.path.abspath(__file__)); SZ=[[(8,8),(16,16),(32,32),(64,64)],[(16,8),(32,8),(32,16),(64,32)],[(8,16),(8,32),(16,32),(32,64)]]
e=open(os.path.join(H,"..","src","port","test","core.elf"),"rb").read(); sh,=struct.unpack_from("<I",e,32); es,n=struct.unpack_from("<HH",e,46); q=[struct.unpack_from("<10I",e,sh+es*i) for i in range(n)]
S={e[q[x[6]][4]+a:e.index(b"\0",q[x[6]][4]+a)].decode():v for x in q if x[1]==2 for a,v in (struct.unpack_from("<II",e,o) for o in range(x[4],x[4]+x[5],16))}
for s in sys.argv[1:]:
    m=[(a,zlib.decompress(z)) for a,z in pickle.load(open(os.path.join(H,"..","build",f"state_{s}.bin"),"rb"))[4]]
    def rd(a,n):
        for b,d in m:
            if b<=a<b+len(d): return d[a-b:a-b+n]
    io=rd(S["io"],0x70); r=struct.unpack("<I",io[:4])[0]; print(s,"DISPCNT %08x BGCNT %s BLD %s"%(r,io[8:16].hex(),io[0x50:0x56].hex()))
    o=rd(0x07000000,1024)
    for k in range(128):
        a,b,c=struct.unpack_from("<3H",o,k*8)
        if a>>14==3 or (a>>9&1 and not a>>8&1): continue
        w,h=SZ[a>>14][b>>14]; x=(b&511)-(512 if b&256 else 0); y=a&255
        if y>=192 or x<=-w or x>=256: continue
        d=rd(0x06400000+(c&1023)*(32<<(r>>20&3) if r>>4&1 else 32),32); print(f"  {k:3} x {x:4} y {y:3} {w}x{h} tile {c&1023:4} pri {c>>10&3} pal {c>>12:2} kind {a>>10&3} affine {a>>8&1}")
