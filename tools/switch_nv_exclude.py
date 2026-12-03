#!/usr/bin/env python3
"""Lista de funciones que deben seguir con r14-r31/f14-f31/v14-v31 en el contexto con non_volatile_as_local (29FU).

Con non_volatile_as_local, XenonRecomp convierte los registros no volatiles en variables locales de cada funcion. Eso solo es
correcto si la funcion NO usa el valor que esos registros traen de quien la llama y, si los escribe, los ha guardado antes (y los
restaura). No lo cumplen (29EY-29FB fallaban por eso):
  - los trozos de funciones grandes separados en [[main.functions]], que siguen el trabajo de su padre con sus registros;
  - los "funclets" de excepciones (__finally/catch), que leen registros de la funcion que los llama (p. ej. sub_828E86FC lee r21);
  - los finales de funcion separados, que restauran registros que guardo otra (el padre).
Analisis por funcion, sobre el codigo generado SIN la opcion (comentarios con el desensamblado):
  - grafo de flujo con las etiquetas loc_ y los saltos (un bctr sin enlace salta a cualquier etiqueta: conservador);
  - flujo de datos "puede venir de fuera" por registro: al entrar todos; una escritura lo quita; una lectura mientras puede venir
    de fuera la marca. Solo se permite leerlo para guardarlo en la pila (std/stw/stfd/stvx a desplazamiento negativo de r1, o las
    rutinas __savegprlr_N/__savefpr_N/__savevmx_N);
  - escribir un registro sin haberlo guardado antes (las rutinas __restgprlr_N... cuentan como escrituras) tambien la marca.
N = funciones marcadas. Quien las llama (directamente, en cola o con una copia en linea SWL_) tambien debe tener sus registros en el
contexto. Lista final = N + sus llamadores + las que usan setjmp/longjmp. Se excluyen del analisis las propias rutinas de
guardar/restaurar (XenonRecomp las quita o las llama segun la funcion).

  switch_nv_exclude.py <ppc_out generado SIN non_volatile_as_local> <salida.txt> [--explica sub_XXXXXXXX]
"""
import sys, os, re, glob, collections
d, outp = sys.argv[1], sys.argv[2]
explain = sys.argv[4] if len(sys.argv) > 4 and sys.argv[3] == '--explica' else None
NA_OUT = sys.argv[4] if len(sys.argv) > 4 and sys.argv[3] == '--temporales' else None   # 29FV: segunda lista
addr_of = {}; name_at = {}
for m in re.finditer(r'\{ 0x([0-9A-F]+), ([A-Za-z0-9_]+) \}', open(os.path.join(d, 'ppc_func_mapping.cpp')).read()):
    a = int(m.group(1), 16); addr_of[m.group(2)] = a; name_at[a] = m.group(2)
SETJMP, LONGJMP = 0x828CF200, 0x828CEE20
def helper(n): return n.startswith('__save') or n.startswith('__rest')
impl = re.compile(r'^PPC_FUNC_IMPL\(__imp__([A-Za-z0-9_]+)\) \{\n(.*?)^\}\n', re.M | re.S)
line_re = re.compile(r'^(loc_([0-9A-F]+)):$|^\t// ([a-z0-9.+-]+)(?: (.*?))?\s*$', re.M)
call = re.compile(r'\b(?:SWL_)?(sub_[0-9A-F]{8})\(ctx, base\)')
regtok = re.compile(r'\b([rfv])(\d+)\b')
def nvidx(k, n):
    if 14 <= n <= 31: return {'r': 0, 'f': 18, 'v': 36}[k] + (n - 14)
    return -1
