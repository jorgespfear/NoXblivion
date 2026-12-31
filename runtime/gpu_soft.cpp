extern bool g_escActivo;   // escalon.cpp (30FF)
extern "C" void EscLkEntra(); extern "C" void EscLkSale();   // (fuera de este fichero: no altera su perfil PGO)
#include "sombracono.h"   // 30FU
#include "repdib.h"   // 30EY
#ifndef __SWITCH__
#include <sys/mman.h>
#ifndef __SWITCH__
#include <csignal>
#include <execinfo.h>
#include <ucontext.h>
#endif
#endif
// GPU por software (solo para depuración en PC): interpreta los shaders de la Xbox 360 (microcódigo
// "Xenos"), rasteriza los triángulos en un búfer de color y, al "resolver" (copia EDRAM->memoria),
// escribe el fotograma en el frontbuffer del juego. Es lento y está incompleto a propósito: sirve para
// VER qué dibuja el juego y comprobar que el formato de shaders/texturas está bien entendido antes de
// traducirlo a la GPU de la Switch.
//
// Soportado: shaders de vértices y píxeles (control de flujo EXEC/COND_EXEC, ALU vectorial, parte de la
// escalar), vertex fetch (float, 8888, 16 bits), texture fetch 2D (8888, 565, 4444, 1555, 8, 8_8, DXT1/3/5,
// con/sin "tiling"), mezcla (blend) y máscara de color. NO soportado todavía: profundidad/stencil,
// bucles de shader, cubos/3D, mipmaps, MSAA, recorte (clip), culling.
#include "guest.h"
#include "tapados.h"   // 30DJ
#include "cajavista.h"   // 30GI
#include "agua.h"   // 30GL
#include "relojr.h"
extern const bool g_rapido; extern uint64_t g_cteEscritas[2];
extern bool g_gk30;   // 30GK (repdib.cpp)   // 30CB (kernel_gpu.cpp)
#include "texto_rapido.h"
#include "dxt_orden.h"
#include "glfn.h"
void DumpGuestThreadsPub(const char* tag);
bool PhysFreedSince(uint32_t phys, uint32_t bytes, uint64_t gen);   // kernel_mem.cpp (23BI)
uint64_t PhysFreeGen();
#include <functional>
#include <dlfcn.h>
#include <map>
#include <regex>
#include <sys/stat.h>
#include <unordered_map>
#include <set>
#include <string>
#include <tuple>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include "texdes.h"   // 30GS: fuera del espacio anonimo: dkgl.cpp usa los mismos contadores
#include <atomic>
extern std::atomic<int> g_miniCaptura; extern std::atomic<long> g_miniVolcados;   // 30GT (miniatura.cpp)
#include <atomic>
#include <deque>
#include <mutex>
#include <condition_variable>
#include <array>
#include <thread>
#include <vector>
double GpuRingBusyMsPub();   // kernel_gpu.cpp (29IB)
void GpuDesMs(double& hilo, double& dibujos);   // kernel_gpu.cpp (30GS)
#ifdef __SWITCH__
void DkDesMs(double* v);   // dkgl.cpp (30GS)
#endif
#ifdef __SWITCH__
double DkBlockMs(int k);     // dk_core.cpp (29ID)
#endif
bool GpuShaderHashOf(const std::vector<uint32_t>* v, uint32_t* h);   // 29IR (kernel_gpu.cpp)
#ifdef __SWITCH__
bool SwitchEsConsola();   // switch_platform.cpp
void (*g_lowMemEvict)(size_t, uint32_t) = nullptr; namespace dkgl { struct VAttrib { uint32_t k, stride, off, fmt; bool sgn, integer; int64_t base; }; void SetVAttribs(const VAttrib*, int, unsigned, uint32_t, uint32_t); bool Init(); void* GetProc(const char*); void DrawRangos(unsigned, const void*, const int*, const int*, int); extern bool g_planosCull; unsigned SwapBuffers(void*, void*); bool Precompile(unsigned, const std::string&); int PrecompileQueued(); void PrecompileRitmo(double&, double&); void PrecompileReport(int, int); }   // dkgl.cpp (29DS; 29HZ precompilar)
#ifdef __SWITCH__
bool SwHeapLow();   // switch_platform.cpp (29GG)
void WTrapReport(uint32_t);
#endif
namespace dkc { bool Enabled(); double PendingEma(); double GpuBusyEma(); double GpuMsRecent(); bool Docked(); bool SetOutput(uint32_t w, uint32_t h); extern uint32_t g_outW, g_outH; }
extern "C" int DkTestMode();   // display_switch.cpp (29EA)
static inline int DkTestModeSw() { return DkTestMode(); }
#else
bool SwHeapLow() { return false; } void (*g_lowMemEvict)(size_t, uint32_t) = nullptr;   // 29GG
void WTrapReport(uint32_t);   // hostprof.cpp (29GH)
namespace dkc { inline bool Enabled() { return false; } inline double PendingEma() { return 1.0; } inline double GpuBusyEma() { return -1.0; } inline double GpuMsRecent() { return -1.0; } }   // (en PC no hay deko3d)
extern std::mutex g_xTurno;   // 30BK (PC): display.cpp
static inline int DkTestModeSw() { return 0; }
#endif

extern std::atomic<int> g_fotoN;   // display.cpp
namespace
{
constexpr int FBW = 1280, FBH = 720;
std::vector<float> g_fb;          // RGBA, FBW*FBH
std::vector<float> g_depth;       // profundidad (se descarta al cambiar de fotograma)
std::vector<uint8_t> g_dvalid;    // 1 = ya se escribió profundidad en este fotograma
bool g_dvSucio = false;           // 30FE: g_dvalid es de un fotograma anterior
uint32_t g_halfMesh = 150;        // mallas con mas indices que esto: sombreado a 1/4
long g_halfArea = 40000;          // triángulos con caja mayor que esto: sombreado a 1/4
double g_vertMs = 0;
uint32_t g_gen = 0;               // cambia en cada dibujo (invalida la caché de bloques DXT)
bool g_noZ = false;
std::atomic<long> g_stPix{0}, g_stKill{0}, g_stZ{0}, g_stBlack{0};
float g_bb[4];
bool g_capNow = false;
std::vector<uint16_t> g_owner; uint16_t g_drawId = 0;   // quien pinto cada pixel en el fotograma capturado
bool g_capText = false; std::atomic<int> g_capTextN{0};
uint32_t g_softFrame = 0, g_capFrameSoft = 0xFFFFFFFF;
int g_threads = 4;
bool g_softOff = std::getenv("OBLIVION_NOSOFT") != nullptr;

int g_warn = 0;
int g_resolveNo = 0; uint32_t g_nDraws = 0; double g_msDraws = 0;
#define WARN(...) do { static int n_ = 0; if (n_++ < 3) { std::fprintf(stderr, "[soft] AVISO " __VA_ARGS__); } } while (0)

inline uint32_t Phys(uint32_t a) { return 0xA0000000u | (a & 0x1FFFFFFFu); }
// ---- 29FX: copias de memoria de vertices bloqueada por el juego ---------------------------------------------------------------
// El juego bloquea ~22 veces por fotograma un bufer de vertices pequeno (~130 bytes) que el dibujo anterior acaba de usar, y la
// biblioteca grafica esperaba a que el hilo de la GPU procesara TODO lo pendiente (~18 % del hilo del juego). Ahora, en esa espera
// (debug_hooks.cpp), se copian los bytes que el juego va a reescribir junto con la valla que se esperaba, y el juego sigue. Mientras
// la GPU emulada no haya completado esa valla, sus lecturas de vertices/indices de ese rango salen de la copia (los dibujos
// anteriores al bloqueo ven los datos de entonces); despues, de la memoria. OBLIVION_COPIABLOQUEO=0 lo quita.
struct LockShadow { uint32_t a, n, fence, donePtr; std::vector<uint8_t> data; };
static std::mutex g_shMu; static std::vector<LockShadow> g_sh; static std::vector<std::vector<uint8_t>> g_shSobras; static std::atomic<int> g_shN{0};
static std::atomic<long> g_shAdds{0}, g_shUses{0}; static std::atomic<uint32_t> g_shDoneP{0};   // 29HF: ultimo puntero de vallas completadas de una copia
static std::atomic<uint32_t> g_drawSeq{0};   // impar = el hilo de la GPU esta leyendo memoria para un dibujo (SoftDrawImpl)
// 29GC: foto de las zonas copiadas, tomada por el hilo de la GPU al principio de cada dibujo (GpuShadowRetire): las comprobaciones
// de cada lectura no toman el cerrojo. Una copia nueva espera a que acabe el dibujo en curso (g_drawSeq), asi que la foto vale para
// todo el dibujo.
struct ShRange { uint32_t a, n; };
static std::vector<ShRange> g_shSnap;
// 29GD: generacion de escrituras por pagina de 4 KB de la memoria fisica: la suben los bloqueos del juego (LockResource) y la retirada
// de una copia (a partir de ahi la GPU ve los bytes nuevos).
static std::atomic<uint32_t> g_lkGen{0}, g_lkPage[0x20000000u >> 12];
static void LockBump(uint32_t a, uint32_t n)
{
    if (!n) return;
    // 30FF: el numero y sus marcas, de una vez: si dos hilos se cruzan, el numero viejo puede caer despues que uno nuevo y el
    // maximo de un rango no cambia (aviso perdido). Los lectores (LockGenOf) no toman el candado
    // Solo con el escalonado (juego y pintor a la vez); apagado, como la LT
    const bool lk = __builtin_expect(g_escActivo, 0); if (lk) EscLkEntra();
    const uint32_t g = ++g_lkGen, p0 = (a & 0x1FFFFFFFu) >> 12, p1 = std::min<uint32_t>(((a & 0x1FFFFFFFu) + n - 1) >> 12, (0x20000000u >> 12) - 1);
    for (uint32_t q = p0; q <= p1; q++) g_lkPage[q].store(g, std::memory_order_release);
    if (lk) EscLkSale();
}
static uint32_t LockGenOf(uint32_t a, uint32_t n)
{
    uint32_t m = 0; const uint32_t p0 = (a & 0x1FFFFFFFu) >> 12, p1 = std::min<uint32_t>(((a & 0x1FFFFFFFu) + n - 1) >> 12, (0x20000000u >> 12) - 1);
    for (uint32_t q = p0; q <= p1; q++) m = std::max(m, g_lkPage[q].load(std::memory_order_acquire));
    return m;
}
}  // namespace (29FX: GpuShadowAdd se llama desde debug_hooks.cpp)
void GpuLockNote(uint32_t cpuAddr, uint32_t n) { LockBump(Phys(cpuAddr), n); }
uint32_t GpuShadowDoneNow() { const uint32_t dp = g_shDoneP.load(); return dp && GuestIsCommitted(dp) ? __builtin_bswap32(*(const uint32_t*)(g_base + dp)) : 0; }   // 29IH (medida)
std::atomic<uint32_t> g_dec640{0}; /* 29GM: avisos de fin de fotograma (sub_827890A0). donePtr = 0: la copia vale hasta que g_dec640 llegue a "fence" */ bool GpuDrawToca(uint32_t a, uint32_t n); std::atomic<long> g_shEsp{0}, g_shLibre{0}; bool GpuShadowAdd2(uint32_t cpuAddr, uint32_t n, uint32_t fence, uint32_t donePtr)
{
    const uint32_t a = Phys(cpuAddr);
    if (!n || n > 262144 || !GuestIsCommitted(a) || !GuestIsCommitted(a + n - 1)) return false;
    static thread_local std::vector<uint8_t> t_sobra;   // 30EJ: los buferes de las copias retiradas se reaprovechan (pedir memoria tomaba el candado del sistema)
    LockShadow sh{a, n, fence, donePtr, std::move(t_sobra)}; sh.data.assign(g_base + a, g_base + a + n);
    {
        std::lock_guard<std::mutex> lk(g_shMu);
        if (donePtr) g_shDoneP.store(donePtr, std::memory_order_relaxed);
        t_sobra.clear(); if (!g_shSobras.empty()) { t_sobra.swap(g_shSobras.back()); g_shSobras.pop_back(); }
        g_sh.push_back(std::move(sh)); g_shN.store((int)g_sh.size(), std::memory_order_release);
        if (++g_shAdds % 20000 == 0) std::fprintf(stderr, "[copias] bloqueos sin esperar: %ld; lecturas de la GPU desde una copia: %ld; vigentes ahora: %zu\n", g_shAdds.load(), g_shUses.load(), g_sh.size());
    }
    // un dibujo que ya estaba leyendo (sin ver la copia) debe terminar antes de que el juego escriba
    const uint32_t q = g_drawSeq.load();
    if (q & 1)
    {   static const bool todo = std::getenv("OBLIVION_COPIAESPERA") != nullptr;
        if (todo || GpuDrawToca(a, n))
        {   g_shEsp++; const auto t0 = RClk::now();
            for (int k = 0; k < 200000 && g_drawSeq.load() == q; k++) std::this_thread::yield();
            if (g_drawSeq.load() == q)
            {   // 29IH (medida): la espera al dibujo en curso se agoto: el juego escribira mientras ese dibujo puede estar leyendo
                static std::atomic<int> nl{0};
                if (nl++ < 40) std::fprintf(stderr, "[copias] ESPERA AGOTADA al dibujo en curso (%.1f ms) zona %08X+%u\n", std::chrono::duration<double, std::milli>(RClk::now() - t0).count(), a, n);
            }
        }
        else g_shLibre++;
    }   // 29GQ: solo si el dibujo en curso lee esa zona
    { void GpuCopyDrain(); GpuCopyDrain(); }   // 29HS: las copias encoladas de antes leen la memoria que el juego va a reescribir
    return true; }
namespace
{
// 29FY: ¿alguna copia vigente toca [a, a+n)? (sin retirar: las retira GpuSrc). Con muchas copias casi siempre vivas, la caché de
// índices solo se salta para los dibujos que de verdad leen una zona copiada (en la 29FX se apagaba entera: hilo de la GPU mas lento)
static bool GpuShadowOverlaps(uint32_t a, uint32_t n)
{
    for (const ShRange& s : g_shSnap) if (s.a < a + n && a < s.a + s.n) return true;
    return false;
}
// Retira las copias cuya valla ya ha completado la GPU emulada. Una vez al principio de cada dibujo (dentro de un dibujo no se
// completa ninguna valla), no en cada lectura (29FY).
// 29HF: se llamaba con el cerrojo en cada dibujo (~600 por fotograma) y el hilo del juego, al crear una copia, se encontraba el cerrojo
// tomado. Si desde la ultima retirada no hay copias nuevas ni ha avanzado ninguna valla, no hay nada que retirar y la foto sigue valiendo.
// OBLIVION_RETIRASIEMPRE=1 vuelve a mirar siempre.
static void GpuShadowRetire()
{
    if (g_shN.load(std::memory_order_acquire) == 0) { g_shSnap.clear(); return; }
    static const bool siempre = std::getenv("OBLIVION_RETIRASIEMPRE") != nullptr;
    static long lastAdds = -1; static uint32_t lastDone = 0, lastDec = 0;
    const uint32_t dp = g_shDoneP.load(std::memory_order_relaxed);
    const uint32_t doneNow = dp && GuestIsCommitted(dp) ? __atomic_load_n((const uint32_t*)(g_base + dp), __ATOMIC_ACQUIRE) : 0, decNow = g_dec640.load();
    if (!siempre && g_shAdds.load(std::memory_order_acquire) == lastAdds && doneNow == lastDone && decNow == lastDec) return;
    std::lock_guard<std::mutex> lk(g_shMu);
    lastAdds = g_shAdds.load(); lastDone = doneNow; lastDec = decNow;
    for (size_t i = 0; i < g_sh.size();)
    {
        const LockShadow& s = g_sh[i];
        const uint32_t done = !s.donePtr ? g_dec640.load() : GuestIsCommitted(s.donePtr) ? __builtin_bswap32(*(const uint32_t*)(g_base + s.donePtr)) : s.fence;
        if ((int32_t)(done - s.fence) >= 0) { LockBump(s.a, s.n); if (g_shSobras.size() < 128 && s.data.capacity() <= 65536) g_shSobras.push_back(std::move(g_sh[i].data)); g_sh.erase(g_sh.begin() + i); continue; }
        i++;
    }
    g_shN.store((int)g_sh.size(), std::memory_order_release);
    g_shSnap.clear(); for (const LockShadow& s : g_sh) g_shSnap.push_back({s.a, s.n});
}
// ---- 29HS: hilo ayudante de copias de vertices (nucleo 2) -----------------------------------------------------------------
// En la escena quieta de la partida 29 el hilo de la GPU es el que limita (96 %, 40-42 ms por fotograma) y ~15 % de su tiempo es copiar
// vertices de la memoria del juego al anillo (VbCopy, con la vuelta de bytes). Ahora esas copias van a una cola y las hace otro hilo en
// el nucleo 2 (al ~20 %) mientras el de la GPU sigue preparando dibujos. La GPU de verdad solo lee el anillo despues de un envio
// (dkc::Submit), y el juego solo puede reescribir esos vertices despues de ver una valla, un aviso o el avance del anillo, o al
// bloquear el bufer (copia de GpuShadowAdd2): en todos esos puntos se espera a que la cola este vacia (GpuCopyDrain). Si el dibujo lee
// una zona con copia de bloqueo vigente, o el bloque es pequeno, se copia en el momento como antes. OBLIVION_VBHILO=1 lo activa (29HW: apagado de serie).
}  // namespace
extern std::atomic<bool> g_abSinHilo;
namespace dkc { extern bool g_dmOn; extern int g_dmEscala; extern uint32_t g_dmVs, g_dmPs; }   // 30AM (solo Switch)
extern std::atomic<int> g_abEscala;   // 29HT: resolucion fija de la prueba A/B (debug_hooks.cpp)
extern std::atomic<int> g_abCaras, g_abHierba, g_abVar, g_abOrden, g_abFsr, g_abR11, g_abSalta;
#ifdef __SWITCH__
void SwitchPinThread(int, const char*); void SwitchPinOnly(int);   // switch_platform.cpp
#endif
namespace
{
struct CpJob { void* dst; const void* src; uint32_t n, en; };
constexpr uint32_t kCpQ = 4096;
static CpJob g_cpQ[kCpQ];
static std::atomic<uint32_t> g_cpHead{0}, g_cpTail{0};   // head: encolados (hilo de la GPU); tail: hechos (ayudante), en orden
static std::atomic<bool> g_cpSleep{false}, g_cpRing{false};
static std::mutex g_cpMu; static std::condition_variable g_cpCv;
static uint32_t g_cpRingLo = 0, g_cpRingHi = 0;
static std::atomic<long> g_cpN{0}, g_cpSync{0}, g_cpDrains{0}, g_cpDrainWait{0}, g_cpDw{0};
static void VbCopy(void* dstp, const void* srcp, size_t n, uint32_t en)
{
    uint32_t* d = (uint32_t*)dstp; const uint32_t* s = (const uint32_t*)srcp;
    switch (en & 3)
    {
        case 0: std::memcpy(d, s, n * 4); break;
        case 1: for (size_t i = 0; i < n; i++) { uint32_t v = s[i]; d[i] = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu); } break;
        case 2: for (size_t i = 0; i < n; i++) d[i] = __builtin_bswap32(s[i]); break;
        default: for (size_t i = 0; i < n; i++) { uint32_t v = s[i]; d[i] = (v << 16) | (v >> 16); } break;
    }
}
static void CpLoop()
{
#ifdef __SWITCH__
    { ::SwitchPinThread(2, "copias"); ::SwitchPinOnly(2); }
#endif
    for (;;)
    {
        uint32_t t = g_cpTail.load(std::memory_order_relaxed);
        if (t != g_cpHead.load(std::memory_order_acquire))
        {
            const CpJob& j = g_cpQ[t % kCpQ];
            VbCopy(j.dst, j.src, j.n, j.en);
#ifdef __aarch64__
            __asm__ volatile("dsb sy" ::: "memory");   // memoria sin cache de la GPU: que las escrituras hayan salido antes de darla por hecha
#endif
            g_cpTail.store(t + 1, std::memory_order_release);
            continue;
        }
        bool got = false;
        for (int k = 0; k < 200 && !got; k++) { std::this_thread::yield(); got = g_cpTail.load(std::memory_order_relaxed) != g_cpHead.load(std::memory_order_acquire); }
        if (got) continue;
        std::unique_lock<std::mutex> lk(g_cpMu);
        g_cpSleep.store(true);
        if (g_cpTail.load() == g_cpHead.load()) g_cpCv.wait_for(lk, std::chrono::milliseconds(2));
        g_cpSleep.store(false);
    }
}
static bool CpOn()
{
    static const bool on = [] {
        const char* e = std::getenv("OBLIVION_VBHILO");
        const bool v = e && std::atoi(e) == 1;   // 29HW: desactivado de serie (en la consola no gana: 29HS/29HV); OBLIVION_VBHILO=1 lo activa
        if (v) { std::thread(CpLoop).detach(); std::fprintf(stderr, "[copias] hilo ayudante de copias de vertices activo\n"); }
        return v; }();
    return on && !g_abSinHilo.load(std::memory_order_relaxed);
}
// Copia (o encola) n dwords de vertices de la memoria del juego a dst
static void CpVb(void* dst, uint32_t a, uint32_t n, uint32_t en, std::vector<uint8_t>& tmp);
static uint32_t g_cpDrainT0 = 0;
}  // namespace
std::atomic<bool> g_abSinHilo{false};
static std::atomic<double> g_cpDrainMs{0};   // 29HU (lo suma cualquier hilo que espere; casi siempre el de la GPU)
double GpuCopyDrainMs() { return g_cpDrainMs.load(); }
void GpuCopySetRing(uint32_t lo, uint32_t bytes) { g_cpRingLo = lo; g_cpRingHi = lo + bytes; }
// Espera a que el ayudante haya hecho todas las copias encoladas hasta ahora (cualquier hilo)
void GpuCopyDrain()
{
    const uint32_t h = g_cpHead.load(std::memory_order_acquire);
    if (g_cpTail.load(std::memory_order_acquire) == h) return;
    g_cpDrainWait++;
    struct T_ { RClk::time_point t = RClk::now(); ~T_() { g_cpDrainMs.store(g_cpDrainMs.load(std::memory_order_relaxed) + std::chrono::duration<double, std::milli>(RClk::now() - t).count(), std::memory_order_relaxed); } } t_;
    for (int k = 0; (int32_t)(g_cpTail.load(std::memory_order_acquire) - h) < 0; k++)
    {
        if (k > 64 && g_cpSleep.load()) { std::lock_guard<std::mutex> lk(g_cpMu); g_cpCv.notify_one(); }
        std::this_thread::yield();
    }
}
// Antes de publicar el avance del anillo: solo si alguna copia pendiente lee del propio anillo
void GpuCopyDrainRing() { if (g_cpRing.load(std::memory_order_relaxed)) { GpuCopyDrain(); g_cpRing.store(false, std::memory_order_relaxed); } }
void GpuCopyReport()
{
    std::fprintf(stderr, "[copias] hilo ayudante 10 s: %ld copias encoladas (%ld MB), %ld en el momento; esperas a la cola %ld\n", g_cpN.exchange(0), g_cpDw.exchange(0) >> 18, g_cpSync.exchange(0), g_cpDrainWait.exchange(0));
}
namespace
{
// Puntero a los bytes [a, a+n) tal como los debe ver la GPU emulada ahora (con las copias aun vigentes encima)
static const uint8_t* GpuSrc(uint32_t a, uint32_t n, std::vector<uint8_t>& tmp)
{
    if (!GpuShadowOverlaps(a, n)) return g_base + a;   // 29GC: sin cerrojo (foto del dibujo)
    std::lock_guard<std::mutex> lk(g_shMu);
    tmp.assign(g_base + a, g_base + a + n);
    // de la mas nueva a la mas antigua: la mas antigua (valla menor) queda encima
    for (size_t i = g_sh.size(); i-- > 0;)
    {
        const LockShadow& s = g_sh[i];
        const uint32_t lo = std::max(a, s.a), hi = std::min(a + n, s.a + s.n);
        if (lo < hi) std::memcpy(tmp.data() + (lo - a), s.data.data() + (lo - s.a), hi - lo);
    }
    g_shUses++;
    return tmp.data();
}
static void CpVb(void* dst, uint32_t a, uint32_t n, uint32_t en, std::vector<uint8_t>& tmp)
{
    if (n < 256 || !CpOn() || GpuShadowOverlaps(a, n * 4)) { g_cpSync++; VbCopy(dst, GpuSrc(a, n * 4, tmp), n, en); return; }
    const uint32_t h = g_cpHead.load(std::memory_order_relaxed);
    if (h - g_cpTail.load(std::memory_order_acquire) >= kCpQ) { g_cpSync++; VbCopy(dst, g_base + a, n, en); return; }   // cola llena
    g_cpQ[h % kCpQ] = {dst, g_base + a, n, en};
    if (a < g_cpRingHi && g_cpRingLo < a + 4 * n) g_cpRing.store(true, std::memory_order_relaxed);
    g_cpHead.store(h + 1, std::memory_order_seq_cst);
    g_cpN++; g_cpDw += n;
    if (g_cpSleep.load()) { std::lock_guard<std::mutex> lk(g_cpMu); g_cpCv.notify_one(); }
}
inline uint32_t Swap(uint32_t v, uint32_t mode)
{
    switch (mode & 3)
    {
        case 1: return ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
        case 2: return __builtin_bswap32(v);
        case 3: return (v << 16) | (v >> 16);
        default: return v;
    }
}
inline uint32_t Raw(uint32_t a) { return GuestIsCommitted(a) ? *(uint32_t*)(g_base + a) : 0; }   // dword "crudo" (como lo ve la GPU antes del swap)
inline float F(uint32_t b) { float f; std::memcpy(&f, &b, 4); return f; }
inline float Sat(float x) { return x < 0 ? 0 : (x > 1 ? 1 : x); }

static uint32_t F2Half(float f)
{   // float -> medio flotante (redondeo al mas cercano; sin inf/NaN, como la Xbox: se satura al maximo)
    uint32_t u; std::memcpy(&u, &f, 4);
    uint32_t sg = (u >> 16) & 0x8000; int e = (int)((u >> 23) & 0xFF) - 127 + 15; uint32_t m = u & 0x7FFFFF;
    if (e <= 0) { if (e < -10) return sg; m |= 0x800000; uint32_t sh = 14 - e; return sg | ((m + (1u << (sh - 1))) >> sh); }
    if (e >= 32) return sg | 0x7FFF;
    uint32_t h = sg | (e << 10) | ((m + 0x1000) >> 13);
    return std::min<uint32_t>(h & 0x7FFF, 0x7FFF) | sg;
}
float Half(uint16_t h)
{
    uint32_t s = (h >> 15) & 1, e = (h >> 10) & 0x1F, m = h & 0x3FF; float v;
    if (e == 0) v = std::ldexp((float)m, -24);
    else v = std::ldexp((float)(m | 0x400), (int)e - 25);   // 24BZ: exponente 31 = numero normal en la Xbox (sin inf/NaN)
    return s ? -v : v;
}

// Posición (en bytes) de un bloque en una superficie "tiled" de Xenos (XGAddress2DTiledOffset).
inline uint32_t TiledOffset(uint32_t x, uint32_t y, uint32_t pitch, uint32_t bppLog2)
{
    uint32_t w = (pitch + 31) & ~31u;
    uint32_t macro = ((x >> 5) + (y >> 5) * (w >> 5)) << (bppLog2 + 7);
    uint32_t micro = ((x & 7) + ((y & 0xE) << 2)) << bppLog2;
    uint32_t off = macro + ((micro & ~0xFu) << 1) + (micro & 0xF) + ((y & 1) << 4);
    return ((off & ~0x1FFu) << 3) + ((y & 16) << 7) + ((off & 0x1C0) << 2) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) + (off & 0x3F);
}

