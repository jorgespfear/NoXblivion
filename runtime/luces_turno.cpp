// 30GG: repasar las luces por turnos. sub_82785410(raiz r3, luz r4) rehace entera la lista de geometrias que alcanza una luz (recorre
// todos los hijos de la raiz; ~400 us en Mariko) y sub_82786A08 (antorchas) la llama en cada fotograma, se mueva o no. De las llamadas
// que vienen de ahi solo se hacen: primera vez, lista vaciada (82795A98), otra raiz u otro NiLight, movida mas del 6 % del radio, radio
// cambiado mas de un 5 %, la anterior no llego a hacerse, el turno (una luz por fotograma, la que mas lleva, con kMin de espera minima)
// o 8 fotogramas de espera. El resto de llamadas (luz nueva, 82785550, rehacer todo) pasan siempre.
// OBLIVION_LUCES_TURNO=0: como antes. OBLIVION_LUCES_TURNO_MIN=n (6; 1 = sin espera minima). OBLIVION_LUCES_TURNO_LOG=1: cada 5 s.
// OBLIVION_LUCES_TURNO_COMPRUEBA=1 (solo PC): la lista que se iba a saltar se rehace y se compara con la que habria quedado.
// Luz: +228 lista (+232 primer nodo; nodo+0 siguiente, +8 geometria), +244 sin efecto, +256 NiLight. NiLight: +256 bit 0 oculta,
// +400 posicion en el mundo, +668 radio.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>
#include "guest.h"
#include "escalon.h"

extern "C" PPC_FUNC(__imp__sub_82785410);
__thread unsigned t_luzDentro = 0;   // dentro de 82786A08

namespace {
const bool kOn = [] { const char* e = std::getenv("OBLIVION_LUCES_TURNO"); return !e || std::atoi(e) != 0; }();
const unsigned kMax = 8;
const unsigned kMin = [] { const char* e = std::getenv("OBLIVION_LUCES_TURNO_MIN"); const int n = e ? std::atoi(e) : 6; return (unsigned)std::max(1, std::min(n, 8)); }();
const bool kLog = std::getenv("OBLIVION_LUCES_TURNO_LOG") != nullptr;
#ifdef __SWITCH__
constexpr bool kComp = false;
#else
const bool kComp = std::getenv("OBLIVION_LUCES_TURNO_COMPRUEBA") != nullptr;
#endif
constexpr float kMueve = 0.06f, kRadio = 0.05f;   // fraccion del radio
struct Ficha
{
    uint32_t luz = 0, raiz = 0, ni = 0;
    float p[3] = {}, r = 0;       // los del ultimo recalculo pedido
    unsigned fot = 0, visto = 0;  // fotograma de ese recalculo y de la ultima llamada
    bool vaciada = false, enCola = false, directo = false;   // directo: llamada de otro camino sin ejecutar
    float up[3] = {}, ur = 0;     // ultima llamada (solo registro)
    std::vector<uint32_t> lista;  // solo comprobacion: la que dejo el ultimo recalculo de verdad
};
Ficha g_f[32];
std::mutex g_mu;
unsigned g_fot = 1, g_fotTurno = 0;
uint32_t g_turno = 0;   // luz que tiene el turno en este fotograma

enum { DENTRO, FUERA, HECHOS, SALTADOS, NUEVA, VACIADA, PERDIDA, OTRA, MOVIDA, RADIO, TOPE, TURNO, NCNT };
long g_n[NCNT];
unsigned g_espera = 0;
float g_mueveMax = 0, g_radioMax = 0;   // entre dos llamadas seguidas, en fraccion del radio
long g_cComp = 0, g_cIguales = 0, g_cFaltan = 0, g_cSobran = 0, g_cMaxF = 0, g_cTotal = 0;
unsigned g_logFot = 0;

inline float LF(uint32_t a) { const uint32_t u = GLoad32(a); float f; std::memcpy(&f, &u, 4); return f; }
Ficha* Busca(uint32_t luz) { for (auto& f : g_f) if (f.luz == luz) return &f; return nullptr; }
Ficha* Nueva(uint32_t luz)
{
    Ficha* v = &g_f[0];
    for (auto& f : g_f) { if (!f.luz) { v = &f; break; } if (f.visto < v->visto) v = &f; }
    *v = Ficha(); v->luz = luz; return v;
}
std::vector<uint32_t> Lista(uint32_t luz)
{
    std::vector<uint32_t> v;
    for (uint32_t n = GLoad32(luz + 232); n && v.size() < 8192; n = GLoad32(n)) if (const uint32_t g = GLoad32(n + 8)) v.push_back(g);
    std::sort(v.begin(), v.end());
    return v;
}
// el turno del fotograma: entre las luces que se han pedido hace poco y ya pueden repetir, la que mas lleva
void Turno()
{
    if (g_fotTurno == g_fot) return;
    g_fotTurno = g_fot; g_turno = 0;
    unsigned edad = 0;
    for (const auto& f : g_f) if (f.luz && g_fot - f.visto <= 2 && !f.enCola && g_fot - f.fot >= kMin && g_fot - f.fot > edad) { edad = g_fot - f.fot; g_turno = f.luz; }
}
void Apunta(Ficha& f, uint32_t raiz, uint32_t ni)
{
    f.raiz = raiz; f.ni = ni; f.fot = g_fot; f.vaciada = false;
    for (int i = 0; i < 3; i++) f.p[i] = LF(ni + 400 + 4 * i);
    f.r = LF(ni + 668);
}
}

