#!/usr/bin/env python3
"""29GT: alias_a0.py <carpeta generada>. El juego fabrica direcciones del alias 0xC0000000 (memoria fisica) con una formula fija:
(((a >> 20) + 512) & 0x1000) + (a & 0x1FFFFFFF) - 0x40000000, con `addis rD,rS,-16384` o con `lis rX,16384; subf rD,rX,rS`.
Se cambia por - 0x60000000 (alias 0xA0000000): asi ningun acceso del juego usa los alias 0xC0/0xE0 y en la Switch no hay que plegar
direcciones (PPC_FOLD). Se aplica tambien en el PC para que la prueba (OBLIVION_ALIASTRAP=1) sea del mismo codigo.
Un sitio (sub_822BBC58: copia de vertices) usa la formula restando: compensa con + 0x40000000 -> + 0x60000000.
Imprime: sitios addis, subf y add. Con -v, lista las funciones."""
import glob, re, sys
v = '-v' in sys.argv; na = ns = nd = 0; duda = []
R = r'(?:ctx\.)?r\d+'
for f in sorted(glob.glob(sys.argv[1] + '/ppc_recomp.*.cpp')):
    L = open(f).read().split('\n'); ch = False; fn = None; lis = {}; df = {}
    for i, l in enumerate(L):
        m = re.match(r'PPC_FUNC_IMPL\(__imp__(sub_\w+)\)', l)
        if m: fn = m.group(1); lis = {}; df = {}; continue
        c = re.match(r'\s*// (\S+) (\S+)$', l)
        if not c: continue
        op, a = c.group(1), c.group(2).split(',')
        lis_prev = op == 'mr' and lis.get(a[1])
        if op == 'addis' and len(a) == 3 and a[2] == '-16384' and a[1] != 'r0':
            assert '+ -1073741824;' in L[i + 1], (f, i, L[i + 1])
            L[i + 1] = L[i + 1].replace('+ -1073741824;', '+ -1610612736;'); ch = True; na += 1
            if v: print('addis', fn, l.strip())
        elif op in ('subf', 'subf.') and lis.get(a[1]):
            d = df.get(a[2], [])
            if d and d[0] == 'add' and any(x and x[0] == 'rlwinm' and x[1][1:] == ['0', '19', '19'] for x in d[2]):
                m = re.match(rf'(\s*{R}\.s64 = {R}\.s64 - ){R}\.s64;$', L[i + 1]); assert m, (f, i, L[i + 1])
                L[i + 1] = m.group(1) + '1073741824ll - 536870912ll;'; ch = True; ns += 1
                if v: print('subf ', fn, l.strip(), '<-', d[:2])
            elif v: duda.append((fn, l.strip(), d[:2]))
        elif fn == 'sub_822BBC58' and c.group(2) == 'r10,r3,r26' and op == 'add':   # copia - (formula) + 0x40000000: la unica que la usa restando
            assert L[i + 1].strip() == 'ctx.r10.u64 = ctx.r3.u64 + ctx.r26.u64;' or 'r26.u64;' in L[i + 1], (f, i, L[i + 1])
            L[i + 1] = L[i + 1].replace('r26.u64;', 'r26.u64 + 536870912ull;'); ch = True; nd += 1
        # 29GV: la constante copiada a otro registro (mr) tambien cuenta (4 sitios que se escaparon: 825C7A30, 8255C468, 8255D7A8)
        # definiciones (lineal: ultima instruccion que escribe cada registro)
        if re.match(r'r\d+$', a[0]) and op not in ('stw', 'stb', 'sth', 'std', 'stwx', 'stbx', 'sthx', 'stwu', 'cmpw', 'cmplw', 'cmpwi', 'cmplwi', 'mtctr', 'mtlr', 'stdx', 'stfiwx'):
            lis[a[0]] = (op == 'lis' and a[1:] == ['16384']) or False
            if op == 'lis' and a[1:] == ['16384']: lis[a[0]] = True
            if op == 'mr' and lis_prev: lis[a[0]] = True
            df[a[0]] = [op.rstrip('.'), a[1:], [df.get(x, [])[:2] for x in a[1:]] if op.startswith('add') else []]
    if ch: open(f, 'w').write('\n'.join(L))
print(f'{na} addis, {ns} subf, {nd} add')
assert nd == 1 and na == 19 and ns == 34, (na, ns, nd)
if v:
    for d in duda: print('DUDA', *d)
