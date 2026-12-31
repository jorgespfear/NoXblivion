#!/usr/bin/env python3
"""30AS: registros de argumento (r3-r10, f1-f13, v0-v13) como variables locales cuando nadie mas puede verlos.

El codigo generado guarda cada uno de esos registros en el contexto. GCC no puede quitar el guardado antes de una llamada porque la
funcion llamada PODRIA leerlo. Aqui se sigue el flujo de valores en todo el juego: que lee cada funcion de quien la llama (UE), que
lee cada una despues de una llamada (LO) y, dentro de cada funcion, las cadenas escritura -> lecturas de cada registro. Una cadena que
ni entra por el principio, ni sale por un return que alguien mire, ni llega a una llamada que lo lea, pasa a una variable local (l_rN).
No se supone nada del ABI salvo en las llamadas indirectas (alli se da por leido todo lo que lea alguna funcion).

  switch_muertos.py <ppc_out> <runtime>                  solo cuenta
  switch_muertos.py <ppc_out> <runtime> <salida>         copia <ppc_out> a <salida> con el cambio hecho (si nada ha cambiado, no hace nada)
"""
import sys, re, glob, os, collections, hashlib, shutil
d, rtdir = sys.argv[1], sys.argv[2]; APL = sys.argv[3] if len(sys.argv) > 3 else None
REGS = ['r%d' % i for i in range(3, 11)] + ['f%d' % i for i in range(1, 14)] + ['v%d' % i for i in range(0, 14)]
BIT = {r: 1 << i for i, r in enumerate(REGS)}; ALL = (1 << len(REGS)) - 1
RET = BIT['r3'] | BIT['r4'] | BIT['f1'] | BIT['v1']
tok = re.compile(r'\bctx\.((?:r(?:[3-9]|10)|f(?:[1-9]|1[0-3])|v(?:\d|1[0-3])))\b')
wr = re.compile(r'^\t+ctx\.((?:r(?:[3-9]|10))|f(?:[1-9]|1[0-3]))\.(?:u64|s64|f64) = ')
wv = re.compile(r'^\t+simde_mm_store_(?:si128|ps|pd)\(\((?:simde__m128i|simde_float32|simde_float64|float|double)\*?\s*\*?\)ctx\.(v(?:\d|1[0-3]))\.\w+, ')
call = re.compile(r'\b(?:SWL_|SWH_)?(_*\w+?)\(ctx, base\);')
fre = re.compile(r'^PPC_FUNC_IMPL\(__imp__(\w+)\) \{\n(.*?)^\}\n', re.M | re.S)
hooks = set()
for f in glob.glob(rtdir + '/*.cpp') + glob.glob(rtdir + '/*.h'):
    if os.path.basename(f).startswith('escalon'): continue   # 30FF: ganchos que pasan ctx intacto (leen r3/r4, que la original ya lee)
    t = open(f, errors='replace').read()
    hooks |= set(re.findall(r'\b(sub_8[0-9A-F]{7})\b', t))          # de sobra: cualquier funcion que el entorno nombre
if APL:
    h = hashlib.md5(open(__file__, 'rb').read() + repr(sorted(hooks)).encode())
    for f in sorted(os.listdir(d)):
        if os.path.isfile(d + '/' + f): h.update(f.encode()); h.update(open(d + '/' + f, 'rb').read())
    sello = APL.rstrip('/') + '.sello'
    if os.path.isdir(APL) and os.path.exists(sello) and open(sello).read() == h.hexdigest(): print('   registros de argumento locales: sin cambios'); sys.exit()
    if os.path.exists(sello): os.remove(sello)
    if os.path.isdir(APL): shutil.rmtree(APL)
    shutil.copytree(d, APL); d = APL
def mask(names):
    m = 0
    for n in names: m |= BIT[n]
    return m
