"""lines.py <save>: what each source line of layers_draw costs for engine A at a save point (needs core.elf built with -g: ELF of the save unchanged in code)."""
import os,sys,struct,zlib,pickle,subprocess,collections
H=os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0,os.path.join(H,"pylib")); src=open(os.path.join(H,"drawcost.py")).read()
src=src.replace("for e in (0,1):","H_=collections.Counter()\nuc.hook_add(UC_HOOK_BLOCK,lambda u,a,s,_:H_.__setitem__((a,s),H_[(a,s)]+1))\nfor e in (0,):")
exec(compile(src.replace("import os,sys","import collections,os,sys",1),"x","exec"))
A=collections.Counter()
for (a,s),n in H_.items():
    for k in range(0,s,4): A[a+k]+=n
k=sorted(A); out=subprocess.run(["C:/devkitPro/devkitARM/bin/arm-none-eabi-addr2line.exe","-e",sys.argv[2]],input="\n".join(hex(a) for a in k),capture_output=True,text=True).stdout.split("\n")
L=collections.Counter()
for a,l in zip(k,out): L[l.split("/")[-1].split(" ")[0]]+=A[a]
T=sum(A.values()); f=open(os.path.join(H,"..","src/port/source/layers.c")).read().split("\n")
for l,n in L.most_common(26):
    p,_,i=l.rpartition(":"); print(f"{n*100/T:5.1f}% {l:16}", f[int(i)-1].strip()[:110] if "layers" in p and i.isdigit() else "")
