<p align="center"><img src="switch/icono/icono_1024.png" width="256" alt="NoXblivion"></p>

# NoXblivion 1.0

Unofficial native **Nintendo Switch** (CFW) port of **The Elder Scrolls IV: Oblivion (Xbox 360)**, made by static recompilation.
Author: **Jorgespfear**. [Versión en español](README.md)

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

Used as **behaviour reference** (documentation and ideas): [Xenia](https://github.com/xenia-project/xenia), [NXOblivion](https://github.com/nxoblivion/NXOblivion), ReXGlue/reNut and [viblivion](https://github.com/new-coke/viblivion). Thanks to their authors. The settings window font is Ubuntu (UFL 1.0).

## What sets it apart

Some of these, such as adaptive resolution, exist in other ports in their own way.

- **A different game build:** works with a `default.xex` that NXOblivion does not accept (and vice versa).
- **GPU approach:** interprets the Xenos GPU commands and translates the shaders, instead of hooking Direct3D functions (NXOblivion) or using rebuilt PC code (viblivion).
- **Settings window at start-up**, English and Spanish: draw distances, objects, shadows, resolution, sharpness, vsync, 20–60 fps limit, fps counter and presets.
- **Dynamic resolution driven by the real GPU load** (50–100 %) with FSR 1.0-style upscaling; menus and text are always full resolution.
- **Selectable game language** without touching the original files (`oblivion/idiomas/<name>`).
- **No fixed 30 fps cap**, up to 60 where the console allows it.
- **Heavily optimised for the Switch CPU:** profile-guided build, direct guest memory access, registers as locals, inlined leaf functions.
- **Shader cache on the SD card.** Also runs on PC (Linux/WSL) for debugging.

## Required game version

**Only this executable** is supported:

| | |
| --- | --- |
| Platform | Xbox 360, **disc 1 of the 2-disc edition** |
| Title ID / Media ID | `425307D1` / `067DF6B5` (version 0.0.0.5) |
| `default.xex` size | 11,382,784 bytes |
| `default.xex` SHA-1 | `ba3a9b78c9d1e481f5b97a8e52891ac2e750b2bf` |
| `default.xex` SHA-256 | `634dd8a253da30242b8770c658c3bd4374d052e8660eaaa6a1cb3f83e94e1469` |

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

## Building

Linux or WSL with `git`, `cmake`, `ninja`, `clang` (15+), `python3` and devkitPro (`switch-dev switch-mesa switch-sdl2 switch-ffmpeg deko3d`):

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

The result is `work/switch/oblivion.nro`. Known issues and measured performance are in the [Spanish README](README.md#estado).