struct V4 { float v[4]; };

// ---- Texturas --------------------------------------------------------------------------------
struct Tex
{
    uint32_t base, pitchTexels, w, h, format, endian, swz, clampX, clampY, magFilter;
    uint32_t sign = 0;   // 23BN: modo de lectura por componente (2 bits: 0 sin signo, 1 con signo, 2 desplazado 2x-1, 3 gamma)
    bool tiled;
    uint32_t packX = 0, packY = 0;   // 22AN: desplazamiento (texels) del nivel base dentro del tile de mips empaquetadas
    uint32_t mipAddr = 0, mipMax = 0; bool packedMips = false;   // 29HA: niveles de detalle del juego (dwords 4 y 5 de la constante)
};

bool g_diag = false, g_diagBox = false;
double g_frameMs = 0, g_budgetMs = 400;                // tiempo gastado en el fotograma / presupuesto
RClk::time_point g_drawStart;
uint32_t g_skipped = 0;
bool OverBudget()
{
    double now = std::chrono::duration<double, std::milli>(RClk::now() - g_drawStart).count();
    return g_frameMs + now > g_budgetMs;
}
bool LoadTex(const uint32_t* regs, uint32_t idx, Tex& t)
{
    if (g_diag)
    {
        const uint32_t* c = regs + 0x4800 + 6 * idx;
        uint32_t base = c[1] & 0xFFFFF000u, a = 0xA0000000u | (base & 0x1FFFFFFFu), nz = 0;
        if (GuestIsCommitted(a)) for (uint32_t i = 0; i < 1024; i++) nz += *(uint32_t*)(g_base + a + 4 * i) != 0;
        std::fprintf(stderr, "[soft]   textura%u: c0=%08X c1=%08X c2=%08X c3=%08X base=%08X dwords!=0 en los primeros 4KB: %u  datos: %08X %08X %08X %08X\n",
                     idx, c[0], c[1], c[2], c[3], base, nz,
                     GuestIsCommitted(a) ? *(uint32_t*)(g_base + a) : 0, GuestIsCommitted(a) ? *(uint32_t*)(g_base + a + 4) : 0,
                     GuestIsCommitted(a) ? *(uint32_t*)(g_base + a + 8) : 0, GuestIsCommitted(a) ? *(uint32_t*)(g_base + a + 12) : 0);
        g_diag = false;   // una vez por dibujo
    }
    const uint32_t* c = regs + 0x4800 + 6 * idx;
    if ((c[0] & 3) != 2) return false;
    t.tiled = (c[0] >> 31) & 1;
    t.pitchTexels = ((c[0] >> 22) & 0x1FF) * 32;
    t.clampX = (c[0] >> 10) & 7; t.clampY = (c[0] >> 13) & 7;
    t.sign = (c[0] >> 2) & 0xFF;
    t.format = c[1] & 0x3F; t.endian = (c[1] >> 6) & 3; t.base = c[1] & 0xFFFFF000u;
    t.w = (c[2] & 0x1FFF) + 1; t.h = ((c[2] >> 13) & 0x1FFF) + 1;
    t.swz = (c[3] >> 1) & 0xFFF;
    {   // catálogo: cada combinación nueva de formato/tamaño se anota una vez (ayuda a ver qué usa el texto, etc.)
        static thread_local uint64_t lastKey = ~0ull;
        uint64_t key = ((uint64_t)t.format << 40) | ((uint64_t)t.w << 20) | (t.h << 4) | (t.tiled << 1);
        if (key == lastKey) goto cat_done;
        lastKey = key;
      {
        static std::mutex mu; std::lock_guard<std::mutex> lk(mu);
        static uint64_t seen[64]; static int ns = 0;
        bool found = false; for (int i = 0; i < ns; i++) if (seen[i] == key) { found = true; break; }
        if (!found && ns < 64) { seen[ns++] = key; std::fprintf(stderr, "[soft] textura nueva: formato=%u %ux%u tiled=%u endian=%u swz=%03X\n", t.format, t.w, t.h, t.tiled, t.endian, t.swz); }
      }
      cat_done:;
    }
    t.magFilter = (c[3] >> 19) & 3;
    // 22AN: mips empaquetadas (dword 5 bit 11). Si la dimension menor es <= 16 texels, el nivel base ya esta dentro del tile
    // empaquetado de 32x32 bloques, desplazado 16 texels: hacia abajo si es mas ancha que alta, a la derecha si no (como Xenia).
    // Sin esto, las barras de los deslizadores de la creacion de personaje (DXT3 1024x16) salian transparentes.
    t.mipAddr = c[5] & 0xFFFFF000u; t.mipMax = (c[4] >> 6) & 15; t.packedMips = (c[5] >> 11) & 1;
    t.packX = t.packY = 0;
    if (((c[5] >> 11) & 1) && t.tiled && std::min(t.w, t.h) <= 16)
    {
        auto lg = [](uint32_t v) { uint32_t l = 0; while ((1u << l) < v) l++; return l; };
        if (lg(t.w) > lg(t.h)) t.packY = 16; else t.packX = 16;
    }
    return t.base != 0;
}

// Decodifica el bloque de color de DXT (4 colores o 3+transparente) en 16 texels RGBA.
void DecodeColorBlock(const uint8_t* b, bool dxt1, float out[16][4])
{
    uint16_t c0 = b[0] | (b[1] << 8), c1 = b[2] | (b[3] << 8);
    float col[4][4];
    auto to = [](uint16_t c, float* o) { o[0] = ((c >> 11) & 31) / 31.0f; o[1] = ((c >> 5) & 63) / 63.0f; o[2] = (c & 31) / 31.0f; o[3] = 1; };
    to(c0, col[0]); to(c1, col[1]);
    if (!dxt1 || c0 > c1)
        for (int i = 0; i < 3; i++) { col[2][i] = (2 * col[0][i] + col[1][i]) / 3; col[3][i] = (col[0][i] + 2 * col[1][i]) / 3; }
    else
        for (int i = 0; i < 3; i++) { col[2][i] = (col[0][i] + col[1][i]) / 2; col[3][i] = 0; }
    col[2][3] = 1; col[3][3] = (!dxt1 || c0 > c1) ? 1.0f : 0.0f;
    uint32_t bits = b[4] | (b[5] << 8) | (b[6] << 16) | ((uint32_t)b[7] << 24);
    for (int i = 0; i < 16; i++) std::memcpy(out[i], col[(bits >> (2 * i)) & 3], 16);
}

// ---- 29HA: texturas DXT tal cual (la GPU de la Switch las lee comprimidas) ---------------------------------------------------------
// Los bloques de la Xbox, con el cambio de orden de bytes de la constante, son bloques BC1/2/3/4/5 normales: solo hay que sacarlos
// del orden en tiles. Los niveles de detalle salen de la memoria del juego con la disposicion de la Xenos (como Xenia): cada nivel
// redondeado a tiles de 32x32 bloques a partir de mipAddr y, cuando la dimension menor baja de 16 texels, todos los que quedan
// empaquetados en un solo tile con desplazamientos fijos.
inline uint32_t Log2Ceil(uint32_t v) { uint32_t l = 0; while ((1u << l) < v) l++; return l; }
inline bool DxtFmt(uint32_t f) { return f == 18 || f == 19 || f == 20 || f == 49 || f == 59; }
inline uint32_t DxtBpb(uint32_t f) { return (f == 18 || f == 59) ? 8 : 16; }
// desplazamiento (en texels) del nivel "mip" dentro del tile empaquetado; false si ese nivel no esta empaquetado
bool PackedMipOffset(uint32_t w, uint32_t h, uint32_t mip, uint32_t& x, uint32_t& y)
{
    const uint32_t lw = Log2Ceil(w), lh = Log2Ceil(h), ls = std::min(lw, lh);
    if (ls > 4 + mip) { x = y = 0; return false; }
    const uint32_t base = ls > 4 ? ls - 4 : 0, pm = mip - base;
    if (pm < 3) { if (lw > lh) { x = 0; y = 16 >> pm; } else { x = 16 >> pm; y = 0; } }
    else if (lw > lh) { x = (1u << (lw - base)) >> (pm - 2); y = 0; }
    else { x = 0; y = (1u << (lh - base)) >> (pm - 2); }
    return true;
}
// Bloques de un nivel en orden lineal (filas de bloques seguidas). Niveles > 0 solo en texturas de potencia de 2 en tiles.
bool DxtLevel(const Tex& t, uint32_t level, std::vector<uint8_t>& out, uint32_t& lw, uint32_t& lh)
{
    const uint32_t f = t.format, bpb = DxtBpb(f), bppl = bpb == 8 ? 3 : 4;
    lw = std::max(1u, t.w >> level); lh = std::max(1u, t.h >> level);
    const uint32_t bw = (lw + 3) / 4, bh = (lh + 3) / 4;
    uint32_t addr, pitch, ox = 0, oy = 0;
    if (level == 0) { addr = Phys(t.base); pitch = t.pitchTexels ? t.pitchTexels / 4 : bw; ox = t.packX / 4; oy = t.packY / 4; }
    else
    {
        if (!t.tiled || !t.mipAddr || t.packX || t.packY || (t.w & (t.w - 1)) || (t.h & (t.h - 1))) return false;
        addr = Phys(t.mipAddr);
        uint32_t L = 1;
        for (;; L++)
        {
            uint32_t px, py; const bool packed = t.packedMips && PackedMipOffset(t.w, t.h, L, px, py);
            const uint32_t kw = std::max(1u, t.w >> L), kh = std::max(1u, t.h >> L), kbw = (kw + 3) / 4, kbh = (kh + 3) / 4;
            if (packed)
            {   // este nivel y todos los menores comparten el tile; el ancho del tile es el del primer nivel empaquetado
                pitch = (kbw + 31) & ~31u;
                PackedMipOffset(t.w, t.h, level, px, py); ox = px / 4; oy = py / 4;
                break;
            }
            if (L == level) { pitch = kbw; break; }
            addr += ((kbw + 31) & ~31u) * ((kbh + 31) & ~31u) * bpb;
        }
    }
    out.resize((size_t)bw * bh * bpb);
    uint8_t* d = out.data();
    // 30BI: camino rapido si existe toda la memoria de los cuadros que se tocan (dxt_orden.h). OBLIVION_DXTRAPIDO=0 lo quita; =2 compara.
    static const int rap = [] { const char* e = std::getenv("OBLIVION_DXTRAPIDO"); return e ? std::atoi(e) : 1; }();
    std::vector<uint8_t> cmp;
    if (rap)
    {
        const uint32_t tpr = ((pitch + 31) & ~31u) >> 5;
        bool hay = true; auto mira = [&](uint32_t a, uint32_t n) { for (uint32_t g = a >> 12; hay && g <= (a + n - 1) >> 12; g++) hay = GuestIsCommitted(g << 12); };
        if (t.tiled)
            for (uint32_t ty = oy >> 5; hay && ty <= (oy + bh - 1) >> 5; ty++)
            {   const uint32_t x0 = ox >> 5, x1 = (ox + bw - 1) >> 5; mira(addr + (x0 + ty * tpr) * 1024 * bpb, (x1 - x0 + 1) * 1024 * bpb); }
        else mira(addr + ((oy * pitch + ox) << bppl), (((bh - 1) * pitch + bw) << bppl));
        if (hay)
        {
            if (t.tiled) dxto::Tiled(g_base + addr, pitch, ox, oy, bw, bh, bpb, t.endian, d, [](uint32_t x, uint32_t y, uint32_t l) { return TiledOffset(x, y, 32, l); });
            else for (uint32_t by = 0; by < bh; by++) dxto::Fila(g_base + addr + (((by + oy) * pitch + ox) << bppl), d + (size_t)by * bw * bpb, (size_t)bw * bpb, t.endian);
            if (rap != 2) return true;
            cmp = out;
        }
    }
    struct Cmp { std::vector<uint8_t>&a, &b; ~Cmp() { if (a.empty()) return; static long n = 0, m = 0; n++; if (a != b) m++; if (n % 500 == 0 || (a != b && m < 20)) std::fprintf(stderr, "[dxt] %ld niveles comparados, %ld distintos\n", n, m); } } cmpFin{cmp, out};
    for (uint32_t by = 0; by < bh; by++)
        for (uint32_t bx = 0; bx < bw; bx++, d += bpb)
        {
            const uint32_t a = addr + (t.tiled ? TiledOffset(bx + ox, by + oy, pitch, bppl) : (((by + oy) * pitch + bx + ox) << bppl));
            if (!GuestIsCommitted(a)) return false;
            for (uint32_t k = 0; k < bpb / 4; k++) { const uint32_t v = Swap(Raw(a + 4 * k), t.endian); std::memcpy(d + 4 * k, &v, 4); }
        }
    return true;
}

// decodificador de un bloque BC (solo para comprobar los niveles: OBLIVION_MIPCHECK)
void BcDecode(uint32_t f, const uint8_t* b, float px[16][4]);
void BcAlpha(const uint8_t* q, float out[16])
{
    float a0 = q[0], a1 = q[1], al[8]; al[0] = a0; al[1] = a1;
    if (a0 > a1) for (int k = 1; k < 7; k++) al[k + 1] = ((7 - k) * a0 + k * a1) / 7;
    else { for (int k = 1; k < 5; k++) al[k + 1] = ((5 - k) * a0 + k * a1) / 5; al[6] = 0; al[7] = 255; }
    uint64_t bits = 0; for (int k = 0; k < 6; k++) bits |= (uint64_t)q[2 + k] << (8 * k);
    for (int k = 0; k < 16; k++) out[k] = al[(bits >> (3 * k)) & 7] / 255.0f;
}
void DecodeColorBlock(const uint8_t* b, bool dxt1, float out[16][4]);
void BcDecode(uint32_t f, const uint8_t* b, float px[16][4])
{
    float a[16];
    if (f == 18) { DecodeColorBlock(b, true, px); return; }
    if (f == 59) { BcAlpha(b, a); for (int k = 0; k < 16; k++) px[k][0] = px[k][1] = px[k][2] = px[k][3] = a[k]; return; }
    if (f == 49) { BcAlpha(b, a); float g[16]; BcAlpha(b + 8, g); for (int k = 0; k < 16; k++) { px[k][0] = a[k]; px[k][1] = g[k]; px[k][2] = 0; px[k][3] = 1; } return; }
    DecodeColorBlock(b + 8, false, px);
    if (f == 19) for (int k = 0; k < 16; k++) { uint8_t ab = b[k >> 1]; px[k][3] = ((k & 1) ? (ab >> 4) : (ab & 15)) / 15.0f; }
    else { BcAlpha(b, a); for (int k = 0; k < 16; k++) px[k][3] = a[k]; }
}
// error medio (0..255) entre el nivel L y el nivel L-1 reducido a la mitad; -1 si no se puede
// 29IC: con los dos niveles ya ordenados (el llamador los tiene: antes se volvian a sacar de la memoria aqui, ~2/3 del coste)
double MipCheckBuf(const Tex& t, const std::vector<uint8_t>& b0, uint32_t w0, uint32_t h0, const std::vector<uint8_t>& b1, uint32_t w1, uint32_t h1)
{
    if (w0 < 8 || h0 < 8) return -1;
    const uint32_t bpb = DxtBpb(t.format), bw0 = (w0 + 3) / 4, bw1 = (w1 + 3) / 4;
    auto texel = [&](const std::vector<uint8_t>& b, uint32_t bw, uint32_t x, uint32_t y, float* o)
    { float px[16][4]; BcDecode(t.format, b.data() + ((size_t)(y / 4) * bw + x / 4) * bpb, px); std::memcpy(o, px[(y & 3) * 4 + (x & 3)], 16); };
    double e = 0; uint32_t n = 0;
    for (uint32_t y = 0; y < h1; y += std::max(1u, h1 / 32))
        for (uint32_t x = 0; x < w1; x += std::max(1u, w1 / 32))
        {
            float m[4] = {0, 0, 0, 0}, q[4], v[4];
            for (int j = 0; j < 4; j++) { texel(b0, bw0, 2 * x + (j & 1), 2 * y + (j >> 1), q); for (int c = 0; c < 4; c++) m[c] += q[c] / 4; }
            texel(b1, bw1, x, y, v);
            for (int c = 0; c < 3; c++) e += std::fabs(v[c] - m[c]) * 255; n += 3;
        }
    return n ? e / n : -1;
}
// 30GS: el mismo resultado que MipCheckBuf (solo se comparan rojo, verde y azul): un bloque no se vuelve a descodificar para cada texel
// seguido, ni se saca el alfa que no se usa. Con kParte, solo una de cada 8 muestras.
template <bool kParte>
static double MipCheckErr(const Tex& t, const std::vector<uint8_t>& b0, uint32_t w0, uint32_t h0, const std::vector<uint8_t>& b1, uint32_t w1, uint32_t h1)
{
    if (w0 < 8 || h0 < 8) return -1;
    const uint32_t f = t.format, bpb = DxtBpb(f), bw0 = (w0 + 3) / 4, bw1 = (w1 + 3) / 4;
    const bool color = f == 18 || f == 19 || f == 20;
    struct Blq { const uint8_t* p = nullptr; float px[16][4]; } c0, c1;
    auto texel = [&](Blq& c, const std::vector<uint8_t>& b, uint32_t bw, uint32_t x, uint32_t y) -> const float*
    {
        const uint8_t* p = b.data() + ((size_t)(y / 4) * bw + x / 4) * bpb;
        if (p != c.p) { c.p = p; if (color) DecodeColorBlock(p + (f == 18 ? 0 : 8), f == 18, c.px); else BcDecode(f, p, c.px); }
        return c.px[(y & 3) * 4 + (x & 3)];
    };
    double e = 0; uint32_t n = 0;
    auto muestra = [&](uint32_t x, uint32_t y)
    {
        float m[3] = {0, 0, 0};
        for (int j = 0; j < 4; j++) { const float* q = texel(c0, b0, bw0, 2 * x + (j & 1), 2 * y + (j >> 1)); for (int c = 0; c < 3; c++) m[c] += q[c] / 4; }
        const float* v = texel(c1, b1, bw1, x, y);
        for (int c = 0; c < 3; c++) e += std::fabs(v[c] - m[c]) * 255; n += 3;
    };
    const uint32_t sx = std::max(1u, w1 / 32), sy = std::max(1u, h1 / 32);
    if (!kParte)
        for (uint32_t y = 0; y < h1; y += sy) for (uint32_t x = 0; x < w1; x += sx) muestra(x, y);
    else
    {   // uno de cada 8 puntos seguidos de la rejilla de la completa, elegido por dispersion: por todo el nivel y sin paso fijo (un
        // ajedrezado no puede entrar en fase). Solo puntos de la completa: estima el mismo numero que ella (moviendose dentro del
        // bloque salian veredictos distintos).
        const uint32_t nx = (w1 + sx - 1) / sx; uint32_t k = 0;
        for (uint32_t y = 0; y < h1; y += sy)
            for (uint32_t i = 0; i < nx; i++, k++) if ((k & 7) == ((k >> 3) * 2654435761u) >> 29) muestra(i * sx, y);
    }
    return n ? e / n : -1;
}
// 30GS: el veredicto solo es "error > 40". Primero 1/8 de las muestras; si sale claramente bueno o claramente malo, vale; si no, la
// completa. Margenes elegidos en pruebas y con los niveles reales (OBLIVION_MIPRAPIDO=2).
constexpr double kMipBajo = 15, kMipAlto = 75;
constexpr uint32_t kMipMin = 512;   // con menos muestras que estas, directamente la completa
long g_mipCortas = 0;   // niveles decididos con 1/8 (para [texdes])
static double MipCheckCorto(const Tex& t, const std::vector<uint8_t>& b0, uint32_t w0, uint32_t h0, const std::vector<uint8_t>& b1, uint32_t w1, uint32_t h1)
{
    if (w0 < 8 || h0 < 8) return -1;
    const uint32_t sx = std::max(1u, w1 / 32), sy = std::max(1u, h1 / 32);
    if (((w1 + sx - 1) / sx) * ((h1 + sy - 1) / sy) >= kMipMin)
    {
        const double r = MipCheckErr<true>(t, b0, w0, h0, b1, w1, h1);
        if (r < kMipBajo || r > kMipAlto) { g_mipCortas++; return r; }
    }
    return MipCheckErr<false>(t, b0, w0, h0, b1, w1, h1);
}
// OBLIVION_MIPRAPIDO: 3 = con 1/8 primero (de serie), 1 = todas las muestras, 0 = la de antes, 2 = compara todo (lento; ademas
// estropea los niveles reales a proposito para ver que los dos deciden igual).
static void MipCompara(const Tex& t, const std::vector<uint8_t>& b0, uint32_t w0, uint32_t h0, const std::vector<uint8_t>& b1, uint32_t w1, uint32_t h1)
{
    static long n[2] = {}, dist[2] = {}, ent[2] = {}, malos = 0, antesDist = 0, k = 0; static double minCortoMalo = 1e9, maxCortoBueno = 0, maxBueno = 0, minMalo = 1e9, tCompleta = 0, tCorta = 0; static std::vector<uint8_t> previo;
    auto uno = [&](const std::vector<uint8_t>& b, int q)
    {
        const double a = MipCheckErr<false>(t, b0, w0, h0, b, w1, h1); if (a < 0) return;
        const long c0 = g_mipCortas; const double r = MipCheckCorto(t, b0, w0, h0, b, w1, h1);
        const uint32_t sx = std::max(1u, w1 / 32), sy = std::max(1u, h1 / 32);
        if (((w1 + sx - 1) / sx) * ((h1 + sy - 1) / sy) >= kMipMin)
        {   const double s = MipCheckErr<true>(t, b0, w0, h0, b, w1, h1); if (a > 40) minCortoMalo = std::min(minCortoMalo, s); else maxCortoBueno = std::max(maxCortoBueno, s); }
        n[q]++; ent[q] += g_mipCortas == c0; g_mipCortas = c0; if (a > 40) { malos++; minMalo = std::min(minMalo, a); } else maxBueno = std::max(maxBueno, a);
        if ((a > 40) != (r > 40) && dist[q]++ < 20) std::fprintf(stderr, "[miprapido] VEREDICTO DISTINTO (fmt %u %ux%u%s): completa %.2f, corta %.2f\n", t.format, w1, h1, q ? ", estropeado" : "", a, r);
    };
    antesDist += MipCheckBuf(t, b0, w0, h0, b1, w1, h1) != MipCheckErr<false>(t, b0, w0, h0, b1, w1, h1);
    uno(b1, 0);
    {   // tiempo de las dos sobre el nivel bueno (ya en cache: la de arriba lo ha recorrido entero)
        const long c0 = g_mipCortas; const auto a = std::chrono::steady_clock::now(); volatile double v = MipCheckErr<false>(t, b0, w0, h0, b1, w1, h1);
        const auto m_ = std::chrono::steady_clock::now(); v = MipCheckCorto(t, b0, w0, h0, b1, w1, h1); const auto z = std::chrono::steady_clock::now(); g_mipCortas = c0;
        tCompleta += std::chrono::duration<double, std::milli>(m_ - a).count(); tCorta += std::chrono::duration<double, std::milli>(z - m_).count();
    }
    const uint32_t bpb = DxtBpb(t.format), nb = (uint32_t)(b1.size() / bpb), bw = (w1 + 3) / 4; std::vector<uint8_t> m = b1;
    switch (k++ % 4)   // estropeado: desplazado, bloques en otro orden, ruido, otra textura
    {
    case 0: { const uint32_t d = (1 + k % 7) * (k & 4 ? bw : 1); for (uint32_t i = 0; i < nb; i++) std::memcpy(&m[(size_t)i * bpb], &b1[(size_t)((i + d) % nb) * bpb], bpb); } break;
    case 1: for (uint32_t i = 0; i < nb; i++) std::memcpy(&m[(size_t)i * bpb], &b1[(size_t)((i * 37ull + nb / 2) % nb) * bpb], bpb); break;
    case 2: { uint32_t x = (uint32_t)k * 2654435761u; for (auto& v : m) { x = x * 1103515245u + 12345u; v = (uint8_t)(x >> 16); } } break;
    default: if (!previo.empty()) for (size_t i = 0; i < m.size(); i++) m[i] = previo[i % previo.size()]; break;
    }
    uno(m, 1); previo = b1;
    if ((n[0] % 200) == 1)
        std::fprintf(stderr, "[miprapido] reales %ld (%ld a la completa), estropeados %ld (%ld a la completa): veredictos distintos %ld + %ld; %ld por encima de 40; completa: mayor bueno %.1f, menor malo %.1f; de 1/8: mayor bueno %.1f, menor malo %.1f; antes/ahora %ld distintos; niveles reales: completa %.1f ms, con 1/8 %.1f ms\n",
                     n[0], ent[0], n[1], ent[1], dist[0], dist[1], malos, maxBueno, minMalo, maxCortoBueno, minCortoMalo, antesDist, tCompleta, tCorta);
}
static double MipCheckNuevo(const Tex& t, const std::vector<uint8_t>& b0, uint32_t w0, uint32_t h0, const std::vector<uint8_t>& b1, uint32_t w1, uint32_t h1)
{
    static const int modo = [] { const char* e = std::getenv("OBLIVION_MIPRAPIDO"); return e ? std::atoi(e) : 3; }();
    if (modo == 0) return MipCheckBuf(t, b0, w0, h0, b1, w1, h1);
    if (modo == 1) return MipCheckErr<false>(t, b0, w0, h0, b1, w1, h1);
    if (modo == 2) { MipCompara(t, b0, w0, h0, b1, w1, h1); return MipCheckErr<false>(t, b0, w0, h0, b1, w1, h1); }
    return MipCheckCorto(t, b0, w0, h0, b1, w1, h1);
}
double MipCheck(const Tex& t, uint32_t L)
{
    std::vector<uint8_t> b0, b1; uint32_t w0, h0, w1, h1;
    if (!DxtLevel(t, L - 1, b0, w0, h0) || !DxtLevel(t, L, b1, w1, h1)) return -1;
    return MipCheckBuf(t, b0, w0, h0, b1, w1, h1);
}

