# Busca saltos indirectos tipo "tabla de saltos" que XenonAnalyse no detectó.
# Patrón: [lis/addi rB=base] ... rlwinm r0,rI,2,0,29 ; lwzx r0,rB,r0 ; mtctr r0 ; bctr
import struct,re,bisect,sys
B="/tmp/claude-0/-home-claude/788766d7-28ff-55e0-9b23-ed7a47989527/scratchpad/"
img=open(B+"d1/image.bin","rb").read()
BASE=0x82000000;T0=0x82110000;T1=0x82A3D464
def w(a): return struct.unpack(">I",img[a-BASE:a-BASE+4])[0]
txt=open(B+"oblivion-switch-port/config/switch_tables_fixed.toml").read()
known=set(int(m,16) for m in re.findall(r"base\s*=\s*(0x[0-9A-Fa-f]+)",txt))
F=sorted(tuple(int(x,16) for x in l.split()) for l in open(B+"d1/funcs.txt"))
fs=[f[0] for f in F]
def fn(a):
    i=bisect.bisect_right(fs,a)-1
    return F[i] if i>=0 and a<F[i][0]+F[i][1] else None
res=[];skipped=[]
for a in range(T0,T1,4):
    if w(a)!=0x4E800420: continue
    if any((a-d) in known for d in range(0,100,4)): continue   # ya cubierta (clave = inicio del patron)
    if w(a-4)!=0x7C0903A6: continue          # mtctr r0
    lw=w(a-8)
    if (lw&0xFC0007FE)!=0x7C00002E or ((lw>>21)&31)!=0 or ((lw>>11)&31)!=0: continue   # lwzx r0,rB,r0
    rB=(lw>>16)&31
    sh=w(a-12)                                  # rlwinm r0,rI,2,0,29
    if (sh>>26)!=21 or ((sh>>16)&31)!=0 and False: pass
    if (sh>>26)!=21 or ((sh>>16)&31)==0 and False: pass
    if (sh>>26)==21 and ((sh>>16)&31)==0x0 and False: pass
    # rlwinm: rS=(sh>>21)&31, rA=(sh>>16)&31, SH=(sh>>11)&31
    if (sh>>26)!=21 or ((sh>>16)&31)!=0 or ((sh>>11)&31)!=2: skipped.append((a,"sin shift")); continue
    rI=(sh>>21)&31
    # base de la tabla: lis rB,hi + addi rB,rB,lo (o ori) hacia atrás
    base=None;hi=None
    for k in range(4,40):
        x=w(a-4*k)
        if x>>26==15 and ((x>>21)&31)==rB and ((x>>16)&31)==0 and hi is None: hi=(x&0xFFFF)<<16
    for k in range(4,40):
        x=w(a-4*k)
        if x>>26==14 and ((x>>21)&31)==rB and ((x>>16)&31)==rB:
            lo=x&0xFFFF; lo=lo-0x10000 if lo&0x8000 else lo
            if hi is not None: base=(hi+lo)&0xFFFFFFFF
            break
    if base is None: skipped.append((a,"sin base")); continue
    # límite: cmplwi crN,rI,K buscando hacia atrás
    K=None
    for k in range(4,60):
        x=w(a-4*k)
        if x>>26==10 and ((x>>16)&31)==rI: K=(x&0xFFFF); break
    f=fn(a)
    labels=[]
    n=(K+1) if K is not None else 512
    for i in range(n):
        t=w(base+4*i)
        if not(f and f[0]<=t<f[0]+f[1] and t%4==0):
            if K is None: break
            labels=None;break
        labels.append(t)
    if not labels: skipped.append((a,"etiquetas fuera/vacia K=%s"%K)); continue
    res.append((a,rI,labels,K,base))
print("tablas nuevas:",len(res),"| descartadas:",len(skipped),file=sys.stderr)
for a,why in skipped[:15]: print("  descartada %X %s"%(a,why),file=sys.stderr)
with open(B+"newtables.toml","w") as o:
    o.write("# Tablas anadidas por tools/findtables.py\n")
    for a,rI,labels,K,base in res:
        o.write("[[switch]]\nbase = 0x%X\nr = %d\ndefault = 0x%X\nlabels = [\n"%(a,rI,labels[0]))
        o.write("".join("    0x%X,\n"%l for l in labels)); o.write("]\n\n")
print("sin K (por escaneo):",sum(1 for r in res if r[3] is None),file=sys.stderr)
