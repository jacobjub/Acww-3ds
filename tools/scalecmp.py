"""scalecmp.py <old elf> <new elf> <layer files from drawcost PICOUT..>: scale_plane of two builds on the same pictures: work, and whether the result is the same."""
import sys,os,struct,hashlib
H=os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0,os.path.join(H,"pylib"))
from unicorn import *; from unicorn.arm_const import *
for f in sys.argv[3:]:
    d=open(f,"rb").read()
    for p in sys.argv[1:3]:
        e=open(p,"rb").read(); S={}; sh,=struct.unpack_from("<I",e,32); es,n=struct.unpack_from("<HH",e,46); q=[struct.unpack_from("<10I",e,sh+es*i) for i in range(n)]
        for x in q:
            if x[1]==2:
                for o in range(x[4],x[4]+x[5],16): a,v=struct.unpack_from("<II",e,o); S[e[q[x[6]][4]+a:e.index(b"\0",q[x[6]][4]+a)].decode()]=v
        uc=Uc(UC_ARCH_ARM,UC_MODE_ARM); uc.ctl_set_cpu_model(UC_CPU_ARM_11MPCORE); uc.mem_map(0x100000,0xe00000); uc.mem_map(0x10000000,0x400000); ph,=struct.unpack_from("<I",e,28)
        for i in range(struct.unpack_from("<H",e,44)[0]):
            t,o,v,_,z,m,_,_=struct.unpack_from("<8I",e,ph+32*i)
            if t==1: uc.mem_write(v,e[o:o+z])
        uc.reg_write(UC_ARM_REG_C1_C0_2,0xF<<20); uc.reg_write(UC_ARM_REG_FPEXC,0x40000000); c=[0]; uc.hook_add(UC_HOOK_BLOCK,lambda u,a,s,_: c.__setitem__(0,c[0]+s//4)); r=[]
        for k in (0,1):
            uc.mem_write(0x10000000,d[k*0x40000:(k+1)*0x40000]); c[0]=0
            for g,v in ((UC_ARM_REG_R0,0x10000000),(UC_ARM_REG_R1,0x10080000),(UC_ARM_REG_R2,0x10100000),(UC_ARM_REG_R3,1),(UC_ARM_REG_SP,0x103F0000),(UC_ARM_REG_LR,0x103FF000)): uc.reg_write(g,v)
            uc.emu_start(S["scale_plane"],0x103FF000); r.append((c[0],hashlib.md5(uc.mem_read(0x10100000,0x100000)).hexdigest()[:10]))
        print(os.path.basename(f),os.path.basename(p),r)
