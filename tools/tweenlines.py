"""tweenlines.py <elf -g> <save>=<elf of the save>: what each source line of tween_match costs."""
import sys,os,struct,pickle,zlib,collections,subprocess
sys.path.append(os.path.dirname(os.path.abspath(__file__))); from tweencmp import *
f,p=sys.argv[2].split("="); _,S=syms(p); a,z=S["scenes"]; n_sc=round(z/463000) or 1; z//=n_sc; mem=[(b,zlib.decompress(d)) for b,d in pickle.load(open(os.path.join(H,"..","build",f"state_{f}.bin"),"rb"))[4]]
d=[next(m[a+i*z-b:a+i*z-b+z] for b,m in mem if b<=a<b+len(m)) for i in range(3)]
k=Run(sys.argv[1]); C=collections.Counter(); k.uc.hook_add(UC_HOOK_BLOCK,lambda u,a,n,_:C.__setitem__((a,n),C[(a,n)]+1))
k.uc.mem_write(0x10000000,d[0]); k.uc.mem_write(0x10200000,d[1]); print("matched",k.call("tween_match",0x10000000,0x10200000,0x10400000),"pieces",[struct.unpack_from("<I",x,z-4-4096*8)[0] for x in d])
A=collections.Counter()
for (a,n),c in C.items():
    for o in range(0,n,4): A[a+o]+=c
ks=sorted(A); out=subprocess.run(["C:/devkitPro/devkitARM/bin/arm-none-eabi-addr2line.exe","-e",sys.argv[1]],input="\n".join(map(hex,ks)),capture_output=True,text=True).stdout.split("\n"); L=collections.Counter()
for a,l in zip(ks,out): L[l.split("/")[-1].split(" ")[0]]+=A[a]
src=open(os.path.join(H,"..","src/port/source/tween.c")).read().split("\n"); T=sum(A.values())
for l,n in L.most_common(24):
    f,_,i=l.partition(":"); print(f"{n*100/T:5.1f}% {n:8} {l:14}",src[int(i)-1].strip()[:120] if "tween" in f and i.isdigit() else "")
