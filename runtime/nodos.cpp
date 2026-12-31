// 30EA-30EC: recorridos del arbol de la escena que se repiten miles de veces por fotograma (hilo del juego).
//  - 30EA, sub_8259EE58 = NiNode::Display: por cada hijo no oculto llama a sub_82594CE8 -> recorte (sub_825A3108: esfera contra planos) -> Display del
//    hijo. Aqui el bucle, la prueba (la misma cuenta que la de debug_hooks.cpp, 29HQ) y los nodos dentro de nodos van seguidos, sin llamadas por medio.
//  - 30EB, sub_822C5660 = ¿es de esta clase? (NiRTTI): recorre la cadena de clases; depende solo de la tabla virtual y la clase: se guarda.
//  - 30EC, sub_82594B08 = actualizar los nodos animados de cada zona (arboles sobre todo): despues sube hasta la raiz de la escena uniendo otra vez las
//    esferas de todos los hijos de cada nodo. Si la esfera del nodo no ha cambiado, no hace falta: se sube 1 de cada 8 fotogramas.
// OBLIVION_NODOS: 0 original, 1 normal, 2 comprobar (30EB y 30EC contra el original, linea [nodos]).
#include "guest.h"
#include "tapados.h"
#include "pide.h"
#include "escalon_manos.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
bool g_nodosOn = true;
extern "C" PPC_FUNC(__imp__sub_8259EE58);
extern "C" PPC_FUNC(__imp__sub_822C5660);
extern "C" PPC_FUNC(__imp__sub_82594B08);
namespace
{
const int kNodos = [] { const char* e = std::getenv("OBLIVION_NODOS"); return e ? std::atoi(e) : 1; }();
inline double LD(const uint8_t* base, uint32_t a) { const uint32_t u = PPC_LOAD_U32(a); float f; std::memcpy(&f, &u, 4); return f; }
void Muestra(PPCContext& ctx, uint8_t* base, uint32_t nodo, uint32_t cu);
// 30FL: esfera de un nodo (+264); el pintor, tras la suelta, la del arbol en primera persona sale de la copia (L la pone a 0 mientras la rehace)
inline const uint8_t* Copiada(uint32_t ob) { return __builtin_expect(HayManos(), 0) ? EscManoEsfera(ob) : nullptr; }
inline double LDE(const uint8_t* base, const uint8_t* e, uint32_t ob, uint32_t o)
{
    if (__builtin_expect(!e, 1)) return LD(base, ob + 264 + o);
    uint32_t u; std::memcpy(&u, e + o, 4); u = __builtin_bswap32(u); float f; std::memcpy(&f, &u, 4); return f;
}
inline void Llama(PPCContext& ctx, uint8_t* base, uint32_t fn, uint32_t r3, uint32_t r4)
{
    const uint32_t r1 = ctx.r1.u32; const uint64_t lr = ctx.lr;
    PPC_STORE_U32(r1 - 112, r1); ctx.r1.u32 = r1 - 112; ctx.r3.u64 = r3; ctx.r4.u64 = r4;
    PPC_CALL_INDIRECT_FUNC(fn);
    ctx.r1.u32 = r1; ctx.lr = lr;
}
inline void Ver(PPCContext& ctx, uint8_t* base, uint32_t ob, uint32_t cu)
{
    const uint32_t fn = PPC_LOAD_U32(PPC_LOAD_U32(ob) + 124);
    if (fn == 0x8259EE58u) Muestra(ctx, base, ob, cu); else Llama(ctx, base, fn, ob, cu);
}
inline void Recorta(PPCContext& ctx, uint8_t* base, uint32_t ob, uint32_t cu)
{
    const uint32_t mask0 = PPC_LOAD_U32(cu + 140);
    if (!mask0) { Ver(ctx, base, ob, cu); return; }
    // 30FL: el arbol en primera persona, tras la suelta, no se recorta por pantalla (los planos son de la camara viva, que L ya ha movido)
    if (__builtin_expect(HayManos(), 0) && EscManoArbol(ob)) { PPC_STORE_U32(cu + 140, 0); Ver(ctx, base, ob, cu); PPC_STORE_U32(cu + 140, mask0); return; }
    const double ox = LD(base, ob + 264), oy = LD(base, ob + 268), oz = LD(base, ob + 272), rad = LD(base, ob + 276);
    uint32_t m = mask0;
    for (uint32_t i = 0; i < 6; i++)
    {
        if (!(m >> i & 1)) continue;
        const uint32_t pl = cu + 44 + 16 * i;
        const double f9 = (double)(float)(LD(base, pl) * ox), f6 = (double)(float)(LD(base, pl + 8) * oz + f9), f5 = (double)(float)(oy * LD(base, pl + 4) + f6);
        const double dist = (double)(float)(f5 - LD(base, pl + 12));
        if (dist <= -rad) return;          // fuera
        if (dist >= rad) m &= ~(1u << i);   // la esfera entera dentro de este plano: los hijos no lo miran
    }
    if (m != mask0) PPC_STORE_U32(cu + 140, m);
    Ver(ctx, base, ob, cu);
    PPC_STORE_U32(cu + 140, mask0);
}
void Muestra(PPCContext& ctx, uint8_t* base, uint32_t n, uint32_t cu)
{
    if (LDE(base, Copiada(n), n, 12) == 0.0) return;
    if (__builtin_expect(Apunta(), 0)) EscPostApunta(base, n);   // 30FQ
    const uint32_t r1 = ctx.r1.u32; PPC_STORE_U32(r1 - 128, r1); ctx.r1.u32 = r1 - 128;
    const bool pide = PideHay();   // 30EK: 4 hijos por delante la esfera y los punteros; 2 por delante, lo que cuelga de ellos
    if (pide) for (uint32_t i = 0, c = PPC_LOAD_U16(n + 522), t = PPC_LOAD_U32(n + 516); i < c && i < 4; i++) if (const uint32_t h = PPC_LOAD_U32(t + 4 * i)) { PideEsfera(h); Pide(h); Pide(h + 512); }
    for (uint32_t i = 0; i < PPC_LOAD_U16(n + 522); i++)
    {
        if (pide)
        {
            const uint32_t c = PPC_LOAD_U16(n + 522), t = PPC_LOAD_U32(n + 516);
            if (i + 4 < c) if (const uint32_t h = PPC_LOAD_U32(t + 4 * i + 16)) { PideEsfera(h); Pide(h); Pide(h + 512); }
            if (i + 1 < c) if (const uint32_t h = PPC_LOAD_U32(t + 4 * i + 4)) if ((h & 4095) < 4096 - 532) { Pide(PPC_LOAD_U32(h + 512)); Pide(PPC_LOAD_U32(h + 516)); Pide(PPC_LOAD_U32(h + 528)); }
        }
        const uint32_t h = PPC_LOAD_U32(PPC_LOAD_U32(n + 516) + 4 * i);
        if (!h || (PPC_LOAD_U16(h + 256) & 1)) continue;
        const uint32_t fn = PPC_LOAD_U32(PPC_LOAD_U32(cu) + 4);
        if (fn == 0x825A3108u) Recorta(ctx, base, h, cu); else Llama(ctx, base, fn, cu, h);
    }
    ctx.r1.u32 = r1;
}
std::atomic<uint64_t> g_clase[1024];   // tabla virtual << 32 | clase | 2 | resultado
std::atomic<long> g_n[6];   // 30EC: llamadas, sin subir; (modo 2) 30EC distintas; 30EB comprobadas, distintas
inline void B16(const uint8_t* base, uint32_t a, uint8_t* o) { std::memcpy(o, base + a, 16); }
}
PPC_FUNC(sub_8259EE58) { if ((!kNodos || !g_nodosOn) && !Copiada(ctx.r3.u32) && !Apunta()) { __imp__sub_8259EE58(ctx, base); return; } Muestra(ctx, base, ctx.r3.u32, ctx.r4.u32); }
PPC_FUNC(sub_822C5660)
{
    if (!kNodos || !g_nodosOn) { __imp__sub_822C5660(ctx, base); return; }
    const uint32_t vt = PPC_LOAD_U32(ctx.r3.u32), cl = ctx.r4.u32;
    std::atomic<uint64_t>& e = g_clase[((vt >> 2) * 2654435761u ^ (cl >> 2) * 40503u) >> 22];
    const uint64_t v = e.load(std::memory_order_relaxed), clave = (uint64_t)vt << 32 | cl | 2u;
    const bool hay = (v & ~1ull) == clave && !(cl & 3);
    if (hay && kNodos != 2) { ctx.r3.u64 = v & 1; return; }
    __imp__sub_822C5660(ctx, base);
    const uint32_t r = ctx.r3.u32 & 1;
    if (hay) { g_n[3]++; if ((v & 1) != r) g_n[4]++; }
    if (!(cl & 3)) e.store(clave | r, std::memory_order_relaxed);
}
extern "C" PPC_FUNC(NodImp_82594B08)
{
    if (!kNodos || !g_nodosOn) { __imp__sub_82594B08(ctx, base); return; }
    const uint32_t n = ctx.r3.u32, fot = g_tapFot.load(std::memory_order_relaxed), r1 = ctx.r1.u32; const uint64_t lr = ctx.lr;
    uint8_t a[16], b[16]; B16(base, n + 264, a);
    PPC_STORE_U32(r1 - 96, r1); ctx.r1.u32 = r1 - 96;
    PPC_CALL_INDIRECT_FUNC(PPC_LOAD_U32(PPC_LOAD_U32(n) + 100));
    B16(base, n + 264, b);
    const uint32_t p = PPC_LOAD_U32(n + 260);
    const long c = ++g_n[0]; bool salta = !std::memcmp(a, b, 16) && ((n >> 6) + fot) % 8;
    if (salta) g_n[1]++;
    if (p && (!salta || kNodos == 2))
    {
        uint8_t v[16][16], w[16]; uint32_t q = p; int k = 0;
        if (salta) for (; q && k < 16; q = PPC_LOAD_U32(q + 260)) B16(base, q + 264, v[k++]);
        ctx.r3.u64 = p; PPC_CALL_INDIRECT_FUNC(PPC_LOAD_U32(PPC_LOAD_U32(p) + 148));
        if (salta) { bool mal = false; q = p; for (int i = 0; i < k; i++, q = PPC_LOAD_U32(q + 260)) { B16(base, q + 264, w); mal |= std::memcmp(w, v[i], 16) != 0; } if (mal) g_n[2]++; }
    }
    ctx.r1.u32 = r1; ctx.lr = lr;
    if (kNodos == 2 && c % 20000 == 0) std::fprintf(stderr, "[nodos] zonas %ld, sin subir %ld, habrian cambiado algo %ld; clases comprobadas %ld, distintas %ld\n", c, g_n[1].load(), g_n[2].load(), g_n[3].load(), g_n[4].load());
}
#ifndef NOX_FASES   // con el medidor de fases la envuelve fases.cpp
PPC_FUNC(sub_82594B08) { NodImp_82594B08(ctx, base); }
#endif
