# Añade como funciones los destinos de saltos indirectos (indirect.txt) que quedaron ocultos dentro de funciones
# fusionadas, descartando los que provocan errores de tablas de saltos. Uso: addextras.py <dir con oblivion.toml y default.xex>
import re,bisect,subprocess,sys,os,shutil,glob
D=sys.argv[1].rstrip('/')+'/'
R=sys.argv[2]   # ruta a XenonRecomp (carpeta con out/ y XenonUtils/)
IND=sys.argv[3] # indirect.txt
BASEF=sorted(tuple(int(x,16) for x in l.split()) for l in open(sys.argv[4]))  # funcs.txt de partida (sin extras)
BS=[f[0] for f in BASEF]
base=open(D+'oblivion.toml').read()
have=set(int(x,16) for x in re.findall(r'address = (0x[0-9A-Fa-f]+)',base))
cand={}
for l in open(IND):
    t,rem,why,cont=l.split(); a=int(t,16)
    if a not in have: cand[a]=int(rem,16)
dropped=set()
def run():
    cfg=base
    for a,sz in sorted(cand.items()):
        if a in dropped: continue
        cfg+="\n[[main.functions]]\naddress = 0x%X\nsize = 0x%X\n"%(a,sz)
    open(D+'oblivion_x.toml','w').write(cfg)
    shutil.rmtree(D+'ppc_out',ignore_errors=True); os.makedirs(D+'ppc_out')
    env=dict(os.environ,XENON_DUMP_FUNCS=D+'funcs.txt')
    r=subprocess.run([R+'/out/XenonRecomp/XenonRecomp',D+'oblivion_x.toml',R+'/XenonUtils/ppc_context.h'],cwd=D,env=env,capture_output=True,text=True)
    return (r.stdout+r.stderr).replace('\r','\n')
for it in range(15):
    log=run()
    F=sorted(tuple(int(x,16) for x in l.split()) for l in open(D+'funcs.txt'))
    st=[f[0] for f in F]
    errs=re.findall(r'Switch case at ([0-9A-F]+) is trying to jump outside function: ([0-9A-F]+)',log)
    print('iter',it,'errores',len(errs),'extras',len(cand)-len(dropped),flush=True)
    # saltos a destinos sin función (ERROR XXXX): un extra ha partido una función y una rama cruza el corte
    bad=set()
    for pth in glob.glob(D+'ppc_out/ppc_recomp.*.cpp'):
        cur=None
        for l in open(pth):
            m=re.match(r'PPC_FUNC_IMPL\(__imp__sub_([0-9A-F]+)\)',l)
            if m: cur=int(m[1],16)
            elif '// ERROR ' in l and cur is not None: bad.add(cur)
    print('   funciones con ramas cortadas:',len(bad),flush=True)
    if not errs and not bad: break
    for fs in bad:
        if fs in cand: dropped.add(fs); continue
        i=bisect.bisect_right(BS,fs)-1
        if i>=0:
            for a in cand:
                if BASEF[i][0]<a<BASEF[i][0]+BASEF[i][1]: dropped.add(a)
    if not errs: continue
    for site,lab in errs:
        s=int(site,16); i=bisect.bisect_right(st,s)-1
        f=F[i][0]
        # el error se debe a una función extra que parte una tabla de saltos: se descarta esa y la que la contiene
        if f in cand: dropped.add(f)
        else:
            # la función que contiene el sitio es original: descartar extras que caen dentro de [f, f+size)
            for a in cand:
                if f<=a<f+F[i][1]: dropped.add(a)
open(D+'extras_aplicados.txt','w').write('\n'.join('%X %X'%(a,sz) for a,sz in sorted(cand.items()) if a not in dropped))
print('finales',len(cand)-len(dropped),'descartados',len(dropped))