struct BlkCache { uint64_t tag = ~0ull; float px[16][4]; };

// Devuelve los 16 texels (RGBA) del bloque DXT que contiene (x, y), o nullptr si la memoria no existe.
const float* DxtBlockPx(const Tex& t, int x, int y)
{
    uint32_t fmt = t.format, bx = x >> 2, by = y >> 2;
    // último bloque pedido por este hilo (los píxeles vecinos casi siempre caen en el mismo bloque)
    static thread_local struct { uint32_t gen, base, fmt, bx, by; const float* p; } last = {~0u, 0, 0, 0, 0, nullptr};
    if (last.p && last.gen == g_gen && last.base == t.base && last.fmt == fmt && last.bx == bx && last.by == by) return last.p;
    uint32_t pitchBlocks = t.pitchTexels / 4;
    if (!pitchBlocks) pitchBlocks = (t.w + 3) / 4;
    uint32_t bppl = (fmt == 18 || fmt == 59) ? 3 : 4;
    uint32_t off = t.tiled ? TiledOffset(bx + t.packX / 4, by + t.packY / 4, pitchBlocks, bppl) : ((by * pitchBlocks + bx) << bppl);
    uint32_t a = Phys(t.base) + off;
    if (!GuestIsCommitted(a)) return nullptr;
    static thread_local BlkCache bcache[512];
    uint64_t tag = ((uint64_t)(g_gen & 0xFFFF) << 48) | ((uint64_t)a << 8) | (fmt << 2) | t.endian;
    BlkCache& bc = bcache[((a >> 3) ^ (a >> 12)) & 511];
    if (bc.tag != tag)
    {
        uint8_t blk[16]; uint32_t n = (fmt == 18 || fmt == 59) ? 2 : 4;
        for (uint32_t k = 0; k < n; k++) { uint32_t d = Swap(Raw(a + 4 * k), t.endian); std::memcpy(blk + 4 * k, &d, 4); }
        if (fmt == 18) DecodeColorBlock(blk, true, bc.px);
        else if (fmt == 59)
        {   // DXT5A: un solo canal de 8 bits (bloque de alfa de DXT5), se replica en RGBA
            float a0 = blk[0], a1 = blk[1], al[8];
            al[0] = a0; al[1] = a1;
            if (a0 > a1) for (int k = 1; k < 7; k++) al[k + 1] = ((7 - k) * a0 + k * a1) / 7;
            else { for (int k = 1; k < 5; k++) al[k + 1] = ((5 - k) * a0 + k * a1) / 5; al[6] = 0; al[7] = 255; }
            uint64_t bits = 0; for (int k = 0; k < 6; k++) bits |= (uint64_t)blk[2 + k] << (8 * k);
            for (int k = 0; k < 16; k++) { float v = al[(bits >> (3 * k)) & 7] / 255.0f; bc.px[k][0] = bc.px[k][1] = bc.px[k][2] = bc.px[k][3] = v; }
        }
        else if (fmt == 49)
        {   // DXN (mapas de normales): dos bloques de 8 bytes tipo DXT5-alfa -> X en R, Y en G
            for (int ch = 0; ch < 2; ch++)
            {
                const uint8_t* q = blk + 8 * ch;
                float a0 = q[0], a1 = q[1], al[8];
                al[0] = a0; al[1] = a1;
                if (a0 > a1) for (int k = 1; k < 7; k++) al[k + 1] = ((7 - k) * a0 + k * a1) / 7;
                else { for (int k = 1; k < 5; k++) al[k + 1] = ((5 - k) * a0 + k * a1) / 5; al[6] = 0; al[7] = 255; }
                uint64_t bits = 0; for (int k = 0; k < 6; k++) bits |= (uint64_t)q[2 + k] << (8 * k);
                for (int k = 0; k < 16; k++) bc.px[k][ch] = al[(bits >> (3 * k)) & 7] / 255.0f;
            }
            for (int k = 0; k < 16; k++) { bc.px[k][2] = 0; bc.px[k][3] = 1; }
        }
        else
        {
            DecodeColorBlock(blk + 8, false, bc.px);
            if (fmt == 19)
            {
                for (int k = 0; k < 16; k++) { uint8_t ab = blk[((k >> 2) * 2) + ((k & 3) >> 1)]; bc.px[k][3] = ((k & 1) ? (ab >> 4) : (ab & 15)) / 15.0f; }
            }
            else
            {
                float a0 = blk[0], a1 = blk[1], al[8];
                al[0] = a0; al[1] = a1;
                if (a0 > a1) for (int k = 1; k < 7; k++) al[k + 1] = ((7 - k) * a0 + k * a1) / 7;
                else { for (int k = 1; k < 5; k++) al[k + 1] = ((5 - k) * a0 + k * a1) / 5; al[6] = 0; al[7] = 255; }
                uint64_t bits = 0; for (int k = 0; k < 6; k++) bits |= (uint64_t)blk[2 + k] << (8 * k);
                for (int k = 0; k < 16; k++) bc.px[k][3] = al[(bits >> (3 * k)) & 7] / 255.0f;
            }
        }
        bc.tag = tag;
    }
    last = {g_gen, t.base, fmt, bx, by, &bc.px[0][0]};
    return &bc.px[0][0];
}

V4 Texel(const Tex& t, int x, int y)
{
    V4 r{{0, 0, 0, 1}};
    uint32_t fmt = t.format;
    bool dxt = fmt == 18 || fmt == 19 || fmt == 20 || fmt == 49 || fmt == 59;
    if (dxt)
    {
        const float* b = DxtBlockPx(t, x, y);
        if (!b) return r;
        std::memcpy(r.v, b + 4 * ((y & 3) * 4 + (x & 3)), 16);
        return r;
    }
    uint32_t bpp = dxt ? (fmt == 18 ? 3 : 4) : (fmt == 38 ? 4 : fmt == 37 ? 3 : (fmt == 6 || fmt == 7 || fmt == 14 || fmt == 16 || fmt == 17 || fmt == 22 || fmt == 23 || fmt == 25 || fmt == 31 || fmt == 36 ? 2 : ((fmt == 26 || fmt == 29 || fmt == 32) ? 3 : (fmt == 2 || fmt == 8 || fmt == 9 ? 0 : 1))));
    uint32_t bx = dxt ? x >> 2 : x, by = dxt ? y >> 2 : y;
    uint32_t pitchBlocks = dxt ? t.pitchTexels / 4 : t.pitchTexels;
    if (!pitchBlocks) pitchBlocks = dxt ? (t.w + 3) / 4 : t.w;
    uint32_t off = t.tiled ? TiledOffset(bx + (dxt ? t.packX / 4 : t.packX), by + (dxt ? t.packY / 4 : t.packY), pitchBlocks, bpp) : ((by * pitchBlocks + bx) << bpp);
    uint32_t a = Phys(t.base) + off;
    if (!GuestIsCommitted(a)) return r;

    uint32_t v = Swap(Raw(a & ~3u), t.endian);
    if (bpp == 1) v = (v >> ((a & 2) * 8)) & 0xFFFF;
    else if (bpp == 0) v = (Raw(a & ~3u) >> (8 * (a & 3))) & 0xFF;
    if (fmt == 38 || fmt == 37)
    {   // 24BP: 32_32_32_32_FLOAT / 32_32_FLOAT (datos de la simulacion de ondas del agua, entre otros)
        for (int i = 0; i < (fmt == 38 ? 4 : 2); i++) { uint32_t w = Swap(Raw((a & ~3u) + 4 * i), t.endian); std::memcpy(&r.v[i], &w, 4); }
        if (fmt == 37) { r.v[2] = 0; r.v[3] = 1; }
        return r;
    }
    // 24CB: formatos de 16 bits que faltaban (la simulacion de ondas del agua los usa): 24 = 16 (un canal), 25 = 16_16,
    // 30 = 16_FLOAT, 31 = 16_16_FLOAT, y 32 = 16_16_16_16_FLOAT con medios flotantes de verdad (antes como enteros sin signo).
    static const bool kF16 = [] { const char* e = std::getenv("OBLIVION_TEXF16"); return !(e && std::atoi(e) == 0); }();
    if (kF16 && fmt == 32 && bpp == 3)
    {
        uint32_t w0 = v, w1 = Swap(Raw((a & ~3u) + 4), t.endian);
        r.v[0] = Half(w0 & 0xFFFF); r.v[1] = Half(w0 >> 16); r.v[2] = Half(w1 & 0xFFFF); r.v[3] = Half(w1 >> 16);
        return r;
    }
    if (kF16 && (fmt == 24 || fmt == 30)) { r.v[0] = fmt == 24 ? (v & 0xFFFF) / 65535.0f : Half(v & 0xFFFF); r.v[1] = r.v[2] = 0; r.v[3] = 1; return r; }
    if (kF16 && (fmt == 25 || fmt == 31))
    {
        if (fmt == 25) { r.v[0] = (v & 0xFFFF) / 65535.0f; r.v[1] = (v >> 16) / 65535.0f; } else { r.v[0] = Half(v & 0xFFFF); r.v[1] = Half(v >> 16); }
        r.v[2] = 0; r.v[3] = 1; return r;
    }
    if (bpp == 3 && (fmt == 26 || fmt == 29 || fmt == 32))
    {   // 16 bits por canal (las copias de la escena HDR): se leen y escriben como unorm16, ver SoftResolve
        uint32_t w0 = v, w1 = Swap(Raw((a & ~3u) + 4), t.endian);
        r.v[0] = (w0 & 0xFFFF) / 65535.0f; r.v[1] = (w0 >> 16) / 65535.0f; r.v[2] = (w1 & 0xFFFF) / 65535.0f; r.v[3] = (w1 >> 16) / 65535.0f;
        return r;
    }
    switch (fmt)
    {
        case 6: case 14: case 22: case 23:   // 8_8_8_8
            r.v[0] = (v & 255) / 255.0f; r.v[1] = ((v >> 8) & 255) / 255.0f; r.v[2] = ((v >> 16) & 255) / 255.0f; r.v[3] = (v >> 24) / 255.0f; break;
        case 36: { float f; std::memcpy(&f, &v, 4); r.v[0] = f; r.v[1] = r.v[2] = 0; r.v[3] = 1; break; }   // 32_FLOAT (mapa de sombras)
        case 2: case 8: case 9:  // 8
        { float g = (v & 255) / 255.0f; r.v[0] = r.v[1] = r.v[2] = g; r.v[3] = 1; break; }
        case 10:  // 8_8
            r.v[0] = (v & 255) / 255.0f; r.v[1] = ((v >> 8) & 255) / 255.0f; r.v[2] = 0; r.v[3] = 1; break;
        case 4:  // 5_6_5
            r.v[0] = (v & 31) / 31.0f; r.v[1] = ((v >> 5) & 63) / 63.0f; r.v[2] = ((v >> 11) & 31) / 31.0f; r.v[3] = 1; break;
        case 3:  // 1_5_5_5
            r.v[0] = (v & 31) / 31.0f; r.v[1] = ((v >> 5) & 31) / 31.0f; r.v[2] = ((v >> 10) & 31) / 31.0f; r.v[3] = (v >> 15) & 1; break;
        case 15: // 4_4_4_4
            r.v[0] = (v & 15) / 15.0f; r.v[1] = ((v >> 4) & 15) / 15.0f; r.v[2] = ((v >> 8) & 15) / 15.0f; r.v[3] = ((v >> 12) & 15) / 15.0f; break;
        default: WARN("formato de textura %u sin soportar\n", fmt); break;
    }
    return r;
}

int Wrap(int i, int n, uint32_t mode)
{
    if (mode == 0) { i %= n; if (i < 0) i += n; return i; }
    if (mode == 1) { int p = 2 * n; i %= p; if (i < 0) i += p; return i < n ? i : p - 1 - i; }
    return i < 0 ? 0 : (i >= n ? n - 1 : i);
}

V4 SampleTex(const uint32_t* regs, uint32_t idx, float u, float v)
{
    Tex t; V4 r{{0, 0, 0, 1}};
    if (!LoadTex(regs, idx, t)) { WARN("textura %u no valida (%08X)\n", idx, regs[0x4800 + 6 * idx]); return r; }
    float fx = u * t.w - 0.5f, fy = v * t.h - 0.5f;
    V4 out;
    if (t.magFilter == 0)
        out = Texel(t, Wrap((int)std::floor(fx + 0.5f), t.w, t.clampX), Wrap((int)std::floor(fy + 0.5f), t.h, t.clampY));
    else
    {
        int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy); float ax = fx - x0, ay = fy - y0;
        if ((t.format == 18 || t.format == 19 || t.format == 20 || t.format == 49 || t.format == 59) && x0 >= 0 && y0 >= 0 && x0 + 1 < (int)t.w && y0 + 1 < (int)t.h && (x0 & 3) != 3 && (y0 & 3) != 3)
        {
            const float* b = DxtBlockPx(t, x0, y0);   // los 4 texels están en el mismo bloque
            if (b)
            {
                const float* q00 = b + 4 * ((y0 & 3) * 4 + (x0 & 3));
                for (int i = 0; i < 4; i++)
                    out.v[i] = (q00[i] * (1 - ax) + q00[4 + i] * ax) * (1 - ay) + (q00[16 + i] * (1 - ax) + q00[20 + i] * ax) * ay;
                goto swz_done;
            }
        }
        V4 p00 = Texel(t, Wrap(x0, t.w, t.clampX), Wrap(y0, t.h, t.clampY)), p10 = Texel(t, Wrap(x0 + 1, t.w, t.clampX), Wrap(y0, t.h, t.clampY));
        V4 p01 = Texel(t, Wrap(x0, t.w, t.clampX), Wrap(y0 + 1, t.h, t.clampY)), p11 = Texel(t, Wrap(x0 + 1, t.w, t.clampX), Wrap(y0 + 1, t.h, t.clampY));
        for (int i = 0; i < 4; i++)
            out.v[i] = (p00.v[i] * (1 - ax) + p10.v[i] * ax) * (1 - ay) + (p01.v[i] * (1 - ax) + p11.v[i] * ax) * ay;
    }
    swz_done:
    // swizzle de la "fetch constant"
    for (int k = 0; k < 4; k++)
    {
        uint32_t s = (t.swz >> (3 * k)) & 7;
        r.v[k] = s < 4 ? out.v[s] : (s == 4 ? 0.0f : 1.0f);
    }
    return r;
}

// ---- Intérprete de microcódigo ----------------------------------------------------------------
struct Exec
{
    V4 r[128];
    V4 out[64];
    const uint32_t* regs = nullptr;
    const uint32_t* cst = nullptr;   // constantes float (regs+0x4000 vértices, regs+0x4400 píxeles)
    uint32_t boolc[8] = {};
    bool pred = false, kill = false, vertex = true;
    int a0 = 0;
    uint32_t lastConst = 0, lastStride = 0;
    float prevS = 0;
};

inline float MulX(float a, float b) { return (a == 0.0f || b == 0.0f) ? 0.0f : a * b; }

V4 GetSrc(Exec& E, int n, uint32_t w0, uint32_t w1, uint32_t w2)
{
    bool temp = n == 1 ? (w2 >> 31) & 1 : (n == 2 ? (w2 >> 30) & 1 : (w2 >> 29) & 1);
    uint32_t reg = n == 1 ? (w2 >> 16) & 0xFF : (n == 2 ? (w2 >> 8) & 0xFF : w2 & 0xFF);
    uint32_t swz = n == 1 ? (w1 >> 16) & 0xFF : (n == 2 ? (w1 >> 8) & 0xFF : w1 & 0xFF);
    bool neg = n == 1 ? (w1 >> 26) & 1 : (n == 2 ? (w1 >> 25) & 1 : (w1 >> 24) & 1);
    V4 s;
    bool absv = false;
    if (temp) { s = E.r[reg & 0x7F]; absv = (reg >> 7) & 1; }
    else
    {
        uint32_t ci = reg;
        // 24BT: bit relativo por constante (1.a constante de la instruccion = bit 31, 2.a = bit 30), como en el traductor GL (24BM).
        // El interprete por CPU (dibujos que no caben en el anillo de la GPU) seguia con el fallo: plantas estiradas a ratos.
        static const bool kSlotRel = [] { const char* e = std::getenv("OBLIVION_CONSTREL"); return !(e && std::atoi(e) == 0); }();
        int slot = 0;
        for (int k = 1; k < n; k++) { bool tk = k == 1 ? (w2 >> 31) & 1 : (w2 >> 30) & 1; if (!tk) slot++; }
        bool rel = kSlotRel ? ((w1 >> (slot == 0 ? 31 : 30)) & 1) : ((w1 >> 31) & 1);
        static const bool kRelReg = [] { const char* e = std::getenv("OBLIVION_CONSTRELREG"); return !(e && std::atoi(e) == 0); }();
        if (rel && kRelReg && !((w1 >> 29) & 1)) rel = false;   // 24BV: relativa a aL (sin bucles: 0), no a a0
        if (rel && n != 0) ci += E.a0;
        ci &= 255;
        for (int i = 0; i < 4; i++) s.v[i] = F(E.cst[4 * ci + i]);
        absv = (w0 >> 7) & 1;
    }
    V4 o;
    for (int i = 0; i < 4; i++) { float x = s.v[(((swz >> (2 * i)) & 3) + i) & 3]; if (absv) x = std::fabs(x); o.v[i] = neg ? -x : x; }
    return o;
}

