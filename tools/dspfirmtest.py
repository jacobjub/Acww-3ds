"""Checks dspfirm.c (unpacking, SHA-256, finding the firmware) in the ARM emulator with made-up data."""
import struct,os,sys,hashlib,random,subprocess,tempfile
sys.path.insert(0,os.path.join(os.path.dirname(os.path.abspath(__file__)),'pylib'))
from unicorn import *; from unicorn.arm_const import *
G='C:/devkitPro/devkitARM/bin/arm-none-eabi-gcc.exe'; T=tempfile.gettempdir(); e=T+'/t.elf'
subprocess.run([G,'-O2','-Wall','-Wextra','-march=armv6k','-mfloat-abi=hard','-nostartfiles','-Wl,-Ttext=0x100000','-Wl,-e,dsp_find','-Wl,-u,dsp_sha256,-u,dsp_unpack,-u,dsp_unpacked_size','-o',e,os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','src','port','source','dspfirm.c')],check=True)
sy={l.split()[2]:int(l.split()[0],16) for l in subprocess.run([G.replace('gcc','nm'),e],capture_output=True,text=True).stdout.splitlines() if len(l.split())==3}
d=open(e,'rb').read(); uc=Uc(UC_ARCH_ARM,UC_MODE_ARM); uc.ctl_set_cpu_model(UC_CPU_ARM_11MPCORE)
uc.mem_map(0x100000,0x100000); uc.mem_map(0x1000000,0x1000000); uc.mem_map(0x4000000,0x100000)
po=struct.unpack_from('<I',d,28)[0]
for i in range(struct.unpack_from('<H',d,44)[0]):
    t,o,v,_,f,m,_,_=struct.unpack_from('<8I',d,po+32*i)
    if t==1: uc.mem_write(v,d[o:o+f])
def call(n,*a):
    for r,x in zip((UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2),a): uc.reg_write(r,x)
    uc.reg_write(UC_ARM_REG_SP,0x40F0000); uc.reg_write(UC_ARM_REG_LR,0x1FF000); uc.emu_start(sy[n],0x1FF000); return uc.reg_read(UC_ARM_REG_R0)
B=0x1000000
random.seed(4)
for n in (0,1,55,56,63,64,119,120,1000,50000):
    m=random.randbytes(n); uc.mem_write(B,m+b'\xEE'*80); call('dsp_sha256',B,n,0x4000000)
    assert bytes(uc.mem_read(0x4000000,32))==hashlib.sha256(m).digest(),n
print('sha ok')
# a made-up firmware in a made-up program
f=bytearray(random.randbytes(0x100)+b'DSP1'+struct.pack('<I',0x2300)+bytes(0x18)); f+=bytes(0x300-len(f)); parts=[(0x300,0x1000),(0x1300,0x1000)]
f+=(b'some code '*900)[:0x1000]+random.randbytes(0x1000)
for i,(a,n) in enumerate(parts): f[0x120+48*i:0x150+48*i]=struct.pack('<4I',a,0,n,0)+hashlib.sha256(f[a:a+n]).digest()
prog=bytes(random.randbytes(0x500))+b'xxDSP1 not this one'+bytes(5000)+b'hello world '*3000+bytes(f)+b'more code '*4000
def pack(p,keep):
    toks=[]; e=len(p)
    while e>keep:
        best=(0,0)
        for back in list(range(3,40))+[300,1200,4000]:
            n=0
            while n<18 and e-1-n>=keep and e-1-n+back<len(p) and p[e-1-n]==p[e-1-n+back]: n+=1
            if n>best[0]: best=(n,back)
        if best[0]>=3: toks.append((1,struct.pack('<H',(best[0]-3)<<12|best[1]-3))); e-=best[0]
        else: toks.append((0,p[e-1:e])); e-=1
    out=b''
    for i in range(0,len(toks),8):
        g=toks[i:i+8]; fl=sum(t[0]<<(7-j) for j,t in enumerate(g)); out=b''.join(t[1] for t in reversed(g))+bytes([fl])+out
    body=out; tot=keep+len(body)+8
    return p[:keep]+body+struct.pack('<II',(len(body)+8)|8<<24,len(p)-tot)
z=pack(prog,0x600); print(len(prog),'->',len(z)); uc.mem_write(B,z); uc.mem_write(0x4000000,z[-8:])
full=call('dsp_unpacked_size',0x4000000,len(z)); assert full==len(prog),(full,len(prog))
assert call('dsp_unpack',B,len(z),full)&255==1; assert bytes(uc.mem_read(B,full))==prog
at=call('dsp_find',B,full,0x4000100)-B; n=struct.unpack('<I',uc.mem_read(0x4000100,4))[0]; assert prog[at:at+n]==bytes(f); print('found, whole',hex(n))
q=bytearray(prog); q[prog.index(b'some code')+3]^=1; uc.mem_write(B,bytes(q)); assert call('dsp_find',B,full,0x4000100)==0; print('damaged one refused')
bad=0
for t in range(150): # damaged packing must not write outside
    y=bytearray(z)
    for _ in range(4): y[random.randrange(0x600,len(y)-8)]=random.randrange(256)
    uc.mem_write(B,bytes(y)); uc.mem_write(B+full,b'\x5A'*64); bad+=call('dsp_unpack',B,len(y),full)&255==0; assert bytes(uc.mem_read(B+full,64))==b'\x5A'*64
print('damaged packing ok, refused',bad)
