#pragma once
// 30GS: desglose de las texturas nuevas en los fotogramas largos. OBLIVION_TEXDESGLOSE=1 (fotogramas de mas de 40 ms con mas de 20
// subidas; un numero mayor cambia los 40 ms). Sin la variable solo queda la comprobacion de un bool. Todo en el hilo de la GPU.
#include <chrono>
#include <cstdlib>
namespace td
{
enum Parte { IMAGEN, MEMORIA, COPIA, ORDENES, DESCR, N };
inline double Umbral() { static const double u = [] { const char* e = std::getenv("OBLIVION_TEXDESGLOSE"); const int v = e ? std::atoi(e) : 0; return v <= 0 ? 0.0 : v == 1 ? 40.0 : (double)v; }(); return u; }
inline bool On() { return Umbral() > 0; }
inline double ms[N]; inline long veces[N];
inline bool dentro = false;          // dentro de una textura nueva (MakeImage tambien crea los destinos de dibujo: esos no cuentan)
inline long subidas = 0, niveles = 0, comprobados = 0;
struct T
{
    int p; std::chrono::steady_clock::time_point t;
    explicit T(Parte q) : p(On() && (dentro || q == DESCR) ? q : -1) { if (p >= 0) t = std::chrono::steady_clock::now(); }
    ~T() { if (p >= 0) { ms[p] += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); veces[p]++; } }
};
}
