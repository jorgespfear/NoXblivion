# Compara el numero de etiquetas de cada [[switch]] con las entradas reales de la tabla
# (palabras consecutivas que son direcciones de codigo cercanas). Uso: python3 checktablesize.py imagen.bin toml [--fix salida.toml]
import re,struct,sys
img=open(sys.argv[1],'rb').read(); tp=sys.argv[2]
fix=sys.argv[sys.argv.index('--fix')+1] if '--fix' in sys.argv else None
t=open(tp).read()
W=lambda a:struct.unpack('>I',img[a-0x82000000:a-0x82000000+4])[0]
def table_of(b):
    v1,v2=W(b),W(b+4)
    if v1>>26==15 and v2>>26==14 and ((v1>>21)&31)==((v2>>16)&31)==((v2>>21)&31):
        lo=v2&0xffff; lo=lo-0x10000 if lo&0x8000 else lo
        return (((v1&0xffff)<<16)+lo)&0xffffffff
    # busca hacia atras lwzx rD,rA,rB (op31 xo23) y lis/addi de rA
    for k in range(1,4):
        w=W(b-4*k)
        if w>>26==31 and ((w>>1)&0x3ff)==23:
            ra=(w>>16)&31; hi=lo=None
            for j in range(1,16):
                v=W(b-4*k-4*j)
                if v>>26==15 and ((v>>16)&31)==0 and ((v>>21)&31)==ra and hi is None: hi=v&0xffff
                if v>>26==14 and ((v>>21)&31)==ra and ((v>>16)&31)==ra and lo is None:
                    lo=v&0xffff; lo=lo-0x10000 if lo&0x8000 else lo
            if hi is not None and lo is not None: return ((hi<<16)+lo)&0xffffffff
    return None
out=t; changed=0; bad=0
for m in re.finditer(r'\[\[switch\]\]\s*base = (0x[0-9A-Fa-f]+)\s*r = (\d+)\s*default = (0x[0-9A-Fa-f]+)\s*labels = \[(.*?)\]',t,re.S):
    b=int(m.group(1),16); labels=[int(x,16) for x in re.findall(r'0x[0-9A-Fa-f]+',m.group(4))]
    tb=table_of(b)
    if tb is None: continue
    real=[]
    for i in range(0,256):
        v=W(tb+4*i)
        if v&3 or not (0x82000000<=v<0x82F00000) or abs(v-(labels[0] if labels else b))>0x6000: break
        real.append(v)
    if len(real)>len(labels) and real[:len(labels)]==labels:
        bad+=1; print(hex(b),'etiquetas',len(labels),'tabla real',len(real))
        if fix:
            new=m.group(0).replace(m.group(4),'\n'+''.join('    0x%08X,\n'%v for v in real))
            out=out.replace(m.group(0),new); changed+=1
    elif len(real)!=len(labels) and real[:len(labels)]!=labels:
        print(hex(b),'DISTINTA',len(labels),len(real))
print(bad,'tablas truncadas')
if fix: open(fix,'w').write(out); print('escrito',fix,changed)
