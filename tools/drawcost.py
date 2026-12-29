"""drawcost.py <save> [elf]: how many ARM instructions layers_draw takes for each engine, from a save point, and a hash of the picture.
With the ELF the save point was made with as a third argument, another build can be measured on the same scene."""
import os,sys,hashlib,struct,zlib,pickle
H=os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0,os.path.join(H,"pylib"))
from unicorn import *; from unicorn.arm_const import *
elf=open(sys.argv[2] if len(sys.argv)>2 else os.path.join(H,"..","src","port","test","core.elf"),"rb").read(); S={}
sh,=struct.unpack_from("<I",elf,32); es,n=struct.unpack_from("<HH",elf,46); sec=[struct.unpack_from("<10I",elf,sh+es*i) for i in range(n)]
for s in sec:
    if s[1]==2:
        st=sec[s[6]]
        for o in range(s[4],s[4]+s[5],16):
            a,v=struct.unpack_from("<II",elf,o); S[elf[st[4]+a:elf.index(b"\0",st[4]+a)].decode()]=v
def syms(p):
    e=open(p,"rb").read(); sh,=struct.unpack_from("<I",e,32); es,n=struct.unpack_from("<HH",e,46); q=[struct.unpack_from("<10I",e,sh+es*i) for i in range(n)]
    return {e[q[x[6]][4]+a:e.index(b"\0",q[x[6]][4]+a)].decode():v for x in q if x[1]==2 for a,v in (struct.unpack_from("<II",e,o) for o in range(x[4],x[4]+x[5],16))}
st=pickle.load(open(os.path.join(H,"..","build",f"state_{sys.argv[1]}.bin"),"rb"))
uc=Uc(UC_ARCH_ARM,UC_MODE_ARM); uc.ctl_set_cpu_model(UC_CPU_ARM_11MPCORE)
for a,z in st[4]:
    b=zlib.decompress(z); uc.mem_map(a,len(b)); uc.mem_write(a,b)
if len(sys.argv)>3:
    keep=bytes(uc.mem_read(syms(sys.argv[3])["io"],0x2000)); ph,=struct.unpack_from("<I",elf,28)
    for i in range(struct.unpack_from("<H",elf,44)[0]):
        t,o,v,_,f,m,_,_=struct.unpack_from("<8I",elf,ph+32*i)
        if t==1: uc.mem_write(v,elf[o:o+f]+bytes(m-f))
    uc.mem_write(S["io"],keep)
if os.environ.get("BLD"): uc.mem_write(S["io"]+0x50,struct.pack("<H",int(os.environ["BLD"],16)))
uc.mem_map(0x0F800000,0x200000); cnt=[0]
uc.reg_write(UC_ARM_REG_C1_C0_2,uc.reg_read(UC_ARM_REG_C1_C0_2)|0xF<<20); uc.reg_write(UC_ARM_REG_FPEXC,0x40000000)
uc.hook_add(UC_HOOK_BLOCK,lambda u,a,s,_: cnt.__setitem__(0,cnt[0]+s//4))
xs,ys=0x0F800000,0x0F801000; uc.mem_write(xs,struct.pack("<256H",*range(256))); uc.mem_write(ys,struct.pack("<256I",*[i*256 for i in range(256)]))
uc.hook_add(UC_HOOK_MEM_INVALID,lambda u,k,a,s,v,_: print("bad access",hex(a),"pc",hex(u.reg_read(UC_ARM_REG_PC)),"lr",hex(u.reg_read(UC_ARM_REG_LR)),"sp",hex(u.reg_read(UC_ARM_REG_SP))) and False)
for e in (0,1):
    cnt[0]=0; sp=0x0F9F0000
    uc.reg_write(UC_ARM_REG_CPSR,0x10)
    for r,v in ((UC_ARM_REG_R0,e),(UC_ARM_REG_R1,0x0F810000),(UC_ARM_REG_R2,0 if e else 0x0F890000),(UC_ARM_REG_R3,xs),(UC_ARM_REG_SP,sp),(UC_ARM_REG_LR,0x0F9FF000)): uc.reg_write(r,v)
    uc.mem_write(sp,struct.pack("<2I",ys,0 if e else 1)); uc.emu_start(S["layers_draw"],0x0F9FF000,timeout=60*10**6)
    if os.environ.get("PICOUT") and not e: open(os.environ["PICOUT"],"wb").write(uc.mem_read(0x0F810000,0x40000)+uc.mem_read(0x0F890000,0x40000))
    print("engine","AB"[e],cnt[0],"instructions","done" if uc.reg_read(UC_ARM_REG_PC)==0x0F9FF000 else "NOT DONE", hashlib.md5(uc.mem_read(0x0F810000,0x40000)+uc.mem_read(0x0F890000,0x40000)).hexdigest()[:12])
