// 29GV: contador de fps: cifras de 7 segmentos hechas con rectangulos (la pantalla los pinta con borrados, sin shaders ni letras).
// rect(x, y, ancho, alto) con y desde arriba. Devuelve nada; el fondo lo pinta quien llama (FpsBox).
#pragma once
#include <cstdint>
constexpr int kFpsX = 16, kFpsY = 14, kFpsDW = 18, kFpsDH = 32, kFpsT = 4, kFpsGap = 8, kFpsPad = 8;
inline int FpsBoxW(int n) { return (n >= 100 ? 3 : 2) * (kFpsDW + kFpsGap) - kFpsGap + 2 * kFpsPad; }
inline int FpsBoxH() { return kFpsDH + 2 * kFpsPad; }
template <class F> void FpsDigits(int n, F rect)
{
    //                              0     1     2     3     4     5     6     7     8     9   (bits: a arriba, b der-arriba, c der-abajo, d abajo, e izq-abajo, f izq-arriba, g medio)
    constexpr uint8_t seg[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};
    if (n < 0) n = 0; if (n > 999) n = 999;
    const int nd = n >= 100 ? 3 : 2;
    int div = nd == 3 ? 100 : 10, x = kFpsX + kFpsPad; const int y = kFpsY + kFpsPad, h2 = kFpsDH / 2;
    for (int k = 0; k < nd; k++, div /= 10, x += kFpsDW + kFpsGap)
    {
        const int d = n / div % 10; if (k == 0 && d == 0) continue;   // sin cero a la izquierda
        const uint8_t s = seg[d];
        if (s & 1) rect(x, y, kFpsDW, kFpsT);
        if (s & 2) rect(x + kFpsDW - kFpsT, y, kFpsT, h2);
        if (s & 4) rect(x + kFpsDW - kFpsT, y + h2, kFpsT, kFpsDH - h2);
        if (s & 8) rect(x, y + kFpsDH - kFpsT, kFpsDW, kFpsT);
        if (s & 16) rect(x, y + h2, kFpsT, kFpsDH - h2);
        if (s & 32) rect(x, y, kFpsT, h2);
        if (s & 64) rect(x, y + h2 - kFpsT / 2, kFpsDW, kFpsT);
    }
}
