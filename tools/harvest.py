"""harvest.py: every hardware access that was ever caught and patched in any save point -> src/port/source/known.h, so that they are patched before they run."""
import os,glob,pickle,zlib,struct,collections
from concurrent.futures import ProcessPoolExecutor
import numpy as np
H=os.path.dirname(os.path.abspath(__file__)); B=os.path.join(H,"..","build"); STUB=int(os.environ["STUB"],16)
def one(f):
    try: mem=pickle.load(open(f,"rb"))[4]
    except Exception as e: return f,None
    best=[]
    for a,z in mem:
        if not 0x100000<=a<0xF00000: continue
        w=np.frombuffer(zlib.decompress(z),"<u4"); 
        for i in np.flatnonzero(w==STUB):   # site 0's stub (or the first patched one)
            i=int(i)
            if i<2 or not 0x01FF8000<=w[i-2]<0x02400000: continue
            r=[]; k=0; j=i-2
            while j+4<=len(w) and k<4096:
                pc,op,stub,prev=(int(x) for x in w[j:j+4])
                if not 0x01FF8000<=pc<0x02400000 or stub not in (0,STUB+k*40): break
                r.append((pc,op,stub!=0,prev)); j+=4; k+=1
            if len(r)>len(best): best=r
    return os.path.basename(f),best
if __name__=="__main__":
    U={}; n=0
    with ProcessPoolExecutor(6) as p:
        for f,r in p.map(one,sorted(glob.glob(os.path.join(B,"state_*.bin")))):
            if not r: print("none in",f); continue
            n+=1; new=[x for x in r if x[2] and x[:2] not in U]
            for x in new: U[x[:2]]=x[3]
            if new: print(f"{f:24} {len(r):4} sites, {len(new):4} new, total {len(U)}")
    import re
    for f in glob.glob(os.path.join(H,"..","crashes","port*.log")):
        for x in re.findall(r"caught at (\w+): (\w+), \w+",open(f,errors="replace").read()): U.setdefault((int(x[0],16),int(x[1],16)),0)
    L=sorted(U.items()); at=collections.Counter("main" if 0x02000000<=pc<0x0217A6C0 else "itcm" if pc<0x02000000 else "overlay area" for (pc,op),_ in L)
    print(n,"saves",len(L),"places",dict(at))
    open(os.path.join(H,"..","src/port/source/known.h"),"w",newline="\n").write("// Made by tools/harvest.py: where the game's code touches the hardware (bit 0: Thumb) and the code there (Thumb: with the instruction after it).\n// The third number: the instruction before it, | 0x10000, where that one has to go along.\nstatic const u32 known[][3] = {\n"+"".join(f"    {{0x{pc:08X}, 0x{op:08X}, 0x{pr:X}}},\n" for (pc,op),pr in L)+"};\n")
