// 30FK: copia en la suelta del arbol en primera persona y de las camaras, y el pintor lee de ahi. OBLIVION_ESCALON_MANOS=0 lo quita.
// 30FQ: tambien el arbol (huesos y piezas rigidas) de los personajes de la vista: las rigidas (pelo, cascos, armas) se leian al dibujar,
// ya movidas por L, y salian un fotograma por delante del cuerpo. OBLIVION_ESCALON_POSTURAS=0 lo quita.
// 30FQb: menos memoria tocada. Solo personajes que se mueven en pantalla (OBLIVION_ESCALON_POSTURAS_PX, pixeles a 720p por fotograma;
// 0 = todos), cercanos (OBLIVION_ESCALON_POSTURAS_DIST, unidades; 0 = todos), solo los nodos que D
// pide de verdad (se aprende de sus preguntas; OBLIVION_ESCALON_POSTURAS_CORTO=0 copia el arbol entero), filtro de bits delante de la
// tabla y el indice de cada hueso guardado por piel. OBLIVION_ESCALON_POSTURAS_CUENTA=1 cuenta.
#include <algorithm>
#include <vector>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "guest.h"
#include "escalon.h"
#include "escalon_manos.h"
#include "adelanta.h"   // 30FT

std::atomic<uintptr_t> g_manosHilo{0}, g_apuntaHilo{0};   // 30FT
extern "C" PPC_FUNC(__imp__sub_8278CA68);
extern "C" PPC_FUNC(__imp__sub_825B98A8);
PPC_EXTERN_FUNC(sub_825B9168);                // 30FL: RotateToCamera(nodo, camara) de NiBillboardNode
PPC_EXTERN_FUNC(sub_8259EE58);
namespace {
const PPCContext* g_pintorCtx = nullptr;     // 30FL: registros del pintor, para girar los letreros con su pila
constexpr uint32_t kJugador = 0x82B05140u;   // puntero al jugador
constexpr int kMax = 4096, kHuecos = 8192, kRaices = 128, kLista = 192, kPers = 64, kHuesosPiel = 96;
const bool kPosturas = [] { const char* e = std::getenv("OBLIVION_ESCALON_POSTURAS"); return !(e && std::atoi(e) == 0); }();
const bool kManos = [] { const char* e = std::getenv("OBLIVION_ESCALON_MANOS"); return !e || std::atoi(e) != 0; }();
const bool kCorto = [] { const char* e = std::getenv("OBLIVION_ESCALON_POSTURAS_CORTO"); return !e || std::atoi(e) != 0; }();
// 30FS: criterio de movimiento apagado de fabrica: con el, piezas FaceGen de personajes dados por quietos saltaban mas de 1 px.
// OBLIVION_ESCALON_POSTURAS_PX=0.5 lo enciende
const float kPx = [] { const char* e = std::getenv("OBLIVION_ESCALON_POSTURAS_PX"); return e ? (float)std::atof(e) : 0.f; }();
constexpr int kCent = 8;
const float kDist = [] { const char* e = std::getenv("OBLIVION_ESCALON_POSTURAS_DIST"); return e ? (float)std::atof(e) : 2000.0f; }();
// copia: el mundo en una linea de cache por nodo; el resto aparte
alignas(64) uint8_t g_mun[kMax][64];
struct Meta { uint32_t nodo, cam; uint8_t esf[16]; bool arbol; uint8_t libre[7]; }; Meta g_meta[kMax]; int g_n = 0;
struct Hueco { uint32_t nodo; uint16_t sello, i; };   // nodo -> copia; el sello evita borrar la tabla en cada fotograma
Hueco g_t[kHuecos]; uint16_t g_sello = 1;
uint64_t g_bits[256];                                 // 2 KB: que sitios de la tabla se han usado este fotograma
uint64_t g_nec[2][1024]; int g_necAct = 0;            // nodos que D ha pedido (dos tandas: se olvidan a las 600-1200 copias)
uint32_t g_raiz[kRaices]; int g_nRaiz = 0;       // personajes apuntados en el recorrido
uint32_t g_v[4096];                               // nodo ya mirado: es o no un personaje
struct Pers { uint32_t raiz, visto; uint16_t n, edad, copias; uint32_t nodo[kLista]; uint8_t let[kLista]; uint32_t cent[kCent]; float pos[kCent][12]; int activo; }; Pers g_pers[kPers];
struct Piel { uint32_t piel, n; int16_t rel[kHuesosPiel]; }; Piel g_piel[256];
long g_pQuietos = 0, g_pVeces = 0, g_pNodos = 0, g_pRaices = 0, g_pLejos = 0, g_pLleno = 0; double g_pMs = 0;
const bool kCuenta = std::getenv("OBLIVION_ESCALON_POSTURAS_CUENTA") != nullptr;
std::vector<uintptr_t> g_lin; long g_si = 0, g_no = 0, g_tabla = 0, g_cNod = 0, g_cFot = 0, g_cLin = 0;
inline void Lin(const void* p, size_t n) { if (__builtin_expect(kCuenta, 0)) for (uintptr_t a = (uintptr_t)p >> 6; a <= ((uintptr_t)p + n - 1) >> 6; a++) g_lin.push_back(a); }
void CuentaFot(int nodos)
{
    if (!kCuenta) return;
    std::sort(g_lin.begin(), g_lin.end()); g_cLin += std::unique(g_lin.begin(), g_lin.end()) - g_lin.begin(); g_lin.clear(); g_cNod += nodos;
    if (++g_cFot == 300) { std::fprintf(stderr, "[cuenta] por fotograma: nodos %.0f, bytes %.0f, preguntas si %.0f no %.0f (a la tabla %.0f), lineas %.0f\n", g_cNod / 300.0, g_cNod / 300.0 * 96, g_si / 300.0, g_no / 300.0, g_tabla / 300.0, g_cLin / 300.0); g_si = g_no = g_tabla = g_cNod = g_cFot = g_cLin = 0; }
}
inline uint32_t Sitio(uint32_t nodo) { return ((nodo >> 2) * 2654435761u) >> 19; }   // 13 bits
inline uint32_t Bit(uint32_t nodo) { return ((nodo >> 2) * 2654435761u) >> 16; }     // 16 bits
inline void Necesita(uint32_t nodo) { const uint32_t b = Bit(nodo); Lin(&g_nec[g_necAct][b >> 6], 8); g_nec[g_necAct][b >> 6] |= 1ull << (b & 63); }
inline bool Necesario(uint32_t nodo) { const uint32_t b = Bit(nodo); return ((g_nec[0][b >> 6] | g_nec[1][b >> 6]) >> (b & 63)) & 1; }
long g_veces = 0;
uint32_t g_cam[8]; long g_camUso[8]; int g_nCam = 0;   // camaras (NiCamera) que ha usado el pintor; se cambia la menos reciente
uint32_t g_hueco = 0;                         // desplazamiento en el jugador del nodo en primera persona
long g_original = 0; double g_ms = 0;
uint32_t g_camLet = 0;                        // 30FL: camara con la que el pintor gira los letreros
long g_girSuelta = 0, g_girD = 0, g_radio0 = 0;
bool Ok(uint32_t a) { return a >= 0x10000 && !(a & 3) && GuestIsCommitted(a) && GuestIsCommitted(a + 527); }
bool Es1aPersona(uint8_t* base, uint32_t n)
{
    if (!Ok(n)) return false;
    const uint32_t s = GLoad32(n + 8);
    return s >= 0x10000 && GuestIsCommitted(s) && GuestIsCommitted(s + 15) && !std::memcmp(base + GFOLD(s), "Player1stPerson", 16);
}
void Toma(uint8_t* base, int i)
{
    const uint32_t n = g_meta[i].nodo;
    std::memcpy(g_mun[i], base + GFOLD(n + 352), 64); std::memcpy(g_meta[i].esf, base + GFOLD(n + 264), 16);
    Lin(g_mun[i], 64); Lin(&g_meta[i], sizeof(Meta)); Lin(base + GFOLD(n + 352), 64); Lin(base + GFOLD(n + 264), 16);
}
int Busca(uint32_t nodo)   // indice de la copia, o -1
{
    const uint32_t s = Sitio(nodo);
    Lin(&g_bits[s >> 7], 8);
    if (!(g_bits[s >> 7] >> ((s >> 1) & 63) & 1)) { g_no++; return -1; }   // casi siempre: no esta, sin tocar la tabla
    g_tabla++;
    for (uint32_t h = s; ; h++)
    {
        const Hueco& t = g_t[h & (kHuecos - 1)]; Lin(&t, sizeof t);
        if (t.sello != g_sello) break;
        if (t.nodo == nodo) { g_si++; Lin(&g_meta[t.i], sizeof(Meta)); return t.i; }
    }
    g_no++;
    return -1;
}
void Copiar(uint8_t* base, uint32_t n, uint32_t cam = 0, bool arbol = true)
{
    if (g_n >= kMax) { g_pLleno++; return; }
    const uint32_t s = Sitio(n);
    uint32_t h = s;
    for (; g_t[h & (kHuecos - 1)].sello == g_sello; h++) if (g_t[h & (kHuecos - 1)].nodo == n) return;
    g_t[h & (kHuecos - 1)] = {n, g_sello, (uint16_t)g_n};
    g_bits[s >> 7] |= 1ull << ((s >> 1) & 63);
    Lin(&g_t[h & (kHuecos - 1)], sizeof(Hueco)); Lin(&g_bits[s >> 7], 8);
    g_meta[g_n].nodo = n; g_meta[g_n].cam = cam; g_meta[g_n].arbol = arbol; Toma(base, g_n); g_n++;
}
bool EsLetrero(uint32_t n)
{
    const uint32_t vt = GLoad32(n);
    return vt >= 0x82000000u && vt < 0x83000000u && !(vt & 3) && GLoad32(vt + 124) == 0x825B98A8u;
}
// 30FL: en la suelta (juego parado) se gira el letrero como lo haria D, para copiarlo ya girado. El pintor no ve cambiar ni un registro.
void Gira(uint8_t* base, uint32_t nodo, uint32_t cam)
{
    PPCContext c = *g_pintorCtx;
    const uint32_t csr = c.fpscr.getcsr(), r1 = c.r1.u32 - 0x1000;
    GStore32(r1, c.r1.u32);
    c.r1.u32 = r1; c.r3.u64 = nodo; c.r4.u64 = cam;
    sub_825B9168(c, base);
    c.fpscr.setcsr(csr);
}
void Recorre(uint8_t* base, uint32_t n, int prof, bool arbol = true)
{
    uint32_t cam = 0;
    if (g_camLet && Ok(g_camLet) && EsLetrero(n)) { cam = g_camLet; Gira(base, n, cam); g_girSuelta++; }
    Lin(base + GFOLD(n), 4); Lin(base + GFOLD(n + 260), 4); Lin(base + GFOLD(n + 516), 8);
    Copiar(base, n, cam, arbol);
    // NiNode: hijos en +516, cuenta (16 bits) en +522; una hoja no pasa la prueba del padre (+260)
    const uint32_t d = GLoad32(n + 516), k = __builtin_bswap16(*(const uint16_t*)(base + GFOLD(n + 522)));
    if (prof >= 32 || k > 256 || !Ok(d) || !GuestIsCommitted(d + 4 * k)) return;
    for (uint32_t i = 0; i < k; i++)
    {
        if (i + 1 < k) { const uint32_t s = AdelLee(d + 4 * i + 4); Adel(s + 256); Adel(s + 352); Adel(s + 512); }   // 30FT: el hermano siguiente
        const uint32_t h = GLoad32(d + 4 * i); if (Ok(h) && GLoad32(h + 260) == n) Recorre(base, h, prof + 1, arbol);
    }
}
// vuelve a copiar un letrero recien girado y lo que cuelga de el (solo lo que ya estaba copiado)
void Refresca(uint8_t* base, uint32_t n, int prof)
{
    if (const int i = Busca(n); i >= 0) Toma(base, i);
    const uint32_t d = GLoad32(n + 516), k = __builtin_bswap16(*(const uint16_t*)(base + GFOLD(n + 522)));
    if (prof >= 32 || k > 256 || !Ok(d) || !GuestIsCommitted(d + 4 * k)) return;
    for (uint32_t i = 0; i < k; i++) { const uint32_t h = GLoad32(d + 4 * i); if (Ok(h) && GLoad32(h + 260) == n) Refresca(base, h, prof + 1); }
}
void ApuntaCamara(uint32_t nodo)
{
    int i = 0; while (i < g_nCam && g_cam[i] != nodo) i++;
    if (i == g_nCam) { if (g_nCam < 8) g_nCam++; else { i = 0; for (int k = 1; k < 8; k++) if (g_camUso[k] < g_camUso[i]) i = k; } g_cam[i] = nodo; }
    g_camUso[i] = g_veces;
}
// 30FS: las piezas de la cabeza (FaceGen) van siempre en la lista, se hayan pedido ya o no
bool Cara(uint8_t* base, uint32_t n)
{
    const uint32_t s = GLoad32(n + 8);
    return s >= 0x10000 && GuestIsCommitted(s) && GuestIsCommitted(s + 7) && !std::memcmp(base + GFOLD(s), "FaceGen", 7);
}
// la lista de nodos de un personaje que D pide: solo al rehacerla se recorre el arbol (los punteros a padre e hijos)
void Lista(uint8_t* base, Pers& p, uint32_t n, int prof, bool todo)
{
    Lin(base + GFOLD(n), 4); Lin(base + GFOLD(n + 260), 4); Lin(base + GFOLD(n + 516), 8);
    const bool let = EsLetrero(n); todo = todo || let;   // un letrero va entero: al girarlo se rehace lo que cuelga
    if ((todo || Necesario(n) || Cara(base, n)) && p.n < kLista) { p.nodo[p.n] = n; p.let[p.n] = let; p.n++; }
    const uint32_t d = GLoad32(n + 516), k = __builtin_bswap16(*(const uint16_t*)(base + GFOLD(n + 522)));
    if (prof >= 32 || k > 256 || !Ok(d) || !GuestIsCommitted(d + 4 * k)) return;
    for (uint32_t i = 0; i < k; i++) { const uint32_t h = GLoad32(d + 4 * i); if (Ok(h) && GLoad32(h + 260) == n) Lista(base, p, h, prof + 1, todo); }
}
inline float Flota(uint32_t a) { const uint32_t v = GLoad32(a); float f; std::memcpy(&f, &v, 4); return f; }
// lo que se han movido unos cuantos nodos del personaje desde la suelta anterior: quieto, el adelanto de L no se ve
void Personaje(uint8_t* base, uint32_t raiz, float dist)
{
    int j = 0, viejo = 0;
    for (; j < kPers && g_pers[j].raiz != raiz; j++) if (g_pers[j].visto < g_pers[viejo].visto) viejo = j;
    if (j == kPers) { j = viejo; g_pers[j] = {}; g_pers[j].raiz = raiz; g_pers[j].edad = 1000; }
    Pers& p = g_pers[j];
    const bool seguido = p.visto == (uint32_t)g_veces;
    p.visto = (uint32_t)g_veces + 1;
    float mov = 0;
    for (int c = 0; c < kCent; c++)
    {
        const uint32_t n = p.cent[c]; if (!n || !Ok(n)) continue;
        Lin(base + GFOLD(n + 352), 60);
        // 30FS: tambien el giro (una cabeza que gira casi no se traslada): filas en +352, traslacion en +400; 12 = radio de una cabeza
        for (int k = 0; k < 12; k++) { if ((k & 3) == 3) continue; const float v = Flota(n + 352 + 4 * k); mov = std::max(mov, 12.f * std::fabs(v - p.pos[c][k])); p.pos[c][k] = v; }
        for (int k = 0; k < 3; k++) { const float v = Flota(n + 400 + 4 * k); mov = std::max(mov, std::fabs(v - p.pos[c][3 + 4 * k])); p.pos[c][3 + 4 * k] = v; }
    }
    // 834 = pixeles por radian a 720p con el campo de vision del juego
    if (!seguido || p.copias < 4 || kPx <= 0 || mov * 834.0f > kPx * std::max(dist, 1.0f)) p.activo = 8;
    if (p.activo <= 0) { g_pQuietos++; return; }
    p.activo--; g_pRaices++;
    // recien visto: a las 1, 2, 4 y 8 copias (va aprendiendo); despues cada 30
    if (p.edad >= (p.copias < 4 ? 1 << p.copias : 30)) { p.n = 0; Lista(base, p, raiz, 0, false); p.edad = 0; if (p.copias < 100) p.copias++; }
    p.edad++;
    if (p.edad == 1) for (int c = 0; c < kCent; c++)
    {   // centinelas repartidos por la lista
        uint32_t n = p.n ? p.nodo[(c * p.n + p.n / 2) / kCent] : 0;
        if (c < 2)   // 30FS: dos en la cabeza, la primera y la ultima pieza FaceGen de la lista
            for (int i = 0; i < p.n; i++) { const uint32_t m = p.nodo[c ? p.n - 1 - i : i]; if (Ok(m) && Cara(base, m)) { n = m; break; } }
        if (n != p.cent[c]) { p.cent[c] = n; if (n && Ok(n)) { for (int k = 0; k < 12; k++) p.pos[c][k] = Flota(n + 352 + 4 * k); for (int k = 0; k < 3; k++) p.pos[c][3 + 4 * k] = Flota(n + 400 + 4 * k); } }
    }
    for (int i = 0; i < p.n; i++)
    {
        const uint32_t n = p.nodo[i];
        if (!Ok(n)) continue;
        uint32_t cam = 0;
        if (__builtin_expect(p.let[i], 0) && g_camLet && Ok(g_camLet) && EsLetrero(n)) { cam = g_camLet; Gira(base, n, cam); g_girSuelta++; }
        Copiar(base, n, cam, false);
    }
    // con letreros, la lista se rehace cada vez: girar un nodo que ya no existe escribiria en memoria libre
    for (int i = 0; i < p.n; i++) if (p.let[i]) { p.edad = 1000; break; }
}
}  // namespace
void EscAdelanta(uint32_t nodo)   // 30FT: los dos mapas de bits que mirara EscMano(nodo)
{
    if (!g_escActivo) return;
    AdelH(&g_nec[g_necAct][Bit(nodo) >> 6]); AdelH(&g_bits[Sitio(nodo) >> 7]);
}

