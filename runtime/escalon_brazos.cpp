// 30GE: con dos nucleos el pintor, ya soltado el juego, oculta los brazos en primera persona (bit 0 de nodo+256), pinta el
// mundo y los vuelve a mostrar (sub_82118EE0; tambien la sombra, sub_82119818). El juego (L) lo veia a medias:
//  - cambio de cuerpo (sub_82422688): el pintor deshacia lo que L acababa de poner y quedaban los dos cuerpos (4 brazos), y al
//    volver se veia la cabeza por dentro. L espera al pintor antes de entrar (casi nunca se llama sin cambiar de persona).
//  - sub_8219C8B0 (animacion) y sub_8242E6A0 leian "brazos ocultos" siempre: se les da el bit de antes de pintar (tools/brazos.py).
// OBLIVION_ESCALON_BRAZOS=0 lo apaga; OBLIVION_BRAZOS_PRUEBA=1 cuenta los fotogramas con los dos cuerpos igual y las lecturas mal.
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include "guest.h"
#include "escalon.h"

bool EscHiloJuego();
bool EscPintorPinta();
extern "C" PPC_FUNC(__imp__sub_82422688);

namespace
{
const bool kArregla = !std::getenv("OBLIVION_ESCALON_BRAZOS") || std::atoi(std::getenv("OBLIVION_ESCALON_BRAZOS"));
const bool kPrueba = std::getenv("OBLIVION_BRAZOS_PRUEBA") != nullptr;
constexpr uint32_t kJugador = 0x82B05140;   // +1488 = arbol en primera persona, +60 = cuerpo entero
std::atomic<uint32_t> g_brazos{0}, g_bit{0};   // nodo y bit, apuntados con el pintor parado
std::atomic<long> g_fot{0}, g_mal{0}, g_cambios{0}, g_lee{0}, g_leeMal{0};
int g_antes = -1;
bool Vale(uint32_t a) { return a >= 0x40000000 && a < 0x80000000; }
}

// Justo antes de dar la orden de pintar (hilo del juego, pintor parado)
void EscBrazosFoto()
{
    const uint32_t j = GLoad32(kJugador), a = Vale(j) ? GLoad32(j + 1488) : 0, c = Vale(j) ? GLoad32(j + 60) : 0;
    g_brazos.store(Vale(a) ? a : 0, std::memory_order_relaxed);
    if (!Vale(a)) return;
    g_bit.store(g_base[a + 257] & 1, std::memory_order_relaxed);
    if (!kPrueba || !Vale(c)) return;
    const int e = (g_base[a + 257] & 1) * 2 + (g_base[c + 257] & 1);   // 1 = primera persona, 2 = tercera
    const long n = ++g_fot;
    if (e != 1 && e != 2) g_mal++;
    if (e != g_antes) { if (g_antes >= 0) g_cambios++; g_antes = e; std::fprintf(stderr, "[brazos] estado %d (brazos,cuerpo ocultos %d,%d) fot %ld\n", e, e >> 1, e & 1, n); }
    if (n % 500 == 0) std::fprintf(stderr, "[brazos] %ld fot, %ld cambios, %ld con los dos cuerpos igual; lecturas de L con el pintor %ld, %ld mal\n", n, g_cambios.load(), g_mal.load(), g_lee.load(), g_leeMal.load());
}

// v = lo leido en nodo+256 por L
extern "C" uint32_t EscBrazosLee(uint32_t ea, uint32_t v)
{
    const uint32_t a = g_brazos.load(std::memory_order_relaxed);
    if (ea != a + 256 || !a || !EscPintorPinta() || !EscHiloJuego()) return v;
    const uint32_t bien = g_bit.load(std::memory_order_relaxed);
    const uint32_t r = kArregla ? (v & ~1u) | bien : v;
    if (kPrueba) { g_lee++; if ((r & 1) != bien) g_leeMal++; }
    return r;
}

PPC_FUNC(sub_82422688)
{
    if (kArregla) ESC_TOCA("82422688");
    __imp__sub_82422688(ctx, base);
}
