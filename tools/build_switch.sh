#!/usr/bin/env bash
# Construye oblivion.nro para la Switch (homebrew, libnx) a partir del codigo ya recompilado por build_host.sh.
#
# Uso:   tools/build_switch.sh [directorio_de_trabajo]      (el mismo de build_host.sh; por defecto ./work)
# Necesita devkitPro (devkitA64, libnx, switch-mesa, switch-sdl2) en /opt/devkitpro.
# Resultado: <trabajo>/switch/oblivion.nro
set -euo pipefail
WORK=$(readlink -f "${1:-./work}")
HERE=$(cd "$(dirname "$0")/.." && pwd)
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
JOBS=${JOBS:-$(nproc)}
CXX=$DEVKITPRO/devkitA64/bin/aarch64-none-elf-g++
CC=$DEVKITPRO/devkitA64/bin/aarch64-none-elf-gcc
PORTLIBS=$DEVKITPRO/portlibs/switch
[ -x "$CXX" ] || { echo "Falta devkitA64 en $DEVKITPRO (ver README, apartado 24CT)"; exit 1; }
[ -d "$WORK/game/ppc_out" ] || { echo "Falta $WORK/game/ppc_out: ejecuta antes tools/build_host.sh"; exit 1; }
# 29EV: codigo generado con las opciones de velocidad (tools/gen_switch_opt.sh) si existe; SWITCH_GEN=pc fuerza el del PC
SRCGEN="$WORK/game/ppc_out"; GEN="$WORK/game/ppc_out_sw"
if [ "${SWITCH_GEN:-opt}" != pc ] && [ -d "$WORK/game_sw/ppc_out_opt" ]; then SRCGEN="$WORK/game_sw/ppc_out_opt"; GEN="$WORK/game_sw/ppc_out_sw"; fi

# 30AS: registros de argumento que nadie mas mira, como variables locales (tools/switch_muertos.py). MUERTOS=no lo quita.
if [ "$SRCGEN" = "$WORK/game_sw/ppc_out_opt" ] && [ "${MUERTOS:-si}" != no ]; then
    python3 "$HERE/tools/switch_muertos.py" "$SRCGEN" "$HERE/runtime" "$WORK/game_sw/ppc_out_mue" | tail -3; SRCGEN="$WORK/game_sw/ppc_out_mue"
fi
R="$WORK/XenonRecomp"
OUT="$WORK/switch"
# 29GK: compilacion guiada por perfil del codigo del juego. PGO=gen: con contadores (oblivion_pgo.nro, lenta, solo para medir; deja
# sdmc:/oblivion/pgo.bin). tools/switch_pgo.py la convierte en <trabajo>/switch/pgo/*.gcda. PGO=use (o nada, si existe esa carpeta)
# la aprovecha; PGO=no la ignora.
PGODIR="$OUT/pgo"; PGO=${PGO:-$( [ -f "$PGODIR/listo" ] && echo use || echo no )}
OBJ="$OUT/obj"; NAME=oblivion; PGOF=""; PGOD=""; PGOL=""
case $PGO in
  gen) OBJ="$OUT/obj_pgogen"; NAME=oblivion_pgo; PGOD="-DOBLIVION_PGO_GEN"; PGOL="-lgcov"
       PGOF="-fprofile-generate -fprofile-info-section=gcovinfo -fprofile-update=single -fno-profile-values -fno-profile-reorder-functions" ;;
  use) OBJ="$OUT/obj_pgo"; PGOF="-fprofile-use -fprofile-partial-training -fprofile-correction -fno-profile-values -fno-profile-reorder-functions -Wno-missing-profile" ;;
