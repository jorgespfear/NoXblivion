// 30GI: la mitad del hilo del juego y las cuentas (ver cajavista.h)
#include "cajavista.h"
#include "guest.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>
static bool Env0(const char* n) { const char* e = std::getenv(n); return e && std::atoi(e) == 0; }
const bool g_cajOn = !Env0("OBLIVION_CAJA_VISTA") && !Env0("OBLIVION_TAPADOS");
const bool g_cajLog = g_cajAud || std::getenv("OBLIVION_CAJA_LOG");
CajaGeo g_caj[kCajN];
CajVista g_cajVista[64];
std::atomic<uint64_t> g_cajAprN, g_cajAprNs, g_cajAprMax, g_cajAprV, g_cajDib;
namespace
{
float F(const uint8_t* base, uint32_t a) { uint32_t v; std::memcpy(&v, base + a, 4); v = __builtin_bswap32(v); float f; std::memcpy(&f, &v, 4); return f; }
// los planos de la vista actual: se calculan una vez por vista
struct Planos { uint32_t cam = 0, serie = 0; bool ortho = false; float p[5][4], n[5], m[16]; } g_pl;
uint32_t g_serie = 1, g_hueco = 0, g_huecoSerie = 0, g_huecoCam = 0;
// cupo de peticiones de caja
constexpr uint32_t kCupo = 8;
uint32_t g_cupoFot = 0, g_cupoN = 0;
struct Pedida { uint32_t clave = 0, fot = 0; } g_pedidas[1024];
// cuentas (cada 100 fotogramas, solo con OBLIVION_CAJA_LOG)
long g_nPru, g_nEsf, g_nCaja, g_nFuera, g_nLuz, g_nLuzEsf, g_nLuzFuera, g_nApr; uint64_t g_ns, g_nsL;
const Planos& PlanosDe(const uint8_t* base, uint32_t cam)
{
    if (g_pl.cam == cam && g_pl.serie == g_serie) return g_pl;
    g_pl.cam = cam; g_pl.serie = g_serie;
    for (int i = 0; i < 16; i++) g_pl.m[i] = F(base, cam + 512 + 4 * i);
    const float near = F(base, cam + 592);
    g_pl.ortho = PPC_LOAD_U8(cam + 600) != 0 || !(near > 0.1f && near < 1000.0f);
    const float* m = g_pl.m;
    for (int k = 0; k < 4; k++) { g_pl.p[0][k] = m[12 + k] + m[k]; g_pl.p[1][k] = m[12 + k] - m[k]; g_pl.p[2][k] = m[12 + k] + m[4 + k]; g_pl.p[3][k] = m[12 + k] - m[4 + k]; g_pl.p[4][k] = m[12 + k]; }
    g_pl.p[4][3] -= near;
    for (int i = 0; i < 5; i++) { const float* p = g_pl.p[i]; g_pl.n[i] = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]); }
    return g_pl;
}
// la esfera del objeto (geo+264, radio geo+276) entera dentro de los planos: entonces la caja tambien y no hay nada que probar
bool EsferaDentro(const uint8_t* base, uint32_t geo, const float (*p)[4], const float* n)
{
    const float c[3] = {F(base, geo + 264), F(base, geo + 268), F(base, geo + 272)}, r = F(base, geo + 276);
    for (int i = 0; i < 5; i++) if (!(p[i][0] * c[0] + p[i][1] * c[1] + p[i][2] * c[2] + p[i][3] >= r * n[i])) return false;
    return true;
}
struct CajaMundo { float c[3], e[3][3], marg; };   // centro, medios ejes, margen
void Mundo(const uint8_t* base, uint32_t geo, const float* mn, const float* mx, CajaMundo& w)
{
    const float es = F(base, geo + 412);
    float R[9], v[3], h[3];
    for (int i = 0; i < 9; i++) R[i] = F(base, geo + 352 + 16 * (i % 3) + 4 * (i / 3));   // en memoria van por columnas: mundo_a = suma R[3a+j] v_j
    for (int k = 0; k < 3; k++) { v[k] = 0.5f * (mn[k] + mx[k]); h[k] = 0.5f * (mx[k] - mn[k]); }
    for (int a = 0; a < 3; a++)
    {
        w.c[a] = F(base, geo + 400 + 4 * a) + es * (R[3 * a] * v[0] + R[3 * a + 1] * v[1] + R[3 * a + 2] * v[2]);
        for (int i = 0; i < 3; i++) w.e[i][a] = es * h[i] * R[3 * a + i];
    }
    w.marg = 0.02f * std::fabs(es) * std::sqrt(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]) + 1.0f;   // 1 % del tamano (diagonal) + 1 unidad
}
// entera fuera de alguno de los cinco planos (dentro = n.x + d >= 0)
bool Fuera(const CajaMundo& w, const float (*p)[4], const float* n)
{
    for (int k = 0; k < 5; k++)
    {
        float s = p[k][0] * w.c[0] + p[k][1] * w.c[1] + p[k][2] * w.c[2] + p[k][3];
        for (int i = 0; i < 3; i++) s += std::fabs(p[k][0] * w.e[i][0] + p[k][1] * w.e[i][1] + p[k][2] * w.e[i][2]);
        if (s < -w.marg * n[k]) return true;
    }
    return false;
}
// la caja de esta geometria para esta pasada y camara; true si vale
bool Busca(const uint8_t* base, uint32_t geo, uint32_t pase, uint32_t cam, uint32_t fot, float* mn, float* mx, bool& aprende)
{
    for (uint32_t h = (geo >> 2) * 2654435761u >> 19, k = 0; k < 8; k++)
    {
        CajaGeo& c = g_caj[(h + k) & (kCajN - 1)];
        if (c.geo.load(std::memory_order_acquire) != geo) continue;
        const uint32_t s = c.seq.load(std::memory_order_acquire); if (s & 1) return false;
        c.uso.store(fot, std::memory_order_relaxed);
        const uint32_t data = PPC_LOAD_U32(geo + 520);
        if (data != c.data) { aprende = true; return false; }
        uint32_t nv = 0, bnd[4] = {};
        if (data >= 0x40000000u && data < 0xC0000000u) { uint16_t v; std::memcpy(&v, base + data + 8, 2); nv = __builtin_bswap16(v); std::memcpy(bnd, base + data + 12, 16); }
        if (nv != c.nv || std::memcmp(bnd, c.bnd, 16)) { aprende = true; return false; }   // otra geometria en la misma direccion, o ha cambiado
        if (c.malo.load(std::memory_order_relaxed)) return false;
        const uint32_t clave = pase | CajCam(cam);
        for (uint32_t i = 0; i < kCajVer; i++)
        {
            const uint32_t v = c.ver[i].load(std::memory_order_acquire);
            if (!v) break;
            if ((v & 0x0FFFFFFFu) != clave) continue;
            if (v >> 28) return false;
            std::memcpy(mn, c.mn, 12); std::memcpy(mx, c.mx, 12);
            std::atomic_thread_fence(std::memory_order_acquire);
            return c.seq.load(std::memory_order_relaxed) == s;
        }
        aprende = true; return false;
    }
    aprende = true; return false;
}
// de vez en cuando lo que se iba a quitar se dibuja y se vuelve a mirar (vertices que cambian sin cambiar la esfera)
inline bool Repaso(uint32_t geo, uint32_t fot) { return ((fot + (geo >> 4)) & 63) == 0; }
}