void EscPostEmpieza() { if (kPosturas) { g_nRaiz = 0; PonMarca(g_apuntaHilo, true); } }

// personaje = nodo con un hijo «Bip01» (o Bip02); se recuerda por nodo para no comparar nombres en cada fotograma
void EscPostApunta(uint8_t* base, uint32_t n)
{
    const uint32_t d = GLoad32(n + 516); const uint16_t k = __builtin_bswap16(*(const uint16_t*)(base + GFOLD(n + 522)));
    uint32_t clave = (n >> 2) * 2654435761u; clave = (clave ^ (d >> 2)) * 2246822519u + k;
    uint32_t& v = g_v[clave >> 20]; Lin(&v, 4);
    const uint32_t marca = (clave << 2) | 2;
    if ((v & ~1u) != marca)
    {
        v = marca;
        if (k && k < 64 && Ok(d) && GuestIsCommitted(d + 4 * k))
            for (uint32_t i = 0; i < k && !(v & 1); i++)
            {
                const uint32_t h = GLoad32(d + 4 * i); if (!Ok(h) || GLoad32(h + 260) != n) continue;
                const uint32_t s = GLoad32(h + 8); if (s < 0x10000 || !GuestIsCommitted(s) || !GuestIsCommitted(s + 7)) continue;
                const char* t = (const char*)base + GFOLD(s); v |= !std::memcmp(t, "Bip0", 4) && t[4] && !t[5];
            }
    }
    if ((v & 1) && g_nRaiz < kRaices) g_raiz[g_nRaiz++] = n;
}

