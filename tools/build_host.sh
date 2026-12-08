#!/usr/bin/env bash
# Reproduce TODO el proceso en un PC con Linux (o WSL): recompila tu default.xex y construye un
# ejecutable de PRUEBA para x86-64 que arranca el juego hasta donde llega la capa del sistema.
#
# Uso:   tools/build_host.sh /ruta/a/default.xex [directorio_de_trabajo]
# Prueba: OBLIVION_GAME_DIR=/ruta/al/contenido/del/disco1 OBLIVION_TRACE=1 <trabajo>/oblivion_port default.xex
#
# Requisitos: git, cmake, ninja, clang (>= 15), python3. Unos 4 GB de RAM y 20-40 min de compilación.
set -euo pipefail

XEX=$(readlink -f "${1:?uso: build_host.sh default.xex [trabajo]}")
WORK=$(mkdir -p "${2:-./work}" && readlink -f "${2:-./work}")
HERE=$(cd "$(dirname "$0")/.." && pwd)
JOBS=${JOBS:-$(nproc)}
OPT=${OPT:--O2 -march=x86-64-v2}          # código del juego: -O2 (22AL; antes -O0, mucho más lento al jugar). OPT=-O0 compila algo más rápido  # 23BJ: -march=x86-64-v2 (SSSE3/SSE4: SIMDe deja de emular por software las instrucciones vectoriales; sin FMA)

EXPECTED_SHA1=ba3a9b78c9d1e481f5b97a8e52891ac2e750b2bf
GOT_SHA1=$(sha1sum "$XEX" | cut -d' ' -f1)
if [ "$GOT_SHA1" != "$EXPECTED_SHA1" ] && [ "$GOT_SHA1" != d21b72a3d112f014567a693441c406c8fe851855 ]; then   # (la GOTY USA: mismo codigo)
  echo "AVISO: este default.xex no es el analizado (sha1 $GOT_SHA1)."
  echo "       La configuración de config/ es específica de esa versión; con otra habrá que"
  echo "       regenerarla (ver README, apartado 'Otra versión del ejecutable')."
  [ "${FORCE:-0}" = 1 ] || exit 1
fi

cd "$WORK"
rm -f "$WORK/oblivion_port"   # que nunca se ejecute un binario viejo si esta compilación falla
echo "== 1/4  XenonRecomp (con el parche)"
XENONRECOMP_COMMIT=ddd128bcca99fe8bfbb99bea583c972351fa6ace   # versión con la que se hizo el análisis; el parche está hecho sobre ella
if [ ! -d XenonRecomp ]; then git clone https://github.com/hedge-dev/XenonRecomp; fi
( cd XenonRecomp
  git checkout -q "$XENONRECOMP_COMMIT" && git submodule update --init --recursive -q
  for p in oblivion vmx128-keep nv-exclude; do   # (en este orden; si ya estan puestos no se repiten)
    git apply --check "$HERE/patches/xenonrecomp-$p.patch" 2>/dev/null && git apply "$HERE/patches/xenonrecomp-$p.patch" || true
  done
  cmake -S . -B out -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ >/dev/null
  cmake --build out -j"$JOBS" >/dev/null )
R="$WORK/XenonRecomp"

echo "== 2/4  Recompilación del ejecutable"
mkdir -p game && cd game
cp "$XEX" default.xex
cp "$HERE/config/oblivion.toml" "$HERE/config/switch_tables_fixed.toml" .
rm -rf ppc_out && mkdir ppc_out
"$R/out/XenonRecomp/XenonRecomp" oblivion.toml "$R/XenonUtils/ppc_context.h" 2>&1 | tr '\r' '\n' | grep -v 'Recompiling functions' > recomp.log || true
# Las tablas de saltos del juego se protegen con una comparación de 32 bits (cmplwi) pero XenonRecomp genera
# `switch (rN.u64)`: si la mitad alta del registro tiene basura el salto se sale de la tabla y se cuelga.
# Se cambia a 32 bits (igual que la comparación del juego).
sed -i -E 's/switch \(ctx\.(r[0-9]+)\.u64\)/switch (ctx.\1.u32)/' ppc_out/ppc_recomp.*.cpp
echo "   switch de 32 bits: $(grep -c 'switch (ctx\.r[0-9]*\.u32)' ppc_out/ppc_recomp.*.cpp | awk -F: '{s+=$2} END {print s}')"
echo "   VMX128 vupkd3d128 sustituidos: $(python3 "$HERE/tools/fixvmx.py" ppc_out)"
echo "   direcciones 0xC0 -> 0xA0 (29GT, deben ser 19 addis, 34 subf y 1 add): $(python3 "$HERE/tools/alias_a0.py" ppc_out)"
echo "   paradas (__builtin_debugtrap) que quedan, por instrucción:"
grep -h -B1 '__builtin_debugtrap' ppc_out/ppc_recomp.*.cpp | grep '^ *//' | sed -E 's#^ *// *([a-z0-9_.]+).*#\1#' | sort | uniq -c | sort -rn | head -n 15 | sed 's/^/      /' || true
echo "   instrucciones sin traducir: $(grep -c Unrecognized recomp.log || true)"
echo "   errores de tablas de saltos: $(grep -c 'jump outside' recomp.log || true)"

if [ "${SOLO_SWITCH:-0}" = 1 ]; then echo "   (SOLO_SWITCH=1: no se compila la version de PC)"; exit 0; fi   # 29GX: el instalador solo necesita el codigo generado
echo "== 3/4  Compilación ($JOBS procesos)"
mkdir -p obj
INC="-I$HERE/runtime -Ippc_out -I$R/XenonUtils -I$R/thirdparty/simde"
# Compilación incremental: solo se recompilan los ficheros generados cuyo contenido cambió
# (o si cambió el nivel de optimización). Así un cambio solo en runtime/ tarda un par de minutos.
( cd ppc_out
  for f in ppc_recomp.*.cpp ppc_func_mapping.cpp; do
    h="$(md5sum "$f" | cut -d' ' -f1)-$OPT"
    if [ -f "../obj/$f.o" ] && [ -f "../obj/$f.hash" ] && [ "$(cat ../obj/$f.hash)" = "$h" ]; then continue; fi
    echo "$f"
  done ) > todo.txt
echo "   ficheros a compilar: $(wc -l < todo.txt) (el resto no cambió)"
xargs -P"$JOBS" -I@ sh -c "clang++ -std=c++20 $OPT -c ppc_out/@ -o obj/@.o $INC && echo \"\$(md5sum ppc_out/@ | cut -d' ' -f1)-$OPT\" > obj/@.hash" < todo.txt
ls "$HERE"/runtime/*.cpp | xargs -P"$JOBS" -I@ sh -c "case @ in *gpu_soft.cpp) O=-O3;; *) O=-O1;; esac; clang++ -std=c++20 \$O -march=x86-64-v2 -c @ -o obj/rt_\$(basename @).o $INC"

echo "== 4/4  Enlace"
clang++ -pthread -rdynamic -o "$WORK/oblivion_port" obj/*.o "$R/out/XenonUtils/libXenonUtils.a"
echo
echo "Listo: $WORK/oblivion_port"
echo "Prueba: OBLIVION_GAME_DIR=<contenido del disco 1> OBLIVION_TRACE=1 $WORK/oblivion_port $XEX"
