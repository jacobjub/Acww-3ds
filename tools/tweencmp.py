"""tweencmp.py <old elf> <new elf> <save>=<elf of the save>..: tween_match of two builds on the scenes of save points: same answers? how much work?"""
import sys,os,struct,hashlib,pickle,zlib
H=os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0,os.path.join(H,"pylib"))
from unicorn import *; from unicorn.arm_const import *
def syms(p):
    e=open(p,"rb").read(); S={}; sh,=struct.unpack_from("<I",e,32); es,n=struct.unpack_from("<HH",e,46); q=[struct.unpack_from("<10I",e,sh+es*i) for i in range(n)]
    for x in q:
        if x[1]==2:
            for o in range(x[4],x[4]+x[5],16):
                a,v,z=struct.unpack_from("<III",e,o); S[e[q[x[6]][4]+a:e.index(b"\0",q[x[6]][4]+a)].decode()]=(v,z)
    return e,S
class Run:
    def __init__(s,p):
        s.e,s.S=syms(p); s.uc=uc=Uc(UC_ARCH_ARM,UC_MODE_ARM); uc.ctl_set_cpu_model(UC_CPU_ARM_11MPCORE); uc.mem_map(0x100000,0xe00000); uc.mem_map(0x10000000,0x800000)
        ph,=struct.unpack_from("<I",s.e,28)
        for i in range(struct.unpack_from("<H",s.e,44)[0]):
            t,o,v,_,z,m,_,_=struct.unpack_from("<8I",s.e,ph+32*i)
            if t==1: uc.mem_write(v,s.e[o:o+z])
        uc.reg_write(UC_ARM_REG_C1_C0_2,0xF<<20); uc.reg_write(UC_ARM_REG_FPEXC,0x40000000); s.c=0; uc.hook_add(UC_HOOK_BLOCK,s.hit)
    def hit(s,u,a,n,_): s.c+=n//4
    def call(s,f,*r):
        for g,v in zip((UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3),r): s.uc.reg_write(g,v)
        s.uc.reg_write(UC_ARM_REG_SP,0x107F0000); s.uc.reg_write(UC_ARM_REG_LR,0x107FF000); s.c=0; s.uc.emu_start(s.S[f][0],0x107FF000); return s.uc.reg_read(UC_ARM_REG_R0)
if __name__=="__main__":
    R=[Run(p) for p in sys.argv[1:3]]; same=tot=0; w=[0,0]
    for x in sys.argv[3:]:
        f,p=x.split("="); _,S=syms(p); a,z=S["scenes"]; n_sc=round(z/463000) or 1; z//=n_sc; mem=[(b,zlib.decompress(d)) for b,d in pickle.load(open(os.path.join(H,"..","build",f"state_{f}.bin"),"rb"))[4]]
        d=[next(m[a+i*z-b:a+i*z-b+z] for b,m in mem if b<=a<b+len(m)) for i in range(3)]
        for i in range(3):
            for j in range(3):
                if i==j: continue
                r=[]
                for k in R:
                    k.uc.mem_write(0x10000000,d[i]); k.uc.mem_write(0x10200000,d[j]); k.uc.mem_write(0x10400000,bytes(0x60000)); v=k.call("tween_match",0x10000000,0x10200000,0x10400000)
                    n=struct.unpack_from("<I",d[j])[0]; r.append((v,hashlib.md5(k.uc.mem_read(0x10400000,n*24)).hexdigest(),k.c))
                tot+=1; same+=r[0][:2]==r[1][:2]; w[0]+=r[0][2]; w[1]+=r[1][2]
                if i==0 and j==1 or r[0][:2]!=r[1][:2]: print(f"{f:7} {i}->{j} corners {n} matched {r[0][0]}/{r[1][0]} {'same' if r[0][:2]==r[1][:2] else 'DIFFERENT'} work {r[0][2]} -> {r[1][2]}")
    print("same",same,"of",tot,"work %.2f M -> %.2f M a picture (%.0f%%)"%(w[0]/tot/1e6,w[1]/tot/1e6,w[1]*100/w[0]-100))
