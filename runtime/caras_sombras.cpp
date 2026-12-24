// 30DY: sub_82799448 (con sub_82796720 y sub_821AABE0) = por cada luz con sombra, recorre TODA la escena y apunta en la luz las mallas que caen
// dentro de su volumen (a las que les puede caer la sombra). 0,54 ms por sombra en la ciudad, y con 8 sombras, 8 veces. Aqui el recorrido y las
// pruebas esfera-planos van en nativo; las mallas que pasan se entregan a la funcion del juego (sub_82799188), en el mismo orden.
// OBLIVION_SOMBRASNAT: 0 original, 1 nativo, 2 comprobar (nativo en seco contra original: compara las mallas entregadas, linea [sombrasnat]).
// 30DZ: sub_822C28A0 = BSFaceGenNiNode::UpdateAllChildrenMorphData: rehace vertice a vertice la malla de cada cara (gestos, labios, parpadeo),
// tambien la de quien no se ve. Fuera de la vista: 1 de cada 32 fotogramas; a la vista, 1 de cada 2 a mas de kCarasMedia unidades y 1 de cada 4 a
// mas de kCarasLejos. En cuanto se ve despues de no verse se hace en ese fotograma. En menus y conversaciones, siempre. Solo se aplaza la forma de la cara:
// la posicion de la cabeza la hace el que llama. Si se aplaza un cambio se marca nodo+704 (bForceBaseMorph) y el propio juego parte de la malla base
// la proxima vez. OBLIVION_CARASMENOS=0 lo quita; OBLIVION_CARASMENOS_LOG=1.
#include "pide.h"
#include "guest.h"
#include "tapados.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
extern "C" PPC_FUNC(__imp__sub_82799448);
extern "C" PPC_FUNC(__imp__sub_82799188);
extern "C" PPC_FUNC(__imp__sub_822C28A0);
PPC_EXTERN_FUNC(sub_82799188);
PPC_EXTERN_FUNC(sub_822E0A08);
uint32_t GpuSwapCount();
bool g_nuevasOn = true;
namespace
{
const int kSombras = [] { const char* e = std::getenv("OBLIVION_SOMBRASNAT"); return e ? std::atoi(e) : 1; }();
inline float LF(const uint8_t* base, uint32_t a) { const uint32_t u = PPC_LOAD_U32(a); float f; std::memcpy(&f, &u, 4); return f; }
// llamadas virtuales sin argumentos que casi siempre son `blr` (devuelve el objeto), `li r3,0; blr`, o `lis r11; addi r3,r11; blr` (una constante)
struct Fn { uint32_t dir = 0; int tipo = 0; uint32_t k = 0; };   // tipo: 1 el objeto, 2 constante, 3 hay que llamarla
Fn g_fn[256];
uint32_t Virtual(PPCContext& ctx, uint8_t* base, uint32_t obj, uint32_t desp)
{
    const uint32_t f = PPC_LOAD_U32(PPC_LOAD_U32(obj) + desp);
    Fn& e = g_fn[((f >> 2) ^ (f >> 10)) & 255];
    if (e.dir != f)
    {
        const uint32_t a = PPC_LOAD_U32(f), b = PPC_LOAD_U32(f + 4), c = PPC_LOAD_U32(f + 8);
        e.dir = f; e.tipo = 3;
        if (a == 0x4E800020u) e.tipo = 1;
        else if ((a >> 16) == 0x3860 && b == 0x4E800020u) { e.tipo = 2; e.k = (uint32_t)(int32_t)(int16_t)a; }
        else if ((a >> 16) == 0x3D60 && (b >> 16) == 0x386B && c == 0x4E800020u) { e.tipo = 2; e.k = (a << 16) + (uint32_t)(int32_t)(int16_t)b; }
    }
    if (e.tipo == 1) return obj;
    if (e.tipo == 2) return e.k;
    ctx.r3.u64 = obj; PPC_CALL_INDIRECT_FUNC(f); return ctx.r3.u32;
}
struct Luz { uint32_t dir, cam, mascara0; bool planos, todo; float p[6][4], c[3], radio; };
struct Entrega { uint32_t geo, mascara; bool operator==(const Entrega& o) const { return geo == o.geo && mascara == o.mascara; } };
std::vector<Entrega> g_seco, g_orig; bool g_enSeco = false, g_apunta = false; int g_dentro = 0;
long g_n[5];   // luces, nodos, mallas, (modo 2) comparadas, distintas
bool Dentro(const uint8_t* base, const Luz& l, uint32_t obj, uint32_t& m)
{
    if (l.todo) return true;
    const float x = LF(base, obj + 264), y = LF(base, obj + 268), z = LF(base, obj + 272), r = LF(base, obj + 276);
    if (l.planos)
    {
        for (uint32_t i = 0; i < 6; i++)
        {
            if (!(m >> i & 1)) continue;
            const float d = std::fma(l.p[i][0], x, std::fma(l.p[i][2], z, l.p[i][1] * y)) - l.p[i][3];
            if (d <= -r) return false;
            if (d >= r) m &= ~(1u << i);
        }
        return true;
    }
    const float dx = l.c[0] - x, dy = l.c[1] - y, dz = l.c[2] - z;
    return std::sqrt(std::fma(dy, dy, std::fma(dx, dx, dz * dz))) - r < l.radio;
}
void Recorre(PPCContext& ctx, uint8_t* base, const Luz& l, uint32_t obj, uint32_t m)
{
    g_n[1]++;
    if (!Dentro(base, l, obj, m)) return;
    auto baja = [&](uint32_t h) { if (LF(base, h + 276) != 0.0f && !(PPC_LOAD_U16(h + 256) & 1)) Recorre(ctx, base, l, h, m); };
    if (const uint32_t n = Virtual(ctx, base, obj, 8))
    {
        if (Virtual(ctx, base, n, 4) == 0x82A97BF8u)   // NiSwitchNode: solo el hijo elegido
        {
            const int32_t i = (int32_t)PPC_LOAD_U32(n + 644);
            if (i >= 0 && i < (int32_t)PPC_LOAD_U16(n + 522)) if (const uint32_t h = PPC_LOAD_U32(PPC_LOAD_U32(n + 516) + 4 * (uint32_t)i)) baja(h);
            return;
        }
        const bool pide = PideHay();   // 30EK
        if (pide) for (uint32_t i = 0, c = PPC_LOAD_U16(n + 522), t = PPC_LOAD_U32(n + 516); i < c && i < 4; i++) if (const uint32_t h = PPC_LOAD_U32(t + 4 * i)) { PideEsfera(h); Pide(h); }
        for (uint32_t i = 0; i < PPC_LOAD_U16(n + 522); i++)
        {
            const uint32_t t = PPC_LOAD_U32(n + 516);
            if (pide && i + 4 < PPC_LOAD_U16(n + 522)) if (const uint32_t h = PPC_LOAD_U32(t + 4 * i + 16)) { PideEsfera(h); Pide(h); }
            if (const uint32_t h = PPC_LOAD_U32(t + 4 * i)) baja(h);
        }
        return;
    }
    if (const uint32_t geo = Virtual(ctx, base, obj, 16))
    {
        g_n[2]++;
        if (g_enSeco) { g_seco.push_back({geo, m}); return; }
        PPC_STORE_U32(l.dir + 432, m);
        ctx.r3.u64 = l.dir; ctx.r4.u64 = geo; sub_82799188(ctx, base);
    }
}
void Raiz(PPCContext& ctx, uint8_t* base, uint32_t luz, uint32_t obj)
{
    Luz l; l.dir = luz; l.cam = PPC_LOAD_U32(luz + 256); l.mascara0 = PPC_LOAD_U32(luz + 432);
    if (!l.cam) return;
    l.todo = Virtual(ctx, base, l.cam, 4) == 0x82A97B8Cu;
    l.planos = PPC_LOAD_U32(luz + 332) != 0;
    for (uint32_t i = 0; i < 24; i++) l.p[i / 4][i % 4] = LF(base, luz + 336 + 4 * i);
    for (uint32_t i = 0; i < 3; i++) l.c[i] = LF(base, l.cam + 400 + 4 * i);
    l.radio = LF(base, l.cam + 668);
    Recorre(ctx, base, l, obj, l.mascara0);
    PPC_STORE_U32(luz + 432, l.mascara0);
}
}
PPC_FUNC(sub_82799188) { if (g_apunta) g_orig.push_back({ctx.r4.u32, PPC_LOAD_U32(ctx.r3.u32 + 432)}); __imp__sub_82799188(ctx, base); }
PPC_FUNC(sub_82799448)
{
    if (!kSombras || g_dentro) { __imp__sub_82799448(ctx, base); return; }
    const uint32_t luz = ctx.r3.u32, obj = ctx.r4.u32;
    if (!g_nuevasOn) { g_dentro++; __imp__sub_82799448(ctx, base); g_dentro--; return; }
    if (PPC_LOAD_U32(0x82AFC5E8u) == 0) { ctx.r3.u64 = 0; return; }
    g_n[0]++; g_dentro++;
    if (kSombras == 2)
    {
        g_seco.clear(); g_orig.clear();
        g_enSeco = true; Raiz(ctx, base, luz, obj); g_enSeco = false;
        ctx.r3.u64 = luz; ctx.r4.u64 = obj; g_apunta = true; __imp__sub_82799448(ctx, base); g_apunta = false;
        g_n[3]++; if (!(g_seco == g_orig)) { if (g_n[4]++ < 5) std::fprintf(stderr, "[sombrasnat] DISTINTO: %zu mallas en nativo, %zu en el original\n", g_seco.size(), g_orig.size()); }
    }
    else { Raiz(ctx, base, luz, obj); ctx.r3.u64 = 1; }
    g_dentro--;
    if (g_n[0] % 1000 == 0 && (kSombras == 2 || std::getenv("OBLIVION_SOMBRASNAT_LOG"))) std::fprintf(stderr, "[sombrasnat] %ld luces, %.0f nodos y %.0f mallas por luz; comparadas %ld, distintas %ld\n", g_n[0], (double)g_n[1] / g_n[0], (double)g_n[2] / g_n[0], g_n[3], g_n[4]);
}
// ---- 30DZ: caras ----
namespace
{
const bool kCaras = [] { const char* e = std::getenv("OBLIVION_CARASMENOS"); return !(e && e[0] == '0'); }();
const bool kCarasLog = std::getenv("OBLIVION_CARASMENOS_LOG") != nullptr;
constexpr float kCarasPegado = 150.0f, kCarasMedia = 350.0f, kCarasLejos = 800.0f, kCarasCos = 0.5f;
struct Cara { uint32_t nodo = 0, fot = 0; }; Cara g_cara[256]; long g_k[4];   // llamadas, hechas, fuera de la vista, conversacion/menu
}
PPC_FUNC(sub_822C28A0)
{
    if (!kCaras || !g_nuevasOn) { __imp__sub_822C28A0(ctx, base); return; }
    const uint32_t n = ctx.r3.u32, r4 = ctx.r4.u32, fot = GpuSwapCount();
    uint32_t cada = 1;
    const uint32_t raiz = PPC_LOAD_U32(0x82B05A14u), cam = raiz ? PPC_LOAD_U32(raiz + 640) : 0;
    if (cam && !PPC_LOAD_U8(n + 718))
    {
        float dp = 0, d2 = 0;
        for (uint32_t k = 0; k < 3; k++) { const float d = LF(base, n + 400 + 4 * k) - LF(base, cam + 400 + 4 * k); d2 += d * d; dp += d * LF(base, cam + 352 + 16 * k); }
        if (d2 > kCarasPegado * kCarasPegado && dp < kCarasCos * std::sqrt(d2)) { cada = 32; g_k[2]++; }
        else if (d2 > kCarasLejos * kCarasLejos) cada = 4;
        else if (d2 > kCarasMedia * kCarasMedia) cada = 2;
        if (cada > 1)   // 822E0A08: hay un menu o una conversacion en pantalla
        {
            const auto lr = ctx.lr; sub_822E0A08(ctx, base); if (ctx.r3.u32 & 0xFF) { cada = 1; g_k[3]++; }
            ctx.lr = lr; ctx.r3.u64 = n; ctx.r4.u64 = r4;
        }
    }
    Cara& c = g_cara[(n >> 4) * 2654435761u >> 24];
    g_k[0]++;
    if (kCarasLog && g_k[0] % 3000 == 0) { std::fprintf(stderr, "[carasmenos] de %ld caras: hechas %ld, fuera de la vista %ld, con menu %ld\n", g_k[0], g_k[1], g_k[2], g_k[3]); std::memset(g_k, 0, sizeof g_k); }
    if (cada > 1 && c.nodo == n && fot - c.fot < cada) { if (r4 & 0xFF) PPC_STORE_U8(n + 704, 1); return; }
    c = {n, fot}; g_k[1]++;
    __imp__sub_822C28A0(ctx, base);
}
