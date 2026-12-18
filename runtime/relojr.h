// 30CB: reloj barato para las medidas por dibujo. En la Switch std::chrono::steady_clock pasa por clock_gettime (~100 ns) y el motor lo
// lee decenas de veces por dibujo: ~7 % del hilo que prepara los dibujos. Aqui se lee el contador del procesador (19,2 MHz) directamente.
#pragma once
#include <chrono>
#if defined(__SWITCH__) && defined(__aarch64__)
struct RClk
{
    using rep = int64_t; using period = std::ratio<1, 19200000>; using duration = std::chrono::duration<rep, period>;
    using time_point = std::chrono::time_point<RClk>; static constexpr bool is_steady = true;
    static inline time_point now() noexcept { uint64_t t; __asm__ volatile("mrs %0, cntpct_el0" : "=r"(t)); return time_point(duration((rep)t)); }
};
#else
using RClk = std::chrono::steady_clock;
#endif
