#!/usr/bin/env bash
# NoXblivion: genera oblivion.nro con tu propia copia del juego y deja una carpeta lista para copiar a la SD.
# NoXblivion: builds oblivion.nro from your own copy of the game and leaves a folder ready to copy to the SD card.
#
#   ./install.sh /ruta/al/disco/default.xex [--sd CARPETA] [--con-datos] [--si] [--trabajo CARPETA]
#
#   --sd CARPETA      donde dejar los ficheros (por defecto: ./SD_NoXblivion)   output folder
#   --con-datos       copia tambien data y Data2 (unos 6 GB)                also copy the game data (about 6 GB)
#   --si              no pregunta nada                                      answer yes to everything
#   --trabajo CARPETA carpeta de compilacion (por defecto ~/noxblivion)     build folder
set -euo pipefail
export LC_ALL=${LC_ALL:-C.UTF-8}
AQUI=$(cd "$(dirname "$0")" && pwd)
case "${NOX_LANG:-${LANG:-en}}" in es*) ES=1;; *) ES=0;; esac
T() { if [ "$ES" = 1 ]; then printf '%s\n' "$1"; else printf '%s\n' "$2"; fi; }
mal() { echo; T "ERROR: $1" "ERROR: $2" >&2; exit 1; }
SHA=634dd8a253da30242b8770c658c3bd4374d052e8660eaaa6a1cb3f83e94e1469
XEX=""; SD=""; DATOS=0; SI=0; BASE=${NOX_TRABAJO:-$HOME/noxblivion}
while [ $# -gt 0 ]; do
  case "$1" in
    --sd) SD=${2:-}; shift; [ -n "$SD" ] || mal "falta la carpeta de --sd" "--sd needs a folder";;
    --trabajo) BASE=${2:-}; shift; [ -n "$BASE" ] || mal "falta la carpeta de --trabajo" "--trabajo needs a folder";;
    --con-datos) DATOS=1;;
    --si|-y) SI=1;;
    -h|--help) sed -n '2,11p' "$0" | sed 's/^# \{0,1\}//'; exit 0;;
    -*) mal "opción desconocida: $1" "unknown option: $1";;
    *) XEX=$1;;
  esac; shift
done
pregunta() { [ "$SI" = 1 ] && return 0; local r; read -r -p "$(T "$1 [s/N] " "$2 [y/N] ")" r || return 1; case "$r" in s|S|si|sí|y|Y|yes) return 0;; *) return 1;; esac; }

[ "$(id -u)" != 0 ] || mal "no lo ejecutes como administrador (root)" "do not run it as root"
echo "== NoXblivion 1.0.2 =="
# ---- 1. tu copia del juego
[ -n "$XEX" ] || { sed -n '2,11p' "$0" | sed 's/^# \{0,1\}//'; exit 1; }
[ -d "$XEX" ] && XEX="$XEX/default.xex"
[ -f "$XEX" ] || mal "no encuentro $XEX" "cannot find $XEX"
XEX=$(readlink -f "$XEX"); DISCO=$(dirname "$XEX")
T "1/5  Comprobando default.xex" "1/5  Checking default.xex"
GOT=$(sha256sum < "$XEX" | cut -d' ' -f1)
[ "$GOT" = "$SHA" ] || mal "este default.xex no es la versión admitida.
   tu fichero: $GOT
   necesario:  $SHA
   (Xbox 360, disco 1 de la Edición Juego del Año (GOTY) de 2 discos, sin actualizaciones)" "this default.xex is not the supported version.
   your file: $GOT
   required:  $SHA
   (Xbox 360, disc 1 of the 2-disc Game of the Year Edition (GOTY), no title updates)"
T "     correcto" "     OK"

