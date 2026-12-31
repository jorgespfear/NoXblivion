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
#include "escalon.h"   // 30FC
#include "guest.h"
#include "pide.h"
#include "tapados.h"
#include "repdib.h"   // 30EY
#include "sombracono.h"   // 30FU
#include "adelanta.h"   // 30FT
#include "cajavista.h"   // 30GI
#include "agua.h"   // 30HB: g_enReflejo
#include <algorithm>
#include <cmath>
#include <cstring>
#include <chrono>
TapVis g_tapVis[kTapN];
std::atomic<uint32_t> g_tapFot{1};
TapPx g_tapPx[kTapN];   // 30FY C
std::atomic<uint16_t> g_tapLim[kTapN]; std::atomic<uint8_t> g_tapPoco[kTapN];   // 30HB B
// 30HB B: reflejo del agua mas ligero. MIN: se saltan (como los tapados) los objetos que pintan como mucho esos pixeles en la textura del
// reflejo (0 = no). CAPAS=0: no se pintan en el reflejo las capas de textura del terreno (pasada 297).
const uint32_t g_reflMin = [] { const char* e = std::getenv("OBLIVION_REFLEJO_MIN"); const int v = e && *e ? std::atoi(e) : 64; return (uint32_t)std::min(std::max(v, 0), 16000); }();
const uint32_t g_tapDim = [] { const char* e = std::getenv("OBLIVION_DIMINUTO"); return e ? (uint32_t)std::max(0, std::atoi(e)) : 0u; }();
extern std::atomic<int> g_fotoN;
bool g_tapHecho = false; long g_tapDiag[4]; long g_tapHist[5]; std::atomic<uint64_t> g_tapAud[13][3];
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
struct Obj { uint32_t geo = 0, clave = 0, ultimo = 0, contado = 0; uint8_t ceros = 0, z = 0; bool oculto = false, mano = false; uint16_t ficha = 0; float centro[3] = {}; uint32_t nace = 0; };   // 30FY z: comprobaciones seguidas a cero ya tapado; nace: desde cuando vale pix; ficha: indice + 1 en g_geo
Obj g_o[kTapN];
// 30FM: lo del arbol en primera persona no se salta nunca: al volver a entrar en pantalla (la antorcha al golpear) seguia dado por tapado
// unos fotogramas y la llama salia a trozos. OBLIVION_TAPADOS_MANOS=0 lo deja como antes.
const bool kSinManos = [] { const char* e = std::getenv("OBLIVION_TAPADOS_MANOS"); return !(e && std::atoi(e) == 0); }();
bool DePrimeraPersona(const uint8_t* base, uint32_t n)   // sube por los padres (+260) hasta «Player1stPerson»
{
    for (int k = 0; k < 24 && n >= 0x10000 && !(n & 3) && GuestIsCommitted(n) && GuestIsCommitted(n + 263); k++, n = PPC_LOAD_U32(n + 260))
    {
        const uint32_t s = PPC_LOAD_U32(n + 8);
        if (s >= 0x10000 && GuestIsCommitted(s) && GuestIsCommitted(s + 15) && !std::memcmp(base + GFOLD(s), "Player1stPerson", 16)) return true;
    }
    return false;
}
// 30FP: lo que se ha movido desde su aparicion anterior no se da por tapado: el que entra por un borde salia unos fotogramas sin trozos
// (estaba fuera de la pantalla con 0 pixeles). OBLIVION_TAPADOS_MOVIDO=0 lo quita; OBLIVION_TAPADOS_MOVIDO_U = unidades del juego (pruebas).
const bool kMovido = [] { const char* e = std::getenv("OBLIVION_TAPADOS_MOVIDO"); return !(e && std::atoi(e) == 0); }();
const float kMovidoU2 = [] { const char* e = std::getenv("OBLIVION_TAPADOS_MOVIDO_U"); const float u = e ? (float)std::atof(e) : 0.5f; return u * u; }();
long g_nMovido = 0;   // dados por tapados que se dibujan por haberse movido
const void* g_ctx = nullptr; int g_dentro = 0; uint32_t g_pase = 0xFFFF;
long g_porPase[512];
// (prueba) OBLIVION_TAPADOS_PASES=a-b: solo salta en esas pasadas
struct Rango { uint32_t a = 0, b = 0xFFFF; }; const Rango kRango = [] { Rango r; if (const char* e = std::getenv("OBLIVION_TAPADOS_PASES")) std::sscanf(e, "%u-%u", &r.a, &r.b); return r; }();
const Rango kNo = [] { Rango r{303, 323}; if (const char* e = std::getenv("OBLIVION_TAPADOS_NO")) std::sscanf(e, "%u-%u", &r.a, &r.b); return r; }();   // pasadas que nunca se saltan (manchas blancas)
long g_nRefl[2]; long g_nMal = 0;   // 30HB: saltados en el reflejo (capas, pocos pixeles); etiquetas puestas en otra geometria
long g_nSueltas[2]; long g_nLote[4];   // 30DQ: en lotes: vistos, saltados, etiquetas pedidas, etiquetas puestas
long g_n[5];   // vistos, saltados, medidos, pasan a tapados, reaparecen
// 30FY A: un solo testigo por geometria y camara: la primera pasada opaca del fotograma en la que esta tapada. Las demas pasadas tapadas se
// saltan sin medir mientras el testigo siga tapado; si vuelve a verse se destapan todas. OBLIVION_TAPADOS_TESTIGO=0: como antes.
const bool kTestigo = [] { const char* e = std::getenv("OBLIVION_TAPADOS_TESTIGO"); return !(e && std::atoi(e) == 0); }();
// 30FY B: con 8 comprobaciones seguidas a cero y la camara quieta, lo pequeno se revisa cada kRevisa3 fotogramas (lo grande, cada 8). 0 = apagado.
const uint32_t kRevisa3 = [] { const char* e = std::getenv("OBLIVION_TAPADOS_REVISA3"); return e ? (uint32_t)std::max(0, std::atoi(e)) : 16u; }();
// 30FY C: si la pasada principal de una geometria pinta menos de N pixeles (a 1280x720), se saltan sus pasadas anadidas: 266 y 305 (sombras),
// 291 (luz puntual sumada) y 297 (capas del terreno). La 299 no: su sombreador lleva EmittanceColor (lo que brilla). Sale por encima de 1,6 N.
const uint32_t& kDim = g_tapDim;
const float kDimLejos = [] { const char* e = std::getenv("OBLIVION_DIMINUTO_LEJOS"); return e ? (float)std::atof(e) : 700.0f; }();   // fuera del terreno, solo a mas de esta distancia (no personajes de cerca)
// (prueba de imagen) OBLIVION_DIMINUTO_ALTERNA=1: C solo con un numero par de fotos pedidas: la foto 1 y la 3 salen con C, la 2 y la 4 sin el
const bool kDimAlterna = std::getenv("OBLIVION_DIMINUTO_ALTERNA") != nullptr;
constexpr uint32_t kPrimeraAnadida = 266;   // por debajo, las pasadas opacas
inline bool Anadida(uint32_t p) { return p == 266 || p == 291 || p == 297 || p == 305; }
struct Geo { uint32_t geo = 0, cam = 0, ult = 0, testF = 0, testI = 0, destapa = 0, mainF = 0, max = 0, dimF = 0; bool desc = false, dim = false; };
constexpr uint32_t kGeoN = 4096;
Geo g_geo[kGeoN];
Geo* BuscaGeo(uint32_t geo, uint32_t cam, uint32_t fot)
{
    uint32_t h = ((geo >> 2) * 2654435761u ^ cam * 0x9E3779B1u) >> 9; Geo* libre = nullptr;
    for (int k = 0; k < 8; k++, h++)
    {
        Geo& x = g_geo[h & (kGeoN - 1)];
        if (x.geo == geo && x.cam == cam) { x.ult = fot; return &x; }
        if (!libre && (!x.geo || fot - x.ult > 120)) libre = &x;
    }
    if (!libre) return nullptr;
    *libre = Geo{}; libre->geo = geo; libre->cam = cam; libre->ult = fot; return libre;
}
long g_nRev, g_nTest, g_nDim[4]; uint64_t g_nsDecide;   // 30FY: comprobaciones, saltados por testigo, diminutos (266, 291, 297, 305), ns en Decide
float LeeF(const uint8_t* base, uint32_t a) { uint32_t v; std::memcpy(&v, base + a, 4); v = __builtin_bswap32(v); float f; std::memcpy(&f, &v, 4); return f; }
// 30DJ: camara de cada vista (acumulador +8): posicion en +264, giro 3x3 en +288 (filas de 16 bytes). Al moverse la camara aparecen objetos
// grandes que estaban tapados; por eso los que se verian grandes solo se saltan con la camara quieta (ver kGrande).
struct Cam { uint32_t dir = 0, usado = 0, desde = 0, previo = 0, pintados = 0; float p[3] = {}, g[9] = {}; };
Cam g_cams[16]; Cam* g_cam = nullptr;
// 30GY: el reflejo del agua va a turnos (agua.cpp), asi que «el fotograma anterior» es el anterior de ESA camara, hasta con 1 en blanco.
// Lo que se pinta en cada fotograma queda igual. OBLIVION_TAPADOS_CAMPREVIA=0 lo quita.
const bool kCamPrevia = [] { const char* e = std::getenv("OBLIVION_TAPADOS_CAMPREVIA"); return !(e && std::atoi(e) == 0); }();
Cam* Camara(const uint8_t* base, uint32_t dir, uint32_t fot)
{
    Cam* c = &g_cams[0];
    for (Cam& x : g_cams) { if (x.dir == dir) { c = &x; break; } if (x.usado < c->usado) c = &x; }
    float p[3], g[9]; for (int k = 0; k < 3; k++) p[k] = LeeF(base, dir + 264 + 4 * k); for (int k = 0; k < 9; k++) g[k] = LeeF(base, dir + 288 + 16 * (k / 3) + 4 * (k % 3));
    bool igual = c->dir == dir; for (int k = 0; k < 3; k++) igual &= std::fabs(p[k] - c->p[k]) < 0.25f; for (int k = 0; k < 9; k++) igual &= std::fabs(g[k] - c->g[k]) < 0.001f;
    if (c->dir != dir) c->usado = 0;   // hueco nuevo: sin anterior
    if (!igual) { c->dir = dir; c->desde = fot; std::memcpy(c->p, p, sizeof p); std::memcpy(c->g, g, sizeof g); }
    // 30HF: se llama varias veces por fotograma. pintados: en cuantos fotogramas ha pintado esta camara
    if (c->usado != fot) { c->previo = c->usado; c->usado = fot; c->pintados++; }
    return c;
}
// tamano aparente: radio / distancia de la esfera que envuelve al objeto (geometria +264: centro y radio, en el mundo) a la camara; dentro, 99
float Tamano(const uint8_t* base, uint32_t geo)
{
    float d2 = 0; for (int k = 0; k < 3; k++) { const float d = LeeF(base, geo + 264 + 4 * k) - LeeF(base, g_cam->dir + 264 + 4 * k); d2 += d * d; }
    const float r = LeeF(base, geo + 276), d = std::sqrt(d2); return d > r ? r / d : 99.0f;   // con numeros raros tambien 99
}
const float kGrande = [] { const char* e = std::getenv("OBLIVION_TAPADOS_GRANDE"); return e ? (float)std::atof(e) : 0.2f; }();
bool Permite(const uint8_t* base, uint32_t geo, uint32_t fot) { return fot != g_cam->desde || Tamano(base, geo) < kGrande; }
// 30HB A: OBLIVION_TAPADOS_LOTEFIX=0 deja los lotes y las 4 apariciones como antes
const bool kLoteFix = [] { const char* e = std::getenv("OBLIVION_TAPADOS_LOTEFIX"); return !(e && std::atoi(e) == 0); }();
// 30HD B: la niebla (pasada 322) no va al reflejo (OBLIVION_REFLEJO_NIEBLA=1 la devuelve). C: la niebla de la principal cuya pasada
// opaca se salto este fotograma la omite la GPU: no pintaria nada (OBLIVION_TAPADOS_NIEBLA=0 lo quita)
const bool kReflNiebla = [] { const char* e = std::getenv("OBLIVION_REFLEJO_NIEBLA"); return e && std::atoi(e) != 0; }();
const bool kTapNiebla = [] { const char* e = std::getenv("OBLIVION_TAPADOS_NIEBLA"); return !(e && std::atoi(e) == 0); }();
constexpr uint32_t kNieblaPase = 322;
long g_nNiebla[2];   // saltadas: reflejo, principal
struct Base { uint32_t geo = 0, cam = 0, salto = 0, pinto = 0; };   // ultimo fotograma en que alguna pasada se salto / se dibujo
constexpr uint32_t kBaseN = 8192;
Base g_base_[kBaseN];
Base* BuscaBase(uint32_t geo, uint32_t cam, uint32_t fot, bool crea)
{
    uint32_t h = ((geo >> 2) * 2654435761u ^ cam * 0x9E3779B1u) >> 9; Base* libre = nullptr;
    for (int k = 0; k < 8; k++, h++)
    {
        Base& x = g_base_[h & (kBaseN - 1)];
        if (x.geo == geo && x.cam == cam) return &x;
        if (!libre && (!x.geo || (x.salto != fot && x.pinto != fot))) libre = &x;
    }
    if (!crea || !libre) return nullptr;
    *libre = Base{}; libre->geo = geo; libre->cam = cam; return libre;
}
const bool kReflCapas = [] { const char* e = std::getenv("OBLIVION_REFLEJO_CAPAS"); return e && std::atoi(e) != 0; }();
Obj* Busca(uint32_t geo, uint32_t fot)   // hueco de este objeto en esta pasada (la n-esima vez que sale en el fotograma)
{
    // 30HB A: hasta 16 (el terreno tiene hasta 8 capas en la 297). Las vueltas de mas solo las da el que repite geometria
    const uint32_t tope = kLoteFix ? 16 : 4, cam = (g_cam->dir * 2654435761u) >> (kLoteFix ? 20 : 18) << (kLoteFix ? 20 : 18);
    for (uint32_t n = 0; n < tope; n++)
    {
        const uint32_t clave = g_pase | n << 16 | cam; uint32_t h = ((geo >> 2) * 2654435761u ^ clave * 0x9E3779B1u) >> 7;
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
void Marca(PPCContext& ctx, uint8_t* base, uint32_t dev, uint32_t v, uint32_t reg = kTapReg)   // como el D3D: escribe tras la posicion actual y pide sitio si se paso
{
    uint32_t p = PPC_LOAD_U32(dev);
    if (p > PPC_LOAD_U32(dev + 8)) { const PPCContext c = ctx; ctx.r3.u64 = dev; sub_8255D488(ctx, base); ctx = c; p = PPC_LOAD_U32(dev); }
    PPC_STORE_U32(p + 4, reg); PPC_STORE_U32(p + 8, v); PPC_STORE_U32(dev, p + 8);
}
}
// 30FU C: receptores de sombra (pasada 266) cuya esfera cae entera fuera de la piramide de la luz: no se mandan (sombracono.h). La matriz es
// la del mundo al recorte de la luz (luz + 16), la misma con la que se hacen las constantes del sombreador. OBLIVION_SOMBRACONO_AUDIT=1: no
// quita nada y mide con consultas de pixeles lo que habria quitado (tiene que salir a cero)
const bool kConoAudita = std::getenv("OBLIVION_SOMBRACONO_AUDIT") != nullptr;
static bool ConoFuera(const uint8_t* base, uint32_t pase, uint32_t num)
{
    if (num != 266) return false;
    auto vale = [](uint32_t a) { return a >= 0x40000000u && a < 0xC0000000u && GuestIsCommitted(a); };
    const uint32_t geo = PPC_LOAD_U32(pase), arr = PPC_LOAD_U32(pase + 12);
    if (!vale(geo) || !vale(arr) || PPC_LOAD_U8(pase + 8) != 1) return false;
    const uint32_t luz = PPC_LOAD_U32(arr); if (!vale(luz)) return false;
    float M[4][4]; for (int i = 0; i < 16; i++) M[i / 4][i % 4] = LeeF(base, luz + 16 + 4 * i);
    // z = k*w - a con a > 0, como en ConoMatriz (si no, no es un foco con proyeccion normal)
    float ww = 0, zw = 0; for (int i = 0; i < 3; i++) { ww += M[i][3] * M[i][3]; zw += M[i][2] * M[i][3]; }
    if (!(ww > 1e-12f)) return false;
    const float k = zw / ww, a = k * M[3][3] - M[3][2];
    if (!(k > 0.5f) || !(a > 0.0f)) return false;
    for (int i = 0; i < 3; i++) if (!(std::fabs(M[i][2] - k * M[i][3]) <= 1e-3f * k * std::sqrt(ww))) return false;
    float c[3]; for (int i = 0; i < 3; i++) c[i] = LeeF(base, geo + 264 + 4 * i);
    const float rad = LeeF(base, geo + 276); if (!(rad > 0.0f)) return false;
    const float margen = 1.05f * rad + 16.0f;
    auto fuera = [&](float nx, float ny, float nz, float d)
    {
        const float l = std::sqrt(nx * nx + ny * ny + nz * nz);
        return nx * c[0] + ny * c[1] + nz * c[2] + d < -margen * l;
    };
    for (int e = 0; e < 2; e++) for (float s : {1.0f, -1.0f})   // w +- x >= 0, w +- y >= 0
        if (fuera(M[0][3] + s * M[0][e], M[1][3] + s * M[1][e], M[2][3] + s * M[2][e], M[3][3] + s * M[3][e])) return true;
    if (fuera(M[0][2], M[1][2], M[2][2], M[3][2])) return true;   // z >= 0
    // sin plano lejano: mas alla del radio de la luz el sombreador aun puede pintar (medido, ver ConoRect)
    return false;
}
extern uint32_t g_aguaFot;   // agua.cpp: ultimo fotograma en que alguna lamina de agua se veia (o no se sabe)
void TapFot()   // VdSwap
{
    const uint32_t f = g_tapFot.fetch_add(1, std::memory_order_relaxed) + 1;
    AdelantaFotograma();   // 30FT
    CajaInforme(f);   // 30GI
    if (g_cono && f % 600 == 0)
    {   // 30FU
        static long v0 = 0, e0 = 0, r0 = 0, c0 = 0; static double a0 = 0;
        const long v = g_conoN.vistos, e = g_conoN.vacios, r = g_conoN.conRect, c = g_conoN.quitadosC.load(std::memory_order_relaxed); const double ar = g_conoN.area;
        std::fprintf(stderr, "[sombracono] 600 fotogramas: %ld receptores llegan a la GPU, %ld quitados por C, %ld vacios por B, recuadro medio %.1f %% de la pantalla (%ld)\n",
            v - v0, c - c0, e - e0, r > r0 ? 100.0 * (ar - a0) / (double)(r - r0) : 0.0, r - r0);
        if (kConoAudita) std::fprintf(stderr, "[sombracono] auditoria de C: %llu medidos, %llu con pixeles, %llu pixeles\n", (unsigned long long)g_tapAud[6][0].load(), (unsigned long long)g_tapAud[6][1].load(), (unsigned long long)g_tapAud[6][2].load());
        v0 = v; e0 = e; r0 = r; c0 = c; a0 = ar;
    }
    static const bool kLog = g_tapModo > 1 || std::getenv("OBLIVION_TAPADOS_LOG");
    if (kLog && f % 200 == 0)
    {
        std::fprintf(stderr, "[tapados] por fotograma: %.2f destapados por moverse (30FP)\n", g_nMovido / 200.0); g_nMovido = 0;
        std::fprintf(stderr, "[tapados] por fotograma: %.0f objetos, %.0f saltados, %.0f medidos; pasan a tapados %.1f, reaparecen %.1f\n", g_n[0] / 200.0, g_n[1] / 200.0, g_n[2] / 200.0, g_n[3] / 200.0, g_n[4] / 200.0);
        std::fprintf(stderr, "[tapados] gpu por fotograma: %.0f dibujos con etiqueta, %.0f sin consulta, %.0f a cero, %.0f con pixeles\n", g_tapDiag[0] / 200.0, g_tapDiag[1] / 200.0, g_tapDiag[2] / 200.0, g_tapDiag[3] / 200.0);
        std::fprintf(stderr, "[tapados] saltados por pasada:"); for (int k = 0; k < 512; k++) if (g_porPase[k] >= 100) std::fprintf(stderr, " %d:%.0f", k, g_porPase[k] / 200.0); std::fprintf(stderr, "\n");
        std::fprintf(stderr, "[tapados] pintan 1-4/5-16/17-64/65-256/mas pixeles, dibujos medidos por fotograma: %.1f/%.1f/%.1f/%.1f/%.1f\n", g_tapHist[0] / 200.0, g_tapHist[1] / 200.0, g_tapHist[2] / 200.0, g_tapHist[3] / 200.0, g_tapHist[4] / 200.0);
        std::fprintf(stderr, "[tapados] en lotes, por fotograma: %.0f objetos, %.0f saltados, %.1f etiquetas pedidas, %.1f puestas; sueltas %.0f, saltadas %.0f\n", g_nLote[0] / 200.0, g_nLote[1] / 200.0, g_nLote[2] / 200.0, g_nLote[3] / 200.0, g_nSueltas[0] / 200.0, g_nSueltas[1] / 200.0); std::memset(g_nLote, 0, sizeof g_nLote); g_nSueltas[0] = g_nSueltas[1] = 0;
        std::fprintf(stderr, "[tapados] 30HB por fotograma: reflejo %.1f capas saltadas, %.1f por pocos pixeles; etiquetas puestas en otra geometria %ld\n", g_nRefl[0] / 200.0, g_nRefl[1] / 200.0, g_nMal); g_nRefl[0] = g_nRefl[1] = 0;
        std::fprintf(stderr, "[tapados] 30HD por fotograma: niebla saltada %.1f en el reflejo, %.1f en la principal (auditoria: %.2f/%.3f/%.0f dibujos/pintaban/pixeles)\n", g_nNiebla[0] / 200.0, g_nNiebla[1] / 200.0, g_tapAud[12][0].exchange(0) / 200.0, g_tapAud[12][1].exchange(0) / 200.0, g_tapAud[12][2].exchange(0) / 200.0); g_nNiebla[0] = g_nNiebla[1] = 0;
        std::fprintf(stderr, "[tapados] 30FY por fotograma: %.1f comprobaciones de tapados, %.1f saltados por testigo; diminutos: 266 %.1f, 291 %.1f, 297 %.1f, 305 %.1f; Decide %.0f us\n",
                     g_nRev / 200.0, g_nTest / 200.0, g_nDim[0] / 200.0, g_nDim[1] / 200.0, g_nDim[2] / 200.0, g_nDim[3] / 200.0, g_nsDecide / 200.0 / 1000.0);
        g_nRev = g_nTest = 0; std::memset(g_nDim, 0, sizeof g_nDim); g_nsDecide = 0;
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
struct Dec { bool salta = false; uint32_t marca = 0, cgeo = 0, cpase = 0, ccls = 0; };   // marca: etiqueta con la que dibujarlo (0 = sin etiqueta). 30GI cgeo: la GPU saca su caja; ccls: auditoria
Dec DecideImp(const uint8_t* base, uint32_t geo, uint32_t dev)
{
    const uint32_t fot = g_tapFot.load(std::memory_order_relaxed);
    g_n[0]++;
    const bool refl = g_enReflejo && g_tapModo != 2;
    if (refl && !kReflCapas && g_pase == 297 && g_tapModo == 1) { g_nRefl[0]++; return {true, 0}; }   // 30HB B
    Obj* o = Busca(geo, fot);
    if (!o || !dev) return {};
    const uint32_t i = (uint32_t)(o - g_o); TapVis& v = g_tapVis[i];
    const uint32_t lim = refl ? g_reflMin : 0; g_tapLim[i].store((uint16_t)lim, std::memory_order_relaxed);   // 30HB B
    const bool nuevo = fot - o->ultimo > (kCamPrevia && fot - g_cam->previo == 2 ? 2u : 1u);
    // 30GY, 30HF: reloj de las revisiones: 1 por fotograma PINTADO (con fot, a turnos la mitad de lo tapado no se revisaba nunca)
    const uint32_t reloj = kCamPrevia ? g_cam->pintados : fot;
    if (nuevo) { o->oculto = false; o->ceros = o->z = 0; o->contado = o->nace = fot; o->mano = kSinManos && DePrimeraPersona(base, geo); }   // nuevo, o ayer no estaba en la vista
    if (o->mano) { o->ultimo = fot; return {}; }   // 30FM
    bool movido = false;
    if (kMovido)
    {
        float d2 = 0; for (int k = 0; k < 3; k++) { const float p = LeeF(base, geo + 264 + 4 * k), d = p - o->centro[k]; d2 += d * d; o->centro[k] = p; }
        movido = !nuevo && d2 > kMovidoU2;
        if (movido && o->oculto) g_nMovido++;
    }
    o->ultimo = fot;
    const uint32_t med = v.medido.load(std::memory_order_acquire), vis = v.visto.load(std::memory_order_acquire);
    const bool agua = [&] { const uint32_t a = PPC_LOAD_U32(0x82B000A8); return a && PPC_LOAD_U32(geo + 528) == a; }();   // 30DT: lleva el shader del agua
    if (agua && !(med > vis && fot - med < 16)) g_aguaFot = fot;
    const bool opaca = g_pase < kPrimeraAnadida;
    // 30FY: la ficha de la geometria solo se busca cuando hace falta (tapada, o pasada opaca/anadida con C)
    Geo* ge = nullptr;
    auto ficha = [&]
    {
        if (ge || g_tapModo == 2) return ge;
        if (o->ficha) { Geo& x = g_geo[o->ficha - 1]; if (x.geo == geo && x.cam == g_cam->dir) { x.ult = fot; return ge = &x; } }   // la de la otra vez, si sigue siendo suya
        ge = BuscaGeo(geo, g_cam->dir, fot); o->ficha = ge ? (uint16_t)(ge - g_geo + 1) : 0;
        return ge;
    };
    if ((kTestigo && o->oculto) || (kDim && (opaca || Anadida(g_pase)))) ficha();
    const bool quieta = fot - g_cam->desde >= 2;
    bool mideDim = false;   // 30FY C: la pasada opaca se mide cada poco para saber cuanto pinta (cada fotograma si es diminuta y la camara se mueve)
    if (ge && kDim && opaca) mideDim = (reloj + i) % 4 == 0 || (ge->dim && !quieta);
    auto pinta = [&](bool saltada)   // 30FY C: lo que pinta esta pasada opaca (si no se sabe, no se salta nada)
    {
        if (!ge || !kDim || !opaca) return;
        if (ge->mainF != fot) { ge->mainF = fot; ge->max = 0; ge->desc = false; }
        if (saltada) return;
        const uint32_t pf = g_tapPx[i].pixF.load(std::memory_order_acquire);
        if (!agua && pf > o->nace && fot - pf <= (quieta ? 32u : 8u)) ge->max = std::max(ge->max, g_tapPx[i].pix.load(std::memory_order_relaxed)); else ge->desc = true;
    };
    if (movido || !Permite(base, geo, fot))   // grande y con la camara en marcha: se dibuja, y lo medido ya no vale
    {
        o->oculto = false; o->ceros = o->z = 0; o->contado = fot; if (movido) o->nace = fot;
        pinta(false);
        return {false, agua || mideDim ? 0x80000000u | i << 16 | (fot & 0xFFFF) : 0u};
    }
    if (ge && kTestigo && o->oculto && ge->destapa > o->contado) { o->oculto = false; o->ceros = o->z = 0; o->contado = fot; g_n[4]++; }   // 30FY A: el testigo se ha visto
    if (vis > o->contado && vis >= med)   // lo ultimo que se sabe es que pinta (en el mismo fotograma manda el dibujo que pinta)
    {
        if (o->oculto) { o->oculto = false; g_n[4]++; if (ge && opaca) ge->destapa = fot; }
        o->ceros = o->z = 0; o->contado = vis;
    }
    else if (med > o->contado && med > vis)
    {
        o->contado = med;
        if (!o->oculto) { if (++o->ceros >= 2) { o->oculto = true; g_n[3]++; } }
        else if (o->z < 255) o->z++;
    }
    const bool vale = o->oculto && g_pase >= kRango.a && g_pase <= kRango.b && !(g_pase >= kNo.a && g_pase <= kNo.b);
    if (kTestigo && vale && ficha())
    {
        if (ge->testF == fot && ge->testI != i)
        {
            const Obj& t = g_o[ge->testI]; const TapVis& tv = g_tapVis[ge->testI];
            const uint32_t tvi = tv.visto.load(std::memory_order_acquire), tme = tv.medido.load(std::memory_order_acquire);
            if (t.geo == geo && t.oculto && !(tvi > t.contado && tvi >= tme))
            {
                pinta(true);
                g_n[1]++; g_nTest++; g_porPase[g_pase & 511]++;
                if (g_tapModo == 1) return {true, 0};
                return {false, 0xC0000000u | 8u << 16 | (fot & 0xFFFF)};
            }
            // el testigo ya se ve (aun sin pasar por aqui): fuera todas
            ge->destapa = fot; ge->testF = 0; o->oculto = false; o->ceros = o->z = 0; o->contado = fot; g_n[4]++;
            pinta(false);
            return {};
        }
        if (opaca && ge->testF != fot) { ge->testF = fot; ge->testI = i; }
    }
    const float tam = o->oculto ? Tamano(base, geo) : 0.0f;
    uint32_t cada = !o->oculto ? 4 : tam < 0.05f ? kRevisa2 : kRevisa;
    // 30FY B: lo pequeno (tam < 0.05) cada kRevisa3; lo grande como mucho cada 8 (al apartarse alguien no puede tardar tanto en salir)
    if (kRevisa3 && o->oculto && o->z >= 8 && quieta) cada = std::max(cada, tam < 0.05f ? kRevisa3 : std::min(kRevisa3, 8u));
    const bool mide = (reloj + i) % cada == 0 || (!o->oculto && o->ceros);
    if (vale && !mide)
    {
        pinta(true);
        g_n[1]++; g_porPase[g_pase & 511]++;
        const bool poco = lim && g_tapPoco[i].load(std::memory_order_relaxed);   // 30HB B
        g_nRefl[1] += poco;
        if (g_tapModo == 1) return {true, 0};
        if (g_tapModo == 3) return {false, 0xC0000000u | (poco ? 10u : Bin(tam)) << 16 | (fot & 0xFFFF)};
    }
    if (ge && kDim && !(kDimAlterna && (g_fotoN.load(std::memory_order_relaxed) & 1)) && Anadida(g_pase) && g_tapModo != 2 && ge->mainF == fot && !ge->desc && !agua)   // 30FY C
    {
        if (ge->dimF != fot) { ge->dimF = fot; ge->dim = ge->dim ? ge->max * 5 <= kDim * 8 : ge->max < kDim; }
        bool salta = ge->dim;
        if (salta && g_pase != 297)
        {
            float d2 = 0; for (int k = 0; k < 3; k++) { const float d = LeeF(base, geo + 264 + 4 * k) - LeeF(base, g_cam->dir + 264 + 4 * k); d2 += d * d; }
            salta = std::sqrt(d2) - LeeF(base, geo + 276) > kDimLejos;
        }
        if (salta)
        {
            g_nDim[g_pase == 266 ? 0 : g_pase == 291 ? 1 : g_pase == 297 ? 2 : 3]++;
            if (g_tapModo == 3) return {false, 0xC0000000u | 9u << 16 | (fot & 0xFFFF)};
            if (!o->oculto) { o->ceros = 0; o->contado = fot; }
            return {true, 0};
        }
    }
    pinta(false);
    if (!mide) return {false, mideDim ? 0x80000000u | i << 16 | (fot & 0xFFFF) : 0u};
    g_n[2]++; if (vale) g_nRev++;
    const bool muda = vale && g_tapModo == 1 && (g_tapPix || (lim && g_tapPoco[i].load(std::memory_order_relaxed)));   // 30HB B: revisar sin que asome un fotograma
    return {false, 0x80000000u | (muda ? kTapMuda : 0u) | i << 16 | (fot & 0xFFFF)};
}
// 30GI V: fuera de la vista con la camara en marcha, antes del aprendizaje de tapados (no toca sus cuentas)
inline bool SinProbar(uint32_t p) { return p >= kNo.a && p <= kNo.b; }
bool DeManos(const uint8_t* base, uint32_t geo, uint32_t fot)   // lo de primera persona no se toca (30FM)
{
    static uint32_t mGeo = 0, mFot = 0; static bool m = false;
    if (mGeo != geo || mFot != fot) { mGeo = geo; mFot = fot; m = DePrimeraPersona(base, geo); }
    return m;
}
Dec DecideCaja(const uint8_t* base, uint32_t geo, uint32_t dev)
{
    const uint32_t fot = g_tapFot.load(std::memory_order_relaxed);
    CajPide p;
    if (dev && g_pase < 512 && !SinProbar(g_pase) && fot - g_cam->desde < 2)   // no quieta (como en DecideImp)
    {
        p = CajaPrueba(base, geo, g_pase, g_cam->dir, fot);
        if ((p.fuera || p.aprende) && DeManos(base, geo, fot)) p = CajPide{};
    }
    if (p.fuera && !g_cajAud) { Dec r; r.salta = true; return r; }
    Dec r = DecideImp(base, geo, dev);
    if (!r.salta && p.aprende && CajaCupo(geo, g_pase, g_cam->dir, fot)) { r.cgeo = geo; r.cpase = g_pase | CajCam(g_cam->dir); }
    return r;
}
Dec DecideTodo(const uint8_t* base, uint32_t geo, uint32_t dev);
// 30HD: lo que rodea a la decision: la niebla que sobra y apuntar si las demas pasadas de este objeto se dibujan o no
Dec Decide(const uint8_t* base, uint32_t geo, uint32_t dev)
{
    const uint32_t fot = g_tapFot.load(std::memory_order_relaxed);
    if (g_pase == kNieblaPase)
    {
        if (g_tapModo != 1 && g_tapModo != 3) return DecideTodo(base, geo, dev);
        int caso = -1;
        if (g_enReflejo) { if (!kReflNiebla) caso = 0; }
        else if (kTapNiebla) { const Base* b = BuscaBase(geo, g_cam->dir, fot, false); if (b && b->salto == fot && b->pinto != fot) caso = 1; }
        if (caso < 0) return DecideTodo(base, geo, dev);
        if (g_tapModo == 3 && caso == 1) { Dec d; d.marca = 0xC0000000u | 12u << 16 | (fot & 0xFFFF); return d; }   // auditoria: se dibuja y se cuentan sus pixeles
        if (g_tapModo == 3) return DecideTodo(base, geo, dev);
        g_nNiebla[caso]++; Dec d;
        if (caso == 0) d.salta = true; else d.marca = kTapOmite;   // la principal solo se omite en la GPU (manchas blancas)
        return d;
    }
    const Dec d = DecideTodo(base, geo, dev);
    if (kTapNiebla && !g_enReflejo)
        if (Base* b = BuscaBase(geo, g_cam->dir, fot, true))
        {
            // la revision muda no pinta nada: cuenta como saltada. Solo una pasada opaca saltada permite quitar la niebla
            const bool muda = (d.marca & 0xE0000000u) == (0x80000000u | kTapMuda);
            const bool aud = g_tapModo == 3 && (d.marca & 0xC0000000u) == 0xC0000000u;   // auditando se dibuja, pero cuenta como saltada
            if (!d.salta && !muda && !aud) b->pinto = fot; else if (g_pase < kPrimeraAnadida || g_pase == 0xFFFF) b->salto = fot;
        }
    return d;
}
Dec DecideTodo(const uint8_t* base, uint32_t geo, uint32_t dev)
{
    if (g_cajOn) return DecideCaja(base, geo, dev);
    static const bool kCrono = g_tapModo > 1 || std::getenv("OBLIVION_TAPADOS_LOG");
    if (!kCrono) return DecideImp(base, geo, dev);
    const auto a = std::chrono::steady_clock::now(); const Dec d = DecideImp(base, geo, dev);
    g_nsDecide += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - a).count(); return d;
}
inline bool Etiqueta(const Dec& d) { return d.marca || d.cgeo || d.ccls; }
void Antes(PPCContext& ctx, uint8_t* base, uint32_t dev, const Dec& d)
{
    if (d.cgeo)   // que la GPU saque la caja de este dibujo
    {
        if (const uint32_t h = CajaHueco(base, g_cam->dir)) Marca(ctx, base, dev, h, kRegCajHueco);
        Marca(ctx, base, dev, d.cpase, kRegCajPase); Marca(ctx, base, dev, d.cgeo, kRegCajGeo);
    }
    if (d.ccls) Marca(ctx, base, dev, d.ccls, kRegCajCls);
    if (d.marca) Marca(ctx, base, dev, d.marca);
}
void Despues(PPCContext& ctx, uint8_t* base, uint32_t dev, const Dec& d)
{
    if (d.marca) Marca(ctx, base, dev, 0);
    if (d.cgeo) Marca(ctx, base, dev, 0, kRegCajGeo);
    if (d.ccls) Marca(ctx, base, dev, 0, kRegCajCls);
}
// 30GI L: receptores de la 266 que tapados no salta: primero la esfera contra la piramide de la luz y, si la cruza, la caja
void LuzCaja(const uint8_t* base, uint32_t pase, uint32_t geo, Dec& d)
{
    auto vale = [](uint32_t x) { return x >= 0x40000000u && x < 0xC0000000u && GuestIsCommitted(x); };
    const uint32_t arr = PPC_LOAD_U32(pase + 12);
    if (!vale(geo) || !vale(arr) || PPC_LOAD_U8(pase + 8) != 1) return;
    const uint32_t luz = PPC_LOAD_U32(arr), fot = g_tapFot.load(std::memory_order_relaxed); if (!vale(luz)) return;
    CajPide p = CajaLuz(base, geo, luz, g_cam->dir, fot);
    if ((p.fuera || p.aprende) && DeManos(base, geo, fot)) return;
    if (p.fuera)
    {
        if (!g_cajAud) { d.salta = true; return; }
    }
    if (p.aprende && !d.cgeo && CajaCupo(geo, g_pase, g_cam->dir, fot)) { d.cgeo = geo; d.cpase = g_pase | CajCam(g_cam->dir); }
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
    if (!Etiqueta(d)) { __imp__sub_825B0C60(ctx, base); return; }
    Antes(ctx, base, dev, d);
    __imp__sub_825B0C60(ctx, base);
    Despues(ctx, base, dev, d);
}
// 30DK: antes de preparar propiedades y luces. r4 = pase (+0 geometria), r5 = enum; el renderer es la global 0x82A96628.
// 30DU: lo mismo para la otra clase de geometria (NiTriShape::RenderImmediate, sub_825AE250: agua, particulas, mallas sueltas; ~83 por fotograma en
// la ciudad y 24 us cada una). Solo cuando viene de 8277F660. OBLIVION_TAPADOS_SUELTAS=0 lo quita.
extern "C" PPC_FUNC(TapImp_825AE250)
{
    if (!g_yaGeo || ctx.r3.u32 != g_yaGeo) { __imp__sub_825AE250(ctx, base); return; }
    const uint32_t dev = PPC_LOAD_U32(ctx.r4.u32 + 652); const Dec d = g_ya; g_yaGeo = 0;
    if (!Etiqueta(d) || !dev) { __imp__sub_825AE250(ctx, base); return; }
    Antes(ctx, base, dev, d); __imp__sub_825AE250(ctx, base); Despues(ctx, base, dev, d);
}
extern "C" PPC_FUNC(TapImp_8277F660)
{
    if ((g_cono & 4) && ConoFuera(base, ctx.r4.u32, ctx.r5.u32 & 0xFFFF))
    {
        g_conoN.quitadosC.fetch_add(1, std::memory_order_relaxed);
        const uint32_t pase = ctx.r4.u32;
        if (!kConoAudita) { PPC_STORE_U32(0x82AFC554, pase); PPC_STORE_U32(0x82AFC538, ctx.r5.u32 & 0xFFFF); return; }   // como tapados al saltar
        const uint32_t ag = g_yaGeo; const Dec ad = g_ya; g_yaGeo = PPC_LOAD_U32(pase); g_ya = Dec{}; g_ya.marca = kConoAudit;
        __imp__sub_8277F660(ctx, base);
        g_yaGeo = ag; g_ya = ad; return;
    }
    if (!g_tapModo || !kPronto || !g_dentro || !g_cam || &ctx != g_ctx) { __imp__sub_8277F660(ctx, base); return; }
    const uint32_t pase = ctx.r4.u32, geo = PPC_LOAD_U32(pase), rend = PPC_LOAD_U32(0x82A96628);
    static const bool kSueltas = [] { const char* e = std::getenv("OBLIVION_TAPADOS_SUELTAS"); return !(e && std::atoi(e) == 0); }();
    const uint32_t clase = geo ? PPC_LOAD_U32(PPC_LOAD_U32(geo) + 132) : 0;
    if (!geo || !rend || (clase != 0x825B0C60 && !(kSueltas && clase == 0x825AE250))) { __imp__sub_8277F660(ctx, base); return; }   // otra clase de geometria: como antes
    Dec d = Decide(base, geo, PPC_LOAD_U32(rend + 652));
    if (g_cajOn && !d.salta && (ctx.r5.u32 & 0xFFFF) == 266 && g_pase == 266) LuzCaja(base, ctx.r4.u32, geo, d);   // 30GI
    if (clase == 0x825AE250) { g_nSueltas[0]++; g_nSueltas[1] += d.salta; }
    if (d.salta) { PPC_STORE_U32(0x82AFC554, pase); PPC_STORE_U32(0x82AFC538, ctx.r5.u32 & 0xFFFF); return; }
    {   // 30FT: lo que leera el dibujo de esta geometria mas adelante, cuando ya este preparado todo lo demas
        Adel(AdelLee(geo + 420));   // primera propiedad (82594C70)
        // la lista de luces solo se sigue si tiene alguna: con cuenta 0 el puntero puede ser basura o memoria soltada
        const uint32_t num = ctx.r5.u32 & 0xFFFF, luz0 = PPC_LOAD_U8(pase + 8) ? AdelLee(AdelLee(pase + 12)) : 0;
        RepdibAdelanta(geo, num, g_cam->dir, luz0);
        EscAdelanta(geo);
    }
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
struct Marcado { uint32_t geo, pase; Dec d; };
Marcado g_lote[1024]; uint32_t g_loteN = 0, g_loteI = 0; bool g_enLote = false, g_enDib = false;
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
        else if (Etiqueta(d) && g_loteN < 1024) g_lote[g_loteN++] = {geo, pase, d};
        nodo = sig;
    }
    ctx = antes;
    if (!PPC_LOAD_U32(lista + 4)) return;
    g_enLote = true; original(ctx, base); g_enLote = false;
    g_nLote[2] += g_loteN;
}
// 30HB A: sub_8281D0B8 y sub_825B0CE8 se llaman una dentro de otra para el mismo nodo, y buscando por geometria cada nivel gastaba una
// etiqueta (las de las capas siguientes). Ahora solo cuenta la llamada de fuera y se busca por el pase del nodo, que el bucle del lote deja
// en 0x82AFC554 antes de dibujarlo (asi un nodo sin etiqueta tampoco coge la de otra capa de la misma geometria).
void DibujaLote(PPCContext& ctx, uint8_t* base, uint32_t geo, PPCFunc* original)   // en el orden de la lista: la siguiente etiqueta o ninguna
{
    if (!g_enLote || (kLoteFix && g_enDib)) { original(ctx, base); return; }
    uint32_t k = g_loteI;
    if (kLoteFix) { const uint32_t pase = PPC_LOAD_U32(0x82AFC554); while (k < g_loteN && g_lote[k].pase != pase) k++; }
    else while (k < g_loteN && g_lote[k].geo != geo) k++;   // alguno puede no llegar a dibujarse: se pasa al siguiente
    const uint32_t dev = PPC_LOAD_U32(PPC_LOAD_U32(0x82A96628) + 652);
    if (k >= g_loteN) { g_enDib = true; original(ctx, base); g_enDib = false; return; }
    g_nLote[3]++; g_loteI = k + 1; g_nMal += g_lote[k].geo != geo;
    const Dec d = g_lote[k].d;
    Antes(ctx, base, dev, d); g_enDib = true; original(ctx, base); g_enDib = false; Despues(ctx, base, dev, d);
}
}
extern "C" PPC_FUNC(TapImp_8281D6A0) { Lote(ctx, base, __imp__sub_8281D6A0); }
extern "C" PPC_FUNC(TapImp_8281F648) { Lote(ctx, base, __imp__sub_8281F648); }
extern "C" PPC_FUNC(TapImp_8281EB80) { Lote(ctx, base, __imp__sub_8281EB80); }
PPC_FUNC(sub_8281D0B8) { DibujaLote(ctx, base, ctx.r4.u32, __imp__sub_8281D0B8); }
PPC_FUNC(sub_825B0CE8) { DibujaLote(ctx, base, ctx.r3.u32, __imp__sub_825B0CE8); }
extern "C" PPC_FUNC(TapImp_82780E10) { if (!g_tapModo || &ctx != g_ctx) { __imp__sub_82780E10(ctx, base); return; } const uint32_t a = g_pase; g_pase = ctx.r4.u32 & 0xFFFF; PideLote(base, PPC_LOAD_U32(ctx.r3.u32 + 252 + 16 * g_pase)); __imp__sub_82780E10(ctx, base); g_pase = a; }
extern "C" PPC_FUNC(TapImp_82782B10) { CajaNuevaVista(); if (!g_tapModo) { __imp__sub_82782B10(ctx, base); return; } const uint32_t cam = PPC_LOAD_U32(ctx.r3.u32 + 8); Cam* const antes = g_cam; g_cam = cam ? Camara(base, cam, g_tapFot.load(std::memory_order_relaxed)) : nullptr; g_ctx = &ctx; g_dentro++; __imp__sub_82782B10(ctx, base); g_dentro--; g_cam = antes; }
#ifndef NOX_FASES   // con el medidor de fases los envuelve fases.cpp
PPC_FUNC(sub_825B0C60) { TapImp_825B0C60(ctx, base); }
PPC_FUNC(sub_8277F660) { TapImp_8277F660(ctx, base); }
PPC_FUNC(sub_82780E10) { TapImp_82780E10(ctx, base); }
PPC_FUNC(sub_8281D6A0) { TapImp_8281D6A0(ctx, base); }
PPC_FUNC(sub_825AE250) { TapImp_825AE250(ctx, base); }
PPC_FUNC(sub_8281F648) { TapImp_8281F648(ctx, base); }
PPC_FUNC(sub_8281EB80) { TapImp_8281EB80(ctx, base); }
PPC_FUNC(sub_82782B10) { if (__builtin_expect(g_escActivo, 0)) EscSuelta(base); TapImp_82782B10(ctx, base); }
#endif
uint32_t RepdibCam() { return g_cam ? g_cam->dir : 0; }   // 30EY
void TapAdelanta(uint32_t geo)   // 30FT: el hueco que mirara Busca (la primera vez en esta pasada)
{
    if (!g_cam) return;
    const uint32_t clave = g_pase | ((g_cam->dir * 2654435761u) >> 18) << 18, h = (((geo >> 2) * 2654435761u ^ clave * 0x9E3779B1u) >> 7) & (kTapN - 1);
    AdelH(&g_o[h]); AdelH(&g_tapVis[h]);
}
