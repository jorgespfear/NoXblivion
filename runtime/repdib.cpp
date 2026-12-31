// 30EY "repetir dibujos iguales". El motor y la D3D no se enteran del dibujo reutilizado: el hilo del juego no llama a sub_8278EFF8; pone en
// un anillo propio "repite la ficha N con estas constantes" (una escritura a un registro que no existe) y el hilo de la GPU cambia los
// registros, dibuja y los devuelve. Entre repetidos seguidos no se devuelven: solo al llegar otro paquete (g_repSucio, kernel_gpu.cpp).
// OBLIVION_REPDIB: 0 apagado, 1 usar (ajuste "Repetir dibujos iguales"). OBLIVION_REPDIB_REV: se revisa 1 de cada N (16).
//
// Registros que lee un dibujo (todos los regs[...] de gpu_soft.cpp y gpu_gl_impl.h; deko3d usa el mismo motor, dkgl no lee registros):
//  DE LA FICHA: formato del destino de color (bits 16-19 de 2001: la D3D lo elige segun la mezcla); estado 2104 210C 210D 210E 2200 2201 2202 2204 2205 2206 2302; bool/bucle 4900-4927; constantes de vertices y de pixeles
//               que leen sus dos sombreadores; constantes de busqueda (4800+) de sus flujos de vertices y sus texturas.
//  DE LA PASADA (en vivo): 2000 2001 (resto) 2002 200E 200F 2080 2081 2082 210F-2114 2208 y kTapReg (7F00).
//  No los lee un dibujo: 2318-231E (solo la copia/resolve).
#include "repdib.h"
#include "guest.h"
#include "tapados.h"
#include "adelanta.h"   // 30FT
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>
#include <x86/ssse3.h>
extern uint64_t g_cteEscritas[2];   // kernel_gpu.cpp (30CB)
extern bool g_gk30;   // 30GK (al final)
extern "C" PPC_FUNC(__imp__sub_8278EFF8);
bool g_repActivo = [] { const char* e = std::getenv("OBLIVION_REPDIB"); return e && std::atoi(e) != 0; }();
bool g_repSucio = false, g_repMira = false;
namespace
{
const uint32_t kRev = [] { const char* e = std::getenv("OBLIVION_REPDIB_REV"); const int n = e ? std::atoi(e) : 16; return (uint32_t)(n < 1 ? 1 : n > 240 ? 240 : n); }();
constexpr uint32_t kPase = 0x82AFC554u, kNum = 0x82AFC538u, kTabla = 0x82B00DF0u, kLuz = 0x82AFFF88u, kCamW = 0x82A9662Cu, kRend = 0x82A96628u;

// 30HG: el pase de luz lleva hasta 7 luces (1 direccional y 6 puntuales, c9-c22) y solo se guardaban 4: la 5a-7a quedaban con las del
// ultimo dibujo original y a la pared le faltaba la luz de la vela. OBLIVION_REPDIB_LUCES=4: como antes.
constexpr uint32_t kMaxLuz = 8;
const uint32_t kLuces = [] { const char* e = std::getenv("OBLIVION_REPDIB_LUCES"); const int n = e ? std::atoi(e) : (int)kMaxLuz; return (uint32_t)(n < 4 ? 4 : n > (int)kMaxLuz ? (int)kMaxLuz : n); }();
// palabra de la clave con el puntero a la luz i (las 4 primeras en 51..54; las demas, al final)
inline int PalLuz(uint32_t i) { return i < 4 ? 51 + (int)i : 73 + (int)i - 4; }
static_assert(73 + kMaxLuz - 4 <= 80, "la clave no tiene sitio para tantas luces");
uint32_t g_ids = 0;
struct M4 { float m[4][4]; };
struct Pred   // lo que calcula el hilo del juego para un dibujo
{
    uint32_t k = 0, frame = 0, luz = 0; uint8_t fase = 0, revision = 0, cambio = 0, nueva = 0;   // cambio: que grupo de la clave
    float mvp[16], ojo[4], lpos[kMaxLuz][4], lcol[kMaxLuz][4], amb[4], cubo[16], sombra[16], mundo[16], tras[16], alfa[4], emit[4], niebla[4], nieblaCol[4];
    uint8_t emit4 = 0, hayNiebla = 0; uint32_t geo = 0, num = 0, vt = 0, f46 = 0;
};
struct Ent   // lo guardado por clave (hilo del juego)
{
    uint32_t w[80]; uint32_t id = 0, frame = 0, n = 0; bool hayA = false; M4 A;
    // ronda 2: ultima captura pedida y la primera valida para este contenido de la clave; recursos atados en la captura
    uint32_t capSeq = 0, seqBase = 0, capFrame = 0, grupoNum = 0; uint64_t hRec = 0; uint32_t res[24]; uint8_t nRes = 0;
};
struct Cl { uint64_t a, b; bool operator==(const Cl& o) const { return a == o.a && b == o.b; } };
constexpr uint32_t kHuecos = 1 << 15, kEnts = 1 << 14, kVeces = 6;
struct Hueco { Cl k; uint32_t frame, veces, e[kVeces]; };   // e: indice + 1 en g_ents
Hueco* g_huecos; Ent* g_ents;   // (se reservan en RepdibInicia)
 uint32_t g_nHuecos = 0, g_nEnts = 0, g_vaciados = 0;
inline bool VDir(uint32_t a) { return a >= 0x40000000u && a < 0xC0000000u && GuestIsCommitted(a); }
Ent* Busca(const Cl& k, uint32_t f)
{
    if (g_nEnts >= kEnts || g_nHuecos >= kHuecos * 3 / 4) { std::memset(g_huecos, 0, kHuecos * sizeof(Hueco)); g_nHuecos = g_nEnts = 0; g_vaciados++; }
    for (uint32_t i = (uint32_t)(((k.a * 0x9E3779B97F4A7C15ull) ^ k.b) * 0xC2B2AE3D27D4EB4Full >> 32);; i++)
    {
        Hueco& h = g_huecos[i & (kHuecos - 1)];
        if (!h.k.a) { g_nHuecos++; h.k = k; }
        else if (!(h.k == k)) continue;
        if (h.frame != f) { h.frame = f; h.veces = 0; }
        if (h.veces >= kVeces) return nullptr;
        uint32_t& n = h.e[h.veces++];
        if (!n) { Ent& e = g_ents[g_nEnts]; e.id = 0; e.n = 0; e.hayA = false; e.capSeq = e.seqBase = 0; e.nRes = 0;
            n = ++g_nEnts; }
        __builtin_prefetch(&g_ents[n - 1]); __builtin_prefetch((const char*)&g_ents[n - 1] + 64); __builtin_prefetch((const char*)&g_ents[n - 1] + 128);
        return &g_ents[n - 1];
    }
}
// 1C: con la marca 0x4000 en geo+520 +46 la CPU reescribe el bufer de vertices: esas quedan fuera
inline bool Dinamica(uint32_t geo) { const uint32_t a = GLoad32(geo + 520); return VDir(a) && (GLoad32(a + 44) & 0x4000u); }
// la 1a luz del pase va en la clave: la misma geometria se repite por luz
Ent* BuscaDibujo(uint32_t geo, uint32_t num, uint32_t cam, uint32_t f)
{
    const uint32_t pase = GLoad32(kPase), arr = VDir(pase) ? GLoad32(pase + 12) : 0, l0 = VDir(arr) ? GLoad32(arr) : 0;
    return Busca({(uint64_t)geo << 32 | num, (uint64_t)cam << 32 | l0}, f);
}
inline uint32_t L32(uint32_t a) { return GLoad32(a); }
inline float F32(uint32_t a) { const uint32_t v = GLoad32(a); float f; std::memcpy(&f, &v, 4); return f; }
inline bool Vale(uint32_t a) { return a >= 0x40000000u && a < 0xC0000000u && GuestIsCommitted(a); }
inline simde__m128 V4(uint32_t a) { simde__m128i v = simde_mm_loadu_si128((const simde__m128i*)(g_base + GFOLD(a))); return simde_mm_castsi128_ps(simde_mm_shuffle_epi8(v, simde_mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12))); }
void Lee4(uint32_t a, M4& m) { for (int i = 0; i < 4; i++) simde_mm_storeu_ps(m.m[i], V4(a + 16 * i)); }
// producto fila por columna, (x+y)+(z+w), como vmsum4fp128
// 30FA: en ARM este fichero necesita -ffp-contract=off (tools/build_switch.sh): con fmadd cambia la ultima cifra
void Mul(const M4& a, const M4& b, M4& r)
{
    const simde__m128 b0 = simde_mm_loadu_ps(b.m[0]), b1 = simde_mm_loadu_ps(b.m[1]), b2 = simde_mm_loadu_ps(b.m[2]), b3 = simde_mm_loadu_ps(b.m[3]);
    for (int i = 0; i < 4; i++)
        simde_mm_storeu_ps(r.m[i], simde_mm_add_ps(simde_mm_add_ps(simde_mm_mul_ps(b0, simde_mm_set1_ps(a.m[i][0])), simde_mm_mul_ps(b1, simde_mm_set1_ps(a.m[i][1]))),
                                         simde_mm_add_ps(simde_mm_mul_ps(b2, simde_mm_set1_ps(a.m[i][2])), simde_mm_mul_ps(b3, simde_mm_set1_ps(a.m[i][3])))));
}
void Traspon(const M4& u, float* o) { simde__m128 a = simde_mm_loadu_ps(u.m[0]), b = simde_mm_loadu_ps(u.m[1]), c = simde_mm_loadu_ps(u.m[2]), d = simde_mm_loadu_ps(u.m[3]); SIMDE_MM_TRANSPOSE4_PS(a, b, c, d); simde_mm_storeu_ps(o, a); simde_mm_storeu_ps(o + 4, b); simde_mm_storeu_ps(o + 8, c); simde_mm_storeu_ps(o + 12, d); }
// inversa (A: de mundo a objeto) de la transformacion [R s | t] de geo+352, como dibctes: 825AF748 y filas por T[15]
void Inversa(PPCContext& ctx, uint8_t* base, uint32_t a10, M4& A)
{
    const PPCContext antes = ctx; const uint32_t s = (ctx.r1.u32 - 0x900u) & ~15u, T = s + 0x100;
    for (int i = 0; i < 16; i++) PPC_STORE_U32(T + 4 * i, 0);
    PPC_STORE_U32(s, ctx.r1.u32); ctx.r1.u32 = s; ctx.r3.u64 = a10; ctx.r4.u64 = T;
    sub_825AF748(ctx, base);
    const float e = F32(T + 60);
    std::memset(&A, 0, sizeof A);
    for (int f = 0; f < 3; f++) for (int c = 0; c < 3; c++) A.m[f][c] = F32(T + 16 * f + 4 * c) * e;
    for (int c = 0; c < 3; c++) A.m[3][c] = F32(T + 48 + 4 * c);
    A.m[3][3] = 1.0f;
    ctx = antes;
}
// como 82499138 (w = 1): x*A0 + (y*A1 + (z*A2 + A3)), cada producto y suma por separado
void Punto(const M4& A, const float* p, float* o)
{
    for (int j = 0; j < 3; j++) { float a = p[2] * A.m[2][j]; a += A.m[3][j]; float b = p[1] * A.m[1][j]; b += a; float c = p[0] * A.m[0][j]; o[j] = c + b; }
}
const char* const kGrupo[] = {"", "transformacion", "shader/propiedades/malla", "contenido de propiedades o malla", "pase", "luces (punteros)", "nueva", "material, propiedades o texturas"};

