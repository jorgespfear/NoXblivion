// 30FK: con «dos nucleos», las manos en primera persona se pintan con huesos y camara del punto de suelta (L ya los esta moviendo)
#pragma once
#include <cstdint>
struct PPCContext;
// 30FT: en vez de thread_local (en la Switch cada lectura llamaba a __aarch64_read_tp) se guarda que hilo lo tiene puesto
#include <atomic>
#ifndef __SWITCH__
#include <pthread.h>
#endif
inline uintptr_t HiloYo()
{
#ifdef __SWITCH__
    uintptr_t v; asm("mrs %0, tpidrro_el0" : "=r"(v)); return v;   // bloque TLS del hilo: distinto en cada uno
#else
    return (uintptr_t)pthread_self();
#endif
}
extern std::atomic<uintptr_t> g_manosHilo, g_apuntaHilo;   // 0 = nadie
inline bool HayManos() { return HiloYo() == g_manosHilo.load(std::memory_order_relaxed); }   // solo en el pintor, de la suelta al final, y si hay copia
inline bool Apunta() { return HiloYo() == g_apuntaHilo.load(std::memory_order_relaxed); }
inline void PonMarca(std::atomic<uintptr_t>& g, bool si)   // como con thread_local: un hilo solo quita la suya
{
    if (si) g.store(HiloYo(), std::memory_order_relaxed);
    else if (g.load(std::memory_order_relaxed) == HiloYo()) g.store(0, std::memory_order_relaxed);
}
const uint8_t* EscMano(uint32_t nodo);            // mundo (+352, 64 bytes como en el juego) copiado en la suelta, o nulo
const uint8_t* EscManoEsfera(uint32_t nodo);      // 30FL: esfera (+264, 16 bytes) copiada en la suelta, o nulo
void EscManoHuesos(uint8_t* base, uint32_t piel, uint32_t lista, uint32_t n, const uint8_t** m);   // 30FQb
bool EscManoArbol(uint32_t nodo);                  // 30FL: nodo copiado del arbol en primera persona (no camara)
void EscManosSuelta(uint8_t* base, const PPCContext& pintor);  // en EscSuelta, con el juego parado
// 30FQ: posturas. Con Apunta(), el recorrido de la escena principal apunta los personajes; en la suelta se copia su arbol
void EscPostEmpieza();                            // al entrar en el recorrido principal (pone Apunta() si esta encendido)
void EscPostApunta(uint8_t* base, uint32_t nodo); // por cada nodo recorrido
void EscManosFin();                               // el pintor ha acabado
void EscManosDibuja(PPCContext& ctx, uint8_t* base, void (*f)(PPCContext&, uint8_t*));  // dibujo de una geometria
void EscManosOriginal();                          // una malla con copia se ha ido a la version original (se cuenta)
