// Switch: pantalla y mando. Sustituye a display.cpp (ventana SDL y teclado del PC).
// - El hilo de la GPU presenta directamente en la ventana de la Switch (nwindowGetDefault) con EGL: DisplayXWindow()
//   devuelve esa ventana y gpu_gl_impl.h crea la superficie (mismo camino que la "presentacion directa" del PC).
// - El mando (Joy-Con / Pro Controller) se lee cada 8 ms y se traduce a XInput, colocando los botones por posicion
//   (el de abajo es la A de Xbox): B->A, A->B, Y->X, X->Y, + = Start, - = Back, ZL/ZR = gatillos.
#ifdef __SWITCH__
#include <switch.h>
#include "dk_core.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <thread>
#include <vector>

std::atomic<uint32_t> g_padButtons{0};
std::atomic<int> g_padAxis[4] = {};          // LX, LY, RX, RY (-32767..32767, arriba positivo)
std::atomic<int> g_padTrig[2] = {};          // LT, RT (0..255)
std::atomic<uint32_t> g_padPacket{0};
std::atomic<int> g_fotoN{0};   // fotos pedidas en total (kernel_xam.cpp)
std::atomic<int> g_dumpRequest{0};
// 29EA: modo de prueba de dkgl (cada foto con L3+R3 pasa al siguiente): bit 1 = la GPU termina cada dibujo antes del siguiente
// (descarta carreras CPU/GPU y caches), bit 2 = vertices por la CPU (descarta la ruta de vertices en la GPU)
std::atomic<int> g_dkTestMode{0};
extern "C" int DkTestMode() { return g_dkTestMode.load(std::memory_order_relaxed); }

namespace { std::atomic<int> g_direct{0}; std::atomic<uint32_t> g_frames{0}; std::atomic<bool> g_started{false}; }
extern "C" unsigned long DisplayXWindow() { return (unsigned long)nwindowGetDefault(); }
extern "C" int DisplayDirectState() { return g_direct.load(); }
extern "C" void DisplaySetDirect(int st) { g_direct = st; }
void DisplayCountFrame() { g_frames++; }
void DisplaySetGamma(uint32_t, uint32_t, uint32_t, uint32_t) {}   // PENDIENTE: curva de gamma del juego en la presentacion
// sin ventana aparte: cuenta y, si se pidio una "foto" (orden del mando), la guarda como captura_orden_N.ppm en sdmc:/oblivion
bool GlShowPixels(const uint32_t* argb, uint32_t w, uint32_t h);   // gpu_gl_impl.h (hilo de la GPU)
void DisplaySubmit(const uint32_t* argb, uint32_t w, uint32_t h)
{
    g_frames++;
    if (argb && w && h) { if (!GlShowPixels(argb, w, h) && dkc::Enabled()) dkc::ShowPixels(argb, w, h); }   // 29DG/29DR/29DS: fotogramas en memoria a la pantalla
    if (!argb || !w || !h || !g_dumpRequest.exchange(0)) return;
    static int nf = 0; static const long run = (long)time(nullptr) % 100000; char fn[96]; std::snprintf(fn, sizeof fn, "sdmc:/oblivion/captura_%05ld_%d_m%d.ppm", run, ++nf, g_dkTestMode.load());
    if (FILE* f = std::fopen(fn, "wb"))
    {
        std::fprintf(f, "P6\n%u %u\n255\n", w, h);
        std::vector<uint8_t> row(w * 3);
        for (uint32_t y = 0; y < h; y++) { for (uint32_t x = 0; x < w; x++) { uint32_t q = argb[y * w + x]; row[3 * x] = q >> 16; row[3 * x + 1] = q >> 8; row[3 * x + 2] = q; } std::fwrite(row.data(), 1, row.size(), f); }
        std::fclose(f);
        std::fprintf(stderr, "[orden] foto guardada en %s\n", fn);
    }
    if (dkc::Enabled() && std::getenv("OBLIVION_DKMODOS")) { int m = (g_dkTestMode.load() + 1) & 3; g_dkTestMode = m; std::fprintf(stderr, "[orden] modo de prueba de dkgl -> %d (1 = GPU en serie, 2 = vertices por la CPU)\n", m); }
}