# ---- 2. programas necesarios
T "2/5  Programas necesarios" "2/5  Required programs"
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
[ -d "$HOME/local/root/usr/bin" ] && BUSCA="$HOME/local/root/usr/bin:$PATH" || BUSCA=$PATH
falta=""
hay() { PATH="$BUSCA" command -v "$1" >/dev/null 2>&1; }
for c in git:git cmake:cmake ninja:ninja-build clang++:clang python3:python3 c++:build-essential meson:meson bison:bison flex:flex m4:m4 xz:xz-utils curl:curl; do hay "${c%%:*}" || falta="$falta ${c##*:}"; done
PYTHONPATH="$HOME/local/root/usr/lib/python3/dist-packages" python3 -c 'import mako' 2>/dev/null || falta="$falta python3-mako"
if [ -n "$falta" ]; then
  T "     faltan:$falta" "     missing:$falta"
  command -v apt-get >/dev/null || mal "instálalos con el gestor de paquetes de tu sistema y vuelve a ejecutar esto" "install them with your package manager and run this again"
  pregunta "     ¿Instalarlos ahora (pide tu contraseña)?" "     Install them now (asks for your password)?" || mal "hacen falta para seguir" "they are required"
  sudo apt-get update && sudo apt-get install -y $falta
fi
dkp=""
[ -x "$DEVKITPRO/devkitA64/bin/aarch64-none-elf-g++" ] && [ -f "$DEVKITPRO/libnx/lib/libnx.a" ] || dkp="$dkp switch-dev"
[ -f "$DEVKITPRO/libnx/lib/libdeko3d.a" ] || dkp="$dkp deko3d"
[ -f "$DEVKITPRO/portlibs/switch/lib/libEGL.a" ] || dkp="$dkp switch-mesa"
[ -f "$DEVKITPRO/portlibs/switch/lib/libSDL2.a" ] || dkp="$dkp switch-sdl2"
[ -f "$DEVKITPRO/portlibs/switch/lib/libavcodec.a" ] || dkp="$dkp switch-ffmpeg"
if [ -n "$dkp" ]; then
  T "     falta devkitPro o estos paquetes suyos:$dkp" "     missing devkitPro or these packages:$dkp"
  if ! command -v dkp-pacman >/dev/null; then
    command -v apt-get >/dev/null || mal "instala devkitPro: https://devkitpro.org/wiki/Getting_Started" "install devkitPro: https://devkitpro.org/wiki/Getting_Started"
    pregunta "     ¿Instalar devkitPro desde apt.devkitpro.org (pide tu contraseña)?" "     Install devkitPro from apt.devkitpro.org (asks for your password)?" || mal "devkitPro hace falta para seguir" "devkitPro is required"
    t=$(mktemp -d); curl -fsSL -A Mozilla/5.0 -o "$t/install-devkitpro-pacman" https://apt.devkitpro.org/install-devkitpro-pacman || mal "no se pudo descargar devkitPro; instálalo a mano: https://devkitpro.org/wiki/Getting_Started" "could not download devkitPro; install it by hand: https://devkitpro.org/wiki/Getting_Started"
    head -1 "$t/install-devkitpro-pacman" | grep -q '^#!' || mal "la descarga de devkitPro no es un script; instálalo a mano: https://devkitpro.org/wiki/Getting_Started" "the devkitPro download is not a script; install it by hand: https://devkitpro.org/wiki/Getting_Started"
    sudo bash "$t/install-devkitpro-pacman"
  else pregunta "     ¿Instalar esos paquetes (pide tu contraseña)?" "     Install those packages (asks for your password)?" || mal "hacen falta para seguir" "they are required"; fi
  [ -e /etc/mtab ] || sudo ln -s /proc/self/mounts /etc/mtab
  sudo dkp-pacman -Sy --needed --noconfirm $dkp
fi
T "     todo instalado" "     everything installed"