const uint8_t* EscMano(uint32_t nodo)
{
    Necesita(nodo);
    const int i = Busca(nodo);
    return i >= 0 ? g_mun[i] : nullptr;
}

// todos los huesos de una piel: el indice de cada uno respecto al primero se guarda y solo se comprueba
void EscManoHuesos(uint8_t* base, uint32_t piel, uint32_t lista, uint32_t n, const uint8_t** m)
{
    const uint32_t h0 = GLoad32(lista);
    Necesita(h0);
    const int primero = Busca(h0);
    if (primero < 0 || n > kHuesosPiel) { for (uint32_t h = 0; h < n; h++) m[h] = EscMano(GLoad32(lista + 4 * h)); return; }
    Piel& p = g_piel[((piel >> 4) * 2654435761u) >> 24]; Lin(&p, sizeof p);
    if (p.piel != piel || p.n != n) { p.piel = piel; p.n = n; std::memset(p.rel, 0, sizeof p.rel); }
    for (uint32_t h = 0; h < n; h++)
    {
        const uint32_t hu = GLoad32(lista + 4 * h);
        int i = primero + p.rel[h];
        if (i >= 0 && i < g_n) Lin(&g_meta[i], sizeof(Meta));
        if (i < 0 || i >= g_n || g_meta[i].nodo != hu) { Necesita(hu); i = Busca(hu); if (i < 0) { m[h] = nullptr; continue; } p.rel[h] = (int16_t)(i - primero); }
        else if ((g_veces & 63) == 0) Necesita(hu);   // que no se olvide
        m[h] = g_mun[i];
    }
}

