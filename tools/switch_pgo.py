#!/usr/bin/env python3
"""29GK: separa sdmc:/oblivion/pgo.bin (compilacion PGO=gen) en los .gcda que usa PGO=use.

  switch_pgo.py <trabajo>/switch/pgo  pgo.bin [otro_pgo.bin ...]   (varias medidas de LA MISMA compilacion se suman)

Anade a cada .gcda el resumen (sum_max comun a todos), sin el que GCC no sabe que codigo es caliente.
"""
import struct, sys, os, hashlib
out, files = sys.argv[1], sys.argv[2:]
os.makedirs(out, exist_ok=True)
MAG, FN, CNT, SUM = 0x67636461, 0x01000000, 0x01a10000, 0xa1000000
def parse(b):
    w = struct.unpack('<%dI' % (len(b) // 4), b)
    assert w[0] == MAG, hex(w[0])
    recs = []; i = 4
    while i < len(w) and w[i]:
        tag = w[i]; ln = struct.unpack('<i', struct.pack('<I', w[i + 1]))[0]; i += 2
        n = max(ln, 0) // 4                    # desde GCC 12 la longitud va en bytes; negativa = contadores todos a cero
        recs.append([tag, ln, list(w[i:i + n])]); i += n
    return w[:4], recs
total = {}
for fn in files:
    b = open(fn, 'rb').read(); i = 0
    while i < len(b):
        a, n = struct.unpack_from('<II', b, i); i += 8
        name = os.path.basename(b[i:i + a].decode()); i += a
        h, r = parse(b[i:i + n]); i += n
        if name in total:
            h0, r0 = total[name]; assert h0 == h and len(r0) == len(r), name
            for x, y in zip(r0, r):
                assert x[0] == y[0]
                if x[0] != CNT: assert x[2] == y[2]; continue
                if y[1] < 0: continue
                if x[1] < 0: x[1], x[2] = y[1], y[2]; continue
                for k in range(0, len(x[2]), 2):
                    v = x[2][k] + (x[2][k + 1] << 32) + y[2][k] + (y[2][k + 1] << 32)
                    x[2][k], x[2][k + 1] = v & 0xffffffff, v >> 32
        else: total[name] = (h, r)
smax = 0; nf = 0; nrun = 0
for h, r in total.values():
    for tag, ln, d in r:
        if tag == FN: nf += 1
        if tag == CNT and ln > 0:
            m = max(d[k] + (d[k + 1] << 32) for k in range(0, len(d), 2)); smax = max(smax, m); nrun += m > 0
# El arranque y las cargas tienen bucles con miles de millones de vueltas: con el maximo real, GCC (umbral = maximo/10000) daba por frio
# casi todo lo de la partida. Umbral fijo: UMBRAL ejecuciones (entorno; 2000 ~ 0,2 por fotograma en 10 min).
smax = int(os.environ.get('UMBRAL', '2000')) * 10000
dig = hashlib.md5()
for name, (h, r) in sorted(total.items()):
    o = list(h) + [SUM, 8, len(files), smax]
    for tag, ln, d in r:
        if tag == SUM: continue
        o += [tag, ln & 0xffffffff] + d
    data = struct.pack('<%dI' % (len(o) + 1), *o, 0); dig.update(data)
    open(os.path.join(out, name), 'wb').write(data)
open(os.path.join(out, 'listo'), 'w').write(dig.hexdigest() + '\n')
print(f'{len(total)} ficheros, {nf} funciones con registro, {nrun} con alguna ejecucion, maximo {smax}')
