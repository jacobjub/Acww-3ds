"""pacetest.py <elf>: the old and the new timing of pictures on uneven arrivals: how evenly does something that moves one step per picture move on screen?"""
import sys,os,random,struct
sys.path.append(os.path.dirname(os.path.abspath(__file__))); from tweencmp import *
R=Run(sys.argv[1]); P,G=0x10000000,0x10001000
def new(come,every):
    R.uc.mem_write(P,bytes(16)); o=[]
    for c in come: at=R.call("tween_pace",P,c,every,G); o.append((at,struct.unpack("<I",R.uc.mem_read(G,4))[0]))
    return o
def old(come,every):
    o=[]; last=0
    for c in come: g=min(4,max(1,c-last)); last=c; o.append((c+(2 if g>2 else 1),g))
    return o
def show(come,ready,plan):  # position on screen at each refresh: picture i goes from i-1 to i
    pos=[]; i=0
    for v in range(come[5],come[-5]):
        while i+1<len(plan) and v>=plan[i+1][0] and v>=ready[i+1]: i+=1
        a=v-plan[i][0]; pos.append(i-1+min(1,max(0,a/plan[i][1])))
    return pos
def score(pos,step):
    d=[b-a for a,b in zip(pos,pos[1:])]; return 100*sum(abs(x-step)>step*.34 for x in d)/len(d), max(d)/step
random.seed(1)
for name,every,steps in (("steady 3",3,[3]),("now and then 1 late",3,[3]*8+[4,2]),("2-4 swapping",3,[4,2]),("random 1 off",3,None),("one long 5",3,[3]*10+[5]),("cannot keep up: 4",3,[4]),("menu 2",2,[2]),("menu wants 2 gets 3",2,[3]),("menu 2/3 mixed",2,[2,3])):
    t=100; come=[]
    for i in range(400):
        t+= random.choice([3,3,3,4,2]) if steps is None else steps[i%len(steps)]; come.append(t)
    for prep in (1,2):   # refreshes until it is prepared
        ready=[c+prep for c in come]; av=400/(come[-1]-come[0]); r=[]
        for f in (old,new):
            pl=f(come,every); r.append("%5.1f%% uneven, worst step x%.1f, shown after %.1f"%(*score(show(come,ready,pl),av),sum(p[0]-c for p,c in zip(pl[5:],come[5:]))/395))
        print(f"{name:22} ready in {prep}: old {r[0]} | new {r[1]}")
