#pragma once
// 30BA: decide la escala de la resolucion dinamica (se llama cada 15 fotogramas). Aparte para poder probarlo en el PC
// pend: fotogramas que la GPU lleva por detras; busy: parte del tiempo que trabaja (<0: no se
// sabe); dib y tri: dibujos y triangulos por fotograma.
#include <algorithm>
#include <cmath>
struct ResControl
{
    int calma = 0, bajando = 0;
    // 30GJ: control estable (OBLIVION_RES_ESTABLE, 0 = el de antes): deja margen para los 60 fps y recuerda la escala que no cupo
    bool estable = true;
    int alta = 0, espera = 0, plazo = 80;    // en llamadas (80 = ~20 s a 60 fps)
    float techo = 2; double tdib = 0, ttri = 0;   // techo > 1: no hay
    void Baja(float s, double dib, double tri)   // apunta la escala desde la que se bajo (la primera de una racha: las demas son cola sin vaciar)
    {
        plazo = techo <= 1 && std::fabs(s - techo) < 0.001f ? std::min(320, plazo * 2) : 80;   // otra vez la misma: el doble (max. ~80 s)
        techo = s; espera = plazo; tdib = dib; ttri = tri;
    }
    // 30BE: coste de la GPU con escala s respecto al 100 % = kFijo + (1 - kFijo)*s^2. Medido en la consola (169 tramos de 4 partidas a 1080p):
    // 5,1 ms + 2,61 ms por cada 100 dibujos + 11,8 ms * s^2, o sea 0,52-0,66 de parte fija.
    static constexpr double kFijo = 0.55;
    static double Coste(double s) { return kFijo + (1 - kFijo) * s * s; }
    // 30GR: atascada, salta de una vez a la escala que cabe (parte de "estable"; OBLIVION_RES_SALTO, 0 = solo escalones). Se llama en
    // CADA fotograma; ms: tiempo de GPU de los ultimos fotogramas (<= 0: no se sabe). Comprobado con t49 y 39: parte fija = kFijo.
    bool salto = true;
    int atasco = 0, freno = 0;   // fotogramas seguidos atascada; freno > 0: recien saltada, se vacia la cola
    float Salto(float s, float minimo, double pend, double busy, double ms, double dib, double tri)
    {
        constexpr double kVs = 1000.0 / 60;
        if (freno > 0)   // 6 fotogramas: los medidos aun son de la escala vieja; despues, hasta vaciar la cola (o si sigue sin caber)
        {
            if (--freno <= kFreno - 6 && (pend < 1.8 || ms > kVs)) freno = 0;
            atasco = 0; return s;
        }
        const bool atras = salto && estable && busy > 0.955 && pend > 2.0 && ms > kVs && dib >= 60 && tri >= 12000;
        atasco = atras ? atasco + 1 : 0;
        if (atasco < 3) return s;
        float n = s;
        while (n > minimo + 0.001f && ms * Coste(n) / Coste(s) > 0.88 * kVs) n = std::max(minimo, n - 0.05f);
        if (n >= s - 0.001f) return s;
        if (!bajando) Baja(s, dib, tri);   // techo con memoria: la escala desde la que se salto
        bajando = 1; calma = alta = atasco = 0; freno = kFreno;
        return n;
    }
    static constexpr int kFreno = 40;   // como mucho ~0,7 s sin bajar tras un salto
    float Paso(float s, float minimo, double pend, double busy, double dib, double tri)
    {
        if (dib < 60 || tri < 12000) { calma = bajando = alta = 0; return s; }   // carga, video o menu: sin escena que medir (la lista de partidas: 91 dibujos, 3300 triangulos)
        const bool est = estable && busy >= 0;   // sin medida, como antes
        if (est && espera > 0) espera--;
        if (est && techo <= 1 && (dib < 0.88 * tdib || tri < 0.88 * ttri)) { techo = 2; espera = 0; }   // escena mas ligera: se olvida
        if (freno) { calma = alta = 0; return s; }   // 30GR: la cola aun es de antes del salto
        const bool lleno = busy < 0 ? pend > 1.8 : pend > 2.0 && busy > 0.90;   // llena pero al dia no es motivo para perder nitidez (30BE)
        if (lleno)
        {
            calma = alta = 0;
            if (s <= minimo + 0.001f) return s;
            if (est && !bajando) Baja(s, dib, tri);
            const float paso = ++bajando >= 3 && pend > 2.3 ? 0.10f : 0.05f;
            return std::max(minimo, s - paso);
        }
        // 30GJ: casi llena pero sin retraso, dos veces seguidas: un 5 % menos
        if (est && busy > 0.955 && s > minimo + 0.001f)
        {
            calma = 0;
            if (++alta < 2) return s;
            alta = 0;
            if (!bajando) Baja(s, dib, tri);
            bajando = 1;   // parte de la misma racha; a 1 para no llegar al paso del 10 %
            return std::max(minimo, s - 0.05f);
        }
        alta = bajando = 0;
        if (s >= 0.999f) return s;
        const float n = std::min(1.0f, s + 0.05f);
        const double prev = busy < 0 ? (pend < 1.25 ? 0.5 : 1.0) : busy * Coste(n) / Coste(s);
        const bool tope = est && espera > 0 && n >= techo - 0.001f;
        if (pend >= 1.6 || (est ? prev > 0.90 || tope : prev >= 0.98)) { calma = 0; return s; }
        if (++calma < 3) return s;             // ~45 fotogramas seguidos con sitio
        calma = 0; return n;
    }
};
