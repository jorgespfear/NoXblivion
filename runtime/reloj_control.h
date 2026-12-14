#pragma once
// 1.1: que velocidad poner en el procesador, la grafica o la memoria (cada uno por separado), o 0 = no tocar. Aparte de
// switch_platform.cpp para poder probarlo en el PC.
//   cual: 0 procesador, 1 grafica, 2 memoria; want: la elegida en la ventana (Hz, 0 = ninguna); sys: la que tiene puesta la consola (Hz)
// Si la consola ya va mas rapida que la velocidad oficial (overclock con sys-clk u otra herramienta) manda ella: no se toca. El modo de
// carga del sistema (procesador a 1785) cuenta igual: al acabar, el sistema vuelve a 1020 y se pone la elegida.
#include <cstdint>
#include <algorithm>
constexpr uint32_t kClkOficial[3] = {1020000000u, 460800000u, 1600000000u};   // grafica: la mas alta en portatil (en la base no se toca)
constexpr uint32_t kClkMargen = 10000000u;                                     // las tablas no son exactas: 460,8 / 1331,2...
inline bool ClkOverclock(int cual, uint32_t sys) { return sys > kClkOficial[cual] + kClkMargen; }
inline uint32_t ClkObjetivo(int cual, uint32_t want, uint32_t sys, bool portatil, bool foco)
{
    if (!want || !sys || !foco) return 0;
    if (cual != 0 && !portatil) return 0;            // grafica (29IV) y memoria (29IW): solo en portatil
    if (ClkOverclock(cual, sys)) return 0;
    return cual == 1 ? want : std::max(want, sys);   // la grafica puede bajar de 384 a 307; procesador y memoria, nunca
}