void Write(Exec& E, bool exp, uint32_t dest, uint32_t mask, const V4& v, bool clamp)
{
    V4& d = exp ? E.out[dest & 63] : E.r[dest & 127];
    for (int i = 0; i < 4; i++) if ((mask >> i) & 1) d.v[i] = clamp ? Sat(v.v[i]) : v.v[i];
}

static const bool kSetZero = [] { const char* e = std::getenv("OBLIVION_SETZERO"); return !(e && std::atoi(e) == 0); }();
void Alu(Exec& E, uint32_t w0, uint32_t w1, uint32_t w2)
{
    bool isPred = (w1 >> 28) & 1, predCond = (w1 >> 27) & 1;
    if (isPred && E.pred != predCond) return;
    uint32_t vop = (w2 >> 24) & 0x1F, sop = w0 >> 26;
    uint32_t vdest = w0 & 0x3F, sdest = (w0 >> 8) & 0x3F, vmask = (w0 >> 16) & 0xF, smask = (w0 >> 20) & 15;
    bool exp = (w0 >> 15) & 1, vclamp = (w0 >> 24) & 1, sclamp = (w0 >> 25) & 1;
    // en exportaciones, un escalar con destino 0 junto a un vectorial con destino distinto escribe en el registro del vectorial
    // (el shader de texto copia el alfa del color al componente w de la interpolante 1 asi)
    if (exp && sdest == 0 && vdest != 0 && vdest < 16) sdest = vdest;
    bool needB = !(vop == 8 || vop == 9 || vop == 10 || vop == 19 || vop == 29);
    bool needC = sop != 50 || vop == 11 || vop == 12 || vop == 13 || vop == 14 || vop == 17;
    V4 a = GetSrc(E, 1, w0, w1, w2), b{{0, 0, 0, 0}}, c{{0, 0, 0, 0}};
    if (needB) b = GetSrc(E, 2, w0, w1, w2);
    if (needC) c = GetSrc(E, 3, w0, w1, w2);
    V4 r{{0, 0, 0, 0}};
    auto each = [&](auto f) { for (int i = 0; i < 4; i++) r.v[i] = f(i); };
    bool wrote = true;
    switch (vop)
    {
        case 0: each([&](int i) { return a.v[i] + b.v[i]; }); break;
        case 1: each([&](int i) { return MulX(a.v[i], b.v[i]); }); break;
        case 2: each([&](int i) { return a.v[i] >= b.v[i] ? a.v[i] : b.v[i]; }); break;
        case 3: each([&](int i) { return a.v[i] < b.v[i] ? a.v[i] : b.v[i]; }); break;
        case 4: each([&](int i) { return a.v[i] == b.v[i] ? 1.0f : 0.0f; }); break;
        case 5: each([&](int i) { return a.v[i] > b.v[i] ? 1.0f : 0.0f; }); break;
        case 6: each([&](int i) { return a.v[i] >= b.v[i] ? 1.0f : 0.0f; }); break;
        case 7: each([&](int i) { return a.v[i] != b.v[i] ? 1.0f : 0.0f; }); break;
        case 8: each([&](int i) { return a.v[i] - std::floor(a.v[i]); }); break;
        case 9: each([&](int i) { return std::trunc(a.v[i]); }); break;
        case 10: each([&](int i) { return std::floor(a.v[i]); }); break;
        case 11: each([&](int i) { return MulX(a.v[i], b.v[i]) + c.v[i]; }); break;
        case 12: each([&](int i) { return a.v[i] == 0.0f ? b.v[i] : c.v[i]; }); break;
        case 13: each([&](int i) { return a.v[i] >= 0.0f ? b.v[i] : c.v[i]; }); break;
        case 14: each([&](int i) { return a.v[i] > 0.0f ? b.v[i] : c.v[i]; }); break;
        case 15: { float d = MulX(a.v[0], b.v[0]) + MulX(a.v[1], b.v[1]) + MulX(a.v[2], b.v[2]) + MulX(a.v[3], b.v[3]); each([&](int) { return d; }); break; }
        case 16: { float d = MulX(a.v[0], b.v[0]) + MulX(a.v[1], b.v[1]) + MulX(a.v[2], b.v[2]); each([&](int) { return d; }); break; }
        case 17: { float d = MulX(a.v[0], b.v[0]) + MulX(a.v[1], b.v[1]) + c.v[0]; each([&](int) { return d; }); break; }
        case 19: { float m = std::max(std::max(a.v[0], a.v[1]), std::max(a.v[2], a.v[3])); each([&](int) { return m; }); break; }
        case 20: case 21: case 22: case 23:   // PRED_SET*_PUSH
        {
            bool p = vop == 20 ? (a.v[3] == 0.0f && b.v[3] == 0.0f) : vop == 21 ? (a.v[3] == 0.0f && b.v[3] != 0.0f) :
                     vop == 22 ? (a.v[3] == 0.0f && b.v[3] > 0.0f) : (a.v[3] == 0.0f && b.v[3] >= 0.0f);
            E.pred = p;
            each([&](int) { return p ? 0.0f : a.v[0] + 1.0f; });
            break;
        }
        case 24: case 25: case 26: case 27:   // KILL*
        {
            for (int i = 0; i < 4; i++)
            {
                bool k = vop == 24 ? a.v[i] == b.v[i] : vop == 25 ? a.v[i] > b.v[i] : vop == 26 ? a.v[i] >= b.v[i] : a.v[i] != b.v[i];
                if (k) E.kill = true;
                r.v[i] = k ? 1.0f : 0.0f;
            }
            break;
        }
        case 28: r.v[0] = 1; r.v[1] = MulX(a.v[1], b.v[1]); r.v[2] = a.v[2]; r.v[3] = b.v[3]; break;
        case 29: { E.a0 = (int)std::max(-256.0f, std::min(255.0f, std::floor(a.v[3] + 0.5f))); wrote = false; break; }
        default: WARN("operacion vectorial %u sin soportar\n", vop); wrote = false; break;
    }
    // 24CD (Xenia ucode.h, AluInstruction): en exportaciones ambas operaciones escriben en vector_dest y la mascara cambia:
    // solo vectorial -> resultado vectorial; solo escalar -> escalar; ambas -> constante 1; ninguna con scalar_dest_rel -> 0.
    static const bool kExpMask = [] { const char* e = std::getenv("OBLIVION_EXPMASK"); return !(e && std::atoi(e) == 0); }();
    uint32_t one = 0, zero = 0;
    if (exp && kExpMask) { sdest = vdest; one = vmask & smask; zero = ((w0 >> 14) & 1) ? (~(vmask | smask) & 15) : 0; uint32_t vm = vmask & ~smask; smask &= ~vmask; vmask = vm; }
    if (wrote) Write(E, exp, vdest, vmask, r, vclamp);
    // parte escalar (solo algunas operaciones; el operando es el componente 3 de src3 y el 0 para la segunda)
    if (sop != 50)
    {
        static const bool kZ = [] { const char* e = std::getenv("OBLIVION_SCALARB"); return !(e && std::atoi(e) == 0); }();
        const bool v3 = vop == 11 || vop == 12 || vop == 13 || vop == 14 || vop == 17;   // 24BZ: `b` escalar = z con vectorial de 3 operandos
        float x = c.v[3], y = (kZ && v3) ? c.v[2] : c.v[0], s = 0; bool ok = true;
        float sb = 0;
        if (sop >= 42 && sop <= 47)
        {   // MULsC/ADDsC/SUBsC (comprobado contra la logica de XenosRecomp, solo como referencia de formato):
            // operando 1 = constante c[src3] con el componente ((swz>>6)+3)&3 (siempre constante, aunque el bit "temporal" diga otra cosa);
            // operando 2 = REGISTRO TEMPORAL r[(sop&1) | (bit29 de w2 <<1) | (swz & 0x3C)], componente swz&3. Ambos con el signo de src3.
            uint32_t swz3 = w1 & 0xFF, ci = w2 & 0xFF;
            {   // 24BV: igual que en el traductor GL
                static const bool kRelReg2 = [] { const char* e = std::getenv("OBLIVION_CONSTRELREG"); return !(e && std::atoi(e) == 0); }();
                bool t1 = (w2 >> 31) & 1, t2 = (w2 >> 30) & 1;
                bool relc = kRelReg2 ? (((w1 >> ((t1 && t2) ? 31 : 30)) & 1) && ((w1 >> 29) & 1)) : ((w1 >> 31) & 1);
                if (relc) ci += E.a0;
            }
            ci &= 255;
            float cx = F(E.cst[4 * ci + (((swz3 >> 6) + 3) & 3)]);
            if ((w0 >> 7) & 1) cx = std::fabs(cx);
            float rb = E.r[((sop & 1) | (((w2 >> 29) & 1) << 1) | (swz3 & 0x3C)) & 127].v[swz3 & 3];
            if ((w1 >> 24) & 1) { cx = -cx; rb = -rb; }
            x = cx; sb = rb;
        }
        switch (sop)
        {
            case 0: s = x + y; break;
            case 2: s = MulX(x, y); break;
            case 5: s = x >= y ? x : y; break;
            case 6: s = x < y ? x : y; break;
            // 24BZ: SETEs/SETGTs/SETGTEs/SETNEs son de UN operando y comparan con 0 (Xenia ucode.h). Antes se comparaba con y
            // (otro componente del mismo registro): la hierba (correcciones de redondeo del indice de mata) salia aplastada.
            case 7: s = (kSetZero ? x == 0.0f : x == y) ? 1.0f : 0.0f; break;
            case 8: s = (kSetZero ? x > 0.0f : x > y) ? 1.0f : 0.0f; break;
            case 9: s = (kSetZero ? x >= 0.0f : x >= y) ? 1.0f : 0.0f; break;
            case 10: s = (kSetZero ? x != 0.0f : x != y) ? 1.0f : 0.0f; break;
            case 11: s = x - std::floor(x); break;
            case 12: s = std::trunc(x); break;
            case 13: s = std::floor(x); break;
            case 14: s = std::exp2(x); break;
            case 15: case 16: s = std::log2(x); break;
            case 17: case 18: case 19: s = 1.0f / x; break;
            case 20: case 21: case 22: s = 1.0f / std::sqrt(x); break;
            case 23: case 24:   // MAXAs / MAXAsf: fija el registro de direccion a0 (huesos del esqueleto)
            {
                float f = sop == 23 ? std::floor(x + 0.5f) : std::floor(x);
                E.a0 = (int)std::max(-256.0f, std::min(255.0f, f));
                s = x >= y ? x : y;
                break;
            }
            case 25: s = x - y; break;
            // MULsC/ADDsC/SUBsC: primer operando = componente de src3 (constante); segundo = el registro destino actual
            // (la instruccion actualiza "en el sitio": contadores de bucle r1.x += c255.x, etc.)
            case 42: case 43: s = x * sb; break;
            case 44: case 45: s = x + sb; break;
            case 46: case 47: s = x - sb; break;
            case 40: s = std::sqrt(x); break;
            case 48: s = std::sin(x); break;
            case 49: s = std::cos(x); break;
            case 1: s = x + E.prevS; break;                    // ADDs_PREV
            case 3: case 4: s = x * E.prevS; break;            // MULs_PREV / MULs_PREV2
            case 26: s = x - E.prevS; break;                   // SUBs_PREV
            case 27: E.pred = x == 0.0f; s = E.pred ? 0.0f : 1.0f; break;      // SETp_EQ
            case 28: E.pred = x != 0.0f; s = E.pred ? 0.0f : 1.0f; break;      // SETp_NE
            case 29: E.pred = x > 0.0f; s = E.pred ? 0.0f : 1.0f; break;       // SETp_GT
            case 30: E.pred = x >= 0.0f; s = E.pred ? 0.0f : 1.0f; break;      // SETp_GE
            case 31: E.pred = x == 1.0f; s = E.pred ? 0.0f : (x == 0.0f ? 1.0f : x); break;      // SETp_INV
            case 32: { float v = x - 1.0f; E.pred = v <= 0.0f; s = E.pred ? 0.0f : v; break; }   // SETp_POP
            case 33: E.pred = false; s = 3.4e38f; break;                       // SETp_CLR
            case 34: E.pred = x == 0.0f; s = E.pred ? 0.0f : x; break;         // SETp_RSTR
            default: ok = false; if (smask) WARN("operacion escalar %u sin soportar\n", sop); break;
        }
        if (ok && smask)
        {
            V4 rr{{s, s, s, s}};
            Write(E, exp, sdest, smask, rr, sclamp);
        }
        E.prevS = s;
    }
    else if (kExpMask && smask) { V4 rr{{E.prevS, E.prevS, E.prevS, E.prevS}}; Write(E, exp, sdest, smask, rr, sclamp); }   // retain_prev
    if (one) { V4 k1{{1, 1, 1, 1}}; Write(E, exp, vdest, one, k1, false); }
    if (zero) { V4 k0{{0, 0, 0, 0}}; Write(E, exp, vdest, zero, k0, false); }
}

V4 ApplyDstSwz(Exec& E, uint32_t dst, uint32_t swz, const V4& in)
{
    V4& d = E.r[dst & 127];
    for (int k = 0; k < 4; k++)
    {
        uint32_t s = (swz >> (3 * k)) & 7;
        if (s < 4) d.v[k] = in.v[s]; else if (s == 4) d.v[k] = 0.0f; else if (s == 5) d.v[k] = 1.0f;
    }
    return d;
}

