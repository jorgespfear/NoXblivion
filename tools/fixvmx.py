#!/usr/bin/env python3
# XenonRecomp deja `__builtin_debugtrap();` en las instrucciones VMX128 que no sabe traducir.
# Aquí se sustituyen por llamadas a funciones del runtime (runtime/vmx.cpp). Uso: fixvmx.py ppc_out
import glob, re, sys
d = sys.argv[1]
pat = re.compile(r'(//\s*vupkd3d128\s+v(\d+),v(\d+),(\d+)\s*\n)(\s*)__builtin_debugtrap\(\);')
total = 0
for f in sorted(glob.glob(d + '/ppc_recomp.*.cpp')):
    s = open(f).read()
    if 'vupkd3d128' not in s:
        continue
    def rep(m):
        return (m.group(1) + m.group(5) + 'VmxUnpackD3D(ctx.v%s.u8, ctx.v%s.u8, %s);' % (m.group(2), m.group(3), m.group(4)))
    s2, n = pat.subn(rep, s)
    if n:
        # declaración con enlace C (los __imp__sub_* del recompilado son extern "C")
        s2 = '#include <cstdint>\nextern "C" void VmxUnpackD3D(uint8_t*, const uint8_t*, unsigned);\n' + s2
        open(f, 'w').write(s2)
        total += n
print(total)
