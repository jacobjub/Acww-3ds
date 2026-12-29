"""gxcmp.py <a> <b>: compares two gxbench recordings picture by picture."""
import sys,os,pickle,struct
from array import array
B=os.path.join(os.path.dirname(os.path.abspath(__file__)),"..","build"); A,C=(pickle.load(open(os.path.join(B,f"gxb_{x}.bin"),"rb")) for x in sys.argv[1:3])
pos=st=col=0; worst=0; big=0; nv=0; other=0; print("pictures",len(A),len(C))
for a,c in zip(A,C):
    ha,hc=struct.unpack_from("<5I",a),struct.unpack_from("<5I",c); n=ha[0]; nv+=n
    if ha!=hc: other+=1; continue
    o=20+12288*28; T=o+65536
    if a[o:o+2*ha[1]]!=c[o:o+2*ha[1]] or a[T:T+20*ha[2]]!=c[T:T+20*ha[2]] or a[T+20480:T+20484]!=c[T+20480:T+20484]: other+=1
    np,=struct.unpack_from("<I",a,T+20480); other+=a[T+20484:T+20484+8*np]!=c[T+20484:T+20484+8*np]
    for i in range(n):
        q=20+28*i
        if a[q:q+28]==c[q:q+28]: continue
        pos+=a[q:q+16]!=c[q:q+16]
        x,y=struct.unpack_from("<2f",a,q+16),struct.unpack_from("<2f",c,q+16); st+=max(abs(x[0]-y[0]),abs(x[1]-y[1]))>0.01
        d=max(abs(a[q+24+k]-c[q+24+k]) for k in range(4)); col+=d>0; big+=d>1; worst=max(worst,d)
print(f"corners {nv}: position differs {pos}, texture place by >0.01 texel {st}, colour differs {col} (by more than 1 of 255: {big}, worst {worst}); pictures with other differences {other}")
