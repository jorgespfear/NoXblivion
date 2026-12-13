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
NV_FINO = os.environ.get('NV_FINO', '1') == '1'   # 30AC (NV_FINO=0 vuelve al analisis de la 29FU)
NV_PARTES = os.environ.get('NV_PARTES', 'talp')   # t = tablas de saltos exactas, a = ignorar lo no alcanzable, l = mirar a los llamadores,
#   p = propagar: si F lee un registro que trae de fuera y quien la llama (G) no lo ha escrito antes de llamarla, el valor viene del
#       llamador de G, que tambien debe tenerlo en el contexto (antes solo se excluia a G: el registro de G en el contexto no tenia
#       el valor de su llamador si este usaba variables locales)
def bctr_succ(body, end, labels):
    """30AB/30AC: sucesores exactos de un bctr: tabla de saltos (switch con sus destinos) o llamada indirecta en cola (ninguno)."""
    k_ = body.find('\n\t// ', end); txt = body[end:k_ if k_ >= 0 else len(body)]
    tg = [labels.get(int(x, 16)) for x in re.findall(r'goto loc_([0-9A-F]+);', txt)]
    if txt.lstrip().startswith('switch') and tg and None not in tg: return tg
    if txt.lstrip().startswith('PPC_CALL_INDIRECT_FUNC') and 'goto' not in txt: return []
    return list(labels.values())
NVCALLS = {}; NVRM = {}
NVINFO = {}   # nombre -> (lee de fuera, mascara escrita sin guardar)
def analyse(name, body, parsed_only=False):
    items = []; labels = {}; ends = []
    for m in line_re.finditer(body):
        if m.group(1): labels[int(m.group(2), 16)] = len(items)
        else: items.append((m.group(3).rstrip('+-'), m.group(4) or '')); ends.append(m.end())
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
            succ[i] = (bctr_succ(body, ends[i], labels) if NV_FINO and 't' in NV_PARTES else list(labels.values())) if op == 'bctr' else []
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
    if parsed_only: return items, succ, rd, wr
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
    readbad = bad
    if NV_FINO and 'p' in NV_PARTES:   # 30AC: llamadas con los registros que aun pueden venir de fuera (para propagar a quien llama)
        cl = []
        for i, (op, args) in enumerate(items):
            if state[i] is None or not state[i]: continue
            if op == 'bl' or (op == 'b' and not succ[i]):
                mt = re.search(r'0x([0-9a-f]+)\s*$', args)
                nm_ = name_at.get(int(mt.group(1), 16)) if mt else None
                if nm_ and not helper(nm_): cl.append((nm_, state[i]))
        if cl: NVCALLS[name] = cl
        rm = 0
        for i in range(n):
            if state[i] is not None: rm |= rd[i] & state[i]
        if rm: NVRM[name] = rm
    saved = 0; W = 0
    for i in range(n):
        saved |= savestore[i]
        if NV_FINO and 'a' in NV_PARTES and state[i] is None: continue   # 30AC: no alcanzable (p. ej. la tabla de un switch leida como instrucciones)
        if wr[i] & ~saved:
            bad = True; W |= wr[i] & ~saved
            if not why: why = f'escribe sin guardar: {items[i][0]} {items[i][1]}'
            if not NV_FINO: break
    NVINFO[name] = (readbad, W)
    return bad, why
VMASK = ((1 << 18) - 1) << 36   # v14-v31: el juego NUNCA los guarda (0 llamadas a __savevmx_14..31): en la consola son volatiles
def caller_needs_ctx(cname, body, fname, W):
    """30AC: F (fname) escribe W sin guardarlo y no lee nada de fuera. Quien la llama solo necesita los registros en el contexto si,
    tras la llamada, lee alguno de W antes de escribirlo, si llega a su retorno sin escribirlo (r14-r31/f14-f31; v14-v31 son
    volatiles) o si salta a F en cola."""
    items, succ, rd, wr = analyse(cname, body, parsed_only=True)
    fa = addr_of.get(fname); n = len(items)
    st = [0] * n; work = []
    for i, (op, args) in enumerate(items):
        mt = re.search(r'0x([0-9a-f]+)\s*$', args)
        if not mt or int(mt.group(1), 16) != fa: continue
        if op == 'b' or op != 'bl': return True
        for j in succ[i]:
            if j is not None and j < n and W & ~st[j]: st[j] |= W; work.append(j)
    if not work: return True   # (llamada que no se ve en el desensamblado: conservador)
    while work:
        i = work.pop(); s_ = st[i]
        if rd[i] & s_: return True
        op = items[i][0]
        if op in ('blr', 'rfid') or (op.endswith('lr') and BR.match(op) and op != 'mflr' and op not in ('blrl',)):
            if s_ & ~VMASK: return True
        out = s_ & ~wr[i]
        if op == 'b' and not succ[i] and out & ~VMASK: return True   # salto en cola a otra funcion
        for j in succ[i]:
            if j is None or j >= n: continue
            if out & ~st[j]: st[j] |= out; work.append(j)
    return False
