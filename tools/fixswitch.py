import re,bisect,subprocess,os,sys,shutil
B="/tmp/claude-0/-home-claude/788766d7-28ff-55e0-9b23-ed7a47989527/scratchpad/"
D=B+"d1/"
BASE_CFG="""[main]
file_path = "default.xex"
out_directory_path = "ppc_out"
switch_table_file_path = "switch_tables_fixed.toml"
restgprlr_14_address = 0x828CE500
savegprlr_14_address = 0x828CE4B0
"""
over={}
extra={}
def prune():
    items=sorted(over.items())
    for a,sz in items:
        for b,sz2 in items:
            if b!=a and b<=a and a+sz<=b+sz2 and a in over:
                del over[a]; break
def write_cfg():
    prune()
    s=BASE_CFG
    for a,sz in sorted({**over,**extra}.items()):
        s+="\n[[main.functions]]\naddress = 0x%X\nsize = 0x%X\n"%(a,sz)
    open(D+"oblivion.toml","w").write(s)
def run():
    shutil.rmtree(D+"ppc_out",ignore_errors=True); os.makedirs(D+"ppc_out")
    env=dict(os.environ,XENON_DUMP_FUNCS=D+"funcs.txt")
    r=subprocess.run([B+"build/XenonRecomp/out/XenonRecomp/XenonRecomp",D+"oblivion.toml",B+"build/XenonRecomp/XenonUtils/ppc_context.h"],cwd=D,env=env,capture_output=True,text=True)
    log=(r.stdout+r.stderr).replace("\r","\n")
    open(D+"recomp3.log","w").write("\n".join(l for l in log.split("\n") if "Recompiling functions" not in l))
    return log
for it in range(12):
    write_cfg(); log=run()
    F=sorted(tuple(int(x,16) for x in l.split()) for l in open(D+"funcs.txt"))
    starts=[f[0] for f in F]
    def fn_of(a):
        i=bisect.bisect_right(starts,a)-1
        return F[i] if i>=0 and a<F[i][0]+F[i][1] else None
    errs={}
    for m in re.finditer(r"Switch case at ([0-9A-F]+) is trying to jump outside function: ([0-9A-F]+)",log):
        errs.setdefault(int(m[1],16),set()).add(int(m[2],16))
    print("iter",it,"sitios con error:",len(errs),"| funciones:",len(F),flush=True)
    if not errs: break
    for site,labs in errs.items():
        f=fn_of(site)
        if not f: continue
        start=f[0]; end=f[0]+f[1]
        for l in labs:
            t=fn_of(l)
            if t: start=min(start,t[0]); end=max(end,t[0]+t[1])
            else:
                if l<start: start=l
                end=max(end,l+4)
        over[start]=max(over.get(start,0),end-start)
print("overrides:",len(over))

import glob
for it in range(8):
    write_cfg(); log=run()
    F=[tuple(int(x,16) for x in l.split()) for l in open(D+"funcs.txt")]
    tg=set()
    for pth in glob.glob(D+"ppc_out/ppc_recomp.*.cpp"):
        for m in re.finditer(r"// ERROR ([0-9A-F]+)",open(pth).read()): tg.add(int(m[1],16))
    sw=len(re.findall("trying to jump outside",log))
    print("iter-dest",it,"destinos sin función:",len(tg),"| errores switch:",sw,"| extras:",len(extra),flush=True)
    new=0
    for a in tg:
        ends=[f[0]+f[1] for f in F if f[0]<=a<f[0]+f[1]]
        if not ends or a in extra: continue
        extra[a]=max(ends)-a; new+=1
    if new==0: break
print("extras:",len(extra))
