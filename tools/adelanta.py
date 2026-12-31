#!/usr/bin/env python3
"""30FT: pedir a la memoria por adelantado (prfm) dentro del codigo generado. Los sitios estan en tools/adelanta_lista.txt; la idea de
adelantar en los bucles es comun (renut mide lo mismo en consola), el codigo es propio. Uso: adelanta.py <dir del codigo generado> [lista]

Cada linea: FUNCION DIRECCION "instruccion" CLASE argumentos
  campo   EXPR o1[,o2,o3]           pide EXPR+o (campos o paso fijo)
  puntero EXPR o1[,..] [si COND]    lee p = [EXPR] y pide p+o (nodo siguiente de una lista, elemento de un vector)
  cadena  EXPR off o1[,..] [si COND] lee p = [EXPR], q = [p+off] y pide q+o
La peticion va DETRAS de esa instruccion, al final de su misma linea de C (no cambian los numeros de linea ni hay ramas nuevas: el perfil
PGO sigue valiendo). {rN} = registro del juego. Una lectura de adelanto solo se hace si la direccion esta en la zona de datos del juego (y
se cumple COND); si no, lee 0x82000000 y da 0 (nunca se sigue un valor leido de la fija). Falla si la instruccion no esta donde dice la lista. Apagado (OBLIVION_ADELANTA): todo apunta a
0x82000000 sin saltos (g_adG = mascara | fijo << 32, runtime/adelanta.cpp)."""
import os, re, sys, glob

gen = sys.argv[1]
lista = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(os.path.abspath(__file__)), 'adelanta_lista.txt')
def fallo(m): sys.exit('adelanta: ' + m)

sitios = {}
for n, l in enumerate(open(lista), 1):
    l = l.strip()
    if not l or l.startswith('#'): continue
    m = re.match(r'^([0-9A-F]{8}) ([0-9A-F]{8}) "([^"]+)" (campo|puntero|cadena) (.+)$', l)
    if not m: fallo('linea %d de la lista mal escrita: %s' % (n, l))
    f, d, ins, clase, args = m.groups()
    cond = None
    if ' si ' in args: args, cond = args.split(' si ', 1)
    args = args.split()
    if len(args) != (3 if clase == 'cadena' else 2): fallo('linea %d: numero de argumentos' % n)
    offs = [int(x, 0) for x in args[-1].split(',')]
    if not 1 <= len(offs) <= 3: fallo('linea %d: entre 1 y 3 peticiones por punto' % n)
    sitios.setdefault(f, []).append((int(d, 16), ins, clase, args[0], int(args[1], 0) if clase == 'cadena' else 0, offs, cond, n))

def texto(cuerpo, clase, expr, off, offs, cond, n):
    def reg(m):
        r = m.group(1)
        if re.search(r'PPCRegister %s\{\}' % r, cuerpo): return r + '.u32'
        if re.search(r'PPCRegister l_%s\{\}' % r, cuerpo): return 'l_%s.u32' % r
        return 'ctx.%s.u32' % r
    ex = re.sub(r'\{(r\d+)\}', reg, expr); co = re.sub(r'\{(r\d+)\}', reg, cond) if cond else None
    t = ' /*ADEL %d*/ { extern unsigned long long g_adG; const unsigned long long w_ = g_adG; const uint32_t m_ = (uint32_t)w_, d_ = (uint32_t)(w_ >> 32);' % n
    pide = lambda b: ''.join(' __builtin_prefetch(base + PPC_FOLD((((uint32_t)(%s) + %du) & m_) | d_), 0, 3);' % (b, o) for o in offs)
    def lee(v, a, c):   # lectura guardada sin ramas
        return (' const uint32_t a%s_ = (uint32_t)(%s); const uint32_t s%s_ = 0u - (uint32_t)((a%s_ - 0x40000000u < 0x80000000u) & (%s));'
                ' const uint32_t %s = PPC_LOAD_U32((((a%s_ & s%s_) | (0x82000000u & ~s%s_)) & m_) | d_) & s%s_ & m_;') % (v, a, v, v, c, v, v, v, v, v)
    if clase == 'campo': t += pide(ex)
    elif clase == 'puntero': t += lee('p', ex, '(%s) != 0' % co if co else '1') + pide('p')
    else: t += lee('p', ex, '(%s) != 0' % co if co else '1') + lee('q', 'p + %du' % off, 'p != 0') + pide('q')
    return t + ' }'

falta = dict(sitios)
nuevos = {}
for fich in sorted(glob.glob(os.path.join(gen, 'ppc_recomp.*.cpp'))):
    s = open(fich).read(); s0 = s
    for f in list(falta):
        i = s.find('PPC_FUNC_IMPL(__imp__sub_%s) {' % f)
        if i < 0: continue
        j = s.find('\n}\n', i)
        lineas = s[i:j].split('\n')
        if any('/*ADEL ' in x for x in lineas): fallo('sub_%s ya esta parcheada; regenera el codigo' % f)
        cuerpo = '\n'.join(lineas)
        # posicion de cada instruccion: una linea de comentario "// ..." por instruccion, 4 bytes cada una
        ins = [k for k, x in enumerate(lineas) if x.startswith('\t// ')]
        for k, x in enumerate(lineas):   # las etiquetas confirman la cuenta
            if x.startswith('loc_'):
                nx = sum(1 for q in ins if q < k)
                if int(x[4:12], 16) != int(f, 16) + 4 * nx: fallo('sub_%s: la cuenta de instrucciones no cuadra en %s' % (f, x))
        for d, quiero, clase, expr, off, offs, cond, n in falta[f]:
            p = (d - int(f, 16)) // 4
            if (d & 3) or p < 0 or p >= len(ins): fallo('sub_%s: %08X fuera de la funcion (linea %d de la lista)' % (f, d, n))
            hay = lineas[ins[p]][4:]
            if hay != quiero: fallo('sub_%s: en %08X hay "%s", no "%s" (linea %d de la lista)' % (f, d, hay, quiero, n))
            q = ins[p] + 1
            while q < len(lineas) and lineas[q].startswith('\t') and not lineas[q].startswith('\t// '): q += 1
            bloque = '\n'.join(lineas[ins[p] + 1:q])
            if q == ins[p] + 1 or re.search(r'\b(goto|return|switch|if)\b', bloque) or not lineas[q - 1].rstrip().endswith(';'):
                fallo('sub_%s: %08X es un salto o no tiene codigo donde colgar la peticion (linea %d de la lista)' % (f, d, n))
            lineas[q - 1] += texto(cuerpo, clase, expr, off, offs, cond, n)
        s = s[:i] + '\n'.join(lineas) + s[j:]
        del falta[f]
    if s != s0: nuevos[fich] = s
if falta: fallo('no encuentro las funciones ' + ' '.join(falta))
for f, s in nuevos.items(): open(f, 'w').write(s)
print('adelanta: %d sitios en %d funciones' % (sum(len(v) for v in sitios.values()), len(sitios)))
