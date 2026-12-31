#!/usr/bin/env python3
"""30GE: las dos lecturas del juego del bit "oculto" de los brazos en primera persona pasan por EscBrazosLee
(runtime/escalon_brazos.cpp), que con el pintor pintando da el bit de antes de pintar.
  brazos.py <dir del codigo generado>
"""
import sys, os, glob, re
gen = sys.argv[1]
falta = {'8219C8B0', '8242E6A0'}
pat = re.compile(r'(\t// lhz r5,256\(r6\)\n\t(?:ctx\.|l_)r5\.u64 = )(PPC_LOAD_U16\(((?:ctx\.|l_)r6\.u32) \+ 256\));\n')
nuevo = lambda m: '%sEscBrazosLee(%s + 256, %s);\n' % (m[1], m[3], m[2])
nuevos = {}
for f in sorted(glob.glob(os.path.join(gen, 'ppc_recomp.*.cpp'))):
    s = open(f).read(); s0 = s
    for d in list(falta):
        i = s.find('PPC_FUNC_IMPL(__imp__sub_%s)' % d)
        if i < 0: continue
        j = s.find('\n}', i)
        c = s[i:j]
        if 'EscBrazosLee' not in c:
            c, n = pat.subn(nuevo, c)
            if n != 1: sys.exit('brazos: en sub_%s hay %d lecturas, se esperaba 1' % (d, n))
            s = s[:i] + c + s[j:]
        falta.discard(d)
    if s != s0:
        if 'extern "C" uint32_t EscBrazosLee' not in s:
            s, n = re.subn(r'(#include "ppc_recomp_shared.h"\n)', r'\1extern "C" uint32_t EscBrazosLee(uint32_t, uint32_t);\n', s, count=1)
            if n != 1: sys.exit('brazos: no encuentro el include en %s' % f)
        nuevos[f] = s
if falta: sys.exit('brazos: no encuentro %s' % ', '.join(sorted(falta)))
for f, s in nuevos.items(): open(f, 'w').write(s)
print('brazos: %d ficheros' % len(nuevos))
