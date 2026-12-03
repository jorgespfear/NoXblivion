<p align="center"><img src="switch/icono/icono_1024.png" width="256" alt="NoXblivion"></p>

# NoXblivion 1.0

Port no oficial y nativo de **The Elder Scrolls IV: Oblivion (Xbox 360)** para **Nintendo Switch** (con CFW), hecho por recompilación estática.
Autor: **Jorgespfear**. [English version](README.en.md)

> **Este repositorio no contiene el juego, ni su ejecutable, ni código generado a partir de él.** Solo están las herramientas, los parches, la configuración y la capa de sistema (kernel, sonido, gráficos, mando) escrita para este proyecto.
> Cada persona genera el port en su PC con **su propia copia**. Por la misma razón no se publica el `.nro` ya hecho: lleva dentro el código del juego traducido. No pidas ni compartas ficheros del juego aquí.
>
> Proyecto de aficionados, sin relación con Bethesda, Microsoft ni Nintendo. Las marcas son de sus dueños.

## Con qué base se ha desarrollado

| Pieza | Base |
| --- | --- |
| Código del juego | El `default.xex` de Xbox 360 (PowerPC) se traduce a C++ con [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) y se compila para ARM64. Los parches propios están en [`patches/`](patches) |
| Sistema de la Xbox 360 (kernel, XAM, ficheros, hilos, guardado) | Escrito para este proyecto ([`runtime/kernel_*.cpp`](runtime)) |
| Gráficos | Intérprete propio de las órdenes de la GPU de la Xbox 360 (Xenos) y traductor propio de sus shaders a GLSL, dibujando con **deko3d** (la API nativa de la GPU de la Switch). En el PC usa OpenGL |
| Shaders en la consola | [uam](https://github.com/devkitPro/uam) dentro del programa: se compilan una vez y quedan guardados en la SD |
| Sonido | XMA decodificado con FFmpeg (`switch-ffmpeg` de devkitPro) y salida por SDL2 |
| Consola | devkitPro: devkitA64, libnx y deko3d |

Se han usado como **referencia de funcionamiento** (documentación e ideas) [Xenia](https://github.com/xenia-project/xenia), [NXOblivion](https://github.com/nxoblivion/NXOblivion), ReXGlue/reNut y [viblivion](https://github.com/new-coke/viblivion). Gracias a sus autores. La fuente de la ventana de configuración es Ubuntu (licencia UFL 1.0).

## Qué lo distingue de otros ports

Comparado con lo que sus autores documentan (diciembre de 2026):

| | NoXblivion | NXOblivion | viblivion |
| --- | --- | --- | --- |
| Parte de | Xbox 360 (recompilado) | Xbox 360 (recompilado) | PC (código reconstruido) |
| Versión del juego | Disco 1 de la edición de 2 discos (`634dd8a2…`) | Edición original de 1 disco (`6b215fed…`) | Datos de PC 1.2.0416 |
| Gráficos | Órdenes de la GPU Xenos interpretadas y shaders traducidos → deko3d | Enganche de funciones Direct3D (reNut) → deko3d | Direct3D → Vulkan/NVK |

Características destacadas (algunas, como la resolución adaptable, también existen en otros ports a su manera):
- **Otra versión del juego:** funciona con un `default.xex` que NXOblivion no admite (y al revés).
- **Ventana de configuración al abrir**, en inglés y español, sin editar ficheros: distancias, objetos, sombras, resolución, nitidez, sincronización vertical, límite de 20 a 60 fps, contador de fps y perfiles (Recomendado, Xbox 360 original, Más fotogramas).
- **Resolución dinámica que mira el trabajo real de la gráfica** (50–100 %), con reescalado propio al estilo de FSR 1.0. Los menús y los textos van siempre a resolución completa.
- **Idioma del juego a elegir** sin tocar los ficheros originales (`oblivion/idiomas/<nombre>`).
- **Sin límite fijo de 30 fps:** hasta 60 donde la consola llega.
- **Muy optimizado para el procesador de la Switch:** compilación guiada por perfil, acceso directo a la memoria del juego, registros como variables locales y funciones pequeñas integradas.
- **Shaders guardados en la SD:** no se compilan de nuevo en cada partida.
- **También funciona en PC** (Linux/WSL), lo que permite depurar sin la consola.

## Versión del juego necesaria

Se admite **solo este ejecutable** (los puntos de entrada y las tablas son de esa compilación; con otro, el script se detiene):

| | |
| --- | --- |
| Plataforma | Xbox 360, **disco 1 de la edición de 2 discos** |
| Title ID / Media ID | `425307D1` / `067DF6B5` (versión 0.0.0.5) |
| `default.xex`, tamaño | 11 382 784 bytes |
| `default.xex`, SHA-1 | `ba3a9b78c9d1e481f5b97a8e52891ac2e750b2bf` |
| `default.xex`, SHA-256 | `634dd8a253da30242b8770c658c3bd4374d052e8660eaaa6a1cb3f83e94e1469` |

No se usan actualizaciones (TU) ni DLC. No sirven los datos de PC, de PS3 ni de la remasterización.

Para comprobar tu copia en Windows (PowerShell):

```powershell
Get-FileHash default.xex -Algorithm SHA256
```

## Dónde va cada cosa en la SD

Extrae tu disco y copia los ficheros así (unos 6 GB):

```text
SD:/
├── switch/
│   └── oblivion.nro            ← el que generas en el PC
└── oblivion/
    ├── default.xex             ← de la raíz del disco
    ├── config.txt              ← sd/config.txt de este repositorio
    ├── disco1/                 ← carpetas del disco, sin cambiar nombres
    │   ├── data/               (Oblivion.esm, Meshes, Misc, Music, Shaders, Sounds, Textures, Video...)
    │   └── Data2/              (Oblivion.esm, Meshes, Music, Sounds, Textures, Video, Voices Dialogue...)
    ├── hdd/                    ← carpeta vacía: aquí van las partidas
    └── idiomas/                ← opcional: idiomas/<nombre>/ con los ficheros que cambian
```

- **No renombres** `data`, `Data2` ni sus ficheros.
- El juego crea solo `cache/` (shaders), `log.txt` (registro) y `ajustes.txt` (tus opciones).

### Abrirlo en la consola
1. Necesitas Atmosphère y el menú homebrew.
2. Ábrelo **manteniendo R al iniciar cualquier juego**, no desde el Álbum: allí el sistema da muy poca memoria.
3. Entra en *NoXblivion*. En la ventana de configuración, **Y** guarda y **+** juega.
4. La primera vez que aparece algo nuevo en pantalla se compilan sus shaders; puede haber parones que luego desaparecen.

## Cómo generarlo

En Linux o WSL (Ubuntu). Hace falta `git`, `cmake`, `ninja`, `clang` (15 o más), `python3` y [devkitPro](https://devkitpro.org/wiki/Getting_Started) con estos paquetes:

```bash
sudo dkp-pacman -S switch-dev switch-mesa switch-sdl2 switch-ffmpeg deko3d
```

```bash
git clone https://github.com/jorgespfear/NoXblivion && cd NoXblivion
```

1. Traduce el juego y compila la versión de PC:

```bash
bash tools/build_host.sh /ruta/a/tu/default.xex work
```

2. Genera el código optimizado para la Switch:

```bash
SWITCH_NV=1 bash tools/gen_switch_opt.sh work
```

3. Prepara el compilador de shaders (necesita `meson`, `bison`, `flex` y `python3-mako`):

```bash
bash tools/build_uam_switch.sh work
```

4. Compila el `.nro`. Queda en `work/switch/oblivion.nro`:

```bash
bash tools/build_switch.sh work
```

**Opcional, compilación guiada por perfil (más fps):** `PGO=gen bash tools/build_switch.sh work`, juega un rato con `oblivion_pgo.nro`, copia `sdmc:/oblivion/pgo.bin` al PC, conviértelo con `tools/switch_pgo.py` y compila con `PGO=use`.

## Estado

- Jugable en todo lo probado (no se ha completado el juego entero): creación de personaje, interiores, ciudades, exteriores, combate, guardar y cargar.
- **Rendimiento** medido en una Switch con la gráfica a 460 MHz (portátil), resolución dinámica al mínimo y sincronización vertical: exterior unos 25–34 fps; interiores y ciudad unos 33–55 fps. Depende mucho del sitio.
- **Fallos conocidos:** se puede perder el final de algunos sonidos cortos, los labios no siempre van bien, hay parones al entrar en zonas nuevas y algún parpadeo del HUD.
- Si se cierra, adjunta `SD:/oblivion/log.txt` al informar.

## Contenido

| Carpeta | Qué hay |
| --- | --- |
| [`runtime/`](runtime) | Capa de sistema, gráficos, sonido y plataforma Switch |
| [`tools/`](tools) | Scripts para traducir, compilar y medir |
| [`config/`](config) | Direcciones y tablas de saltos que necesita XenonRecomp |
| [`patches/`](patches) | Parches de XenonRecomp y de uam |
| [`sd/`](sd) | `config.txt` de ejemplo |
| [`switch/icono/`](switch/icono) | Icono original del proyecto |
| [`docs/`](docs) | Notas del motor deko3d |
