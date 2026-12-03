#!/usr/bin/env python3
"""Agrupa por funcion el perfil completo del hilo del juego (sdmc:/oblivion/perfil_juego.txt, 29FM).

  switch_perfil_completo.py perfil_juego.txt oblivion.elf [n]
"""
import sys, subprocess, bisect, collections
perf, elf = sys.argv[1], sys.argv[2]; top = int(sys.argv[3]) if len(sys.argv) > 3 else 60
nm = subprocess.run(['/opt/devkitpro/devkitA64/bin/aarch64-none-elf-nm', '-C', '--defined-only', '-n', elf], capture_output=True, text=True).stdout
syms = []
start = None
for l in nm.splitlines():
    p = l.split(' ', 2)
    if len(p) < 3 or p[1] not in 'tTwW': continue
    a = int(p[0], 16)
    if p[2] == '_start': start = a
    syms.append((a, p[2]))
syms.sort(); addrs = [a for a, _ in syms]
tot = 0; cnt = collections.Counter()
for l in open(perf):
    if l.startswith('#'): tot = int(l.split()[2]); continue
    off, c = l.split(); a = int(off, 16) + start
    i = bisect.bisect_right(addrs, a) - 1
    cnt[syms[i][1] if i >= 0 else '?'] += int(c)
print(f'muestras {tot}')
for name, c in cnt.most_common(top): print(f'{100 * c / max(tot, 1):5.2f}% {name[:110]}')
