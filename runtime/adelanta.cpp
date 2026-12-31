// 30FT: interruptor y alternancia de las peticiones por adelantado (adelanta.h)
#include "adelanta.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <vector>

unsigned long long g_adG = 0x82000000ull << 32, g_adR = 0x82000000ull << 32;
uintptr_t g_adHm = 0, g_adHd = 0;
namespace
{
alignas(64) char g_nada[64];
int g_masc = 3; bool g_alterna = false, g_fino = false, g_encendido = true;
void Pon(bool on)
{
    const unsigned long long si = 0xFFFFFFFFull, no = 0x82000000ull << 32;
    g_adG = on && (g_masc & 1) ? si : no; g_adR = on && (g_masc & 2) ? si : no;
    const bool h = on && (g_masc & 2); g_adHm = h ? ~(uintptr_t)0 : 0; g_adHd = h ? 0 : (uintptr_t)g_nada;
}
const bool kInicio = []
{
    const char* e = std::getenv("OBLIVION_ADELANTA");
    if (e && *e) { const int n = std::atoi(e); g_fino = (n & 32) != 0; g_alterna = !g_fino && (n & 16) != 0; g_masc = n & 3; if ((g_alterna || g_fino) && !g_masc) g_masc = 3; }
    Pon(true);
    if (e) std::fprintf(stderr, "[adelanta] OBLIVION_ADELANTA=%s: generado %d, atajos %d, alterna %s\n", e, g_masc & 1, (g_masc >> 1) & 1, g_fino ? "cada 4 fotogramas" : g_alterna ? "cada 10 s" : "no");
    return true;
}();
std::mutex g_mu; std::vector<float> g_p, g_d, g_l;
float Mediana(std::vector<float>& v) { if (v.empty()) return 0; std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end()); return v[v.size() / 2]; }
}
namespace
{
// Cada 4 fotogramas. Se llama en la frontera (nadie pintando), asi que P, D y L de un intervalo se hacen enteros con el mismo lado
// (P y D son del pintor y L del juego: no son del mismo fotograma, pero si del mismo intervalo). El primero tras cada cambio no cuenta.
std::vector<float> g_tramo[2][3], g_todo[2][3];   // [apagado, encendido][P, D, L]
void Escribe(const char* que, std::vector<float> (&v)[2][3])
{
    for (int lado = 1; lado >= 0; lado--)
    {
        float media[3] = {}, med[3] = {};
        for (int k = 0; k < 3; k++)
        {
            std::vector<float> s = v[lado][k]; std::sort(s.begin(), s.end());
            if (s.empty()) continue;
            const size_t n = s.size() - s.size() / 20;   // sin el 5 % mas alto
            double t = 0; for (size_t i = 0; i < n; i++) t += s[i];
            media[k] = (float)(t / (double)n); med[k] = s[s.size() / 2];
        }
        std::fprintf(stderr, "[adelanta] fino %s %s: %zu fotogramas, media95 P %.3f D %.3f L %.3f, mediana P %.3f D %.3f L %.3f\n",
                     que, lado ? "encendido" : "apagado", v[lado][0].size(), media[0], media[1], media[2], med[0], med[1], med[2]);
    }
}
void Fino(bool dos, float p, float d, float l)
{
    static int enTramo = 0; static auto t0 = std::chrono::steady_clock::now(); static bool empezado = false;
    if (!empezado) { if (!dos) return; empezado = true; t0 = std::chrono::steady_clock::now(); }
    if (dos && enTramo > 0)
    {
        const float x[3] = {p, d, l};
        for (int k = 0; k < 3; k++) { g_tramo[g_encendido][k].push_back(x[k]); g_todo[g_encendido][k].push_back(x[k]); }
    }
    if (++enTramo == 4)
    {   // el orden de los tramos es el de Thue-Morse (si no, no, si, si, no, no, si...): alternar uno a uno coincidia con algo del juego que
        // va cada 8 fotogramas y daba 1-2 ms de D de diferencia con los dos lados IGUALES
        static uint32_t tramo = 0; enTramo = 0; const bool on = !__builtin_parity(++tramo);
        if (on != g_encendido) { g_encendido = on; Pon(on); }
    }
    const auto t = std::chrono::steady_clock::now();
    if (t - t0 < std::chrono::seconds(20)) return;
    t0 = t;
    Escribe("20 s", g_tramo); Escribe("total", g_todo);
    for (auto& lado : g_tramo) for (auto& v : lado) v.clear();
}
}
void AdelantaMedidas(bool dos, float p, float d, float l)
{
    if (g_fino) { Fino(dos, p, d, l); return; }
    if (!g_alterna || !dos) return;
    std::lock_guard<std::mutex> lk(g_mu); g_p.push_back(p); g_d.push_back(d); g_l.push_back(l);
}
void AdelantaFotograma()
{
    if (!g_alterna) return;
    static auto t0 = std::chrono::steady_clock::now(); static long n = 0;
    n++;
    const auto t = std::chrono::steady_clock::now(); const double s = std::chrono::duration<double>(t - t0).count();
    if (s < 10.0) return;
    std::lock_guard<std::mutex> lk(g_mu);
    const size_t m = g_p.size(); const float p = Mediana(g_p), d = Mediana(g_d), l = Mediana(g_l);
    std::fprintf(stderr, "[adelanta] tramo %s: %ld fotogramas en %.1f s (%.2f ms), mediana P %.2f D %.2f L %.2f (%zu)\n",
                 g_encendido ? "encendido" : "apagado", n, s, 1000.0 * s / (double)n, p, d, l, m);
    g_p.clear(); g_d.clear(); g_l.clear(); n = 0; t0 = t;
    g_encendido = !g_encendido; Pon(g_encendido);
}
