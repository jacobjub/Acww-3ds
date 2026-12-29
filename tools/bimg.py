"""bimg.py <dump> <out.png>: what layers.c itself made: the 3D picture (render.py) with `over` on it, and the touch screen."""
import sys,pickle,subprocess,os,numpy as np
from PIL import Image
d=pickle.load(open(sys.argv[1],"rb")); t=sys.argv[2]
subprocess.run([sys.executable,"-I",os.path.join(os.path.dirname(os.path.abspath(__file__)),"render.py"),sys.argv[1],t,"400","240"],capture_output=True)
a=Image.open(t).convert("RGBA").crop((0,0,400,240))
M=np.frombuffer(d["img"],"<u4").reshape(3,256,256); f=lambda m:Image.fromarray(np.stack([m[:192]>>s&255 for s in (24,16,8,0)],-1).astype(np.uint8),"RGBA").resize((320,240))
o=f(M[1]); print(os.path.basename(sys.argv[1]),"over pixels",int((M[1][:192]&255>0).sum()))
im=Image.new("RGBA",(400,484),(90,90,90,255)); im.paste(a,(0,0)); im.alpha_composite(o,(40,0)); im.paste(f(M[2]|255),(40,244)); im.convert("RGB").save(t)
