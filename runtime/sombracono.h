// 30FU: receptores de sombra fuera del cono de la luz (vs F53CFED9 / 23B4083B + ps AEFEBD89). El sombreador de pixeles da alfa 0 (y se
// descarta) fuera de la piramide de la luz: no pintarlo da la misma imagen. OBLIVION_SOMBRACONO, mascara: 1 = A (la GPU tira los triangulos
// enteros fuera, como la hierba de 30CI), 2 = B (recuadro de recorte: el cono proyectado en la pantalla), 4 = C (el juego no manda la
// geometria cuya esfera cae entera fuera, tapados.cpp); 8 = (medida) un recuadro vacio cuenta como 0 pixeles para tapados, como antes.
// 16 = D (el propio sombreador de pixeles sale al empezar fuera del cono, xenos_ps_gen.h). Sin definir = 31. 0 = como antes.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

inline const int g_cono = [] { const char* e = std::getenv("OBLIVION_SOMBRACONO"); return e ? std::atoi(e) : 31; }();
constexpr uint32_t kPsReceptor = 0xAEFEBD89u;
constexpr uint32_t kConoAudit = 0x40000000u | (6u << 16) | 1u;   // etiqueta de auditoria de tapados (grupo 6)
inline bool ConoVS(uint32_t h) { return h == 0xF53CFED9u || h == 0x23B4083Bu; }

struct ConoLuz { float k, a; };   // z = k*w - a en el recorte de la luz (a > 0): z >= 0 implica w >= a/k > 0

