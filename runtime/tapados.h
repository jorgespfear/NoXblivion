#pragma once
// 30DJ: objetos tapados. Ver tapados.cpp. Lo comparten el hilo del juego (decide) y el de la GPU (cuenta pixeles).
#include <atomic>
#include <cstdint>
constexpr uint32_t kTapReg = 0x7F00;   // registro de la GPU que no existe: lleva la etiqueta del objeto que se esta dibujando (0 = ninguna)
constexpr uint32_t kTapN = 8192;
struct TapVis { std::atomic<uint32_t> visto{0}, medido{0}; };   // ultimo fotograma con pixeles y ultimo con una consulta a cero
extern TapVis g_tapVis[kTapN];
// 30HB B: en la vista del reflejo tambien cuenta como tapado lo que pinta como mucho g_tapLim pixeles de su textura (0 = solo lo que no pinta).
// g_tapPoco: la ultima medida de ese hueco pinto algo, pero no llego al limite (sus revisiones van sin escribir, para que no parpadee)
extern std::atomic<uint16_t> g_tapLim[kTapN];
extern std::atomic<uint8_t> g_tapPoco[kTapN];
extern const uint32_t g_reflMin;   // OBLIVION_REFLEJO_MIN
struct TapPx { std::atomic<uint32_t> pix{0}, pixF{0}; };   // 30FY C: pixeles (a 1280x720) de la ultima medida; solo se escribe con OBLIVION_DIMINUTO
extern TapPx g_tapPx[kTapN];
extern const uint32_t g_tapDim;   // OBLIVION_DIMINUTO (0 = apagado)
extern std::atomic<uint32_t> g_tapFot;
extern const int g_tapModo;   // OBLIVION_TAPADOS: 0 apagado, 1 (normal) salta los tapados, 2 solo mide, 3 audita (dibuja lo que saltaria y mira si pintaba)
extern const uint32_t g_tapPix;   // 30DM: OBLIVION_TAPADOS_PIX: tambien se salta lo que pinta como mucho estos pixeles (0 = solo lo que no pinta nada)
constexpr uint32_t kTapOmite = 0x10000000u;   // 30HD: la GPU no lo pinta (no se mide). El juego lo prepara igual: saltarlo alli daba manchas blancas
constexpr uint32_t kTapMuda = 0x20000000u;   // 30DM: dibujo que solo se mide: sin escribir color ni profundidad (si no, lo diminuto parpadearia en cada revision)
extern bool g_tapHecho;       // (hilo de la GPU) este dibujo lleva consulta
extern long g_tapDiag[4];     // 30DJ (hilo de la GPU): dibujos con etiqueta, sin consulta, consultas a cero, con pixeles
extern long g_tapHist[5];   // 30DK (hilo de la GPU): dibujos con etiqueta normal que pintan 1-4, 5-16, 17-64, 65-256 y mas pixeles
extern std::atomic<uint64_t> g_tapAud[13][3];   // 30FY: 8 = saltado por el testigo, 9 = diminuto   // auditoria (modo 3): dibujos que se habrian saltado, los que si pintaban, pixeles
inline void TapResultado(uint32_t tag, uint64_t pixeles)
{
    if (tag & 0x40000000u) { const uint32_t c = (tag >> 16) & 15; auto& a = g_tapAud[c < 13 ? c : 7]; a[0]++; if (pixeles) { a[1]++; a[2] += pixeles; } if (c == 10 && pixeles > g_reflMin + g_reflMin / 4) { g_tapAud[11][0]++; g_tapAud[11][1]++; g_tapAud[11][2] += pixeles; } return; }   // 30HB: 10 = poco en el reflejo, 11 = de esos, los que ya pintaban mas del limite
    const uint32_t cur = g_tapFot.load(std::memory_order_relaxed), f = cur - ((cur - (tag & 0xFFFF)) & 0xFFFF);
    TapVis& v = g_tapVis[(tag >> 16) & (kTapN - 1)];
    if (g_tapDim)
    {   // 30FY C
        TapPx& x = g_tapPx[(tag >> 16) & (kTapN - 1)];
        x.pix.store((x.pixF.load(std::memory_order_relaxed) == f ? x.pix.load(std::memory_order_relaxed) : 0u) + (uint32_t)(pixeles < (1u << 24) ? pixeles : 1u << 24), std::memory_order_relaxed);
        x.pixF.store(f, std::memory_order_release);
    }
    uint64_t lim = tag & kTapMuda ? 2 * g_tapPix : g_tapPix;   // para volver tiene que pintar el doble: asi no baila en el limite
    const uint32_t i = (tag >> 16) & (kTapN - 1), r = g_tapLim[i].load(std::memory_order_relaxed);
    if (r)
    {   // 30HB B: para volver, una cuarta parte mas
        const uint64_t rl = tag & kTapMuda ? r + r / 4 : r; if (rl > lim) lim = rl;
        g_tapPoco[i].store(pixeles && pixeles <= lim, std::memory_order_relaxed);
    }
    (pixeles > lim ? v.visto : v.medido).store(f, std::memory_order_release);
}