ALL = (1 << 54) - 1
STORE = re.compile(r'^(st[a-z0-9]*|stvx128|stvewx128|stvlx128|stvrx128)$')
READ_ONLY = re.compile(r'^(st|cmp|tw|td|mt|dcb|icb|b|lvsl|lvsr)')
DEST_READ = {'rlwimi', 'rlwimi.', 'rldimi', 'rldimi.', 'insrwi', 'inslwi', 'vmaddcfp128', 'vnmsubfp128', 'vrlimi128', 'vperm128'}
BR = re.compile(r'^b(c|dnz|dz|eq|ne|lt|le|gt|ge|so|ns|un|nu)?[a-z]*$')
def analyse(name, body):
    items = []; labels = {}
    for m in line_re.finditer(body):
        if m.group(1): labels[int(m.group(2), 16)] = len(items)
        else: items.append((m.group(3), m.group(4) or ''))
    n = len(items)
    # sucesores
    succ = [[] for _ in range(n)]
    for i, (op, args) in enumerate(items):
        nxt = [i + 1] if i + 1 < n else []
        tgt = None
        mt = re.search(r'0x([0-9a-f]+)\s*$', args)
        if mt: tgt = labels.get(int(mt.group(1), 16))
        if op == 'b': succ[i] = [tgt] if tgt is not None else []
        elif op in ('blr', 'bctr', 'rfid', 'trap'):
            succ[i] = list(labels.values()) if op == 'bctr' else []
        elif op in ('bl', 'bctrl', 'blrl'): succ[i] = nxt
        elif op.endswith('lr') and BR.match(op): succ[i] = nxt                      # retorno condicional
        elif op.endswith('ctr') and BR.match(op): succ[i] = nxt + list(labels.values())
        elif BR.match(op) and op.startswith('b'): succ[i] = nxt + ([tgt] if tgt is not None else [])
        else: succ[i] = nxt
    # lecturas/escrituras por instruccion
    rd = [0] * n; wr = [0] * n; savestore = [0] * n
    for i, (op, args) in enumerate(items):
        if op == 'bl':
            mt = re.search(r'0x([0-9a-f]+)', args); t = int(mt.group(1), 16) if mt else None
            nm = name_at.get(t, '')
            mm = re.match(r'__(save|rest)(gprlr|fpr|vmx)_(\d+)$', nm)
            if mm and int(mm.group(3)) < 32:
                k = {'gprlr': 'r', 'fpr': 'f', 'vmx': 'v'}[mm.group(2)]; bits = 0
                for r_ in range(int(mm.group(3)), 32): bits |= 1 << nvidx(k, r_)
                if mm.group(1) == 'save': savestore[i] = bits
                else: wr[i] = bits
            continue
        if op in ('stmw', 'lmw'):
            r0 = regtok.search(args)
            if r0:
                bits = 0
                for r_ in range(max(14, int(r0.group(2))), 32): bits |= 1 << nvidx('r', r_)
                if op == 'lmw': wr[i] = bits
                else: rd[i] = bits
            continue
        toks = [(k, int(v)) for k, v in regtok.findall(args)]
        if not toks: continue
        idx = [nvidx(k, v) for k, v in toks]
        if STORE.match(op):
            neg = re.search(r',-\d+\(r1\)\s*$', args) is not None
            if neg and idx[0] >= 0: savestore[i] |= 1 << idx[0]
            for j, x in enumerate(idx):
                if x >= 0 and not (j == 0 and neg): rd[i] |= 1 << x
            if op.endswith('u') or op.endswith('ux'):   # actualiza la base
                mb = re.search(r'\(([rf]\d+)\)', args) or re.search(r',(r\d+),', args)
            continue
        if READ_ONLY.match(op):
            for x in idx:
                if x >= 0: rd[i] |= 1 << x
            continue
        d0 = idx[0]
        if d0 >= 0:
            wr[i] |= 1 << d0
            if op in DEST_READ or toks[0] in toks[1:]: rd[i] |= 1 << d0
        for x in idx[1:]:
            if x >= 0: rd[i] |= 1 << x
        if re.match(r'^l[a-z]*u x?$', op) or op.endswith('u') or op.endswith('ux'):   # carga con actualizacion: escribe la base
            mb = re.search(r'\((r\d+)\)', args)
            if mb:
                x = nvidx('r', int(mb.group(1)[1:]))
                if x >= 0: rd[i] |= 1 << x; wr[i] |= 1 << x
    # flujo de datos: "puede venir de fuera"
    state = [None] * n
    if n == 0: return False, ''
    state[0] = ALL; work = [0]; why = ''
    bad = False
    while work:
        i = work.pop(); s = state[i]
        if rd[i] & s:
            bad = True
            if not why: why = f'lee {items[i][0]} {items[i][1]} (registro que trae de fuera)'
        out = s & ~wr[i]
        for j in succ[i]:
            if j is None or j >= n: continue
            if state[j] is None: state[j] = out; work.append(j)
            elif out & ~state[j]: state[j] |= out; work.append(j)
    # escrituras sin haber guardado antes (orden del texto: los guardados estan en el prologo)
    saved = 0
    for i in range(n):
        saved |= savestore[i]
        if wr[i] & ~saved:
            bad = True
            if not why: why = f'escribe sin guardar: {items[i][0]} {items[i][1]}'
            break
    return bad, why
