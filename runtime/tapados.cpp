// 30DJ: no preparar los objetos tapados. La mitad de los dibujos de la ciudad (884, 46 %) y del campo (999, 56 %) no deja ni un pixel
// (OBLIVION_SQTODO=1), y cada objeto cuesta ~17 us del hilo del juego, que es el que manda. sub_825B0C60 = dibujar YA un objeto (r3
// geometria, r4 renderer), ~548 veces por fotograma. A algunos se les pone una etiqueta en la cola de ordenes (escritura al registro kTapReg
// antes y 0 despues); el hilo de la GPU hace una consulta de pixeles a los dibujos con etiqueta y apunta el resultado en g_tapVis. Un objeto
// (en una pasada concreta) con 2 medidas seguidas a cero se da por tapado: se salta, y se dibuja y mide de nuevo cada kRevisa fotogramas.
// Los que se ven grandes (radio/distancia >= OBLIVION_TAPADOS_GRANDE, 0.2) solo se saltan con la camara quieta: al moverse aparecen de golpe.
// Pasadas 303-323: nunca (manchas blancas donde cae la luz: algo heredan del dibujo anterior). OBLIVION_TAPADOS=0 lo apaga; 3 = auditoria.
// 30DK: en las pasadas normales se decide antes, en sub_8277F660 (prepara propiedades y luces y acaba en geometria->vt[132] = 825B0C60): si
// toca saltar solo deja escritas sus dos globales. OBLIVION_TAPADOS_PRONTO=0: decide solo en 825B0C60. Los tapados pequenos (Tamano < 0.05)
// se revisan cada OBLIVION_TAPADOS_REVISA2 (8) fotogramas en vez de cada 4.
// Ante la duda se dibuja: objeto nuevo, que ayer no estaba en la vista, o con algun dibujo que no se pudo medir.
#include "guest.h"
#include "pide.h"
#include "tapados.h"
#include "repdib.h"   // 30EY
#include <algorithm>
#include <cmath>
#include <cstring>
TapVis g_tapVis[kTapN];
std::atomic<uint32_t> g_tapFot{1};
bool g_tapHecho = false; long g_tapDiag[4]; long g_tapHist[5]; std::atomic<uint64_t> g_tapAud[8][3];
const int g_tapModo = [] { const char* e = std::getenv("OBLIVION_TAPADOS"); return e ? std::atoi(e) : 1; }();
const uint32_t g_tapPix = [] { const char* e = std::getenv("OBLIVION_TAPADOS_PIX"); return e ? (uint32_t)std::max(0, std::atoi(e)) : 16u; }();
extern "C" PPC_FUNC(__imp__sub_825B0C60);
extern "C" PPC_FUNC(__imp__sub_8277F660);
extern "C" PPC_FUNC(__imp__sub_825AE250);
extern "C" PPC_FUNC(__imp__sub_82780E10);
extern "C" PPC_FUNC(__imp__sub_82782B10);
namespace
{
const uint32_t kRevisa = [] { const char* e = std::getenv("OBLIVION_TAPADOS_REVISA"); return e && std::atoi(e) > 0 ? (uint32_t)std::atoi(e) : 4u; }();
const uint32_t kRevisa2 = [] { const char* e = std::getenv("OBLIVION_TAPADOS_REVISA2"); return e && std::atoi(e) > 0 ? (uint32_t)std::atoi(e) : 8u; }();
const bool kPronto = [] { const char* e = std::getenv("OBLIVION_TAPADOS_PRONTO"); return !(e && std::atoi(e) == 0); }();
struct Obj { uint32_t geo = 0, clave = 0, ultimo = 0, contado = 0; uint8_t ceros = 0; bool oculto = false; };
Obj g_o[kTapN];
const void* g_ctx = nullptr; int g_dentro = 0; uint32_t g_pase = 0xFFFF;
long g_porPase[512];
// (prueba) OBLIVION_TAPADOS_PASES=a-b: solo salta en esas pasadas
struct Rango { uint32_t a = 0, b = 0xFFFF; }; const Rango kRango = [] { Rango r; if (const char* e = std::getenv("OBLIVION_TAPADOS_PASES")) std::sscanf(e, "%u-%u", &r.a, &r.b); return r; }();
const Rango kNo = [] { Rango r{303, 323}; if (const char* e = std::getenv("OBLIVION_TAPADOS_NO")) std::sscanf(e, "%u-%u", &r.a, &r.b); return r; }();   // pasadas que nunca se saltan (manchas blancas)
long g_nSueltas[2]; long g_nLote[4];   // 30DQ: en lotes: vistos, saltados, etiquetas pedidas, etiquetas puestas
long g_n[5];   // vistos, saltados, medidos, pasan a tapados, reaparecen
float LeeF(const uint8_t* base, uint32_t a) { uint32_t v; std::memcpy(&v, base + a, 4); v = __builtin_bswap32(v); float f; std::memcpy(&f, &v, 4); return f; }
// 30DJ: camara de cada vista (acumulador +8): posicion en +264, giro 3x3 en +288 (filas de 16 bytes). Al moverse la camara aparecen objetos
// grandes que estaban tapados; por eso los que se verian grandes solo se saltan con la camara quieta (ver kGrande).
struct Cam { uint32_t dir = 0, usado = 0, desde = 0; float p[3] = {}, g[9] = {}; };
Cam g_cams[16]; Cam* g_cam = nullptr;
Cam* Camara(const uint8_t* base, uint32_t dir, uint32_t fot)
{
    Cam* c = &g_cams[0];
    for (Cam& x : g_cams) { if (x.dir == dir) { c = &x; break; } if (x.usado < c->usado) c = &x; }
    float p[3], g[9]; for (int k = 0; k < 3; k++) p[k] = LeeF(base, dir + 264 + 4 * k); for (int k = 0; k < 9; k++) g[k] = LeeF(base, dir + 288 + 16 * (k / 3) + 4 * (k % 3));
    bool igual = c->dir == dir; for (int k = 0; k < 3; k++) igual &= std::fabs(p[k] - c->p[k]) < 0.25f; for (int k = 0; k < 9; k++) igual &= std::fabs(g[k] - c->g[k]) < 0.001f;
    if (!igual) { c->dir = dir; c->desde = fot; std::memcpy(c->p, p, sizeof p); std::memcpy(c->g, g, sizeof g); }
    c->usado = fot; return c;
}
// tamano aparente: radio / distancia de la esfera que envuelve al objeto (geometria +264: centro y radio, en el mundo) a la camara; dentro, 99
float Tamano(const uint8_t* base, uint32_t geo)
{
    float d2 = 0; for (int k = 0; k < 3; k++) { const float d = LeeF(base, geo + 264 + 4 * k) - LeeF(base, g_cam->dir + 264 + 4 * k); d2 += d * d; }
    const float r = LeeF(base, geo + 276), d = std::sqrt(d2); return d > r ? r / d : 99.0f;   // con numeros raros tambien 99
}
const float kGrande = [] { const char* e = std::getenv("OBLIVION_TAPADOS_GRANDE"); return e ? (float)std::atof(e) : 0.2f; }();
bool Permite(const uint8_t* base, uint32_t geo, uint32_t fot) { return fot != g_cam->desde || Tamano(base, geo) < kGrande; }
Obj* Busca(uint32_t geo, uint32_t fot)   // hueco de este objeto en esta pasada (la n-esima vez que sale en el fotograma)
{
    for (uint32_t n = 0; n < 4; n++)
    {
        const uint32_t clave = g_pase | n << 16 | ((g_cam->dir * 2654435761u) >> 18) << 18; uint32_t h = ((geo >> 2) * 2654435761u ^ clave * 0x9E3779B1u) >> 7;
        Obj* libre = nullptr; Obj* o = nullptr;
        for (int k = 0; k < 8; k++, h++)
        {
            Obj& x = g_o[h & (kTapN - 1)];
            if (x.geo == geo && x.clave == clave) { o = &x; break; }
            if (!libre && (!x.geo || fot - x.ultimo > 120)) libre = &x;
        }
        if (o && o->ultimo == fot) continue;   // ya ha salido en este fotograma: la siguiente vez
        if (o) return o;
        if (!libre) return nullptr;
        *libre = Obj{}; libre->geo = geo; libre->clave = clave;
        return libre;
    }
    return nullptr;
}
uint32_t Bin(float t) { return t < 0.05f ? 0 : t < 0.1f ? 1 : t < 0.2f ? 2 : t < 0.35f ? 3 : t < 0.6f ? 4 : t < 1.0f ? 5 : t < 98 ? 6 : 7; }
void Marca(PPCContext& ctx, uint8_t* base, uint32_t dev, uint32_t v)   // como el D3D: escribe tras la posicion actual y pide sitio si se paso
{
    uint32_t p = PPC_LOAD_U32(dev);
    if (p > PPC_LOAD_U32(dev + 8)) { const PPCContext c = ctx; ctx.r3.u64 = dev; sub_8255D488(ctx, base); ctx = c; p = PPC_LOAD_U32(dev); }
    PPC_STORE_U32(p + 4, kTapReg); PPC_STORE_U32(p + 8, v); PPC_STORE_U32(dev, p + 8);
}
}
extern uint32_t g_aguaFot;   // agua.cpp: ultimo fotograma en que alguna lamina de agua se veia (o no se sabe)
void TapFot()   // VdSwap
{
    const uint32_t f = g_tapFot.fetch_add(1, std::memory_order_relaxed) + 1;
    static const bool kLog = g_tapModo > 1 || std::getenv("OBLIVION_TAPADOS_LOG");
    if (kLog && f % 200 == 0)
    {
        std::fprintf(stderr, "[tapados] por fotograma: %.0f objetos, %.0f saltados, %.0f medidos; pasan a tapados %.1f, reaparecen %.1f\n", g_n[0] / 200.0, g_n[1] / 200.0, g_n[2] / 200.0, g_n[3] / 200.0, g_n[4] / 200.0);
        std::fprintf(stderr, "[tapados] gpu por fotograma: %.0f dibujos con etiqueta, %.0f sin consulta, %.0f a cero, %.0f con pixeles\n", g_tapDiag[0] / 200.0, g_tapDiag[1] / 200.0, g_tapDiag[2] / 200.0, g_tapDiag[3] / 200.0);
        std::fprintf(stderr, "[tapados] saltados por pasada:"); for (int k = 0; k < 512; k++) if (g_porPase[k] >= 100) std::fprintf(stderr, " %d:%.0f", k, g_porPase[k] / 200.0); std::fprintf(stderr, "\n");
        std::fprintf(stderr, "[tapados] pintan 1-4/5-16/17-64/65-256/mas pixeles, dibujos medidos por fotograma: %.1f/%.1f/%.1f/%.1f/%.1f\n", g_tapHist[0] / 200.0, g_tapHist[1] / 200.0, g_tapHist[2] / 200.0, g_tapHist[3] / 200.0, g_tapHist[4] / 200.0);
        std::fprintf(stderr, "[tapados] en lotes, por fotograma: %.0f objetos, %.0f saltados, %.1f etiquetas pedidas, %.1f puestas; sueltas %.0f, saltadas %.0f\n", g_nLote[0] / 200.0, g_nLote[1] / 200.0, g_nLote[2] / 200.0, g_nLote[3] / 200.0, g_nSueltas[0] / 200.0, g_nSueltas[1] / 200.0); std::memset(g_nLote, 0, sizeof g_nLote); g_nSueltas[0] = g_nSueltas[1] = 0;
        if (g_tapModo == 3)
        {
            std::fprintf(stderr, "[tapados] auditoria (saltados/pintaban/pixeles) por tamano:");
            for (auto& a : g_tapAud) std::fprintf(stderr, " %.1f/%.2f/%.0f", a[0].exchange(0) / 200.0, a[1].exchange(0) / 200.0, a[2].exchange(0) / 200.0);
            std::fprintf(stderr, "\n");
        }
        std::memset(g_porPase, 0, sizeof g_porPase); std::memset(g_n, 0, sizeof g_n); std::memset(g_tapDiag, 0, sizeof g_tapDiag); std::memset(g_tapHist, 0, sizeof g_tapHist);
    }
}
namespace
{
// 30DK: que hacer con un objeto en esta pasada. Se llama UNA vez por aparicion (Busca las cuenta).
struct Dec { bool salta = false; uint32_t marca = 0; };   // marca: etiqueta con la que dibujarlo (0 = sin etiqueta)
Dec Decide(const uint8_t* base, uint32_t geo, uint32_t dev)
{
    const uint32_t fot = g_tapFot.load(std::memory_order_relaxed);
    g_n[0]++;
    Obj* o = Busca(geo, fot);
    if (!o || !dev) return {};
    const uint32_t i = (uint32_t)(o - g_o); TapVis& v = g_tapVis[i];
    if (fot - o->ultimo > 1) { o->oculto = false; o->ceros = 0; o->contado = fot; }   // nuevo, o ayer no estaba en la vista
    o->ultimo = fot;
    const uint32_t med = v.medido.load(std::memory_order_acquire), vis = v.visto.load(std::memory_order_acquire);
    const bool agua = [&] { const uint32_t a = PPC_LOAD_U32(0x82B000A8); return a && PPC_LOAD_U32(geo + 528) == a; }();   // 30DT: lleva el shader del agua
    if (agua && !(med > vis && fot - med < 16)) g_aguaFot = fot;
    if (!Permite(base, geo, fot)) { o->oculto = false; o->ceros = 0; o->contado = fot; return {false, agua ? 0x80000000u | i << 16 | (fot & 0xFFFF) : 0u}; }   // grande y con la camara en marcha: se dibuja, y lo medido ya no vale
    if (vis > o->contado && vis >= med)   // lo ultimo que se sabe es que pinta (en el mismo fotograma manda el dibujo que pinta)
    {
        if (o->oculto) { o->oculto = false; g_n[4]++; }
        o->ceros = 0; o->contado = vis;
    }
    else if (med > o->contado && med > vis)
    {
        o->contado = med;
        if (!o->oculto && ++o->ceros >= 2) { o->oculto = true; g_n[3]++; }
    }
    const float tam = o->oculto ? Tamano(base, geo) : 0.0f;
    const uint32_t cada = !o->oculto ? 4 : tam < 0.05f ? kRevisa2 : kRevisa; const bool mide = (fot + i) % cada == 0 || (!o->oculto && o->ceros);
    const bool vale = o->oculto && g_pase >= kRango.a && g_pase <= kRango.b && !(g_pase >= kNo.a && g_pase <= kNo.b);
    if (vale && !mide)
    {
        g_n[1]++; g_porPase[g_pase & 511]++;
        if (g_tapModo == 1) return {true, 0};
        if (g_tapModo == 3) return {false, 0xC0000000u | Bin(tam) << 16 | (fot & 0xFFFF)};
    }
    if (!mide) return {};
    g_n[2]++;
    return {false, 0x80000000u | (vale && g_tapPix && g_tapModo == 1 ? kTapMuda : 0u) | i << 16 | (fot & 0xFFFF)};
}
uint32_t g_yaGeo = 0; Dec g_ya;   // 30DK: decision ya tomada en 8277F660 para el 825B0C60 de esa geometria (0 = ninguna)
}
extern "C" PPC_FUNC(TapImp_825B0C60)
{
    if (!g_tapModo || !g_dentro || !g_cam || &ctx != g_ctx) { __imp__sub_825B0C60(ctx, base); return; }
    const uint32_t geo = ctx.r3.u32, dev = PPC_LOAD_U32(ctx.r4.u32 + 652);
    Dec d;
    if (geo == g_yaGeo) { d = g_ya; g_yaGeo = 0; }
    else d = Decide(base, geo, dev);
    if (d.salta) return;
    if (!d.marca) { __imp__sub_825B0C60(ctx, base); return; }
    Marca(ctx, base, dev, d.marca);
    __imp__sub_825B0C60(ctx, base);
    Marca(ctx, base, dev, 0);
}
// 30DK: antes de preparar propiedades y luces. r4 = pase (+0 geometria), r5 = enum; el renderer es la global 0x82A96628.
// 30DU: lo mismo para la otra clase de geometria (NiTriShape::RenderImmediate, sub_825AE250: agua, particulas, mallas sueltas; ~83 por fotograma en
// la ciudad y 24 us cada una). Solo cuando viene de 8277F660. OBLIVION_TAPADOS_SUELTAS=0 lo quita.
extern "C" PPC_FUNC(TapImp_825AE250)
{
    if (!g_yaGeo || ctx.r3.u32 != g_yaGeo) { __imp__sub_825AE250(ctx, base); return; }
    const uint32_t dev = PPC_LOAD_U32(ctx.r4.u32 + 652); const Dec d = g_ya; g_yaGeo = 0;
    if (!d.marca || !dev) { __imp__sub_825AE250(ctx, base); return; }
    Marca(ctx, base, dev, d.marca); __imp__sub_825AE250(ctx, base); Marca(ctx, base, dev, 0);
}
extern "C" PPC_FUNC(TapImp_8277F660)
{
    if (!g_tapModo || !kPronto || !g_dentro || !g_cam || &ctx != g_ctx) { __imp__sub_8277F660(ctx, base); return; }
    const uint32_t pase = ctx.r4.u32, geo = PPC_LOAD_U32(pase), rend = PPC_LOAD_U32(0x82A96628);
    static const bool kSueltas = [] { const char* e = std::getenv("OBLIVION_TAPADOS_SUELTAS"); return !(e && std::atoi(e) == 0); }();
    const uint32_t clase = geo ? PPC_LOAD_U32(PPC_LOAD_U32(geo) + 132) : 0;
    if (!geo || !rend || (clase != 0x825B0C60 && !(kSueltas && clase == 0x825AE250))) { __imp__sub_8277F660(ctx, base); return; }   // otra clase de geometria: como antes
    const Dec d = Decide(base, geo, PPC_LOAD_U32(rend + 652));
    if (clase == 0x825AE250) { g_nSueltas[0]++; g_nSueltas[1] += d.salta; }
    if (d.salta) { PPC_STORE_U32(0x82AFC554, pase); PPC_STORE_U32(0x82AFC538, ctx.r5.u32 & 0xFFFF); return; }
    const uint32_t ag = g_yaGeo; const Dec ad = g_ya; g_yaGeo = geo; g_ya = d;
    __imp__sub_8277F660(ctx, base);
    g_yaGeo = ag; g_ya = ad;
}
// 30DQ: los LOTES. Las pasadas 14, 15 y 291-302 (sub_8281D6A0), 12 (8281F648) y 26, 37, 48... (8281EB80) no van por 8277F660: reciben la lista
// entera (r4: +4 primero, +8 ultimo, +12 cuantos; nodo: +0 siguiente, +4 anterior, +8 pase, cuya +0 es la geometria) y la dibujan de un tiron, con
// sub_8281D0B8 (r4 = geometria) y el primero con su metodo 136 (825B0CE8). Aqui se quitan de la lista los tapados antes de empezar (el nodo se
// suelta con el metodo 8 de la lista, como sub_827A53A8) y se apuntan las etiquetas de los que hay que medir. Si no queda ninguno no se llama.
// La 8281FFF0 (307, en kNo) y la 8281DFD0 (10, 11, 325-327) siguen igual. OBLIVION_TAPADOS_LOTES=0 lo quita.
extern "C" PPC_FUNC(__imp__sub_8281D6A0);
extern "C" PPC_FUNC(__imp__sub_8281F648);
extern "C" PPC_FUNC(__imp__sub_8281EB80);
extern "C" PPC_FUNC(__imp__sub_8281D0B8);
extern "C" PPC_FUNC(__imp__sub_825B0CE8);
namespace
{
const bool kLotes = [] { const char* e = std::getenv("OBLIVION_TAPADOS_LOTES"); return !(e && std::atoi(e) == 0); }();
struct Marcado { uint32_t geo, marca; };
Marcado g_lote[1024]; uint32_t g_loteN = 0, g_loteI = 0; bool g_enLote = false;
void Lote(PPCContext& ctx, uint8_t* base, PPCFunc* original)
{
    const uint32_t lista = ctx.r4.u32, rend = PPC_LOAD_U32(0x82A96628);
    if (!g_tapModo || !kLotes || g_enLote || !g_dentro || !g_cam || &ctx != g_ctx || !rend) { original(ctx, base); return; }
    const uint32_t dev = PPC_LOAD_U32(rend + 652); const PPCContext antes = ctx;
    g_loteN = g_loteI = 0;
    for (uint32_t nodo = PPC_LOAD_U32(lista + 4); nodo; )
    {
        const uint32_t sig = PPC_LOAD_U32(nodo), ant = PPC_LOAD_U32(nodo + 4), pase = PPC_LOAD_U32(nodo + 8), geo = pase ? PPC_LOAD_U32(pase) : 0;
        const Dec d = geo ? Decide(base, geo, dev) : Dec{};
        g_nLote[0]++;
        if (d.salta)
        {
            g_nLote[1]++;
            PPC_STORE_U32(ant ? ant : lista + 4, sig);
            PPC_STORE_U32(sig ? sig + 4 : lista + 8, ant);
            PPC_STORE_U32(lista + 12, PPC_LOAD_U32(lista + 12) - 1);
            ctx.r3.u64 = lista; ctx.r4.u64 = nodo; PPC_CALL_INDIRECT_FUNC(PPC_LOAD_U32(PPC_LOAD_U32(lista) + 8));
        }
        else if (d.marca && g_loteN < 1024) g_lote[g_loteN++] = {geo, d.marca};
        nodo = sig;
    }
    ctx = antes;
    if (!PPC_LOAD_U32(lista + 4)) return;
    g_enLote = true; original(ctx, base); g_enLote = false;
    g_nLote[2] += g_loteN;
}
void DibujaLote(PPCContext& ctx, uint8_t* base, uint32_t geo, PPCFunc* original)   // en el orden de la lista: la siguiente etiqueta o ninguna
{
    uint32_t k = g_loteI; if (g_enLote) while (k < g_loteN && g_lote[k].geo != geo) k++;   // alguno puede no llegar a dibujarse: se pasa al siguiente
    if (!g_enLote || k >= g_loteN) { original(ctx, base); return; }
    g_nLote[3]++; g_loteI = k + 1;
    const uint32_t dev = PPC_LOAD_U32(PPC_LOAD_U32(0x82A96628) + 652), marca = g_lote[k].marca;
    Marca(ctx, base, dev, marca); original(ctx, base); Marca(ctx, base, dev, 0);
}
}
extern "C" PPC_FUNC(TapImp_8281D6A0) { Lote(ctx, base, __imp__sub_8281D6A0); }
extern "C" PPC_FUNC(TapImp_8281F648) { Lote(ctx, base, __imp__sub_8281F648); }
extern "C" PPC_FUNC(TapImp_8281EB80) { Lote(ctx, base, __imp__sub_8281EB80); }
PPC_FUNC(sub_8281D0B8) { DibujaLote(ctx, base, ctx.r4.u32, __imp__sub_8281D0B8); }
PPC_FUNC(sub_825B0CE8) { DibujaLote(ctx, base, ctx.r3.u32, __imp__sub_825B0CE8); }
extern "C" PPC_FUNC(TapImp_82780E10) { if (!g_tapModo || &ctx != g_ctx) { __imp__sub_82780E10(ctx, base); return; } const uint32_t a = g_pase; g_pase = ctx.r4.u32 & 0xFFFF; PideLote(base, PPC_LOAD_U32(ctx.r3.u32 + 252 + 16 * g_pase)); __imp__sub_82780E10(ctx, base); g_pase = a; }
extern "C" PPC_FUNC(TapImp_82782B10) { if (!g_tapModo) { __imp__sub_82782B10(ctx, base); return; } const uint32_t cam = PPC_LOAD_U32(ctx.r3.u32 + 8); Cam* const antes = g_cam; g_cam = cam ? Camara(base, cam, g_tapFot.load(std::memory_order_relaxed)) : nullptr; g_ctx = &ctx; g_dentro++; __imp__sub_82782B10(ctx, base); g_dentro--; g_cam = antes; }
#ifndef NOX_FASES   // con el medidor de fases los envuelve fases.cpp
PPC_FUNC(sub_825B0C60) { TapImp_825B0C60(ctx, base); }
PPC_FUNC(sub_8277F660) { TapImp_8277F660(ctx, base); }
PPC_FUNC(sub_82780E10) { TapImp_82780E10(ctx, base); }
PPC_FUNC(sub_8281D6A0) { TapImp_8281D6A0(ctx, base); }
PPC_FUNC(sub_825AE250) { TapImp_825AE250(ctx, base); }
PPC_FUNC(sub_8281F648) { TapImp_8281F648(ctx, base); }
PPC_FUNC(sub_8281EB80) { TapImp_8281EB80(ctx, base); }
PPC_FUNC(sub_82782B10) { TapImp_82782B10(ctx, base); }
#endif
uint32_t RepdibCam() { return g_cam ? g_cam->dir : 0; }   // 30EY
