"""scalepic.py <layer file from drawcost PICOUT> out.png: runs scale.c on it (in the emulator) and shows old and new stretch to 400x240, side by side."""
import sys,os,struct,numpy as np
H=os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0,os.path.join(H,"pylib"))
from unicorn import *; from unicorn.arm_const import *
from PIL import Image
e=open(os.path.join(H,"..","src","port","test",os.environ.get("ELF","core.elf")),"rb").read(); S={}
sh,=struct.unpack_from("<I",e,32); es,n=struct.unpack_from("<HH",e,46); q=[struct.unpack_from("<10I",e,sh+es*i) for i in range(n)]
for x in q:
    if x[1]==2:
        for o in range(x[4],x[4]+x[5],16): a,v=struct.unpack_from("<II",e,o); S[e[q[x[6]][4]+a:e.index(b"\0",q[x[6]][4]+a)].decode()]=v
uc=Uc(UC_ARCH_ARM,UC_MODE_ARM); uc.ctl_set_cpu_model(UC_CPU_ARM_11MPCORE); uc.mem_map(0x100000,0xe00000); uc.mem_map(0x10000000,0x400000)
ph,=struct.unpack_from("<I",e,28)
for i in range(struct.unpack_from("<H",e,44)[0]):
    t,o,v,_,f,m,_,_=struct.unpack_from("<8I",e,ph+32*i)
    if t==1: uc.mem_write(v,e[o:o+f])
d=np.fromfile(sys.argv[1],"<u4").reshape(2,256,256); src,was,out=0x10000000,0x10080000,0x10100000; cnt=[0]
uc.hook_add(UC_HOOK_BLOCK,lambda u,a,s,_: cnt.__setitem__(0,cnt[0]+s//4))
pics=[]
for k in (0,1):
    uc.mem_write(src,d[k].tobytes())
    for all_ in (1,0):
        cnt[0]=0
        for r,v in ((UC_ARM_REG_R0,src),(UC_ARM_REG_R1,was),(UC_ARM_REG_R2,out),(UC_ARM_REG_R3,all_),(UC_ARM_REG_SP,0x103f0000),(UC_ARM_REG_LR,0x103ff000)): uc.reg_write(r,v)
        uc.emu_start(S["scale_plane"],0x103ff000); print("plane",k,"everything" if all_ else "nothing new",cnt[0],"instructions, strips",uc.reg_read(UC_ARM_REG_R0))
    t=np.frombuffer(bytes(uc.mem_read(out,1<<20)),"<u4"); y,x=np.mgrid[0:512,0:512]
    mo=sum(((x>>b&1)<<(2*b))|((y>>b&1)<<(2*b+1)) for b in range(3)); pics.append(t[(y>>3)*4096+(x>>3)*64+mo])
rgba=lambda a: np.stack([a>>s&255 for s in (24,16,8,0)],-1).astype(np.float32)/255
def stretch(p,sc): # as the chip: the four texels around
    W,H_=640,480; gx=(np.arange(W)+.5)/W*256*sc-.5; gy=(np.arange(H_)+.5)/H_*191.5*sc-.5; x0=np.floor(gx).astype(int); y0=np.floor(gy).astype(int); fx=(gx-x0)[None,:,None]; fy=(gy-y0)[:,None,None]
    W2=256*sc-1; g=lambda j,i: p[np.clip(y0+j,0,W2)][:,np.clip(x0+i,0,W2)]
    return (g(0,0)*(1-fx)+g(0,1)*fx)*(1-fy)+(g(1,0)*(1-fx)+g(1,1)*fx)*fy
def native(p): # 320x240 pixels
    global np
    a=p; return a
o=rgba(d[1]); a=stretch(o[...,:],1); n_=stretch(rgba(pics[1]),2)
bg=np.array([.2,.5,.25]); A=a[...,:3]*a[...,3:]+bg*(1-a[...,3:]); B=n_[...,:3]+bg*(1-n_[...,3:])
f=lambda z: Image.fromarray((np.clip(z,0,1)*255).astype(np.uint8)).resize((320,240),Image.BOX).crop((40,130,280,240)).resize((960,440),Image.NEAREST)
c=Image.new("RGB",(960,890)); c.paste(f(A),(0,0)); c.paste(f(B),(0,450)); c.save(sys.argv[2])