# ---- 3 y 4. generar y compilar. Se trabaja en una copia sin espacios en la ruta (y rapida en WSL)
mkdir -p "$BASE"; BASE=$(readlink -f "$BASE")
case "$BASE" in *" "*) mal "la carpeta de trabajo no puede tener espacios: $BASE" "the build folder cannot contain spaces: $BASE";; esac
libre=$(df -Pk "$BASE" | awk 'NR==2 {print int($4 / 1048576)}')
[ "$libre" -ge 4 ] || mal "hacen falta 4 GB libres en $BASE (hay $libre)" "4 GB of free space are needed in $BASE (there are $libre)"
SRC="$BASE/src"; W="$BASE/work"; LOG="$BASE/instalador.log"; mkdir -p "$SRC" "$W/switch"; : > "$LOG"
for d in runtime tools config patches switch; do rm -rf "${SRC:?}/$d"; cp -r "$AQUI/$d" "$SRC/"; done
mem=$(awk '/MemAvailable/ {print int($2 / 1048576)}' /proc/meminfo); n=$(nproc); m=$(( mem > 1 ? mem * 2 : 2 )); export JOBS=${JOBS:-$(( n < m ? n : m ))}
paso() { # paso <orden...>: al registro; si falla, ensena el final
  local t0=$SECONDS
  if ! "$@" >> "$LOG" 2>&1 < /dev/null; then echo; tail -n 15 "$LOG" | cut -c1-300; mal "ha fallado: $* (registro completo: $LOG)" "failed: $* (full log: $LOG)"; fi
  echo "     ($(( SECONDS - t0 )) s)"
}
# carpetas de compilacion hechas en otra ruta (carpeta movida o renombrada): cmake y meson guardan la ruta y fallan; se rehacen
if [ -f "$W/XenonRecomp/out/CMakeCache.txt" ] && ! grep -qF "$W/XenonRecomp" "$W/XenonRecomp/out/CMakeCache.txt"; then rm -rf "$W/XenonRecomp/out" "$W/generado"; fi
for b in build-host build-switch; do
  if [ -d "$W/uam/$b" ] && ! grep -qsF "$W/uam" "$W/uam/$b/meson-info/meson-info.json"; then rm -rf "$W/uam/$b" "$W/uam_hecho"; fi
