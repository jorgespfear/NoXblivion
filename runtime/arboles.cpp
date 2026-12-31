// 30DO: sub_822CA488 = BSTreeNode::UpdateSelectedDownwardPass. El juego lo llama en cada fotograma para cada arbol y arbusto de las zonas
// cargadas (~94 en el campo, ~20 us cada uno: casi todo lo que cuestan los "nodos animados" 82594B08, 2,8 ms). Para los que estan a la vista
// recalcula su nivel de detalle segun la distancia (sub_822CA520 -> BSTreeModel::Update; modelo del arbol en nodo+640, sus datos de hojas en modelo+32): que ramas y hojas se ven y con
// que transparencia. No es el viento (eso va en los shaders). Con la camara quieta da siempre lo mismo y andando cambia muy despacio.
// Aqui cada arbol se actualiza 1 de cada kCada (4) fotogramas, repartidos. Se hace siempre: si no se actualizo hace poco (acaba de entrar en
// la vista), si es una carga (tiempo <= 0) y el primero de cada especie en cada fotograma (ese copia la tabla de hojas de cara a la camara,
// que es comun a todos los de la especie). OBLIVION_ARBOLES: 0 original, 1 normal, 2 comprobar (los hace todos y cuenta en cuantos de los
// que saltaria cambio que partes se ven). OBLIVION_ARBOLES_CADA=n. OBLIVION_ARBOLES_LOG=1.
#include "guest.h"
#include "tapados.h"
#include "escalon.h"
#include <chrono>
#include <cstring>
#include <cstdio>
#include <cstdlib>
extern "C" PPC_FUNC(__imp__sub_822CA488);
extern "C" PPC_FUNC(__imp__sub_822CA520);
PPC_EXTERN_FUNC(sub_82204720);
PPC_EXTERN_FUNC(sub_821AE658);
namespace
{
const int kModo = [] { const char* e = std::getenv("OBLIVION_ARBOLES"); return e ? std::atoi(e) : 1; }();
const uint32_t kCada = [] { const char* e = std::getenv("OBLIVION_ARBOLES_CADA"); return e && std::atoi(e) > 0 ? (uint32_t)std::atoi(e) : 4u; }();
const bool kLog = kModo == 2 || std::getenv("OBLIVION_ARBOLES_LOG");
struct Reg { uint32_t dir = 0, fot = 0; };
Reg g_arbol[4096], g_modelo[512]; const void* g_ctx = nullptr; bool g_visto = false;
long g_c[4]; uint32_t g_logFot = 0; long g_aplazados = 0, g_cambian = 0; double g_msAplazados = 0;   // 30GC   // arboles, saltados, hechos a la vista, (modo 2) cambio algo en uno que se saltaria
inline uint32_t Mezcla(uint32_t a) { return (a >> 4) * 2654435761u; }
uint32_t Estado(const uint8_t* base, uint32_t n, int p)   // resumen de que partes estan ocultas
{
    uint32_t h = PPC_LOAD_U16(n + 256) & 1; if (p == 2) return h;
    const uint32_t a = PPC_LOAD_U32(n + 516), c = PPC_LOAD_U16(n + 522);
    for (uint32_t i = 0; a && i < c && i < 32; i++) if (const uint32_t k = PPC_LOAD_U32(a + 4 * i)) h = h * 31 + Estado(base, k, p == 0 && i < 2 ? 1 : 2);
    return h;
}
// 30GC: ¿haria algo sub_822CA488? Las mismas dos preguntas que se hace al entrar (encendido y dentro de la camara)
bool ALaVista(PPCContext& ctx, uint8_t* base, uint32_t n)
{
    const uint32_t r1 = ctx.r1.u32; const uint64_t lr = ctx.lr;
    PPC_STORE_U32(r1 - 112, r1); ctx.r1.u32 = r1 - 112;
    ctx.r3.u64 = n; sub_82204720(ctx, base);
    bool v = (ctx.r3.u32 & 0xFF) != 0;
    if (v) { ctx.r3.u64 = n; ctx.r4.u64 = PPC_LOAD_U32(0x82B05538); sub_821AE658(ctx, base); v = (ctx.r3.u32 & 0xFF) != 0; }
    ctx.r1.u32 = r1; ctx.lr = lr;
    return v;
}
// La actualizacion aplazada (cola de escalon.cpp, con el pintor libre): r3 = nodo, r4:r5 = el tiempo
void ArbolTarde(PPCContext& ctx, uint8_t* base)
{
    const auto t0 = std::chrono::steady_clock::now();
    const uint32_t n = ctx.r3.u32, csr = ctx.fpscr.csr;
    const uint64_t t = (uint64_t)ctx.r4.u32 << 32 | ctx.r5.u32;
    std::memcpy(&ctx.f1.f64, &t, 8);
    uint8_t antes[16]; std::memcpy(antes, base + n + 264, 16);
    const uint32_t e0 = kLog ? Estado(base, n, 0) : 0;
    __imp__sub_822CA488(ctx, base);
    if (kLog && Estado(base, n, 0) != e0) g_cambian++;   // aplazados a los que les cambian las partes visibles (andando)
    // quien lo llamo (sub_82594B08) vio la esfera sin cambiar: si cambia ahora, se sube aqui hasta la raiz
    if (const uint32_t p = PPC_LOAD_U32(n + 260); p && std::memcmp(antes, base + n + 264, 16))
    {
        const uint32_t r1 = ctx.r1.u32; PPC_STORE_U32(r1 - 112, r1); ctx.r1.u32 = r1 - 112;
        ctx.r3.u64 = p; PPC_CALL_INDIRECT_FUNC(PPC_LOAD_U32(PPC_LOAD_U32(p) + 148));
        ctx.r1.u32 = r1;
    }
    ctx.fpscr.setcsr(csr);
    g_aplazados++; g_msAplazados += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}
}
PPC_FUNC(sub_822CA520) { if (&ctx == g_ctx) g_visto = true; __imp__sub_822CA520(ctx, base); }
PPC_FUNC(sub_822CA488)
{
    if (!kModo || ctx.f1.f64 <= 0.0 || g_ctx) { __imp__sub_822CA488(ctx, base); return; }
    const uint32_t n = ctx.r3.u32, fot = g_tapFot.load(std::memory_order_relaxed), ins = PPC_LOAD_U32(n + 640), mod = ins ? PPC_LOAD_U32(ins + 32) : 0;   // datos de hojas (tabla de cara a la camara), comunes a la especie
    Reg& a = g_arbol[Mezcla(n) >> 20]; Reg& m = g_modelo[Mezcla(mod) >> 23];
    g_c[0]++;
    const bool salta = ins && (!mod || (m.dir == mod && m.fot == fot)) && a.dir == n && fot - a.fot <= kCada && ((n >> 6) + fot) % kCada;
    if (kLog && fot - g_logFot >= 200)
    {
        const double d = fot - g_logFot; g_logFot = fot;
        std::fprintf(stderr, "[arboles] por fotograma: %.1f arboles, %.1f saltados, %.1f a la vista y hechos; cambiaban (total) %ld\n", g_c[0] / d, g_c[1] / d, g_c[2] / d, g_c[3]);
        std::fprintf(stderr, "[arboles] aplazados por fotograma %.1f, %.3f ms; cambiaron de partes visibles %ld\n", g_aplazados / d, g_msAplazados / d, g_cambian);
        g_c[0] = g_c[1] = g_c[2] = 0; g_aplazados = 0; g_msAplazados = 0; g_cambian = 0;
    }
    if (salta) { g_c[1]++; if (kModo != 2) return; }
    // 30GC: con el pintor en marcha, mas tarde. El registro se apunta ya, como si se hubiera hecho aqui
    if (!salta && g_escArboles && EscProtege() && PPC_LOAD_U32(PPC_LOAD_U32(n) + 224) == 0x822CA520u && PPC_LOAD_U32(n + 4))
    {
        const double f1 = ctx.f1.f64; uint64_t t; std::memcpy(&t, &f1, 8);
        const bool visto = ALaVista(ctx, base, n);
        ctx.f1.f64 = f1; ctx.r3.u64 = n;
        if (!visto) return;   // el original tampoco habria hecho nada
        if (EscAplazaArbol(n, ArbolTarde, t)) { a = {n, fot}; if (mod) m = {mod, fot}; g_c[2]++; return; }
    }
    const uint32_t e0 = salta ? Estado(base, n, 0) : 0;
    g_visto = false; g_ctx = &ctx; __imp__sub_822CA488(ctx, base); g_ctx = nullptr;
    if (salta) { if (g_visto && Estado(base, n, 0) != e0) g_c[3]++; return; }
    if (g_visto) { a = {n, fot}; if (mod) m = {mod, fot}; g_c[2]++; }
}
