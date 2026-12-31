// 30FJ: 82408B78 (cuanta luz le da a un personaje, f1) recorre la lista de luces de la propiedad con un iterador guardado en ella (+528),
// que el pintor esta moviendo y rehaciendo. Mientras el pintor pinta se devuelve el ultimo valor de ese personaje.
// 30FS: ese valor no caduca mientras pinta: a partir de 30 fotogramas se recalcula en el cambio de fotograma (pintor libre), y nunca
// se da uno de 60 o mas. OBLIVION_ESCALON_LUZVALOR=0 vuelve a esperar al pintor a los 30
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <unordered_map>
#include "guest.h"
#include "escalon.h"

extern "C" PPC_FUNC(__imp__sub_82408B78);
namespace {
struct Luz { double v; unsigned fot; bool pend = false; };
struct Clave { uint32_t r3, r4, r5; bool operator==(const Clave& o) const { return r3 == o.r3 && r4 == o.r4 && r5 == o.r5; } };
struct Mezcla { size_t operator()(const Clave& c) const { return ((uint64_t)c.r3 << 32 | c.r4) * 0x9E3779B97F4A7C15ull + c.r5; } };
std::unordered_map<Clave, Luz, Mezcla> g_t;   // solo el hilo del juego
unsigned g_fot = 0;
long g_guardado = 0, g_calculado = 0, g_espera = 0, g_refrescado = 0;
const bool kValor = [] { const char* e = std::getenv("OBLIVION_ESCALON_LUZVALOR"); return !e || std::atoi(e) != 0; }();
struct Refresco { Clave c; uint32_t vt3, vt4; };
std::vector<Refresco> g_ref;
}
void EscLuzFot(PPCContext& ctx, uint8_t* base)   // frontera de cada fotograma, sin nadie pintando
{
    if (++g_fot % 600 == 0 && g_guardado + g_espera) std::fprintf(stderr, "[luces] 82408B78: %ld guardadas, %ld calculadas, %ld con espera, %ld recalculadas en la frontera; %zu personajes\n", g_guardado, g_calculado, g_espera, g_refrescado, g_t.size());
    if (g_t.size() > 2048) g_t.clear();
    if (g_ref.empty()) return;
    const uint32_t csr = ctx.fpscr.getcsr();
    for (const Refresco& r : g_ref)
    {   // el personaje sigue siendo el mismo (se pidio en el fotograma que acaba de terminar)
        if (!GuestIsCommitted(r.c.r3) || !GuestIsCommitted(r.c.r4) || GLoad32(r.c.r3) != r.vt3 || GLoad32(r.c.r4) != r.vt4) continue;
        PPCContext c = ctx; c.r3.u64 = r.c.r3; c.r4.u64 = r.c.r4; c.r5.u64 = r.c.r5;
        __imp__sub_82408B78(c, base);
        g_refrescado++; g_t[r.c] = {c.f1.f64, g_fot};
    }
    g_ref.clear();
    ctx.fpscr.setcsr(csr);
}
void EscLuzVacia() { g_t.clear(); g_ref.clear(); }   // menus, cargas y demas en serie

PPC_FUNC(sub_82408B78)
{
    if (!g_escActivo || !EscHiloJuego()) { __imp__sub_82408B78(ctx, base); return; }
    const Clave c{ctx.r3.u32, ctx.r4.u32, ctx.r5.u32 & 0xFF};
    if (EscPintorPinta())
    {
        const auto it = g_t.find(c);
        if (it != g_t.end() && g_fot - it->second.fot < (kValor ? 60u : 30u))
        {
            if (kValor && g_fot - it->second.fot >= 30 && !it->second.pend) { it->second.pend = true; g_ref.push_back({c, GLoad32(c.r3), GLoad32(c.r4)}); }
            g_guardado++; ctx.f1.f64 = it->second.v; return;
        }
        g_espera++; ESC_TOCA("82408B78");
    }
    __imp__sub_82408B78(ctx, base);
    g_calculado++; g_t[c] = {ctx.f1.f64, g_fot};
}