void CajaNuevaVista() { g_serie++; }
bool CajaCupo(uint32_t geo, uint32_t pase, uint32_t cam, uint32_t fot)
{
    if (g_cupoFot != fot) { g_cupoFot = fot; g_cupoN = 0; }
    if (g_cupoN >= kCupo) return false;
    // la misma peticion no se repite en 32 fotogramas: una que no se pueda aprender no se queda con el cupo
    const uint32_t clave = geo ^ (pase | CajCam(cam)) * 0x9E3779B1u;
    Pedida& p = g_pedidas[(clave * 2654435761u) >> 22];
    if (p.clave == clave && fot - p.fot < 32) return false;
    p.clave = clave; p.fot = fot; g_cupoN++; g_nApr++;
    return true;
}
uint32_t CajaHueco(const uint8_t* base, uint32_t cam)
{
    if (g_huecoSerie == g_serie && g_huecoCam == cam) return 0;
    g_huecoSerie = g_serie; g_huecoCam = cam;
    const Planos& pl = PlanosDe(base, cam);
    CajVista& v = g_cajVista[++g_hueco & 63];
    std::memcpy(v.m, pl.m, sizeof v.m);
    return (g_hueco & 63) + 1;
}
CajPide CajaPrueba(const uint8_t* base, uint32_t geo, uint32_t pase, uint32_t cam, uint32_t fot)
{
    CajPide r;
    std::chrono::steady_clock::time_point a; if (g_cajLog) { a = std::chrono::steady_clock::now(); g_nPru++; }
    const Planos& pl = PlanosDe(base, cam);
    if (!pl.ortho)
    {
        if (EsferaDentro(base, geo, pl.p, pl.n)) { if (g_cajLog) g_nEsf++; }
        else
        {
            float mn[3], mx[3];
            if (Busca(base, geo, pase, cam, fot, mn, mx, r.aprende))
            {
                CajaMundo w; Mundo(base, geo, mn, mx, w); if (g_cajLog) g_nCaja++;
                r.fuera = Fuera(w, pl.p, pl.n);
                if (r.fuera && Repaso(geo, fot)) { r.fuera = false; r.aprende = true; }
            }
        }
    }
    if (g_cajLog) { g_nFuera += r.fuera; g_ns += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - a).count(); }
    return r;
}
// pasada 266: contra la piramide de la luz (mundo -> recorte de la luz en luz+16; sin plano lejano, como ConoFuera). Primero la esfera
CajPide CajaLuz(const uint8_t* base, uint32_t geo, uint32_t luz, uint32_t cam, uint32_t fot)
{
    CajPide r;
    std::chrono::steady_clock::time_point t; if (g_cajLog) { t = std::chrono::steady_clock::now(); g_nLuz++; }
    float M[4][4]; for (int i = 0; i < 16; i++) M[i / 4][i % 4] = F(base, luz + 16 + 4 * i);
    float ww = 0, zw = 0; for (int i = 0; i < 3; i++) { ww += M[i][3] * M[i][3]; zw += M[i][2] * M[i][3]; }
    if (!(ww > 1e-12f)) return r;
    const float k = zw / ww, a = k * M[3][3] - M[3][2];
    if (!(k > 0.5f) || !(a > 0.0f)) return r;
    for (int i = 0; i < 3; i++) if (!(std::fabs(M[i][2] - k * M[i][3]) <= 1e-3f * k * std::sqrt(ww))) return r;
    float p[5][4], n[5];
    for (int i = 0; i < 4; i++) { p[0][i] = M[i][3] + M[i][0]; p[1][i] = M[i][3] - M[i][0]; p[2][i] = M[i][3] + M[i][1]; p[3][i] = M[i][3] - M[i][1]; p[4][i] = M[i][2]; }
    for (int f = 0; f < 5; f++) n[f] = std::sqrt(p[f][0] * p[f][0] + p[f][1] * p[f][1] + p[f][2] * p[f][2]);
    if (EsferaDentro(base, geo, p, n)) { if (g_cajLog) g_nLuzEsf++; }
    else
    {
        float mn[3], mx[3];
        if (Busca(base, geo, 266, cam, fot, mn, mx, r.aprende))
        {
            CajaMundo w; Mundo(base, geo, mn, mx, w);
            r.fuera = Fuera(w, p, n);
            if (r.fuera && Repaso(geo, fot)) { r.fuera = false; r.aprende = true; }
        }
    }
    if (g_cajLog) { g_nLuzFuera += r.fuera; g_nsL += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t).count(); }
    return r;
}

