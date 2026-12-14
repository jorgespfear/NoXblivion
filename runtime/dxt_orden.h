// 30BI: pasa los bloques de un nivel DXT del orden en cuadros (tiles) de la Xenos a filas seguidas, con el cambio de orden de bytes.
// Antes se calculaba TiledOffset y se miraba la memoria bloque a bloque: 250 ms para los 35 MB de texturas nuevas de una zona (Switch).
// La posicion de un bloque es la base de su cuadro de 32x32 bloques mas un desplazamiento que solo depende de (x & 31, y & 31): tabla.
// Dos bloques de 8 bytes seguidos (x par) siempre van juntos, asi que se copia de 16 en 16 bytes.
#pragma once
#include <cstdint>
#include <cstring>
#ifdef __aarch64__
#include <arm_neon.h>
#endif
namespace dxto
{
template <int M> inline void Cp16(uint8_t* d, const uint8_t* s)
{
#ifdef __aarch64__
    uint8x16_t v = vld1q_u8(s);
    if constexpr (M == 1) v = vrev16q_u8(v); else if constexpr (M == 2) v = vrev32q_u8(v); else if constexpr (M == 3) v = vreinterpretq_u8_u16(vrev32q_u16(vreinterpretq_u16_u8(v)));
    vst1q_u8(d, v);
#else
    uint64_t v[2]; std::memcpy(v, s, 16);
    for (uint64_t& x : v)
    {
        if constexpr (M == 1) x = ((x & 0x00FF00FF00FF00FFull) << 8) | ((x >> 8) & 0x00FF00FF00FF00FFull);
        else if constexpr (M == 2) { x = __builtin_bswap64(x); x = (x << 32) | (x >> 32); }
        else if constexpr (M == 3) x = ((x & 0x0000FFFF0000FFFFull) << 16) | ((x >> 16) & 0x0000FFFF0000FFFFull);
    }
    std::memcpy(d, v, 16);
#endif
}
template <int M> inline void Cp8(uint8_t* d, const uint8_t* s) { uint8_t t[16] = {}, o[16]; std::memcpy(t, s, 8); Cp16<M>(o, t); std::memcpy(d, o, 8); }
template <int M, uint32_t B> void Filas(const uint8_t* src, const uint16_t* tab, uint32_t tpr, uint32_t ox, uint32_t oy, uint32_t bw, uint32_t bh, uint8_t* out)
{
    const uint32_t x1 = ox + bw, y1 = oy + bh; const size_t tile = 1024 * B, fila = (size_t)bw * B;
    for (uint32_t ty = oy >> 5; ty <= (y1 - 1) >> 5; ty++)
        for (uint32_t tx = ox >> 5; tx <= (x1 - 1) >> 5; tx++)
        {
            const uint8_t* t = src + (tx + (size_t)ty * tpr) * tile;
            const uint32_t xa = tx << 5 > ox ? tx << 5 : ox, xb = (tx + 1) << 5 < x1 ? (tx + 1) << 5 : x1;
            const uint32_t ya = ty << 5 > oy ? ty << 5 : oy, yb = (ty + 1) << 5 < y1 ? (ty + 1) << 5 : y1;
            for (uint32_t y = ya; y < yb; y++)
            {
                const uint16_t* r = tab + ((y & 31) << 5); uint8_t* d = out + (size_t)(y - oy) * fila + (size_t)(xa - ox) * B; uint32_t x = xa;
                if constexpr (B == 16) for (; x < xb; x++, d += 16) Cp16<M>(d, t + r[x & 31]);
                else
                {
                    if ((x & 1) && x < xb) { Cp8<M>(d, t + r[x & 31]); x++; d += 8; }
                    for (; x + 1 < xb; x += 2, d += 16) Cp16<M>(d, t + r[x & 31]);
                    if (x < xb) Cp8<M>(d, t + r[x & 31]);
                }
            }
        }
}
template <int M> void Lineal(const uint8_t* s, uint8_t* d, size_t n)
{
    size_t i = 0; for (; i + 16 <= n; i += 16) Cp16<M>(d + i, s + i);
    if (i < n) Cp8<M>(d + i, s + i);
}
// off(x, y) = TiledOffset con pitch 32. src = primer byte del nivel. bpb = 8 o 16.
template <class Off> void Tiled(const uint8_t* src, uint32_t pitch, uint32_t ox, uint32_t oy, uint32_t bw, uint32_t bh, uint32_t bpb, uint32_t modo, uint8_t* out, Off off)
{
    static uint16_t tab[2][1024]; static bool listo[2];   // (solo el hilo de la GPU)
    const int k = bpb == 8 ? 0 : 1;
    if (!listo[k]) { for (uint32_t y = 0; y < 32; y++) for (uint32_t x = 0; x < 32; x++) tab[k][y * 32 + x] = (uint16_t)off(x, y, k ? 4u : 3u); listo[k] = true; }
    const uint32_t tpr = ((pitch + 31) & ~31u) >> 5;
    auto go = [&]<int M>() { if (k) Filas<M, 16>(src, tab[k], tpr, ox, oy, bw, bh, out); else Filas<M, 8>(src, tab[k], tpr, ox, oy, bw, bh, out); };
    switch (modo & 3) { case 1: go.template operator()<1>(); break; case 2: go.template operator()<2>(); break; case 3: go.template operator()<3>(); break; default: go.template operator()<0>(); }
}
inline void Fila(const uint8_t* s, uint8_t* d, size_t n, uint32_t modo)
{ switch (modo & 3) { case 1: Lineal<1>(s, d, n); break; case 2: Lineal<2>(s, d, n); break; case 3: Lineal<3>(s, d, n); break; default: Lineal<0>(s, d, n); } }
}