class F: __slots__ = ('lines', 'ins', 'succ', 'skip', 'calls', 'file', 'mez')
def parse(body):
    """una instruccion por linea util: (linea, lee, escribe, tipo, dato); tipo: n normal, c llamada, i indirecta, r return"""
    fn = F(); L = fn.lines = body.split('\n'); ins = fn.ins = []; fn.mez = []; lab = {}; jumps = []; fn.skip = 'ctx = env' in body or 'setjmp' in body
    i = 0; sw = None
    for k, l in enumerate(L):
        s = l.strip()
        if not s or s.startswith('//') or s in ('}', '};') or s.startswith(('default:', '__builtin_unreachable', 'switch (', 'PPC_FUNC_PROLOGUE')) and 'switch' not in s: continue
        m = re.match(r'loc_([0-9A-F]+):', s)
        if m: lab[m[1]] = len(ins); continue
        if s.startswith('case '): continue
        t = tok.findall(l); r = w = 0
        m = m0 = wr.match(l) or wv.match(l)
        if m:
            w = BIT[m[1]]; r = mask(tok.findall(l[m.end():]))
            if l.startswith('\t\t'): r |= w if False else 0
        elif t: r = mask(t); w = r if re.search(r'=[^=]|\+\+|--|store|memcpy|\bctx\.\w+\.\w+\[', l) and not re.match(r'^\t+(?:PPC_STORE|cr\d|if \(|\w+\.\w+ = |ea = )', l) else 0
        kind = 'n'; data = None
        if 'PPC_CALL_INDIRECT_FUNC' in l: kind = 'i'
        else:
            m = call.search(l)
            if m: kind = 'c'; data = m[1][7:] if m[1].startswith('__imp__sub_') else m[1]
        if s == 'return;': kind = 'r'
        g = re.search(r'goto loc_([0-9A-F]+);', s)
        cond = s.startswith('if (')
        if 'return;' in s and cond: kind = 'R'
        if s.startswith('if (') and s.endswith('{'): kind = 'b'      # bloque { ...; } corto: puede saltarse
        ins.append((k, r, w, kind, data)); fn.mez.append(0 if m0 else r & w)     # escritura parcial: 'lee' el resto del propio registro
        if g: jumps.append((len(ins) - 1, g[1], cond))
        elif s.startswith('if (') and s.endswith('{'): jumps.append((len(ins) - 1, None, True))
    # sucesores
    n = len(ins); succ = fn.succ = [[i + 1] if i + 1 < n else [] for i in range(n)]
    # switch: las lineas "goto" dentro de un switch caen todas bajo la instruccion switch
    isw = -1
    for i, (k, r, w, kd, dt) in enumerate(ins):
        s = L[k].strip()
        if kd == 'r': succ[i] = []
        if s.startswith('switch ('): isw = i
    for i, g, cond in jumps:
        if g is None: continue
        if g not in lab: fn.skip = True; continue
        tgt = lab[g]; s = [tgt] if tgt < n else []
        if cond: s += succ[i]
        succ[i] = s
    for i in range(n):
        if L[ins[i][0]].strip().startswith('switch ('):
            j = i + 1; s = []
            while j < n and L[ins[j][0]].startswith('\t\tgoto'): s.append(j); j += 1
            succ[i] = s
        if ins[i][3] == 'b':
            # hasta la llave de cierre
            k = ins[i][0] + 1
            while L[k].strip() != '}': k += 1
            j = i + 1
            while j < n and ins[j][0] < k: j += 1
            if j < n: succ[i] = succ[i] + [j]
    fn.calls = {x[4] for x in ins if x[3] == 'c'}
    return fn
FN = {}; files = sorted(glob.glob(d + '/ppc_recomp.*.cpp'))
for f in files:
    for m in fre.finditer(open(f, errors='surrogateescape').read()): x = parse(m[2]); x.file = f; FN[m[1]] = x
print('funciones', len(FN), 'sin tocar', sum(x.skip for x in FN.values()), 'enganchadas', len(hooks & set(FN)))
# --- 1) lo que lee cada funcion de quien la llama (UE) y lo que puede escribir (MW)
UE = {}; MW = {}
callers = collections.defaultdict(set)
for n, x in FN.items():
    for c in x.calls: callers[c].add(n)
def live(x, out_ret, ue, ind, want=None, mez=True):
    """vida hacia atras; devuelve la de la entrada y, si want, llama want(i, viva_despues)"""
    n = len(x.ins); li = [0] * n; pred = None; work = True
    while work:
        work = False
        for i in range(n - 1, -1, -1):
            k, r, w, kd, dt = x.ins[i]; o = 0
            if not mez: r &= ~x.mez[i]
            for s in x.succ[i]: o |= li[s]
            if kd in 'rR' or not x.succ[i]: o |= out_ret
            if kd == 'c': v = o | r | ue(dt)
            elif kd == 'i': v = o | r | ind
            else: v = (o & ~w) | r
            if v != li[i]: li[i] = v; work = True
    if want:
        for i in range(n):
            if x.ins[i][3] in 'ci':
                o = 0
                for s in x.succ[i]: o |= li[s]
                if not x.succ[i]: o |= out_ret
                want(i, o)
    return li[0] if n else 0
