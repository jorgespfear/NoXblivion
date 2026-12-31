// 30FT: pedir a la memoria por adelantado (prfm). OBLIVION_ADELANTA, mascara: 1 = codigo generado (tools/adelanta.py), 2 = atajos propios;
// sin definir = 3; con 16 se alterna cada 10 s encendido y apagado y se apunta en el registro; con 32, cada 4
// fotogramas (33 solo el generado, 34 solo los atajos, 35 los dos; lo no elegido queda apagado). Apagado no hay saltos: la direccion se
// cambia por una fija con una mascara. Las peticiones no fallan nunca; las LECTURAS de adelanto solo en la zona de datos del juego.
#pragma once
#include "guest.h"
extern unsigned long long g_adG, g_adR;   // mascara | fijo << 32 (generado, atajos)
extern uintptr_t g_adHm, g_adHd;          // lo mismo para direcciones propias
inline uint32_t AdelDir(uint32_t a) { const unsigned long long w = g_adR; return (a & (uint32_t)w) | (uint32_t)(w >> 32); }
inline void Adel(uint32_t a) { __builtin_prefetch(g_base + GFOLD(AdelDir(a)), 0, 3); }
inline void AdelH(const void* p) { __builtin_prefetch((const void*)(((uintptr_t)p & g_adHm) | g_adHd), 0, 3); }
inline uint32_t AdelLee(uint32_t a)   // palabra del juego que se va a leer seguro; fuera de la zona (p. ej. nulo) o apagado da 0
{
    const unsigned long long w = g_adR; const uint32_t m = (uint32_t)w, s = 0u - (uint32_t)(a - 0x40000000u < 0x80000000u);
    // la fija (0x82000000, "MZ" 4D5A9000) no puede salir como puntero: la leeria el siguiente nivel
    return GLoad32((((a & s) | (0x82000000u & ~s)) & m) | (uint32_t)(w >> 32)) & s & m;
}
void TapAdelanta(uint32_t geo);                                                    // tapados.cpp: su hueco de Busca
void RepdibAdelanta(uint32_t geo, uint32_t num, uint32_t cam, uint32_t luz0);     // repdib.cpp: su hueco de la tabla
void EscAdelanta(uint32_t nodo);                                                  // escalon_manos.cpp
void AdelantaFotograma();                       // cada VdSwap (tapados.cpp)
void AdelantaMedidas(bool dos, float p, float d, float l);   // cada frontera de fotograma (escalon.cpp); dos = medidas de dos nucleos validas
