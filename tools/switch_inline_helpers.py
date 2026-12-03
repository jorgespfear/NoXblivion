#!/usr/bin/env python3
"""Rutinas __savegprlr_N / __restgprlr_N / __savefpr_N / __restfpr_N en linea (29FH).

Se llaman desde ~31 000 sitios del codigo generado y cada una son unas pocas escrituras o lecturas en la pila del invitado: la
llamada costaba tanto como su contenido (~4 % del hilo del juego solo las del registro 29). Se copian sus cuerpos tal cual a una
cabecera como funciones `static inline` (siempre en linea) y las llamadas directas pasan a usarlas. El significado no cambia; las
originales se quedan para las llamadas indirectas.

  switch_inline_helpers.py <dir_ppc_out>
"""
import sys, os, re, glob
d = sys.argv[1]
files = sorted(glob.glob(os.path.join(d, 'ppc_recomp.*.cpp')))
impl = re.compile(r'^PPC_FUNC_IMPL\(__imp__(__(?:save|rest)(?:gprlr|fpr)_\d+)\) \{\n(.*?)^\}\n', re.M | re.S)
bodies = {}
for f in files:
    for m in impl.finditer(open(f).read()): bodies[m.group(1)] = m.group(2)
if not bodies: sys.exit('switch_inline_helpers: no se encontraron las rutinas')
h = ['#pragma once', '// generado por tools/switch_inline_helpers.py (29FH): cuerpos de las rutinas de guardar/restaurar registros, en linea']
for name in sorted(bodies, key=lambda n: (n.split('_')[2], int(n.rsplit('_', 1)[1]))):
    h.append('static inline __attribute__((always_inline)) void SWH' + name + '(PPCContext& __restrict ctx, uint8_t* base) {')
    h.append(bodies[name].rstrip('\n'))
    h.append('}')
open(os.path.join(d, 'sw_helpers_inline.h'), 'w').write('\n'.join(h) + '\n')
call = re.compile(r'^(\t+)(' + '|'.join(re.escape(n) for n in bodies) + r')\(ctx, base\);$', re.M)
n = 0
for f in files:
    t = open(f).read()
    t2, k = call.subn(lambda m: m.group(1) + 'SWH' + m.group(2) + '(ctx, base);', t)
    if k:
        t2 = t2.replace('#include "ppc_recomp_shared.h"\n', '#include "ppc_recomp_shared.h"\n#include "sw_helpers_inline.h"\n', 1)
        open(f, 'w').write(t2); n += k
print(f'   rutinas de guardar/restaurar en linea: {len(bodies)} rutinas, {n} llamadas')