void CajaInforme(uint32_t fot)
{
    if (!g_cajLog || fot % 100) return;
    const double N = 100.0;
    std::fprintf(stderr, "[caja] dibujos por fotograma: %.1f\n", g_cajDib.exchange(0) / N);
    std::fprintf(stderr, "[caja] V por fotograma: %.1f objetos (camara en marcha), %.1f con la esfera dentro, %.1f con caja, %.2f fuera, %.1f us; L: %.1f, %.1f esfera dentro, %.2f fuera, %.1f us; %.2f cajas pedidas\n",
                 g_nPru / N, g_nEsf / N, g_nCaja / N, g_nFuera / N, g_ns / N / 1000.0, g_nLuz / N, g_nLuzEsf / N, g_nLuzFuera / N, g_nsL / N / 1000.0, g_nApr / N);
    g_nPru = g_nEsf = g_nCaja = g_nFuera = g_nLuz = g_nLuzEsf = g_nLuzFuera = g_nApr = 0; g_ns = g_nsL = 0;
    const uint64_t an = g_cajAprN.exchange(0), ans = g_cajAprNs.exchange(0), amx = g_cajAprMax.exchange(0), av = g_cajAprV.exchange(0);
    if (an) std::fprintf(stderr, "[caja] aprender: %llu en 100 fotogramas, %.1f us de media, %.1f de maximo, %.0f vertices de media\n", (unsigned long long)an, ans / 1000.0 / an, amx / 1000.0, (double)av / an);
}

