#!/usr/bin/env bash
# NoXblivion: builds oblivion.nro from your own copy of the game and leaves a folder ready to copy to the SD card.
#
#   ./install.sh /path/to/disc/default.xex [--sd FOLDER] [--with-data] [--yes] [--work FOLDER]
#
#   --sd FOLDER     where to put the SD card files (default: ./SD_NoXblivion)
#   --with-data     also copy the game data, data and Data2 (about 6 GB)
#   --only-nro      only build the .nro (used by the updater); no SD card folder
#   --yes           answer yes to every question
#   --work FOLDER   build folder (default: ~/noxblivion)
set -euo pipefail
export LC_ALL=${LC_ALL:-C.UTF-8}
AQUI=$(cd "$(dirname "$0")" && pwd)
mal() { echo; echo "ERROR: $1" >&2; exit 1; }
SHA=634dd8a253da30242b8770c658c3bd4374d052e8660eaaa6a1cb3f83e94e1469     # GOTY disc 1
SHA_USA=7564b78a3e67e16202687304ec3f6c358f97a46b82d7a5fcbcb1a2c861259dbc # GOTY (USA) disc 1: same game code, different header
XEX=""; SD=""; DATOS=0; SI=0; SOLO=0; BASE=${NOX_TRABAJO:-$HOME/noxblivion}
while [ $# -gt 0 ]; do
  case "$1" in
    --sd) SD=${2:-}; shift; [ -n "$SD" ] || mal "--sd needs a folder";;
    --work|--trabajo) BASE=${2:-}; shift; [ -n "$BASE" ] || mal "--work needs a folder";;
    --with-data|--con-datos) DATOS=1;;
    --only-nro) SOLO=1;;
    --yes|-y|--si) SI=1;;
    -h|--help) sed -n '2,10p' "$0" | sed 's/^# \{0,1\}//'; exit 0;;
    -*) mal "unknown option: $1";;
    *) XEX=$1;;
  esac; shift
done
pregunta() { [ "$SI" = 1 ] && return 0; local r; read -r -p "$1 [y/N] " r || return 1; case "$r" in y|Y|yes|YES|s|S) return 0;; *) return 1;; esac; }

[ "$(id -u)" != 0 ] || mal "do not run it as root"
echo "== NoXblivion $(sed -n 's/^version=//p' "$AQUI/latest.txt") =="
# ---- 1. tu copia del juego
[ -n "$XEX" ] || { sed -n '2,10p' "$0" | sed 's/^# \{0,1\}//'; exit 1; }
[ -d "$XEX" ] && XEX="$XEX/default.xex"
[ -f "$XEX" ] || mal "cannot find $XEX"
XEX=$(readlink -f "$XEX"); DISCO=$(dirname "$XEX")
echo "1/5  Checking default.xex"
GOT=$(sha256sum < "$XEX" | cut -d' ' -f1)
[ "$GOT" = "$SHA" ] || [ "$GOT" = "$SHA_USA" ] || mal "this default.xex is not the supported version.
   your file: $GOT
   accepted:  $SHA
              $SHA_USA
   (Xbox 360, disc 1 of the 2-disc Game of the Year Edition (GOTY), no title updates)"
echo "     OK"

# ---- 2. programas necesarios
echo "2/5  Required programs"
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
[ -d "$HOME/local/root/usr/bin" ] && BUSCA="$HOME/local/root/usr/bin:$PATH" || BUSCA=$PATH
falta=""
hay() { PATH="$BUSCA" command -v "$1" >/dev/null 2>&1; }
for c in git:git cmake:cmake ninja:ninja-build clang++:clang python3:python3 c++:build-essential meson:meson bison:bison flex:flex m4:m4 xz:xz-utils curl:curl pkg-config:pkg-config; do hay "${c%%:*}" || falta="$falta ${c##*:}"; done
PYTHONPATH="$HOME/local/root/usr/lib/python3/dist-packages" python3 -c 'import mako' 2>/dev/null || falta="$falta python3-mako"
if [ -n "$falta" ]; then
  echo "     missing:$falta"
  command -v apt-get >/dev/null || mal "install them with your package manager and run this again"
  pregunta "     Install them now (asks for your password)?" || mal "they are required"
  sudo apt-get update && sudo apt-get install -y $falta
