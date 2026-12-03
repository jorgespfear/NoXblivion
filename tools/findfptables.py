# Tablas "bctr" cuyos destinos están FUERA de la función que contiene el salto (el salto es en realidad una llamada
# final a otra función, p. ej. un conmutador que devuelve valores). Sus destinos deben ser entradas de función.
# Salida: líneas "destino bytes_hasta_fin_de_contenedor tabla contenedor" (mismo formato que findindirect.py).
import struct,re,bisect,sys
D=sys.argv[1].rstrip('/')+'/'      # carpeta con image.bin, funcs.txt (de partida) y config
TOML=sys.argv[2]
img=open(D+"image.bin","rb").read()
BASE=0x82000000;T0=0x82110000;T1=0x82A3D464
def w(a): return struct.unpack(">I",img[a-BASE:a-BASE+4])[0]
known=set(int(m,16) for m in re.findall(r"base\s*=\s*(0x[0-9A-Fa-f]+)",open(TOML).read()))
F=sorted(tuple(int(x,16) for x in l.split()) for l in open(D+"funcs.txt"))
fs=[f[0] for f in F]
def fn(a):
    i=bisect.bisect_right(fs,a)-1
    return F[i] if i>=0 and a<F[i][0]+F[i][1] else None
out={}
for a in range(T0,T1,4):
    if w(a)!=0x4E800420 or a in known: continue
    if w(a-4)!=0x7C0903A6: continue
    lw=w(a-8)
    if (lw&0xFC0007FE)!=0x7C00002E or ((lw>>21)&31)!=0 or ((lw>>11)&31)!=0: continue
    rB=(lw>>16)&31
    sh=w(a-12)
    if (sh>>26)!=21 or ((sh>>16)&31)!=0 or ((sh>>11)&31)!=2: continue
    hi=None;base=None
    for k in range(4,40):
        x=w(a-4*k)
        if x>>26==15 and ((x>>21)&31)==rB and ((x>>16)&31)==0 and hi is None: hi=(x&0xFFFF)<<16
    for k in range(4,40):
        x=w(a-4*k)
        if x>>26==14 and ((x>>21)&31)==rB and ((x>>16)&31)==rB:
            lo=x&0xFFFF; lo=lo-0x10000 if lo&0x8000 else lo
            if hi is not None: base=(hi+lo)&0xFFFFFFFF
            break
    if base is None: continue
    f=fn(a)
    if not f: continue
    ts=[]
    for i in range(512):
        t=w(base+4*i)
        if not(T0<=t<T1 and t%4==0): break
        ts.append(t)
    if not ts: continue
    if all(f[0]<=t<f[0]+f[1] for t in ts): continue   # tabla normal: la cubre el conmutador (toml)
    for t in ts:
        g=fn(t)
        if g and g[0]!=t: out.setdefault(t,(g[0]+g[1]-t,base,g[0]))
        elif not g: pass
for t,(rem,base,cont) in sorted(out.items()):
    print("%X %X tabla %X"%(t,rem,cont))
