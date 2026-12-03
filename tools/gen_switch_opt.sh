#!/usr/bin/env bash
# Genera el codigo del juego SOLO para la Switch con opciones de XenonRecomp que aceleran el codigo generado (registros de
# condicion, contador, XER y reserva como variables locales de cada funcion, como hace NXOblivion para este juego). El PC sigue
# con work/game/ppc_out. Resultado: <trabajo>/game_sw/ppc_out_opt (build_switch.sh lo usa si existe).
#   tools/gen_switch_opt.sh [trabajo]      (necesita work/game/default.xex y XenonRecomp ya construido por build_host.sh)
set -euo pipefail
WORK=$(readlink -f "${1:-./work}")
HERE=$(cd "$(dirname "$0")/.." && pwd)
R="$WORK/XenonRecomp"
mkdir -p "$WORK/game_sw" && cd "$WORK/game_sw"
# 29FU: SWITCH_NV=1 -> dos pasadas: (1) sin non_volatile_as_local, para analizar que funciones no pueden tener los registros no volatiles
# como variables locales (tools/switch_nv_exclude.py); (2) con la opcion y esa lista (las excluidas siguen con el contexto)
if [ "${SWITCH_NV:-0}" = 1 ] && [ -z "${NV_PASS:-}" ]; then
    NV_PASS=1 bash "$HERE/tools/gen_switch_opt.sh" "$WORK"
    python3 "$HERE/tools/switch_nv_exclude.py" "$WORK/game_sw/ppc_out_opt" "$WORK/game_sw/nv_exclude.txt" --temporales "$WORK/game_sw/na_exclude.txt"
    NV_PASS=2 bash "$HERE/tools/gen_switch_opt.sh" "$WORK"
    exit 0
fi
cp "$WORK/game/default.xex" default.xex
cp "$HERE/config/switch_tables_fixed.toml" .
# misma configuracion que el PC, con otra carpeta de salida y las opciones
python3 - "$HERE/config/oblivion.toml" oblivion_sw.toml <<'P'
import sys
s = open(sys.argv[1]).read()
s = s.replace('out_directory_path = "ppc_out"', 'out_directory_path = "ppc_out_opt"', 1)
opts = '\ncr_as_local = true\nctr_as_local = true\nxer_as_local = true\nreserved_as_local = true\n'
# 29EY: r14-r31, f14-f31 y v14-v31 como variables locales (sin las rutinas __save*/__rest* ni el trafico por la pila del invitado).
# Direcciones de las rutinas de coma flotante y vectoriales (buscadas en el codigo: stfd f14,-144(r12) / li r11,-288; stvx ...) y de
# setjmp/longjmp (las de NXOblivion). v64-v127 siguen en el contexto (non_volatile_keep_vmx128, parche nuestro de XenonRecomp):
# sub_8271F3D0 y sub_827551D0 leen v123-v126 sin escribirlos (NXOblivion).
import os
NV = os.environ.get('NV_PASS') == '2'   # 29FU: segunda pasada con non_volatile_as_local y la lista de funciones excluidas
if NV: opts += 'non_volatile_as_local = true\nnon_volatile_keep_vmx128 = true\nnon_volatile_exclude_file = "nv_exclude.txt"\n'
# 29FV: temporales (r0/r2/r11/r12/f0/v32-v63) como locales con su lista, y sin guardar LR en cada llamada (nada lo usa: ver README)
if NV and os.environ.get('SWITCH_NA', '1') == '1': opts += 'non_argument_as_local = true\nnon_argument_exclude_file = "na_exclude.txt"\nskip_lr = true\n'
opts += 'savefpr_14_address = 0x828CEAD0\nrestfpr_14_address = 0x828CEB1C\n'
opts += 'savevmx_14_address = 0x828CF2D0\nsavevmx_64_address = 0x828CF364\nrestvmx_14_address = 0x828CF568\nrestvmx_64_address = 0x828CF5FC\n'
opts += 'setjmp_address = 0x828CF200\nlongjmp_address = 0x828CEE20\n'
i = s.index('[main]') + len('[main]')
s = s[:i] + opts + s[i:]
open(sys.argv[2], 'w').write(s)
P
rm -rf ppc_out_opt && mkdir ppc_out_opt
"$R/out/XenonRecomp/XenonRecomp" oblivion_sw.toml "$R/XenonUtils/ppc_context.h" 2>&1 | tr '\r' '\n' | grep -v 'Recompiling functions' > recomp.log || true
sed -i -E 's/switch \((ctx\.)?(r[0-9]+)\.u64\)/switch (\1\2.u32)/' ppc_out_opt/ppc_recomp.*.cpp   # (29EY: tambien con registros locales)
echo "   switch de 32 bits: $(grep -cE 'switch \((ctx\.)?r[0-9]+\.u32\)' ppc_out_opt/ppc_recomp.*.cpp | awk -F: '{s+=$2} END {print s}')"
# 29EY: con non_volatile_keep_vmx128, v64-v127 siguen siendo miembros del contexto (XenonRecomp los quita con non_volatile_as_local)
python3 - ppc_out_opt <<'P2'
import sys, os
d = sys.argv[1]
c = os.path.join(d, 'ppc_context.h'); s = open(c).read()
# 29FU: con la lista de excluidas, esas funciones usan ctx.r14-r31/f14-f31/v14-v31: el contexto conserva todos los miembros
if '#define PPC_CONFIG_NON_VOLATILE_AS_LOCAL' in open(os.path.join(d, 'ppc_config.h')).read():
    s = s.replace('#ifndef PPC_CONFIG_NON_VOLATILE_AS_LOCAL', '#if 1   /* 29FU: miembros no volatiles siempre en el contexto */')
    s = s.replace('#ifndef PPC_CONFIG_NON_ARGUMENT_AS_LOCAL', '#if 1   /* 29FV: temporales siempre en el contexto (funciones excluidas) */')
    s = s.replace('#ifndef PPC_CONFIG_SKIP_LR', '#if 1   /* 29FV: lr sigue en el contexto (el runtime lo usa en informes; el juego ya no lo escribe) */'); open(c, 'w').write(s)
    print('   registros no volatiles en el contexto (para las funciones excluidas): si')
