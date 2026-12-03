#!/usr/bin/env python3
"""Funciones hoja pequenas del juego en linea (29FN).

Muchas funciones del juego son de 2 a 12 instrucciones sin llamadas ni saltos (tolower, leer un campo del hilo actual...) y se
llaman millones de veces: la llamada cuesta mas que el contenido (sub_828E2158, 2 lecturas, 1,45 % del hilo del juego;
sub_828CB750 = tolower, 0,8 %). Se copian sus cuerpos a sw_leaves_inline.h como funciones `static inline` siempre en linea y las
llamadas directas pasan a usarlas. Las originales se quedan para las llamadas indirectas. Se excluyen las que el runtime
sustituye o intercepta (cualquier sub_XXXXXXXX que aparezca en runtime/*.cpp).

  switch_inline_leaves.py <dir_ppc_out> <dir_runtime>
"""
import sys, os, re, glob
d, rt = sys.argv[1], sys.argv[2]
files = sorted(glob.glob(os.path.join(d, 'ppc_recomp.*.cpp')))
excl = set()
for f in glob.glob(os.path.join(rt, '*.cpp')) + glob.glob(os.path.join(rt, '*.h')):
    excl.update(re.findall(r'sub_[0-9A-F]{8}', open(f, errors='ignore').read()))
impl = re.compile(r'^PPC_FUNC_IMPL\(__imp__(sub_[0-9A-F]{8})\) \{\n(.*?)^\}\n', re.M | re.S)
bad = re.compile(r'\(ctx, base\)|goto |^loc_|PPC_CALL|setjmp|longjmp|debugtrap|__builtin_trap|PPC_UNIMPLEMENTED|ctx\.lr', re.M)
bodies = {}
for f in files:
    for m in impl.finditer(open(f).read()):
        name, b = m.group(1), m.group(2)
        if name in excl or bad.search(b): continue
        ninstr = sum(1 for l in b.split('\n') if l.strip().startswith('// '))
        if 1 <= ninstr <= 12: bodies[name] = b
call = re.compile(r'^(\t+)(sub_[0-9A-F]{8})\(ctx, base\);$', re.M)
used = set(); n = 0
for f in files:
    t = open(f).read()
    def rep(m):
        global n
        if m.group(2) in bodies: used.add(m.group(2)); n += 1; return m.group(1) + 'SWL_' + m.group(2) + '(ctx, base);'
        return m.group(0)
    t2 = call.sub(rep, t)
    if t2 != t:
        t2 = t2.replace('#include "ppc_recomp_shared.h"\n', '#include "ppc_recomp_shared.h"\n#include "sw_leaves_inline.h"\n', 1)
        open(f, 'w').write(t2)
h = ['#pragma once', '// generado por tools/switch_inline_leaves.py (29FN): funciones hoja pequenas del juego, en linea']
for name in sorted(used):
    h.append('static inline __attribute__((always_inline)) void SWL_' + name + '(PPCContext& __restrict ctx, uint8_t* base) {')
    h.append(bodies[name].rstrip('\n'))
    h.append('}')
open(os.path.join(d, 'sw_leaves_inline.h'), 'w').write('\n'.join(h) + '\n')
print(f'   funciones hoja en linea: {len(used)} de {len(bodies)} candidatas, {n} llamadas')
