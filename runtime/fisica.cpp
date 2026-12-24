// 30ED: sub_82711E58(forma r3, direccion r4, salida r5) = hkConvexVerticesShape::getSupportingVertex: el vertice de la forma mas lejos en una direccion (choques
// de los personajes, varias veces por pareja de formas). Los vertices van en bloques de 48 bytes (xxxx yyyy zzzz). El codigo generado imita una a una las
// instrucciones de la Xbox, con siete idas y vueltas a la pila por bloque y cambios del modo de denormales. Aqui: cuatro productos a la vez y el mayor.
// Mismo resultado: gana el mayor; en un empate dentro del bloque, el ultimo; entre bloques, el primero. Con algun NaN, el original.
// salida: x, y, z del vertice y su numero | 0x3F000000. OBLIVION_FISNAT: 0 original, 1 normal, 2 comprobar contra el original (linea [fisnat]).
#include "guest.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
bool g_edOn = true;   // 30ED-30EF
extern "C" PPC_FUNC(__imp__sub_82711E58);
namespace
{
const int kFis = [] { const char* e = std::getenv("OBLIVION_FISNAT"); return e ? std::atoi(e) : 1; }();
std::atomic<long> g_n{0}, g_mal{0}, g_nan{0};
typedef float V4 __attribute__((vector_size(16)));
typedef int32_t I4 __attribute__((vector_size(16)));
inline V4 Lee4(const uint8_t* p)
{
#if defined(__aarch64__)
    return (V4)vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p)));
#else
    uint32_t u[4]; std::memcpy(u, p, 16); for (uint32_t& x : u) x = __builtin_bswap32(x); V4 r; std::memcpy(&r, u, 16); return r;
#endif
}
inline V4 Por(V4 a, V4 b)   // (la barrera impide fundirlo con la suma: el original redondea dos veces)
{
    V4 r = a * b;
#if defined(__aarch64__)
    __asm__("" : "+w"(r));
#else
    __asm__("" : "+x"(r));
#endif
    return r;
}
inline bool Alguno(I4 m)
{
#if defined(__aarch64__)
    return vmaxvq_u32((uint32x4_t)m) != 0;
#else
    uint64_t a[2]; std::memcpy(a, &m, 16); return (a[0] | a[1]) != 0;
#endif
}
inline float LeeF(uint32_t a) { const uint32_t u = GLoad32(a); float f; std::memcpy(&f, &u, 4); return f; }
inline V4 Igual(float k) { return V4{k, k, k, k}; }
bool Lejano(uint32_t forma, uint32_t dir, uint32_t* o)
{
    const int32_t n = (int32_t)(GLoad32(forma + 52) << 2); const uint32_t v = GLoad32(forma + 48);
    const V4 dx = Igual(LeeF(dir)), dy = Igual(LeeF(dir + 4)), dz = Igual(LeeF(dir + 8));
    float mejor = LeeF(0x820B3AA4u); int32_t cual = 0;
    const uint8_t* p = g_base + GFOLD(v & ~15u);
    for (int32_t i = 0; i < n; i += 4, p += 48)
    {
        const V4 d = Por(Lee4(p), dx) + Por(Lee4(p + 16), dy) + Por(Lee4(p + 32), dz);
        if (!Alguno(~(I4)(Igual(mejor) >= d))) continue;
        for (int k = 0; k < 4; k++) if (d[k] != d[k]) return false;
        int c = 0; for (int k = 1; k < 4; k++) if (d[k] >= d[c]) c = k;
        mejor = d[c]; cual = i + c;
    }
    const uint32_t b = v + 48u * (uint32_t)(cual >> 2) + 4u * (cual & 3);
    o[0] = GLoad32(b); o[1] = GLoad32(b + 16); o[2] = GLoad32(b + 32); o[3] = (uint32_t)cual | 0x3F000000u;
    return true;
}
}
PPC_FUNC(sub_82711E58)
{
    uint32_t o[4];
    if (!kFis || !g_edOn) { __imp__sub_82711E58(ctx, base); return; }
    const uint32_t sal = ctx.r5.u32;
    if (!Lejano(ctx.r3.u32, ctx.r4.u32, o)) { g_nan++; __imp__sub_82711E58(ctx, base); return; }
    if (kFis == 2)
    {
        __imp__sub_82711E58(ctx, base); const long c = ++g_n; bool mal = false;
        for (int k = 0; k < 4; k++) mal |= GLoad32(sal + 4 * k) != o[k];
        if (mal && g_mal++ < 10) std::fprintf(stderr, "[fisnat] DISTINTO: nativo %08X %08X %08X %08X original %08X %08X %08X %08X\n", o[0], o[1], o[2], o[3], GLoad32(sal), GLoad32(sal + 4), GLoad32(sal + 8), GLoad32(sal + 12));
        if (c % 20000 == 0) std::fprintf(stderr, "[fisnat] %ld comprobadas, %ld distintas, %ld con NaN\n", c, g_mal.load(), g_nan.load());
        return;
    }
    for (int k = 0; k < 4; k++) GStore32(sal + 4 * k, o[k]);
}