a = '#ifndef PPC_CONFIG_NON_VOLATILE_AS_LOCAL\n    PPCVRegister v64;'
if a in s:
    s = s.replace(a, '#if !defined(PPC_CONFIG_NON_VOLATILE_AS_LOCAL) || defined(PPC_CONFIG_KEEP_VMX128)\n    PPCVRegister v64;'); open(c, 'w').write(s)
    k = os.path.join(d, 'ppc_config.h'); t = open(k).read()
    if 'PPC_CONFIG_KEEP_VMX128' not in t: t = t.replace('#define PPC_CONFIG_NON_VOLATILE_AS_LOCAL', '#define PPC_CONFIG_NON_VOLATILE_AS_LOCAL\n#define PPC_CONFIG_KEEP_VMX128'); open(k, 'w').write(t)
    print('   v64-v127 en el contexto: si')
else: print('   AVISO: no se encontro el bloque de v64 en ppc_context.h')
P2
# 29FU: solo para probar este codigo en el PC (rama x86 de la cabecera): excepciones de coma flotante siempre enmascaradas (el juego
# activa las del FPSCR y en x86 eso daba SIGFPE; en la Switch no afecta)
sed -i 's/simde_mm_setcsr(csr);/simde_mm_setcsr(csr | 0x1F80);/' ppc_out_opt/ppc_context.h
python3 "$HERE/tools/switch_inline_helpers.py" ppc_out_opt   # 29FH
echo "   VMX128 vupkd3d128 sustituidos: $(python3 "$HERE/tools/fixvmx.py" ppc_out_opt)"
echo "   direcciones 0xC0 -> 0xA0 (29GT, deben ser 19 addis, 34 subf y 1 add): $(python3 "$HERE/tools/alias_a0.py" ppc_out_opt)"
python3 "$HERE/tools/switch_inline_leaves.py" ppc_out_opt "$HERE/runtime"   # 29FN (despues de fixvmx: copia los cuerpos ya corregidos)
echo "   ficheros: $(ls ppc_out_opt/ppc_recomp.*.cpp | wc -l); instrucciones sin traducir: $(grep -c Unrecognized recomp.log || true)"