bool g_quadFix = false;   // el buffer de vertices del rectángulo de post-proceso llega vacío: se usa un rectángulo estándar
int g_vdiag = 0;
void VFetch(Exec& E, uint32_t w0, uint32_t w1, uint32_t w2)
{
    uint32_t dst = (w0 >> 12) & 0x3F, src = (w0 >> 5) & 0x3F, ci = (w0 >> 20) & 0x1F, sel = (w0 >> 25) & 3;
    uint32_t fmt = (w1 >> 16) & 0x3F, swz = w1 & 0xFFF;
    // 24BZ (Xenia ucode.h VertexFetchInstruction): bit 12 = con signo, bit 13 = entero (0 = normalizado), bit 15 = indice
    // redondeado, bits 24-29 = ajuste de exponente (con signo). Antes signo/entero iban al reves y no habia redondeo ni ajuste:
    // la hierba (valores normalizados con signo) salia estirada/aplastada. OBLIVION_VFETCHFIX=0 vuelve atras.
    static const bool kFix = [] { const char* e = std::getenv("OBLIVION_VFETCHFIX"); return !(e && std::atoi(e) == 0); }();
    bool mini = (w1 >> 30) & 1, integer = kFix ? (w1 >> 13) & 1 : (w1 >> 12) & 1, sgn = kFix ? (w1 >> 12) & 1 : (w1 >> 13) & 1;
    int expAdj = kFix ? ((int)((w1 >> 24) & 63) ^ 32) - 32 : 0;
    int32_t off = (int32_t)((w2 >> 8) & 0x7FFFFF); if (off & 0x400000) off -= 0x800000;
    if (!mini) { E.lastConst = ci * 3 + sel; E.lastStride = w2 & 0xFF; }
    const uint32_t* fc = E.regs + 0x4800 + 2 * E.lastConst;
    static const bool kSrcComp = [] { const char* e = std::getenv("OBLIVION_VFETCHCOMP"); return !(e && std::atoi(e) == 0); }();
    float fidx = E.r[src & 127].v[kSrcComp ? (w0 >> 30) & 3 : 0];   // 24CA: componente del indice (bits 30-31 de w0)
    uint32_t idx = kFix ? (uint32_t)(int32_t)std::floor(((w1 >> 15) & 1) ? fidx + 0.5f : fidx) : (uint32_t)std::lrintf(fidx);
    uint32_t addr = Phys(fc[0] & ~3u) + (idx * E.lastStride + (uint32_t)off) * 4;
    uint32_t endian = fc[1] & 3;
    V4 in{{0, 0, 0, 1}};
    auto rd0 = [&](uint32_t i) { return Swap(Raw(addr + 4 * i), endian); };
    uint32_t qf = 0;   // 1: posición, 2: textura del rectángulo estándar
    if (g_quadFix && (fmt == 57 || fmt == 37)) qf = fmt == 57 ? 1 : 2;
    auto rd = [&](uint32_t i) -> uint32_t
    {
        if (!qf) return rd0(i);
        static const float P[4][2] = {{-1, 1}, {1, 1}, {1, -1}, {-1, -1}}, T[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        float v = i < 2 ? (qf == 1 ? P[idx & 3][i] : T[idx & 3][i]) : 0.0f;
        uint32_t u; std::memcpy(&u, &v, 4); return u;
    };
    if (g_vdiag > 0)
    {
        g_vdiag--;
        std::fprintf(stderr, "[soft]   vfetch idx=%u fmt=%u const=%u fc0=%08X fc1=%08X stride=%u off=%d addr=%08X datos(sin swap): %08X %08X %08X %08X | con swap: %08X %08X %08X %08X\n",
                     idx, fmt, E.lastConst, fc[0], fc[1], E.lastStride, off, addr,
                     Raw(addr), Raw(addr + 4), Raw(addr + 8), Raw(addr + 12), rd(0), rd(1), rd(2), rd(3));
    }
    switch (fmt)
    {
        case 38: for (int i = 0; i < 4; i++) in.v[i] = F(rd(i)); break;
        case 57: for (int i = 0; i < 3; i++) in.v[i] = F(rd(i)); break;
        case 37: for (int i = 0; i < 2; i++) in.v[i] = F(rd(i)); break;
        case 36: in.v[0] = F(rd(0)); break;
        case 6:
        {
            uint32_t v = rd(0);
            for (int i = 0; i < 4; i++)
            {
                uint32_t b = (v >> (8 * i)) & 255;
                in.v[i] = integer ? (sgn ? (float)(int8_t)b : (float)b) : (sgn ? std::max(-1.0f, (int8_t)b / 127.0f) : b / 255.0f);
            }
            break;
        }
        case 25: case 26:
        {
            int n = fmt == 25 ? 2 : 4;
            for (int i = 0; i < n; i++)
            {
                uint32_t v = rd(i / 2), h = (v >> (16 * (i & 1))) & 0xFFFF;
                in.v[i] = integer ? (sgn ? (float)(int16_t)h : (float)h) : (sgn ? std::max(-1.0f, (int16_t)h / 32767.0f) : h / 65535.0f);
            }
            break;
        }
        case 31: case 32:
        {
            int n = fmt == 31 ? 2 : 4;
            for (int i = 0; i < n; i++) { uint32_t v = rd(i / 2); in.v[i] = Half((v >> (16 * (i & 1))) & 0xFFFF); }
            break;
        }
        default: WARN("formato de vertice %u sin soportar\n", fmt); break;
    }
    if (expAdj) { float sc = std::ldexp(1.0f, expAdj); for (int i = 0; i < 4; i++) in.v[i] *= sc; }
    ApplyDstSwz(E, dst, swz, in);
}

thread_local bool g_usedTex = false;
void TFetch(Exec& E, uint32_t w0, uint32_t w1, uint32_t w2)
{
    g_usedTex = true;
    uint32_t dst = (w0 >> 12) & 0x3F, src = (w0 >> 5) & 0x3F, ci = (w0 >> 20) & 0x1F, swz = w1 & 0xFFF;
    // 24BT: como en el traductor GL: lectura predicada (w1 b31, condicion w2 b31) y swizzle de la coordenada (w0 bits 26-31)
    if (((w1 >> 31) & 1) && E.pred != (((w2 >> 31) & 1) != 0)) return;
    uint32_t ss = (w0 >> 26) & 0x3F;
    V4 t = SampleTex(E.regs, ci, E.r[src & 127].v[ss & 3], E.r[src & 127].v[(ss >> 2) & 3]);
    ApplyDstSwz(E, dst, swz, t);
}

thread_local bool g_trAlu = false;
void (*g_stepHook)(Exec&) = nullptr;
void RunShader(Exec& E, const std::vector<uint32_t>& sh)
{
    const uint32_t* w = sh.data();
    size_t n = sh.size();
    int jumps = 0;
    for (size_t i = 0; i < 512; i++)
    {
        size_t k = 3 * (i / 2);
        if (k + 2 >= n) break;
        uint64_t cf = (i & 1) ? ((uint64_t)(w[k + 1] >> 16) | ((uint64_t)w[k + 2] << 16))
                              : ((uint64_t)w[k] | ((uint64_t)(w[k + 1] & 0xFFFF) << 32));
        uint32_t op = (cf >> 44) & 15;
        uint32_t addr = cf & 0xFFF, count = (cf >> 12) & 7, seq = (cf >> 16) & 0xFFF, boolAddr = (cf >> 34) & 0xFF;
        bool cond = (cf >> 42) & 1;
        bool run = false, end = false;
        switch (op)
        {
            case 0: case 12: case 15: break;
            case 1: run = true; break;
            case 2: run = true; end = true; break;
            case 3: case 13: run = ((E.boolc[boolAddr >> 5] >> (boolAddr & 31)) & 1) == (uint32_t)cond; break;
            case 4: case 14: run = ((E.boolc[boolAddr >> 5] >> (boolAddr & 31)) & 1) == (uint32_t)cond; end = true; break;
            case 5: run = E.pred == cond; break;
            case 6: run = E.pred == cond; end = true; break;
            case 11:   // COND_JMP: bit 13 = incondicional, bit 14 = condicion por el predicado (si no, por constante booleana)
            {
                bool unc = (cf >> 13) & 1, prd = (cf >> 14) & 1;
                bool take = unc || (prd ? (E.pred == cond) : (((E.boolc[boolAddr >> 5] >> (boolAddr & 31)) & 1) == (uint32_t)cond));
                {
                    static std::atomic<int> dbg{0};
                    if (sh.size() == 324 && !E.vertex && dbg < 40 && dbg++ >= 0)
                        std::fprintf(stderr, "[bucle] cf=%zu destino=%u tomar=%d pred=%d vuelta=%d a0=%d r0=(%.3f %.3f %.3f %.3f) r1=(%.3f %.3f %.3f %.3f) r13=(%.3f %.3f %.3f %.3f)\n", i, (unsigned)(cf & 0x1FFF), (int)take, (int)E.pred, jumps, E.a0,
                                     E.r[0].v[0], E.r[0].v[1], E.r[0].v[2], E.r[0].v[3], E.r[1].v[0], E.r[1].v[1], E.r[1].v[2], E.r[1].v[3], E.r[13].v[0], E.r[13].v[1], E.r[13].v[2], E.r[13].v[3]);
                }
                if (take) { if (jumps++ < 10) { i = (size_t)(cf & 0x1FFF) - 1; continue; } WARN("salto condicional: demasiadas vueltas (bucle sin fin) en la instruccion de flujo %zu, destino %u, shader de %zu dwords, pred=%d\n", i, (unsigned)(cf & 0x1FFF), n, (int)E.pred); }
                break;
            }
            default: WARN("flujo de control %u sin soportar\n", op); break;
        }
        if (run)
            for (uint32_t j = 0; j < count; j++)
            {
                size_t ia = 3 * (addr + j);
                if (ia + 2 >= n) break;
                uint32_t a0 = w[ia], a1 = w[ia + 1], a2 = w[ia + 2];
                if ((seq >> (2 * j)) & 1)
                {
                    if ((a0 & 31) == 0) VFetch(E, a0, a1, a2);
                    else if ((a0 & 31) == 1) TFetch(E, a0, a1, a2);
                    else WARN("instruccion de fetch %u sin soportar\n", a0 & 31);
                }
                else Alu(E, a0, a1, a2);
                if (g_stepHook) g_stepHook(E);
                if (g_trAlu)
                {
                    std::fprintf(stderr, "[traza] %s %08X %08X %08X |", ((seq >> (2 * j)) & 1) ? "FETCH" : "ALU  ", a0, a1, a2);
                    for (int q = 0; q < 4; q++) std::fprintf(stderr, " r%d=(%.3f %.3f %.3f %.3f)", q, E.r[q].v[0], E.r[q].v[1], E.r[q].v[2], E.r[q].v[3]);
                    std::fprintf(stderr, " o0=(%.3f %.3f %.3f %.3f)\n", E.out[0].v[0], E.out[0].v[1], E.out[0].v[2], E.out[0].v[3]);
                }
            }
        if (end) break;
    }
}

void InitExec(Exec& E, const uint32_t* regs, bool vertex)
{
    std::memset(E.r, 0, 40 * sizeof(V4));          // el resto de registros se pone a cero una vez por dibujo
    std::memset(E.out, 0, 16 * sizeof(V4));
    std::memset(&E.out[62], 0, 2 * sizeof(V4));
    E.pred = false; E.kill = false; E.a0 = 0;
    E.regs = regs; E.vertex = vertex;
    E.cst = regs + (vertex ? 0x4000 : 0x4400);
    for (int i = 0; i < 8; i++) E.boolc[i] = regs[0x4900 + i];
}

// ---- Dibujo ------------------------------------------------------------------------------------
struct Vtx { float x, y, z, invw; V4 i[16]; float c[4]; };

float BlendFactor(uint32_t f, const float* src, const float* dst, int comp, bool alpha)
{
    switch (f)
    {
        case 0: return 0; case 1: return 1;
        case 4: return alpha ? src[3] : src[comp]; case 5: return 1 - (alpha ? src[3] : src[comp]);
        case 6: return src[3]; case 7: return 1 - src[3];
        case 8: return alpha ? dst[3] : dst[comp]; case 9: return 1 - (alpha ? dst[3] : dst[comp]);
        case 10: return dst[3]; case 11: return 1 - dst[3];
        case 16: return alpha ? 1.0f : std::min(src[3], 1 - dst[3]);
        default: return 1;
    }
}

void PutPixel(const uint32_t* regs, int x, int y, const float* src)
{
    float* d = &g_fb[4 * (y * FBW + x)];
    // RB_MODECONTROL: 4 = color+profundidad, 5 = solo profundidad (borrado rapido de Z: sin escribir color), 6 = copia
    uint32_t mask = (regs[0x2208] & 7) == 5 ? 0u : (regs[0x2104] & 15);
    if (!mask) return;
    if (g_capNow) g_owner[(size_t)y * FBW + x] = g_drawId;
    uint32_t bc = regs[0x2201];
    if (!bc) bc = 0x00010001;
    uint32_t cs = bc & 31, cf = (bc >> 5) & 7, cd = (bc >> 8) & 31, as = (bc >> 16) & 31, af = (bc >> 21) & 7, ad = (bc >> 24) & 31;
    float res[4];
    for (int c = 0; c < 4; c++)
    {
        bool al = c == 3;
        uint32_t fs = al ? as : cs, fd = al ? ad : cd, fn = al ? af : cf;
        float s = src[c] * BlendFactor(fs, src, d, c, al), t = d[c] * BlendFactor(fd, src, d, c, al);
        switch (fn)
        {
            case 1: res[c] = s - t; break;
            case 2: res[c] = std::min(src[c], d[c]); break;
            case 3: res[c] = std::max(src[c], d[c]); break;
            case 4: res[c] = t - s; break;
            default: res[c] = s + t; break;
        }
    }
    for (int c = 0; c < 4; c++) if ((mask >> c) & 1) d[c] = Sat(res[c]);
}

void Raster(const uint32_t* regs, const std::vector<uint32_t>& ps, const Vtx& a, const Vtx& b, const Vtx& c, int rowLo, int rowHi, bool forceHalf)
{
    float area = (c.x - a.x) * (b.y - a.y) - (c.y - a.y) * (b.x - a.x);   // e(a,b,c)
    if (area == 0 || !std::isfinite(area)) return;
    const Vtx *v0 = &a, *v1 = &b, *v2 = &c;
    if (area < 0) { std::swap(v1, v2); area = -area; }
    int minx = std::max(0, (int)std::floor(std::min({v0->x, v1->x, v2->x}))), maxx = std::min(FBW - 1, (int)std::ceil(std::max({v0->x, v1->x, v2->x})));
    int miny = std::max(rowLo, (int)std::floor(std::min({v0->y, v1->y, v2->y}))), maxy = std::min(rowHi - 1, (int)std::ceil(std::max({v0->y, v1->y, v2->y})));
    if (miny > maxy || minx > maxx) return;
    if (g_diagBox) { std::fprintf(stderr, "[soft]   triangulo x:%.1f..%.1f y:%.1f..%.1f\n", std::min({v0->x, v1->x, v2->x}), std::max({v0->x, v1->x, v2->x}), std::min({v0->y, v1->y, v2->y}), std::max({v0->y, v1->y, v2->y})); g_diagBox = false; }
    auto edge = [](const Vtx* p, const Vtx* q, float x, float y) { return (x - p->x) * (q->y - p->y) - (y - p->y) * (q->x - p->x); };
    auto tl = [](const Vtx* p, const Vtx* q) { float dy = q->y - p->y, dx = q->x - p->x; return dy > 0 || (dy == 0 && dx < 0); };
    bool t0 = tl(v1, v2), t1 = tl(v2, v0), t2 = tl(v0, v1);
    Exec E;
    std::memset((void*)&E, 0, sizeof E);
    // Atajo: si los tres vértices tienen las mismas interpolantes y el shader no lee texturas, el color
    // es el mismo en todo el triángulo (rellenos y "clears"): se ejecuta el shader una sola vez.
    bool same = true;
    for (int k = 0; k < 16 && same; k++)
        for (int j = 0; j < 4; j++)
            if (v0->i[k].v[j] != v1->i[k].v[j] || v0->i[k].v[j] != v2->i[k].v[j]) { same = false; break; }
    bool constant = false; float cval[4] = {0, 0, 0, 0};
    if (same)
    {
        InitExec(E, regs, false);
        for (int k = 0; k < 16; k++) E.r[k] = v0->i[k];
        g_usedTex = false;
        RunShader(E, ps);
        if (!g_usedTex && !E.kill) { constant = true; std::memcpy(cval, E.out[0].v, sizeof cval); }
    }
    uint32_t bcv = regs[0x2201];
    bool fastFill = constant && ((regs[0x2208] & 7) == 5 ? 0u : (regs[0x2104] & 15)) == 15 && (bcv == 0 || bcv == 0x00010001);
    float cv2[4] = {Sat(cval[0]), Sat(cval[1]), Sat(cval[2]), Sat(cval[3])};
    int ni = 0;   // número de interpolantes que algún vértice rellena (el resto son cero)
    for (int k = 0; k < 16; k++)
        for (int j = 0; j < 4; j++)
            if (v0->i[k].v[j] != 0 || v1->i[k].v[j] != 0 || v2->i[k].v[j] != 0) ni = k + 1;
    uint32_t dctl = regs[0x2200];
    bool zen = !g_noZ && (dctl & 2), zwr = zen && (dctl & 4);
    uint32_t zfunc = (dctl >> 4) & 7;
    auto ztest = [&](size_t o, float z) -> bool
    {
        if (!g_dvalid[o]) return true;      // aún sin profundidad en este fotograma: pasa
        float d = g_depth[o];
        switch (zfunc)
        {
            case 0: return false;
            case 1: return z < d; case 2: return z == d; case 3: return z <= d;
            case 4: return z > d; case 5: return z != d; case 6: return z >= d;
            default: return true;
        }
    };
    {   // catálogo de modos de profundidad vistos
        static std::mutex mu; std::lock_guard<std::mutex> lk(mu);
        static uint32_t seenZ[16]; static int nz = 0;
        bool f = false; for (int k = 0; k < nz; k++) if (seenZ[k] == dctl) f = true;
        if (!f && nz < 16) { seenZ[nz++] = dctl; std::fprintf(stderr, "[soft] profundidad nueva: 2200=%08X z=%d escribe=%d funcion=%u\n", dctl, (dctl >> 1) & 1, (dctl >> 2) & 1, zfunc); }
    }
    auto work = [&](int ya, int yb)
    {
        long cPix = 0, cKill = 0, cZ = 0;
        long cBlk = 0;
        struct Flush { long &a, &b, &c, &d; ~Flush() { g_stPix += a; g_stKill += b; g_stZ += c; g_stBlack += d; } } flush{cPix, cKill, cZ, cBlk};
        Exec W;
        std::memset((void*)&W, 0, sizeof W);
        // sombreado a media resolución en triángulos grandes: un píxel de pixel-shader por bloque 2x2
        const bool half = !constant && (forceHalf || (long)(maxx - minx + 1) * (maxy - miny + 1) > g_halfArea);
        struct HC { float c[4]; bool kill; };
        std::vector<int> hrow; std::vector<HC> hval;
        if (half) { hrow.assign((maxx >> 1) + 2, -1); hval.resize(hrow.size()); }
        for (int y = ya; y < yb; y++)
        {
            // intervalo de x que puede estar dentro del triángulo en esta fila (las aristas son lineales en x)
            int xa = minx, xb = maxx;
            {
                const Vtx* P[3][2] = {{v1, v2}, {v2, v0}, {v0, v1}};
                float py0 = y + 0.5f;
                for (int k = 0; k < 3 && xa <= xb; k++)
                {
                    float A = P[k][1]->y - P[k][0]->y;
                    float B = edge(P[k][0], P[k][1], 0.0f, py0);   // e(x=0)
                    if (A == 0) { if (B < 0) xa = xb + 1; continue; }
                    float xr = -B / A - 0.5f;
                    if (A > 0) xa = std::max(xa, (int)std::floor(std::max(xr, -1e6f)) - 1);
                    else       xb = std::min(xb, (int)std::ceil(std::min(xr, 1e6f)) + 1);
                }
            }
            for (int x = xa; x <= xb; x++)
            {
                float px = x + 0.5f, py = y + 0.5f;
                float e0 = edge(v1, v2, px, py), e1 = edge(v2, v0, px, py), e2 = edge(v0, v1, px, py);
                if (!((e0 > 0 || (e0 == 0 && t0)) && (e1 > 0 || (e1 == 0 && t1)) && (e2 > 0 || (e2 == 0 && t2)))) continue;
                float l0 = e0 / area, l1 = e1 / area, l2 = e2 / area;
                size_t o = (size_t)y * FBW + x;
                float z = l0 * v0->z + l1 * v1->z + l2 * v2->z;
                if (zen && !ztest(o, z)) { cZ++; continue; }
                if (constant)
                {
                    cPix++;
                    if (fastFill && !zen) { float* d = &g_fb[4 * o]; d[0] = cv2[0]; d[1] = cv2[1]; d[2] = cv2[2]; d[3] = cv2[3]; if (g_capNow) g_owner[o] = g_drawId; }
                    else PutPixel(regs, x, y, cval);
                    if (zwr) { g_depth[o] = z; g_dvalid[o] = 1; }
                    continue;
                }
                float p0 = l0 * v0->invw, p1 = l1 * v1->invw, p2 = l2 * v2->invw, ps_ = p0 + p1 + p2;
                if (ps_ == 0) continue;
                p0 /= ps_; p1 /= ps_; p2 /= ps_;
                if (half)
                {
                    HC& h = hval[x >> 1];
                    if (hrow[x >> 1] == (y >> 1))
                    {
                        if (h.kill) { cKill++; continue; }
                        cPix++; if (h.c[0] < 0.02f && h.c[1] < 0.02f && h.c[2] < 0.02f) cBlk++;
                        PutPixel(regs, x, y, h.c);
                        if (zwr) { g_depth[o] = z; g_dvalid[o] = 1; }
                        continue;
                    }
                }
                InitExec(W, regs, false);
                for (int k = 0; k < ni; k++)
                    for (int j = 0; j < 4; j++)
                        W.r[k].v[j] = p0 * v0->i[k].v[j] + p1 * v1->i[k].v[j] + p2 * v2->i[k].v[j];
                V4 pre0 = W.r[0], pre1 = W.r[1], pre2 = W.r[2];
                {
                    static std::atomic<int> once{0};
                    g_trAlu = g_capNow && ps.size() == 36 && x >= 300 && x <= 301 && y >= 400 && y <= 401 && once.fetch_add(1) == 0;
                    if (g_trAlu) std::fprintf(stderr, "[traza] ---- pixel (%d,%d) i0=(%.4f %.4f) i1=(%.4f %.4f)\n", x, y, W.r[0].v[0], W.r[0].v[1], W.r[1].v[0], W.r[1].v[1]);
                }
                RunShader(W, ps);
                g_trAlu = false;
                if (g_capText && (x % 7 == 0) && g_capTextN++ < 14)
                    std::fprintf(stderr, "[texto] px(%d,%d) antes: i0=(%.4f %.4f %.4f %.4f) i1=(%.3f %.3f %.3f %.3f) i2=(%.3f %.3f) salida=(%.3f %.3f %.3f %.3f) kill=%d\n", x, y,
                                 pre0.v[0], pre0.v[1], pre0.v[2], pre0.v[3], pre1.v[0], pre1.v[1], pre1.v[2], pre1.v[3], pre2.v[0], pre2.v[1],
                                 W.out[0].v[0], W.out[0].v[1], W.out[0].v[2], W.out[0].v[3], (int)W.kill);
                if (half)
                {
                    HC& h = hval[x >> 1]; hrow[x >> 1] = y >> 1; h.kill = W.kill;
                    std::memcpy(h.c, W.out[0].v, sizeof h.c);
                }
                if (W.kill) { cKill++; continue; }
                cPix++; if (W.out[0].v[0] < 0.02f && W.out[0].v[1] < 0.02f && W.out[0].v[2] < 0.02f) cBlk++;
                PutPixel(regs, x, y, W.out[0].v);
                if (zwr) { g_depth[o] = z; g_dvalid[o] = 1; }
            }
        }
    };
    work(miny, maxy + 1);
}

uint32_t ReadIndex(uint32_t srcPhys, bool idx32, uint32_t endian, uint32_t i, bool autoIdx)
{
    if (autoIdx) return i;
    if (idx32) return Swap(Raw(Phys(srcPhys) + 4 * i), endian);
    uint32_t v = Swap(Raw(Phys(srcPhys) + 4 * (i >> 1)), endian);
    return (i & 1) ? (v >> 16) : (v & 0xFFFF);
}
// Escribe un rectangulo de color (RGBA float, "stride" pixeles por fila) en la memoria del invitado como textura "tiled" (resolve).
void ResolveWriteMem(uint32_t dst, uint32_t pitch, uint32_t height, uint32_t fmt, uint32_t info, const float* src, size_t stride)
{
    if (fmt == 36)
    {   // 32_FLOAT: un float por texel
        for (uint32_t y = 0; y < height; y++)
            for (uint32_t x = 0; x < pitch; x++)
            {
                uint32_t v; std::memcpy(&v, src + 4 * (y * stride + x), 4);
                uint32_t a = dst + TiledOffset(x, y, pitch, 2);
                if (GuestIsCommitted(a)) *(uint32_t*)(g_base + a) = Swap(v, info & 7);
            }
        return;
    }
    if (fmt == 26 || fmt == 29 || fmt == 32)
    {
        for (uint32_t y = 0; y < height; y++)
            for (uint32_t x = 0; x < pitch; x++)
            {
                const float* p = src + 4 * (y * stride + x);
                uint32_t q[4];
                static const bool kF16w = [] { const char* e = std::getenv("OBLIVION_TEXF16"); return !(e && std::atoi(e) == 0); }();
                if (kF16w && fmt == 32) for (int k = 0; k < 4; k++) q[k] = F2Half(p[k]);   // 24CB: 16_16_16_16_FLOAT = medios flotantes
                else for (int k = 0; k < 4; k++) q[k] = (uint32_t)(Sat(p[k]) * 65535 + 0.5f);
                uint32_t a = dst + TiledOffset(x, y, pitch, 3);
                if (GuestIsCommitted(a) && GuestIsCommitted(a + 4))
                { *(uint32_t*)(g_base + a) = Swap(q[0] | (q[1] << 16), info & 7); *(uint32_t*)(g_base + a + 4) = Swap(q[2] | (q[3] << 16), info & 7); }
            }
        return;
    }
    for (uint32_t y = 0; y < height; y++)
        for (uint32_t x = 0; x < pitch; x++)
        {
            const float* p = src + 4 * (y * stride + x);
            uint32_t v = ((uint32_t)(Sat(p[3]) * 255 + 0.5f) << 24) | ((uint32_t)(Sat(p[0]) * 255 + 0.5f) << 16) |
                         ((uint32_t)(Sat(p[1]) * 255 + 0.5f) << 8) | (uint32_t)(Sat(p[2]) * 255 + 0.5f);
            uint32_t a = dst + TiledOffset(x, y, pitch, 2);
            if (GuestIsCommitted(a)) *(uint32_t*)(g_base + a) = Swap(v, info & 7);
        }
}
#include "res_control.h"
#include "ritmo_shaders.h"   // 30DI
#include "gpu_gl_impl.h"
}  // namespace