esac
mkdir -p "$OBJ"
echo "   PGO=$PGO"
ARCH="-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -ftls-model=local-exec -fPIE"
DEFS="-D__SWITCH__ -D_GNU_SOURCE"
INC="-I$HERE/runtime/switch_inc -I$HERE/runtime -I$GEN -I$R/XenonUtils -I$R/thirdparty/simde -isystem $DEVKITPRO/libnx/include -isystem $PORTLIBS/include"
# 29FQ: -fno-strict-aliasing: el codigo del juego lee y escribe la misma memoria con tamanos distintos (stw y luego ld, escalares
# y vectores); sin volatile (29FP), GCC los reordenaba por la regla de alias estricto y el juego fallaba al arrancar (E06D7363)
# 30AR: cada funcion en su seccion, para colocar juntas en memoria las que mas se usan (switch/orden_codigo.ld, hecho con
# tools/switch_orden.py). ORDEN=no las deja como salen.
OPT=${OPT:--O3 -fno-strict-aliasing -ffunction-sections}   # -O3: ~2 % faster in the Imperial City than -O2; OPT="-O2 ..." to go back
ORDENF="$HERE/switch/orden_codigo.ld"; ORDENL=""; if [ "${ORDEN:-si}" != no ] && [ -f "$ORDENF" ] && [[ "$("$DEVKITPRO/devkitA64/bin/aarch64-none-elf-ld" --help 2>/dev/null)" == *section-ordering-file* ]]; then ORDENL="-Wl,--section-ordering-file=$ORDENF"; fi   # (binutils antiguos no lo tienen)
[ "${SWITCH_VOLATILE:-0}" = 1 ] && DEFS="$DEFS -DPPC_ACCESS_VOLATILE"   # 29FP: accesos a la memoria del juego con volatile (como antes)
NOFOLD="-DPPC_NOFOLD"; [ "${SWITCH_FOLD:-0}" = 1 ] && NOFOLD=""   # 29GT: codigo del juego sin plegar direcciones (switch_compat.h)
CXXF="$ARCH $DEFS -std=gnu++20 -w ${EXTRA:-} -include $HERE/runtime/switch_compat.h $INC"

