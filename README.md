<p align="center"><img src="switch/icono/icono_1024.png" width="256" alt="NoXblivion"></p>

# NoXblivion 1.5.1

**[English](#english) · [Castellano](#castellano)**

<a id="english"></a>

# English

Unofficial native **Nintendo Switch** (CFW) port of **The Elder Scrolls IV: Oblivion (Xbox 360)**, made by static recompilation.
Author: **Jorgespfear**.

> **This repository contains no game data, no game executable and no code generated from it.** It only holds the tools, patches, configuration and system layer (kernel, audio, graphics, input) written for this project.
> You build the port on your own PC from **your own copy**. For the same reason no prebuilt `.nro` is published: it contains the translated game code. Please don't ask for or share game files here.
>
> Fan project, not affiliated with Bethesda, Microsoft or Nintendo. Trademarks belong to their owners.

## What it is built on

- **Game code:** the Xbox 360 `default.xex` (PowerPC) is translated to C++ with [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) (our patches are in [`patches/`](patches)) and compiled for ARM64.
- **Xbox 360 system** (kernel, XAM, files, threads, saves): written for this project ([`runtime/`](runtime)).
- **Graphics:** our own Xenos GPU command interpreter and shader translator (to GLSL), drawing through **deko3d**; OpenGL on PC.
- **Shaders on the console:** [uam](https://github.com/devkitPro/uam) built in; compiled once and cached on the SD card.
- **Audio:** XMA through FFmpeg, output through SDL2.
- **Toolchain:** devkitPro (devkitA64, libnx, deko3d).

Many other projects were used as a reference: see [Thanks](#thanks).

## What sets it apart from other ports

Compared with what their authors document (December 2026):

| | NoXblivion | NXOblivion | viblivion |
| --- | --- | --- | --- |
| Starts from | Xbox 360 (recompiled) | Xbox 360 (recompiled) | PC (rebuilt source) |
| Game version | GOTY, disc 1 (two dumps) | Original single-disc release (`6b215fed…`) | PC 1.2.0416 data |
| Graphics | Xenos GPU commands interpreted and shaders translated → deko3d | Direct3D function hooks (reNut) → deko3d | Direct3D → Vulkan/NVK |

Highlights (some, such as adaptive resolution, exist in other ports in their own way):
- **A different game build:** works with the GOTY `default.xex`, which NXOblivion does not accept (and vice versa).
- **Settings window at start-up**, English and Spanish: draw distances, objects, shadows, water reflections, screen resolution (720p, 1080p or automatic: 720p in handheld and 1080p when docked), 3D resolution, sharpness, vsync, 20–60 fps limit, fps counter, shader preloading, CPU speed (stock 1020 MHz up to 1785 MHz), handheld GPU speed (307, 384 or 460 MHz) and handheld memory speed (1600 MHz by default) (any of the three is left alone if the console already has it overclocked), six presets from *Maximum fps* to *Maximum quality*, and an **Advanced settings** page with a switch for every CPU saving (see [Presets](#presets)).
- **Native compressed textures:** the game's DXT textures and mipmaps go to the GPU as they are (BC1–5), 4–5 times less texture memory than decompressing them.
- **Dynamic resolution driven by the real GPU load** (50–100 %) with FSR 1.0-style upscaling; menus and text are always full resolution.
- **Selectable game language** without touching the original files (`oblivion/idiomas/<name>`).
- **No fixed 30 fps cap**, up to 60 where the console allows it.
- **Heavily optimised for the Switch CPU:** profile-guided build, direct guest memory access, registers as locals, inlined leaf functions.
- **Two cores for the game:** it computes the next frame while the current one is being drawn (idea taken from viblivion; the code is our own).
- **Shader cache on the SD card.** Also runs on PC (Linux/WSL) for debugging.

## Required game version

**Only these executables** are supported:

| | |
| --- | --- |
| Platform | Xbox 360, **Game of the Year Edition (GOTY), disc 1**: either of the two dumps below |
| Title ID | `425307D1` |
| Dump A: Media ID, SHA-256 | `067DF6B5` (version 0.0.0.5), `634dd8a253da30242b8770c658c3bd4374d052e8660eaaa6a1cb3f83e94e1469` |
| Dump B, GOTY (USA) (Disc 1): Media ID, SHA-256 | `122D41F3` (version 0.0.0.24), `7564b78a3e67e16202687304ec3f6c358f97a46b82d7a5fcbcb1a2c861259dbc` |
| `default.xex` size | 11,382,784 bytes (both) |

Both contain exactly the same game code (only the file header differs) and produce the same port.

No title updates or DLC. PC, PS3 and remaster data do not work.

## SD card layout

```text
SD:/
├── switch/
│   └── oblivion.nro            <- the one you build
└── oblivion/
    ├── default.xex             <- from the disc root
    ├── config.txt              <- sd/config.txt from this repository
    ├── disco1/                 <- the disc folders, names unchanged
    │   ├── data/
    │   └── Data2/
    ├── hdd/                    <- empty folder: saves go here
    └── idiomas/                <- optional: idiomas/<name>/ with replacement files
```

Launch it from the Homebrew Menu opened by **holding R while starting any game** (not from the Album: too little memory). In the settings window, **Y** saves and **+** plays.

## Installing (the easy way)

The installer contains nothing from the game: it takes **your** `default.xex`, checks that it is the supported version, installs the tools it needs (asking first), builds the port and leaves a folder ready to copy to the SD card.

**Windows 10/11**
1. Download this project ([Code → Download ZIP](https://github.com/jorgespfear/NoXblivion/archive/refs/heads/main.zip)) and unzip it.
2. Double-click **`NoXblivion-Installer.bat`** and choose your `default.xex` (or drag it, or the folder of the extracted disc, onto the file).
3. Answer the questions at the beginning and leave it working. At the end it offers to copy everything to the SD card; you can also copy the contents of `SD_NoXblivion` to its root yourself.

- There is nothing to prepare. If Windows does not have WSL (its Linux subsystem), the installer asks for permission to install it; if a restart is needed, it continues by itself afterwards.
- It builds the port in its own small Linux, called *NoXblivion*, with no user or password to create. Other Linux systems you have in WSL are not touched.
- To remove that Linux, run `NoXblivion-Installer.bat /uninstall`. Your `SD_NoXblivion` folder is kept.
- It needs Windows 10 version 2004 or newer, 64-bit (not ARM), virtualization enabled in the BIOS and 15 GB free.

**Linux** (Debian/Ubuntu; on other systems install the other programs yourself first)

```bash
./install.sh /path/to/disc/default.xex
```

- About 15 minutes on a 12-thread laptop and about 1.5 GB of downloads for the first run (on Linux, 4 GB of free disk). Later runs only redo what changed.
- If `data` and `Data2` are next to `default.xex`, it offers to copy them too. `--help` lists the options.
- If it finds the game data, it also compiles the game's pixel shaders on the PC (about 420, a few seconds) into `oblivion/cache/dksh`, the same files the console would make, so the first game does not have to compile them. Vertex shaders depend on what is drawn and are still compiled on the console the first time they appear.
- Your saves, `config.txt` and settings on the SD card are not overwritten when updating.
- If devkitPro's website refuses the download, the installer uses devkitPro's official image from Docker Hub instead (Docker is not needed). It carries an older compiler, so the port is built without the profile; in our test on the console, standing still in the city, it held the same 60 fps.
- Tested from scratch on an empty Ubuntu 26.04 under WSL. Installing WSL itself and continuing after the restart have not been tested on a Windows without WSL yet: if something fails there, please open an issue.

## Updating

A ready-made `.nro` cannot be downloaded from here (it would contain game code), so updates are built on your PC from your own game and sent to the console over Wi-Fi.

1. On the console, the settings window tells you when there is a newer version (it only reads [`latest.txt`](latest.txt) from this repository; turn it off with "New version notice"). Press **−** to open the **Update** screen: it shows the console's IP address and a code.
2. On the PC, open **`NoXblivion-Updater.bat`** (Linux: `./update.sh`). It downloads the new version, builds it and sends it. It asks for the IP address and the code the first time.
3. When the console says it is done, close NoXblivion and open it again. The previous version is kept next to it as `oblivion.nro.anterior`.

- PC and console must be on the same network. The console only accepts a file from someone who knows the code, and only while that screen is open.
- If you come from 1.0.8 or older, install 1.0.9 the usual way once (installer and SD card); the Wi-Fi update works from 1.0.9 on.
- Saves, `config.txt` and settings are not touched.

## Building by hand

Linux or WSL with `git`, `cmake`, `ninja`, `clang` (15+), `python3` and devkitPro (`switch-dev switch-mesa switch-sdl2 switch-ffmpeg deko3d`):

```bash
git clone https://github.com/jorgespfear/NoXblivion && cd NoXblivion
```

```bash
bash tools/build_host.sh /path/to/your/default.xex work
```

```bash
SWITCH_NV=1 bash tools/gen_switch_opt.sh work
```

```bash
bash tools/build_uam_switch.sh work
```

```bash
bash tools/build_switch.sh work
```

The result is `work/switch/oblivion.nro`. `build_uam_switch.sh` also needs `meson`, `bison`, `flex` and `python3-mako`.

**Optional, profile-guided build (more fps):** run `PGO=gen bash tools/build_switch.sh work`, play for a while with `oblivion_pgo.nro`, copy `sdmc:/oblivion/pgo.bin` to the PC, convert it with `tools/switch_pgo.py` and build with `PGO=use`.

## Status

- Playable in everything tested so far (the whole game has not been completed): character creation, interiors, cities, exteriors, combat, saving and loading.
- **1.5.1** fixes the lights that flickered on the walls inside some buildings (caused by *Repeat identical draws*, in every version since 1.4; the option can stay on).
- **1.5 compared with 1.4.1:**

  | Place (same console, saves and settings) | 1.4.1 | 1.5 |
  | --- | --- | --- |
  | Imperial City, street, carrying a torch | 41.3 fps | **59.9 fps** |
  | Open field by a river, ruins and mountains | 36.1 fps | **59.9 fps** |

  Recommended preset, 720p, stock CPU (1020 MHz), GPU 460 MHz, memory 1600 MHz, dynamic resolution (50 % minimum), standing still, average of 1–2 minutes, one run each. Dynamic resolution settled at 84 % (city) and 55 % (river) in 1.5, against 100 % and 75 % in 1.4.1: part of the gain comes from there. Walking through a forest at night, 1.5 averaged 59.5 fps, with brief dips to about 51. Other places give other figures.
- **1.4.1** fixes the character shadows that flickered in 1.4 (caused by *Repeat identical draws*; the option can stay on). If you use 1.4, please update.
- **1.4 compared with 1.3.1**, same console, saves and settings (handheld speeds, stock CPU, 720p, *More fps* preset, standing still, average of about 70 s):

  | Place | 1.3.1 | 1.4 |
  | --- | --- | --- |
  | Imperial City, crowded street by day | 31–32 fps | **51–52 fps** |
  | Field with trees, at dusk | 48 fps | **58 fps** |

  Curious fact: in that same street, 1.4 with everything at *Maximum quality* (37 fps) is still smoother than 1.3.1 was with its lightest preset (31–32 fps).
- **Performance in earlier versions,** measured on a Switch with the GPU at 460 MHz (handheld), vsync on: in the Imperial City about 27–41 fps, usually at full resolution (1.0.9 needed 50–55 % at the same spot); interiors about 33–55 fps. Docked at 1080p with dynamic resolution, a crowded street (about 15 people) runs at about 30 fps with the stock CPU speed and about 35 at 1224 MHz (measured with 1.1 on a console with overclocked memory). In handheld at 1080p with dynamic resolution and stock speeds, one demanding street went from about 26 fps to about 31 in 1.1.1. In 1.2, outdoors at the same settings: a forest went from about 25 fps to about 31, and a field with tall grass from about 22 to about 32. It depends a lot on the place; the game's main CPU thread is usually the limit. With the "CPU speed" option at 1785 MHz a busy dungeon went from about 23 to about 35 fps (more heat, fan noise and battery use; the default stays at stock).
- **Known issues:** the end of some short sounds can be lost, lip movement is not always right, there is a short pause (0.1–0.5 s) when entering new areas.
- If it crashes, attach `SD:/oblivion/log.txt` to your report.

## Presets

Choose one in the settings window ("Profile"). Changing any single option switches to *Custom*. The fps were measured with version 1.4 in the crowded street above; 1.5 is faster, but the presets have not been measured again (one run each, two for *More fps*; other places give other figures).

| Preset | What it does | fps |
| --- | --- | --- |
| Maximum fps | No character shadows or water reflections; people from about 13 m away are updated at half rate and may look slightly choppy | 57 |
| More fps | No water reflections, one character shadow outdoors and none indoors, small objects drawn less far | 51–52 |
| **Recommended** (default) | Like the Xbox 360 with fewer shadows indoors; dynamic resolution | 46 |
| Better quality | Medium draw distance, up to 4 character shadows, resolution never below 70 % | 42 |
| Maximum quality | Far draw distance, up to 8 character shadows, full resolution, distant people at full rate | 37 |
| Original Xbox 360 | The Xbox 360 distances, shadows and reflections, full resolution | 47 |

### New in 1.5: advanced options

| New option (Advanced settings) | What it does |
| --- | --- |
| **Two cores** | The game computes the next frame while drawing the current one |
| **Mix sound in idle gaps** | Sound is mixed while the game waits, so it does not stall it |
| **Lighter texture checks** | Textures and meshes that do not change are checked a piece at a time |
| **Skip what is out of view** | While turning, does not draw what never reaches the screen or the torch light |
| **Update lights in turns** | Torch light rechecks what it reaches less often |
| **Stable dynamic resolution** | Keeps some headroom to hold 60 fps |
| **Catch up after slow frames** | After a slow frame the next ones run faster (controls may feel slightly delayed) |
| **Water reflection only when visible** | No reflection is drawn when no water is on screen |
| **Simplified water reflection** | The reflection skips tiny things, fog and ground layers |
| **Alternate water reflection** | The reflection updates at 30 per second while the camera barely turns |
| **Simplified distant mountains** | Far mountains are drawn with fewer triangles |

All of them are on by default. *Maximum quality* and *Original Xbox 360* leave out the last three; *Original Xbox 360* also leaves out *Update lights in turns* and *Water reflection only when visible*. Each one can be turned off separately.

## Contents

| Folder | What it holds |
| --- | --- |
| [`runtime/`](runtime) | System layer, graphics, audio and Switch platform |
| [`tools/`](tools) | Scripts to translate, build and measure |
| [`config/`](config) | Addresses and jump tables XenonRecomp needs, and the profile (execution counters, no game code) |
| [`patches/`](patches) | XenonRecomp and uam patches |
| [`install.sh`](install.sh), [`NoXblivion-Installer.bat`](NoXblivion-Installer.bat) | Installer |
| [`update.sh`](update.sh), [`NoXblivion-Updater.bat`](NoXblivion-Updater.bat), [`latest.txt`](latest.txt) | Wi-Fi updater and the version it looks for |
| [`sd/`](sd) | Sample `config.txt` |
| [`switch/icono/`](switch/icono) | Original project icon |
| [`docs/`](docs) | deko3d engine notes (Spanish) |

## License

The code can be read and studied, and you can build it for your own personal use, but it may not be copied directly into other projects or redistributed without permission. See [`LICENSE.md`](LICENSE.md). Third-party parts keep their own licenses.

<a id="thanks"></a>
## Thanks

NoXblivion exists thanks to the work of many people. Thank you all.

**Used to build it**
- [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) by hedge-dev: translates the game code to C++. With the libraries it brings: [SIMDe](https://github.com/simd-everywhere/simde), [xxHash](https://github.com/Cyan4973/xxHash), [fmt](https://github.com/fmtlib/fmt), [toml++](https://github.com/marzer/tomlplusplus), [libmspack](https://github.com/kyz/libmspack) and [tiny-AES-c](https://github.com/kokke/tiny-AES-c).
- [uam](https://github.com/devkitPro/uam), [deko3d](https://github.com/devkitPro/deko3d), [Mesa](https://github.com/devkitPro/mesa), [libdrm_nouveau](https://github.com/devkitPro/libdrm_nouveau) and the [devkitPro](https://devkitpro.org) toolchain, and [libnx](https://github.com/switchbrew/libnx) by switchbrew.
- [SDL2](https://github.com/libsdl-org/SDL) (audio output, and window and controller on PC) and [FFmpeg](https://github.com/FFmpeg/FFmpeg) (XMA decoding).
- [FidelityFX FSR 1.0](https://github.com/GPUOpen-Effects/FidelityFX-FSR) by AMD: our sharpening filter follows its RCAS ([MIT License](docs/FidelityFX-FSR-LICENSE.txt), Copyright (c) 2021 Advanced Micro Devices, Inc.).
- Ubuntu font (UFL 1.0), in the settings window.

**References** (how the Xbox 360 works, comparisons and ideas; their code is not included here)
- [Xenia](https://github.com/xenia-project/xenia) and [Xenia Canary](https://github.com/xenia-canary/xenia-canary): how the kernel, the GPU and XMA audio behave.
- [NXOblivion](https://github.com/nxoblivion/NXOblivion), with its [rexglue-sdk](https://github.com/nxoblivion/rexglue-sdk): the other Xbox 360 Oblivion port for Switch.
- [ReXGlue](https://github.com/rexglue/rexglue-sdk), [reNut](https://github.com/masterspike52/reNut) by masterspike52 and [XenosRecomp](https://github.com/hedge-dev/XenosRecomp) by hedge-dev.
- ChanseyIsTheBest: [renut_nx_ultimate_base](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base), [renut-nx](https://github.com/ChanseyIsTheBest/renut-nx), [katamari-nx](https://github.com/ChanseyIsTheBest/katamari-nx) and [blur-nx](https://github.com/ChanseyIsTheBest/blur-nx).
- [viblivion](https://github.com/new-coke/viblivion) by new-coke, [tekken6-nx](https://github.com/xsaja/tekken6-nx) by xsaja and [NVRS-NX](https://github.com/Lau5555/NVRS-NX) by Lau5555.

**For testing**
- [sys-botbase](https://github.com/olliz0r/sys-botbase) by olliz0r, [nx-hbmenu](https://github.com/switchbrew/nx-hbmenu) by switchbrew and [Eden](https://eden-emu.dev).

These projects are not affiliated with NoXblivion. Is someone missing? Please open an issue.

---

<a id="castellano"></a>

# Castellano

Port no oficial y nativo de **The Elder Scrolls IV: Oblivion (Xbox 360)** para **Nintendo Switch** (con CFW), hecho por recompilación estática.
Autor: **Jorgespfear**.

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

Muchos otros proyectos han servido de referencia: están en [Agradecimientos](#agradecimientos).

## Qué lo distingue de otros ports

Comparado con lo que sus autores documentan (diciembre de 2026):

| | NoXblivion | NXOblivion | viblivion |
| --- | --- | --- | --- |
| Parte de | Xbox 360 (recompilado) | Xbox 360 (recompilado) | PC (código reconstruido) |
| Versión del juego | GOTY, disco 1 (dos copias) | Edición original de 1 disco (`6b215fed…`) | Datos de PC 1.2.0416 |
| Gráficos | Órdenes de la GPU Xenos interpretadas y shaders traducidos → deko3d | Enganche de funciones Direct3D (reNut) → deko3d | Direct3D → Vulkan/NVK |

Características destacadas (algunas, como la resolución adaptable, también existen en otros ports a su manera):
- **Otra versión del juego:** funciona con el `default.xex` de la GOTY, que NXOblivion no admite (y al revés).
- **Ventana de configuración al abrir**, en inglés y español, sin editar ficheros: distancias, objetos, sombras, reflejos del agua, resolución de pantalla (720p, 1080p o automática: 720p en portátil y 1080p en la base), resolución 3D, nitidez, sincronización vertical, límite de 20 a 60 fps, contador de fps, precarga de shaders, velocidad del procesador (normal 1020 MHz hasta 1785 MHz), de la gráfica en portátil (307, 384 o 460 MHz) y de la memoria en portátil (1600 MHz de serie) (si la consola ya tiene overclock en alguna de las tres, esa no se toca), seis perfiles, de *Máximos fps* a *Máxima calidad*, y una página de **Ajustes avanzados** con un interruptor para cada ahorro del procesador (ver [Perfiles](#perfiles)).
- **Texturas comprimidas nativas:** las texturas DXT del juego y sus mipmaps van a la gráfica tal cual (BC1–5): de 4 a 5 veces menos memoria de texturas que descomprimiéndolas.
- **Resolución dinámica que mira el trabajo real de la gráfica** (50–100 %), con reescalado propio al estilo de FSR 1.0. Los menús y los textos van siempre a resolución completa.
- **Idioma del juego a elegir** sin tocar los ficheros originales (`oblivion/idiomas/<nombre>`).
- **Sin límite fijo de 30 fps:** hasta 60 donde la consola llega.
- **Muy optimizado para el procesador de la Switch:** compilación guiada por perfil, acceso directo a la memoria del juego, registros como variables locales y funciones pequeñas integradas.
- **Dos núcleos para el juego:** calcula la imagen siguiente mientras se dibuja la actual (idea tomada de viblivion; el código es propio).
- **Shaders guardados en la SD:** no se compilan de nuevo en cada partida.
- **También funciona en PC** (Linux/WSL), lo que permite depurar sin la consola.

## Versión del juego necesaria

Se admiten **solo estos ejecutables** (los puntos de entrada y las tablas son de esa compilación; con otro, el instalador se detiene):

| | |
| --- | --- |
| Plataforma | Xbox 360, **Edición Juego del Año (GOTY), disco 1**: cualquiera de estas dos copias |
| Title ID | `425307D1` |
| Copia A: Media ID, SHA-256 | `067DF6B5` (versión 0.0.0.5), `634dd8a253da30242b8770c658c3bd4374d052e8660eaaa6a1cb3f83e94e1469` |
| Copia B, GOTY (USA) (Disc 1): Media ID, SHA-256 | `122D41F3` (versión 0.0.0.24), `7564b78a3e67e16202687304ec3f6c358f97a46b82d7a5fcbcb1a2c861259dbc` |
| `default.xex`, tamaño | 11 382 784 bytes (las dos) |

Las dos llevan exactamente el mismo código del juego (solo cambia la cabecera del fichero) y generan el mismo port.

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
4. La primera vez que aparece algo nuevo en pantalla se compilan sus shaders (salvo los que ya dejó hechos el instalador); puede haber parones que luego desaparecen.

## Instalación (la forma fácil)

El instalador no lleva nada del juego: usa **tu** `default.xex`, comprueba que es la versión admitida, instala los programas que falten (preguntando antes), genera el port y deja una carpeta lista para copiar a la SD.

**Windows 10/11**
1. Descarga este proyecto ([Code → Download ZIP](https://github.com/jorgespfear/NoXblivion/archive/refs/heads/main.zip)) y descomprímelo.
2. Haz doble clic en **`NoXblivion-Installer.bat`** y elige tu `default.xex` (o arrastra el fichero, o la carpeta del disco extraído, sobre el instalador).
3. Responde a las preguntas del principio y déjalo trabajar. Al final ofrece copiarlo todo a la tarjeta SD; también puedes copiar tú el contenido de `SD_NoXblivion` a su raíz.

- No hay que preparar nada. Si Windows no tiene WSL (su subsistema de Linux), el instalador pide permiso para instalarlo; si hace falta reiniciar, después sigue solo.
- Genera el port en un Linux pequeño y propio, llamado *NoXblivion*, sin usuario ni contraseña que crear. No toca otros Linux que tengas en WSL.
- Para quitar ese Linux, ejecuta `NoXblivion-Installer.bat /quitar`. La carpeta `SD_NoXblivion` se conserva.
- Necesita Windows 10 versión 2004 o posterior, de 64 bits (no ARM), la virtualización activada en la BIOS y 15 GB libres.

**Linux** (Debian/Ubuntu; en otros sistemas instala antes los demás programas)

```bash
./install.sh /ruta/al/disco/default.xex
```

- Unos 15 minutos en un portátil de 12 hilos y unos 1,5 GB de descargas la primera vez (en Linux, 4 GB libres). Después solo rehace lo que cambie.
- Si `data` y `Data2` están junto a `default.xex`, ofrece copiarlas también. `--help` muestra las opciones.
- Si encuentra los datos del juego, compila también en el PC los shaders de píxeles del juego (unos 420, en pocos segundos) en `oblivion/cache/dksh`: los mismos ficheros que haría la consola, así la primera partida no tiene que compilarlos. Los de vértices dependen de lo que se dibuja y la consola los sigue compilando la primera vez que aparecen.
- Al actualizar no se pisan tus partidas, `config.txt` ni tus ajustes de la SD.
- Si la web de devkitPro rechaza la descarga, el instalador usa la imagen oficial de devkitPro en Docker Hub (no hace falta Docker). Lleva un compilador anterior, así que el port se compila sin el perfil; en nuestra prueba en la consola, quieto en la ciudad, mantuvo los mismos 60 fps.
- Probado desde cero en un Ubuntu 26.04 vacío con WSL. Instalar el propio WSL y seguir tras el reinicio aún no se ha probado en un Windows sin WSL: si algo falla ahí, abre una incidencia.

## Actualizar

Aquí no se puede descargar un `.nro` ya hecho (llevaría código del juego), así que las actualizaciones se generan en tu PC con tu propio juego y se envían a la consola por wifi.

1. En la consola, la ventana de configuración avisa cuando hay una versión más nueva (solo lee [`latest.txt`](latest.txt) de este repositorio; se quita con «Avisar de versiones nuevas»). Pulsa **−** para abrir la pantalla **Actualizar**: enseña la dirección IP de la consola y un código.
2. En el PC, abre **`NoXblivion-Updater.bat`** (en Linux, `./update.sh`). Descarga la versión nueva, la genera y la envía. La primera vez pide la dirección IP y el código.
3. Cuando la consola diga que está listo, cierra NoXblivion y vuelve a abrirlo. La versión anterior queda al lado como `oblivion.nro.anterior`.

- El PC y la consola tienen que estar en la misma red. La consola solo acepta un fichero de quien sepa el código, y solo con esa pantalla abierta.
- Si vienes de la 1.0.8 o anterior, instala la 1.0.9 una vez de la forma normal (instalador y tarjeta SD); la actualización por wifi funciona a partir de la 1.0.9.
- No se tocan tus partidas, `config.txt` ni tus ajustes.

## Generarlo a mano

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
- **La 1.5.1** arregla las luces que parpadeaban en las paredes de algunos interiores (la causa era *Repetir dibujos iguales*, en todas las versiones desde la 1.4; la opción puede seguir activada).
- **La 1.5 comparada con la 1.4.1:**

  | Sitio (misma consola, partidas y ajustes) | 1.4.1 | 1.5 |
  | --- | --- | --- |
  | Ciudad Imperial, calle, con antorcha en la mano | 41,3 fps | **59,9 fps** |
  | Campo abierto junto a un río, con ruinas y montañas | 36,1 fps | **59,9 fps** |

  Perfil Recomendado, 720p, procesador normal (1020 MHz), gráfica a 460 MHz, memoria a 1600 MHz, resolución dinámica (mínimo 50 %), quieto, media de 1–2 minutos, una pasada de cada. La resolución dinámica se quedó en el 84 % (ciudad) y el 55 % (río) con la 1.5, frente al 100 % y el 75 % con la 1.4.1: parte de la mejora sale de ahí. Andando por un bosque de noche, la 1.5 dio 59,5 fps de media, con bajones breves a unos 51. En otros sitios saldrán otras cifras.
- **La 1.4.1** arregla las sombras de los personajes, que parpadeaban en la 1.4 (la causa era *Repetir dibujos iguales*; la opción puede seguir activada). Si usas la 1.4, actualiza.
- **La 1.4 comparada con la 1.3.1**, con la misma consola, partidas y ajustes (velocidades de portátil, procesador normal, 720p, perfil *Más fps*, quieto, media de unos 70 s):

  | Sitio | 1.3.1 | 1.4 |
  | --- | --- | --- |
  | Ciudad Imperial, calle con gente, de día | 31–32 fps | **51–52 fps** |
  | Campo con árboles, al atardecer | 48 fps | **58 fps** |

  Dato curioso: en esa misma calle, la 1.4 con todo en *Máxima calidad* (37 fps) va más fluida que la 1.3.1 con su perfil más ligero (31–32 fps).
- **Rendimiento en versiones anteriores,** medido en una Switch con la gráfica a 460 MHz (portátil) y sincronización vertical: en la Ciudad Imperial unos 27–41 fps, normalmente a resolución completa (la 1.0.9 necesitaba bajar al 50–55 % en el mismo punto); interiores unos 33–55 fps. En la base a 1080p con resolución dinámica, una calle llena (unas 15 personas) va a unos 30 fps con el procesador a su velocidad normal y a unos 35 a 1224 MHz (medido con la 1.1 en una consola con la memoria acelerada). En portátil a 1080p con resolución dinámica y velocidades normales, una calle exigente pasó de unos 26 fps a unos 31 en la 1.1.1. En la 1.2, en exteriores con los mismos ajustes: un bosque pasó de unos 25 fps a unos 31, y un prado de hierba alta de unos 22 a unos 32. Depende mucho del sitio; casi siempre limita el hilo principal del juego en el procesador. Con la opción «Procesador» a 1785 MHz, una mazmorra cargada pasó de unos 23 a unos 35 fps (más calor, ruido del ventilador y gasto de batería; de serie sigue en la velocidad normal).
- **Fallos conocidos:** se puede perder el final de algunos sonidos cortos, los labios no siempre van bien, hay una pausa corta (0,1–0,5 s) al entrar en zonas nuevas.
- Si se cierra, adjunta `SD:/oblivion/log.txt` al informar.

## Perfiles

Se eligen en la ventana de configuración («Perfil»). Si cambias una opción suelta, pasa a *Personalizado*. Los fps se midieron con la versión 1.4 en la calle con gente de arriba; la 1.5 va más fluida, pero no se han vuelto a medir los perfiles (una pasada de cada uno, dos de *Más fps*; en otros sitios saldrán otras cifras).

| Perfil | Qué hace | fps |
| --- | --- | --- |
| Máximos fps | Sin sombras de personajes ni reflejos en el agua; la gente a más de unos 13 m se actualiza a media velocidad y puede verse un poco a saltos | 57 |
| Más fps | Sin reflejos en el agua, una sombra de personaje en el exterior y ninguna en interiores, objetos pequeños menos lejos | 51–52 |
| **Recomendado** (de serie) | Como la Xbox 360 con menos sombras en interiores; resolución dinámica | 46 |
| Más calidad | Distancia de dibujado media, hasta 4 sombras de personajes, resolución nunca por debajo del 70 % | 42 |
| Máxima calidad | Distancia de dibujado lejana, hasta 8 sombras de personajes, resolución completa, la gente lejana a velocidad completa | 37 |
| Xbox 360 original | Las distancias, sombras y reflejos de la Xbox 360, a resolución completa | 47 |

### Nuevo en la 1.5: opciones avanzadas

| Opción nueva (Ajustes avanzados) | Qué hace |
| --- | --- |
| **Dos núcleos** | El juego calcula la imagen siguiente mientras dibuja la actual |
| **Sonido en los huecos** | El sonido se mezcla mientras el juego espera, para no frenarlo |
| **Comprobar menos texturas** | Las texturas y mallas que no cambian se comprueban por partes |
| **Descartar lo que queda fuera de la vista** | Al girar no dibuja lo que no llega a la pantalla ni a la luz de la antorcha |
| **Repasar luces por turnos** | La luz de las antorchas revisa a quién alumbra menos veces |
| **Resolución dinámica estable** | Deja un margen para mantener los 60 fps |
| **Recuperar el ritmo** | Tras una imagen lenta, las siguientes van más deprisa (el mando puede notarse con algo de retraso) |
| **Reflejo del agua solo si se ve** | No pinta el reflejo si no hay agua en pantalla |
| **Reflejo del agua simplificado** | El reflejo no pinta lo diminuto, la niebla ni las capas del suelo |
| **Reflejo del agua por turnos** | El reflejo se actualiza a 30 por segundo si la cámara casi no gira |
| **Montañas lejanas simplificadas** | Las montañas del fondo se dibujan con menos triángulos |

Todas vienen activadas. *Máxima calidad* y *Xbox 360 original* dejan fuera las tres últimas; *Xbox 360 original* deja fuera también *Repasar luces por turnos* y *Reflejo del agua solo si se ve*. Cada una se puede desactivar por separado.

## Contenido del repositorio

| Carpeta | Qué hay |
| --- | --- |
| [`runtime/`](runtime) | Capa de sistema, gráficos, sonido y plataforma Switch |
| [`tools/`](tools) | Scripts para traducir, compilar y medir |
| [`config/`](config) | Direcciones y tablas de saltos que necesita XenonRecomp, y el perfil (contadores de ejecución, sin código del juego) |
| [`patches/`](patches) | Parches de XenonRecomp y de uam |
| [`install.sh`](install.sh), [`NoXblivion-Installer.bat`](NoXblivion-Installer.bat) | Instalador |
| [`update.sh`](update.sh), [`NoXblivion-Updater.bat`](NoXblivion-Updater.bat), [`latest.txt`](latest.txt) | Actualizador por wifi y la versión que consulta |
| [`sd/`](sd) | `config.txt` de ejemplo |
| [`switch/icono/`](switch/icono) | Icono original del proyecto |
| [`docs/`](docs) | Notas del motor deko3d |

## Licencia

El código se puede mirar y estudiar, y puedes compilarlo para tu uso personal, pero no copiarlo directamente en otros proyectos ni redistribuirlo sin permiso. Ver [`LICENSE.md`](LICENSE.md). Las partes de terceros conservan su propia licencia.

<a id="agradecimientos"></a>
## Agradecimientos

NoXblivion existe gracias al trabajo de mucha gente. Gracias a todos.

**Con qué está hecho**
- [XenonRecomp](https://github.com/hedge-dev/XenonRecomp), de hedge-dev: traduce el código del juego a C++. Con las bibliotecas que trae: [SIMDe](https://github.com/simd-everywhere/simde), [xxHash](https://github.com/Cyan4973/xxHash), [fmt](https://github.com/fmtlib/fmt), [toml++](https://github.com/marzer/tomlplusplus), [libmspack](https://github.com/kyz/libmspack) y [tiny-AES-c](https://github.com/kokke/tiny-AES-c).
- [uam](https://github.com/devkitPro/uam), [deko3d](https://github.com/devkitPro/deko3d), [Mesa](https://github.com/devkitPro/mesa), [libdrm_nouveau](https://github.com/devkitPro/libdrm_nouveau) y las herramientas de [devkitPro](https://devkitpro.org), y [libnx](https://github.com/switchbrew/libnx), de switchbrew.
- [SDL2](https://github.com/libsdl-org/SDL) (salida de sonido, y ventana y mando en el PC) y [FFmpeg](https://github.com/FFmpeg/FFmpeg) (descodificación de XMA).
- [FidelityFX FSR 1.0](https://github.com/GPUOpen-Effects/FidelityFX-FSR), de AMD: nuestro filtro de nitidez sigue su RCAS ([licencia MIT](docs/FidelityFX-FSR-LICENSE.txt), Copyright (c) 2021 Advanced Micro Devices, Inc.).
- Fuente Ubuntu (UFL 1.0), en la ventana de configuración.

**Referencias** (cómo funciona la Xbox 360, comparaciones e ideas; su código no está incluido aquí)
- [Xenia](https://github.com/xenia-project/xenia) y [Xenia Canary](https://github.com/xenia-canary/xenia-canary): cómo se comportan el núcleo, la gráfica y el sonido XMA.
- [NXOblivion](https://github.com/nxoblivion/NXOblivion), con su [rexglue-sdk](https://github.com/nxoblivion/rexglue-sdk): el otro port a Switch del Oblivion de Xbox 360.
- [ReXGlue](https://github.com/rexglue/rexglue-sdk), [reNut](https://github.com/masterspike52/reNut), de masterspike52, y [XenosRecomp](https://github.com/hedge-dev/XenosRecomp), de hedge-dev.
- ChanseyIsTheBest: [renut_nx_ultimate_base](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base), [renut-nx](https://github.com/ChanseyIsTheBest/renut-nx), [katamari-nx](https://github.com/ChanseyIsTheBest/katamari-nx) y [blur-nx](https://github.com/ChanseyIsTheBest/blur-nx).
- [viblivion](https://github.com/new-coke/viblivion), de new-coke, [tekken6-nx](https://github.com/xsaja/tekken6-nx), de xsaja, y [NVRS-NX](https://github.com/Lau5555/NVRS-NX), de Lau5555.

**Para las pruebas**
- [sys-botbase](https://github.com/olliz0r/sys-botbase), de olliz0r, [nx-hbmenu](https://github.com/switchbrew/nx-hbmenu), de switchbrew, y [Eden](https://eden-emu.dev).

Estos proyectos no tienen relación con NoXblivion. ¿Falta alguien? Abre una incidencia, por favor.