# ---- 29FV: registros temporales que no son argumentos (r0, r2, r11, r12, f0, v32-v63) -------------------------------------------
def naidx(k, n):
    if k == 'r' and n in (0, 2, 11, 12): return {0: 0, 2: 1, 11: 2, 12: 3}[n]
    if k == 'f' and n == 0: return 4
    if k == 'v' and 32 <= n <= 63: return 5 + (n - 32)
    return -1
NAALL = (1 << 37) - 1
# 30AB: analisis mas fino (NA_FINO=0 vuelve al de la 29FV):
#  - en las funciones con los no volatiles como locales (fuera de la lista nv) XenonRecomp QUITA las llamadas a __save/__rest gprlr/fpr/vmx
#    de r14-r31 (comprobado en el codigo generado: 23 782 quitadas, 0 conservadas); ahi no cuentan como llamadas que leen r11/r12, ni
#    como llamadas que dejan temporales, y `b __restgprlr_N` es un `return`;
#  - r0 como base de una direccion (lwzx rD,r0,rB; lvx128 vD,r0,rB; dcbt r0,rB; d(r0)) vale 0: no es una lectura de r0;
#  - twi/tw 31 (trampa incondicional) no lee nada.
NA_FINO = os.environ.get('NA_FINO', '1') == '1'
NVEX_NAMES = set()   # se rellena con la lista nv antes del analisis de temporales
REMOVABLE = re.compile(r'^__(save|rest)(gprlr|fpr|vmx)_(\d+)$')
IDX_LS = re.compile(r'^(l|st)[a-z]*x(128)?\.?$|^lvsl(128)?$|^lvsr(128)?$')
def strip_r0(op, args, toks):
    if not NA_FINO or not toks: return toks
    if (op.startswith('dcb') or op.startswith('icb')) and toks[0] == ('r', 0): return toks[1:]
    if IDX_LS.match(op) and len(toks) >= 3 and toks[1] == ('r', 0): return toks[:1] + toks[2:]
    if re.search(r'\(r0\)\s*$', args) and toks[-1] == ('r', 0): return toks[:-1]
    if op in ('twi', 'tw', 'tdi', 'td') and args.startswith('31,'): return []
    return toks
def removable(nm_, nvex):
    if not NA_FINO or nvex or not nm_: return False
    m_ = REMOVABLE.match(nm_)
    return bool(m_) and int(m_.group(3)) < 32
