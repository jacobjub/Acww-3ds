"""pacesim.py <old elf> <new elf>: the drawing thread's queue with times as measured on the console (2D, preparing). tween_pace/tween_took are the real code; the queue around them is a model."""
import sys,os,random,struct
sys.path.append(os.path.dirname(os.path.abspath(__file__))); from tweencmp import Run
P,G=0x10000000,0x10001000; V=1000/59.83; EV=3
def run(R,new,beat,work2d,prep,extra,n=400):
    # work2d,prep: ms per picture; extra: refreshes the game is late with picture i
    R.uc.mem_write(P,bytes(28)); sh=[]; ph=random.uniform(3,14); vb=100; free=0; prev=None; hold=0; pos=[]
    call=lambda f,*a:R.call(f,P,*a); shown=-1; v=0; took=[]; lead=[]
    def paint(upto): # refreshes up to time `upto` (ms)
        nonlocal shown,v
        while v*V<upto:
            while shown+1<len(sh) and sh[shown+1][1]<v*V and sh[shown+1][0]<=v:
                shown+=1
            if shown>=0: a=v-sh[shown][0]; pos.append(shown-1+min(1,max(0,a/sh[shown][2])))
            v+=1
    for i in range(n):
        vb+=beat+extra(i); t=max(vb*V+ph,hold)          # the game hands it over (later if it had to wait before)
        if new:
            t=max(t,free_flat) if i else t
            paint(t)
            while len(sh)-1-shown>=2: t=v*V+.5; paint(t)
        else:
            t=max(t,free) if i else t; paint(t)
            if len(sh)-1>shown: shown=len(sh)-1             # taken at once
        c=int(t/V)
        if new:
            for r,x in took[:]:
                if r<=t: call("tween_took",x); took.remove((r,x))
        due0=struct.unpack("<I",R.uc.mem_read(P+4,4))[0]; at=call("tween_pace",c,beat,G); gap=struct.unpack("<I",R.uc.mem_read(G,4))[0]
        if new and shown<len(sh)-1 and due0>c and 1<=at-due0<=6: sh[-1][2]=at-due0
        a=t+work2d(i); st=max(a,free); big=prep(i)*.35; free_flat=st+big; free=st+prep(i); ready=free
        if new: took.append((ready,int(ready/V)-c+1))
        sh.append([at,ready,gap]); lead.append(at-c); hold=a
    q=pos[90:-10]; d=[b-a for a,b in zip(q,q[1:])]; av=(q[-1]-q[0])/len(d)
    return 100*sum(abs(x-av)>av*.34 for x in d)/len(d),100*sum(x<av*.05 for x in d)/len(d),max(d)/av,sum(lead[30:])/len(lead[30:])
if __name__=="__main__":
    O,N=Run(sys.argv[1]),Run(sys.argv[2]); g=random.gauss
    none=lambda i:0
    cases=[("quiet",3,lambda i:g(6,1),lambda i:g(12,1),none),("town",3,lambda i:g(11,1),lambda i:g(27,2),none),("busy",3,lambda i:g(12.5,1),lambda i:g(36,2),none),
     ("town, spike of 20 ms in 25",3,lambda i:g(11,1),lambda i:g(27,2)+20*(i%25==9),none),("town, game late 1 in 20",3,lambda i:g(11,1),lambda i:g(27,2),lambda i:(i%20==7)),
     ("town, 1 late then 1 early",3,lambda i:g(11,1),lambda i:g(27,2),lambda i:(i%9==4)-(i%9==5)),("quiet and busy in turn",3,lambda i:g(9,1),lambda i:g(34 if i//40%2 else 13,2),none),
     ("cannot keep up: 4",3,lambda i:g(12,1),lambda i:g(36,2),lambda i:1),("menu 2",2,lambda i:g(6,1),lambda i:g(14,1),none)]
    for name,b,w,p,e in cases:
        r=[]
        for R,new in ((O,0),(N,1)):
            random.seed(4); x=[run(R,new,b,w,p,e) for _ in range(EV)]; r.append([sum(k)/EV for k in zip(*x)])
        print("%-27s"%name+" | ".join("%s uneven %4.1f%% still %4.1f%% worst x%.1f lead %.1f"%(k,*v) for k,v in zip(("old","new"),r)))