// Ejecuta un dibujo: vertices -> triangulos -> pixeles.
uint32_t g_lastDraws[32][4]; int g_lastDrawN = 0;
// 30FE: vector local que conserva su memoria de un dibujo a otro (si crecio mucho se suelta)
template <class V> static inline void Reusa(V& v) { if (v.capacity() > 8192) V().swap(v); else v.clear(); }
// 30FE: huella de 16 palabras repartidas y la ultima (como VbSamp): hay buferes que cambian sin pasar por un bloqueo (29IL)
static uint32_t IdxSamp(uint32_t a, uint32_t bytes)
{
    const uint32_t n = bytes / 4; uint32_t h = 2166136261u ^ bytes, w;
    for (uint32_t i = 0; i < 16; i++) { std::memcpy(&w, g_base + a + 4 * (size_t)((uint64_t)i * (n - 1) / 15), 4); h = (h ^ w) * 16777619u; }
    std::memcpy(&w, g_base + a + bytes - 4, 4); return (h ^ w) * 16777619u;
}
// ¿Siguen los indices como en la copia guardada? Con OBLIVION_GPULIGERO: entero si hubo un bloqueo encima, o en el primer uso del
// fotograma (si lleva 30 estable, solo 1 de cada 4, repartidos por clave); el resto de usos, la huella.
static bool IdxIgual(glr::IdxCacheE& ce, uint32_t ia0, uint32_t inb, uint64_t ikey)
{
    const uint8_t* raw = glr::g_idxRaw.data() + ce.rawOff;
    if (!glr::GpuLigero()) return std::memcmp(g_base + ia0, raw, inb) == 0;
    const uint32_t f = glr::g_frameNo, gen = LockGenOf(ia0, inb), turno = (uint32_t)((ikey * 0x9E3779B97F4A7C15ull) >> 62);
    const bool toca = gen != ce.gen || (ce.frame != f && (f - ce.since < 30 || ((f + turno) & 3) == 0));
    ce.frame = f;
    if (!toca && IdxSamp(ia0, inb) == ce.samp)
    {
        glr::g_ligIdx.saltos++;
        if (glr::GpuLigeroVer() && !ce.verFot && std::memcmp(g_base + ia0, raw, inb) != 0)
        {
            ce.verFot = f; if (glr::g_ligIdx.tarde++ < 40) std::fprintf(stderr, "[gpuligero] indices tarde: %08X %u bytes, fotograma %u\n", ia0, inb, f);
        }
        return true;
    }
    if (std::memcmp(g_base + ia0, raw, inb) != 0) { ce.gen = ~0u; return false; }   // hasta que se rehaga, siempre entero
    ce.gen = gen; ce.samp = IdxSamp(ia0, inb);
    return true;
}
static void SoftDrawImpl(const uint32_t* regs, const std::vector<uint32_t>& vs, const std::vector<uint32_t>& ps, uint32_t prim,
              uint32_t nidx, bool autoIdx, uint32_t idxPhys, bool idx32, uint32_t idxEndian)
{
    struct DrawSeq { DrawSeq() { g_drawSeq++; } ~DrawSeq() { g_drawSeq++; } } drawSeq;   // 29FX
    GpuShadowRetire();   // 29FY
    static const bool kDrawRing = std::getenv("OBLIVION_RESLOG") || std::getenv("OBLIVION_DRAWRING");   // 29CQ: el hash por dibujo costaba
    if (kDrawRing)
    {   // 24CC diagnostico: ultimos dibujos (para ver que se dibuja antes de un resolve concreto)
        extern uint32_t g_lastDraws[32][4]; extern int g_lastDrawN;
        int k = g_lastDrawN++ & 31; g_lastDraws[k][0] = glr::HashV(vs); g_lastDraws[k][1] = glr::HashV(ps); g_lastDraws[k][2] = nidx; g_lastDraws[k][3] = regs[0x2104] | (regs[0x2200] << 8);
        static int np = 0; if (g_lastDraws[k][1] == 0x48C77B5Au && np++ == 0) { std::fprintf(stderr, "[res256] antes del mapa de profundidad:"); for (int j = 31; j >= 1; j--) { int q = (g_lastDrawN - 1 - j) & 31; std::fprintf(stderr, " %08X/%08X/n%u/m%X", g_lastDraws[q][0], g_lastDraws[q][1], g_lastDraws[q][2], g_lastDraws[q][3]); } std::fprintf(stderr, "\n"); }
        static int nm = 0; if (g_lastDraws[k][1] == 0x48C77B5Au && nm++ < 2) std::fprintf(stderr, "[res256] mapa de profundidad: color_mask=%08X blend=%08X colorcontrol=%08X modo=%08X\n", regs[0x2104], regs[0x2201], regs[0x2202], regs[0x2208]);
    }
    if (g_softOff || vs.empty() || ps.empty() || !nidx || nidx > 100000) return;
    static const bool wantGL = [] { const char* e = std::getenv("OBLIVION_RENDER"); return e && (!std::strcmp(e, "gl") || !std::strcmp(e, "deko3d")); }();   // 29DS: deko3d usa el mismo motor (con dkgl)
    const bool useGL = wantGL && glr::Init();
    if (g_fb.empty()) g_fb.assign((size_t)FBW * FBH * 4, 0.0f);
    if (g_depth.empty()) { g_depth.assign((size_t)FBW * FBH, 1.0f); g_dvalid.assign((size_t)FBW * FBH, 0); }
    if ((regs[0x2208] & 7) == 6) return;           // modo "copia": no se rasteriza
    uint32_t vte = regs[0x2206];
    float xs = F(regs[0x210F]), xo = F(regs[0x2110]), ys = F(regs[0x2111]), yo = F(regs[0x2112]);
    float zs = F(regs[0x2113]), zo = F(regs[0x2114]);
    // 1) indices y vertices (con cache por indice)
    static std::vector<uint32_t> idxBuf; std::vector<uint32_t>& idx = idxBuf;   // 29EU: sin ponerlo a cero en cada dibujo (se sobrescribe entero)
    bool idxRead = false;
    auto readIdx = [&]() {   // 29FL: solo si hace falta (con la cache de indices, los dibujos que aciertan no los leen)
    if (idxRead) return;
    idxRead = true; idxBuf.resize(nidx);
    {   // 29CQ: lectura en bloque (una sola comprobacion de memoria reservada) en vez de indice a indice
        const uint32_t a0 = Phys(idxPhys), nb = idx32 ? nidx * 4 : ((nidx + 1) / 2) * 4;
        if (autoIdx) for (uint32_t i = 0; i < nidx; i++) idx[i] = i;
        else if (GuestIsCommitted(a0) && GuestIsCommitted(a0 + nb - 1))
        {
            static std::vector<uint8_t> shTmp;   // 29FX
            const uint32_t* src = (const uint32_t*)GpuSrc(a0, nb, shTmp);
            if (idx32 && idxEndian == 2) for (uint32_t i = 0; i < nidx; i++) idx[i] = __builtin_bswap32(src[i]);   // 29EO: caso comun (8in32), vectorizable
            else if (idx32) for (uint32_t i = 0; i < nidx; i++) idx[i] = Swap(src[i], idxEndian);
            else
            {   // 29EU: indices de 16 bits de dos en dos, con la vuelta de bytes dentro del bucle (antes una llamada a Swap por indice)
                const uint32_t np = nidx / 2; uint32_t* o = idx.data();
                switch (idxEndian & 3)
                {
                    case 1: for (uint32_t i = 0; i < np; i++) { uint32_t v = src[i]; v = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu); o[2 * i] = v & 0xFFFF; o[2 * i + 1] = v >> 16; } break;
                    case 2: for (uint32_t i = 0; i < np; i++) { uint32_t v = __builtin_bswap32(src[i]); o[2 * i] = v & 0xFFFF; o[2 * i + 1] = v >> 16; } break;
                    case 3: for (uint32_t i = 0; i < np; i++) { uint32_t v = src[i]; v = (v << 16) | (v >> 16); o[2 * i] = v & 0xFFFF; o[2 * i + 1] = v >> 16; } break;
                    default: for (uint32_t i = 0; i < np; i++) { uint32_t v = src[i]; o[2 * i] = v & 0xFFFF; o[2 * i + 1] = v >> 16; } break;
                }
                if (nidx & 1) { uint32_t v = Swap(src[np], idxEndian); idx[nidx - 1] = v & 0xFFFF; }
            }
        }
        else for (uint32_t i = 0; i < nidx; i++) idx[i] = ReadIndex(idxPhys, idx32, idxEndian, i, autoIdx);
    }
    };
    {   // 24BX diagnostico (OBLIVION_VBRACE): igual que con los vertices, ¿cambian los INDICES justo despues de leerlos?
        static const uint32_t raceVs = [] { const char* e = std::getenv("OBLIVION_VBRACE"); return e ? (uint32_t)std::strtoul(e, nullptr, 16) : 0u; }();
        if (raceVs && !autoIdx && useGL && glr::HashV(vs) == raceVs)
        {
            uint32_t a = Phys(idxPhys), nb = nidx * (idx32 ? 4 : 2);
            auto hm = [](uint32_t a, uint32_t nb) { uint32_t h = 2166136261u; for (uint32_t i = 0; i < nb; i++) { h ^= g_base[a + i]; h *= 16777619u; } return h; };
            uint32_t h0 = hm(a, nb);
            static std::atomic<int> live{0};
            if (live < 8 && GuestIsCommitted(a) && GuestIsCommitted(a + nb - 1))
            {
                live++;
                std::thread([=]() {
                    static std::atomic<long> nChk{0}, nChg{0}; static std::atomic<int> nDump{0};
                    int changedAt = -1; const int dl[3] = {300, 2000, 10000};
                    for (int k = 0; k < 3; k++)
                    {
                        std::this_thread::sleep_for(std::chrono::microseconds(k == 0 ? dl[0] : dl[k] - dl[k - 1]));
                        if (hm(a, nb) != h0) { changedAt = dl[k]; if (nDump++ < 4) DumpGuestThreadsPub("[idxrace] escribiendo:"); break; }
                    }
                    nChk++; if (changedAt >= 0) nChg++;
                    if (changedAt >= 0 || nChk % 200 == 0)
                        std::fprintf(stderr, "[idxrace] indices %08X (%u bytes): %s (cambiados %ld de %ld)\n", a, nb, changedAt >= 0 ? (changedAt <= 2000 ? "CAMBIAN ENSEGUIDA" : "cambian a los 10 ms") : "estables", nChg.load(), nChk.load());
                    live--;
                }).detach();
            }
        }
    }
    static std::vector<Vtx> verts; Reusa(verts);
    // 24CI: el medio pixel de D3D9 (PA_SU_VTX_CNTL.pix_center = 0 -> posiciones + 0,5, como Xenia) tambien en los dibujos cuyo
    // shader de vertices calcula la CPU (antes solo lo sumaba el camino de la GPU): las pasadas del bloom se desplazaban
    // medio pixel arriba a la izquierda en cada paso y el halo de las manos salia corrido. OBLIVION_HALFPIX=0 lo quita.
    static const int kHalfMode = [] { const char* e = std::getenv("OBLIVION_HALFPIX"); return e ? std::atoi(e) : 1; }();
    const uint32_t rtFmt = (regs[0x2001] >> 16) & 0xF;
    // Limitado a lo medido: solo destinos 2_10_10_10_FLOAT (formato 3: la escena HDR, la reduccion 7F2BF8E4 y el desenfoque
    // 0E3094C9 del bloom). Aplicado a todo, la simulacion de olas (mismo shader de vertices 9BAF653B, destinos de formato 7 y la
    // pasada de normales en formato 0) sale con rayas o plana: alli otro error del port lo compensa (pendiente).
    // OBLIVION_HALFPIX=4 lo aplica a todos los dibujos por CPU; 0 a ninguno.
    // 29CN: 0,5 - 1/512 y no 0,5 exacto: con 0,5 los centros de pixel de la primera fila/columna caen justo en el borde del
    // rectangulo y la regla de bordes del rasterizador los dejaba fuera; en los destinos diminutos de la medicion de brillo
    // (4x2, 1x1) se perdia el unico pixel, la exposicion no se actualizaba y la imagen salia el doble de oscura (partida 25).
    // 29CN (2): ademas, solo en areas de dibujo de 128 pixeles o mas de ancho. En las pasadas diminutas de la medicion de brillo
    // (64x37 -> 16x9 -> 4x2 -> 1x1 y la adaptacion) el desplazamiento hacia que no escribieran nada: la exposicion se quedaba con
    // el nivel 64x37 (cielo) y la imagen salia el doble de oscura.
    float vpW; { uint32_t xs = regs[0x210F]; std::memcpy(&vpW, &xs, 4); vpW = std::fabs(vpW) * 2.0f; }
    // 30AP: 1/64 y no 1/512: la GPU redondea las posiciones a 1/256 de pixel, asi que 0,498 volvia a ser 0,5.
    // 30DV: tambien en las pasadas diminutas de la medicion de brillo (7F2BF8E4). Sus cuatro lecturas estan pensadas para centros de pixel
    // en ,0; sin el medio pixel cada nivel leia medio pixel de destino mas a la derecha y abajo, y el ultimo (4x2 -> 1x1) solo la esquina
    // inferior derecha: la exposicion dependia de esa esquina y la luz subia y bajaba al andar. Lo que fallaba en la 29CN (el unico pixel
    // se quedaba fuera del rectangulo) lo evita el margen de 1/64 de la 30AP. OBLIVION_MEDIOBRILLO=0 vuelve a lo de antes.
    static const bool kMedioBrillo = [] { const char* e = std::getenv("OBLIVION_MEDIOBRILLO"); return !(e && std::atoi(e) == 0); }();
    const bool brillo = kMedioBrillo && rtFmt == 3 && vpW < 128.0f && glr::HashV(ps) == 0x7F2BF8E4u;
    const float cpuHalf = ((kHalfMode == 1 && rtFmt == 3 && (vpW >= 128.0f || brillo)) || kHalfMode == 4) && (regs[0x2302] & 1) == 0 ? 0.5f - 1.0f / 64.0f : 0.0f;
    {   static const bool lg = std::getenv("OBLIVION_HALFLOG") != nullptr; static int nl = 0;
        static uint32_t seen[128]; static int ns = 0; uint32_t hh = lg ? glr::HashV(ps) : 0u; bool f = false; if (lg) for (int i = 0; i < ns; i++) f |= seen[i] == hh;
        if (lg && !f && ns < 128 && nl < 120) { seen[ns++] = hh; nl++; std::fprintf(stderr, "[halfpix] cpu ps=%08X formato_destino=%u vtx_cntl=%08X vte=%03X\n", glr::HashV(ps), (regs[0x2001] >> 16) & 0xF, regs[0x2302], vte); } }
    // proyeccion: coordenadas de recorte -> pantalla segun PA_CL_VTE_CNTL
    auto Project = [&](Vtx& v, float x, float y, float z, float w)
    {
        float invw;
        // VTX_W0_FMT (bit 10): con 1 el shader entrega W "normal" y el hardware toma el inverso (comprobado con
        // el dibujo de la interfaz: x=2135, w=1067 -> x/w = 2.0); con 0 la W ya viene invertida.
        v.c[0] = x; v.c[1] = y; v.c[2] = z; v.c[3] = w;
        if (vte & 0x400) invw = w ? 1.0f / w : 1.0f; else invw = w ? w : 1.0f;
        if (!(vte & 0x100)) { x *= invw; y *= invw; }
        if (!(vte & 0x200)) z *= invw;
        if (vte & 0x10) z *= zs;
        if (vte & 0x20) z += zo;
        if (vte & 1) x *= xs;
        if (vte & 2) x += xo;
        if (vte & 4) y *= ys;
        if (vte & 8) y += yo;
        x += cpuHalf; y += cpuHalf;
        v.x = x; v.y = y; v.z = z; v.invw = invw;
    };
    // recorte contra el plano w = eps solo cuando las coordenadas son de recorte reales (sin dividir)
    const bool canClip = (vte & 0x400) && !(vte & 0x100) && !(vte & 0x200);
    g_quadFix = false;   // (30CB: aqui habia un Exec de 3 KB puesto a cero en cada dibujo que nadie usaba)
    if (prim == 4 && nidx == 6 && (vs.size() == 27 || vs.size() == 24))
    {
        uint32_t ad = Phys(regs[0x4800 + 2 * 95] & ~3u); int nz = 0;
        for (int i = 0; i < 20; i++) if (Raw(ad + 4 * i)) nz++;
        // 24CM: ademas de "casi vacio", basura: posiciones (x, y, z de los 4 vertices, stride 5) no finitas o enormes. Con restos de
        // otros datos en esa memoria (mas de 4 palabras no nulas) el rectangulo no se corregia, salia fuera de la pantalla y el tono
        // final no pintaba nada: pantalla del color de borrado (azul) en ~1 de cada 2 cargas con Continuar. OBLIVION_QUADFIX2=0 lo quita.
        static const bool kQF2 = [] { const char* e = std::getenv("OBLIVION_QUADFIX2"); return !(e && std::atoi(e) == 0); }();
        bool junk = false;
        if (kQF2)
            for (int v = 0; v < 4 && !junk; v++)
                for (int c = 0; c < 3; c++)
                {
                    uint32_t w = __builtin_bswap32(Raw(ad + 4 * (5 * v + c))); float f; std::memcpy(&f, &w, 4);
                    if (!std::isfinite(f) || std::fabs(f) > 1e5f) { junk = true; break; }
                }
        if (nz <= 4 || junk) { g_quadFix = true; static int n = 0; if (n++ < 3) std::fprintf(stderr, "[soft] AVISO rectángulo de post-proceso con vértices vacíos o basura (%d palabras no nulas): se usa uno estándar\n", nz); }
    }
    {   // 24CM diagnostico: OBLIVION_VBLOG=<hash ps>: cada 120 fotogramas, los dwords del bufer de vertices 95 de ese dibujo
        static const char* vl = std::getenv("OBLIVION_VBLOG");
        static const uint32_t want = vl ? (uint32_t)std::strtoul(vl, nullptr, 16) : 0u;
        static uint32_t lastF = 0xFFFFFFFFu;
        if (vl && g_softFrame % 120 == 0 && lastF != g_softFrame && glr::HashV(ps) == want)
        {
            lastF = g_softFrame;
            uint32_t ad = Phys(regs[0x4800 + 2 * 95] & ~3u);
            std::fprintf(stderr, "[vblog] fotograma %u vs=%08X (%zu dw) prim=%u n=%u quadFix=%d k95=%08X %08X:", g_softFrame, glr::HashV(vs), vs.size(), prim, nidx, (int)g_quadFix, regs[0x4800 + 2 * 95], regs[0x4800 + 2 * 95 + 1]);
            for (int i = 0; i < 20; i++) { uint32_t w = __builtin_bswap32(Raw(ad + 4 * i)); float f; std::memcpy(&f, &w, 4); std::fprintf(stderr, " %g", f); }
            std::fprintf(stderr, "\n");
        }
    }
    // 22AM: vertices en la GPU (shader de vertices traducido a GLSL). La CPU solo lee los indices.
    // Se queda en la CPU: rectangulos pequenos (correccion de medio pixel), capturas, el rectangulo parcheado y lo no soportado.
    static const bool gpuVS = [] { const char* e = std::getenv("OBLIVION_GPUVS"); return !e || std::atoi(e) != 0; }();
    static const uint32_t gpuMin = [] { const char* e = std::getenv("OBLIVION_GPUVS_MIN"); return e ? (uint32_t)std::atoi(e) : 3u; }();   // 23AT: tambien los rectangulos pequenos (antes 7)
    if (useGL && gpuVS && !(DkTestModeSw() & 2) && !g_capNow && !g_quadFix && g_vdiag <= 0 && nidx >= gpuMin && (prim == 4 || prim == 5 || prim == 6 || prim == 13))
    {
        auto tg0 = RClk::now();
        uint32_t mn = 0xFFFFFFFFu, mx = 0;
        static std::vector<uint32_t> el;
        // 29FL: cache de indices entre fotogramas (gpu_gl_impl.h, IdxCacheE): si los bytes de los indices son los mismos que la ultima
        // vez, se dibuja desde la lista ya convertida en la GPU sin leerlos, convertirlos ni copiarlos
        static glr::IdxSrc isrcS; const glr::IdxSrc* isrc = nullptr;
        const uint32_t ia0 = Phys(idxPhys), inb = idx32 ? nidx * 4 : nidx * 2;
        const bool icache = !autoIdx && nidx >= 32 && glr::IdxCacheOn() && GuestIsCommitted(ia0) && GuestIsCommitted(ia0 + inb - 1);
        const uint64_t ikey = ((uint64_t)ia0 << 32) | ((uint64_t)nidx << 7) | ((uint64_t)prim << 3) | (idx32 ? 4u : 0u) | (idxEndian & 3);
        bool idyn = false; const uint8_t* terRaw = nullptr;   // 30GV
        if (icache)
        {
            if (glr::IdxCacheE* pce = glr::g_aIdx.Busca(ikey))   // 30GK
            {
                glr::IdxCacheE& ce = *pce;
                if (ce.dyn) idyn = true;
                else if (!GpuShadowOverlaps(ia0, inb) && IdxIgual(ce, ia0, inb, ikey))
                {
                    mn = ce.mn; mx = ce.mx; isrcS = {glr::g_idxArena, ce.off, ce.n, ce.u16}; isrc = &isrcS; glr::g_idxHit++; terRaw = glr::g_idxRaw.data() + ce.rawOff;   // 30GV
                }
                else
                {
                    if (ce.verFot) { const uint32_t d = glr::g_frameNo - ce.verFot; glr::g_ligIdx.vistos++; glr::g_ligIdx.maxFot = std::max(glr::g_ligIdx.maxFot, d); ce.verFot = 0; }
                    if (++ce.changes >= 3) { ce.dyn = true; idyn = true; glr::g_idxDynN++; }
                }
            }
        }
        if (!isrc)
        {
        readIdx();
        for (uint32_t v : idx) { mn = std::min(mn, v); mx = std::max(mx, v); }
        // 29EO: lista de triangulos escrita directamente (antes push_back indice a indice: ~20 % del hilo de la GPU con las tiras del terreno)
        {
            const uint32_t* in = idx.data();
            size_t n = 0;
            switch (prim)
            {
                case 4: n = (nidx / 3) * 3; break;
                case 5: case 6: n = nidx >= 3 ? (size_t)(nidx - 2) * 3 : 0; break;
                default: n = (size_t)(nidx / 4) * 6; break;
            }
            el.resize(n);
            uint32_t* o = el.data();
            switch (prim)
            {
                case 4: std::memcpy(o, in, n * 4); break;
                case 5: for (uint32_t i = 1; i + 1 < nidx; i++) { o[0] = in[0]; o[1] = in[i]; o[2] = in[i + 1]; o += 3; } break;
                case 6: for (uint32_t i = 0; i + 2 < nidx; i++) { const uint32_t q = i & 1; o[0] = in[i]; o[1] = in[i + 1 + q]; o[2] = in[i + 2 - q]; o += 3; } break;   // 30AN: en las tiras, los impares van al reves (mismo sentido de giro para todos)
                default: for (uint32_t i = 0; i + 3 < nidx; i += 4) { o[0] = in[i]; o[1] = in[i + 1]; o[2] = in[i + 2]; o[3] = in[i]; o[4] = in[i + 2]; o[5] = in[i + 3]; o += 6; } break;
            }
        }
        if (icache && !idyn && el.size() >= 3 && !GpuShadowOverlaps(ia0, inb))   // 29FX/29FY: si el dibujo lee una zona copiada, sin guardar
        {   // 29FL: se guarda (16 bits si el mayor indice cabe) con la copia de los bytes originales para comparar la proxima vez
            glr::g_idxMiss++;
            static uint32_t lastReset = 0xFFFFFFFFu, noNewUntil = 0;
            const bool u16 = mx < 0xFFFFu;
            const size_t bytes = el.size() * (u16 ? 2 : 4);
            size_t o = (glr::g_idxOff + 3) & ~(size_t)3;
            const bool fits = o + bytes <= glr::g_idxCap && glr::g_idxRawOff + inb <= glr::g_idxRaw.size();
            if (!fits && g_softFrame >= noNewUntil && bytes <= glr::g_idxCap / 8)
            {   // lleno: se vacia (esperando a la GPU). Si se llena dos veces en menos de 60 fotogramas, la escena no cabe: 600 fotogramas
                // sin entradas nuevas (las guardadas siguen sirviendo hasta el siguiente vaciado)
                if (lastReset != 0xFFFFFFFFu && g_softFrame - lastReset < 60) { noNewUntil = g_softFrame + 600; glr::g_idxFull++; }
                else { glr::IdxCacheReset(); lastReset = g_softFrame; o = 0; }
            }
            if (o + bytes <= glr::g_idxCap && glr::g_idxRawOff + inb <= glr::g_idxRaw.size() && g_softFrame >= noNewUntil)
            {
                uint8_t* dst = glr::g_idxMap + o;
                if (u16) { uint16_t* d16 = (uint16_t*)dst; for (size_t i = 0; i < el.size(); i++) d16[i] = (uint16_t)el[i]; }
                else std::memcpy(dst, el.data(), bytes);
                std::memcpy(glr::g_idxRaw.data() + glr::g_idxRawOff, g_base + ia0, inb);
                glr::IdxCacheE& e = glr::g_idxCache[ikey];
                e.off = (uint32_t)o; e.n = (uint32_t)el.size(); e.mn = mn; e.mx = mx; e.rawOff = (uint32_t)glr::g_idxRawOff; e.rawN = inb; e.u16 = u16; e.dyn = false;
                if (glr::GpuLigero()) { e.gen = LockGenOf(ia0, inb); e.samp = IdxSamp(ia0, inb); e.frame = e.since = glr::g_frameNo; e.verFot = 0; }   // 30FE
                glr::g_idxOff = o + bytes; glr::g_idxRawOff += (inb + 3) & ~3u;
                isrcS = {glr::g_idxArena, e.off, e.n, u16}; isrc = &isrcS; terRaw = glr::g_idxRaw.data() + e.rawOff;
            }
        }
        }
        // 23AT: correccion de medio pixel D3D9 para rectangulos de 3/6 indices (ver mas abajo): la CPU calcula esos pocos vertices
        // solo para decidir, y el shader de la GPU suma el desplazamiento. Asi TODOS los dibujos usan la misma aritmetica: con
        // rectangulos por la CPU y texto por la GPU, la profundidad salia distinta en el ultimo bit y la prueba GEQUAL descartaba
        // el texto encima de un boton (el "Si" del cuadro de nueva partida no se veia).
        float halfOff = 0.0f;
        static const int hpMode = [] { const char* e = std::getenv("OBLIVION_HALFPIX"); return e ? std::atoi(e) : 1; }();
        if ((nidx == 6 || nidx == 3) && hpMode == 3)   // 29CQ: la heuristica antigua (CPU ejecuta el VS) solo en su modo
        {
            bool half = true;
            Exec Eh; std::memset((void*)&Eh, 0, sizeof Eh);
            for (uint32_t i = 0; i < nidx && half; i++)
            {
                InitExec(Eh, regs, true);
                readIdx(); Eh.r[0].v[0] = (float)idx[i];
                RunShader(Eh, vs);
                Vtx hv; const V4& p = Eh.out[62];
                Project(hv, p.v[0], p.v[1], p.v[2], p.v[3]);
                float fx = hv.x - std::floor(hv.x), fy = hv.y - std::floor(hv.y);
                if (std::fabs(fx - 0.5f) > 0.02f || std::fabs(fy - 0.5f) > 0.02f) half = false;
            }
            if (half) halfOff = 0.5f;
        }
        {   // 24BS: como Xenia, el medio pixel depende de PA_SU_VTX_CNTL.pix_center (0x2302 bit 0): 0 = centros de pixel en .0
            // (Direct3D 9) -> +0,5 a TODOS los dibujos; 1 = estilo OpenGL -> nada. Antes se adivinaba solo en rectangulos.
            // OBLIVION_HALFPIX: 1 (por defecto) registro; 3 heuristica antigua; 0 nunca; 2 siempre en rectangulos.
            static const int hp = [] { const char* e = std::getenv("OBLIVION_HALFPIX"); return e ? std::atoi(e) : 1; }();
            if (hp == 1) halfOff = (regs[0x2302] & 1) == 0 ? 0.5f : 0.0f;
            else if (hp == 0) halfOff = 0.0f; else if (hp == 2 && (nidx == 6 || nidx == 3)) halfOff = 0.5f;
        }
        glr::g_msVert += std::chrono::duration<double, std::milli>(RClk::now() - tg0).count();
        glr::g_failWhy = nullptr;
        if (mx - mn < (1u << 22)) { glr::g_idxSrc = isrc; glr::g_terClave = ikey; glr::g_terRaw = terRaw; if (glr::DrawVS(regs, vs, ps, el, mn, mx, canClip, halfOff)) return; }
        glr::g_idxSrc = nullptr;
        {   // 29ED: por que un dibujo no fue por la GPU (contador por motivo; se resume cada 300)
            static std::map<std::string, long> why; static long nw = 0;
            why[mx - mn >= (1u << 22) ? "indices muy separados" : (glr::g_failWhy ? glr::g_failWhy : "?")]++;
            if (++nw % 300 == 1) { std::fprintf(stderr, "[gpuvs] %ld dibujos a la CPU; motivos:", nw); for (auto& w : why) std::fprintf(stderr, " %s=%ld", w.first.c_str(), w.second); std::fprintf(stderr, " (ultimo: n=%u prim=%u)\n", nidx, prim); }
        }
    }
    readIdx();   // 29FL: el camino de la CPU necesita los indices
    static std::vector<Vtx> uv; Reusa(uv);
    static std::vector<uint32_t> uniq, remap; Reusa(uniq); Reusa(remap);
    auto posOf = [&](uint32_t v) -> uint32_t { return remap.empty() ? (uint32_t)(std::lower_bound(uniq.begin(), uniq.end(), v) - uniq.begin()) : remap[v]; };
    {
        // vertices unicos (las mallas indexadas repiten indices) calculados en varios hilos
        auto tv0 = RClk::now();
        uint32_t mx = 0; for (uint32_t v : idx) mx = std::max(mx, v);
        if (mx < (1u << 22))
        {   // sin ordenar: tabla de indice -> posicion unica
            remap.assign((size_t)mx + 1, 0xFFFFFFFFu);
            for (uint32_t v : idx) if (remap[v] == 0xFFFFFFFFu) { remap[v] = (uint32_t)uniq.size(); uniq.push_back(v); }
        }
        else
        {
            uniq = idx;
            std::sort(uniq.begin(), uniq.end());
            uniq.erase(std::unique(uniq.begin(), uniq.end()), uniq.end());
        }
        uv.resize(uniq.size());
        auto shade = [&](size_t a, size_t b)
        {
            Exec Ev; std::memset((void*)&Ev, 0, sizeof Ev);
            for (size_t u = a; u < b; u++)
            {
                InitExec(Ev, regs, true);
                Ev.r[0].v[0] = (float)uniq[u];
                RunShader(Ev, vs);
                const V4& p = Ev.out[62];
                Project(uv[u], p.v[0], p.v[1], p.v[2], p.v[3]);
                for (int k = 0; k < 16; k++) uv[u].i[k] = Ev.out[k];
            }
        };
        int nt = (g_threads >= 2 && uniq.size() >= 256 && g_vdiag <= 0 && !g_capNow) ? g_threads : 1;
        if (nt == 1) shade(0, uniq.size());
        else
        {
            std::vector<std::thread> th;
            for (int t = 1; t < nt; t++) th.emplace_back(shade, uniq.size() * t / nt, uniq.size() * (t + 1) / nt);
            shade(0, uniq.size() / nt);
            for (auto& t : th) t.join();
        }
        glr::g_msVert += std::chrono::duration<double, std::milli>(RClk::now() - tv0).count();
    }
    // camino rapido de la GPU: sin copiar los vertices por indice, siempre que no haga falta recortar contra la camara
    bool fast = useGL && !g_capNow && (prim == 4 || prim == 5 || prim == 6 || prim == 13);
    static std::vector<uint32_t> emap; Reusa(emap);
    if (fast)
    {
        if (canClip) for (const Vtx& v : uv) if (!(v.c[3] > 0.1f)) { fast = false; break; }
        if (fast)
        {
            emap.resize(nidx);
            for (uint32_t i = 0; i < nidx; i++) emap[i] = posOf(idx[i]);
        }
    }
    auto expand = [&]() { verts.resize(nidx); for (uint32_t i = 0; i < nidx; i++) verts[i] = uv[posOf(idx[i])]; };
    if (!fast) expand();
    // 30AP: si el medio pixel ya se ha sumado en Project (cpuHalf: pasadas del bloom), aqui no: la coordenada ,498 pasaba la prueba de
    // abajo y se sumaba otro medio; con un pixel entero de mas, la primera fila y columna se quedaban sin dibujar (restos de otra imagen
    // que el desenfoque convertia en un resplandor pegado al borde de arriba y al izquierdo; partida 35).
    if ((nidx == 6 || nidx == 3) && cpuHalf == 0.0f)
    {   // Convención D3D9: los rectángulos de pantalla vienen desplazados -0.5 px (de -0.5 a 1023.5). Con centros de píxel en +0.5
        // la última fila/columna quedaba fuera (regla de relleno) y conservaba datos viejos: franjas en el borde derecho e inferior.
        bool half = true;
        for (uint32_t i = 0; i < nidx && half; i++)
        {
            const Vtx& hv = fast ? uv[emap[i]] : verts[i];
            float fx = hv.x - std::floor(hv.x), fy = hv.y - std::floor(hv.y);
            if (std::fabs(fx - 0.5f) > 0.02f || std::fabs(fy - 0.5f) > 0.02f) half = false;
        }
        if (half) { if (fast) for (Vtx& v : uv) { v.x += 0.5f; v.y += 0.5f; } else for (uint32_t i = 0; i < nidx; i++) { verts[i].x += 0.5f; verts[i].y += 0.5f; } }
    }
    {   // (diagnostico) OBLIVION_RECTLOG=1: limites de cada rectangulo de pantalla, una vez por shader de pixeles
        static const bool lg = std::getenv("OBLIVION_RECTLOG") != nullptr; static std::set<uint64_t> vis;
        if (lg && (nidx == 6 || nidx == 3) && vis.size() < 200)
        {
            float a = 1e9f, b = 1e9f, c = -1e9f, d = -1e9f; for (uint32_t i = 0; i < nidx; i++) { const Vtx& hv = fast ? uv[emap[i]] : verts[i]; a = std::min(a, hv.x); b = std::min(b, hv.y); c = std::max(c, hv.x); d = std::max(d, hv.y); }
            if (vis.insert(((uint64_t)glr::HashV(ps) << 32) ^ (uint64_t)(int64_t)(c * 7 + d)).second) std::fprintf(stderr, "[rect] ps %08X n %u: x %.4f..%.4f y %.4f..%.4f formato %u cpuHalf %.3f vtx %X recorte %08X %08X\n", glr::HashV(ps), nidx, a, c, b, d, (regs[0x2001] >> 16) & 0xF, cpuHalf, regs[0x2302], regs[0x2081], regs[0x2082]);
        }
    }
    if (g_capNow)
    {
        g_bb[0] = g_bb[1] = 1e9f; g_bb[2] = g_bb[3] = -1e9f;
        if ((ps.size() == 9 && nidx == 3) || (nidx == 6 && prim == 4 && g_drawId >= 133 && g_drawId <= 143))
            for (uint32_t i = 0; i < nidx; i++)
                std::fprintf(stderr, "[cap-rect] id=%u v%u idx=%u pos=%.1f,%.1f,%.3f  i0=%.4f %.4f %.4f %.4f  i1=%.4f %.4f\n", (unsigned)g_drawId, i, (unsigned)idx[i], verts[i].x, verts[i].y, verts[i].z,
                             verts[i].i[0].v[0], verts[i].i[0].v[1], verts[i].i[0].v[2], verts[i].i[0].v[3], verts[i].i[1].v[0], verts[i].i[1].v[1]);
        for (uint32_t i = 0; i < nidx; i++) { g_bb[0] = std::min(g_bb[0], verts[i].x); g_bb[1] = std::min(g_bb[1], verts[i].y); g_bb[2] = std::max(g_bb[2], verts[i].x); g_bb[3] = std::max(g_bb[3], verts[i].y); }
    }
    g_vertMs = std::chrono::duration<double, std::milli>(RClk::now() - g_drawStart).count();
    if (fast)
    {
        static std::vector<uint32_t> el; Reusa(el); el.reserve(nidx * 2);
        switch (prim)
        {
            case 4: for (uint32_t i = 0; i + 2 < nidx; i += 3) { el.push_back(emap[i]); el.push_back(emap[i + 1]); el.push_back(emap[i + 2]); } break;
            case 5: for (uint32_t i = 1; i + 1 < nidx; i++) { el.push_back(emap[0]); el.push_back(emap[i]); el.push_back(emap[i + 1]); } break;
            case 6: for (uint32_t i = 0; i + 2 < nidx; i++) { el.push_back(emap[i]); el.push_back(emap[i + 1]); el.push_back(emap[i + 2]); } break;
            default: for (uint32_t i = 0; i + 3 < nidx; i += 4) { el.push_back(emap[i]); el.push_back(emap[i + 1]); el.push_back(emap[i + 2]); el.push_back(emap[i]); el.push_back(emap[i + 2]); el.push_back(emap[i + 3]); } break;
        }
        int ni = 0;
        for (const Vtx& v : uv) for (int k = 15; k >= ni; k--) { bool nz = false; for (int j = 0; j < 4; j++) if (v.i[k].v[j] != 0) nz = true; if (nz) { ni = k + 1; break; } }
        if (ni > glr::kMaxAttr) { WARN("el shader usa %d interpolantes; la GPU solo recibe %d\n", ni, glr::kMaxAttr); ni = glr::kMaxAttr; }
        if (glr::DrawIdx(regs, ps, uv.data(), uv.size(), el, ni)) return;
        {   // 24CM: con la GPU activa, un dibujo que no pudo ir ni por DrawVS ni por DrawIdx se pierde (va al rasterizador por CPU)
            static int nf = 0; if (nf++ < 40 || nf % 500 == 0) std::fprintf(stderr, "[glfail] dibujo perdido en GL: ps=%08X vs=%08X prim=%u n=%u (fallo n.%d) motivo=%s\n", glr::HashV(ps), glr::HashV(vs), prim, nidx, nf, glr::g_failWhy ? glr::g_failWhy : "?");
        }
        expand();
    }
    // 1b) presupuesto de tiempo: las pasadas grandes (pantalla completa o mallas grandes) se omiten enteras si el
    //     fotograma ya agotó su tiempo; los cuadrados pequeños de interfaz y texto no se tocan
    // los "clears" (pantalla completa con shader trivial, o escritura de profundidad con funcion SIEMPRE) nunca se omiten:
    // si se pierde el borrado de profundidad previo a la interfaz, la interfaz falla el test contra la escena 3D
    const bool isClear = ps.size() <= 20 || (((regs[0x2200] >> 4) & 7) == 7 && (regs[0x2200] & 4));
    if (!useGL && !isClear && (prim == 8 || nidx > 12) && OverBudget())
    {
        float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
        for (uint32_t i = 0; i < nidx; i++) { x0 = std::min(x0, verts[i].x); x1 = std::max(x1, verts[i].x); y0 = std::min(y0, verts[i].y); y1 = std::max(y1, verts[i].y); }
        double area = (double)(std::min(x1, 1280.0f) - std::max(x0, 0.0f)) * (std::min(y1, 720.0f) - std::max(y0, 0.0f));
        if (area > 40000) { g_skipped++; return; }
    }
    // 2) ensamblado de primitivas
    // los triángulos se acumulan y se rasterizan por bandas de filas, una banda por hilo (el orden dentro de cada banda se conserva)
    struct Tri { const Vtx *a, *b, *c; };
    static std::vector<Tri> tris; Reusa(tris); tris.reserve(nidx);
    static std::vector<Vtx> extra; Reusa(extra); extra.reserve(nidx / 3 + 1);
    static std::deque<Vtx> clipStore; clipStore.clear();
    const float kEps = 0.1f;
    auto tri = [&](const Vtx& a, const Vtx& b, const Vtx& c)
    {
        if (!canClip || (a.c[3] > kEps && b.c[3] > kEps && c.c[3] > kEps)) { tris.push_back({&a, &b, &c}); return; }
        if (a.c[3] <= kEps && b.c[3] <= kEps && c.c[3] <= kEps) return;       // todo detras de la camara
        const Vtx* in[3] = {&a, &b, &c};
        const Vtx* poly[4]; int n = 0;
        for (int k = 0; k < 3; k++)
        {
            const Vtx* cur = in[k]; const Vtx* nxt = in[(k + 1) % 3];
            float dc = cur->c[3] - kEps, dn = nxt->c[3] - kEps;
            if (dc >= 0) poly[n++] = cur;
            if ((dc >= 0) != (dn >= 0) && n < 4)
            {
                float t = dc / (dc - dn);
                clipStore.emplace_back();
                Vtx& nv = clipStore.back();
                for (int k2 = 0; k2 < 16; k2++) for (int j = 0; j < 4; j++) nv.i[k2].v[j] = cur->i[k2].v[j] + t * (nxt->i[k2].v[j] - cur->i[k2].v[j]);
                float c4[4]; for (int j = 0; j < 4; j++) c4[j] = cur->c[j] + t * (nxt->c[j] - cur->c[j]);
                Project(nv, c4[0], c4[1], c4[2], c4[3]);
                poly[n++] = &nv;
            }
        }
        if (n >= 3) tris.push_back({poly[0], poly[1], poly[2]});
        if (n == 4) tris.push_back({poly[0], poly[2], poly[3]});
    };
    switch (prim)
    {
        case 4: for (uint32_t i = 0; i + 2 < nidx; i += 3) tri(verts[i], verts[i + 1], verts[i + 2]); break;
        case 5: for (uint32_t i = 1; i + 1 < nidx; i++) tri(verts[0], verts[i], verts[i + 1]); break;
        case 6: for (uint32_t i = 0; i + 2 < nidx; i++) tri(verts[i], verts[i + 1], verts[i + 2]); break;
        case 13: for (uint32_t i = 0; i + 3 < nidx; i += 4) { tri(verts[i], verts[i + 1], verts[i + 2]); tri(verts[i], verts[i + 2], verts[i + 3]); } break;
        case 8:
            for (uint32_t i = 0; i + 2 < nidx; i += 3)
            {
                // el cuarto vertice es el opuesto a v1: v3 = v0 + v2 - v1
                Vtx d = verts[i];
                d.x = verts[i].x + verts[i + 2].x - verts[i + 1].x; d.y = verts[i].y + verts[i + 2].y - verts[i + 1].y;
                d.z = verts[i].z + verts[i + 2].z - verts[i + 1].z; d.invw = verts[i].invw;
                for (int j = 0; j < 4; j++) d.c[j] = verts[i].c[j] + verts[i + 2].c[j] - verts[i + 1].c[j];
                for (int k = 0; k < 16; k++) for (int j = 0; j < 4; j++) d.i[k].v[j] = verts[i].i[k].v[j] + verts[i + 2].i[k].v[j] - verts[i + 1].i[k].v[j];
                extra.push_back(d);
                tri(verts[i], verts[i + 1], verts[i + 2]); tri(verts[i], verts[i + 2], extra.back());
            }
            break;
        case 1: break;   // lista de puntos: no se usa en la pantalla de carga
        default: WARN("primitiva %u sin soportar\n", prim); break;
    }
    if (tris.empty()) return;
    if (useGL)
    {
        static std::vector<const Vtx*> v3; Reusa(v3); v3.reserve(tris.size() * 3);
        int ni = 0;
        for (const Tri& t : tris)
            for (const Vtx* v : {t.a, t.b, t.c})
            {
                v3.push_back(v);
                for (int k = 0; k < 16; k++) for (int j = 0; j < 4; j++) if (v->i[k].v[j] != 0) ni = std::max(ni, k + 1);
            }
        if (ni > glr::kMaxAttr) { WARN("el shader usa %d interpolantes; la GPU solo recibe %d\n", ni, glr::kMaxAttr); ni = glr::kMaxAttr; }
        if (glr::Draw(regs, ps, v3, ni)) return;
    }
    int ylo = FBH, yhi = -1; double area = 0;
    for (const Tri& t : tris)
    {
        float x0 = std::min({t.a->x, t.b->x, t.c->x}), x1 = std::max({t.a->x, t.b->x, t.c->x});
        float y0 = std::min({t.a->y, t.b->y, t.c->y}), y1 = std::max({t.a->y, t.b->y, t.c->y});
        if (!std::isfinite(x0 + x1 + y0 + y1)) continue;
        x0 = std::max(x0, 0.0f); x1 = std::min(x1, (float)FBW); y0 = std::max(y0, 0.0f); y1 = std::min(y1, (float)FBH);
        if (x1 <= x0 || y1 <= y0) continue;
        ylo = std::min(ylo, (int)y0); yhi = std::max(yhi, (int)std::ceil(y1));
        area += (double)(x1 - x0) * (y1 - y0);
    }
    if (yhi < ylo) return;
    yhi = std::min(yhi + 1, FBH);
    const bool fh = nidx > g_halfMesh;
    int nt = (g_threads >= 2 && area > 30000 && yhi - ylo >= 8) ? g_threads : 1;
    if (g_dvSucio) { std::fill(g_dvalid.begin(), g_dvalid.end(), 0); g_dvSucio = false; }
    auto band = [&](int a, int b) { for (const Tri& t : tris) Raster(regs, ps, *t.a, *t.b, *t.c, a, b, fh); };
    if (nt == 1) band(ylo, yhi);
    else
    {
        std::vector<std::thread> th;
        int rows = yhi - ylo;
        for (int i = 1; i < nt; i++) th.emplace_back(band, ylo + rows * i / nt, ylo + rows * (i + 1) / nt);
        band(ylo, ylo + rows / nt);
        for (auto& t : th) t.join();
    }
}

