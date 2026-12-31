#pragma once
// 30GL: el reflejo del agua (sub_821CF1F8) solo se pinta cuando el agua se ve. Ver agua.cpp.
// OBLIVION_AGUA_VISTA: 1 (normal), 0 = siempre como antes, 2 = auditoria (no salta nada: apunta lo que saltaria y el retraso a la vista).
#include <cstdint>
#include <vector>
#include "tapados.h"
#include "repdib.h"
// registro propio de la cola: (fotograma del reflejo << 1) | 1 mientras se pinta el reflejo (7F00 tapados, 7F01, 7F03 repdib, 7F10-7F13 cajas)
constexpr uint32_t kRegAgua = 0x7F14;
static_assert(kTapReg < kRegAgua && kRepReg < kRegAgua);
extern const int g_aguaModo;
extern bool g_enReflejo;   // 30HB (hilo del juego): se esta pintando el reflejo (dentro de sub_821CF1F8)
// ---- hilo de la GPU ----
extern uint32_t g_aguaDib;   // fotograma del dibujo en curso si lee la imagen del reflejo (lamina de agua); 0 = no
extern bool g_aguaHecho;     // ese dibujo lleva consulta de pixeles
void AguaDibujo(const uint32_t* regs, const std::vector<uint32_t>& ps, uint32_t hashPs, uint32_t hashVs);
void AguaDibujado();         // tras el dibujo: sin consulta cuenta como visible
void AguaResuelve(const uint32_t* regs);
void AguaResultado(uint32_t fot, uint32_t pixeles);