// clave corta: palabras leidas en bruto. [0..15] transformacion, 16-18 geo+520/524/528, 19-26 *(geo+520), 27-42 *(geo+524), 43-50 pase, 51-54 y 73-76 luces
void LeeClave(uint32_t geo, uint32_t P, uint32_t* w)
{
    std::memset(w, 0, 80 * 4);
    for (int i = 0; i < 16; i++) w[i] = L32(geo + 352 + 4 * i);
    w[16] = L32(geo + 520); w[17] = L32(geo + 524); w[18] = L32(geo + 528);
    Adel(w[16]); Adel(w[17]);   // 30FT: los dos a la vez
    if (Vale(w[16])) for (int i = 0; i < 8; i++) w[19 + i] = L32(w[16] + 4 * i);
    if (Vale(w[17])) for (int i = 0; i < 16; i++) w[27 + i] = L32(w[17] + 4 * i);
    const uint32_t pase = L32(kPase);
    if (Vale(pase)) for (int i = 0; i < 3; i++) w[43 + i] = L32(pase + 4 * i);   // +0 geometria, +4 enum, +8 cuantas luces
    w[45] &= 0xFF000000u;   // +9..11 es relleno
    const uint32_t arr = Vale(pase) ? L32(pase + 12) : 0, n = std::min<uint32_t>(w[45] >> 24, kLuces);   // +12 = punteros a las luces
    if (Vale(arr)) for (uint32_t i = 0; i < n; i++) w[PalLuz(i)] = L32(arr + 4 * i);
    // 30EY 1C: estado de propiedades del objeto en curso (renderer+12): alfa, niebla, material, propiedad del shader
    w[55] = P;
    if (!Vale(P)) return;
    w[56] = L32(P + 8); w[57] = L32(P + 12); w[58] = L32(P + 16); w[59] = L32(P + 24);
    Adel(w[59] + 384); Adel(w[59] + 672);   // 30FT
    if (Vale(w[58])) { w[60] = L32(w[58] + 308); w[61] = F32(w[58] + 312) < 1.0f; }
    const uint32_t sp = w[59];
    if (Vale(sp))
    {
        w[62] = L32(sp + 384); w[64] = F32(sp + 648) < 1.0f;
        for (int i = 0; i < 4; i++) { const uint32_t t = L32(sp + 0x2A0 + 4 * i); w[65 + i] = t; if (Vale(t)) w[69 + i] = L32(t); }   // 2A8 = brillo
    }
}
// alfa, emisivo y niebla como 827D04B0 / 827D0018 (la pasada 5)
void Material(PPCContext& ctx, uint8_t* base, const uint32_t* w, Pred& p)
{
    const uint32_t mat = w[58], sp = w[59], num = L32(kNum), P = w[55];
    const bool p5 = (num & 0xFFFF) == 5;
    simde_mm_storeu_ps(p.alfa, V4(0x82A65EE0u));
    if (Vale(mat))
    {
        const float a = F32(mat + 312);
        if (!p5 && !*(g_base + GFOLD(0x82AFF24Bu)) && num - 258u <= 6u && Vale(sp)) p.alfa[0] = a < 1.0f ? F32(sp + 648) * a : F32(sp + 648);
        else p.alfa[0] = a < 1.0f ? a : 1.0f;
    }
    p.hayNiebla = p5 || *(g_base + GFOLD(0x82B00838u + 15));
    if (p.hayNiebla)
    {
        const uint32_t fog = w[57];
        simde_mm_storeu_ps(p.nieblaCol, V4(0x82A65ED0u));
        p.niebla[0] = F32(0x8204BDE8u); p.niebla[1] = 0; p.niebla[2] = 1; p.niebla[3] = 0;
        if (Vale(fog))
        {
            const float cerca = F32(fog + 384), lejos = F32(fog + 388);
            if (cerca != 0.0f || lejos != 0.0f)
            {
                p.niebla[0] = lejos; p.niebla[1] = lejos - cerca;
                for (int k = 0; k < 3; k++) p.nieblaCol[k] = F32(fog + 264 + 4 * k);
                p.nieblaCol[3] = 1.0f;
            }
        }
    }
    std::memset(p.emit, 0, sizeof p.emit); p.emit4 = 0;
    if (!p5 && Vale(mat) && (L32(mat + 296) | L32(mat + 300) | L32(mat + 304)) && Vale(sp))
    {
        const bool mult = *(g_base + GFOLD(0x82A678C0u)) != 0;
        const float m = !mult ? 1.0f : F32(*(g_base + GFOLD(0x82AFC716u)) ? 0x82AFC940u : 0x82AFC93Cu);
        // como el juego: la propiedad del shader vale si su metodo +84 da 10 (82846E20: li r3,10); su +152 (8279EF88) devuelve la textura
        // de brillo (*(prop+0x2A8))[0]: si la hay el emisivo va a c4, si no se suma al ambiente. Sin llamadas virtuales.
        const uint32_t vt = L32(sp);
        if (!Vale(vt) && !(vt >= 0x82000000u && vt < 0x84000000u)) return;
        if (L32(vt + 84) != 0x82846E20u || L32(vt + 152) != 0x8279EF88u) return;
        const uint32_t brillo = L32(sp + 680);
        const bool a4 = Vale(brillo) && L32(brillo) != 0;
        for (int k = 0; k < 3; k++)
        {
            float v = F32(mat + 296 + 4 * k) * m;
            if (a4) p.emit[k] = !mult && v > 1.0f ? 1.0f : v;
            else { v += p.amb[k]; p.amb[k] = !mult && v > 1.0f ? 1.0f : v; }
        }
        p.emit4 = a4;
    }
}
void Predice(PPCContext& ctx, uint8_t* base, uint32_t geo, Ent& e, Pred& p)
{
    uint32_t w[80]; LeeClave(geo, L32(ctx.r3.u32 + 12), w);
    if (!e.n) p.nueva = 1;
    else if (std::memcmp(w, e.w, sizeof w))
    {
        p.cambio = std::memcmp(w, e.w, 64) ? 1 : std::memcmp(w + 16, e.w + 16, 12) ? 2 : std::memcmp(w + 19, e.w + 19, 96) ? 3 : std::memcmp(w + 43, e.w + 43, 32) ? 4 : std::memcmp(w + 51, e.w + 51, 16) ? 5 : 7;
        if (std::memcmp(w, e.w, 64)) e.hayA = false;
    }
    std::memcpy(e.w, w, sizeof w); e.n++;
    if (!e.hayA) { Inversa(ctx, base, geo + 352, e.A); e.hayA = true; }
    M4 W, C, V, P, t, u; W.m[0][3] = W.m[1][3] = W.m[2][3] = 0; const uint32_t rend = L32(kRend);
    float cam[3]; for (int k = 0; k < 3; k++) cam[k] = F32(kCamW + 4 * k);
    const float s = F32(geo + 352 + 60);
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) W.m[i][j] = F32(geo + 352 + 16 * i + 4 * j) * s;
    for (int j = 0; j < 3; j++) W.m[3][j] = F32(geo + 352 + 48 + 4 * j) - cam[j];
    W.m[3][3] = 1.0f;
    Lee4(rend + 2256, V); Lee4(rend + 2320, P); Mul(W, V, t); Mul(t, P, u);
    Traspon(u, p.mvp);
    std::memcpy(p.mundo, W.m, 64);
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) p.tras[4 * i + j] = i < 3 ? F32(geo + 352 + 16 * j + 4 * i) : 0.0f;
    p.tras[15] = F32(geo + 352 + 60);
    float luz[3]; for (int k = 0; k < 3; k++) luz[k] = F32(kLuz + 4 * k);
    const uint32_t pasada = L32(kNum);
    if (pasada - 258u <= 6u) for (int k = 0; k < 3; k++) p.ojo[k] = luz[k] - cam[k];
    else Punto(e.A, luz, p.ojo);
    p.ojo[3] = 1.0f;
    const int nLuz = std::max(1, (int)std::min<uint32_t>(w[45] >> 24, kLuces));
    for (int i = 0; i < nLuz; i++)   // tabla de luces del pase: color en +144+32i, posicion o direccion en +160+32i
    {
        simde_mm_storeu_ps(p.lcol[i], V4(kTabla + 144 + 32 * i));
        float q[4]; simde_mm_storeu_ps(q, V4(kTabla + 160 + 32 * i));
        if (q[3] <= 1.5f)
        {
            const float d[3] = {-q[0], -q[1], -q[2]}; float o[3];
            for (int j = 0; j < 3; j++) o[j] = d[0] * e.A.m[0][j] + d[1] * e.A.m[1][j] + d[2] * e.A.m[2][j];
            const float l = std::sqrt(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]), r = l > 0 ? 1.0f / l : 0;
            for (int j = 0; j < 3; j++) p.lpos[i][j] = o[j] * r;
            p.lpos[i][3] = 0;
        }
        else
        {
            Punto(e.A, q, p.lpos[i]);
            if (pasada == 265 || pasada == 266) { for (int j = 0; j < 3; j++) p.lpos[i][j] = s * p.lpos[i][j]; p.lpos[i][3] = q[3]; }
            else p.lpos[i][3] = q[3] / s;
        }
    }
    simde_mm_storeu_ps(p.amb, V4(kTabla));
    Material(ctx, base, w, p);
    const uint32_t n = w[45] >> 24, num = L32(kNum) & 0xFFFF;
    p.luz = n > 1 && !(num >= 265 && num <= 268) ? w[52] : w[51];
    C = W; for (int j = 0; j < 3; j++) C.m[3][j] = cam[j] + W.m[3][j];   // mundo absoluto
    std::memset(p.sombra, 0, sizeof p.sombra);
    for (int i = 0; i < 3; i++) { for (int j = 0; j < 3; j++) p.sombra[4 * i + j] = F32(geo + 352 + 16 * j + 4 * i); p.sombra[4 * i + 3] = C.m[3][i]; }
    p.sombra[15] = s;   // ShadowProj: transformacion sin escala; la 4a fila lleva la escala en w
    if (Vale(p.luz))
    {
        M4 M; Lee4(p.luz + 16, M);
        Mul(C, M, t);
        Traspon(t, p.cubo);
    }
    else std::memset(p.cubo, 0, sizeof p.cubo);
}
// que es cada registro: 0 como ayer, 1 calculado, 2 global del fotograma, 3 global por luz
struct Que { int clase = 0; const float* v = nullptr; const char* nom = "?"; };
Que Nombre(const Pred& p, uint32_t vs, uint32_t ps, bool esPs, int r)
{
    if (!esPs)
    {
        if (r < 4) return {1, p.mvp + 4 * r, "ModelViewProj"};
        if (vs == 0xF53CFED9u && r >= 10 && r < 14) return {1, p.cubo + 4 * (r - 10), "ObjToCubeMap"};
        if (r == 15) return p.hayNiebla ? Que{1, p.niebla, "FogParam"} : Que{2, nullptr, "FogParam"};
        if (r == 16) return p.hayNiebla ? Que{1, p.nieblaCol, "FogColor"} : Que{2, nullptr, "FogColor"};
        if (vs == 0x7DB9BCCEu || vs == 0x8A913D3Au)
        {
            if (r >= 21 && r < 25) return {1, p.sombra + 4 * (r - 21), "ShadowProj"};
            if (r == 25) return {3, nullptr, "ShadowProjData"};
            if (r == 26) return {2, nullptr, "ShadowProjTransform"};
        }
        return {0, nullptr, "vc"};
    }
    if (ps == 0xAEFEBD89u)
    {
        if (r == 0) return {1, p.amb, "AmbientColor"};   // cambia con la hora del dia (se veia al atardecer)
        if (r == 9) return {1, p.lcol[0], "LightColor"};
        if (r == 10) return {1, p.lpos[0], "LightData.pos"};
    }
    else
    {
        if (r == 0) return {1, p.amb, "AmbientColor"};
        if (r == 1 && (ps == 0xB6840F41u || ps == 0x19375058u || ps == 0xD8C9421Du || ps == 0x03144133u || ps == 0xB333A7C3u || ps == 0x96A44DC9u || ps == 0x60A1087Eu || ps == 0xBB08B9F8u || ps == 0x0A8C6D83u)) return {1, p.ojo, "EyePosition"};
        if (r == 3) return {1, p.alfa, "MatAlpha"};
        if (r == 4 && p.emit4) return {1, p.emit, "MatEmit"};
        if (r >= 9 && r < 9 + 2 * (int)kLuces) return (r - 9) & 1 ? Que{1, p.lpos[(r - 9) / 2], "LightData.pos"} : Que{1, p.lcol[(r - 9) / 2], "LightData.color"};
    }
    return {0, nullptr, "pc"};
}
// 0 igual a bit, 1 dentro de 1e-5 (relativo al mayor del registro, suelo 1), 2 distinto
int Compara(const float* a, const float* b)
{
    if (!std::memcmp(a, b, 16)) return 0;
    float m = 1; for (int k = 0; k < 4; k++) m = std::max(m, std::max(std::fabs(a[k]), std::fabs(b[k])));
    for (int k = 0; k < 4; k++) if (!(std::fabs(a[k] - b[k]) <= 1e-5f * m)) return 2;
    return 1;
}
// pasadas cuya gran mayoria de dibujos es de la familia (medido en PC, ronda 1)
inline bool EsFamilia(uint32_t num) { return (num >= 232 && num <= 243 && num != 233) || num == 245 || num == 247 || num == 249 || num == 253 || num == 255 || num == 256 || num == 266; }
bool Familia(uint32_t vs) { return vs == 0x7DB9BCCEu || vs == 0x8A913D3Au || vs == 0xF53CFED9u || vs == 0x9C2F5ED6u || vs == 0xDBF0211Cu; }

