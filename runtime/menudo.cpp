// 30EG-30EI: rutinas muy pequenas que el juego llama miles de veces por fotograma (hilo del juego).
//  - 30EG, vectores: sub_82499088 (normalizar), sub_82499138 (punto por matriz, dividido por w) y sub_82499208 (direccion por matriz): el codigo generado
//    imita una a una las instrucciones de la Xbox pasando por la pila. Misma cuenta, en el mismo orden y con los mismos redondeos.
//  - 30EH, constantes de los shaders: sub_82555368 (vertices) y sub_825554B0 (pixeles) = SetVertex/PixelShaderConstantF: copia n vectores de 16 bytes al
//    dispositivo y apunta los grupos de 4 cambiados.
//  - 30EI, lista de piezas libres de 12 bytes (sub_8214C6B8 saca, sub_8214C748 devuelve): cada una tomaba y soltaba un candado. Ahora cada hilo guarda las
//    suyas y solo va a la lista comun (el original) si se queda sin ninguna o junta demasiadas. sub_825C9E00 destruye la lista al salir: se olvidan.
//  - 30EL, caras: sub_822B41F8 copia los vertices de una malla de cara a su bufer en coma flotante de 16 bits (recortando, sin redondear; mas de 65504 o NaN
//    = 0x7FFF): el codigo generado hacia cada numero con cinco saltos. Aqui, cuatro a la vez.
//  - 30EM, tabla de constantes de un shader: sub_8286D6F8 (poner cada entrada; el nombre solo se busca si alguna lo usa) y sub_8286DAE8 (juntar las
//    entradas encendidas al principio: casi siempre ya lo estan y basta con mirar).
// OBLIVION_MENUDO: 0 original, 1 normal, 2 comprobar 30EG, 30EH y 30EL contra el original (linea [menudo]).
#include "guest.h"
#include "escalon.h"   // 30FC
#include "adelanta.h"   // 30FT
#include "guest.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#define PZ(x)
bool g_menudoOn = true;
extern "C" PPC_FUNC(__imp__sub_82499088);
extern "C" PPC_FUNC(__imp__sub_82499138);
extern "C" PPC_FUNC(__imp__sub_82499208);
extern "C" PPC_FUNC(__imp__sub_82555368);
extern "C" PPC_FUNC(__imp__sub_825554B0);
extern "C" PPC_FUNC(__imp__sub_8214C6B8);
extern "C" PPC_FUNC(__imp__sub_8214C748);
extern "C" PPC_FUNC(__imp__sub_825C9E00);
namespace
{
const int kMen = [] { const char* e = std::getenv("OBLIVION_MENUDO"); return e ? std::atoi(e) : 1; }();
std::atomic<long> g_n[7]{}, g_mal[7]{};
inline float LF(const uint8_t* base, uint32_t a) { const uint32_t u = PPC_LOAD_U32(a); float f; std::memcpy(&f, &u, 4); return f; }
inline void SF(uint8_t* base, uint32_t a, float f) { uint32_t u; std::memcpy(&u, &f, 4); PPC_STORE_U32(a, u); }
inline float Por(float a, float b)   // (la barrera impide fundirlo con la suma: el original redondea dos veces)
{
    float r = a * b;
#if defined(__aarch64__)
    __asm__("" : "+w"(r));
#else
    __asm__("" : "+x"(r));
#endif
    return r;
}
struct V3 { float x, y, z; };
inline V3 Lee(const uint8_t* base, uint32_t a) { return {LF(base, a), LF(base, a + 4), LF(base, a + 8)}; }
inline void Pon(uint8_t* base, uint32_t a, V3 v) { SF(base, a, v.x); SF(base, a + 4, v.y); SF(base, a + 8, v.z); }
V3 Normal(uint8_t* base, uint32_t in)
{
    const V3 v = Lee(base, in); const float d = Por(v.z, v.z) + (Por(v.y, v.y) + Por(v.x, v.x));
    if (LF(base, 0x820025E4u) >= d) return {0, 0, 0};
    float r = 1.0f / std::sqrt(d); const float e = -(Por(Por(d, 0.5f), Por(r, r)) - 0.5f);
    r = Por(r, e) + r;
    return {Por(v.x, r), Por(v.y, r), Por(v.z, r)};
}
V3 Punto(uint8_t* base, uint32_t in, uint32_t m)
{
    const V3 v = Lee(base, in); float o[4];
    for (int k = 0; k < 4; k++) o[k] = Por(v.x, LF(base, m + 4 * k)) + (Por(v.y, LF(base, m + 16 + 4 * k)) + (Por(v.z, LF(base, m + 32 + 4 * k)) + LF(base, m + 48 + 4 * k)));
    const float w = o[3], i = 1.0f / w; float r = Por(i, -(Por(w, i) - 1.0f)) + i; r = Por(r, -(Por(w, r) - 1.0f)) + r;
    // (el original mira si la primera correccion es un numero; si no, usa 1/w)
    const float c = Por(i, -(Por(w, i) - 1.0f)) + i; if (c != c) r = i;
    return {Por(o[0], r), Por(o[1], r), Por(o[2], r)};
}
V3 Direc(uint8_t* base, uint32_t in, uint32_t m)
{
    const V3 v = Lee(base, in); float o[3];
    for (int k = 0; k < 3; k++) o[k] = Por(v.x, LF(base, m + 4 * k)) + (Por(v.y, LF(base, m + 16 + 4 * k)) + Por(v.z, LF(base, m + 32 + 4 * k)));
    return {o[0], o[1], o[2]};
}
bool Casi(float a, float b) { return a == b || (a != a && b != b) || std::fabs(a - b) <= 1e-30f; }   // (denormales: el original los pone a 0)
void Mira(int q, uint8_t* base, uint32_t sal, V3 v)
{
    const V3 o = Lee(base, sal); const long c = ++g_n[q];
    if ((!Casi(o.x, v.x) || !Casi(o.y, v.y) || !Casi(o.z, v.z)) && g_mal[q]++ < 5) std::fprintf(stderr, "[menudo] DISTINTO %d: nativo %.9g %.9g %.9g original %.9g %.9g %.9g\n", q, v.x, v.y, v.z, o.x, o.y, o.z);
    if (c % 50000 == 0) std::fprintf(stderr, "[menudo] rutina %d: %ld comprobadas, %ld distintas\n", q, c, g_mal[q].load());
}
template <uint32_t Reg, uint32_t Mar> inline void Ctes(PPCContext& ctx, uint8_t* base, PPCFunc* orig, int q)
{
    const uint32_t dev = ctx.r3.u32, r = ctx.r4.u32, src = ctx.r5.u32, n = ctx.r6.u32, dst = (dev + (r + Reg) * 16) & ~15u;
    const uint32_t g = r >> 2, t = (((r + n - 1) >> 2) - g) & 127;
    const uint64_t m = (g & 64) ? 0 : ((uint64_t)((int64_t)0x8000000000000000ull >> (t > 63 ? 63 : t))) >> (g & 63);
    if (n > 256 || (kMen == 2 && n > 64)) { orig(ctx, base); return; }
    if (kMen == 2)
    {
        uint8_t b[64 * 16]; if (n) std::memcpy(b, g_base + GFOLD(src), n * 16); const uint64_t q0 = PPC_LOAD_U64(dev + Mar) | m;
        orig(ctx, base); const long c = ++g_n[q];
        if (((n && std::memcmp(b, g_base + GFOLD(dst), n * 16)) || PPC_LOAD_U64(dev + Mar) != q0) && g_mal[q]++ < 5) std::fprintf(stderr, "[menudo] DISTINTO %d: registro %u n %u marca %016llX original %016llX\n", q, r, n, (unsigned long long)q0, (unsigned long long)PPC_LOAD_U64(dev + Mar));
        if (c % 50000 == 0) std::fprintf(stderr, "[menudo] rutina %d: %ld comprobadas, %ld distintas\n", q, c, g_mal[q].load());
        return;
    }
    const uint8_t* s = g_base + GFOLD(src); uint8_t* d = g_base + GFOLD(dst);
    for (uint32_t i = 0; i < n; i++, s += 16, d += 16) { uint64_t x[2]; std::memcpy(x, s, 16); std::memcpy(d, x, 16); }
    PPC_STORE_U64(dev + Mar, PPC_LOAD_U64(dev + Mar) | m);
}
inline uint32_t Medio(uint32_t u)
{
    const uint32_t a = u & 0x7FFFFFFFu, s = u >> 16 & 0x8000u, e = a >> 23, m = a >> 13 & 0x3FFu;
    if (a > 0x477FE000u) return s | 0x7FFFu;
    return s | (e > 0x70 ? ((e - 0x70) << 10) + m : 0x71 - e > 31 ? 0u : (0x400u + m) >> (0x71 - e));
}
// n vertices de 12 bytes en s -> x y z 1 en 16 bits en d, cada "paso" bytes
void Medios(const uint8_t* s, uint8_t* d, uint32_t paso, uint32_t n)
{
#if defined(__aarch64__)
    const uint32x4_t k7 = vdupq_n_u32(0x7FFFFFFFu), tope = vdupq_n_u32(0x477FE000u), bias = vdupq_n_u32(0x70u << 10), k70 = vdupq_n_u32(0x38800000u), k3 = vdupq_n_u32(0x3FF), k4 = vdupq_n_u32(0x400), k8 = vdupq_n_u32(0x8000), kf = vdupq_n_u32(0x7FFF);
    const int32x4_t k71 = vdupq_n_s32(0x71);
    for (uint32_t i = 0; i < n; i++, s += 12, d += paso)
    {
        __builtin_prefetch(s + 256); __builtin_prefetch(d + 4 * paso, 1);
        uint64_t xy; uint32_t z; std::memcpy(&xy, s, 8); std::memcpy(&z, s + 8, 4);
        uint32x4_t u = vreinterpretq_u32_u8(vrev32q_u8(vreinterpretq_u8_u64(vcombine_u64(vcreate_u64(xy), vcreate_u64(z)))));
        u = vsetq_lane_u32(0x3F800000u, u, 3);
        const uint32x4_t a = vandq_u32(u, k7), m = vandq_u32(vshrq_n_u32(a, 13), k3), sg = vandq_u32(vshrq_n_u32(u, 16), k8);
        const uint32x4_t nor = vsubq_u32(vshrq_n_u32(a, 13), bias), chi = vshlq_u32(vaddq_u32(k4, m), vsubq_s32(vreinterpretq_s32_u32(vshrq_n_u32(a, 23)), k71));
        uint32x4_t r = vbslq_u32(vcgeq_u32(a, k70), nor, chi); r = vorrq_u32(vbslq_u32(vcgtq_u32(a, tope), kf, r), sg);
        vst1_u8(d, vrev16_u8(vreinterpret_u8_u16(vmovn_u32(r))));
    }
#else
    for (uint32_t i = 0; i < n; i++, s += 12, d += paso)
    {
        uint32_t u[3]; std::memcpy(u, s, 12); uint16_t o[4] = {0, 0, 0, __builtin_bswap16(0x3C00)};
        for (int k = 0; k < 3; k++) o[k] = __builtin_bswap16((uint16_t)Medio(__builtin_bswap32(u[k])));
        std::memcpy(d, o, 8);
    }
#endif
}
inline void Llama(PPCContext& ctx, uint8_t* base, uint32_t fn, uint32_t marco)
{
    const uint32_t r1 = ctx.r1.u32; const uint64_t lr = ctx.lr;
    PPC_STORE_U32(r1 - marco, r1); ctx.r1.u32 = r1 - marco; PPC_CALL_INDIRECT_FUNC(fn); ctx.r1.u32 = r1; ctx.lr = lr;
}
std::atomic<uint32_t> g_epoca{1};
struct Sueltas { uint32_t cab = 0, n = 0, ep = 0; };
thread_local Sueltas t_su;
}
PPC_FUNC(sub_82499088)
{
    if (!kMen || !g_menudoOn) { __imp__sub_82499088(ctx, base); return; }
    const uint32_t o = ctx.r3.u32; const V3 v = Normal(base, ctx.r4.u32);
    if (kMen == 2) { __imp__sub_82499088(ctx, base); Mira(0, base, o, v); return; }
    Pon(base, o, v);
}
PPC_FUNC(sub_82499138)
{
    if (!kMen || !g_menudoOn) { __imp__sub_82499138(ctx, base); return; }
    const uint32_t o = ctx.r3.u32; const V3 v = Punto(base, ctx.r4.u32, ctx.r5.u32);
    if (kMen == 2) { __imp__sub_82499138(ctx, base); Mira(1, base, o, v); return; }
    Pon(base, o, v);
}
PPC_FUNC(sub_82499208)
{
    if (!kMen || !g_menudoOn) { __imp__sub_82499208(ctx, base); return; }
    const uint32_t o = ctx.r3.u32; const V3 v = Direc(base, ctx.r4.u32, ctx.r5.u32);
    if (kMen == 2) { __imp__sub_82499208(ctx, base); Mira(2, base, o, v); return; }
    Pon(base, o, v);
}
#ifndef NOX_FASES
PPC_FUNC(sub_82555368) { if (!kMen || !g_menudoOn) __imp__sub_82555368(ctx, base); else Ctes<120, 16>(ctx, base, __imp__sub_82555368, 3); }
PPC_FUNC(sub_825554B0) { if (!kMen || !g_menudoOn) __imp__sub_825554B0(ctx, base); else Ctes<376, 24>(ctx, base, __imp__sub_825554B0, 4); }
#endif
PPC_FUNC(sub_8214C6B8)
{ 
    Sueltas& s = t_su;
    if (!s.cab || !kMen || !g_menudoOn || s.ep != g_epoca.load(std::memory_order_relaxed)) { __imp__sub_8214C6B8(ctx, base); PZ(PzSacada(ctx.r3.u32);) return; }
    const uint32_t p = s.cab; s.cab = PPC_LOAD_U32(p); s.n--;
    Adel(s.cab);   // 30FT: la siguiente pieza se lee al sacarla
    PPC_STORE_U32(p + 8, 0); PPC_STORE_U32(p, 0); PPC_STORE_U32(p + 4, 0); ctx.r3.u64 = p;
    PZ(PzSacada(p);)
}
static void DevuelvePieza(PPCContext& ctx, uint8_t* base);
PPC_FUNC(sub_8214C748)
{   // 30FF: la pieza no vuelve a la lista con el pintor ocupado
    PZ(PzDevuelta(ctx.r4.u32);)   // 30FJ: cuenta como devuelta tambien la aplazada, ahora
    if (__builtin_expect(g_escActivo, 0) && EscAplaza(ctx, DevuelvePieza)) return;
    DevuelvePieza(ctx, base);
}
static void DevuelvePieza(PPCContext& ctx, uint8_t* base)
{
    Sueltas& s = t_su; const uint32_t ep = g_epoca.load(std::memory_order_relaxed);
    if (s.ep != ep) { s.cab = s.n = 0; s.ep = ep; }
    if (!kMen || !g_menudoOn || s.n >= 16384) { __imp__sub_8214C748(ctx, base); return; }
    const uint32_t p = ctx.r4.u32; PPC_STORE_U32(p + 4, 0); PPC_STORE_U32(p, s.cab); s.cab = p; s.n++;
}
PPC_FUNC(sub_825C9E00) { EscVacia(ctx, base); g_epoca++; PZ(PzOlvida();) __imp__sub_825C9E00(ctx, base); }
extern "C" PPC_FUNC(__imp__sub_822B41F8);
PPC_EXTERN_FUNC(sub_822B4178);
extern "C" PPC_FUNC(MenImp_822B41F8)   // (la llama debug_hooks.cpp)
{
    uint32_t k[4], mk[4]; for (int i = 0; i < 4; i++) { k[i] = PPC_LOAD_U32(0x82B08E10u + 4 * i); mk[i] = PPC_LOAD_U32(0x82B08C70u + 4 * i); }
    if (!kMen || !g_menudoOn || k[3] != 0x3F800000u || mk[0] || mk[1] || mk[2] || ~mk[3]) { __imp__sub_822B41F8(ctx, base); return; }
    const uint32_t geo = ctx.r3.u32, it = ctx.r4.u32, r1 = ctx.r1.u32; const uint64_t lr = ctx.lr;
    if (kMen == 2)
    {
        __imp__sub_822B41F8(ctx, base);
        const uint32_t dst = PPC_LOAD_U32(it), paso = PPC_LOAD_U32(it + 4), dat = PPC_LOAD_U32(geo + 520), n = PPC_LOAD_U16(dat + 8); if (!dst || !n || paso < 8 || paso > 256) return;
        ctx.r3.u64 = geo; PPC_STORE_U32(r1 - 160, r1); ctx.r1.u32 = r1 - 160; sub_822B4178(ctx, base); const uint32_t p = ctx.r3.u32; ctx.r1.u32 = r1; ctx.lr = lr; if (!p) return;
        ctx.r3.u64 = p; Llama(ctx, base, PPC_LOAD_U32(PPC_LOAD_U32(p) + 84), 160);
        std::vector<uint8_t> b((size_t)n * paso); Medios(g_base + GFOLD(ctx.r3.u32), b.data(), paso, n); const long c = g_n[5] += n; const uint8_t* o = g_base + GFOLD(dst);
        for (uint32_t i = 0; i < n; i++) if (std::memcmp(b.data() + i * paso, o + i * paso, 8) && g_mal[5]++ < 5) std::fprintf(stderr, "[menudo] DISTINTO cara %08X vertice %u\n", geo, i);
        if (c / 500000 != (c - n) / 500000) std::fprintf(stderr, "[menudo] caras: %ld vertices comprobados, %ld distintos\n", c, g_mal[5].load());
        return;
    }
    PPC_STORE_U32(r1 - 160, r1); ctx.r1.u32 = r1 - 160;
    sub_822B4178(ctx, base); const uint32_t p = ctx.r3.u32;
    const uint32_t ren = PPC_LOAD_U32(0x82A96628u); ctx.r3.u64 = ren; ctx.r4.u64 = 30000; PPC_CALL_INDIRECT_FUNC(PPC_LOAD_U32(PPC_LOAD_U32(ren) + 76));
    const uint32_t dst = p ? PPC_LOAD_U32(it) : 0;
    if (dst)
    {
        const uint32_t paso = PPC_LOAD_U32(it + 4); ctx.r3.u64 = p; PPC_CALL_INDIRECT_FUNC(PPC_LOAD_U32(PPC_LOAD_U32(p) + 84));
        const uint32_t dat = PPC_LOAD_U32(geo + 520);
        Medios(g_base + GFOLD(ctx.r3.u32), g_base + GFOLD(dst), paso, PPC_LOAD_U16(dat + 8));
        if (PPC_LOAD_U32(dat + 28)) PPC_STORE_U16(dat + 46, PPC_LOAD_U16(dat + 46) | 1);
    }
    ctx.r1.u32 = r1; ctx.lr = lr;
}
extern "C" PPC_FUNC(__imp__sub_8286DAE8);
PPC_FUNC(sub_8286DAE8)
{
    if (kMen && g_menudoOn)
    {
        const uint32_t n = PPC_LOAD_U16(ctx.r3.u32 + 22), t = PPC_LOAD_U32(ctx.r3.u32 + 16); bool apagada = false, mal = false;
        if (n > 1) for (uint32_t i = 0; i < n; i++) if (const uint32_t e = PPC_LOAD_U32(t + 4 * i)) { if (PPC_LOAD_U8(e + 8) != 1) apagada = true; else if (apagada) { mal = true; break; } }
        if (!mal) return;
    }
    __imp__sub_8286DAE8(ctx, base);
}
#if !defined(NOX_FASES)
extern "C" PPC_FUNC(__imp__sub_8286D6F8);
PPC_EXTERN_FUNC(sub_82593360);
PPC_FUNC(sub_8286D6F8)
{
    if (!kMen || !g_menudoOn) { __imp__sub_8286D6F8(ctx, base); return; }
    const uint32_t yo = ctx.r3.u32, a4 = ctx.r4.u32, a5 = ctx.r5.u32, a6 = ctx.r6.u32, a7 = ctx.r7.u32, a8 = ctx.r8.u32, a9 = ctx.r9.u32, a10 = ctx.r10.u32, r1 = ctx.r1.u32; const uint64_t lr = ctx.lr;
    const uint32_t s84 = PPC_LOAD_U32(r1 + 84), s92 = PPC_LOAD_U32(r1 + 92), s100 = PPC_LOAD_U32(r1 + 100), nr1 = r1 - 288; const uint8_t s111 = PPC_LOAD_U8(r1 + 111);
    PPC_STORE_U32(nr1, r1); ctx.r1.u32 = nr1; PPC_STORE_U32(yo + 32, a4);
    uint32_t nombre = 0; bool buscado = false, bien = true;
    for (uint32_t i = 0; i < PPC_LOAD_U16(yo + 22); i++)
    {
        const uint32_t t = PPC_LOAD_U32(yo + 16), e = PPC_LOAD_U32(t + 4 * i);
        if (!e) continue;
        if (!PPC_LOAD_U8(e + 8)) break;
        const uint32_t reg = PPC_LOAD_U32(e + 28); if (reg == 0xFFFFFFFFu && !PPC_LOAD_U32(e + 36)) continue;
        const uint32_t tipo = PPC_LOAD_U32(e + 20) >> 28, vt = PPC_LOAD_U32(yo); uint32_t fn;
        if (tipo == 1)
        {
            const uint32_t cual = PPC_LOAD_U32(e + 24);
            if (cual == 1 || cual == 2)
            {
                ctx.r3.u64 = PPC_LOAD_U32(yo + 40); ctx.r4.u64 = reg; ctx.r5.u64 = PPC_LOAD_U32(e + 48); ctx.r6.u64 = PPC_LOAD_U32(e + 32);
                if (cual == 1) Ctes<120, 16>(ctx, base, __imp__sub_82555368, 3); else Ctes<376, 24>(ctx, base, __imp__sub_825554B0, 4);
                continue;
            }
            ctx.r6.u64 = s100; fn = 88;
        }
        else if (tipo == 2 || tipo == 3 || tipo == 6)
        {
            if (tipo == 3)
            {
                if (!buscado) { buscado = true; ctx.r3.u64 = a5; ctx.r4.u64 = PPC_LOAD_U32(0x82A6805Cu); sub_82593360(ctx, base); nombre = ctx.r3.u32; }
                PPC_STORE_U32(nr1 + 124, nombre); PPC_STORE_U8(nr1 + 119, s111);
            }
            ctx.r6.u64 = a5; ctx.r7.u64 = a6; ctx.r8.u64 = a7; ctx.r9.u64 = a8; ctx.r10.u64 = a9;
            PPC_STORE_U32(nr1 + 84, a10); PPC_STORE_U32(nr1 + 92, s84); PPC_STORE_U32(nr1 + 100, s92); PPC_STORE_U32(nr1 + 108, s100); fn = tipo == 2 ? 84 : tipo == 3 ? 92 : 108;
        }
        else if (tipo == 4) { ctx.r6.u64 = s100; fn = 96; }
        else if (tipo == 5) { ctx.r6.u64 = a5; ctx.r7.u64 = a6; ctx.r8.u64 = a9; ctx.r9.u64 = a10; ctx.r10.u64 = s84; PPC_STORE_U32(nr1 + 84, s92); PPC_STORE_U32(nr1 + 92, s100); fn = 100; }
        else { bien = false; continue; }
        ctx.r3.u64 = yo; ctx.r4.u64 = a4; ctx.r5.u64 = e; PPC_CALL_INDIRECT_FUNC(PPC_LOAD_U32(vt + fn));
        if (ctx.r3.u32) bien = false;
    }
    ctx.r1.u32 = r1; ctx.lr = lr; ctx.r3.u64 = bien ? 0 : 1;
}
#endif
