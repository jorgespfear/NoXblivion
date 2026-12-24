#!/usr/bin/env python3
"""30DH: personajes lejanos a media velocidad (idea comun en otros ports; codigo propio). Lo decide runtime/debug_hooks.cpp
(NoxMitadFot/NoxMitadAntes/NoxMitadDespues, OBLIVION_MITAD = distancia, 0 = apagado). En sub_82430550 = ProcessLists::UpdateHighList:
  - al empezar (tras guardar el puntero a appTimer en 80(r1)): NoxMitadFot = un fotograma mas;
  - en loc_8243076C, antes de la llamada a Actor::Process (vtable +448): NoxMitadAntes(actor r31, es actor r30, jugador, distancia f31)
    -> <0 = saltar (como el salto propio del juego: sin seguidores, r29 = 0);
  - despues de esa llamada: NoxMitadDespues (devuelve el tiempo del fotograma si se habia multiplicado).
  mitad.py <dir del codigo generado>
"""
import sys, os, glob
gen = sys.argv[1]
A1 = '\t// stw r9,80(r1)\n\tPPC_STORE_U32_S(ctx.r1.u32 + 80, ctx.r9.u32);\n'
N1 = A1 + '\t{ extern void NoxMitadFot(uint8_t*); NoxMitadFot(base); }\n'
A2 = 'loc_8243076C:\n'
N2 = A2 + ('\t{ extern int NoxMitadAntes(uint32_t, uint32_t, uint32_t, double, uint8_t*);\n'
           '\t  if (NoxMitadAntes(r31.u32, r30.u32, PPC_LOAD_U32(r23.u32 + 20800), f31.f64, base) < 0) { r29.u64 = r22.u64; goto loc_82430784; } }\n')
A3 = '\tPPC_CALL_INDIRECT_FUNC(ctr.u32);\nloc_82430784:\n'
N3 = '\tPPC_CALL_INDIRECT_FUNC(ctr.u32);\n\t{ extern void NoxMitadDespues(uint8_t*); NoxMitadDespues(base); }\nloc_82430784:\n'
# animacion: sub_822130A8 = TESObjectCELL::RunAnimations, justo antes y despues de UpdateAnimation (vtable +352); solo personajes
B1 = '\t// beq cr6,0x82213138\n\tif (cr6.eq) goto loc_82213138;\nloc_82213124:\n'
M1 = ('\t// beq cr6,0x82213138\n\tif (cr6.eq) goto loc_82213138;\n'
      '\t{ extern int NoxMitadAnim(uint32_t, uint8_t*); if (NoxMitadAnim(r31.u32, base) < 0) goto loc_82213138; }\nloc_82213124:\n')
B2 = '\tPPC_CALL_INDIRECT_FUNC(ctr.u32);\nloc_82213138:\n'
M2 = '\tPPC_CALL_INDIRECT_FUNC(ctr.u32);\n\t{ extern void NoxMitadDespues(uint8_t*); NoxMitadDespues(base); }\nloc_82213138:\n'
falta = {'82430550': ((A1, N1), (A2, N2), (A3, N3)), '822130A8': ((B1, M1), (B2, M2))}
nuevos = {}   # se escribe al final, solo si todo ha encajado
for f in sorted(glob.glob(os.path.join(gen, 'ppc_recomp.*.cpp'))):
    s = open(f).read(); s0 = s
    for d in list(falta):
        i = s.find('PPC_FUNC_IMPL(__imp__sub_%s)' % d)
        if i < 0: continue
        j = s.find('\n}', i)
        c = s[i:j]
        puestas = sum(n in c for a, n in falta[d])
        if puestas not in (0, len(falta[d])) or (not puestas and 'NoxMitad' in c): sys.exit('mitad: sub_%s esta a medio parchear; regenera el codigo' % d)
        if not puestas:
            for a, n in falta[d]:
                if c.count(a) != 1: sys.exit('mitad: no encuentro (o no es unico) en sub_%s: %s' % (d, a.strip()[:60]))
                c = c.replace(a, n, 1)
            s = s[:i] + c + s[j:]
        del falta[d]
    if s != s0: nuevos[f] = s
if falta: sys.exit('mitad: no encuentro ' + ' '.join(falta))
for f, s in nuevos.items(): open(f, 'w').write(s)
print('mitad: 822130A8 y 82430550 puestos')