// ---- anillo propio entre el hilo del juego y el de la GPU ----
enum : uint8_t { kCaptura = 1, kRepite = 2 };
struct Orden { uint8_t tipo = 0; uint32_t ficha = 0, seq = 0, seqBase = 0, num = 0; Pred p; };
constexpr uint32_t kAnillo = 4096;
Orden* g_anillo; uint32_t g_escritas = 0; std::atomic<uint32_t> g_leidas{0};
// lo que el hilo de la GPU publica de cada ficha: ultima captura buena (0: no vale), texturas y flujos que usa
std::atomic<uint32_t> *g_listo, *g_usaTex, *g_usaVb;

// ================= hilo del juego =================
struct Juego
{
    uint32_t frame = 0, seq = 0;
    // por que no se repite (el primer motivo que se cumple)
    enum { kNuevo, kCambiado, kViejo, kRevision, kSinFicha, kGrupo1, kRecurso, kLleno, kPendiente, kN };
    uint32_t vaciados = 0; float cam[3] = {};
} g_j;
struct Grupo { uint64_t k; uint32_t frame; };   // (pasada, luz) con un original ya puesto en este fotograma: sus globales estan al dia
Grupo* g_grupo;   // 1024
Grupo& BuscaGrupo(uint64_t k)
{
    uint32_t i = (uint32_t)((k * 0x9E3779B97F4A7C15ull) >> 40);
    for (int n = 0; n < 1024; n++, i++) { Grupo& g = g_grupo[i & 1023]; if (g.k == k || !g.k) { g.k = k; return g; } }
    std::memset(g_grupo, 0, 1024 * sizeof(Grupo)); g_grupo[i & 1023].k = k; return g_grupo[i & 1023];
}
void Marca(PPCContext& ctx, uint8_t* base, uint32_t dev, uint32_t v)
{
    uint32_t p = PPC_LOAD_U32(dev);
    if (p > PPC_LOAD_U32(dev + 8)) { const PPCContext c = ctx; ctx.r3.u64 = dev; sub_8255D488(ctx, base); ctx = c; p = PPC_LOAD_U32(dev); }
    PPC_STORE_U32(p + 4, kRepReg); PPC_STORE_U32(p + 8, v); PPC_STORE_U32(dev, p + 8);
}
// reserva una orden; nullptr si el anillo esta lleno (nunca se espera)
Orden* Reserva() { if (g_escritas - g_leidas.load(std::memory_order_acquire) >= kAnillo - 8) return nullptr; return &g_anillo[g_escritas % kAnillo]; }
void Manda(PPCContext& ctx, uint8_t* base, uint32_t dev) { std::atomic_thread_fence(std::memory_order_release); Marca(ctx, base, dev, ++g_escritas); }
// recursos D3D atados que usa el dibujo: texturas (dev+12704+4*s), flujos (dev+12560+8*k) e indices (dev+12532)
uint64_t HuellaRec(const uint32_t* res, int n)
{
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < n; i++)
    {
        const uint32_t a = res[i];
        if (i + 3 < n) Adel(res[i + 3]);   // 30FT
        // tipo en los bits 16-18 de la 1a palabra (1 vertices, 2 indices, 3 textura). Los bufers miden 20 bytes (direccion y tamano en +12
        // y +16); en +20 ya empieza el recurso vecino, cuya 1a palabra cambia al atarlo
        const uint32_t c0 = L32(a) & 0x7FFFFu; const bool tex = (c0 >> 16) == 3;
        h = (h ^ c0) * 1099511628211ull;
        for (int k = tex ? 16 : 12; k <= (tex ? 36 : 16); k += 4) h = (h ^ L32(a + k)) * 1099511628211ull;
    }
    return h;
}
void GuardaRecursos(Ent& e, uint32_t dev, uint32_t tex, uint32_t vb)
{
    e.nRes = 0;
    auto mete = [&](uint32_t a) { if (!Vale(a) || e.nRes >= 24) return; for (int i = 0; i < e.nRes; i++) if (e.res[i] == a) return; e.res[e.nRes++] = a; };
    for (uint32_t u = tex; u; u &= u - 1) mete(L32(dev + 12704 + 4 * __builtin_ctz(u)));
    for (uint32_t u = vb; u; u &= u - 1) mete(L32(dev + 12560 + 8 * __builtin_ctz(u)));
    mete(L32(dev + 12532));
    e.hRec = HuellaRec(e.res, e.nRes);
}
void Vacia() { std::memset(g_huecos, 0, kHuecos * sizeof(Hueco)); g_nHuecos = g_nEnts = 0; g_j.vaciados++; }
void Fotograma(PPCContext& ctx, uint8_t* base, uint32_t dev, uint32_t f)
{
    Juego& j = g_j;
    j.frame = f;
    // cargar partida, puertas y viajes: la camara salta; fuera todas las fichas
    const uint32_t raiz = L32(0x82B05A14u), camara = Vale(raiz) ? L32(raiz + 640) : 0;
    float c[3] = {j.cam[0], j.cam[1], j.cam[2]}; if (Vale(camara)) for (int k = 0; k < 3; k++) c[k] = F32(camara + 400 + 4 * k);
    const float d = std::fabs(c[0] - j.cam[0]) + std::fabs(c[1] - j.cam[1]) + std::fabs(c[2] - j.cam[2]);
    if (d > 400.0f) Vacia();
    std::memcpy(j.cam, c, sizeof c);
}
void Original(PPCContext& ctx, uint8_t* base) { __imp__sub_8278EFF8(ctx, base); }
}