for n, x in FN.items(): UE[n] = 0; MW[n] = 0
ext = lambda n: n not in FN
HOOK = mask(['r3', 'r4', 'r5', 'r6', 'r7', 'r8', 'r9', 'r10', 'f1', 'f2'])      # lo que puede mirar un gancho del entorno
IMPS = {'__imp__RtlEnterCriticalSection': BIT['r3'], '__imp__RtlLeaveCriticalSection': BIT['r3']}
AYUDA = re.compile(r'^_*(?:save|rest)(?:gprlr|fpr|vmx)_\d+$')               # rutinas de guardar/recuperar r14-r31...: no tocan argumentos
def ue(n):
    if AYUDA.match(n): return 0
    if n in hooks and n in UE and not FN[n].skip: return UE[n] | HOOK
    return IMPS.get(n, ALL) if n not in UE or FN[n].skip else UE[n]
# Para LO solo cuentan las lecturas escritas en el propio texto de quien llama: lo que una funcion deja en r5-r10, f2-f13... al volver es
# basura, y que una llamada posterior 'pueda' mirarlo (p. ej. las de argumentos variables, que guardan r3-r10 enteros) no la hace util.
cero = lambda n: 0
IND = ALL
def mw(n):
    if AYUDA.match(n): return 0
    return ALL if n not in MW or n in hooks or FN[n].skip else MW[n]
def punto_fijo(calc, tab):
    q = collections.deque(FN); dentro = set(FN)
    while q:
        n = q.popleft(); dentro.discard(n); v = calc(n)
        if v != tab[n]:
            tab[n] = v
            for c in callers[n]:
                if c not in dentro: dentro.add(c); q.append(c)
punto_fijo(lambda n: live(FN[n], 0, ue, IND), UE)
def calcmw(n):
    v = 0
    for k, r, w, kd, dt in FN[n].ins:
        v |= w
        if kd == 'c': v |= mw(dt)
        elif kd == 'i': v = ALL
    return v
punto_fijo(calcmw, MW)
# --- 2) lo que alguien mira despues de que la funcion vuelva (LO)
LO = {n: RET for n in FN}; LOI = [RET]
camb = True; vuelta = 0
while camb:
    camb = False; vuelta += 1; nuevo = {}; ni = [LOI[0]]
    for n, x in FN.items():
        def want(i, o):
            kd, dt = x.ins[i][3], x.ins[i][4]
            if kd == 'i': ni[0] |= o
            else: nuevo[dt] = nuevo.get(dt, 0) | o
        live(x, LO[n], cero, 0, want, False)
    if ni[0] != LOI[0]: LOI[0] = ni[0]; camb = True
    for n in FN:
        v = LO[n] | nuevo.get(n, 0) | LOI[0]
        if v != LO[n]: LO[n] = v; camb = True
    print('LO vuelta', vuelta, 'indirectas miran', [r for r in REGS if LOI[0] & BIT[r]], flush=True)
print('UE media (registros):', sum(bin(v).count('1') for v in UE.values()) / len(UE), 'LO media:', sum(bin(v).count('1') for v in LO.values()) / len(LO))
# --- 3) cadenas de cada funcion
pesos = {}
pf = os.environ.get('PESOS')
if pf:
    for l in open(pf):
        m = re.match(r'\s*([\d.]+)% (?:__imp__)?(sub_8[0-9A-F]+)', l)
        if m: pesos[m[2]] = pesos.get(m[2], 0) + float(m[1])