bool EscManoArbol(uint32_t nodo)
{
    const int i = Busca(nodo);
    return i >= 0 && g_meta[i].arbol;
}

const uint8_t* EscManoEsfera(uint32_t nodo)
{
    const int i = Busca(nodo);
    if (i < 0) return nullptr;
    uint32_t r; std::memcpy(&r, g_meta[i].esf + 12, 4);
    if (r && !(GLoad32(nodo + 276) & 0x7FFFFFFFu)) g_radio0++;   // L la tiene a medias: sin la copia no se pintaba
    return g_meta[i].esf;
}

static void Manos(uint8_t* base)
{
    const uint32_t jug = GLoad32(kJugador);
    if (!Ok(jug)) return;
    if (!g_hueco || !Es1aPersona(base, GLoad32(jug + g_hueco)))
    {   // se busca una vez: el campo del jugador que apunta al nodo «Player1stPerson»
        g_hueco = 0;
        for (uint32_t o = 4; o < 0xA00 && GuestIsCommitted(jug + o); o += 4) if (Es1aPersona(base, GLoad32(jug + o))) { g_hueco = o; std::fprintf(stderr, "[manos] arbol en primera persona en jugador+%u\n", o); break; }
        if (!g_hueco) return;
    }
    Recorre(base, GLoad32(jug + g_hueco), 0);
    for (int i = 0; i < g_nCam; i++) if (Ok(g_cam[i])) Copiar(base, g_cam[i], 0, false);
}