// ---- el sombreador de vertices: de que depende la posicion ----
// Corte hacia atras sobre el GLSL generado (bloques "{ ... }" de primer nivel). Ante la duda, no es rigido.
bool CajaRigido(const std::string& s)
{
    const size_t ini = s.find("void main() {"), fin = s.find("for (int k = 0; k < 15", ini);
    if (ini == std::string::npos || fin == std::string::npos) return false;
    struct B { size_t cab, a, z; std::string com; };
    std::string com; std::vector<B> bl; size_t abre = 0, cabi = 0;
    for (size_t p = ini; p < fin;)
    {
        size_t q = s.find('\n', p); if (q == std::string::npos) q = fin;
        const std::string l = s.substr(p, q - p);
        if (!abre && l.compare(0, 11, "  // vfetch") == 0) com = l;
        if (!abre && l.size() >= 3 && l.compare(0, 2, "  ") == 0 && l[2] != ' ' && l.back() == '{') { abre = q + 1; cabi = p; }
        else if (abre && l == "  }") { bl.push_back({cabi, abre, p, com}); com.clear(); abre = 0; }
        p = q + 1;
    }
    // necesarios: bit = componente; 64 registros y oP
    uint8_t nec[65] = {}; nec[64] = 15; bool pos = false;
    auto comp = [](char c) { return c == 'x' ? 1 : c == 'y' ? 2 : c == 'z' ? 4 : c == 'w' ? 8 : 0; };
    auto ident = [](char c) { return std::isalnum((unsigned char)c) || c == '_'; };
    for (size_t i = bl.size(); i--;)
    {
        const B& b = bl[i];
        std::vector<std::pair<int, uint8_t>> dest; std::vector<std::string> lineas;
        bool cond = s.compare(b.cab, 6, "  if (") == 0;
        for (size_t p = b.a; p < b.z;)
        {
            size_t q = s.find('\n', p); std::string l = s.substr(p, q - p); p = q + 1;
            const size_t n = l.find_first_not_of(' '); if (n == std::string::npos) continue; l.erase(0, n);
            if (l.compare(0, 2, "//") == 0) continue;
            if (l.find("pred ?") != std::string::npos || l.compare(0, 8, "if (pred") == 0 || l.compare(0, 4, "for ") == 0) cond = true;
            int reg = -1; size_t pt = 0;
            if (l.compare(0, 3, "oP.") == 0) { reg = 64; pt = 3; }
            else if (l[0] == 'r' && l.size() > 2 && std::isdigit((unsigned char)l[1])) { char* e = nullptr; const long v = std::strtol(l.c_str() + 1, &e, 10); if (*e == '.' && v < 64) { reg = (int)v; pt = (size_t)(e - l.c_str()) + 1; } }
            if (reg >= 0) { uint8_t m = 0; while (pt < l.size() && comp(l[pt])) m |= comp(l[pt++]); if (l.compare(pt, 3, " = ") == 0) dest.push_back({reg, m}); }
            lineas.push_back(l);
        }
        bool hace = false; for (auto& d : dest) hace |= (nec[d.first] & d.second) != 0;
        if (!hace) continue;
        if (!cond) for (auto& d : dest) nec[d.first] &= (uint8_t)~d.second;
        if (!b.com.empty())
        {
            const size_t o = b.com.find(" off="), f = b.com.find("fmt=");
            const int off = o == std::string::npos ? -1 : std::atoi(b.com.c_str() + o + 5), fmt = f == std::string::npos ? 0 : std::atoi(b.com.c_str() + f + 4);
            if (off != 0 || (fmt != 57 && fmt != 38 && fmt != 32)) return false;   // otro atributo mueve la posicion
            pos = true; continue;
        }
        for (const std::string& l : lineas)
        {
            const size_t ig = l.find(" = "); const std::string r = ig == std::string::npos ? l : l.substr(ig + 3);
            if (r.find("texture") != std::string::npos || r.find("texelFetch") != std::string::npos || r.find("vbw") != std::string::npos) return false;
            for (size_t p = 0; p < r.size(); p++)
            {
                if (p && ident(r[p - 1])) continue;
                if (r.compare(p, 2, "a0") == 0 && (p + 2 >= r.size() || !ident(r[p + 2]))) return false;
                if (r.compare(p, 5, "prevS") == 0) return false;
                if (r.compare(p, 3, "vC[") == 0)
                {
                    if (!std::isdigit((unsigned char)r[p + 3])) return false;
                    const int k = std::atoi(r.c_str() + p + 3); if (k > 3 && k < 240) return false;   // viento, huesos...
                }
                if (r[p] == 'r' && p + 1 < r.size() && std::isdigit((unsigned char)r[p + 1]))
                {
                    char* e = nullptr; const long v = std::strtol(r.c_str() + p + 1, &e, 10);
                    if (*e == '.' && v < 64) { size_t q = (size_t)(e - r.c_str()) + 1; while (q < r.size() && comp(r[q])) nec[v] |= comp(r[q++]); }
                }
            }
        }
    }
    return pos;
}
