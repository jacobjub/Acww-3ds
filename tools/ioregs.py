"""ioregs.py <save>=<elf> <save>=<elf>: compare the emulated 2D registers (4000000-400006F, 4001000-400106F) of two save points."""
import sys,os,pickle,zlib,struct,re
H=os.path.dirname(os.path.abspath(__file__)); R=[]
for x in sys.argv[1:]:
    s,f=x.split("="); e=open(os.path.join(H,"..","build",f),"rb").read(); sh,=struct.unpack_from("<I",e,32); es,n=struct.unpack_from("<HH",e,46); q=[struct.unpack_from("<10I",e,sh+es*i) for i in range(n)]
    S={e[q[k[6]][4]+a:e.index(b"\0",q[k[6]][4]+a)].decode():v for k in q if k[1]==2 for a,v in (struct.unpack_from("<II",e,o) for o in range(k[4],k[4]+k[5],16))}
    io=S[os.environ.get("IO","core_io")]; m=[(a,zlib.decompress(z)) for a,z in pickle.load(open(os.path.join(H,"..","build",f"state_{s}.bin"),"rb"))[4]]
    R.append(b"".join(d[io-a+o:io-a+o+0x70] for a,d in m if a<=io<a+len(d) for o in (0,0x1000)))
print("bytes",len(R[0]),len(R[1])); 
for i in range(0,min(map(len,R)),2):
    if R[0][i:i+2]!=R[1][i:i+2]: print(f"{0x4000000+(i if i<0x70 else i-0x70+0x1000):08x}", *(r[i:i+2][::-1].hex() for r in R))
for r in R: print("BG0-3CNT",[r[i:i+2][::-1].hex() for i in (8,10,12,14)])
