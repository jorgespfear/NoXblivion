#pragma once
// 30DJ: objetos tapados. Ver tapados.cpp. Lo comparten el hilo del juego (decide) y el de la GPU (cuenta pixeles).
#include <atomic>
#include <cstdint>
constexpr uint32_t kTapReg = 0x7F00;   // registro de la GPU que no existe: lleva la etiqueta del objeto que se esta dibujando (0 = ninguna)
constexpr uint32_t kTapN = 8192;
struct TapVis { std::atomic<uint32_t> visto{0}, medido{0}; };   // ultimo fotograma con pixeles y ultimo con una consulta a cero
extern TapVis g_tapVis[kTapN];
extern std::atomic<uint32_t> g_tapFot;
extern const int g_tapModo;   // OBLIVION_TAPADOS: 0 apagado, 1 (normal) salta los tapados, 2 solo mide, 3 audita (dibuja lo que saltaria y mira si pintaba)
extern const uint32_t g_tapPix;   // 30DM: OBLIVION_TAPADOS_PIX: tambien se salta lo que pinta como mucho estos pixeles (0 = solo lo que no pinta nada)
constexpr uint32_t kTapMuda = 0x20000000u;   // 30DM: dibujo que solo se mide: sin escribir color ni profundidad (si no, lo diminuto parpadearia en cada revision)
extern bool g_tapHecho;       // (hilo de la GPU) este dibujo lleva consulta
extern long g_tapDiag[4];     // 30DJ (hilo de la GPU): dibujos con etiqueta, sin consulta, consultas a cero, con pixeles
extern long g_tapHist[5];   // 30DK (hilo de la GPU): dibujos con etiqueta normal que pintan 1-4, 5-16, 17-64, 65-256 y mas pixeles
extern std::atomic<uint64_t> g_tapAud[8][3];   // auditoria (modo 3): dibujos que se habrian saltado, los que si pintaban, pixeles
inline void TapResultado(uint32_t tag, uint64_t pixeles)
{
    if (tag & 0x40000000u) { auto& a = g_tapAud[(tag >> 16) & 7]; a[0]++; if (pixeles) { a[1]++; a[2] += pixeles; } return; }
    const uint32_t cur = g_tapFot.load(std::memory_order_relaxed), f = cur - ((cur - (tag & 0xFFFF)) & 0xFFFF);
    TapVis& v = g_tapVis[(tag >> 16) & (kTapN - 1)];
    const uint64_t lim = tag & kTapMuda ? 2 * g_tapPix : g_tapPix;   // para volver tiene que pintar el doble: asi no baila en el limite
    (pixeles > lim ? v.visto : v.medido).store(f, std::memory_order_release);
}
