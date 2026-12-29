import struct,sys
d=sys.argv[1]
a9=open(d+"/arm9.bin","rb").read(); a2=open(d+"/autoload2.bin","rb").read()
p=struct.unpack_from("<6I",a9,0xB48); print("params",[hex(x) for x in p])
lst,end,src=(x-0x02000000 for x in p[:3])
# Same placement rule as main.c
ram=bytearray(0x408000); ram[0x8000:0x8000+src]=a9[:src]
while lst<end:
    a,s,b=struct.unpack_from("<3I",a9,lst); lst+=12
    fits=0x01FF8000<=a and a+s+b<=0x02400000
    if fits: ram[a-0x01FF8000:a-0x01FF8000+s]=a9[src:src+s]
    print(hex(a),hex(s),"mapped" if fits else "left out"); src+=s
for n,v,w in (("copy",0x02116048,"000052e3"),("fill",0x02115FB4,"000052e3"),("cmp",0x02128930,"000052e3"),("tile",0x0204EDF8,"10b51401")):
    g=ram[v-0x01FF8000:v-0x01FF8000+4].hex(); print(n,g,"OK" if g==w else "MISMATCH")
print("autoload2 matches:",ram[0x020E7500-0x01FF8000:][:len(a2)]==a2)