// Entrada en 82785410 (antes de todo lo demas). true = no hacerlo ahora
bool LuzTurnoSalta(PPCContext& ctx, uint8_t* base)
{
    if (!kOn && !kLog) return false;
    const uint32_t raiz = ctx.r3.u32, luz = ctx.r4.u32;
    if (!raiz || !luz || GLoad8(luz + 244)) return false;
    const uint32_t ni = GLoad32(luz + 256);
    if (!ni || (GLoad16(ni + 256) & 1)) return false;   // oculta: el original vacia la lista (y 82795A98 lo apunta)
    std::lock_guard<std::mutex> l(g_mu);
    const bool dentro = t_luzDentro != 0;
    g_n[dentro ? DENTRO : FUERA]++;
    Ficha* f = Busca(luz);
    float p[3]; for (int i = 0; i < 3; i++) p[i] = LF(ni + 400 + 4 * i);
    const float r = LF(ni + 668);
    auto Dist = [&](const float* q) { const float x = p[0] - q[0], y = p[1] - q[1], z = p[2] - q[2]; return std::sqrt(x * x + y * y + z * z); };
    if (kLog && f && r > 0)
    {
        if (f->ur > 0) { g_mueveMax = std::max(g_mueveMax, Dist(f->up) / r); g_radioMax = std::max(g_radioMax, std::fabs(r - f->ur) / r); }
        std::memcpy(f->up, p, sizeof p); f->ur = r;
    }
    if (!dentro)
    {   // los demas caminos, como siempre
        if (f) { f->visto = g_fot; f->directo = true; }
        return false;
    }
    Turno();
    int por = -1;
    if (!f) { f = Nueva(luz); por = NUEVA; }
    else if (f->vaciada) por = VACIADA;
    else if (f->enCola && f->fot != g_fot) por = PERDIDA;
    else if (f->raiz != raiz || f->ni != ni) por = OTRA;
    else if (!(Dist(f->p) <= kMueve * f->r)) por = MOVIDA;
    else if (!(std::fabs(r - f->r) <= kRadio * f->r)) por = RADIO;
    else if (g_fot - f->fot >= kMax) por = TOPE;
    else if (g_turno == luz && g_fot - f->fot >= kMin) por = TURNO;
    const unsigned visto = f->visto;
    f->visto = g_fot;
    if (!kOn) return false;
    if (por < 0)
    {
        g_n[SALTADOS]++;
        return !kComp;   // comprobando se hace igual, y Haz la compara (no es la pedida: enCola ya esta a false o la pedida va antes)
    }
    if (por != NUEVA && visto + 2 >= g_fot) g_espera = std::max(g_espera, g_fot - f->fot);   // (tras un menu o carga no cuenta)
    if (g_turno == luz) g_turno = 0;
    g_n[por]++; g_n[HECHOS]++;
    Apunta(*f, raiz, ni); f->enCola = true;
    return false;
}