# Copia del codigo generado para la Switch (tools/switch_fold.py): accesos a memoria con alias por software (PPC_FOLD) y
# __rdtsc con CNTPCT_EL0 escalado a 50 MHz (CNTVCT_EL0 no se puede leer en Horizon). El codigo del PC no se toca.
echo "   codigo generado: $SRCGEN"
python3 "$HERE/tools/switch_fold.py" "$SRCGEN" "$GEN"
python3 "$HERE/tools/mitad.py" "$GEN"   # 30DH: lejanos a media velocidad (OBLIVION_MITAD)
python3 "$HERE/tools/brazos.py" "$GEN"   # 30GE: brazos en primera persona con dos nucleos
python3 "$HERE/tools/cursor.py" "$GEN"   # 30FC: el juego no limpia el cursor de dibujo con el pintor ocupado
python3 "$HERE/tools/adelanta.py" "$GEN"   # 30FT: pedir por adelantado (OBLIVION_ADELANTA)
PGOH=""; [ "$PGO" = no ] || PGOH="-$(echo "$PGOF" | md5sum | cut -c1-6)"; [ "$PGO" = use ] && { PGOH="$PGOH-$(cut -c1-8 "$PGODIR/listo")"; cp -u "$PGODIR"/*.gcda "$OBJ/"; }
echo "== 1/3  codigo del juego (ARM64, $JOBS procesos; solo lo que cambio)"
CTXH=$(md5sum "$GEN/ppc_context.h" "$HERE/runtime/switch_compat.h" | md5sum | cut -c1-8)
( cd "$GEN"
  for f in ppc_recomp.*.cpp ppc_func_mapping.cpp; do
    h="$(md5sum "$f" | cut -d' ' -f1)-$OPT$NOFOLD-$CTXH$PGOH"
    if [ -f "$OBJ/$f.o" ] && [ -f "$OBJ/$f.hash" ] && [ "$(cat "$OBJ/$f.hash")" = "$h" ]; then continue; fi
    echo "$f"
  done ) > "$OUT/todo.txt"
echo "   ficheros a compilar: $(wc -l < "$OUT/todo.txt")"
xargs -P"$JOBS" -I@ sh -c "$CXX $CXXF $NOFOLD $OPT $PGOF -c '$GEN/@' -o '$OBJ/@.o' && echo \"\$(md5sum '$GEN/@' | cut -d' ' -f1)-$OPT$NOFOLD-$CTXH$PGOH\" > '$OBJ/@.hash'" < "$OUT/todo.txt"

echo "== 2/3  runtime y XenonUtils (29GM: gpu_soft.cpp, el hilo de la GPU, tambien guiado por perfil)"
[ -f "$OUT/libuam.a" ] || echo "   (sin libuam.a: ejecuta tools/build_uam_switch.sh para compilar shaders de deko3d en la consola)"
for o in "$OBJ"/rt_*.o; do [ -e "$o" ] || continue; s=$(basename "$o" .o); [ -f "$HERE/runtime/${s#rt_}" ] || { echo "   objeto sin fuente, quitado: $s"; rm -f "$o"; }; done   # 30EA: los *.o se enlazan todos
# repdib.cpp sin fmadd: lo que calcula tiene que salir bit a bit como en el juego, o las sombras parpadean
ls "$HERE"/runtime/*.cpp | xargs -P"$JOBS" -I@ sh -c "case @ in *gpu_soft.cpp) O='-O3 $PGOF';; *repdib.cpp) O='-O2 -ffp-contract=off';; *) O=-O2;; esac;    $CXX -ffunction-sections $CXXF $PGOD \$O -c @ -o '$OBJ/rt_'\$(basename @).o"
# copia de XenonUtils con un arreglo para GCC: XXOVERLAPPED tiene miembros be<> (con constructor) en una union anonima,
# que clang acepta y GCC no; ni el runtime ni el cargador usan esa estructura
rm -rf "$OUT/xu" && cp -r "$R/XenonUtils" "$OUT/xu"
sed -i -e 's/^\( *\)be<uint32_t> Error;/\1uint32_t Error;/' -e 's/^\( *\)be<uint32_t> Length;/\1uint32_t Length;/' "$OUT/xu/xbox.h"
for f in xex.cpp image.cpp xex_patcher.cpp memory_mapped_file.cpp; do
   $CXX $CXXF -O2 -DNOMINMAX -I$R/thirdparty/libmspack/libmspack/mspack -I$R/thirdparty/tiny-AES-c -I$R/thirdparty/TinySHA1 -c "$OUT/xu/$f" -o "$OBJ/xu_$f.o"; done
$CC $ARCH $DEFS -O2 -w -c "$R/thirdparty/libmspack/libmspack/mspack/lzxd.c" -o "$OBJ/xu_lzxd.o" -I$R/thirdparty/libmspack/libmspack/mspack
$CC $ARCH $DEFS -O2 -w -c "$R/thirdparty/tiny-AES-c/aes.c" -o "$OBJ/xu_aes.o" -I$R/thirdparty/tiny-AES-c

# 29FZ: FFmpeg de devkitPro (switch-ffmpeg) para la musica y los efectos (XMA), si esta instalado
FFLIBS=""
if [ -f "$PORTLIBS/include/libavcodec/avcodec.h" ]; then
    PKGC="$PORTLIBS/bin/aarch64-none-elf-pkg-config"
    if [ -x "$PKGC" ]; then FFLIBS=$("$PKGC" --libs --static libavcodec libavutil 2>/dev/null || true); fi
    [ -n "$FFLIBS" ] || FFLIBS="-lavcodec -lswresample -lavutil -ldav1d -lz"
    echo "   FFmpeg: $FFLIBS"
else
    echo "   (sin switch-ffmpeg: el juego no tendra musica ni efectos; sudo dkp-pacman -S switch-ffmpeg)"
fi
echo "== 3/3  enlace y .nro (deko3d: lib${DEKO3D_LIB:-deko3d}; DEKO3D_LIB=deko3dd para la de depuracion, con comprobaciones)"
$CXX -specs=$DEVKITPRO/libnx/switch.specs $ARCH -Wl,-Map,"$OUT/$NAME.map" $ORDENL -Wl,--wrap=svcSendSyncRequest,--wrap=svcArbitrateLock,--wrap=mutexLock,--wrap=svcWaitProcessWideKeyAtomic,--wrap=nvMapCreate,--wrap=nvMapClose,--wrap=nvAddressSpaceMap,--wrap=nvAddressSpaceUnmap,--wrap=nvGpuChannelKickoff,--wrap=nvGpuChannelGetErrorNotification,--wrap=nvGpuChannelGetErrorInfo -o "$OUT/$NAME.elf" "$OBJ"/*.o \
    $( [ -f "$OUT/libuam.a" ] && echo "$OUT/libuam.a" ) \
    -L$PORTLIBS/lib -L$DEVKITPRO/libnx/lib $FFLIBS -l${DEKO3D_LIB:-deko3d} -lSDL2 -lEGL -lglapi -ldrm_nouveau -lnx -lm $PGOL
# version que ensena el menu de homebrew: NOX_VERSION de runtime/version.h
NXVER=$(sed -n 's/^#define NOX_VERSION "\([0-9.]*\)".*/\1/p' "$HERE/runtime/version.h"); NXVER=${NXVER:-0.0.0}
$DEVKITPRO/tools/bin/nacptool --create "NoXblivion" "Jorgespfear" "$NXVER" "$OUT/$NAME.nacp"
$DEVKITPRO/tools/bin/elf2nro "$OUT/$NAME.elf" "$OUT/$NAME.nro" --nacp="$OUT/$NAME.nacp" --icon="$HERE/switch/icono/icon.jpg"
echo
echo "Listo: $OUT/$NAME.nro ($(du -h "$OUT/$NAME.nro" | cut -f1))"
echo "Enviar a la consola (hbmenu con R sobre un juego, Y = netloader): $DEVKITPRO/tools/bin/nxlink -a <ip> $OUT/$NAME.nro"
