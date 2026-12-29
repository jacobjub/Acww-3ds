"""gxbench.py <save> <gx.c> [words]: replays the recorded 3D command stream of a save point through one version of gx.c alone.
Prints instructions per picture, the share of each function and command, and writes every picture to build/gxb_<name>.bin for gxcmp."""
import os,sys,struct,zlib,pickle,subprocess,collections,bisect,time
H=os.path.dirname(os.path.abspath(__file__)); R=os.path.join(H,".."); from_=sys.argv[2]; name=sys.argv[1]+"_"+(sys.argv[4] if len(sys.argv)>4 else "x")
sys.path.insert(0,os.path.join(H,"pylib"))
from unicorn import *; from unicorn.arm_const import *
def syms(p):
    e=open(p,"rb").read(); sh,=struct.unpack_from("<I",e,32); es,n=struct.unpack_from("<HH",e,46); q=[struct.unpack_from("<10I",e,sh+es*i) for i in range(n)]
    return e,{e[q[x[6]][4]+a:e.index(b"\0",q[x[6]][4]+a)].decode():v for x in q if x[1]==2 for a,v in (struct.unpack_from("<II",e,o) for o in range(x[4],x[4]+x[5],16))}
_,C=syms(os.path.join(R,"src/port/test/core.elf")); st=pickle.load(open(os.path.join(R,"build",f"state_{sys.argv[1]}.bin"),"rb"))
mem=[(a,zlib.decompress(z)) for a,z in st[4]]
def rd(a,n):
    for b,d in mem:
        if b<=a<b+len(d): return d[a-b:a-b+n]
n,=struct.unpack("<I",rd(C["gx_log_n"],4)); log=rd(C["gx_log"],0x800000); want=int(sys.argv[3]) if len(sys.argv)>3 else 400000
want=min(want,n,0x100000); stream=b"".join(log[(i&0xFFFFF)*8:(i&0xFFFFF)*8+8] for i in range(n-want,n))
# start right after a swap (command 50) so that the packed-command state is clean
w=struct.unpack(f"<{want*2}I",stream); s=next(i for i in range(want) if w[2*i]==0x540)+1; want-=s
stub=os.path.join(R,"build",f"gxb_{name}.c"); elf=stub[:-2]+".elf"
open(stub,"w").write('#include "gx.h"\nvoid plat_scene(struct Scene *s){(void)s;__asm__("svc 1");}\nvoid *memcpy(void*d,const void*s,__SIZE_TYPE__ n){char*a=d;const char*b=s;while(n--)*a++=*b++;return d;}void *memset(void*d,int c,__SIZE_TYPE__ n){char*a=d;while(n--)*a++=c;return d;}\n'
 'u32 buf[0x200000];void _start(void){u32 n=buf[0];const u32*p=buf+1;'
 '\n#ifdef GX_WORDS\nstatic u32 q[4096];while(n){u32 r=p[0],k=0;while(n&&p[0]==r&&k<4096){q[k++]=p[1];p+=2;n--;}gx_words(r,q,k);}\n#else\nwhile(n--){gx_word(p[0],p[1]);p+=2;}\n#endif\n__asm__("svc 2");}\n')
G="C:/devkitPro/devkitARM/bin/arm-none-eabi-gcc.exe"
x=["-DGX_WORDS"] if "gx_words" in open(from_).read() else []
subprocess.run([G,"-std=gnu11","-O2","-march=armv6k","-mtune=mpcore","-mfloat-abi=hard","-mtp=soft","-nostdlib","-fno-builtin","-Ttext=0x100000",*x,"-I",os.path.join(R,"src/port/source"),stub,from_,"-o",elf,"-lgcc"],check=True)
e,S=syms(elf); uc=Uc(UC_ARCH_ARM,UC_MODE_ARM); uc.ctl_set_cpu_model(UC_CPU_ARM_11MPCORE); uc.mem_map(0x100000,0x4000000); ph,=struct.unpack_from("<I",e,28)
for i in range(struct.unpack_from("<H",e,44)[0]):
    t,o,v,_,f,_,_,_=struct.unpack_from("<8I",e,ph+32*i)
    if t==1: uc.mem_write(v,e[o:o+f])
uc.mem_write(S["buf"],struct.pack("<I",want)+stream[s*8:]); uc.reg_write(UC_ARM_REG_C1_C0_2,0xF<<20); uc.reg_write(UC_ARM_REG_FPEXC,0x40000000); uc.reg_write(UC_ARM_REG_SP,0x4000000)
prof=collections.Counter(); uc.hook_add(UC_HOOK_BLOCK,lambda u,a,z,_:prof.__setitem__(a,prof[a]+z//4))
pics=[]
def svc(u,no,_):
    k=struct.unpack("<I",u.mem_read(u.reg_read(UC_ARM_REG_PC)-4,4))[0]&0xFF
    if k==2: u.emu_stop()
    else: pics.append(bytes(u.mem_read(u.reg_read(UC_ARM_REG_R0),20+12288*28+65536+1024*20+4+4096*8)))
uc.hook_add(UC_HOOK_INTR,svc); t=time.time(); uc.emu_start(S["_start"],0)
fn=sorted((v,k) for k,v in S.items() if not k.startswith("$") and v<0x110000); fa=[v for v,_ in fn]; c=collections.Counter()
for a,z in prof.items(): c[fn[bisect.bisect_right(fa,a)-1][1]]+=z
T=c.total(); print(f"{name}: {want} words, {len(pics)} pictures, {T//max(1,len(pics))} instructions each ({time.time()-t:.0f}s)",", ".join(f"{k} {v*100//T}%" for k,v in c.most_common(9)))
pickle.dump(pics,open(os.path.join(R,"build",f"gxb_{name}.bin"),"wb"))
P=[0]*128
for i,v in {0x10:1,0x12:1,0x13:1,0x14:1,0x16:16,0x17:12,0x18:16,0x19:12,0x1A:9,0x1B:3,0x1C:3,0x23:2,0x34:32,0x40:1,0x50:1,0x60:1,0x70:3,0x71:2,0x72:1}.items(): P[i]=v
for i in list(range(0x20,0x23))+list(range(0x24,0x2C))+list(range(0x30,0x34)): P[i]=1
k=collections.Counter(); ns=0; packed=0; q=[]; norm=set(); hit=0; lights=collections.Counter(); at=nx=0
def do(c,a):
    global hit,at,nx
    k[c]+=1
    if c==0x21:
        hit+=a[0] in norm; norm.add(a[0]); lights[bin(at&15).count("1")]+=1
    elif c in (0x14,0x12,0x15,0x16,0x17,0x18,0x19,0x1A,0x1B,0x30,0x31,0x32,0x33,0x34): norm.clear()
    elif c==0x29: nx=a[0]
    elif c==0x40: at=nx
for i in range(s,s+want):
    r,v=w[2*i],w[2*i+1]
    if r>=0x440:
        c=(r-0x400)>>2&0x7F; q.append(v)
        if len(q)>=P[c]: do(c,q); q=[]
    else:
        if not packed: packed=v; q=[]
        else: q.append(v)
        while packed and len(q)>=P[packed&0x7F]:
            c=packed&0x7F; packed>>=8
            if c: do(c,q)
            q=[]
print("commands per picture:",{hex(a):b//len(pics) for a,b in k.most_common(16)}); print("normals already seen in the same state: %d%%"%(hit*100//max(1,k[0x21])),"lights",dict(lights), "ports", collections.Counter(w[2*i]>=0x440 for i in range(s,s+want)))
