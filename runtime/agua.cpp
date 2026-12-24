// 30DT: las olas del agua, solo si hay agua. sub_821CFB78 = TESWaterSystem::UpdateWaterDisplacementSimulation (r3 = sistema): dibuja cada
// fotograma el mapa de alturas de las olas en una textura (+16) que solo usa el shader del agua (global 0x82B000A8). En la ciudad y en los
// interiores sin agua eran 0,45 ms del hilo del juego, y ademas trabajo de la grafica, para nada. g_aguaFot (tapados.cpp, Decide) = ultimo
// fotograma en que alguna lamina de agua pintaba pixeles o no se sabia (en la ciudad hay laminas bajo las calles: se dibujan y no se ven). Se salta si hace mas de 4, si no llueve (+24 = 0: con lluvia el temporizador
// avanza aqui dentro) y si las texturas (+8, +16) ya existen; aun asi se hace 1 de cada 8, para enterarse de que empieza a llover.
// Al volver a ver agua, el primer fotograma lleva las olas de hace un momento y el siguiente ya las nuevas. OBLIVION_AGUA=0: como el original.
#include "guest.h"
#include "tapados.h"
#include <cstdio>
#include <cstdlib>
uint32_t g_aguaFot = 0;
extern "C" PPC_FUNC(__imp__sub_821CFB78);
PPC_FUNC(sub_821CFB78)
{
    static const bool kOn = [] { const char* e = std::getenv("OBLIVION_AGUA"); return !(e && std::atoi(e) == 0); }();
    static const bool kLog = std::getenv("OBLIVION_AGUA_LOG");
    static uint32_t vez = 0; static long n[2];
    const uint32_t a = ctx.r3.u32, fot = g_tapFot.load(std::memory_order_relaxed);
    const bool salta = kOn && fot - g_aguaFot > 4 && PPC_LOAD_U32(a + 24) == 0 && PPC_LOAD_U32(a + 8) && PPC_LOAD_U32(a + 16) && (++vez & 7);
    n[salta]++;
    if (kLog && (n[0] + n[1]) % 500 == 0) std::fprintf(stderr, "[agua] olas hechas %ld, saltadas %ld; agua vista hace %u fotogramas\n", n[0], n[1], fot - g_aguaFot);
    if (!salta) __imp__sub_821CFB78(ctx, base);
}
