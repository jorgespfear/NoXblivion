#!/usr/bin/env python3
"""Traduce las lineas [perfil] del registro de la Switch (OBLIVION_PERFIL=1) a funciones y porcentajes.

  python3 tools/switch_perfil.py <log.txt> [oblivion.elf] [-n lineas]

Usa el ULTIMO bloque de cada hilo (pc y lr) del registro. El .elf debe ser el de la misma compilacion que el .nro probado.
"""
import re, subprocess, sys, collections

args = [a for a in sys.argv[1:] if not a.startswith('-')]
nlines = 25
for a in sys.argv[1:]:
    if a.startswith('-n'): nlines = int(a[2:])
log = args[0]
elf = args[1] if len(args) > 1 else 'work/switch/oblivion.elf'
A2L = '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-addr2line'

last = {}
for line in open(log, 'rb').read().decode('utf-8', 'replace').splitlines():
    m = re.search(r'\[perfil\] (\S+) (pc|lr|pila) muestras=(\d+) fallos=(\d+) \|(.*)', line)
    if not m: continue
    th, kind, total, fails, rest = m.group(1), m.group(2), int(m.group(3)), int(m.group(4)), m.group(5)
    pairs = [(int(a, 16), int(c)) for a, c in re.findall(r'([0-9a-f]+):(\d+)', rest)]
    if '-suma' in sys.argv and (th, kind) in last:   # suma de todos los bloques del fichero
        t0, f0, p0 = last[(th, kind)]; acc = collections.Counter(dict(p0))
        for a, c in pairs: acc[a] += c
        last[(th, kind)] = (t0 + total, f0 + fails, list(acc.items()))
    else:
        last[(th, kind)] = (total, fails, pairs)

addrs = sorted({a for v in last.values() for a, _ in v[2] if a})
names = {}
if addrs:
    out = subprocess.run([A2L, '-f', '-C', '-e', elf], input='\n'.join(hex(a) for a in addrs), capture_output=True, text=True).stdout.splitlines()
    for i, a in enumerate(addrs):
        fn = out[2 * i] if 2 * i < len(out) else '?'
        m = re.match(r'((?:\(anonymous namespace\)::)*[^(]*)', fn); fn = (m.group(1) if m else fn).replace('(anonymous namespace)::', '')   # sin argumentos
        names[a] = fn[:90]

for (th, kind), (total, fails, pairs) in sorted(last.items()):
    agg = collections.Counter()
    for a, c in pairs: agg[names.get(a, '?') if a else '(fuera del ejecutable: sistema/driver)'] += c
    shown = sum(c for _, c in pairs)
    print(f"== hilo {th}, {'funcion donde estaba' if kind == 'pc' else 'quien la llamo (lr)' if kind == 'lr' else 'en la pila (tiempo inclusivo aprox.)'}: {total} muestras ({fails} fallidas); las 48 direcciones mas frecuentes suman {100 * shown / max(total, 1):.0f}%")
    for fn, c in agg.most_common(nlines):
        print(f"  {100 * c / max(total, 1):5.1f}%  {fn}")
