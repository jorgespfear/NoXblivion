#!/usr/bin/env python3
"""30FC (solo medida): sub_82795A98 limpia el cursor de dibujo (-15048 = -1, -15020 = 0, globales 82AFC538/82AFC554). Si lo llama el
juego con el pintor ocupado, el pintor se queda con el cursor a cero a mitad de dibujo: esas dos escrituras se saltan en ese caso
(runtime/escalon.cpp, NoxCursorLibre). El resto de la funcion no cambia.  cursor.py <dir del codigo generado>"""
import sys, os, glob, re
gen = sys.argv[1]
for f in sorted(glob.glob(os.path.join(gen, 'ppc_recomp.*.cpp'))):
    s = open(f).read()
    i = s.find('PPC_FUNC_IMPL(__imp__sub_82795A98)')
    if i < 0: continue
    j = s.find('\n}\n', i); cuerpo = s[i:j]
    if 'NoxCursorLibre' in cuerpo: print('cursor: ya estaba'); sys.exit(0)
    for com in (r'// stw r11,-15048\(r10\)', r'// stw r11,-15020\(r10\)'):
        cuerpo, n = re.subn(r'(\t' + com + r'\n)(\t[^\n]*;\n)',
                            lambda m: m[1] + '\t{ extern int NoxCursorLibre(); if (NoxCursorLibre()) {\n' + m[2] + '\t} }\n', cuerpo)
        if n != 1: sys.exit('cursor: no encaja %s en 82795A98 (%d veces)' % (com, n))
    open(f, 'w').write(s[:i] + cuerpo + s[j:])
    print('cursor: 82795A98 puesto'); sys.exit(0)
sys.exit('cursor: no esta sub_82795A98')