// Resolve: copia el color del "EDRAM" (nuestro búfer) a la memoria del invitado como textura tiled 32 bpp.
void SoftResolve(const uint32_t* regs)
{
    if (g_softOff || g_fb.empty()) return;
    {
        static int n = 0;
        if (n++ < 6 || n % 60 == 0)
            std::fprintf(stderr, "[soft] resolve #%d: %u dibujos, %.1f ms en la GPU por software desde el anterior\n", n, g_nDraws, g_msDraws);
        g_nDraws = 0; g_msDraws = 0; g_resolveNo++;
    }
    uint32_t ctrl = regs[0x2318], base = regs[0x2319], pitchH = regs[0x231A], info = regs[0x231B];
    {   static uint32_t seen[16]; static int ns = 0; bool f = false; for (int i = 0; i < ns; i++) f |= seen[i] == ctrl;
        if (!f && ns < 16) { seen[ns++] = ctrl; std::fprintf(stderr, "[resolve] ctrl nuevo %08X (borrar color=%u prof=%u) color_clear=%08X depth_clear=%08X %ux%u info=%08X\n", ctrl, (ctrl >> 8) & 1, (ctrl >> 9) & 1, regs[0x231E], regs[0x231D], pitchH & 0x3FFF, (pitchH >> 16) & 0x3FFF, info); } }
    if ((ctrl & 7) > 3)
    {   // resolve de profundidad: aun no emulado (24CC: diagnostico de a donde va)
        static int nd = 0;
        if (nd++ < 8) std::fprintf(stderr, "[gl] resolve de PROFUNDIDAD omitido: ctrl=%08X destino=%08X pitch/alto=%08X info=%08X (formato %u) depth_info=%08X\n", ctrl, regs[0x2319], regs[0x231A], regs[0x231B], (regs[0x231B] >> 7) & 0x3F, regs[0x2002]);
        return;
    }
    uint32_t pitch = pitchH & 0x3FFF, height = (pitchH >> 16) & 0x3FFF, fmt = (info >> 7) & 0x3F;
    if (glr::g_ok && glr::IsShadowTarget(regs) && glr::g_shFbo && pitch <= (uint32_t)glr::kShW && height <= (uint32_t)glr::kShH)
    {   // 23AV: mapa de sombras (destino float aparte): se queda en la GPU
        uint32_t d = Phys(base & ~0xFFFu);
        static int n = 0; if (n++ < 4) std::fprintf(stderr, "[gl] resolve del mapa de sombras %ux%u formato %u -> %08X\n", pitch, height, fmt, d);
        glr::ResolveRT(d, pitch, height, fmt, info, true);
        return;
    }
    {   // 24CL diagnostico: OBLIVION_RESLOG=1 anota cada resolve de destino/tamano nuevo (para la miniatura de las partidas)
        static const bool rl = std::getenv("OBLIVION_RESLOG") != nullptr;
        static uint64_t seenR[256]; static int nsr = 0;
        uint64_t key = ((uint64_t)base << 24) ^ ((uint64_t)pitch << 12) ^ height;
        bool f = false; for (int i = 0; i < nsr; i++) f |= seenR[i] == key;
        if (rl && !f && nsr < 256) { seenR[nsr++] = key; std::fprintf(stderr, "[reslog] destino=%08X %ux%u formato=%u info=%08X ctrl=%08X fotograma=%u ultimo ps=%08X\n", base, pitch, height, fmt, info, ctrl, g_softFrame, g_lastDraws[(g_lastDrawN - 1) & 31][1]); }
    }
    if (pitch <= 64 && height <= 64) { static int n32 = 0; if (n32++ < 40) { std::fprintf(stderr, "[res32] destino=%08X %ux%u formato=%u info=%08X ctrl=%08X dibujos previos:", base, pitch, height, fmt, info, ctrl); for (int j = 4; j >= 1; j--) { int k = (g_lastDrawN - j) & 31; std::fprintf(stderr, " %08X/%08X/n%u", g_lastDraws[k][0], g_lastDraws[k][1], g_lastDraws[k][2]); } std::fprintf(stderr, "\n"); } }
    if (!pitch || !height || pitch > FBW || height > FBH) { WARN("resolve fuera de rango pitch=%u alto=%u\n", pitch, height); return; }
    { static int nr = 0; if (pitch == 256 && height == 256 && nr++ < 30) std::fprintf(stderr, "[res256] destino=%08X formato=%u info=%08X color_info=%08X ctrl=%08X\n", base, fmt, info, regs[0x2001], ctrl);
      if (pitch == 256 && height == 256) { static int nn = 0; if (++nn % 50 == 0) std::fprintf(stderr, "[res256] total %d (ultimo destino %08X, fotograma %u)\n", nn, base, g_softFrame); }
      if (pitch == 256 && height == 256 && (info & 7) != 2 && glr::g_ok && std::getenv("OBLIVION_DUMPRES"))
      {   // 24CD diagnostico: vuelca de vez en cuando las copias 256x256 (imagen de reflejo del agua) a res_<destino>.ppm
          static int nd = 0; static const uint32_t want = (uint32_t)std::strtoul(std::getenv("OBLIVION_DUMPRES"), nullptr, 16);
          if ((want <= 1 || (base & ~0xFFFu) == want) && nd++ % 5 == 0)
          {
              glr::Readback(pitch, height); char nm[64]; std::snprintf(nm, sizeof nm, "res_%08X.ppm", base);
              if (FILE* fo = std::fopen(nm, "wb")) { std::fprintf(fo, "P6\n%u %u\n255\n", pitch, height); for (uint32_t y = 0; y < height; y++) for (uint32_t x = 0; x < pitch; x++) { const float* q = &g_fb[4 * (y * FBW + x)]; unsigned char rgb[3] = {(unsigned char)(Sat(q[0]) * 255), (unsigned char)(Sat(q[1]) * 255), (unsigned char)(Sat(q[2]) * 255)}; std::fwrite(rgb, 1, 3, fo); } std::fclose(fo); }
          }
      }
      // 29GF: este diagnostico (24CC) estaba SIEMPRE activo: en cada copia 256x256 de ese tipo leia la imagen de la GPU y escribia
      // depthmap.ppm pixel a pixel; en la Switch paraba el juego ~1 s cada vez. Ahora solo con OBLIVION_RES256=1.
      static const bool kRes256 = [] { const char* e = std::getenv("OBLIVION_RES256"); return e && std::atoi(e) == 1; }();
      if (kRes256 && pitch == 256 && height == 256 && (info & 7) == 2) { std::fprintf(stderr, "[res256] dibujos previos:"); for (int j = 12; j >= 1; j--) { int k = (g_lastDrawN - j) & 31; std::fprintf(stderr, " %08X/%08X/n%u", g_lastDraws[k][0], g_lastDraws[k][1], g_lastDraws[k][2]); } std::fprintf(stderr, "\n");
        if (glr::g_ok) { glr::Readback(pitch, height); double sm[4] = {0}, mn[4] = {9, 9, 9, 9}, mx[4] = {-9, -9, -9, -9}; long nb = 0;
          for (uint32_t y = 0; y < height; y++) for (uint32_t x = 0; x < pitch; x++) { const float* q = &g_fb[4 * (y * FBW + x)]; for (int c = 0; c < 4; c++) { sm[c] += q[c]; mn[c] = std::min(mn[c], (double)q[c]); mx[c] = std::max(mx[c], (double)q[c]); } nb++; }
          if (FILE* fo = std::fopen("depthmap.ppm", "wb")) { std::fprintf(fo, "P6\n%u %u\n255\n", pitch, height); for (uint32_t y = 0; y < height; y++) for (uint32_t x = 0; x < pitch; x++) { const float* q = &g_fb[4 * (y * FBW + x)]; unsigned char rgb[3] = {(unsigned char)(Sat(q[0]) * 255), (unsigned char)(Sat(q[1]) * 255), (unsigned char)(Sat(q[3]) * 255)}; std::fwrite(rgb, 1, 3, fo); } std::fclose(fo); }
          std::fprintf(stderr, "[res256] contenido: medio %.3f %.3f %.3f %.3f min %.3f %.3f %.3f %.3f max %.3f %.3f %.3f %.3f\n", sm[0] / nb, sm[1] / nb, sm[2] / nb, sm[3] / nb, mn[0], mn[1], mn[2], mn[3], mx[0], mx[1], mx[2], mx[3]); } } }
    if (fmt != 6 && fmt != 0 && fmt != 14 && fmt != 26 && fmt != 29 && fmt != 32) WARN("resolve a formato %u: se escribe como 8888\n", fmt);
    uint32_t dst = Phys(base & ~0xFFFu);
    if (glr::g_ok)
    {
        if (g_softFrame != g_capFrameSoft) { glr::ResolveRT(dst, pitch, height, fmt, info); return; }   // el resultado se queda en la GPU
        glr::DropRT(dst);
    }
    glr::Readback(pitch, height);
    struct RG { RClk::time_point t = RClk::now(); ~RG() { glr::g_msResolve += std::chrono::duration<double, std::milli>(RClk::now() - t).count(); } } rg;
    struct InvGuard { uint32_t a, b; ~InvGuard() { if (glr::g_ok) glr::Invalidate(a, b); } } invGuard{dst, ((pitch + 31) & ~31u) * ((height + 31) & ~31u) * 8};
    if (g_softFrame == g_capFrameSoft)
    {
        double sr = 0, sg = 0, sb = 0; long n = 0;
        for (uint32_t y = 0; y < height; y += 7) for (uint32_t x = 0; x < pitch; x += 7) { const float* p = &g_fb[4 * (y * FBW + x)]; sr += p[0]; sg += p[1]; sb += p[2]; n++; }
        std::fprintf(stderr, "[cap-resolve] tras dibujo id=%u base=%05X pitch=%u alto=%u fmt=%u ctrl=%08X medio rgb=%.2f %.2f %.2f\n", (unsigned)g_drawId, base >> 12, pitch, height, fmt, ctrl, sr / n, sg / n, sb / n);
    }
    if (g_softFrame == g_capFrameSoft && pitch >= 512)
    {
        char nm[64]; std::snprintf(nm, sizeof nm, "resolve_%u.ppm", (unsigned)g_drawId);
        if (FILE* f = std::fopen(nm, "wb"))
        {
            std::fprintf(f, "P6\n%u %u\n255\n", pitch, height);
            for (uint32_t y = 0; y < height; y++) for (uint32_t x = 0; x < pitch; x++)
            { const float* q = &g_fb[4 * (y * FBW + x)]; unsigned char rgb[3] = {(unsigned char)(Sat(q[0]) * 255), (unsigned char)(Sat(q[1]) * 255), (unsigned char)(Sat(q[2]) * 255)}; std::fwrite(rgb, 1, 3, f); }
            std::fclose(f);
        }
    }
    ResolveWriteMem(dst, pitch, height, fmt, info, g_fb.data(), FBW);
}