# ---- 29FV: registros temporales que no son argumentos (r0, r2, r11, r12, f0, v32-v63) -------------------------------------------
def naidx(k, n):
    if k == 'r' and n in (0, 2, 11, 12): return {0: 0, 2: 1, 11: 2, 12: 3}[n]
    if k == 'f' and n == 0: return 4
    if k == 'v' and 32 <= n <= 63: return 5 + (n - 32)
    return -1
NAALL = (1 << 37) - 1
def parse_na(body):
    items = []; labels = {}
    for m in line_re.finditer(body):
        if m.group(1): labels[int(m.group(2), 16)] = len(items)
        else: items.append((m.group(3), m.group(4) or ''))
    n = len(items); succ = [[] for _ in range(n)]; rd = [0] * n; wr = [0] * n; callee = [None] * n; tail = [None] * n
    for i, (op, args) in enumerate(items):
        nxt = [i + 1] if i + 1 < n else []
        mt = re.search(r'0x([0-9a-f]+)\s*$', args); ta = int(mt.group(1), 16) if mt else None
        tgt = labels.get(ta) if ta is not None else None
        if op == 'b':
            succ[i] = [tgt] if tgt is not None else []
            if tgt is None and ta is not None: tail[i] = name_at.get(ta)
        elif op in ('blr', 'rfid', 'trap'): succ[i] = []
        elif op == 'bctr': succ[i] = list(labels.values())
        elif op in ('bl', 'bctrl', 'blrl'):
            succ[i] = nxt; callee[i] = name_at.get(ta) if op == 'bl' else '*'
        elif op.endswith('lr') and BR.match(op): succ[i] = nxt
        elif op.endswith('ctr') and BR.match(op): succ[i] = nxt + list(labels.values())
        elif BR.match(op) and op.startswith('b'): succ[i] = nxt + ([tgt] if tgt is not None else [])
        else: succ[i] = nxt
        if op in ('bl', 'bctrl', 'blrl', 'b'): continue
        if op == 'mflr': continue   # con skip_lr no escribe nada
        toks = [(k, int(v)) for k, v in regtok.findall(args)]
        if not toks: continue
        idx = [naidx(k, v) for k, v in toks]
        if STORE.match(op):
            lrsave = toks[0] == ('r', 12) and re.search(r',-\d+\(r1\)\s*$', args)   # guardar LR en la pila: da igual
            for j, x in enumerate(idx):
                if x >= 0 and not (j == 0 and lrsave): rd[i] |= 1 << x
            continue
        if READ_ONLY.match(op):
            for x in idx:
                if x >= 0: rd[i] |= 1 << x
            continue
        if idx[0] >= 0:
            wr[i] |= 1 << idx[0]
            if op in DEST_READ or toks[0] in toks[1:]: rd[i] |= 1 << idx[0]
        for x in idx[1:]:
            if x >= 0: rd[i] |= 1 << x
    return items, succ, rd, wr, callee, tail
def na_flow(P, needs_in):
    """-> (lee de quien llama, lee lo que deja una llamada, funciones llamadas cuyo valor se lee)"""
    items, succ, rd, wr, callee, tail = P
    n = len(items)
    if n == 0: return False, False, set()
    st_in = [None] * n; st_call = [None] * n; src = [None] * n
    st_in[0] = NAALL; st_call[0] = 0; src[0] = frozenset(); work = [0]
    live_in = after = False; used_callees = set()
    while work:
        i = work.pop(); a, c, sc = st_in[i], st_call[i], src[i]
        r = rd[i]
        if callee[i] is not None and callee[i] != '*' and callee[i] in needs_in: r |= NAALL   # la llamada lee los temporales
        if tail[i] is not None and tail[i] in needs_in: r |= NAALL
        if r & a: live_in = True
        if r & c: after = True; used_callees |= sc
        if callee[i] is not None:
            na_, nc, ns = a & 0, NAALL, frozenset([callee[i]])
        else:
            na_, nc, ns = a & ~wr[i], c & ~wr[i], sc if (c & ~wr[i]) else frozenset()
        for j in succ[i]:
            if j is None or j >= n: continue
            if st_in[j] is None: st_in[j], st_call[j], src[j] = na_, nc, ns; work.append(j)
            elif (na_ & ~st_in[j]) or (nc & ~st_call[j]) or not ns <= src[j]:
                st_in[j] |= na_; st_call[j] |= nc; src[j] = src[j] | ns; work.append(j)
    return live_in, after, used_callees