void EscManosSuelta(uint8_t* base, const PPCContext& pintor)
{
    PonMarca(g_apuntaHilo, false);
    if (!kManos && !kPosturas) return;
    g_pintorCtx = &pintor;
    const auto t0 = std::chrono::steady_clock::now();
    CuentaFot(g_n);
    g_n = 0; PonMarca(g_manosHilo, false);
    std::memset(g_bits, 0, sizeof g_bits); Lin(g_bits, sizeof g_bits);
    if (!++g_sello) { std::memset(g_t, 0, sizeof g_t); g_sello = 1; }
    if (g_veces % 600 == 599) { g_necAct ^= 1; std::memset(g_nec[g_necAct], 0, sizeof g_nec[0]); }
    if (kManos) Manos(base);
    const auto t1 = std::chrono::steady_clock::now();
    const int antes = g_n;
    // camara de la pasada principal (r3+8 de 82782B10): de lejos el adelanto de un fotograma no llega al pixel
    const uint32_t camara = GLoad32(pintor.r3.u32 + 8);
    float c[3] = {}; const bool hayCam = Ok(camara);
    if (hayCam) for (int k = 0; k < 3; k++) c[k] = Flota(camara + 400 + 4 * k);
    for (int i = 0; i < g_nRaiz; i++)
    {
        const uint32_t r = g_raiz[i];
        if (!Ok(r) || Busca(r) >= 0) continue;
        float dist = 1000;
        if (hayCam)
        {
            float d2 = 0; for (int k = 0; k < 3; k++) { const float d = Flota(r + 400 + 4 * k) - c[k]; d2 += d * d; }
            Lin(base + GFOLD(r + 400), 12);
            if (kCuenta) { static long hi[7], v = 0; const float d = __builtin_sqrtf(d2); hi[d < 500 ? 0 : d < 1000 ? 1 : d < 1500 ? 2 : d < 2000 ? 3 : d < 3000 ? 4 : d < 4000 ? 5 : 6]++;
                if (++v % 1000 == 0) std::fprintf(stderr, "[corte] personajes por distancia (%ld): <500 %ld, <1000 %ld, <1500 %ld, <2000 %ld, <3000 %ld, <4000 %ld, mas %ld\n", v, hi[0], hi[1], hi[2], hi[3], hi[4], hi[5], hi[6]); }
            dist = __builtin_sqrtf(d2);
            if (kDist > 0 && dist > kDist) { g_pLejos++; continue; }
        }
        if (kCorto) Personaje(base, r, dist); else { g_pRaices++; Recorre(base, r, 0, false); }
    }
    const bool hayPers = g_nRaiz > 0; g_nRaiz = 0;
    const auto t2 = std::chrono::steady_clock::now();
    PonMarca(g_manosHilo, g_n || hayPers);   // aunque aun no haya nada copiado, D tiene que preguntar para aprender
    g_ms += std::chrono::duration<double, std::milli>(t1 - t0).count();
    g_pMs += std::chrono::duration<double, std::milli>(t2 - t1).count(); g_pNodos += g_n - antes;
    if (++g_veces % 600 == 0) { std::fprintf(stderr, "[manos] %ld copias, %d nodos, %d camaras, %.4f ms de media, mallas a la original %ld, letreros girados en la suelta %ld, en D %ld, radio 0 evitado %ld\n", g_veces, antes, g_nCam, g_ms / g_veces, g_original, g_girSuelta, g_girD, g_radio0); }
    if (++g_pVeces % 600 == 0) { std::fprintf(stderr, "[posturas] por fotograma: %.1f personajes (%.1f de lejos y %.1f quietos sin copiar), %.0f nodos, %.0f bytes copiados, %.4f ms; sin sitio %ld\n", g_pRaices / 600.0, g_pLejos / 600.0, g_pQuietos / 600.0, g_pNodos / 600.0, g_pNodos / 600.0 * 96, g_pMs / 600.0, g_pLleno); g_pRaices = g_pNodos = g_pLleno = g_pLejos = g_pQuietos = 0; g_pMs = 0; }
}