// Antes de leer el frontbuffer: si su contenido sigue solo en la GPU, se escribe en memoria.
void GlFlushAddr(uint32_t guestAddr) { if (glr::g_ok) glr::FlushAddr(Phys(guestAddr)); }
// Presentacion asincrona del frontbuffer (ver glr::PresentAsync). OBLIVION_SYNCPRESENT=1 la desactiva.
bool GlPresentAsync(uint32_t guestAddr, uint32_t w, uint32_t h, std::vector<uint32_t>& out, uint32_t& ow, uint32_t& oh)
{
    static const bool off = std::getenv("OBLIVION_SYNCPRESENT") != nullptr;
    ow = oh = 0;
    return !off && glr::g_ok && glr::PresentAsync(Phys(guestAddr), w, h, out, ow, oh);
}
bool GlReadFront(uint32_t guestAddr, uint32_t w, uint32_t h, std::vector<uint32_t>& out) { return glr::g_ok && glr::ReadFront(Phys(guestAddr), w, h, out); }
uint32_t AguaUsedTex(const std::vector<uint32_t>& sh) { return glr::UsedTex(sh); }   // 30GL (agua.cpp)
void GlPresentAsyncReset() { if (glr::g_ok) glr::PresentAsyncReset(); }
bool GlPresentDirect(uint32_t guestAddr, uint32_t w, uint32_t h) { return glr::g_ok && glr::PresentDirect(Phys(guestAddr), w, h); }
void DisplaySubmit(const uint32_t* argb, uint32_t w, uint32_t h);
bool GlShowPixels(const uint32_t* argb, uint32_t w, uint32_t h) { return glr::ShowPixels(argb, w, h); }
bool GlPresentThreaded(uint32_t guestAddr, uint32_t w, uint32_t h) { glr::g_submitFn = DisplaySubmit; return glr::g_ok && glr::PresentThreaded(Phys(guestAddr), w, h); }
void GlDumpColor(const char* fn) { if (glr::g_ok) glr::DumpColor(fn); }
double GlSceneSeconds() { return glr::g_sceneT0.time_since_epoch().count() == 0 ? -1.0 : std::chrono::duration<double>(RClk::now() - glr::g_sceneT0).count(); }

void SoftDraw(const uint32_t* regs, const std::vector<uint32_t>& vs, const std::vector<uint32_t>& ps, uint32_t prim,
              uint32_t nidx, bool autoIdx, uint32_t idxPhys, bool idx32, uint32_t idxEndian)
{
    auto t0 = RClk::now();
    g_drawStart = t0;
    g_gen++;
    g_capNow = g_softFrame == g_capFrameSoft;
    if (g_capNow) { if (g_owner.empty()) g_owner.assign((size_t)FBW * FBH, 0); g_drawId++; }
    g_capText = g_capNow && prim == 4 && nidx > 6 && nidx < 400;
    if (g_capText) { g_capTextN = 0; std::fprintf(stderr, "[texto] ---- dibujo n=%u ps=%zu vs=%zu\n", nidx, ps.size(), vs.size());
        std::fprintf(stderr, "[texto] ps:"); for (uint32_t w : ps) std::fprintf(stderr, " %08X", w); std::fprintf(stderr, "\n");
        std::fprintf(stderr, "[texto] vs:"); for (uint32_t w : vs) std::fprintf(stderr, " %08X", w); std::fprintf(stderr, "\n");
        const uint32_t* c = regs + 0x4800; std::fprintf(stderr, "[texto] tex0: %08X %08X %08X %08X %08X %08X\n", c[0], c[1], c[2], c[3], c[4], c[5]);
        g_vdiag = 10; }
    g_stPix = g_stKill = g_stZ = g_stBlack = 0;
    if (g_capNow && prim == 4 && nidx == 6 && g_drawId >= 133 && g_drawId <= 143) { std::fprintf(stderr, "[cap-rect] ---- id=%u vs=%zu ps=%zu\n", (unsigned)g_drawId, vs.size(), ps.size()); g_vdiag = 14;
        if (g_drawId == 133 || g_drawId == 143)
        {
            uint32_t fb = regs[0x4800 + 2 * 95] & ~3u, ad = Phys(fb) - 32;
            std::fprintf(stderr, "[cap-vb] id=%u fc=%08X %08X base=%08X; 32 palabras desde base-32 (valor float tras swap 8in32 | crudo):\n", (unsigned)g_drawId, regs[0x4800 + 190], regs[0x4800 + 191], fb);
            for (int i = 0; i < 32; i++) { uint32_t r = Raw(ad + 4 * i), sw = Swap(r, 2); float f; std::memcpy(&f, &sw, 4); std::fprintf(stderr, "[cap-vb]  %+d: %08X (%g) crudo %08X%s\n", (i - 8) * 4, sw, f, r, GuestIsCommitted(ad + 4 * i) ? "" : " NOCOMMIT"); }
        }
    }
    if (prim == 4 && nidx == 6 && (vs.size() == 27 || vs.size() == 24))
    {
        static int nvb = 0;
        if (nvb < 16 || nvb % 400 == 0)
        {
            uint32_t fb = regs[0x4800 + 2 * 95] & ~3u, ad = Phys(fb);
            std::fprintf(stderr, "[vbtrace] #%d fotograma=%u vs=%zu base=%08X:", nvb, g_softFrame, vs.size(), fb);
            for (int i = 0; i < 20; i++) std::fprintf(stderr, " %08X", Swap(Raw(ad + 4 * i), 2));
            std::fprintf(stderr, "\n");
        }
        nvb++;
    }
    static int resolves = 0;
    g_diag = g_diagBox = g_resolveNo < 3;
    if (g_diag && prim == 4) g_vdiag = 6;
    if (g_diag) std::fprintf(stderr, "[soft] dibujo prim=%u n=%u blend=%08X mask=%X vte=%X\n", prim, nidx, regs[0x2201], regs[0x2104] & 15, regs[0x2206]);
    (void)resolves;
    {   // 23AU: pasada que proyecta las sombras de los personajes: multiplica la escena (blend DST_COLOR*src) leyendo un mapa
        // de sombras k_32_FLOAT que aun no se genera (no hay destinos de dibujo float ni de 1024x1024) -> saldria negro.
        // Se omite; OBLIVION_SHADOWS=1 la dibuja igualmente.
        // 23AV: ya hay destino float para el mapa de sombras; la omision queda solo con OBLIVION_SHADOWS=0
        static const bool drawShadows = !(std::getenv("OBLIVION_SHADOWS") && std::atoi(std::getenv("OBLIVION_SHADOWS")) == 0);
        if (!drawShadows && (regs[0x2201] & 0xFFFF) == 0x0008)
            for (uint32_t k = 0; k < 8; k++)
            {
                const uint32_t* c = regs + 0x4800 + 6 * k;
                if ((c[0] & 3) == 2 && (c[1] & 63) == 36 && (c[1] & 0xFFFFF000u))
                {
                    static long n = 0; if (n++ % 5000 == 0) std::fprintf(stderr, "[gl] sombras proyectadas omitidas (%ld dibujos; OBLIVION_SHADOWS=0)\n", n);
                    return;
                }
            }
    }
    {   // OBLIVION_SKIPFILE: fichero con hashes hex de vs/ps a omitir (se relee cada 2 s; para depurar)
        static const char* skf = std::getenv("OBLIVION_SKIPFILE");
        if (skf)
        {
            static std::vector<uint32_t> skl, skb; static auto last = RClk::time_point();
            auto now = RClk::now();
            if (now - last > std::chrono::seconds(2))
            {
                last = now; skl.clear(); skb.clear();
                if (FILE* f = std::fopen(skf, "r"))
                {   // "B:xxxxxxxx" = omitir por modo de mezcla (registro 0x2201)
                    char w[64]; while (std::fscanf(f, "%63s", w) == 1) { if (w[0] == 'B' && w[1] == ':') skb.push_back((uint32_t)std::strtoul(w + 2, nullptr, 16)); else skl.push_back((uint32_t)std::strtoul(w, nullptr, 16)); }
                    std::fclose(f);
                }
            }
            for (uint32_t b : skb) if (regs[0x2201] == b) return;
            if (!skl.empty())
            {
                auto fnv = [](const std::vector<uint32_t>& v) { uint32_t h = 2166136261u; for (uint32_t x : v) { h ^= x; h *= 16777619u; } return h; };
                uint32_t hv = fnv(vs), hp = fnv(ps);
                for (uint32_t k : skl) if (k == hv || k == hp) return;
            }
        }
    }
    glr::g_hashVb = g_capNow; glr::g_lastVbHash = 0;
    SoftDrawImpl(regs, vs, ps, prim, nidx, autoIdx, idxPhys, idx32, idxEndian);
    g_diag = false;
    double dms = std::chrono::duration<double, std::milli>(RClk::now() - t0).count();
    if (g_capNow)
    {
        static int lines = 0;
        auto fnv = [](const std::vector<uint32_t>& v) { uint32_t h = 2166136261u; for (uint32_t x : v) { h ^= x; h *= 16777619u; } return h; };
        uint32_t hv = fnv(vs), hp = fnv(ps);
        if (lines++ < 1500)
        {
            std::fprintf(stderr, "[cap] id=%u prim=%u n=%u vs=%08X ps=%08X blend=%08X mask=%X modo=%u z=%08X bbox=(%.0f,%.0f)-(%.0f,%.0f) pix=%ld negros=%ld matados=%ld zfalla=%ld %.0fms vb=%08X@%08X/%u",
                         (unsigned)g_drawId, prim, nidx, hv, hp, regs[0x2201], regs[0x2104] & 15, regs[0x2208] & 7, regs[0x2200], g_bb[0], g_bb[1], g_bb[2], g_bb[3], g_stPix.load(), g_stBlack.load(), g_stKill.load(), g_stZ.load(), dms, glr::g_lastVbHash, glr::g_lastVbAddr, glr::g_lastVbDw);
            for (uint32_t k = 0; k < 8; k++)
            {
                const uint32_t* c = regs + 0x4800 + 6 * k;
                if ((c[0] & 3) == 2 && (c[1] & 0xFFFFF000u)) std::fprintf(stderr, " t%u=f%u@%05X/%ux%u/%s/e%u/sw%03X", k, c[1] & 63, c[1] >> 12, (c[2] & 0x1FFF) + 1, ((c[2] >> 13) & 0x1FFF) + 1, (c[0] >> 31) ? "T" : "L", (c[1] >> 6) & 3, (c[3] >> 1) & 0xFFF);
            }
            std::fprintf(stderr, "\n");
            for (uint32_t k = 0; k < 8; k++)
            {   // 24CD: texturas pequenas (<= 64x64): primeros texeles en bruto
                const uint32_t* c = regs + 0x4800 + 6 * k;
                if ((c[0] & 3) != 2 || !(c[1] & 0xFFFFF000u)) continue;
                uint32_t w = (c[2] & 0x1FFF) + 1, h = ((c[2] >> 13) & 0x1FFF) + 1;
                if (w > 64 || h > 64) continue;
                uint32_t a = Phys(c[1] & 0xFFFFF000u);
                std::fprintf(stderr, "[cap-tex] t%u %ux%u fmt=%u fc=%08X %08X %08X %08X %08X %08X datos:", k, w, h, c[1] & 63, c[0], c[1], c[2], c[3], c[4], c[5]);
                for (int i = 0; i < 8; i++) std::fprintf(stderr, " %08X", Raw(a + 4 * i));
                std::fprintf(stderr, "\n");
                { void WTrapReport(uint32_t); WTrapReport(c[1] & 0xFFFFF000u); }
                { char nm[64]; std::snprintf(nm, sizeof nm, "tex_%08X_%ux%u.bin", c[1] & 0xFFFFF000u, w, h);
                  if (FILE* fo = std::fopen(nm, "wb")) { for (uint32_t i = 0; i < w * h; i++) { uint32_t v = Raw(a + 4 * i); std::fwrite(&v, 4, 1, fo); } std::fclose(fo); } }
            }
            if (hp == 0x81DB2866u)
            {
                const int pts[5][2] = {{700, 250}, {640, 330}, {300, 400}, {900, 500}, {512, 100}};
                for (auto& q : pts)
                {
                    float u = q[0] / 1024.0f, v = q[1] / 600.0f;
                    V4 a0 = SampleTex(regs, 0, u, v), a1 = SampleTex(regs, 1, u, v), a2 = SampleTex(regs, 2, 0.5f, 0.5f);
                    const float* o = &g_fb[4 * (q[1] * FBW + q[0])];
                    std::fprintf(stderr, "[cap-comp] (%d,%d) t0=%.3f %.3f %.3f %.3f  t1=%.3f %.3f %.3f %.3f  t2=%.3f %.3f %.3f %.3f  -> fb=%.3f %.3f %.3f %.3f\n", q[0], q[1],
                                 a0.v[0], a0.v[1], a0.v[2], a0.v[3], a1.v[0], a1.v[1], a1.v[2], a1.v[3], a2.v[0], a2.v[1], a2.v[2], a2.v[3], o[0], o[1], o[2], o[3]);
                }
                for (int k = 0; k < 6; k++) std::fprintf(stderr, "[cap-comp] const-ps c%d = %g %g %g %g\n", k, F(regs[0x4400 + 4 * k]), F(regs[0x4400 + 4 * k + 1]), F(regs[0x4400 + 4 * k + 2]), F(regs[0x4400 + 4 * k + 3]));
            }
            if (hp == 0x8A78BDFFu)
            {
                const float pts[6][2] = {{0.5f, 0.5f}, {0.2f, 0.8f}, {0.3f, 0.9f}, {0.8f, 0.5f}, {0.1f, 0.1f}, {0.6f, 0.8f}};
                for (auto& q : pts) { V4 t = SampleTex(regs, 1, q[0], q[1]); std::fprintf(stderr, "[cap-sonda] id=%u t1(%.1f,%.1f)=%.3f %.3f %.3f %.3f\n", (unsigned)g_drawId, q[0], q[1], t.v[0], t.v[1], t.v[2], t.v[3]); }
                const uint32_t* c = regs + 0x4800 + 6; std::fprintf(stderr, "[cap-sonda] fetch t1: %08X %08X %08X %08X %08X %08X\n", c[0], c[1], c[2], c[3], c[4], c[5]);
            }
            static uint32_t seenH[256]; static int nh = 0;
            for (int w = 0; w < 2; w++)
            {
                uint32_t h = w ? hp : hv; const std::vector<uint32_t>& sh = w ? ps : vs;
                bool f = false; for (int k = 0; k < nh; k++) if (seenH[k] == h) f = true;
                if (f || nh >= 256) continue;
                seenH[nh++] = h;
                std::fprintf(stderr, "[cap-shader] %s %08X:", w ? "pixel" : "vertice", h);
                for (uint32_t x : sh) std::fprintf(stderr, " %08X", x);
                std::fprintf(stderr, "\n");
            }
        }
    }
    g_msDraws += dms; g_frameMs += dms;
    static int slow = 0;
    if (dms > 100 && slow++ < 25)
    {
        auto fnv = [](const std::vector<uint32_t>& v) { uint32_t h = 2166136261u; for (uint32_t x : v) { h ^= x; h *= 16777619u; } return h; };
        std::fprintf(stderr, "[soft] LENTO: dibujo prim=%u n=%u blend=%08X vte=%X: %.0f ms (vertices %.0f ms) pix=%ld matados=%ld zfalla=%ld vs=%08X ps=%08X(%zu) z=%08X",
                     prim, nidx, regs[0x2201], regs[0x2206], dms, g_vertMs, g_stPix.load(), g_stKill.load(), g_stZ.load(), fnv(vs), fnv(ps), ps.size(), regs[0x2200]);
        for (uint32_t k = 0; k < 6; k++)
        {
            const uint32_t* c = regs + 0x4800 + 6 * k;
            if ((c[0] & 3) == 2 && (c[1] & 0xFFFFF000u)) std::fprintf(stderr, " t%u=f%u/%ux%u", k, c[1] & 63, (c[2] & 0x1FFF) + 1, ((c[2] >> 13) & 0x1FFF) + 1);
        }
        std::fprintf(stderr, "\n");
    }
    g_nDraws++;
}

// Se llama en cada intercambio de pantalla (VdSwap): nuevo fotograma, presupuesto de tiempo nuevo.
void SoftFrameStart()
{
    static bool init = false;
    if (!init)
    {
        init = true;
        if (const char* e = std::getenv("OBLIVION_SOFTBUDGET")) g_budgetMs = std::atof(e);
        if (std::getenv("OBLIVION_NOZ")) g_noZ = true;
        if (const char* e = std::getenv("OBLIVION_HALFAREA")) g_halfArea = std::atol(e);
        if (const char* e = std::getenv("OBLIVION_HALFMESH")) g_halfMesh = (uint32_t)std::atol(e);
        if (const char* e = std::getenv("OBLIVION_CAPTURE_FRAME")) g_capFrameSoft = (uint32_t)std::atoi(e);
        unsigned hw = std::thread::hardware_concurrency();
        g_threads = hw >= 4 ? 4 : (hw ? (int)hw : 1);
        if (const char* e = std::getenv("OBLIVION_SOFTTHREADS")) g_threads = std::max(1, std::atoi(e));
        std::fprintf(stderr, "[soft] hilos de rasterizado: %d, presupuesto %.0f ms, profundidad %s\n", g_threads, g_budgetMs, g_noZ ? "desactivada" : "activada");
    }
    if (g_softFrame == g_capFrameSoft && !g_fb.empty())
    {
        glr::Readback(FBW, FBH);
        if (FILE* f = std::fopen("captura_fb.ppm", "wb"))
        {
            std::fprintf(f, "P6\n%d %d\n255\n", FBW, FBH);
            for (size_t i = 0; i < (size_t)FBW * FBH; i++)
                for (int c = 0; c < 3; c++) { float v = g_fb[4 * i + c]; v = v < 0 ? 0 : v > 1 ? 1 : v; std::fputc((int)(v * 255 + 0.5f), f); }
            std::fclose(f);
            std::fprintf(stderr, "[soft] captura_fb.ppm escrita (fotograma %u)\n", g_softFrame);
        }
        if (!g_owner.empty())
            if (FILE* f = std::fopen("captura_dibujos.ppm", "wb"))
            {
                std::fprintf(f, "P6\n%d %d\n255\n", FBW, FBH);
                for (size_t i = 0; i < (size_t)FBW * FBH; i++)
                {
                    uint32_t id = g_owner[i], h = id * 2654435761u;
                    std::fputc(id ? 60 + ((h >> 8) & 0xBF) : 0, f); std::fputc(id ? 60 + ((h >> 16) & 0xBF) : 0, f); std::fputc(id ? 60 + ((h >> 24) & 0xBF) : 0, f);
                }
                std::fclose(f);
                std::fprintf(stderr, "[soft] captura_dibujos.ppm escrita\n");
                const int pts[][2] = {{20, 599}, {100, 599}, {300, 599}, {420, 599}, {600, 599}, {1000, 599}, {20, 598}, {100, 598}, {1023, 165}, {1023, 430}, {1023, 300}, {1022, 165}, {1023, 100}, {1023, 598}, {1023, 599}, {5, 0}, {5, 300}};
                for (auto& q : pts)
                {
                    size_t i = (size_t)q[1] * FBW + q[0];
                    std::fprintf(stderr, "[cap-duenio] (%d,%d) dibujo=%u color=%.2f %.2f %.2f\n", q[0], q[1], (unsigned)g_owner[i], g_fb[4 * i], g_fb[4 * i + 1], g_fb[4 * i + 2]);
                }
            }
    }
    g_dvSucio = true;   // 30FE: con GL/deko casi nunca se rasteriza por software: se limpia al usarlo
    glr::FrameStart();
    g_softFrame++;
    static uint32_t n = 0;
    if (g_skipped && (n++ < 10 || n % 100 == 0)) std::fprintf(stderr, "[soft] fotograma: %.0f ms, %u pasadas grandes omitidas (presupuesto %.0f ms)\n", g_frameMs, g_skipped, g_budgetMs);
    g_frameMs = 0; g_skipped = 0;
}

void SoftRequestCapture(uint32_t ahead) { g_capFrameSoft = g_softFrame + ahead; }