fi
DEVKITPRO=${DEVKITPRO%/}
faltan_dkp() {
  dkp=""
  [ -x "$DEVKITPRO/devkitA64/bin/aarch64-none-elf-g++" ] && [ -f "$DEVKITPRO/libnx/lib/libnx.a" ] || dkp="$dkp switch-dev"
  [ -f "$DEVKITPRO/libnx/lib/libdeko3d.a" ] || dkp="$dkp deko3d"
  [ -f "$DEVKITPRO/portlibs/switch/lib/libEGL.a" ] || dkp="$dkp switch-mesa"
  [ -f "$DEVKITPRO/portlibs/switch/lib/libSDL2.a" ] || dkp="$dkp switch-sdl2"
  [ -f "$DEVKITPRO/portlibs/switch/lib/libavcodec.a" ] || dkp="$dkp switch-ffmpeg"
  [ -x "$DEVKITPRO/tools/bin/uam" ] || dkp="$dkp uam"   # para dejar hechos en el PC los shaders de la cache de la SD
}
mtab() { [ -e /etc/mtab ] || sudo ln -s /proc/self/mounts /etc/mtab; }
# la via oficial (apt.devkitpro.org y dkp-pacman); 1 si algo falla
dkp_oficial() {
  command -v apt-get >/dev/null || return 1
  local t l=/etc/apt/sources.list.d/devkitpro.list habia=0
  [ -e "$l" ] && habia=1
  t=$(mktemp -d)
  curl -fsSL -o "$t/install-devkitpro-pacman" https://apt.devkitpro.org/install-devkitpro-pacman 2>/dev/null || return 1
  head -1 "$t/install-devkitpro-pacman" | grep -q '^#!' || return 1
  mtab
  sudo bash "$t/install-devkitpro-pacman" && command -v dkp-pacman >/dev/null && sudo dkp-pacman -Sy --needed --noconfirm $dkp && return 0
  [ "$habia" = 1 ] || [ ! -e "$l" ] || sudo rm -f "$l"   # una fuente a medias romperia apt-get update
  return 1
}
# sin su web: la imagen oficial devkitpro/devkita64 (tools/dkp_image.py). Nunca pisa nada que ya haya en DEVKITPRO
dkp_imagen() {
  # vale si no existe, esta vacia o solo tiene el gestor de paquetes (sin SDK); cualquier otra cosa no se toca
  if [ -e "$DEVKITPRO" ] && { [ ! -d "$DEVKITPRO" ] || [ -n "$(ls -A "$DEVKITPRO" | grep -vx pacman)" ]; }; then
    mal "$1, and $DEVKITPRO already exists and is not empty, so it is not overwritten.
   Install these packages into it yourself:$dkp
   or rename that folder and run this again"
  fi
  echo "     $1: using the official devkitPro container image instead (about 700 MB)"
  local img="$BASE/devkitpro-image" tmp="$DEVKITPRO.nox-part" c
  mkdir -p "$BASE"
  python3 -I "$AQUI/tools/dkp_image.py" "$img" || mal "could not get devkitPro; check your Internet connection and run this again (the download resumes)"
  sudo mkdir -p "$(dirname "$DEVKITPRO")"
  sudo rm -rf "$tmp"                 # resto de una copia cortada
  sudo mv "$img" "$tmp"
  sudo chown -R root:root "$tmp"
  if [ -d "$DEVKITPRO" ]; then
    for c in "$tmp"/* "$tmp"/.nox-image; do [ -e "$DEVKITPRO/$(basename "$c")" ] || sudo mv "$c" "$DEVKITPRO/"; done
    sudo rm -rf "$tmp"
  else sudo mv "$tmp" "$DEVKITPRO"; fi
}
faltan_dkp
if [ -n "$dkp" ]; then
  echo "     missing devkitPro or these packages:$dkp"
  if command -v dkp-pacman >/dev/null; then
    pregunta "     Install those packages (asks for your password)?" || mal "they are required"
    mtab
    sudo dkp-pacman -Sy --needed --noconfirm $dkp || dkp_imagen "dkp-pacman failed"
  else
    pregunta "     Install devkitPro (asks for your password)?" || mal "devkitPro is required"
    dkp_oficial || dkp_imagen "devkitPro's own installer is not available"
  fi
  faltan_dkp
  [ -z "$dkp" ] || mal "devkitPro is still missing:$dkp"
fi
echo "     everything installed"

# ---- 3 y 4. generar y compilar. Se trabaja en una copia sin espacios en la ruta (y rapida en WSL)
mkdir -p "$BASE"; BASE=$(readlink -f "$BASE")
case "$BASE" in *" "*) mal "the build folder cannot contain spaces: $BASE";; esac
libre=$(df -Pk "$BASE" | awk 'NR==2 {print int($4 / 1048576)}')
[ "$libre" -ge 4 ] || mal "4 GB of free space are needed in $BASE (there are $libre)"
SRC="$BASE/src"; W="$BASE/work"; LOG="$BASE/instalador.log"; mkdir -p "$SRC" "$W/switch"; : > "$LOG"
for d in runtime tools config patches switch; do rm -rf "${SRC:?}/$d"; cp -r "$AQUI/$d" "$SRC/"; done
mem=$(awk '/MemAvailable/ {print int($2 / 1048576)}' /proc/meminfo); n=$(nproc); m=$(( mem > 1 ? mem * 2 : 2 )); export JOBS=${JOBS:-$(( n < m ? n : m ))}
# avisos cada NOX_LATIDO segundos (30; 0 = ninguno) mientras una orden larga sigue viva: sin ellos parece colgado
CADA=${NOX_LATIDO:-30}; latido=""
parar() { if [ -n "$latido" ]; then kill "$latido" 2>/dev/null || true; wait "$latido" 2>/dev/null || true; latido=""; fi; }
trap parar EXIT   # tambien con Ctrl+C: en segundo plano no le llega la senal
avisa() { # avisa <inicio> <total de ficheros, o vacio>
  local fd n
  exec {fd}<> <(:)   # tuberia que nunca da nada: read -t espera sin crear procesos que luego queden sueltos
  while ! read -r -t "$CADA" -u "$fd"; do
    kill -0 $$ 2>/dev/null || return 0
    if [ -z "$2" ]; then echo "     ... $(( SECONDS - $1 )) s"
    else
      n=$(find "$W/switch" -maxdepth 2 \( -name 'ppc_recomp*.o' -o -name 'rt_*.o' \) -newer "$W/latido_marca" 2>/dev/null | wc -l) || true
      echo "     $n of $2 files ($(( SECONDS - $1 )) s)"
    fi
  done
}
paso() { # paso <orden...>: al registro; si falla, ensena el final
  local t0=$SECONDS total="" bien=1
  case "$*" in *build_switch.sh*) : > "$W/latido_marca"; total=$(ls "$W"/game_sw/ppc_out_opt/ppc_recomp*.cpp "$SRC"/runtime/*.cpp 2>/dev/null | wc -l) || true;; esac
  if [ "$CADA" != 0 ]; then avisa "$t0" "$total" < /dev/null & latido=$!; fi
  "$@" >> "$LOG" 2>&1 < /dev/null || bien=0
  parar
  if [ "$bien" = 0 ]; then echo; tail -n 15 "$LOG" | cut -c1-300; mal "failed: $* (full log: $LOG)"; fi
  echo "     ($(( SECONDS - t0 )) s)"
}
# carpetas de compilacion hechas en otra ruta (carpeta movida o renombrada): cmake y meson guardan la ruta y fallan; se rehacen
if [ -f "$W/XenonRecomp/out/CMakeCache.txt" ] && ! grep -qF "$W/XenonRecomp" "$W/XenonRecomp/out/CMakeCache.txt"; then rm -rf "$W/XenonRecomp/out" "$W/generado"; fi
for b in build-host build-switch; do
  if [ -d "$W/uam/$b" ] && ! grep -qsF "$W/uam" "$W/uam/$b/meson-info/meson-info.json"; then rm -rf "$W/uam/$b" "$W/uam_hecho"; fi
done
# el codigo generado depende de la configuracion, los parches, las herramientas y de que funciones del juego toca el runtime
GENID=$( (cat "$SRC"/config/*.toml "$SRC"/patches/*.patch "$SRC"/tools/*.py "$SRC"/tools/build_host.sh "$SRC"/tools/gen_switch_opt.sh; cat "$SRC"/runtime/*.cpp "$SRC"/runtime/*.h | grep -oE 'sub_[0-9A-F]{8}' | sort -u; echo "$SHA") | sha256sum | cut -d' ' -f1)
echo "3/5  Translating the game ($JOBS jobs; a few minutes)"
if [ "$(cat "$W/generado" 2>/dev/null)" = "$GENID" ]; then echo "     already done"
else
  rm -f "$W/generado"
  paso env FORCE=1 SOLO_SWITCH=1 bash "$SRC/tools/build_host.sh" "$XEX" "$W"
  paso env SWITCH_NV=1 bash "$SRC/tools/gen_switch_opt.sh" "$W"
  [ "$(ls "$W"/game_sw/ppc_out_opt/ppc_recomp.*.cpp 2>/dev/null | wc -l)" -ge 200 ] || mal "the translation is incomplete (log: $LOG)"
  echo "$GENID" > "$W/generado"
fi
echo "4/5  Building for the Switch (10-30 minutes the first time)"
UAMID=$(cat "$SRC"/tools/build_uam_switch.sh "$SRC"/patches/uam-*.patch "$SRC"/runtime/switch_uam* | sha256sum | cut -d' ' -f1)
if [ ! -f "$W/switch/libuam.a" ] || [ "$(cat "$W/uam_hecho" 2>/dev/null)" != "$UAMID" ]; then
  paso bash "$SRC/tools/build_uam_switch.sh" "$W"; [ -f "$W/switch/libuam.a" ] || mal "could not build uam (log: $LOG)"; echo "$UAMID" > "$W/uam_hecho"
fi
# el perfil (contadores de una partida, sin codigo del juego) solo vale con la misma version de GCC con la que se midio
PGO=no
if [ "$("$DEVKITPRO/devkitA64/bin/aarch64-none-elf-gcc" -dumpfullversion)" = 16.1.0 ]; then PGO=use
  PGOID=$(sha256sum "$SRC/config/pgo.tar.xz" | cut -d' ' -f1)   # cada version puede traer un perfil nuevo
  [ "$(cat "$W/pgo_hecho" 2>/dev/null)" = "$PGOID" ] || { tar xJf "$SRC/config/pgo.tar.xz" -C "$W/switch"; echo "$PGOID" > "$W/pgo_hecho"; }
else echo "     (devkitA64 is not GCC 16.1.0: building without the profile; slightly slower)"; fi
rm -f "$W/switch/oblivion.nro"
paso env PGO=$PGO bash "$SRC/tools/build_switch.sh" "$W"
[ -f "$W/switch/oblivion.nro" ] || mal "the .nro was not created (log: $LOG)"
cmp -s "$XEX" "$BASE/default.xex" || cp "$XEX" "$BASE/default.xex"   # para que el actualizador no lo vuelva a pedir
if [ "$SOLO" = 1 ]; then echo "     built: $W/switch/oblivion.nro"; exit 0; fi

# ---- 5. carpeta para la SD
[ -n "$SD" ] || SD="$AQUI/SD_NoXblivion"
echo "5/5  Preparing the SD folder: $SD"
mkdir -p "$SD/switch" "$SD/oblivion/hdd"
cp "$W/switch/oblivion.nro" "$SD/switch/oblivion.nro"
cmp -s "$XEX" "$SD/oblivion/default.xex" || cp "$XEX" "$SD/oblivion/default.xex"
[ -f "$SD/oblivion/config.txt" ] || cp "$AQUI/sd/config.txt" "$SD/oblivion/config.txt"   # no se pisa el tuyo
D=""; for c in "$DISCO" "$DISCO/disco1"; do [ -n "$(find "$c" -maxdepth 1 -iname data -type d 2>/dev/null)" ] && [ -n "$(find "$c" -maxdepth 1 -iname data2 -type d 2>/dev/null)" ] && { D=$c; break; }; done
if [ -n "$D" ] && [ ! -d "$SD/oblivion/disco1" ]; then
  if [ "$DATOS" = 1 ] || { [ "$SI" = 0 ] && pregunta "     Also copy the game data (data and Data2, about 6 GB)?"; }; then
    nec=$(du -skc "$D"/[Dd]ata "$D"/[Dd]ata2 2>/dev/null | tail -1 | cut -f1); lib=$(df -Pk "$SD" | awk 'NR==2 {print $4}')
    [ "$lib" -gt "$nec" ] || mal "the data does not fit in $SD"
    rm -rf "${SD:?}/oblivion/disco1.parte"; mkdir "$SD/oblivion/disco1.parte"   # una copia cortada no impide repetir
    for c in "$D"/*; do case "$(basename "$c" | tr A-Z a-z)" in data|data2) cp -r "$c" "$SD/oblivion/disco1.parte/";; esac; done
    find "$SD/oblivion/disco1.parte" -name '*:Zone.Identifier' -delete
    mv "$SD/oblivion/disco1.parte" "$SD/oblivion/disco1"
  fi
fi
# Shaders: los de pixeles del disco, traducidos y compilados aqui igual que en la consola (mismos ficheros de la cache de la SD), para
# que la primera partida no tenga que compilarlos. Los que ya haya en la carpeta no se tocan. Si algo falla, la consola los hace.
precache() {
  local pkg="" c
  for c in "$D" "$SD/oblivion/disco1"; do
    [ -n "$c" ] && [ -d "$c" ] || continue
    pkg=$(find "$c" -maxdepth 3 -ipath '*/data/shaders/shaderpackage.sdp' -type f 2>/dev/null | head -1); [ -n "$pkg" ] && break
  done
  [ -n "$pkg" ] || { echo "     (shaders: data/Shaders/shaderpackage.sdp not found; the console will prepare them while you play)"; return 0; }
  # 1.2: the uam built here carries our patches (patches/uam-*.patch, among them a fix for wrong colours); devkitPro's is the fallback
  local U="$W/uam/build-host/uam"; [ -x "$U" ] || U="$DEVKITPRO/tools/bin/uam"
  [ -x "$U" ] || { echo "     (shaders: uam is not installed; the console will prepare them while you play)"; return 0; }
  local t0=$SECONDS g="$W/shaders_glsl" out="$SD/oblivion/cache/dksh"
  clang++ -std=c++20 -O1 -o "$W/shader_cache" "$SRC/tools/shader_cache.cpp" >> "$LOG" 2>&1 || { echo "     (shaders: the tool did not build; see $LOG)"; return 0; }
  rm -rf "$g"; mkdir -p "$g" "$out"
  "$W/shader_cache" "$pkg" "$g" >> "$LOG" 2>&1 || { echo "     (shaders: could not read $pkg; see $LOG)"; return 0; }
  ls "$g" | sed -n 's/\.frag$//p' | while read -r k; do [ -f "$out/$k.dksh" ] || echo "$k"; done > "$g/lista"
  local n; n=$(wc -l < "$g/lista")
  xargs -P"$JOBS" -I@ sh -c '"$1" -s frag -o "$3/@.dksh.parte" "$2/@.frag" >/dev/null 2>&1 && mv "$3/@.dksh.parte" "$3/@.dksh"; rm -f "$3/@.dksh.parte"' _ "$U" "$g" "$out" < "$g/lista" || true
  local hechos=0 k; while read -r k; do [ -f "$out/$k.dksh" ] && hechos=$((hechos + 1)); done < "$g/lista"
  echo "     shaders: $hechos of $n new ones prepared for the SD card ($(( SECONDS - t0 )) s; $(ls "$out" | grep -c '\.dksh$') in oblivion/cache/dksh)"
}
precache
echo
echo "Done. Copy the contents of this folder to the root of the SD card:"
echo "   $SD"
[ -d "$SD/oblivion/disco1" ] || echo "You still have to copy the disc folders data and Data2 to  oblivion/disco1/"
echo "On the console: open the Homebrew Menu by holding R while starting a game, then start NoXblivion."
echo "The .nro contains translated game code: it is for you, do not share it."