NA_PARSED = {}
N = set(); callers = collections.defaultdict(set); setjmp_users = set(); nfun = 0
for f in sorted(glob.glob(os.path.join(d, 'ppc_recomp.*.cpp'))):
    for m in impl.finditer(open(f).read()):
        name, body = m.group(1), m.group(2); nfun += 1
        for c in call.findall(body): callers[c].add(name)
        if re.search(r'// bl 0x828cf200\b|// bl 0x828cee20\b', body): setjmp_users.add(name)
        if helper(name) or addr_of.get(name) in (SETJMP, LONGJMP):
            if NA_OUT: NA_PARSED[name] = parse_na(body)
            continue
        bad, why = analyse(name, body)
        if NA_OUT: NA_PARSED[name] = parse_na(body)
        if bad: N.add(name)
        if explain and name == explain: print(f'{name}: {"MARCADA: " + why if bad else "cumple la convencion"}')
C = set(N) | setjmp_users
# las rutinas de guardar/restaurar siempre con el contexto: las funciones excluidas las siguen llamando (en las demas XenonRecomp las
# quita) y deben copiar los registros DEL CONTEXTO (con variables locales guardaban/restauraban copias vacias: r29 = 0 en la 29FU)
helpers = {n_ for n_ in addr_of if helper(n_)} | {n_ for n_, a_ in addr_of.items() if a_ in (SETJMP, LONGJMP)}
for n_ in N: C |= callers.get(n_, set())
out = sorted(set(addr_of[n_] for n_ in C if n_ in addr_of) | {addr_of[n_] for n_ in helpers})
with open(outp, 'w') as fo:
    fo.write('# generado por tools/switch_nv_exclude.py: funciones con los registros no volatiles en el contexto\n')
    for a in out: fo.write(f'{a:08X}\n')
print(f'   non_volatile_as_local: {nfun} funciones ({len(helpers)} rutinas de guardar/restaurar siempre con el contexto); {len(N)} usan registros no volatiles de quien las llama o los escriben sin guardar, {len(setjmp_users)} usan setjmp/longjmp; excluidas (con sus llamadores) {len(out)}')

if NA_OUT:
    # punto fijo: needs_in = funciones que leen temporales de quien las llama (las rutinas de guardar/restaurar FPR/VMX leen r11/r12)
    needs_in = set(); ctxset = set()
    for it in range(20):
        new_in = set(); ctxs = set()
        for name_, P in NA_PARSED.items():
            li, af, uc = na_flow(P, needs_in)
            if li: new_in.add(name_)
            if af: ctxs.add(name_); ctxs |= {c for c in uc if c and c != '*'}
        if new_in == needs_in: ctxset = ctxs; break
        needs_in = new_in
    NA = set(needs_in) | ctxset | setjmp_users
    for n_ in needs_in: NA |= callers.get(n_, set())
    # las llamadas en cola de una excluida (el valor que deja la de destino sale por ella) tambien
    tails = collections.defaultdict(set)
    for name_, P in NA_PARSED.items():
        for t in P[5]:
            if t: tails[name_].add(t)
    stack = list(NA)
    while stack:
        x = stack.pop()
        for t in tails.get(x, ()):
            if t not in NA: NA.add(t); stack.append(t)
    outn = sorted(addr_of[n_] for n_ in NA if n_ in addr_of)
    with open(NA_OUT, 'w') as fo:
        fo.write('# generado por tools/switch_nv_exclude.py --temporales: funciones con r0/r2/r11/r12/f0/v32-v63 en el contexto\n')
        for a_ in outn: fo.write(f'{a_:08X}\n')
    print(f'   non_argument_as_local: {len(needs_in)} leen temporales de quien las llama, {len(ctxset)} leen o dejan temporales tras una llamada; excluidas {len(outn)}')
