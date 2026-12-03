#!/usr/bin/env python3
"""Funciones que leen registros no volatiles de quien las llama, con non_volatile_as_local (29EZ/29FA).

Con r14-r31/f14-f31/v14-v31 como variables locales, una funcion que LEE uno de esos registros antes de escribirlo espera el valor
de la funcion que la llama. Pasa con los "funclets" de __finally/__except (p. ej. sub_828E86FC lee r21, sub_828D3948 lee r30) y con
los trozos de funciones grandes que se separaron en la configuracion (lista [[main.functions]]: siguen el trabajo de su padre).
Para cada una:
  - los registros que lee antes de escribir pasan a ser referencias a los del contexto (ctx.rN);
  - en cada llamada directa, quien llama copia esos registros al contexto antes y los recoge despues.
Las llamadas indirectas (punteros, despachador de excepciones) verian valores viejos: no se dan en esos casos salvo al desenrollar
errores. Tambien devuelve al contexto los miembros r14-r31, f14-f31 y v14-v31 (ppc_context.h).

  switch_funclets.py <dir_ppc_out>
"""
import sys, os, re, glob

d = sys.argv[1]
NV = r'(?:r|f|v)(?:1[4-9]|2\d|3[01])'
decl_re = re.compile(r'^\t(PPCRegister|PPCVRegister) (' + NV + r')\{\};$', re.M)
func_re = re.compile(r'^PPC_FUNC_IMPL\(__imp__(\w+)\) \{$', re.M)
call_re = re.compile(r'^(\t+)(?:__imp__)?(\w+)\(ctx, base\);$', re.M)

c = os.path.join(d, 'ppc_context.h'); s = open(c).read()
for first in ('PPCRegister r14;', 'PPCRegister f14;', 'PPCVRegister v14;'):
    s = s.replace('#ifndef PPC_CONFIG_NON_VOLATILE_AS_LOCAL\n    ' + first, '#if !defined(PPC_CONFIG_NON_VOLATILE_AS_LOCAL) || defined(PPC_CONFIG_KEEP_VMX128)\n    ' + first)
open(c, 'w').write(s)

files = sorted(glob.glob(os.path.join(d, 'ppc_recomp.*.cpp')))
def split(text):
    pos = [(m.start(), m.group(1)) for m in func_re.finditer(text)]
    out = [(None, text[:pos[0][0]] if pos else text)]
    for i, (p, name) in enumerate(pos):
        out.append((name, text[p:pos[i + 1][0] if i + 1 < len(pos) else len(text)]))
    return out

def reads_first(body, regs):
    lines = [l for l in body.split('\n') if not l.lstrip().startswith('//') and not re.match(r'^\t(?:PPCRegister|PPCVRegister)', l)]
    bad = []
    for r in regs:
        pat = re.compile(r'\b' + r + r'\b')
        for l in lines:
            if not pat.search(l): continue
            if re.match(r'^\tPPC_STORE_U(?:64|32)\(ctx\.r1\.u32 \+ -\d+, ' + r + r'\.u(?:64|32)\);', l): continue   # guardado del prologo
            if re.match(r'^\t+' + r + r'\.\w+ = ', l) and not pat.search(l.split('=', 1)[1]): break                    # escritura
            if re.match(r'^\t+simde_mm_store_si128\(\(simde__m128i\*\)' + r + r'\.', l): break
            bad.append(r); break
    return bad

# 29FB: registros que la funcion guarda (y por tanto puede usar libremente): copias del prologo (std/stfd a la pila) y las llamadas
# ya eliminadas a __savegprlr_N / __savefpr_N / __savevmx_N (queda su comentario "// bl 0x...": la direccion dice desde que N)
SAVE_GPR, SAVE_FPR, SAVE_VMX = 0x828CE4B0, 0x828CEAD0, 0x828CF2D0
def saved_set(body):
    sv = set(m.group(1) for m in re.finditer(r'^\tPPC_STORE_U(?:64|32)\(ctx\.r1\.u32 \+ -\d+, (' + NV + r')\.u(?:64|32)\);', body, re.M))
    for m in re.finditer(r'// bl 0x([0-9a-f]+)', body):
        a = int(m.group(1), 16)
        if SAVE_GPR <= a < SAVE_GPR + 18 * 4: sv |= {'r%d' % i for i in range(14 + (a - SAVE_GPR) // 4, 32)}
        elif SAVE_FPR <= a < SAVE_FPR + 18 * 4: sv |= {'f%d' % i for i in range(14 + (a - SAVE_FPR) // 4, 32)}
        elif SAVE_VMX <= a < SAVE_VMX + 18 * 8: sv |= {'v%d' % i for i in range(14 + (a - SAVE_VMX) // 8, 32)}
    return sv
def written(body, regs):
    w = set()
    for r in regs:
        if re.search(r'^\t+' + r + r'\.\w+ = ', body, re.M) or re.search(r'^\t+simde_mm_store_si128\(\(simde__m128i\*\)' + r + r'\.', body, re.M): w.add(r)
    return w

need = {}
for f in files:
    for name, body in split(open(f).read()):
        if not name or name.startswith('__save') or name.startswith('__rest'): continue
        regs = [m.group(2) for m in decl_re.finditer(body)]
        b = set(reads_first(body, regs))
        b |= written(body, regs) - saved_set(body)   # 29FB: los escribe sin guardarlos: son del padre (trozos de funcion)
        if b: need[name] = sorted(b)

nf = nc = 0
for f in files:
    parts = split(open(f).read()); changed = False
    for i, (name, body) in enumerate(parts):
        if not name: continue
        nb = body
        if name in need:
            R = set(need[name])
            nb = decl_re.sub(lambda m: ('\t' + m.group(1) + '& ' + m.group(2) + ' = ctx.' + m.group(2) + ';') if m.group(2) in R else m.group(0), nb); nf += 1
        mine = {m.group(2) for m in decl_re.finditer(nb)}   # locales propios (no referencias)
        def ins(m):
            global nc
            callee = m.group(2)
            if callee not in need: return m.group(0)
            regs = [r for r in need[callee] if r in mine]
            if not regs: return m.group(0)
            nc += 1; ind = m.group(1)
            return ''.join(ind + 'ctx.' + r + ' = ' + r + ';\n' for r in regs) + m.group(0) + '\n' + ''.join(ind + r + ' = ctx.' + r + ';\n' for r in regs).rstrip('\n')
        nb = call_re.sub(ins, nb)
        if nb != body: parts[i] = (name, nb); changed = True
    if changed: open(f, 'w').write(''.join(b for _, b in parts))
print(f'   funciones que leen registros de su padre: {len(need)} (pasadas al contexto: {nf}); llamadas con copia: {nc}')
