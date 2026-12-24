// 30BU: donde cabe la memoria del juego dentro de la region de pila de Horizon (guest.cpp, SwitchReservePila). Aparte para poder probarlo en
// el PC Dos ventanas: 1 = 0x40000000-0x83FFFFFF (admite agujeros de 4 MB) y 2 = memoria fisica desde
// 0xA0000000, que tiene que ser seguida. Con 320 MB de fisica, una sola pila de hilo que cayera en cierta franja de 129 MB (~6 % de los
// arranques) no dejaba ninguna posicion valida y el juego se cerraba al abrirlo. Ahora, si no cabe, se prueba con menos memoria fisica
// (304 ... 240 MB; el juego usa 219 como mucho). Y si tampoco (p. ej. el propio programa, 72 MB, cayo encima), 320 MB con agujeros de 4 MB que
// el gestor de memoria fisica no usara (kernel_mem.cpp): quedan al menos 240 MB utiles y un tramo seguido de 96 (el juego pide uno de 60).
// 30EN: la base puede ser "negativa" (region de pila por debajo de 0x40000000: 1 de cada ~200 arranques). base + direccion del juego da la vuelta en
// 64 bits y cae donde debe. Antes la resta sin signo no dejaba probar ninguna base y el juego se cerraba al abrirlo. base = 0 significa "sin sitio".
#pragma once
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>
struct PilaSitio { uint64_t base = 0, w2Hi = 0; std::vector<uint32_t> agujeros, agujerosFis; };
template <class HoleOk>
static PilaSitio PilaBusca(uint64_t st, uint64_t ss, const std::vector<std::pair<uint64_t, uint64_t>>& used, uint64_t w1Lo, uint64_t w1Hi, uint64_t w2Lo, uint64_t gran, size_t maxHoles, HoleOk holeOk)
{
    auto hit = [&](uint64_t a, uint64_t b) { for (auto& u : used) if (u.first < b && u.second > a) return true; return false; };
    PilaSitio r;
    for (uint64_t mb = 320; mb >= 240 && !r.base; mb -= 16)
    {
        const uint64_t w2Hi = w2Lo + (mb << 20);
        const int64_t lo = (int64_t)(st + (1ull << 20) - w1Lo), hi = (int64_t)(st + ss - w2Hi);   // bases posibles (1 MB de margen al principio)
        size_t best = ~(size_t)0; std::vector<uint32_t> holes;
        for (int64_t sb = (lo + 0x1FFFFF) & ~0x1FFFFFll; sb <= hi && best; sb += 2ll << 20)
        {
            const uint64_t b = (uint64_t)sb; if (!b) continue;
            if (hit(b + w2Lo, b + w2Hi)) continue;
            holes.clear(); bool ok = true;
            for (uint64_t g = w1Lo; g < w1Hi && ok; g += gran)
                if (hit(b + g, b + g + gran)) { if (holeOk(g) && holes.size() < maxHoles) holes.push_back((uint32_t)g); else ok = false; }
            if (ok && holes.size() < best) { best = holes.size(); r.base = b; r.w2Hi = w2Hi; r.agujeros = holes; }
        }
    }
    if (r.base) return r;
    const uint64_t w2Hi = w2Lo + (320ull << 20); const int64_t lo = (int64_t)(st + (1ull << 20) - w1Lo), hi = (int64_t)(st + ss - w2Hi);
    size_t best = ~(size_t)0;
    for (int64_t sb = (lo + 0x1FFFFF) & ~0x1FFFFFll; sb <= hi; sb += 2ll << 20)
    {
        const uint64_t b = (uint64_t)sb; if (!b) continue;
        std::vector<uint32_t> h1, h2; bool ok = true; uint64_t seg = 0, mayor = 0;
        for (uint64_t g = w2Lo; g < w2Hi; g += gran) { if (hit(b + g, b + g + gran)) { h2.push_back((uint32_t)g); seg = 0; } else { seg += gran; if (seg > mayor) mayor = seg; } }
        if (h2.size() * gran > (80ull << 20) || mayor < (96ull << 20)) continue;
        for (uint64_t g = w1Lo; g < w1Hi && ok; g += gran)
            if (hit(b + g, b + g + gran)) { if (holeOk(g) && h1.size() < maxHoles) h1.push_back((uint32_t)g); else ok = false; }
        if (ok && h1.size() + 4 * h2.size() < best) { best = h1.size() + 4 * h2.size(); r.base = b; r.w2Hi = w2Hi; r.agujeros = h1; r.agujerosFis = h2; }
    }
    return r;
}
