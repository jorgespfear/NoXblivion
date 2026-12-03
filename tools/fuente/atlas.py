#!/usr/bin/env python3
"""atlas.py <salida de atlas.ps1> <runtime/config_font.h>: recorta cada letra y escribe la tabla (alfa de 4 bits)."""
import base64, sys
fonts = []
for l in open(sys.argv[1], encoding='utf-8-sig'):
    p = l.split()
    if p[0] == 'F': fonts.append((p[1], int(p[2]), int(p[3]), [])); continue
    c, adv, b = int(p[1]), int(p[2]), base64.b64decode(p[3])
    ys = [y for y in range(80) if any(b[y * 80:(y + 1) * 80])]; xs = [x for x in range(80) if any(b[x::80])]
    if not ys: fonts[-1][3].append((c, adv, 0, 0, 0, 0, b'')); continue
    x0, x1, y0, y1 = xs[0], xs[-1] + 1, ys[0], ys[-1] + 1
    fonts[-1][3].append((c, adv, x0 - 12, y0 - 8, x1 - x0, y1 - y0, b''.join(b[y * 80 + x0:y * 80 + x1] for y in range(y0, y1))))
o = ['// Generado por tools/fuente (fuente Ubuntu, licencia UFL 1.0). Letras de la ventana de configuracion, alfa de 8 bits.', '#pragma once', '#include <cstdint>',
     'struct CfgGlyph { uint16_t c; int8_t adv, x, y, w, h; uint32_t off; };', 'struct CfgFont { int px, asc, n; const CfgGlyph* g; };']
data = bytearray(); tabs = []
for k, (name, px, asc, gl) in enumerate(fonts):
    o.append(f'static const CfgGlyph kCfgG{k}[] = {{')
    row = []
    for c, adv, x, y, w, h, b in gl: row.append(f'{{{c},{adv},{x},{y},{w},{h},{len(data)}}}'); data += b
    o.append(','.join(row) + '};'); tabs.append(f'{{{px},{asc},{len(gl)},kCfgG{k}}}')
o.append('static const CfgFont kCfgFonts[] = {' + ','.join(tabs) + '};')
o.append(f'static const uint8_t kCfgPix[{len(data)}] = {{')
for i in range(0, len(data), 64): o.append(','.join(map(str, data[i:i + 64])) + ',')
o.append('};')
open(sys.argv[2], 'w').write('\n'.join(o) + '\n'); print(len(data), [len(f[3]) for f in fonts])
