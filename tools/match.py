"""match.py <elf> <new tag> pair_x_*.bin (in order): run tween_match of another build over recorded pictures; writes pair_<new tag>_*.bin for slide.py and fit.py."""
import sys, struct, os
H=os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0,os.path.join(H,"pylib"))
from unicorn import *; from unicorn.arm_const import *
elf=open(sys.argv[1],"rb").read(); S={}
sh,=struct.unpack_from("<I",elf,32); es,n=struct.unpack_from("<HH",elf,46); sec=[struct.unpack_from("<10I",elf,sh+es*i) for i in range(n)]
for s in sec:
    if s[1]==2:
        st=sec[s[6]]
        for o in range(s[4],s[4]+s[5],16):
            a,v=struct.unpack_from("<II",elf,o); S[elf[st[4]+a:elf.index(b"\0",st[4]+a)].decode()]=v
uc=Uc(UC_ARCH_ARM,UC_MODE_ARM); uc.ctl_set_cpu_model(UC_CPU_ARM_11MPCORE); uc.mem_map(0x100000,0x1000000); ph,=struct.unpack_from("<I",elf,28)
for i in range(struct.unpack_from("<H",elf,44)[0]):
    t,o,v,_,f,m,_,_=struct.unpack_from("<8I",elf,ph+32*i)
    if t==1 and f: uc.mem_write(v,elf[o:o+f])
uc.reg_write(UC_ARM_REG_C1_C0_2,uc.reg_read(UC_ARM_REG_C1_C0_2)|0xF<<20); uc.reg_write(UC_ARM_REG_FPEXC,0x40000000)
uc.mem_map(0x20000000,0x400000); cnt=[0]; uc.hook_add(UC_HOOK_BLOCK,lambda u,a,s,_: cnt.__setitem__(0,cnt[0]+s//4))
SC=20+12288*28+65536+1024*20+4+4096*8; W=[0x20000000,0x20100000]; F=0x20200000; k=0; most=0; tot=0
for i,p in enumerate(sys.argv[3:]):
    b=open(p,"rb").read(); nv,=struct.unpack_from("<I",b); uc.mem_write(W[i&1],b[:SC])
    if i:
        cnt[0]=0
        for r,v in ((UC_ARM_REG_CPSR,0x10),(UC_ARM_REG_R0,W[1-(i&1)]),(UC_ARM_REG_R1,W[i&1]),(UC_ARM_REG_R2,F),(UC_ARM_REG_SP,0x203F0000),(UC_ARM_REG_LR,0x203FF000)): uc.reg_write(r,v)
        uc.emu_start(S["tween_match"],0x203FF000,timeout=60*10**6); k+=1; tot+=cnt[0]; most=max(most,cnt[0])
        q=p.replace("pair_"+os.path.basename(p).split("_")[1],"pair_"+sys.argv[2]); open(q,"wb").write(b[:SC]+bytes(uc.mem_read(F,nv*24)))
print("pictures",k,"instructions each",tot//max(k,1),"most",most)