void EscManosFin() { PonMarca(g_manosHilo, false); }
void EscManosOriginal() { g_original++; }

// Camara: r4 = posicion (nodo+400), r5/r6/r7 = direccion, arriba, derecha (copias en la pila), r8 = volumen (nodo+576 en una NiCamera)
PPC_FUNC(sub_8278CA68)
{
    if (!g_escActivo) { __imp__sub_8278CA68(ctx, base); return; }   // sin «dos nucleos», nada
    const uint32_t nodo = ctx.r4.u32 - 400;
    if (ctx.r8.u32 != nodo + 576 || !kManos) { __imp__sub_8278CA68(ctx, base); return; }
    if (HayManos())
        if (const uint8_t* m = EscMano(nodo))
        {
            const uint32_t r1 = ctx.r1.u32, t = r1 - 256;
            GStore32(t, r1); ctx.r1.u32 = t;
            std::memcpy(base + GFOLD(t + 128), m + 48, 12); std::memcpy(base + GFOLD(t + 144), m, 12); std::memcpy(base + GFOLD(t + 160), m + 16, 12); std::memcpy(base + GFOLD(t + 176), m + 32, 12);
            ctx.r4.u64 = t + 128; ctx.r5.u64 = t + 144; ctx.r6.u64 = t + 160; ctx.r7.u64 = t + 176;
            ApuntaCamara(nodo);
            __imp__sub_8278CA68(ctx, base);
            ctx.r1.u32 = r1; return;
        }
    ApuntaCamara(nodo);   // (solo el pintor llega aqui)
    __imp__sub_8278CA68(ctx, base);
}

