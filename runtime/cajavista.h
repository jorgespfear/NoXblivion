// 30GI: descartar con la caja exacta del modelo lo que queda fuera de la vista actual (V) o de la piramide de la luz en la 266 (L).
// La caja la saca el hilo de la GPU de los vertices la primera vez que dibuja la geometria (registros que no existen en la cola) y solo
// vale en la pareja (pasada, camara) en la que se ha visto que el sombreador no mueve los vertices y que c0..c3 = VP de la camara * mundo.
// V solo con la camara en marcha (quieta, tapados ya lo aprende y la prueba costaria mas que lo que quita). Antes de la caja, la esfera.
// OBLIVION_CAJA_VISTA (1; 0 = como antes; necesita los tapados encendidos). OBLIVION_CAJA_LOG=1: cada 100 fotogramas.
// -DNOX_CAJA_AUDIT + OBLIVION_CAJA_AUDIT=1: no quita nada y mide con consultas de pixeles lo que habria quitado (tiene que salir a cero).
#pragma once
#include <atomic>
#include <cstdint>
#include <string>
#include "tapados.h"
#include "repdib.h"
// (registros propios de la cola: 7F00 tapados, 7F01 sombras_audit, 7F03 repdib, 7F10-7F13 estos. Con 7F03 cada peticion disparaba una repeticion falsa)
constexpr uint32_t kRegCajGeo = 0x7F10, kRegCajPase = 0x7F11, kRegCajHueco = 0x7F12, kRegCajCls = 0x7F13;
static_assert(kTapReg < kRegCajGeo && kRepReg < kRegCajGeo);
extern const bool g_cajOn, g_cajLog;
constexpr bool g_cajAud = false;
// por que una geometria no tiene caja que valga
enum { CA_V = 0, CA_SINCAJA, CA_MUEVE, CA_MATRIZ, CA_DATOS, CA_CAMBIA };

// ---- tabla de cajas: escribe solo el hilo de la GPU, lee el del juego ----
constexpr uint32_t kCajN = 8192, kCajVer = 16;
struct CajaGeo
{
    std::atomic<uint32_t> geo{0}, seq{0}, uso{0};   // seq impar: se esta escribiendo
    uint32_t data = 0, nv = 0, bnd[4] = {};          // NiGeometryData, numero de vertices y su esfera de modelo (tal cual, en el orden del juego)
    float mn[3] = {}, mx[3] = {};
    bool hayCaja = false;
    std::atomic<uint32_t> malo{0};                   // causa que la anula entera (0 = ninguna)
    std::atomic<uint32_t> ver[kCajVer] = {};         // pasada | camara<<16; bits 28-31: 0 = comprobada, si no la causa por la que no vale ahi
};
extern CajaGeo g_caj[kCajN];
inline uint32_t CajCam(uint32_t cam) { return (((cam * 2654435761u) >> 20) & 0xFFF) << 16; }
struct CajVista { float m[16]; };   // VP de la camara (filas)
extern CajVista g_cajVista[64];

// ---- hilo del juego (cajavista.cpp) ----
struct CajPide { bool fuera = false, aprende = false; };
void CajaNuevaVista();                                  // cada vez que entra una vista (82782B10)
CajPide CajaPrueba(const uint8_t* base, uint32_t geo, uint32_t pase, uint32_t cam, uint32_t fot);                  // V
CajPide CajaLuz(const uint8_t* base, uint32_t geo, uint32_t luz, uint32_t cam, uint32_t fot);                      // L (pasada 266)
bool CajaCupo(uint32_t geo, uint32_t pase, uint32_t cam, uint32_t fot);   // como mucho 8 peticiones de caja por fotograma
uint32_t CajaHueco(const uint8_t* base, uint32_t cam);  // apunta la VP de la vista; 0 = ya apuntada
void CajaInforme(uint32_t fot);

// ---- hilo de la GPU ----
extern std::atomic<uint64_t> g_cajAprN, g_cajAprNs, g_cajAprMax, g_cajAprV, g_cajDib;   // lo que cuesta aprender y dibujos de la GPU (con OBLIVION_CAJA_LOG)
bool CajaRigido(const std::string& glsl);               // la posicion del sombreador sale solo de la posicion del vertice y de c0..c3 (y literales)