// El original (ahora, o al cambio de fotograma si el escalonado lo aplazo)
void LuzTurnoHaz(PPCContext& ctx, uint8_t* base)
{
    const uint32_t raiz = ctx.r3.u32, luz = ctx.r4.u32;
    __imp__sub_82785410(ctx, base);
    if ((!kOn && !kLog) || !luz || GLoad8(luz + 244)) return;
    const uint32_t ni = GLoad32(luz + 256);
    std::lock_guard<std::mutex> l(g_mu);
    Ficha* f = Busca(luz);
    if (!f) return;
    if (!ni || (GLoad16(ni + 256) & 1)) { f->luz = 0; return; }
    if (kComp && !f->enCola && !f->directo)
    {   // comprobacion: lo que habria quedado (la lista del ultimo recalculo) frente a lo que sale ahora
        const std::vector<uint32_t> ahora = Lista(luz);
        std::vector<uint32_t> d;
        std::set_difference(ahora.begin(), ahora.end(), f->lista.begin(), f->lista.end(), std::back_inserter(d));
        const long faltan = (long)d.size(); d.clear();
        std::set_difference(f->lista.begin(), f->lista.end(), ahora.begin(), ahora.end(), std::back_inserter(d));
        const long sobran = (long)d.size();
        g_cComp++; g_cIguales += !faltan && !sobran; g_cFaltan += faltan; g_cSobran += sobran; g_cMaxF = std::max(g_cMaxF, faltan); g_cTotal += (long)ahora.size();
        return;
    }
    Apunta(*f, raiz, ni); f->enCola = f->directo = false;
    if (kComp) f->lista = Lista(luz);
}

// 82795A98 ha vaciado la lista de esta luz (oculta, fuera de la vista o destruida); puede llamarlo el pintor
void LuzTurnoVaciada(uint32_t luz)
{
    if (!kOn && !kLog) return;
    std::lock_guard<std::mutex> l(g_mu);
    if (Ficha* f = Busca(luz)) f->vaciada = true;
}

void LuzTurnoFot()   // kernel_vd.cpp, en VdSwap
{
    std::lock_guard<std::mutex> l(g_mu);
    g_fot++;
    if (g_fot == 2) std::fprintf(stderr, "[lturno] luces por turnos: %s, espera minima %u%s\n", kOn ? "si" : "no", kMin, kComp ? ", COMPROBANDO" : "");
    if (!kLog) return;
    static auto t0 = std::chrono::steady_clock::now();
    const auto t = std::chrono::steady_clock::now();
    if (t - t0 < std::chrono::seconds(5)) return;
    t0 = t;
    const double n = std::max(1u, g_fot - g_logFot); g_logFot = g_fot;
    int vivas = 0; for (const auto& f : g_f) vivas += f.luz && g_fot - f.visto <= 2;
    std::fprintf(stderr, "[lturno] %d luces; %.0f fot: llamadas de 82786A08 %.2f/fot, de otros %.2f/fot; recalculos %.3f/fot (%ld), saltados %ld; por: nueva %ld, vaciada %ld, sin hacer %ld, otra raiz/luz %ld, movida %ld, radio %ld, tope %ld, turno %ld; espera maxima %u; entre llamadas, mueve %.4f y radio %.4f (del radio)\n",
                 vivas, n, g_n[DENTRO] / n, g_n[FUERA] / n, g_n[HECHOS] / n, g_n[HECHOS], g_n[SALTADOS], g_n[NUEVA], g_n[VACIADA], g_n[PERDIDA], g_n[OTRA], g_n[MOVIDA], g_n[RADIO], g_n[TOPE], g_n[TURNO], g_espera, g_mueveMax, g_radioMax);
    if (kComp) std::fprintf(stderr, "[lturno] comprobacion: %ld listas saltadas rehechas, %ld iguales; geometrias que faltarian %ld (max %ld de golpe), que sobrarian %ld, de %ld\n", g_cComp, g_cIguales, g_cFaltan, g_cMaxF, g_cSobran, g_cTotal);
    std::memset(g_n, 0, sizeof g_n); g_espera = 0; g_mueveMax = g_radioMax = 0;
    g_cComp = g_cIguales = g_cFaltan = g_cSobran = g_cMaxF = g_cTotal = 0;
}