// r4 = geometria, r10 = copia de su mundo que ha hecho quien llama (puede ser ya la de L): se le da la de la suelta.
// Los parametros por la pila (a partir de r1+84) se copian con el marco.
void EscManosDibuja(PPCContext& ctx, uint8_t* base, PPCFunc* f)
{
    const uint8_t* m = HayManos() ? EscMano(ctx.r4.u32) : nullptr;
    if (!m) { f(ctx, base); return; }
    const uint32_t r1 = ctx.r1.u32, t = r1 - 512;
    std::memcpy(base + GFOLD(t), base + GFOLD(r1), 256); GStore32(t, r1);
    std::memcpy(base + GFOLD(t + 384), m, 64);
    ctx.r1.u32 = t; ctx.r10.u64 = t + 384;
    f(ctx, base);
    ctx.r1.u32 = r1;
}
extern "C" PPC_FUNC(__imp__sub_827A9400);
PPC_FUNC(sub_827A9400) { EscManosDibuja(ctx, base, __imp__sub_827A9400); }

// 30FL: NiBillboardNode::OnVisible(nodo r3, recorte r4) = RotateToCamera(nodo, camara) + NiNode::OnVisible. Girado ya en la suelta con
// esa camara, solo se pinta; si no, se gira como el original, se apunta la camara y se rehace la copia antes de pintar.
PPC_FUNC(sub_825B98A8)
{
    const int i = HayManos() ? Busca(ctx.r3.u32) : -1;
    if (i < 0) { __imp__sub_825B98A8(ctx, base); return; }
    Meta* c = &g_meta[i];
    const uint32_t nodo = ctx.r3.u32, rec = ctx.r4.u32, cam = GLoad32(rec + 12), r1 = ctx.r1.u32;
    const uint64_t lr = ctx.lr;
    GStore32(r1 - 112, r1); ctx.r1.u32 = r1 - 112;
    if (c->cam != cam)
    {
        ctx.r4.u64 = cam;
        sub_825B9168(ctx, base);
        g_girD++; g_camLet = cam; c->cam = cam;
        Refresca(base, nodo, 0);
        ctx.r3.u64 = nodo; ctx.r4.u64 = rec;
    }
    sub_8259EE58(ctx, base);
    ctx.r1.u32 = r1; ctx.lr = lr;
}
