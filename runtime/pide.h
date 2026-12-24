// 30EK: pedir por adelantado a la memoria lo que se va a leer enseguida (pide.cpp). No cambia ninguna cuenta ni escribe nada.
#pragma once
#include "guest.h"
extern bool g_pideOn;
extern const bool kPide;
static inline void Pide(uint32_t a) { __builtin_prefetch(g_base + GFOLD(a), 0, 3); }
static inline void Pide2(uint32_t a) { __builtin_prefetch(g_base + GFOLD(a), 0, 2); }   // solo a la cache de segundo nivel
static inline bool PideHay() { return kPide && g_pideOn; }
static inline void PideEsfera(uint32_t o) { Pide(o + 256); if (((o + 256) ^ (o + 276)) & ~63u) Pide(o + 276); }
void PideLote(const uint8_t* base, uint32_t primero);   // lista de dibujos de una pasada: primer nodo