def parse_na(body, nvex=True):
    items = []; labels = {}; ends = []
    for m in line_re.finditer(body):
        if m.group(1): labels[int(m.group(2), 16)] = len(items)
        else: items.append((m.group(3).rstrip('+-'), m.group(4) or '')); ends.append(m.end())
    n = len(items); succ = [[] for _ in range(n)]; rd = [0] * n; wr = [0] * n; callee = [None] * n; tail = [None] * n
    for i, (op, args) in enumerate(items):
        nxt = [i + 1] if i + 1 < n else []
        mt = re.search(r'0x([0-9a-f]+)\s*$', args); ta = int(mt.group(1), 16) if mt else None
        tgt = labels.get(ta) if ta is not None else None
        if op == 'b':
            succ[i] = [tgt] if tgt is not None else []
            if tgt is None and ta is not None and not removable(name_at.get(ta), nvex): tail[i] = name_at.get(ta)
        elif op in ('blr', 'rfid', 'trap'): succ[i] = []
        elif op == 'bctr':
            succ[i] = list(labels.values())
            if NA_FINO:   # 30AB: tabla de saltos (switch con sus destinos) o llamada indirecta en cola (sale de la funcion)
                k_ = body.find('\n\t// ', ends[i]); txt = body[ends[i]:k_ if k_ >= 0 else len(body)]
                tg = [labels.get(int(x, 16)) for x in re.findall(r'goto loc_([0-9A-F]+);', txt)]
                if txt.lstrip().startswith('switch') and tg and None not in tg: succ[i] = tg
                elif txt.lstrip().startswith('PPC_CALL_INDIRECT_FUNC') and 'goto' not in txt: succ[i] = []
        elif op in ('bl', 'bctrl', 'blrl'):
            succ[i] = nxt
            if not (op == 'bl' and removable(name_at.get(ta), nvex)): callee[i] = name_at.get(ta) if op == 'bl' else '*'
        elif op.endswith('lr') and BR.match(op): succ[i] = nxt
        elif op.endswith('ctr') and BR.match(op): succ[i] = nxt + list(labels.values())
        elif BR.match(op) and op.startswith('b'): succ[i] = nxt + ([tgt] if tgt is not None else [])
        else: succ[i] = nxt
        if op in ('bl', 'bctrl', 'blrl', 'b'): continue
        if op == 'mflr': continue   # con skip_lr no escribe nada
        toks = strip_r0(op, args, [(k, int(v)) for k, v in regtok.findall(args)])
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
    """-> (lee de quien llama, lee lo que deja una llamada, funciones llamadas cuyo valor se lee)
    30AB: needs_in puede ser un dict nombre -> mascara de los temporales que esa funcion lee de quien la llama (antes: todos); el
    primer valor devuelto es entonces la mascara de lo que lee de quien la llama."""
    items, succ, rd, wr, callee, tail = P
    n = len(items)
    if n == 0: return (0 if isinstance(needs_in, dict) else False), False, set()
    msk = isinstance(needs_in, dict); live_m = 0
    st_in = [None] * n; st_call = [None] * n; src = [None] * n
    st_in[0] = NAALL; st_call[0] = 0; src[0] = frozenset(); work = [0]
    live_in = after = False; used_callees = set()
    while work:
        i = work.pop(); a, c, sc = st_in[i], st_call[i], src[i]
        r = rd[i]
        if callee[i] is not None and callee[i] != '*' and callee[i] in needs_in: r |= needs_in[callee[i]] if msk else NAALL   # la llamada lee los temporales
        if tail[i] is not None and tail[i] in needs_in: r |= needs_in[tail[i]] if msk else NAALL
        if r & a: live_in = True; live_m |= r & a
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
    return (live_m if msk else live_in), after, used_callees
NA_PARSED = {}; NA_BODIES = {}
N = set(); callers = collections.defaultdict(set); setjmp_users = set(); nfun = 0
for f in sorted(glob.glob(os.path.join(d, 'ppc_recomp.*.cpp'))):
    for m in impl.finditer(open(f).read()):
        name, body = m.group(1), m.group(2); nfun += 1
        for c in call.findall(body): callers[c].add(name)
        if NA_FINO:   # 30AB: tambien las llamadas a las rutinas de guardar/restaurar (SWH__save..., __restvmx_...), que leen r11/r12
            for c in re.findall(r'\b(?:SWH)?(__(?:save|rest)[a-z]+_\d+)\(ctx, base\)', body): callers[c].add(name)
        if re.search(r'// bl 0x828cf200\b|// bl 0x828cee20\b', body): setjmp_users.add(name)
        if helper(name) or addr_of.get(name) in (SETJMP, LONGJMP):
            if NA_OUT: NA_BODIES[name] = body
            continue
        bad, why = analyse(name, body)
        if NA_OUT: NA_BODIES[name] = body
        if bad: N.add(name)
        if explain and name == explain: print(f'{name}: {"MARCADA: " + why if bad else "cumple la convencion"}')
if NV_FINO and 'p' in NV_PARTES:
    NEED = dict(NVRM)
    for it_ in range(100):
        ch = False
        for g_, cl in NVCALLS.items():
            m_ = NEED.get(g_, 0)
            for f_, st_ in cl:
                m_ |= NEED.get(f_, 0) & st_
            if m_ != NEED.get(g_, 0): NEED[g_] = m_; ch = True
        if not ch: break
    else: sys.exit('switch_nv_exclude: la propagacion no converge')
    extra = {g_ for g_, m_ in NEED.items() if m_} - N
    for g_ in extra: N.add(g_); NVINFO[g_] = (True, NVINFO.get(g_, (True, 0))[1])
    print(f'   non_volatile_as_local (30AC): {len(extra)} funciones pasan registros de su llamador a otra que los lee')
