import re,struct,sys
img=open('d1/image.bin','rb').read()
t=open('oblivion-switch-port/config/switch_tables_fixed.toml').read()
bad=0;n=0;unk=0
for m in re.finditer(r'\[\[switch\]\]\s*base = (0x[0-9A-Fa-f]+)\s*r = (\d+)',t):
    b=int(m.group(1),16); r=int(m.group(2)); n+=1
    found=None
    for i in range(2,3):
        w=struct.unpack('>I',img[b-0x82000000+4*i:b-0x82000000+4*i+4])[0]
        if w>>26==21 and ((w>>11)&31)==2 and ((w>>6)&31)==0 and ((w>>1)&31)==29 and (w&1)==0:
            found=(w>>21)&31;break
    if found is None: unk+=1; continue
    if found!=r: bad+=1; print(hex(b),'toml r=',r,'codigo r=',found)
print(n,'tablas',bad,'con registro distinto',unk,'sin patron')