void SwitchPinThread(int, const char*);   // switch_platform.cpp (29FJ)
namespace
{
void PadThread()
{
    { SwitchPinThread(2, "mando"); }
    std::fprintf(stderr, "[mando] configurando (nucleo %u)\n", svcGetCurrentProcessorNumber());
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad; padInitializeDefault(&pad);
    std::fprintf(stderr, "[mando] listo\n");
    uint32_t last = 0; int lastAx[4] = {}; int lastT[2] = {};
    auto t0 = std::chrono::steady_clock::now(); uint32_t lastF = 0;
    for (;;)
    {
        padUpdate(&pad);
        u64 k = padGetButtons(&pad);
        uint32_t b = 0;
        if (k & HidNpadButton_Up) b |= 0x0001;
        if (k & HidNpadButton_Down) b |= 0x0002;
        if (k & HidNpadButton_Left) b |= 0x0004;
        if (k & HidNpadButton_Right) b |= 0x0008;
        if (k & HidNpadButton_Plus) b |= 0x0010;
        if (k & HidNpadButton_Minus) b |= 0x0020;
        if (k & HidNpadButton_StickL) b |= 0x0040;
        if (k & HidNpadButton_StickR) b |= 0x0080;
        if (k & HidNpadButton_L) b |= 0x0100;
        if (k & HidNpadButton_R) b |= 0x0200;
        if (k & HidNpadButton_B) b |= 0x1000;   // abajo  -> A de Xbox
        if (k & HidNpadButton_A) b |= 0x2000;   // derecha -> B
        if (k & HidNpadButton_Y) b |= 0x4000;   // izquierda -> X
        if (k & HidNpadButton_X) b |= 0x8000;   // arriba -> Y
        // 29DV: L3+R3 (los dos sticks pulsados a la vez) = foto de la pantalla en sdmc:/oblivion/captura_*.ppm (el juego no los ve)
        {
            static bool both = false;
            bool now2 = (k & HidNpadButton_StickL) && (k & HidNpadButton_StickR);
            if (now2 && !both) { g_dumpRequest++; std::fprintf(stderr, "[orden] foto (L3+R3)\n"); }
            both = now2;
            if (now2) b &= ~0x00C0u;
        }
        HidAnalogStickState l = padGetStickPos(&pad, 0), r = padGetStickPos(&pad, 1);
        int ax[4] = {l.x, l.y, r.x, r.y};
        int tr[2] = {(k & HidNpadButton_ZL) ? 255 : 0, (k & HidNpadButton_ZR) ? 255 : 0};
        bool changed = b != last || tr[0] != lastT[0] || tr[1] != lastT[1];
        for (int i = 0; i < 4; i++) { if (ax[i] != lastAx[i]) changed = true; g_padAxis[i] = ax[i]; lastAx[i] = ax[i]; }
        g_padButtons = b; g_padTrig[0] = tr[0]; g_padTrig[1] = tr[1]; last = b; lastT[0] = tr[0]; lastT[1] = tr[1];
        if (changed) g_padPacket++;
        auto now = std::chrono::steady_clock::now();
        if (now - t0 > std::chrono::seconds(10))
        {
            uint32_t n = g_frames.load();
            std::fprintf(stderr, "[pantalla] %.1f fotogramas por segundo\n", (n - lastF) / std::chrono::duration<double>(now - t0).count());
            lastF = n; t0 = now;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
    }
}
}  // namespace

void DisplayStart()
{
    bool e = false;
    if (!g_started.compare_exchange_strong(e, true)) return;
    std::thread(PadThread).detach();
}
#endif
