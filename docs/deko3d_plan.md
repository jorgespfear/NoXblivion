# Motor gráfico deko3d para la Switch: plan

Decidido el 2026-11-30, tras medir en la consola (relojes de serie):
- la GPU tarda ~200 ms por fotograma;
- el hilo de la GPU pasa la mitad del tiempo dentro de Mesa/nouveau (presentación, esperas, validación por dibujo);
- cada shader se compila en cada partida (Mesa no puede guardar binarios: `GL_NUM_PROGRAM_BINARY_FORMATS` = 0).

Referencia: el port de Tekken 6 (github xsaja/tekken6-nx, GPL-3: solo ideas) dibuja con deko3d y guarda los shaders compilados en la SD.

## Qué hay ya (29DQ)
- **uam dentro del programa:** `tools/build_uam_switch.sh` construye `work/switch/libuam.a` y la herramienta del PC (`work/uam/build-host/uam`).
  - Parte de la fuente oficial (github devkitPro/uam, zlib + Mesa MIT, commit 5a5afc2) con `patches/uam-dksh-memoria.patch`, que da el DKSH en memoria.
  - Los ~3000 símbolos de Mesa que chocan con libEGL se renombran con el prefijo `uam_` mientras convivan los dos motores.
  - API: `UamCompile(stage, glsl, out)` (`runtime/switch_uam.h`). No es seguro con varios hilos.
  - Prueba (`OBLIVION_UAMTEST=1`): un shader pequeño en 231 ms en Eden.
- Nuestro GLSL compila con uam añadiendo `binding` explícitos a los bloques uniformes y a los samplers, y pasando `uSwz[16]` a un bloque uniforme. Se probó con `ps_E8479165` (DKSH de 9,5 KB en 25 ms en el PC).
- libdeko3d enlazada (`-ldeko3d`). Ejemplos en `/opt/devkitpro/examples/switch/graphics/deko3d/deko_examples`.

## Interfaz que debe dar el motor nuevo
Es lo que `gpu_soft.cpp` usa de `glr::`:
- `Init`, `FrameStart`, `Draw`, `DrawIdx`, `DrawVS`;
- `ResolveRT`, `FlushAddr`, `DropRT`, `Invalidate`, `IsShadowTarget`;
- `PresentDirect`, `ShowPixels`, `ReadFront`, `PresentAsync(+Reset)`, `PresentThreaded`, `Readback`, `DumpColor`;
- `HashV`, `g_ok`, `g_failWhy`, los contadores `g_ms*` y `kMaxAttr`/`kShW`/`kShH`.

Plan: `runtime/gpu_dk_impl.h` (espacio de nombres `dkr`) con esa misma interfaz. El generador de shaders (`GenFS`/`GenVS`/`Emit*`, puro texto) pasa a una cabecera común para los dos motores. Se elige el motor con `OBLIVION_RENDER=deko3d` (OpenGL sigue de reserva hasta que el nuevo lo iguale).

## Piezas
1. **Shaders.**
   - Generador común. Variante deko3d: `#version 460`, bloques `std140` con `binding`, samplers con `binding`, `uSwz` en un bloque.
   - Los vértices desde un búfer de textura (`usamplerBuffer`, igual que ahora).
   - Compilación con uam en un hilo propio (pila de 8 MB); hasta tenerlo, el dibujo se salta (como Tekken).
   - **Caché en la SD:** `sdmc:/oblivion/cache/dksh.bin`, clave = hash del GLSL + versión del generador.
   - **Precompilado opcional:** lista de shaders que el juego usa (PC o consola) → `uam` del PC → mismo fichero de caché.
2. **Memoria.** Bloques `dk::MemBlock`:
   - imágenes (GPU);
   - código (shaders);
   - datos visibles por la CPU (anillos por fotograma para constantes, vértices e índices, con `DkFence` para reutilizarlos).
3. **Órdenes.** Un `dk::CmdBuf` por tramo; se envía en cada resolve que la CPU necesita leer y en cada presentación.
4. **Destinos de dibujo.** Color `DkImageFormat_RGBA16_Float` (o RGBA16) y profundidad `Z32F_S8`.
   - Resolve = copia de imagen a imagen o a búfer lineal.
   - Lectura por la CPU = copia a búfer + espera a la `DkFence`.
5. **Texturas.** `DkImage` + descriptores (`DkImageDescriptor`/`DkSamplerDescriptor`) enlazados por dibujo. Se reutilizan la conversión de formatos actual y la ruta rápida de los vídeos; la subida va por un búfer de paso + `copyBufferToImage`.
6. **Estado.** `RasterizerState`, `ColorState`, `ColorWriteState`, `DepthStencilState` y `BlendState` desde los registros, como en `PrepState`.
7. **Presentación.** `dk::Swapchain` sobre `nwindowGetDefault()`: blit del frontbuffer, o subida del fotograma de memoria (vídeos).

## Orden de trabajo (cada paso se prueba en Eden; lo importante, en la consola)
1. Arranque deko3d, swapchain, borrado y presentación; `ShowPixels` (los vídeos se ven con deko3d).
2. Generador común + variante deko3d + hilo de compilación + caché en la SD.
3. Dibujos con vértices en la GPU (`DrawVS`), texturas, estado y destinos (los menús se ven).
4. Resolves, lecturas por la CPU, sombras, agua (el juego se ve).
5. Medir en la consola y comparar con OpenGL (~200 ms de GPU y la mitad del hilo de la GPU dentro de Mesa).

Después, sin depender de deko3d:
- el cuarto núcleo (forwarder de Sphaira con espacio de 39 bits, como Tekken);
- LTO/PGO;
- shaders más ligeros (`fsw`/`mulx`, formatos de 32 bits).
