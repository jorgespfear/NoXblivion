#pragma once
// 30BA: decide la escala de la resolucion dinamica (se llama cada 15 fotogramas). Aparte para poder probarlo en el PC
// (tools/pruebas/res_control_test.cpp). pend: fotogramas que la GPU lleva por detras; busy: parte del tiempo que trabaja (<0: no se
// sabe); dib y tri: dibujos y triangulos por fotograma.
#include <algorithm>
struct ResControl
{
    int calma = 0, bajando = 0;
    // 30BE: coste de la GPU con escala s respecto al 100 % = kFijo + (1 - kFijo)*s^2. Medido en la .135 (169 tramos de 4 partidas a 1080p):
    // 5,1 ms + 2,61 ms por cada 100 dibujos + 11,8 ms * s^2, o sea 0,52-0,66 de parte fija.
    static constexpr double kFijo = 0.55;
    static double Coste(double s) { return kFijo + (1 - kFijo) * s * s; }
    float Paso(float s, float minimo, double pend, double busy, double dib, double tri)
    {
        if (dib < 60 || tri < 12000) { calma = bajando = 0; return s; }   // carga, video o menu: sin escena que medir (la lista de partidas: 91 dibujos, 3300 triangulos)
        const bool lleno = busy < 0 ? pend > 1.8 : pend > 2.0 && busy > 0.90;   // llena pero al dia no es motivo para perder nitidez (30BE)
        if (lleno)
        {
            calma = 0;
            if (s <= minimo + 0.001f) return s;
            const float paso = ++bajando >= 3 && pend > 2.3 ? 0.10f : 0.05f;
            return std::max(minimo, s - paso);
        }
        bajando = 0;
        if (s >= 0.999f) return s;
        const float n = std::min(1.0f, s + 0.05f);
        const double prev = busy < 0 ? (pend < 1.25 ? 0.5 : 1.0) : busy * Coste(n) / Coste(s);
        if (pend >= 1.6 || prev >= 0.98) { calma = 0; return s; }
        if (++calma < 3) return s;             // ~45 fotogramas seguidos con sitio
        calma = 0; return n;
    }
};