PPC_FUNC(sub_8278EFF8)
{
    if (!g_repActivo) { __imp__sub_8278EFF8(ctx, base); return; }
    const uint32_t rend = PPC_LOAD_U32(kRend), dev = rend ? PPC_LOAD_U32(rend + 652) : 0, geo = ctx.r4.u32;
    if (!dev || !geo) { __imp__sub_8278EFF8(ctx, base); return; }
    Juego& j = g_j;
    const uint32_t f = g_tapFot.load(std::memory_order_relaxed);
    if (f != j.frame) Fotograma(ctx, base, dev, f);
    const uint32_t num = L32(kNum);
    if (!EsFamilia(num & 0xFFFFFFFFu) || Dinamica(geo)) { Original(ctx, base); return; }
    if (kLuces > 4)
    {   // 30HG: mas luces de las que caben en la ficha: original
        const uint32_t pase = L32(kPase);
        if (Vale(pase) && (L32(pase + 8) >> 24) > kLuces) { Original(ctx, base); return; }
    }
    Ent* pe = BuscaDibujo(geo, num, RepdibCam(), f);
    if (!pe) { Original(ctx, base); return; }
    Ent& e = *pe; const uint32_t idx = (uint32_t)(pe - g_ents);
    if (!e.id) e.id = ++g_ids;
    const uint32_t visto = e.frame;
    static Pred p; p = Pred();
    Predice(ctx, base, geo, e, p);
    p.num = num; p.frame = f; p.geo = geo; e.frame = f;
    Grupo& g = BuscaGrupo((uint64_t)num << 32 | p.luz);
    const bool distinta = p.nueva || p.cambio || !e.seqBase;
    const uint32_t listo = g_listo[idx].load(std::memory_order_acquire);
    const bool fichaOk = !distinta && listo && (int32_t)(listo - e.seqBase) >= 0 && f - e.capFrame <= kRev + 2;
    const bool revision = (e.id + f) % kRev == 0;
    int no = -1;
    if (distinta) no = p.nueva || !e.seqBase ? Juego::kNuevo : Juego::kCambiado;
    else if (f - visto > 4) no = Juego::kViejo;
    else if (!fichaOk) no = Juego::kSinFicha;
    else if (g.frame != f) no = Juego::kGrupo1;
    else if (!e.nRes || HuellaRec(e.res, e.nRes) != e.hRec) no = Juego::kRecurso;
    else if (revision) no = Juego::kRevision;
    else
    {   // la D3D guarda cambios de estado (p. ej. el destino de color, 2001) hasta el siguiente dibujo: si queda algo pendiente (dev+16..55),
        // los registros "de la pasada" aun no valen y toca original
        uint64_t pend = 0; for (int k = 0; k < 5; k++) { const bool x = (L32(dev + 16 + 8 * k) | L32(dev + 20 + 8 * k)) != 0; pend |= x; }
        if (pend) no = Juego::kPendiente;
    }
    Orden* o = Reserva();
    if (!o) { Original(ctx, base); return; }
    o->p = p; o->ficha = idx; o->num = num;
    if (no < 0)
    {
        o->seqBase = e.seqBase;
        // como la D3D al soltar un recurso: se le apunta la valla en curso, para que Lock o liberar esperen a la GPU
        const uint32_t valla = L32(dev + 10396);
        for (int i = 0; i < e.nRes; i++) PPC_STORE_U32(e.res[i] + 4, valla);
        o->tipo = kRepite; Manda(ctx, base, dev);
        return;
    }
    const bool valia = listo && e.capSeq && !distinta;   // ya se sabe que es de la familia: sus globales quedaran puestos
    o->seq = ++j.seq; if (distinta || !listo) e.seqBase = o->seq;
    e.capSeq = o->seq; e.capFrame = f;
    o->seqBase = e.seqBase;
    o->tipo = kCaptura;
    Manda(ctx, base, dev); Original(ctx, base); Marca(ctx, base, dev, 0);
    GuardaRecursos(e, dev, g_usaTex[idx].load(std::memory_order_relaxed), g_usaVb[idx].load(std::memory_order_relaxed));
    if (valia) g.frame = f;
}

