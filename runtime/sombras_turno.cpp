// 30EU: sombras de personajes por turnos (prototipo). sub_82797B10(r3 = luz) dibuja el mapa de sombra de UN personaje y guarda en la luz las
// matrices con las que lo dibujo: si se salta, mapa y matrices siguen casando y la sombra solo se queda quieta ese fotograma.
// El juego pide la textura al dibujar y sub_82784E40 (DisableAllShadowLights) la devuelve cada fotograma: a las luces cuyo mapa sigue
// sirviendo se les esconde +276 durante esa llamada, y conservan la textura.
// OBLIVION_SOMBRASTURNO=N: cada mapa se redibuja cada N fotogramas (2 por defecto, 3 tambien); 0 o 1 = como el juego. OBLIVION_SOMBRASTURNO_LOG=1.
// Luz: +216 atenuacion, +244 da sombra, +256 NiLight (+256 bit 0 = oculta), +276 textura del mapa, +280 (255 = fuera de la vista), +304 nodo del
// personaje; esfera del nodo en +264 (centro) y +276 (radio). Escena: lista de luces en +668 (nodo+0 siguiente, nodo+8 luz).
// Reserva de texturas (puntero en 0x82AFC5F0): +44 libres, +60 en uso.
#include "guest.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
extern "C" PPC_FUNC(__imp__sub_82797B10);
extern "C" PPC_FUNC(__imp__sub_82784E40);
extern "C" PPC_FUNC(__imp__sub_82785DD8);
extern "C" PPC_FUNC(__imp__sub_8276E508);
PPC_EXTERN_FUNC(sub_8276D688);
PPC_EXTERN_FUNC(sub_821569E0);
uint32_t GpuSwapCount();
bool g_turnoOn = true;
namespace
{
#if defined(NOX_FASES)
const uint32_t kN = 0;   // (medidas que sustituyen sub_82785DD8: sin el gancho B no se pueden conservar texturas)
#else
const uint32_t kN = [] { const char* e = std::getenv("OBLIVION_SOMBRASTURNO"); const int n = e ? std::atoi(e) : 2; return n > 1 ? (uint32_t)(n < 4 ? n : 4) : 0u; }();
#endif
const bool kLog = std::getenv("OBLIVION_SOMBRASTURNO_LOG") != nullptr;
constexpr float kMueve = 40.0f, kRadio = 0.10f;
constexpr uint32_t kEnt = 64, kViejo = 60, kReserva = 0x82AFC5F0u;
// una entrada por luz: con que textura, NiLight y nodo se dibujo, cuando, donde estaba el personaje y en que turno va
struct Ent { uint32_t luz, tex, ni, nodo, fot, visto, fase; float c[3], r; };
Ent g_e[kEnt];
uint32_t g_fot = 1;   // fotogramas del juego (VdSwap), en el hilo que dibuja
uint32_t g_cons[kEnt], g_ncons = 0, g_escena = 0;   // luces que conservan la textura en este fotograma
enum { LLAMADAS, DIBUJADAS, SALTADAS, TURNO, PRIMERA, OTRA, MOVIDA, VIEJA, FUERA, CONSERVA, SUELTA_B, SUELTA_C, AGOTADA, JUEGO_SUELTA, NCNT };
long g_n[NCNT], g_dos, g_swapd[3], g_enFot, g_maxFot;
struct Vista { uint32_t luz, fot; }; Vista g_v[256];   // solo medida: la misma luz dos veces en un fotograma
inline float LF(const uint8_t* base, uint32_t a) { const uint32_t u = PPC_LOAD_U32(a); float f; std::memcpy(&f, &u, 4); return f; }
Ent* Busca(uint32_t luz) { for (auto& e : g_e) if (e.luz == luz) return &e; return nullptr; }
// el turno menos poblado entre las luces vistas en los ultimos fotogramas; cuantas[] queda con el reparto
uint32_t Menos(uint32_t cuantas[4])
{
    cuantas[0] = cuantas[1] = cuantas[2] = cuantas[3] = 0;
    for (auto& e : g_e) if (e.luz && g_fot - e.visto <= 2) cuantas[e.fase]++;
    uint32_t m = 0;
    for (uint32_t k = 1; k < kN; k++) if (cuantas[k] < cuantas[m]) m = k;
    return m;
}
void Apunta(const uint8_t* base, uint32_t luz)
{
    const uint32_t tex = PPC_LOAD_U32(luz + 276), nodo = PPC_LOAD_U32(luz + 304);
    Ent* e = Busca(luz);
    if (!tex || !nodo) { if (e) e->tex = 0; return; }
    for (auto& o : g_e) if (o.luz != luz && o.tex == tex) o.tex = 0;   // esa textura ya no tiene lo de la otra
    if (!e || g_fot - e->visto > kViejo)
    {
        if (!e) for (auto& o : g_e) if (!o.luz || g_fot - o.visto > kViejo) { e = &o; break; }
        if (!e) return;
        *e = Ent{}; uint32_t c[4]; const uint32_t f = Menos(c); e->fase = f;
    }
    e->luz = luz; e->tex = tex; e->ni = PPC_LOAD_U32(luz + 256); e->nodo = nodo; e->fot = e->visto = g_fot;
    for (uint32_t k = 0; k < 3; k++) e->c[k] = LF(base, nodo + 264 + 4 * k);
    e->r = LF(base, nodo + 276);
}
inline bool DaSombra(const uint8_t* base, uint32_t luz) { return PPC_LOAD_U8(luz + 244) && PPC_LOAD_U16(luz + 280) != 255 && LF(base, luz + 216) > 0.05f; }
// true = el mapa que hay sirve y no le toca
bool Sirve(const uint8_t* base, uint32_t luz)
{
    const uint32_t tex = PPC_LOAD_U32(luz + 276), nodo = PPC_LOAD_U32(luz + 304);
    if (!DaSombra(base, luz) || !nodo) { g_n[FUERA]++; return false; }
    Ent* e = Busca(luz);
    if (!e || g_fot - e->visto > kViejo) { g_n[PRIMERA]++; return false; }
    if (e->ni != PPC_LOAD_U32(luz + 256) || e->nodo != nodo) { g_n[OTRA]++; return false; }
    e->visto = g_fot;
    if (g_fot % kN == e->fase)
    {
        g_n[TURNO]++;
        uint32_t c[4]; const uint32_t m = Menos(c); if (c[e->fase] >= c[m] + 2) e->fase = m;
        return false;
    }
    if (g_fot - e->fot >= kN) { g_n[VIEJA]++; return false; }
    if (!tex || e->tex != tex) { g_n[OTRA]++; return false; }
    float d2 = 0;
    for (uint32_t k = 0; k < 3; k++) { const float d = LF(base, nodo + 264 + 4 * k) - e->c[k]; d2 += d * d; }
    if (!(d2 < kMueve * kMueve) || !(std::fabs(LF(base, nodo + 276) - e->r) <= kRadio * e->r)) { g_n[MOVIDA]++; return false; }
    return true;
}
// devuelve la textura a la reserva como lo hace el juego; deja los registros de argumento como estaban
void Suelta(PPCContext& ctx, uint8_t* base, uint32_t luz)
{
    const PPCRegister r[10] = {ctx.r3, ctx.r4, ctx.r5, ctx.r6, ctx.r7, ctx.r8, ctx.r9, ctx.r10, ctx.r11, ctx.r12};
    const auto lr = ctx.lr;
    ctx.r3.u64 = PPC_LOAD_U32(kReserva); ctx.r4.u64 = PPC_LOAD_U32(luz + 276); sub_8276D688(ctx, base);
    ctx.r3.u64 = luz + 276; ctx.r4.u64 = 0; sub_821569E0(ctx, base);
    ctx.r3 = r[0]; ctx.r4 = r[1]; ctx.r5 = r[2]; ctx.r6 = r[3]; ctx.r7 = r[4]; ctx.r8 = r[5]; ctx.r9 = r[6]; ctx.r10 = r[7]; ctx.r11 = r[8]; ctx.r12 = r[9];
    ctx.lr = lr;
}
bool Conservada(uint32_t luz) { for (uint32_t i = 0; i < g_ncons; i++) if (g_cons[i] == luz) return true; return false; }
}
void TurnoFot()   // kernel_vd.cpp, en VdSwap
{
    g_fot++;
    if (g_enFot > g_maxFot) g_maxFot = g_enFot;
    g_enFot = 0;
    if (g_fot == 2) std::fprintf(stderr, "[turno] sombras por turnos: N=%u\n", kN);
    if (!kLog) return;
    static uint32_t antes = 0; const uint32_t s = GpuSwapCount(), d = s - antes; antes = s; g_swapd[d < 2 ? d : 2]++;
    if (g_fot % 600) return;
    std::fprintf(stderr, "[turno] N=%u, 600 fotogramas: llamadas %ld, dibujadas %ld, saltadas %ld, maximo en un fotograma %ld; dibujadas por: turno %ld, primera vez %ld, otra luz/textura %ld, movimiento %ld, atrasada %ld, sin sombra %ld; conservadas %ld, soltadas en B %ld y en C %ld, reserva agotada %ld; el juego suelta %ld; misma luz dos veces %ld; GpuSwapCount 0/1/2+: %ld/%ld/%ld\n",
                 kN, g_n[LLAMADAS], g_n[DIBUJADAS], g_n[SALTADAS], g_maxFot, g_n[TURNO], g_n[PRIMERA], g_n[OTRA], g_n[MOVIDA], g_n[VIEJA], g_n[FUERA],
                 g_n[CONSERVA], g_n[SUELTA_B], g_n[SUELTA_C], g_n[AGOTADA], g_n[JUEGO_SUELTA], g_dos, g_swapd[0], g_swapd[1], g_swapd[2]);
    std::memset(g_n, 0, sizeof g_n); g_dos = 0; g_maxFot = 0; std::memset(g_swapd, 0, sizeof g_swapd);
}
PPC_FUNC(sub_82797B10)
{
    const uint32_t luz = ctx.r3.u32;
    if (kLog) { g_n[LLAMADAS]++; Vista& v = g_v[(luz >> 4) & 255]; if (v.luz == luz && v.fot == g_fot) g_dos++; v = {luz, g_fot}; }
    if (kN && g_turnoOn && Sirve(base, luz))
    {
        g_n[SALTADAS]++;
        return;
    }
    g_n[DIBUJADAS]++; g_enFot++;
    const bool daba = kLog && DaSombra(base, luz);
    __imp__sub_82797B10(ctx, base);
    if (daba && !PPC_LOAD_U32(luz + 276)) g_n[AGOTADA]++;
    if (kN) Apunta(base, luz);   // despues: es el original el que pide o devuelve la textura
}
// A: el juego va a apagar todas las luces con sombra; las que siguen valiendo no le ensenan su textura
PPC_FUNC(sub_82784E40)
{
    if (!kN && !kLog) { __imp__sub_82784E40(ctx, base); return; }
    const uint32_t escena = ctx.r3.u32;
    struct { uint32_t luz, tex; } g[kEnt]; uint32_t n = 0, con[kEnt], nc = 0;
    g_ncons = 0; if (kN) g_escena = escena;
    uint32_t i = 0;
    for (uint32_t nodo = PPC_LOAD_U32(escena + 668); nodo && i < 256; nodo = PPC_LOAD_U32(nodo), i++)
    {
        const uint32_t luz = PPC_LOAD_U32(nodo + 8), tex = luz ? PPC_LOAD_U32(luz + 276) : 0;
        if (!tex) continue;
        const Ent* e = kN && g_turnoOn ? Busca(luz) : nullptr;
        if (e && e->tex == tex && e->ni == PPC_LOAD_U32(luz + 256) && e->nodo == PPC_LOAD_U32(luz + 304) && g_fot - e->fot < kN && n < kEnt)
        {
            g[n++] = {luz, tex}; PPC_STORE_U32(luz + 276, 0);
        }
        else if (kLog && nc < kEnt) con[nc++] = luz;
    }
    __imp__sub_82784E40(ctx, base);
    for (uint32_t k = 0; k < n; k++) { PPC_STORE_U32(g[k].luz + 276, g[k].tex); g_cons[g_ncons++] = g[k].luz; }
    g_n[CONSERVA] += n;
    for (uint32_t k = 0; k < nc; k++) if (!PPC_LOAD_U32(con[k] + 276)) g_n[JUEGO_SUELTA]++;
}
// B: las conservadas que este fotograma no se van a dibujar devuelven la textura (fases.cpp tambien sustituye esta funcion)
#if !defined(NOX_FASES)
PPC_FUNC(sub_82785DD8)
{
    if (kN && g_ncons)
    {
        uint32_t i = 0;
        for (uint32_t nodo = PPC_LOAD_U32(ctx.r3.u32 + 668); nodo && i < 256; nodo = PPC_LOAD_U32(nodo), i++)
        {
            const uint32_t luz = PPC_LOAD_U32(nodo + 8);
            if (!luz || !Conservada(luz) || !PPC_LOAD_U32(luz + 276)) continue;
            const uint32_t ni = PPC_LOAD_U32(luz + 256);
            if (!ni || (PPC_LOAD_U16(ni + 256) & 1) || !DaSombra(base, luz)) { Suelta(ctx, base, luz); g_n[SUELTA_B]++; }
        }
    }
    __imp__sub_82785DD8(ctx, base);
}
#endif
// C: la reserva solo cambia de tamano sin texturas en uso (r5 = cuantas quiere)
PPC_FUNC(sub_8276E508)
{
    const uint32_t r = ctx.r3.u32, quiere = ctx.r5.u32;
    const bool cambia = kLog && r == PPC_LOAD_U32(kReserva) && PPC_LOAD_U32(r + 44) + PPC_LOAD_U32(r + 60) != quiere;
    const uint32_t libres0 = cambia ? PPC_LOAD_U32(r + 44) : 0, uso0 = cambia ? PPC_LOAD_U32(r + 60) : 0;
    if (kN && g_escena && r == PPC_LOAD_U32(kReserva) && PPC_LOAD_U32(r + 60) && PPC_LOAD_U32(r + 44) + PPC_LOAD_U32(r + 60) != quiere)
    {
        uint32_t i = 0;
        for (uint32_t nodo = PPC_LOAD_U32(g_escena + 668); nodo && i < 256; nodo = PPC_LOAD_U32(nodo), i++)
        {
            const uint32_t luz = PPC_LOAD_U32(nodo + 8);
            const Ent* e = luz ? Busca(luz) : nullptr;
            if (e && e->tex && PPC_LOAD_U32(luz + 276) == e->tex) { Suelta(ctx, base, luz); g_n[SUELTA_C]++; }
        }
        g_ncons = 0;
    }
    __imp__sub_8276E508(ctx, base);
    if (cambia) { static int n = 0; if (n++ < 40) std::fprintf(stderr, "[turno] reserva: quiere %u; antes libres %u + en uso %u, despues %u + %u\n", quiere, libres0, uso0, PPC_LOAD_U32(r + 44), PPC_LOAD_U32(r + 60)); }
}
