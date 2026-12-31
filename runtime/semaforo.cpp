// 30GO: el gestor de tareas en paralelo (*82A96358) suelta su semaforo (+416) encolando una tarea fija (obj+428, ejecutarla = 825920E0)
// y el pintor (82118EE0) espera a que el hilo ayudante la coja (0,62 ms/fot en Mariko). Sin ninguna otra tarea pendiente, 82591B60 lo
// suelta ahi mismo. OBLIVION_ESCALON_SEMAFORO=0: como antes.
// Cuenta: todo se encola por el metodo +96 (82592118; +76 acaba en el) y todo se ejecuta por 82592348 (saca con 82592060).
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include "guest.h"

extern "C" PPC_FUNC(__imp__sub_82591B60);
extern "C" PPC_FUNC(__imp__sub_825920E0);
extern "C" PPC_FUNC(__imp__sub_82592060);
extern "C" PPC_FUNC(__imp__sub_82592118);
extern "C" PPC_FUNC(__imp__sub_82592348);

namespace {
constexpr uint32_t kGestor = 0x82A96358u;
constexpr uint32_t kFija = 428;                    // la tarea que solo suelta el semaforo
std::atomic<int> g_ajenas{0}, g_fijas{0};          // encoladas (o encolandose) y sin terminar
std::atomic<long> g_directo{0}, g_cola{0}, g_vistas{0}, g_vallas{0};
thread_local uint32_t* t_sacada = nullptr;         // dentro de 82592348: donde apuntar la tarea sacada
bool EsFija(uint32_t tarea) { const uint32_t m = GLoad32(kGestor); return m && tarea == m + kFija; }


void Informa()
{
    const long v = ++g_vallas;
    if (v % 600) return;
    std::fprintf(stderr, "[semaforo] %ld vallas: directo %ld, por la cola %ld, tareas ajenas vistas %ld (pendientes %d, fijas en cola %d)\n",
                 v, g_directo.load(), g_cola.load(), g_vistas.load(), g_ajenas.load(), g_fijas.load());
}
}

PPC_FUNC(sub_82592118)   // +96: encolar (r3 gestor, r5 tarea). Devuelve 0 si la cola esta llena
{
    const bool fija = EsFija(ctx.r5.u32);
    std::atomic<int>& cuenta = fija ? g_fijas : g_ajenas;
    cuenta.fetch_add(1);                          // antes de encolar: tambien cuenta la que se esta encolando
    if (!fija) g_vistas++;
    __imp__sub_82592118(ctx, base);
    if (!(ctx.r3.u32 & 0xFF)) cuenta.fetch_sub(1);
}
PPC_FUNC(sub_82592060)   // saca de una cola
{
    __imp__sub_82592060(ctx, base);
    if (t_sacada && !*t_sacada) *t_sacada = ctx.r3.u32;
}
PPC_FUNC(sub_82592348)   // +84 (hilo ayudante): saca una tarea y la ejecuta
{
    const uint32_t m = ctx.r3.u32;
    uint32_t tarea = 0, *antes = t_sacada;
    t_sacada = &tarea;
    __imp__sub_82592348(ctx, base);
    t_sacada = antes;
    if (tarea && m == GLoad32(kGestor)) (tarea == m + kFija ? g_fijas : g_ajenas).fetch_sub(1);   // ya terminada
}
PPC_FUNC(sub_82591B60)   // valla: soltar el semaforo cuando hayan acabado las tareas de delante
{
    static const bool kDirecto = [] { const char* e = std::getenv("OBLIVION_ESCALON_SEMAFORO"); return !e || std::atoi(e) != 0; }();
    const uint32_t m = GLoad32(kGestor);
    if (!m) { __imp__sub_82591B60(ctx, base); return; }
    constexpr bool kMalo = false;
    if (kDirecto && (kMalo || (g_ajenas.load() == 0 && g_fijas.load() == 0)))
    {
        ctx.r3.u64 = m + kFija;
        __imp__sub_825920E0(ctx, base);           // suelta el semaforo y marca la tarea como hecha
        GStore8(m + 448, 0);
        g_directo++;
    }
    else
    {
        g_cola++;
        __imp__sub_82591B60(ctx, base);
    }
    Informa();
}
