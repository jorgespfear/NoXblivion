// Nucleo deko3d (API propia de la GPU de la Switch): dispositivo, cola, memoria, ordenes y pantalla. Ver docs/deko3d_plan.md.
// Lo usan dk_core.cpp (fotogramas desde memoria) y dkgl.cpp (las funciones de OpenGL del motor, hechas con deko3d).
// Todo desde el hilo de la GPU (deko3d no es seguro con varios hilos sobre el mismo buffer de ordenes).
#pragma once
#ifdef __SWITCH__
#include <cstdint>
#include <deko3d.hpp>

namespace dkc
{
bool Enabled();                                              // OBLIVION_RENDER=deko3d
bool Init();                                                 // se llama sola la primera vez; false si deko3d no arranca
bool ShowPixels(const uint32_t* argb, uint32_t w, uint32_t h);   // fotograma en memoria (ARGB8888, fila 0 arriba) a la pantalla

// ---- servicios para dkgl ----
dk::Device Dev();
dk::CmdBuf Cmd();                                            // buffer de ordenes en grabacion (se amplia solo)
uint64_t SubNo();                                            // numero del envio en grabacion
uint64_t Submit();                                           // envia lo grabado; devuelve su numero
bool WaitSub(uint64_t n, int64_t timeoutNs = -1);            // espera a que la GPU termine el envio n (lo envia si hace falta)
bool SubDone(uint64_t n);                                    // ya terminado (sin esperar)
// memoria transitoria (CPU escribe, GPU lee) valida hasta que la GPU termine el envio en curso
bool Transient(uint32_t size, uint32_t align, uint8_t*& cpu, DkGpuAddr& gpu);
// bloque propio (texturas, buferes persistentes, shaders); DestroyLater lo libera cuando la GPU ya no lo use
dk::MemBlock MakeBlock(uint32_t size, uint32_t flags);
extern double g_msRoom, g_msBlk; extern long g_nBlk;   // 29ID
void DestroyLater(dk::MemBlock b);
// 29IE: memoria de imagenes (texturas y destinos de dibujo): las de hasta 1 MB salen de bloques de 16 MB repartidos aqui (crear un
// bloque por textura costaba de 0,6 a 3,6 ms segun avanzaba la partida); las grandes, bloque propio. FreeLater: cuando la GPU acabe.
struct Slab;
struct ImgMem { dk::MemBlock blk; uint32_t off = 0, size = 0; Slab* slab = nullptr; explicit operator bool() const { return (bool)blk; } };
ImgMem AllocImg(uint32_t size, uint32_t align);
void FreeLater(ImgMem& m);                                   // la deja vacia
// pantalla
int AcquireFb(dk::Image*& img);                              // imagen de la pantalla del fotograma actual (la pide una vez)
extern bool g_dmOn; extern int g_dmEscala; extern uint32_t g_dmVs, g_dmPs;   // 30AM: OBLIVION_DKPASADAS=2: tiempo de la GPU por dibujo
void DrawMark(uint32_t kind, uint32_t count);                // 30AM: tras un dibujo (0), copia (1) o borrado (2)
void PassMark(uint32_t w, uint32_t h, bool color, bool depth);   // 30AK: marca de tiempo de la GPU al cambiar de destino (OBLIVION_DKPASADAS)
void SubmitBeforeAcquire();                                  // 29GW: envia lo dibujado y luego pide la imagen de la pantalla
void Present();                                              // envia y presenta lo dibujado en ella
extern uint32_t g_outW, g_outH;                              // 30AW: tamano de las imagenes de la pantalla (OBLIVION_SALIDA)
bool Docked();                                               // en la base
bool SetOutput(uint32_t w, uint32_t h);                      // entre fotogramas: rehace las imagenes de la pantalla a otro tamano
extern double g_msPres, g_msAcq, g_msFenceRing, g_msFenceOther, g_msRead, g_msCola;   // 29EG: esperas medidas (las suma dkgl)
extern uint64_t g_nBarreras, g_nBarDibujo, g_nSubidas, g_nBarK[8];   // 29HB: barreras completas (todas / las de subir texturas) y subidas de textura
}
#endif