C = set(N) | setjmp_users
# las rutinas de guardar/restaurar siempre con el contexto: las funciones excluidas las siguen llamando (en las demas XenonRecomp las
# quita) y deben copiar los registros DEL CONTEXTO (con variables locales guardaban/restauraban copias vacias: r29 = 0 en la 29FU)
helpers = {n_ for n_ in addr_of if helper(n_)} | {n_ for n_, a_ in addr_of.items() if a_ in (SETJMP, LONGJMP)}
if NV_FINO and 'l' in NV_PARTES:
    need = collections.defaultdict(list)   # llamador -> [(F, W)]
    CA = set()   # anadidas por llamar a una marcada
    for n_ in N:
        rb, W = NVINFO.get(n_, (True, 0))
        if rb or not W: C |= callers.get(n_, set()); CA |= callers.get(n_, set())
        else:
            for c_ in callers.get(n_, set()): need[c_].append((n_, W))
    freed = 0
    for f in sorted(glob.glob(os.path.join(d, 'ppc_recomp.*.cpp'))):
        for m in impl.finditer(open(f).read()):
            if m.group(1) not in need: continue
            for fn_, W in need[m.group(1)]:
                if caller_needs_ctx(m.group(1), m.group(2), fn_, W): C.add(m.group(1)); CA.add(m.group(1)); break
            else: freed += 1
    # 30AC: si F solo escribe v14-v31 (volatiles en la consola) y ningun llamador lo mira, F tampoco necesita el contexto
    needed_by = {n_ for c_ in CA for n_, W in need.get(c_, [])}
    for n_ in list(N):
        rb, W = NVINFO.get(n_, (True, 0))
        if not rb and W and not (W & ~VMASK) and n_ not in needed_by and n_ not in CA and n_ not in setjmp_users: N.discard(n_); C.discard(n_)
    print(f'   non_volatile_as_local (30AC): {len(need)} llamadores de funciones que solo escriben sin guardar; {freed} no lo necesitan')
else:
    for n_ in N: C |= callers.get(n_, set())
if os.environ.get('NV_EXTRA'):   # 30AC (busqueda del fallo): funciones que se excluyen ademas (sin sus llamadores)
    C |= {'sub_' + l.strip() for l in open(os.environ['NV_EXTRA']) if l.strip() and not l.startswith('#')}
out = sorted(set(addr_of[n_] for n_ in C if n_ in addr_of) | {addr_of[n_] for n_ in helpers})
with open(outp, 'w') as fo:
    fo.write('# generado por tools/switch_nv_exclude.py: funciones con los registros no volatiles en el contexto\n')
    for a in out: fo.write(f'{a:08X}\n')
print(f'   non_volatile_as_local: {nfun} funciones ({len(helpers)} rutinas de guardar/restaurar siempre con el contexto); {len(N)} usan registros no volatiles de quien las llama o los escriben sin guardar, {len(setjmp_users)} usan setjmp/longjmp; excluidas (con sus llamadores) {len(out)}')

if NA_OUT:
    NVEX_NAMES = set(C) | helpers
    for name_, body_ in NA_BODIES.items(): NA_PARSED[name_] = parse_na(body_, name_ in NVEX_NAMES)
    # punto fijo: needs_in = funciones que leen temporales de quien las llama (las rutinas de guardar/restaurar FPR/VMX leen r11/r12)
    needs_in = {} if NA_FINO else set(); ctxset = set()
    for it in range(40):
        new_in = {} if NA_FINO else set(); ctxs = set()
        for name_, P in NA_PARSED.items():
            li, af, uc = na_flow(P, needs_in)
            if li:
                if NA_FINO: new_in[name_] = li
                else: new_in.add(name_)
            if af: ctxs.add(name_); ctxs |= {c for c in uc if c and c != '*'}
        if new_in == needs_in: ctxset = ctxs; break
        needs_in = new_in
    else: sys.exit('switch_nv_exclude: el punto fijo de los temporales no converge')
    needs_in = set(needs_in)
    NA = set(needs_in) | ctxset | setjmp_users
    for n_ in needs_in:
        cs_ = callers.get(n_, set())
        if removable(n_, False): cs_ = cs_ & NVEX_NAMES   # 30AB: solo las que conservan la llamada (las de la lista nv)
        NA |= cs_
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
