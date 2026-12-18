#!/usr/bin/env bash
# Construye uam (compilador de shaders de deko3d) como libreria para la Switch (<trabajo>/switch/libuam.a) y la herramienta para
# el PC (<trabajo>/uam/build-host/uam), desde la fuente oficial (github devkitPro/uam, licencia zlib + Mesa MIT) con el parche
# patches/uam-dksh-memoria.patch y patches/uam-textura-sin-doble.patch (30CL).
# Necesita meson, bison, flex y python3-mako: sin permisos de administrador se pueden descargar con
#   apt-get download bison flex meson python3-mako python3-markupsafe m4 libfl2 && for d in *.deb; do dpkg -x $d ~/local/root; done
# uso: tools/build_uam_switch.sh [trabajo]
set -euo pipefail
WORK=$(readlink -f "${1:-./work}"); HERE=$(cd "$(dirname "$0")/.." && pwd)
L=$HOME/local/root
[ -d "$L/usr/bin" ] && export PATH=$L/usr/bin:$PATH PYTHONPATH=$L/usr/lib/python3/dist-packages BISON_PKGDATADIR=$L/usr/share/bison M4=$L/usr/bin/m4 LD_LIBRARY_PATH=$L/usr/lib/x86_64-linux-gnu
U=$WORK/uam; COMMIT=5a5afc2
[ -d $U ] || git clone -q https://github.com/devkitPro/uam.git $U
cd $U && git checkout -q -- . && git checkout -q $COMMIT && git apply $HERE/patches/uam-dksh-memoria.patch && git apply $HERE/patches/uam-textura-sin-doble.patch
cat > cross-switch.txt <<'X'
[binaries]
c = '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-gcc'
cpp = '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-g++'
ar = '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-gcc-ar'
[host_machine]
system = 'horizon'
cpu_family = 'aarch64'
cpu = 'cortex-a57'
endian = 'little'
[built-in options]
c_args = ['-march=armv8-a+crc+crypto', '-mtune=cortex-a57', '-mtp=soft', '-ftls-model=local-exec', '-fPIE', '-D__SWITCH__', '-D_GNU_SOURCE', '-isystem', '/opt/devkitpro/libnx/include']
cpp_args = ['-march=armv8-a+crc+crypto', '-mtune=cortex-a57', '-mtp=soft', '-ftls-model=local-exec', '-fPIE', '-D__SWITCH__', '-D_GNU_SOURCE', '-isystem', '/opt/devkitpro/libnx/include']
X
[ -d build-host ] || meson setup build-host --buildtype=release >/dev/null
ninja -C build-host >/dev/null && echo "uam para el PC: $U/build-host/uam"
[ -d build-switch ] || meson setup build-switch --cross-file cross-switch.txt --buildtype=release >/dev/null
ninja -C build-switch -k 0 >/dev/null 2>&1 || true   # el enlace del ejecutable falla (no hace falta): solo se usan los objetos
# envoltorio con las mismas opciones con que se compilo compiler_iface.cpp
python3 - "$U/build-switch" "$HERE/runtime/switch_uam_impl.cpp.in" <<'P'
import json, sys, shlex, subprocess
bd, src = sys.argv[1], sys.argv[2]
cc = json.load(open(bd + '/compile_commands.json'))
e = next(x for x in cc if x['file'].endswith('compiler_iface.cpp'))
args = shlex.split(e['command'])
o = args.index('-o'); args[o + 1] = bd + '/switch_uam_impl.o'
c = args.index('-c'); args[c + 1] = src
out = []; skip = False
for a in args:
    if skip: skip = False; continue
    if a in ('-MQ', '-MF', '-MT'): skip = True; continue
    if a == '-MD': continue
    out.append(a)
args = out
args[1:1] = ['-x', 'c++', '-I../source']
subprocess.check_call(args, cwd=e['directory'])
P
mkdir -p $WORK/switch && rm -f $WORK/switch/libuam.a
OBJS=$(find build-switch -name "*.o" ! -name "*main.cpp.o")
/opt/devkitpro/devkitA64/bin/aarch64-none-elf-gcc-ar rcs $WORK/switch/libuam.a $OBJS
# uam lleva su propia copia de parte de Mesa, que choca con la de libEGL (motor OpenGL): mientras convivan, los simbolos repetidos
# se renombran dentro de libuam.a (definiciones y referencias) con el prefijo uam_
NM=/opt/devkitpro/devkitA64/bin/aarch64-none-elf-nm; P=/opt/devkitpro/portlibs/switch/lib
comm -12 <($NM --defined-only -g $WORK/switch/libuam.a 2>/dev/null | awk 'NF==3 && $2 ~ /[TDBRVWtdbr]/ {print $3}' | sort -u) \
         <(for l in $P/libEGL.a $P/libglapi.a $P/libdrm_nouveau.a $P/libSDL2.a; do $NM --defined-only -g $l 2>/dev/null; done | awk 'NF==3 {print $3}' | sort -u) \
  | awk '{print $1" uam_"$1}' > $WORK/switch/uam_renombres.txt
/opt/devkitpro/devkitA64/bin/aarch64-none-elf-objcopy --redefine-syms=$WORK/switch/uam_renombres.txt $WORK/switch/libuam.a
echo "   simbolos renombrados (comunes con Mesa/SDL): $(wc -l < $WORK/switch/uam_renombres.txt)"
# 29DZ: tambien los nombres de los grupos COMDAT repetidos (constructores/destructores de C++, "...C5E"/"...D5Ev": no son simbolos
# definidos y no estaban en la lista). Con el mismo nombre el enlazador se quedaba con un solo grupo y tiraba el otro: Mesa perdia sus
# destructores (llamada a la direccion 0 al crear el contexto OpenGL) y uam podia acabar con piezas de la otra version.
RE=/opt/devkitpro/devkitA64/bin/aarch64-none-elf-readelf
grupos() { for f in "$@"; do $RE -gW "$f" 2>/dev/null; done | grep "COMDAT group section" | sed -E "s/.*\`\.group' \[([^]]*)\].*/\1/" | sort -u; }
comm -12 <(grupos $WORK/switch/libuam.a) <(grupos $P/libEGL.a $P/libglapi.a $P/libdrm_nouveau.a $P/libSDL2.a) | grep -v "^DW.ref" \
  | awk '{print $1" uam_"$1}' > $WORK/switch/uam_grupos.txt
/opt/devkitpro/devkitA64/bin/aarch64-none-elf-objcopy --redefine-syms=$WORK/switch/uam_grupos.txt $WORK/switch/libuam.a
echo "   grupos COMDAT renombrados: $(wc -l < $WORK/switch/uam_grupos.txt)"
echo "libreria para la Switch: $WORK/switch/libuam.a ($(echo $OBJS | wc -w) objetos, $(du -h $WORK/switch/libuam.a | cut -f1))"