// ================= hilo de la GPU =================
void RepdibAdelanta(uint32_t geo, uint32_t num, uint32_t cam, uint32_t luz0)   // 30FT: el hueco que mirara Busca
{
    if (!g_huecos || !EsFamilia(num)) return;
    const uint64_t a = (uint64_t)geo << 32 | num, b = (uint64_t)cam << 32 | luz0;
    AdelH(&g_huecos[(uint32_t)(((a * 0x9E3779B97F4A7C15ull) ^ b) * 0xC2B2AE3D27D4EB4Full >> 32) & (kHuecos - 1)]);
}
namespace
{
std::set<uint32_t> g_copias;   // destinos de copia (resolve): texturas de sombra
// los valores que no salen de la ficha, ya clasificados al capturar (antes se clasificaba cada registro en cada repeticion)
struct Parche { uint16_t i, cod, off; uint8_t tipo, k; };   // tipo 1 calculado (off: byte en Pred; cod: palabras seguidas), 2 global (cod, k), 3 destino de color
static inline bool Gk() { return g_gk30; }
struct Ficha
{
    std::vector<Parche> parches; bool hayNiebla = false, emit4 = false;
    uint32_t seq = 0, vs = 0, ps = 0, prim = 0, nidx = 0, idx = 0, endian = 0, nl = 4; bool autoIdx = false, idx32 = false;
    std::vector<uint16_t> r; std::vector<uint32_t> v;   // registros que lee el dibujo y sus valores
    uint32_t sombra = 0;   // texturas (bit por unidad) que son destino de copia
    uint32_t tex = 0, vb[8] = {}; int nVb = 0;
    uint64_t rId = 0;   // huella de la lista r
    uint32_t v2001 = 0, clasNl = 0, clasSombra = 0;   // 2001 de la captura; con que se clasifico
    std::vector<uint32_t> *cvs = nullptr, *cps = nullptr;
};
Ficha* g_fichas;
std::unordered_map<uint32_t, std::vector<uint32_t>> g_codigo[2];   // sombreadores por huella
struct Glo { uint32_t frame = ~0u; uint32_t v[6]; };
std::unordered_map<uint64_t, Glo> g_glo;   // globales del fotograma por (pasada, luz, registro)
inline uint64_t ClaveGlo(const Orden& o, uint32_t cod) { return (uint64_t)(o.num & 0xFFFF) << 48 | (uint64_t)cod << 32 | o.p.luz; }
std::unordered_map<const void*, std::vector<uint64_t>> g_mascPS;
// constantes de vertices que lee el shader: literales vC[N]; con direccionamiento relativo, todas (vC[256] es la declaracion)
std::unordered_map<uint32_t, std::vector<std::pair<int, int>>> g_vsUsa;
const std::vector<std::pair<int, int>>& ConstantesVS(uint32_t vs, const std::string& src)
{
    auto it = g_vsUsa.find(vs); if (it != g_vsUsa.end()) return it->second;
    bool u[256] = {}, rel = false; size_t q = 0;
    while ((q = src.find("vC[", q)) != std::string::npos)
    {
        q += 3; int n = 0; size_t i = q; while (i < src.size() && std::isdigit((unsigned char)src[i])) n = n * 10 + (src[i++] - '0');
        if (i == q || i >= src.size() || src[i] != ']') rel = true; else if (n < 256) u[n] = true;
    }
    auto& r = g_vsUsa[vs];
    if (rel) r.push_back({0, 256});
    else for (int i = 0; i < 256; ) { if (!u[i]) { i++; continue; } int j = i; while (j < 256 && u[j]) j++; r.push_back({i, j}); i = j; }
    return r;
}
// lo que dice DrawVS del dibujo en curso
struct Visto { int n = 0; uint32_t vs = 0, ps = 0, tex = 0; const std::vector<std::pair<int, int>>* rv = nullptr; uint64_t psm[4]; uint32_t vb[96]; int nVb = 0; } g_visto;
const Orden* g_cur = nullptr; uint32_t g_curPos = 0; int g_curDib = 0; bool g_curBien = false;
RepDibujo g_rep;
// registros cambiados por los repetidos y aun sin devolver: su valor verdadero; vez[r] = ultimo repetido que lee r
uint64_t g_lista = 0;   // lista del ultimo repetido puesto
uint32_t *g_verdad, *g_vez, g_nVez = 0; uint8_t* g_marcado; std::vector<uint16_t> g_sucios;
const uint16_t kEstado[] = {0x2001, 0x2104, 0x210C, 0x210D, 0x210E, 0x2200, 0x2201, 0x2202, 0x2204, 0x2205, 0x2206, 0x2302};
const uint16_t kPasada[] = {0x2000, 0x2002, 0x200E, 0x200F, 0x2080, 0x2081, 0x2082, 0x210F, 0x2110, 0x2111, 0x2112, 0x2113, 0x2114, 0x2208, 0x7F00};

// clasifica los registros de la ficha segun sus sombreadores (la clase solo depende de ellos y de dos marcas de Pred)
void Clasifica(Ficha& f, const Pred& p)
{
    f.parches.clear(); f.hayNiebla = p.hayNiebla; f.emit4 = p.emit4; f.clasNl = f.nl; f.clasSombra = f.sombra;
    for (size_t i = 0; i < f.r.size(); i++)
    {
        const uint32_t r = f.r[i];
        if (r == 0x2001) f.parches.push_back({(uint16_t)i, 0, 0, 3, 0});
        else if (r >= 0x4000 && r < 0x4800)
        {
            const bool esPs = r >= 0x4400; const int c = (int)((r - (esPs ? 0x4400 : 0x4000)) >> 2); const uint32_t k = r & 3;
            if (esPs && f.ps != 0xAEFEBD89u && c >= 9 + 2 * (int)f.nl && c < 49) continue;   // luces que no usa
            const Que q = Nombre(p, f.vs, f.ps, esPs, c);
            if (q.clase == 1)
            {   // 30GK: las palabras seguidas (registros y bytes de Pred) van en un solo parche
                const uint16_t off = (uint16_t)((const uint8_t*)(q.v + k) - (const uint8_t*)&p); Parche* a = f.parches.empty() ? nullptr : &f.parches.back();
                if (Gk() && a && a->tipo == 1 && i == (size_t)a->i + a->cod && off == a->off + 4 * a->cod) a->cod++;
                else f.parches.push_back({(uint16_t)i, 1, off, 1, (uint8_t)k});
            }
            else if (q.clase) f.parches.push_back({(uint16_t)i, (uint16_t)(r - k), 0, 2, (uint8_t)k});
        }
        else if (r >= 0x4800 && r < 0x48C0)
        {
            const uint32_t u = (r - 0x4800) / 6, k = (r - 0x4800) % 6;
            if (u < 16 && (f.sombra >> u & 1)) f.parches.push_back({(uint16_t)i, (uint16_t)(0x1000 + u), 0, 2, (uint8_t)k});
        }
    }
}
// valores que pondria la repeticion (se escriben sobre f.v): ficha, anillo y globales; lo de la pasada no esta en la lista (queda en vivo)
inline void MarcaCte(uint32_t r) { if (r >= 0x4000 && r < 0x4800) { const uint32_t c = (r - 0x4000) >> 4; g_cteEscritas[c >> 6] |= 1ull << (c & 63); } }
void Monta(Ficha& f, const Orden& o, const uint32_t* vivo)
{
    if (f.hayNiebla != (bool)o.p.hayNiebla || f.emit4 != (bool)o.p.emit4) Clasifica(f, o.p);
    auto real = [&](uint32_t r) { return g_marcado[r] ? g_verdad[r] : vivo[r]; };
    uint32_t codAnt = ~0u; const Glo* g = nullptr;
    for (const Parche& x : f.parches)
    {
        uint32_t& v = f.v[x.i];
        if (x.tipo == 1)
        {
            const uint8_t* s = (const uint8_t*)&o.p + x.off;
            if (x.cod == 4) std::memcpy(&v, s, 16); else for (uint32_t j = 0; j < x.cod; j++) std::memcpy(&v + j, s + 4 * j, 4);
        }
        else if (x.tipo == 2)
        {
            if (x.cod != codAnt) { codAnt = x.cod; auto it = g_glo.find(ClaveGlo(o, x.cod)); g = it != g_glo.end() && it->second.frame == o.p.frame ? &it->second : nullptr; }
            if (g) v = g->v[x.k];
            else { v = real(f.r[x.i]); }
        }
        else
        {   // destino de color: es de la pasada (en vivo), pero la D3D cambia su formato 3<->12 (y 2<->10, la misma superficie con mas
            // precision) segun la mezcla del dibujo: esos bits son de la ficha
            const uint32_t l = real(0x2001), a = (l >> 16) & 15, b = (f.v2001 >> 16) & 15;
            v = (a == b || (a == 3 && b == 12) || (a == 12 && b == 3) || (a == 2 && b == 10) || (a == 10 && b == 2)) ? (l & ~0xF0000u) | (f.v2001 & 0xF0000u) : l;
        }
    }
}
void PonGlobales(const Ficha& f, const Orden& o, const uint32_t* regs)
{
    for (const Parche& x : f.parches)
    {
        if (x.tipo != 2 || x.k) continue;
        Glo& g = g_glo[ClaveGlo(o, x.cod)];
        if (g.frame != o.p.frame) { g.frame = o.p.frame; std::memcpy(g.v, regs + f.r[x.i], x.cod >= 0x4000 ? 16 : 24); }
    }
}
// la lista de registros que lee este dibujo, segun sus dos sombreadores
void Lista(const uint32_t* regs, const Visto& s, std::vector<uint16_t>& r)
{
    r.clear();
    for (uint16_t x : kEstado) r.push_back(x);
    for (uint32_t i = 0x4900; i < 0x4928; i++) r.push_back((uint16_t)i);
    for (int i = 0; i < s.nVb; i++) { r.push_back((uint16_t)(0x4800 + 2 * s.vb[i])); r.push_back((uint16_t)(0x4801 + 2 * s.vb[i])); }
    for (uint32_t u = s.tex & 0xFFFF; u; u &= u - 1) for (int i = 0; i < 6; i++) r.push_back((uint16_t)(0x4800 + 6 * __builtin_ctz(u) + i));
    for (const auto& g : *s.rv) for (int c = 4 * g.first; c < 4 * g.second; c++) r.push_back((uint16_t)(0x4000 + c));
    for (int c = 0; c < 256; c++) if (s.psm[c >> 6] >> (c & 63) & 1) for (int k = 0; k < 4; k++) r.push_back((uint16_t)(0x4400 + 4 * c + k));
}
std::string NombreReg(const Ficha& f, const Orden& o, uint32_t r)
{
    char b[64];
    if (r >= 0x4000 && r < 0x4800) { const bool esPs = r >= 0x4400; const int c = (int)((r - (esPs ? 0x4400 : 0x4000)) >> 2); const Que q = Nombre(o.p, f.vs, f.ps, esPs, c); std::snprintf(b, sizeof b, "%s %s%d (clase %d)", q.nom, esPs ? "pc" : "vc", c, q.clase); }
    else if (r >= 0x4800 && r < 0x48C0) std::snprintf(b, sizeof b, "busqueda %04X%s", r, (r - 0x4800) / 6 < 16 && (f.sombra >> ((r - 0x4800) / 6) & 1) ? " (sombra)" : "");
    else std::snprintf(b, sizeof b, "estado %04X", r);
    return b;
}
void Captura(const uint32_t* regs, const std::vector<uint32_t>* sh, const uint32_t* hash, uint32_t prim, uint32_t nidx, bool autoIdx, uint32_t idx, bool idx32, uint32_t endian)
{
    const Orden& o = *g_cur; Ficha& f = g_fichas[o.ficha];
    const bool misma = f.seq && f.vs == hash[0] && f.ps == hash[1] && f.tex == g_visto.tex && f.nVb == g_visto.nVb && !std::memcmp(f.vb, g_visto.vb, 4 * (size_t)g_visto.nVb);
    f.seq = o.seq; f.vs = hash[0]; f.ps = hash[1]; f.prim = prim; f.nidx = nidx; f.autoIdx = autoIdx; f.idx = idx; f.idx32 = idx32; f.endian = endian;
    float c6[2]; std::memcpy(c6, &regs[0x4400 + 24], 8); f.nl = (uint32_t)std::min((int)kLuces, std::max(1, (int)(c6[0] + c6[1])));
    if (!misma)
    {
        for (int t = 0; t < 2; t++) { auto& c = g_codigo[t][hash[t]]; if (c.empty()) c = sh[t]; }
        f.cvs = &g_codigo[0][hash[0]]; f.cps = &g_codigo[1][hash[1]];
        Lista(regs, g_visto, f.r); f.rId = 1469598103934665603ull; for (uint16_t x : f.r) f.rId = (f.rId ^ x) * 1099511628211ull;
        f.tex = g_visto.tex; f.nVb = std::min(g_visto.nVb, 8); std::memcpy(f.vb, g_visto.vb, 4 * (size_t)f.nVb);
    }
    f.v.resize(f.r.size()); for (size_t i = 0; i < f.r.size(); i++) f.v[i] = regs[f.r[i]];
    f.sombra = 0;
    for (uint32_t u = g_visto.tex & 0xFFFF; u; u &= u - 1) { const uint32_t n = __builtin_ctz(u); if (g_copias.count(regs[0x4800 + 6 * n + 1] & 0x1FFFF000u)) f.sombra |= 1u << n; }
    f.v2001 = regs[0x2001];
    if (!misma || f.nl != f.clasNl || f.sombra != f.clasSombra || f.hayNiebla != (bool)o.p.hayNiebla || f.emit4 != (bool)o.p.emit4) Clasifica(f, o.p);
    uint32_t vb = 0; for (int i = 0; i < g_visto.nVb; i++) if (g_visto.vb[i] >= 80 && g_visto.vb[i] < 96) vb |= 1u << (95 - g_visto.vb[i]);
    g_usaTex[o.ficha].store(g_visto.tex & 0xFFFF & ~f.sombra, std::memory_order_relaxed);   // los mapas de sombra cambian de turno: no se miran
    g_usaVb[o.ficha].store(vb, std::memory_order_relaxed);   // (ronda 2 dejo esta linea dentro del comentario: faltaban los vertices)
    PonGlobales(f, o, regs);
}
void Termina()
{
    g_repMira = false;
    if (!g_cur) return;
    const Orden& o = *g_cur;
    if (o.tipo == kCaptura)
    {
        if (g_curDib == 1 && g_curBien) g_listo[o.ficha].store(o.seq, std::memory_order_release);
        else { g_listo[o.ficha].store(0, std::memory_order_release); }
    }
    g_cur = nullptr;
    g_leidas.store(g_curPos, std::memory_order_release);
}
}
void RepdibResuelve(const uint32_t* regs) { g_copias.insert(regs[0x2319] & 0x1FFFF000u); }
void RepdibMascaraPS(const void* prog, const std::string& src)   // literales uC[N] y, por cada uC[(N+a0)], N..N+2*kLuces-1
{
    std::vector<uint64_t> m(4, 0); size_t p = 0;
    while ((p = src.find("uC[", p)) != std::string::npos)
    {
        p += 3; const bool rel = src[p] == '('; const int n = std::atoi(src.c_str() + p + (rel ? 1 : 0));
        if (!rel && !std::isdigit((unsigned char)src[p])) return;
        for (int i = n; i < n + (rel ? 2 * (int)kLuces : 1) && i < 256; i++) m[i >> 6] |= 1ull << (i & 63);
    }
    g_mascPS[prog] = m;
}
const uint64_t* RepdibMascara(const void* prog, const uint64_t* porDefecto) { auto it = g_mascPS.find(prog); return it == g_mascPS.end() ? porDefecto : it->second.data(); }
void RepdibVS(uint32_t vs, uint32_t ps, const std::string& srcVs, const uint64_t* psMask, uint32_t texUsadas, const uint32_t* vbK, int nVb)
{
    Visto& s = g_visto; s.n++; s.vs = vs; s.ps = ps; s.rv = &ConstantesVS(vs, srcVs); std::memcpy(s.psm, psMask, sizeof s.psm); s.tex = texUsadas; s.nVb = nVb; std::memcpy(s.vb, vbK, nVb * 4);
}
void RepdibDibujo(const uint32_t* regs, const std::vector<uint32_t>* shader, const uint32_t* hash, uint32_t prim, uint32_t nidx, bool autoIdx, uint32_t idx, bool idx32, uint32_t endian)
{
    if (g_cur)
    {
        g_curDib++;
        g_curBien = g_visto.n == 1 && Familia(hash[0]);
        if (g_curDib == 1)
        {
            if (g_curBien && g_cur->tipo == kCaptura) Captura(regs, shader, hash, prim, nidx, autoIdx, idx, idx32, endian);
        }
    }
    g_visto.n = 0;
}
RepDibujo* RepdibOrden(uint32_t v, uint32_t* regs)
{
    Termina();
    if (!v) return nullptr;
    std::atomic_thread_fence(std::memory_order_acquire);
    const Orden& o = g_anillo[(v - 1) % kAnillo];
    if (o.tipo != kRepite)
    {
        if (g_repSucio) RepdibRestaura(regs);   // la captura y la comparacion leen los registros verdaderos
        g_cur = &o; g_curPos = v; g_curDib = 0; g_curBien = false; g_visto.n = 0; g_repMira = true;
        return nullptr;
    }
    const Ficha& f = g_fichas[o.ficha];
    if (!f.seq || (int32_t)(f.seq - o.seqBase) < 0) { g_leidas.store(v, std::memory_order_release); return nullptr; }
    g_cur = &o; g_curPos = v;
    g_rep = {f.cvs, f.cps, f.vs, f.ps, f.prim, f.nidx, f.idx, f.endian, f.autoIdx, f.idx32};
    return &g_rep;
}
void RepdibPon(uint32_t* regs)
{
    const Orden& o = *g_cur; Ficha& f = g_fichas[o.ficha];
    Monta(f, o, regs);
    // lo que dejo otro repetido y este no lee vuelve a su valor (con la misma lista que el anterior no hay nada de eso)
    if (g_repSucio && f.rId != g_lista)
    {
        const uint32_t vez = ++g_nVez;
        for (const uint16_t r : f.r) g_vez[r] = vez;
        size_t q = 0;
        for (const uint16_t r : g_sucios)
        {
            if (g_vez[r] == vez) { g_sucios[q++] = r; continue; }
            g_marcado[r] = 0; if (regs[r] != g_verdad[r]) { regs[r] = g_verdad[r]; MarcaCte(r); }
        }
        g_sucios.resize(q);
    }
    g_lista = f.rId;
    // 30CB: el hilo de la GPU da por buenas las constantes de los trozos de 16 registros no marcados: marcar lo que cambia
    const size_t n = f.r.size(); const bool gk = Gk();
    for (size_t i = 0; i < n; i++)
    {
        const uint32_t r = f.r[i], x = f.v[i];
        if (gk && i + 4 <= n)
        {   // 30GK: 4 registros seguidos sin cambios se saltan de una vez
            uint64_t ids, a[2], b[2]; std::memcpy(&ids, &f.r[i], 8);
            if (ids == r * 0x0001000100010001ull + 0x0003000200010000ull)
            {
                std::memcpy(a, regs + r, 16); std::memcpy(b, &f.v[i], 16);
                if (!((a[0] ^ b[0]) | (a[1] ^ b[1]))) { i += 3; continue; }
            }
        }
        if (regs[r] == x) continue;
        if (!g_marcado[r]) { g_marcado[r] = 1; g_verdad[r] = regs[r]; g_sucios.push_back((uint16_t)r); }
        regs[r] = x; MarcaCte(r);
    }
    g_repSucio = true;
    static const bool ver = [] { const char* e = std::getenv("OBLIVION_GPULIGEROVER"); return e && std::atoi(e) != 0; }();
    if (ver)
    {   // 30GK: tras el bucle cada registro de la lista tiene su valor, y los parches en bloque dan lo mismo que de uno en uno
        static long nv = 0, mal = 0, nb = 0;
        for (size_t i = 0; i < n; i++) if (regs[f.r[i]] != f.v[i]) mal++;
        for (const Parche& x : f.parches) if (x.tipo == 1) for (uint32_t j = 0; j < x.cod; j++) { nb++; if (std::memcmp(&f.v[x.i + j], (const uint8_t*)&o.p + x.off + 4 * j, 4)) mal++; }
        if (++nv % 20000 == 0) std::fprintf(stderr, "[gpuligero] repdib: %ld dibujos repetidos, %ld palabras calculadas, %ld mal\n", nv, nb, mal);
    }
    // el dibujo ya no necesita la orden
    g_cur = nullptr; g_leidas.store(g_curPos, std::memory_order_release);
}
void RepdibRestaura(uint32_t* regs)
{
    for (const uint16_t r : g_sucios) { g_marcado[r] = 0; if (regs[r] != g_verdad[r]) { regs[r] = g_verdad[r]; MarcaCte(r); } }
    g_sucios.clear(); g_repSucio = false;
}
void RepdibInicia()
{
    if (!g_repActivo) { std::fprintf(stderr, "[repdib] repetir dibujos iguales: desactivado\n"); return; }
    g_huecos = new Hueco[kHuecos](); g_ents = new Ent[kEnts](); g_anillo = new Orden[kAnillo](); g_fichas = new Ficha[kEnts](); g_grupo = new Grupo[1024]();
    g_listo = new std::atomic<uint32_t>[kEnts](); g_usaTex = new std::atomic<uint32_t>[kEnts](); g_usaVb = new std::atomic<uint32_t>[kEnts]();
    g_verdad = new uint32_t[0x8000](); g_vez = new uint32_t[0x8000](); g_marcado = new uint8_t[0x8000](); g_sucios.reserve(2048);
    std::fprintf(stderr, "[repdib] repetir dibujos iguales: activado (se revisa 1 de cada %u)\n", kRev);
}

// 30GK: hilo de la GPU mas ligero. OBLIVION_GL30GK=0 vuelve a lo de antes (OBLIVION_NSDIB=2 lo va alternando para medir).
bool g_gk30 = [] { const char* e = std::getenv("OBLIVION_GL30GK"); return !(e && std::atoi(e) == 0); }();
