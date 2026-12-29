"""caught.py <save>..: what the kernel still had to catch, and whether known.h has it."""
import sys,os,pickle,zlib,struct,re
H=os.path.dirname(os.path.abspath(__file__)); e=open(os.environ.get("ELF") or os.path.join(H,"..","src","port","test","core.elf"),"rb").read(); sh,=struct.unpack_from("<I",e,32); es,n=struct.unpack_from("<HH",e,46); q=[struct.unpack_from("<10I",e,sh+es*i) for i in range(n)]
S={e[q[x[6]][4]+a:e.index(b"\0",q[x[6]][4]+a)].decode():v for x in q if x[1]==2 for a,v in (struct.unpack_from("<II",e,o) for o in range(x[4],x[4]+x[5],16))}
K={}
for a,b,c in re.findall(r"\{0x(\w+), 0x(\w+), 0x(\w+)\}",open(os.path.join(H,"..","src/port/source/known.h")).read()): K.setdefault(int(a,16),[]).append((b,c))
for s in sys.argv[1:]:
    m=[(a,zlib.decompress(z)) for a,z in pickle.load(open(os.path.join(H,"..","build",f"state_{s}.bin"),"rb"))[4]]
    def rd(a,n):
        for b,d in m:
            if b<=a<b+len(d): return d[a-b:a-b+n]
    n,=struct.unpack("<I",rd(S["core_stats"]+40,4)); print(s,n,"caught")
    for i in range(min(n,256)):
        pc,op,far=struct.unpack("<3I",rd(S["core_caught"]+12*i,12)); print(f"  {pc:08x} {op:08x} -> {far:08x}  before: {rd((pc&~1)-6,12).hex(' ',2)}  known here: {K.get(pc)}")