// v = constantes del sombreador de vertices (vC[i] = v + 4*i). Filas 10..13 = objeto -> recorte de la luz
inline bool ConoMatriz(const float* v, ConoLuz& c)
{
    const float *z = v + 48, *w = v + 52; const float ww = w[0] * w[0] + w[1] * w[1] + w[2] * w[2]; if (!(ww > 1e-12f)) return false;
    const float k = (z[0] * w[0] + z[1] * w[1] + z[2] * w[2]) / ww; if (!(k > 0.5f)) return false;
    for (int i = 0; i < 3; i++) if (!(std::fabs(z[i] - k * w[i]) <= 1e-3f * k * std::sqrt(ww))) return false;
    c.k = k; c.a = k * w[3] - z[3]; return c.a > 0.0f && std::isfinite(c.a);
}
// todo lo que necesitan A y B: la prueba de alfa (alfa > ref) y las constantes del sombreador de pixeles con las que esta hecha la cuenta
inline bool ConoVale(const uint32_t* regs, ConoLuz& c)
{
    float ref; std::memcpy(&ref, &regs[0x210E], 4);
    if ((regs[0x2202] & 15u) != 12u || !(ref >= 0.0f)) return false;
    const float* p = (const float*)(regs + 0x4400);
    if (p[253 * 4 + 1] != 0.5f || p[254 * 4] != 0.0f || p[254 * 4 + 1] != 1.0f) return false;
    return ConoMatriz((const float*)(regs + 0x4000), c);
}
// inversa de 4x4 (filas) en doble; false si no se puede
inline bool ConoInversa(const float* m, double out[4][4])
{
    double a[4][8] = {};
    for (int i = 0; i < 4; i++) { for (int j = 0; j < 4; j++) a[i][j] = m[4 * i + j]; a[i][4 + i] = 1.0; }
    for (int c = 0; c < 4; c++)
    {
        int p = c; for (int r = c + 1; r < 4; r++) if (std::fabs(a[r][c]) > std::fabs(a[p][c])) p = r;
        if (!(std::fabs(a[p][c]) > 1e-12)) return false;
        if (p != c) for (int j = 0; j < 8; j++) std::swap(a[p][j], a[c][j]);
        const double q = 1.0 / a[c][c]; for (int j = 0; j < 8; j++) a[c][j] *= q;
        for (int r = 0; r < 4; r++) if (r != c) { const double f = a[r][c]; for (int j = 0; j < 8; j++) a[r][j] -= f * a[c][j]; }
    }
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) out[i][j] = a[i][4 + j];
    return true;
}
// B: rectangulo (pixeles del destino de vw x vh, con 2 de margen) que contiene lo que el cono puede pintar en la camara. p0, p1 = los del
// sombreador de vertices (escala y desplazamiento de la ventana, medio pixel). Devuelve 0 = no se sabe, 1 = r[] = x0,y0,x1,y1, 2 = vacio
inline int ConoRect(const float* v, const ConoLuz& l, const float* p0, const float* p1, uint32_t vte, int vw, int vh, int r[4])
{
    if (!(vte & 0x400u) || (vte & 0x300u) || (vte & 0xFu) != 0xFu) return 0;   // solo perspectiva normal, con W en formato W
    double inv[4][4]; if (!ConoInversa(v + 40, inv)) return 0;
    // SIN limite en el radio de la luz: medido en el PC: mas alla de z = uC[10].w hay pixeles que pasan la prueba de alfa
    const double w0 = l.a / l.k, w1 = 1e6;
    double c[8][4];   // las 8 esquinas de la piramide, en recorte de la camara
    for (int i = 0; i < 8; i++)
    {
        const double w = i & 4 ? w1 : w0, q[4] = {i & 1 ? w : -w, i & 2 ? w : -w, l.k * w - l.a, w}; double p[4];
        for (int k = 0; k < 4; k++) p[k] = inv[k][0] * q[0] + inv[k][1] * q[1] + inv[k][2] * q[2] + inv[k][3] * q[3];
        for (int k = 0; k < 4; k++) c[i][k] = v[4 * k] * p[0] + v[4 * k + 1] * p[1] + v[4 * k + 2] * p[2] + v[4 * k + 3] * p[3];
        for (int k = 0; k < 4; k++) if (!std::isfinite(c[i][k])) return 0;
    }
    const double kCerca = 1e-3, alto = p1[3] > 0.0f ? p1[3] : 720.0;
    double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30; bool hay = false;
    auto punto = [&](const double* q)
    {
        const double iw = 1.0 / q[3], sx = (q[0] * iw * p0[0] + p0[1] + p1[2]) / 1280.0 * vw, sy = (q[1] * iw * p0[2] + p0[3] + p1[2]) / alto * vh;
        x0 = std::min(x0, sx); x1 = std::max(x1, sx); y0 = std::min(y0, sy); y1 = std::max(y1, sy); hay = true;
    };
    for (int i = 0; i < 8; i++)
    {
        if (c[i][3] >= kCerca) punto(c[i]);
        for (int j = i + 1; j < 8; j++)   // cortes con el plano cercano de cualquier par (incluye las aristas)
            if ((c[i][3] >= kCerca) != (c[j][3] >= kCerca))
            {
                const double t = (kCerca - c[i][3]) / (c[j][3] - c[i][3]); double q[4]; for (int k = 0; k < 4; k++) q[k] = c[i][k] + t * (c[j][k] - c[i][k]); q[3] = kCerca; punto(q);
            }
    }
    if (!hay) return 2;   // toda la piramide detras de la camara
    if (!std::isfinite(x0 + x1 + y0 + y1)) return 0;
    r[0] = (int)std::clamp(std::floor(x0) - 2.0, 0.0, (double)vw); r[1] = (int)std::clamp(std::floor(y0) - 2.0, 0.0, (double)vh);
    r[2] = (int)std::clamp(std::ceil(x1) + 2.0, 0.0, (double)vw); r[3] = (int)std::clamp(std::ceil(y1) + 2.0, 0.0, (double)vh);
    return r[2] > r[0] && r[3] > r[1] ? 1 : 2;
}
// contador del hilo de la GPU y del juego
struct ConoCuenta { long vistos = 0, vacios = 0, conRect = 0; double area = 0; std::atomic<long> quitadosC{0}; };
inline ConoCuenta g_conoN;
