#!/usr/bin/env python3
"""30AR: decide en que orden van en memoria las funciones del juego (las que mas se usan, juntas y cerca de quien las llama).

  switch_orden.py <trabajo> salida.ld perfil_juego.txt:oblivion.elf [otro_perfil:otro.elf ...]

Entradas: perfiles completos del hilo del juego hechos en la consola (OBLIVION_PERFIL=1 -> sdmc:/oblivion/perfil_juego.txt), cada uno con
el .elf de su compilacion, y las llamadas directas del codigo generado. Detras van las que GCC marca como calientes con el PGO
(.text.hot.*, lo hace switch.ld) y al final el resto. Metodo (idea "C3"/hfsort): cada funcion caliente se pega detras de quien mas la llama, sin pasar de 64 KB por grupo;
los grupos van de mas a menos densos (muestras por byte). Salida: fichero para ld --section-ordering-file.
"""
import sys, os, re, glob, bisect, subprocess, collections
work, out, profs = sys.argv[1], sys.argv[2], sys.argv[3:]
NM = '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-nm'
GRUPO = 64 << 10
IGNORA = {'82569A20', '8255CE38', '825693B0'}          # esperas activas a la GPU: van aparte, sin peso
S = collections.Counter(); size = {}
extra = collections.Counter()                          # funciones del entorno (Mat33, secciones criticas...)
for pe in profs:
    perf, elf = pe.split(':'); sy = []; base = 0
    for l in subprocess.run([NM, '-n', '-S', '--defined-only', elf], capture_output=True, text=True).stdout.splitlines():
        p = l.split()
        if p[-1] == '_start': base = int(p[0], 16)
        if len(p) == 4 and p[2] in 'tTwW': sy.append((int(p[0], 16), int(p[1], 16), p[3]))
    sy.sort(); ad = [x[0] for x in sy]; c = collections.Counter()
    for l in open(perf):
        if l[0] == '#': continue
        a, n = l.split(); a = int(a, 16) + base; i = bisect.bisect_right(ad, a) - 1
        if i < 0 or a >= sy[i][0] + sy[i][1]: continue   # fuera de una funcion conocida (llamadas al sistema en ensamblador)
        m = re.search(r'sub_(8[0-9A-F]{7})', sy[i][2])
        if m:
            size[m[1]] = sy[i][1]
            if m[1] not in IGNORA: c[m[1]] += int(n)
        else: extra[sy[i][2]] += int(n)
    T = sum(c.values())
    for k, v in c.items(): S[k] += v * 1e6 / T
    print(f'{os.path.basename(perf)}: {T} muestras en {len(c)} funciones del juego')
# tamanos con el ejecutable del ultimo perfil y funciones por fichero (en orden) + llamadas directas
for l in subprocess.run([NM, '-S', '--defined-only', profs[-1].split(':')[1]], capture_output=True, text=True).stdout.splitlines():
    p = l.split(); m = re.match(r'__imp__sub_(8[0-9A-F]{7})$', p[-1])
    if m and len(p) == 4: size[m[1]] = int(p[1], 16)
gen = os.path.join(work, 'game_sw/ppc_out_sw'); calls = {}
for f in glob.glob(gen + '/ppc_recomp.*.cpp'):
    cur = None
    for l in open(f, errors='replace'):
        if 'PPC_FUNC_IMPL(' in l:
            m = re.search(r'PPC_FUNC_IMPL\(__imp__sub_(8[0-9A-F]{7})\)', l)
            cur = m[1] if m else None; calls[cur] = collections.Counter()
        elif cur:
            for x in re.findall(r'\bsub_(8[0-9A-F]{7})\(ctx, base\)', l): calls[cur][x] += 1
# grupos
grp = {n: [n] for n in S}; gz = {n: size.get(n, 1000) for n in S}; gs = dict(S); of = {n: n for n in S}
callers = collections.defaultdict(list)
for a, cs in calls.items():
    if a in S:
        for b, k in cs.items():
            if b in S and a != b: callers[b].append((S[a] * k, a))
for n, _ in S.most_common():
    if not callers[n]: continue
    a = max(callers[n])[1]; A, B = of[a], of[n]
    if A == B or gz[A] + gz[B] > GRUPO: continue
    if gs[B] / gz[B] * 8 < gs[A] / gz[A]: continue        # no diluir un grupo muy caliente con uno tibio
    grp[A] += grp[B]; gz[A] += gz[B]; gs[A] += gs[B]
    for x in grp[B]: of[x] = A
    del grp[B]
orden = [x for g in sorted(grp, key=lambda g: -gs[g] / gz[g]) for x in grp[g]]
ent = [n for n, v in extra.most_common() if v >= 20 and not n.startswith(('svc', '__syscall'))]
with open(out, 'w') as f:
    f.write('/* Generado por tools/switch_orden.py: orden en memoria de las funciones que mas se usan. */\n.text :\n{\n  KEEP (*(.crt0))\n')
    for n in ent: f.write(f'  *(.text.hot.{n} .text.{n})\n')
    for n in orden: f.write(f'  *(.text.hot.__imp__sub_{n} .text.__imp__sub_{n} .text.hot._Z12sub_{n}R10PPCContextPh .text._Z12sub_{n}R10PPCContextPh)\n')
    f.write('}\n')
print(f'{len(ent)} del entorno, {len(orden)} con muestras ({sum(size.get(n, 0) for n in orden) >> 10} KB, {len(grp)} grupos)')
