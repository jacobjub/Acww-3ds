"""dsicon.py <rom> <out.png>: the icon and titles the game shows in the DS menu."""
import sys,struct
from PIL import Image
d=open(sys.argv[1],"rb").read(); o,=struct.unpack_from("<I",d,0x68); b=d[o:o+0x840]
pal=struct.unpack_from("<16H",b,0x220); im=Image.new("RGBA",(32,32))
for i in range(1024):
    t=i//64; x=(t%4)*8+i%8; y=(t//4)*8+(i%64)//8; v=b[0x20+i//2]>>(4*(i&1))&15; c=pal[v]
    im.putpixel((x,y),tuple(((c>>s&31)*255+15)//31 for s in (0,5,10))+(255 if v else 0,))
im.save(sys.argv[2]); print("version",hex(struct.unpack_from("<H",b)[0]),repr(b[0x340:0x440].decode("utf-16-le").split("\0")[0]))
