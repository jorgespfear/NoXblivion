// 30CC (medida; solo se compila con EXTRA=-DNOX_FASES): tiempo por fotograma de cada fase del hilo del juego, inclusivo (con lo que llama
// dentro), leido con el contador del procesador. Linea [fases] cada 10 s.
#ifdef NOX_FASES
#include "relojr.h"
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include "guest.h"
namespace
{
struct Fase { const char* n; int64_t t = 0; long c = 0; int prof = 0; };
const void* g_ctxJuego = nullptr; long g_fot = 0; int64_t g_t0 = 0;
inline int64_t Ahora() { return RClk::now().time_since_epoch().count(); }
inline double Ms(int64_t t) { return std::chrono::duration<double, std::milli>(RClk::duration(t)).count(); }
}
#define LISTA(X) X(82118EE0) X(825989E8) X(827876E0) X(82782B10) X(82780E10) X(827815D0) X(821D23F0) X(82119818) X(82785DD8) X(82799B00) \
    X(82431258) X(82430550) X(82417860) X(8215B220) X(822130A8) X(82113388) X(825B0C60) X(825AE250) X(825A3398) X(827E4708) X(827CC218) \
    X(827D04B0) X(8255E490) X(827CC648) X(827E4920) X(822E11D8) X(8215CD20)
#define DECL(a) extern "C" PPC_FUNC(__imp__sub_##a); static Fase f_##a{#a};
LISTA(DECL)
static Fase f_82118A70{"82118A70"}; extern "C" PPC_FUNC(__imp__sub_82118A70);
#define ENVUELVE(a) PPC_FUNC(sub_##a) { \
    if (&ctx != g_ctxJuego) { __imp__sub_##a(ctx, base); return; } \
    f_##a.c++; if (f_##a.prof++) { __imp__sub_##a(ctx, base); f_##a.prof--; return; } \
    const int64_t t = Ahora(); __imp__sub_##a(ctx, base); f_##a.t += Ahora() - t; f_##a.prof--; }
#ifndef SIN_LISTA
LISTA(ENVUELVE)
#endif
// Prueba: 1 de cada 17 dibujos se manda tres veces seguidas con los mismos registros. La 2.a y la 3.a encuentran el codigo, los datos y el
// estado ya puestos: lo que bajan respecto a la 1.a es lo que cuestan las recargas de cache y los cambios de estado.
static long g_dibFot = 0, g_estables = 0;   // fotogramas seguidos con mas de 900 dibujos: solo se repite con la escena pesada ya en marcha
static const bool kRepite = std::getenv("OBLIVION_REPITE") != nullptr;
static int64_t g_rep[3]; static long g_repN = 0, g_repC = 0;
#ifndef SIN_REP
extern "C" PPC_FUNC(__imp__sub_8278EFF8);
PPC_FUNC(sub_8278EFF8)
{
    g_dibFot++; if (&ctx != g_ctxJuego || g_estables < 200 || !kRepite || !f_82782B10.prof ||   /* solo la escena 3D: el marcador suelta su textura al dibujarse */ ++g_repC % 17) { __imp__sub_8278EFF8(ctx, base); return; }
    const PPCContext c = ctx; int64_t t[4]; t[0] = Ahora();
    for (int i = 0; i < 3; i++) { if (i) ctx = c; __imp__sub_8278EFF8(ctx, base); t[i + 1] = Ahora(); }
    for (int i = 0; i < 3; i++) g_rep[i] += t[i + 1] - t[i];
    g_repN++;
}
#endif
PPC_FUNC(sub_82118A70)   // una vez por fotograma
{
    g_ctxJuego = &ctx; g_estables = g_dibFot > 900 ? g_estables + 1 : 0; g_dibFot = 0; const int64_t t = Ahora(); if (!g_t0) g_t0 = t;
    f_82118A70.c++; __imp__sub_82118A70(ctx, base); const int64_t t1 = Ahora(); f_82118A70.t += t1 - t; g_fot++;
    if (Ms(t1 - g_t0) < 10000) return;
    Fase* v[] = {&f_82118A70,
#define PTR(a) &f_##a,
        LISTA(PTR)};
    std::fprintf(stderr, "[fases] %ld fotogramas, %.2f ms por fotograma:", g_fot, Ms(t1 - g_t0) / g_fot);
    for (Fase* f : v) { std::fprintf(stderr, " %s=%.2f/%.0f", f->n, Ms(f->t) / g_fot, (double)f->c / g_fot); f->t = 0; f->c = 0; }
    std::fprintf(stderr, "\n"); g_fot = 0; g_t0 = t1;
    if (g_repN) std::fprintf(stderr, "[repite] %ld dibujos repetidos: 1.a vez %.2f us, 2.a %.2f us, 3.a %.2f us\n", g_repN, 1000 * Ms(g_rep[0]) / g_repN, 1000 * Ms(g_rep[1]) / g_repN, 1000 * Ms(g_rep[2]) / g_repN);
    g_repN = 0; g_rep[0] = g_rep[1] = g_rep[2] = 0;
}
#endif