tot = loc = 0; pt = pl = pi = 0.0
cambios = collections.defaultdict(dict)      # fichero -> funcion -> {linea: regs}
for n, x in FN.items():
    if x.skip: continue
    I = x.ins; N = len(I); usados = 0
    for k, r, w, kd, dt in I: usados |= r | w
    quita = collections.defaultdict(set); cw = cl = 0
    for ri, rn in enumerate(REGS):
        b = 1 << ri
        if not usados & b: continue
        # definiciones: 0 = visible (entrada o llamada); i+1 = instruccion i
        par = {0: 0}
        def find(a):
            while par[a] != a: par[a] = par[par[a]]; a = par[a]
            return a
        def une(a, c):
            a, c = find(a), find(c)
            if a != c: par[max(a, c)] = min(a, c)
        IN = [None] * N; IN[0] = frozenset((0,)) if N else None; st = [0]
        OUT = [None] * N
        while st:
            i = st.pop(); k, r, w, kd, dt = I[i]; v = IN[i]
            if kd == 'c' and mw(dt) & b or kd == 'i': o = v | {0}
            elif w & b: o = frozenset((i + 1,)) if not r & b or True else v
            else: o = v
            if o == OUT[i]: continue
            OUT[i] = o
            for s in x.succ[i]:
                nv = o if IN[s] is None else IN[s] | o
                if nv != IN[s] or OUT[s] is None: IN[s] = nv; st.append(s)
        for i in range(N):
            if IN[i] is None: continue
            k, r, w, kd, dt = I[i]
            if w & b: par.setdefault(i + 1, i + 1)
        for i in range(N):
            if IN[i] is None: continue
            k, r, w, kd, dt = I[i]; v = [a for a in IN[i]]
            for a in v: par.setdefault(a, a)
            vis = (kd == 'c' and ue(dt) & b) or kd == 'i' or ((kd in 'rR' or not x.succ[i]) and LO[n] & b)
            if vis:
                for a in v: une(a, 0)
            if not x.succ[i] and kd not in 'rR' and w & b and LO[n] & b: une(i + 1, 0)
            if r & b:
                for a in v[1:]: une(v[0], a)
                if w & b and not (wr.match(x.lines[k]) or wv.match(x.lines[k])): une(v[0], i + 1)   # lee y escribe a la vez: misma cadena
        for i in range(N):
            k, r, w, kd, dt = I[i]
            if w & b and (wr.match(x.lines[k]) or wv.match(x.lines[k])): cw += 1
            if IN[i] is None: continue
            lw = w & b and find(i + 1) != 0; lr = r & b and find(next(iter(IN[i]))) != 0
            if lw: cl += 1
            if lw or lr: quita[k].add((rn, bool(lw), bool(lr)))
    tot += cw; loc += cl
    p = pesos.get(n, 0) / max(1, N); pt += p * cw; pl += p * cl; pi += p * N
    if quita: cambios[x.file][n] = quita
print(f'escrituras de registros de argumento: {tot}; pasan a locales: {loc} ({100 * loc / tot:.1f} %)')
if pi: print(f'ponderado por el perfil: escrituras {100 * pt / pi:.1f} % de las sentencias; pasan a locales {100 * pl / pi:.1f} %')
if not APL: sys.exit()
# --- 4) cambio del texto
def cambia(l, regs):
    for rn, lw, lr in regs:
        m = wr.match(l) or wv.match(l)
        full = bool(m) and m[1] == rn
        if full:
            a, c = l[:m.end()], l[m.end():]
            if lw: a = re.sub(r'\bctx\.' + rn + r'\b', 'l_' + rn, a)
            if lr: c = re.sub(r'\bctx\.' + rn + r'\b', 'l_' + rn, c)
            l = a + c
        else: l = re.sub(r'\bctx\.' + rn + r'\b', 'l_' + rn, l)
    return l
for f in files:
    if f not in cambios: continue
    t = open(f, errors='surrogateescape').read(); C = cambios[f]
    def rep(m):
        n = m[1]
        if n not in C: return m[0]
        L = m[2].split('\n'); decl = set()
        for k, regs in C[n].items(): L[k] = cambia(L[k], regs); decl |= {r for r, _, _ in regs}
        ds = ''.join(f'\t{"PPCVRegister" if r[0] == "v" else "PPCRegister"} l_{r}{{}};\n' for r in sorted(decl))
        return f'PPC_FUNC_IMPL(__imp__{n}) {{\n{ds}' + '\n'.join(L) + '}\n'
    t2 = fre.sub(rep, t)
    open(f, 'w', errors='surrogateescape').write(t2)
print('ficheros cambiados:', len(cambios))
open(sello, 'w').write(h.hexdigest())