done
# el codigo generado depende de la configuracion, los parches, las herramientas y de que funciones del juego toca el runtime
GENID=$( (cat "$SRC"/config/*.toml "$SRC"/patches/*.patch "$SRC"/tools/*.py "$SRC"/tools/build_host.sh "$SRC"/tools/gen_switch_opt.sh; cat "$SRC"/runtime/*.cpp "$SRC"/runtime/*.h | grep -oE 'sub_[0-9A-F]{8}' | sort -u; echo "$SHA") | sha256sum | cut -d' ' -f1)
T "3/5  Traduciendo el juego ($JOBS procesos; unos minutos)" "3/5  Translating the game ($JOBS jobs; a few minutes)"
if [ "$(cat "$W/generado" 2>/dev/null)" = "$GENID" ]; then T "     ya estaba hecho" "     already done"
else
  rm -f "$W/generado"
  paso env SOLO_SWITCH=1 bash "$SRC/tools/build_host.sh" "$XEX" "$W"
  paso env SWITCH_NV=1 bash "$SRC/tools/gen_switch_opt.sh" "$W"
  [ "$(ls "$W"/game_sw/ppc_out_opt/ppc_recomp.*.cpp 2>/dev/null | wc -l)" -ge 200 ] || mal "la traducción ha quedado incompleta (registro: $LOG)" "the translation is incomplete (log: $LOG)"
  echo "$GENID" > "$W/generado"
fi
T "4/5  Compilando para la Switch (10-30 minutos la primera vez)" "4/5  Building for the Switch (10-30 minutes the first time)"
UAMID=$(cat "$SRC"/tools/build_uam_switch.sh "$SRC"/patches/uam-dksh-memoria.patch "$SRC"/runtime/switch_uam* | sha256sum | cut -d' ' -f1)
if [ ! -f "$W/switch/libuam.a" ] || [ "$(cat "$W/uam_hecho" 2>/dev/null)" != "$UAMID" ]; then
  paso bash "$SRC/tools/build_uam_switch.sh" "$W"; [ -f "$W/switch/libuam.a" ] || mal "no se pudo compilar uam (registro: $LOG)" "could not build uam (log: $LOG)"; echo "$UAMID" > "$W/uam_hecho"
fi
# el perfil (contadores de una partida, sin codigo del juego) solo vale con la misma version de GCC con la que se midio
PGO=no
if [ "$("$DEVKITPRO/devkitA64/bin/aarch64-none-elf-gcc" -dumpfullversion)" = 16.1.0 ]; then PGO=use; [ -f "$W/switch/pgo/listo" ] || tar xJf "$SRC/config/pgo.tar.xz" -C "$W/switch"
else T "     (devkitA64 no es GCC 16.1.0: se compila sin el perfil; irá algo más lento)" "     (devkitA64 is not GCC 16.1.0: building without the profile; slightly slower)"; fi
rm -f "$W/switch/oblivion.nro"
paso env PGO=$PGO bash "$SRC/tools/build_switch.sh" "$W"
[ -f "$W/switch/oblivion.nro" ] || mal "no se ha creado el .nro (registro: $LOG)" "the .nro was not created (log: $LOG)"

# ---- 5. carpeta para la SD
[ -n "$SD" ] || SD="$AQUI/SD_NoXblivion"
T "5/5  Preparando la carpeta para la SD: $SD" "5/5  Preparing the SD folder: $SD"
mkdir -p "$SD/switch" "$SD/oblivion/hdd"
cp "$W/switch/oblivion.nro" "$SD/switch/oblivion.nro"
cmp -s "$XEX" "$SD/oblivion/default.xex" || cp "$XEX" "$SD/oblivion/default.xex"
[ -f "$SD/oblivion/config.txt" ] || cp "$AQUI/sd/config.txt" "$SD/oblivion/config.txt"   # no se pisa el tuyo
D=""; for c in "$DISCO" "$DISCO/disco1"; do [ -n "$(find "$c" -maxdepth 1 -iname data -type d 2>/dev/null)" ] && [ -n "$(find "$c" -maxdepth 1 -iname data2 -type d 2>/dev/null)" ] && { D=$c; break; }; done
if [ -n "$D" ] && [ ! -d "$SD/oblivion/disco1" ]; then
  if [ "$DATOS" = 1 ] || { [ "$SI" = 0 ] && pregunta "     ¿Copiar también los datos del juego (data y Data2, unos 6 GB)?" "     Also copy the game data (data and Data2, about 6 GB)?"; }; then
    nec=$(du -skc "$D"/[Dd]ata "$D"/[Dd]ata2 2>/dev/null | tail -1 | cut -f1); lib=$(df -Pk "$SD" | awk 'NR==2 {print $4}')
    [ "$lib" -gt "$nec" ] || mal "no caben los datos en $SD" "the data does not fit in $SD"
    mkdir "$SD/oblivion/disco1.parte"
    for c in "$D"/*; do case "$(basename "$c" | tr A-Z a-z)" in data|data2) cp -r "$c" "$SD/oblivion/disco1.parte/";; esac; done
    find "$SD/oblivion/disco1.parte" -name '*:Zone.Identifier' -delete
    mv "$SD/oblivion/disco1.parte" "$SD/oblivion/disco1"
  fi
fi
echo
T "Terminado. Copia el contenido de esta carpeta a la raíz de la SD:" "Done. Copy the contents of this folder to the root of the SD card:"
echo "   $SD"
[ -d "$SD/oblivion/disco1" ] || T "Falta copiar las carpetas data y Data2 del disco a  oblivion/disco1/" "You still have to copy the disc folders data and Data2 to  oblivion/disco1/"
T "En la consola: abre el menú homebrew manteniendo R al iniciar un juego y entra en NoXblivion." "On the console: open the Homebrew Menu by holding R while starting a game, then start NoXblivion."
T "El .nro lleva código del juego traducido: es para ti, no lo compartas." "The .nro contains translated game code: it is for you, do not share it."
