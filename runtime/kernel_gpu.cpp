// "GPU de pega": consume el búfer circular de órdenes (paquetes PM4) que escribe el Direct3D del
// juego, para que este no crea que la GPU se ha colgado. NO dibuja nada: solo hace lo que el
// juego comprueba desde la CPU:
//   - mover el puntero de lectura del anillo (y escribirlo en la dirección de "write-back"),
//   - escribir las marcas de sincronización (fences: EVENT_WRITE_SHD, MEM_WRITE, COND_WRITE),
//   - ejecutar los búferes indirectos (INDIRECT_BUFFER),
//   - disparar la interrupción gráfica (INTERRUPT y el vsync de 60 Hz).
// Convertir los paquetes de dibujo a la GPU de la Switch queda para la fase gráfica.
#include "repdib.h"   // 30EY
#include "kobj.h"
#include "tapados.h"   // 30DJ
#include "agua.h"   // 30GL
#include "relojr.h"
#ifdef __aarch64__
#include <arm_neon.h>
#endif
#include <unordered_map>
// 30CB: ordenes de la GPU sin trabajo de sobra (OBLIVION_ORDENRAPIDA=0: como antes, para comparar). g_cteEscritas: trozos de 16 registros de
// las constantes de vertices [0] y de pixeles [1] escritos por el juego desde el ultimo dibujo que los miro (todo en el hilo de la GPU)
extern const bool g_rapido; extern uint64_t g_cteEscritas[2];
extern bool g_gk30;   // 30GK (repdib.cpp)
const bool g_rapido = [] { const char* e = std::getenv("OBLIVION_ORDENRAPIDA"); return !(e && std::atoi(e) == 0); }();
uint64_t g_cteEscritas[2] = {~0ull, ~0ull};

#include <atomic>
#include <mutex>
#include <tuple>
#include <map>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <pthread.h>
#ifdef __SWITCH__
#include <switch.h>
void SwitchProfRegister(const char*);   // switch_platform.cpp
void SwitchPinThread(int, const char*);
#endif
#include <thread>
#include <vector>

void WatchdogRegister(uint32_t id, PPCContext* ctx);
void InstallAltStack();
void DisplayStart();
void DisplaySubmit(const uint32_t* argb, uint32_t w, uint32_t h);
void SoftDraw(const uint32_t* regs, const std::vector<uint32_t>& vs, const std::vector<uint32_t>& ps, uint32_t prim,
              uint32_t nidx, bool autoIdx, uint32_t idxPhys, bool idx32, uint32_t idxEndian);
void SoftResolve(const uint32_t* regs);
void SoftFrameStart();
void GlFlushAddr(uint32_t guestAddr);
bool GlPresentAsync(uint32_t guestAddr, uint32_t w, uint32_t h, std::vector<uint32_t>& out, uint32_t& ow, uint32_t& oh);
bool GlReadFront(uint32_t guestAddr, uint32_t w, uint32_t h, std::vector<uint32_t>& out);
void GlPresentAsyncReset();
bool GlPresentDirect(uint32_t guestAddr, uint32_t w, uint32_t h);
bool GlPresentThreaded(uint32_t guestAddr, uint32_t w, uint32_t h);
void DisplayCountFrame();
void DisplaySetGamma(uint32_t idx, uint32_t r10, uint32_t g10, uint32_t b10);
void GpuFrameDone640();
extern void (*g_lowMemEvict)(size_t, uint32_t);   // gpu_soft.cpp (29GN)
extern std::atomic<int> g_dumpRequest;
void GlDumpColor(const char* fn);
double GlSceneSeconds();

thread_local bool t_isGpuThread = false;   // para diagnosticos: el hilo de la GPU emulada

void GpuCopyDrain(); void GpuCopyDrainRing(); void GpuCopySetRing(uint32_t, uint32_t);   // gpu_soft.cpp (29HS)
double GpuCopyDrainMs();   // gpu_soft.cpp (29HU)
// 29HU: reparto del tiempo del hilo de la GPU: esperas WAIT_REG_MEM, avisos (codigo del juego en este hilo) y dibujos
static double g_wrmMs = 0, g_intMs = 0, g_drawMs = 0; static long g_wrmN = 0, g_wrmOk = 0;
namespace
{
constexpr uint32_t kGpuMmio = 0x7FC80000;
constexpr uint32_t kRegWptr = 0x0714;  // CP_RB_WPTR (registro 0x1C5 * 4)

uint32_t g_ringBase = 0, g_ringBytes = 0;       // anillo (dirección virtual con alias de la memoria física)
uint32_t g_wbAddr = 0;                          // write-back del puntero de lectura
uint32_t g_cb = 0, g_cbCtx = 0;                 // callback de interrupción gráfica
uint32_t g_rptr = 0;                            // puntero de lectura (en dwords)
std::atomic<bool> g_started{false};
uint32_t g_frame = 0, g_swaps = 0;
bool g_trace = !std::getenv("OBLIVION_TRACE_GPU") || std::strcmp(std::getenv("OBLIVION_TRACE_GPU"), "0") != 0;  // por defecto activo

// Dirección física de la GPU -> dirección virtual del invitado (alias 0xA0000000, comparte contenido).
inline uint32_t Phys(uint32_t a) { return 0xA0000000u | (a & 0x1FFFFFFFu); }
inline bool Ok(uint32_t a) { return GuestIsCommitted(a); }

uint32_t SwapMode(uint32_t v, uint32_t mode)
{
    switch (mode & 3)
    {
        case 1: return ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);   // 8in16
        case 2: return __builtin_bswap32(v);                                  // 8in32
        case 3: return (v << 16) | (v >> 16);                                 // 16in32
        default: return v;
    }
}

// Escribe como la GPU: valor transformado según el modo de endianness y guardado en orden nativo.
void GpuWrite(uint32_t addrField, uint32_t value)
{
    GpuCopyDrain();   // 29HS: el juego puede reaccionar a esta escritura (valla) reescribiendo vertices que aun se estan copiando
    uint32_t a = Phys(addrField & ~3u);
    if (!Ok(a)) return;
    *(uint32_t*)(g_base + a) = SwapMode(value, addrField & 3);
}

uint32_t g_regsDummy = 0;

struct Cpu
{
    PPCContext ctx{};
    bool ready = false;
};
Cpu g_cpu;

void CallGuest(uint32_t fn, uint32_t r3, uint32_t r4)
{
    if (!fn || !g_cpu.ready) return;
    g_cpu.ctx.r3.u64 = r3;
    g_cpu.ctx.r4.u64 = r4;
    g_cpu.ctx.lr = 0;
    (PPC_LOOKUP_FUNC(g_base, fn))(g_cpu.ctx, g_base);
}

void Interrupt(uint32_t source, uint32_t cpu)
{
    GpuCopyDrain();   // 29HS
    struct T_ { std::chrono::steady_clock::time_point t = std::chrono::steady_clock::now(); ~T_() { g_intMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); } } t_;
    // El manejador de Direct3D borra en una palabra el bit del procesador que atiende la interrupción
    // (número de procesador en KPCR+0x10C): hay que decir en qué "procesador" corre.
    GStore8(g_cpu.ctx.r13.u32 + 268, (uint8_t)cpu);
    static int n = 0;
    if (g_trace && n++ < 3) std::fprintf(stderr, "[gpu] interrupcion fuente=%u\n", source);
    CallGuest(g_cb, source, g_cbCtx);
}

bool Compare(uint32_t func, uint32_t v, uint32_t ref)
{
    switch (func & 7)
    {
        case 0: return false;
        case 1: return v < ref;
        case 2: return v <= ref;
        case 3: return v == ref;
        case 4: return v != ref;
        case 5: return v >= ref;
        case 6: return v > ref;
        default: return true;
    }
}

uint32_t g_opCount[128];
// ---- Estado de la GPU (registros y shaders cargados) para capturar los dibujos ----
uint32_t g_regs[0x8000];
// 29GQ: ¿el dibujo en curso lee [a, a+n)? (constantes de vertices e indices). Lo pregunta GpuShadowAdd desde el hilo del juego: solo hay
// que esperar al dibujo si lee justo esa zona. Los registros no cambian durante un dibujo; quien llama comprueba g_drawSeq despues.
static std::atomic<uint32_t> g_curIdxA{0}, g_curIdxN{0};
}
bool GpuDrawToca(uint32_t a, uint32_t n)
{
    a &= 0x1FFFFFFFu;
    auto pisa = [&](uint32_t b, uint32_t m) { b &= 0x1FFFFFFFu; return b < a + n && a < b + m; };
    if (const uint32_t ia = g_curIdxA.load(std::memory_order_relaxed)) if (pisa(ia, g_curIdxN.load(std::memory_order_relaxed) + 64)) return true;
    for (int k = 0; k < 96; k++)
    {
        const uint32_t c0 = *(volatile uint32_t*)&g_regs[0x4800 + 2 * k], c1 = *(volatile uint32_t*)&g_regs[0x4801 + 2 * k];
        if (k % 3 == 0 && (c0 & 3) == 2) { k += 2; continue; }   // el grupo de 6 palabras es una textura
        if ((c0 & 3) == 3 && pisa(c0 & ~3u, ((c1 >> 2) & 0xFFFFFF) * 4 + 4096)) return true;
    }
    return false;
}
namespace
{
std::vector<uint32_t> g_shader[2];        // microcodigo cargado: [0]=vertices, [1]=pixeles
uint32_t g_shaderHash[2];
uint32_t g_prevRegs[0x8000];
uint32_t g_drawNo = 0, g_capLines = 0, g_capFrame = 300, g_capMaxLines = 2500;
std::vector<uint32_t> g_seenShaders;
// 30CB: copia de n palabras de la memoria del juego a los registros, de una vez (antes palabra a palabra con su cambio de direccion)
static inline void RegCopia(uint32_t* o, uint32_t p, uint32_t n)
{
    const uint32_t f = GFOLD(p);
    if (n > 1 && GFOLD(p + 4 * (n - 1)) != f + 4 * (n - 1)) { for (uint32_t i = 0; i < n; i++) o[i] = GLoad32(p + 4 * i); return; }
    const uint8_t* s = g_base + f; uint32_t i = 0;
#ifdef __aarch64__
    for (; i + 4 <= n; i += 4) vst1q_u8((uint8_t*)(o + i), vrev32q_u8(vld1q_u8(s + 4 * i)));
#endif
    for (; i < n; i++) { uint32_t v; std::memcpy(&v, s + 4 * i, 4); o[i] = __builtin_bswap32(v); }
}
// 30CB: shaders ya leidos, por direccion y tamano. El juego vuelve a cargar los dos en casi cada dibujo: ahora se comparan sus bytes con
// los de la ultima vez (memcmp) y solo si cambian se convierten y se resumen otra vez.
struct ShLeido { std::vector<uint8_t> raw; std::vector<uint32_t> w; uint32_t hash = 0; };
static std::unordered_map<uint64_t, ShLeido> g_shLeidos; static const ShLeido* g_shPuesto[2] = {};
uint32_t Hash32(const std::vector<uint32_t>& v) { uint32_t h = 2166136261u; for (uint32_t x : v) { h ^= x; h *= 16777619u; } return h; }
#define CAP(...) do { if (g_swaps == g_capFrame && g_capLines < g_capMaxLines) { g_capLines++; std::fprintf(stderr, __VA_ARGS__); } } while (0)
uint32_t g_pmLines = 0;
std::atomic<uint32_t> g_waitTimeouts{0};
std::chrono::steady_clock::time_point g_loteT0; bool g_enLote = false;   // 30GS: el lote en curso (g_ringBusyMs no lo lleva hasta acabar)
double g_ringBusyMs = 0;   // tiempo del hilo de la GPU procesando el anillo (el resto espera al juego)
uint32_t g_ibAddr[4], g_ibLen[4];
static const bool g_traceC7 = std::getenv("OBLIVION_VBRACE") != nullptr; static uint32_t g_regSrc[0x400]; static uint64_t g_regStamp[0x400];   // 24BX: paquete que escribio cada constante de vertices
static uint32_t g_ibStk[8][2]; static int g_ibDepthNow = 0;   // 24BX: pila de buferes indirectos en curso
std::atomic<uint32_t> g_ibN{0};
struct GRec { const char* f; uint32_t a[3]; };   // 30FE: se formatea al volcar, no en cada paquete
GRec g_recent[64];
std::atomic<uint32_t> g_recentN{0};
inline void GRecPon(const char* f, uint32_t a = 0, uint32_t b = 0, uint32_t c = 0) { g_recent[g_recentN.fetch_add(1) % 64] = {f, {a, b, c}}; }   // solo enteros, y formato literal
#define GREC(...) GRecPon(__VA_ARGS__)
uint32_t g_trCount[128];
#define GTR(op, lim, ...) do { if (g_trace && g_trCount[op]++ < (lim)) std::fprintf(stderr, __VA_ARGS__); } while (0)

void Execute(uint32_t addr, uint32_t dwords, int depth);

// Posición de un texel 32 bpp en una textura "tiled" de Xenos (algoritmo de XGAddress2DTiledOffset).
// SIN VERIFICAR con imagen real (el juego aun no dibuja): si la imagen sale en mosaico, revisar aqui.
inline uint32_t TiledOffset32(uint32_t x, uint32_t y, uint32_t pitchTexels)
{
    uint32_t w = (pitchTexels + 31) & ~31u, bpp = 2;
    uint32_t macro = ((x >> 5) + (y >> 5) * (w >> 5)) << (bpp + 7);
    uint32_t micro = ((x & 7) + ((y & 0xE) << 2)) << bpp;
    uint32_t off = macro + ((micro & ~0xFu) << 1) + (micro & 0xF) + ((y & 1) << 4);
    return ((off & ~0x1FFu) << 3) + ((y & 16) << 7) + ((off & 0x1C0) << 2) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) + (off & 0x3F);
}

// Lee la "fetch constant" del frontbuffer (6 dwords) y envía el fotograma a la ventana.
void PresentFrame(uint32_t fetchPtr)
{
    static uint32_t info = 0;
    if (!fetchPtr || !Ok(fetchPtr + 24)) return;
    uint32_t d1 = GLoad32(fetchPtr + 4), d2 = GLoad32(fetchPtr + 8);
    uint32_t baseAddr = d1 & 0xFFFFF000u, endian = (d1 >> 6) & 3;
    uint32_t w = (d2 & 0x1FFF) + 1, h = ((d2 >> 13) & 0x1FFF) + 1;
    if (info++ < 3)
        std::fprintf(stderr, "[display] swap: fetch=%08X dw0..5=%08X %08X %08X %08X %08X %08X -> base=%08X %ux%u\n", fetchPtr,
            GLoad32(fetchPtr), d1, d2, GLoad32(fetchPtr + 12), GLoad32(fetchPtr + 16), GLoad32(fetchPtr + 20), baseAddr, w, h);
    if (w < 64 || h < 64 || w > 2048 || h > 2048) return;
    uint32_t src = Phys(baseAddr);
    {   // 22AM diagnostico: OBLIVION_DUMPPRESENT=<s> tambien guarda el destino de dibujo de GL (captura_gl_<s>.ppm)
        static const long dumpAt = [] { const char* e = std::getenv("OBLIVION_DUMPPRESENT"); return e ? std::atol(e) : -1L; }();
        static long nextDump = dumpAt;
        double ts = GlSceneSeconds(); long t = ts < 0 ? -1 : (long)ts;
        if (dumpAt >= 0 && t >= nextDump && nextDump <= dumpAt + 20)
        {
            char fn[64]; std::snprintf(fn, sizeof fn, "captura_gl_%ld.ppm", nextDump); nextDump += 10;
            GlDumpColor(fn);
            std::fprintf(stderr, "[display] destino de dibujo de GL guardado en %s (frontbuffer %08X %ux%u)\n", fn, baseAddr, w, h);
        }
    }
    {   // 22AL: cuanto del fotograma pasa el hilo de la GPU trabajando y cuanto esperando a que el juego le mande comandos
        static int n = 0; static auto tw = std::chrono::steady_clock::now(); static double b0 = 0;
        if (++n % 120 == 0)
        {
            double wall = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tw).count() / 120, busy = (g_ringBusyMs - b0) / 120;
            std::fprintf(stderr, "[hilo gpu] por fotograma (ultimos 120): %.1f ms en total, procesando comandos %.1f ms, esperando al juego %.1f ms\n", wall, busy, wall - busy);
            static double w0 = 0, i0 = 0, d0 = 0, c0 = 0; static long n0 = 0, k0 = 0; const double cm = GpuCopyDrainMs();
            std::fprintf(stderr, "[hilo gpu] reparto por fotograma: dibujos %.1f ms, WAIT_REG_MEM %.1f ms (%.1f esperas, %.1f cumplidas), avisos al juego %.1f ms, esperas a las copias %.1f ms, resto %.1f ms\n",
                         (g_drawMs - d0) / 120, (g_wrmMs - w0) / 120, (g_wrmN - n0) / 120.0, (g_wrmOk - k0) / 120.0, (g_intMs - i0) / 120, (cm - c0) / 120,
                         busy - ((g_drawMs - d0) + (g_wrmMs - w0) + (g_intMs - i0)) / 120);
            w0 = g_wrmMs; i0 = g_intMs; d0 = g_drawMs; c0 = cm; n0 = g_wrmN; k0 = g_wrmOk;
            tw = std::chrono::steady_clock::now(); b0 = g_ringBusyMs;
        }
    }
    // Ruta rapida (22AL): el frontbuffer se lee de la GPU sin esperarla y se muestra el fotograma anterior.
    // Los 3 primeros fotogramas que pueden usarla se comparan con la ruta de memoria; si no coinciden, se desactiva.
    static int nCheck = 0; static bool asyncOk = true;
    static std::vector<uint32_t> glImg;
    // 23AX: presentacion directa en la ventana (blit + swap en la GPU, sin leer el fotograma por la CPU). Solo con OBLIVION_DIRECT=1.
    if (asyncOk && nCheck >= 3 && GlPresentDirect(baseAddr, w, h))
    {
        DisplayCountFrame();
        if (g_dumpRequest.load() && GlReadFront(baseAddr, w, h, glImg)) DisplaySubmit(glImg.data(), w, h);   // "foto": lectura sincrona puntual
        return;
    }
    // 23BA: lectura del fotograma en otro hilo (el de la GPU solo hace un blit)
    if (asyncOk && nCheck >= 3 && GlPresentThreaded(baseAddr, w, h)) return;
    if (asyncOk && nCheck >= 3)
    {
        uint32_t ow, oh;
        if (GlPresentAsync(baseAddr, w, h, glImg, ow, oh))
        {
            if (ow)
            {
                DisplaySubmit(glImg.data(), ow, oh);
            }
            return;
        }
    }
    GlPresentAsyncReset();
    const bool check = asyncOk && nCheck < 3 && GlReadFront(baseAddr, w, h, glImg);
    GlFlushAddr(baseAddr);
    uint32_t span = ((w + 31) & ~31u) * ((h + 31) & ~31u) * 4;
    if (!Ok(src) || !Ok(src + span - 4)) return;
    static std::vector<uint32_t> img;
    img.assign((size_t)w * h, 0);
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++)
            img[y * w + x] = SwapMode(*(uint32_t*)(g_base + src + TiledOffset32(x, y, w)), endian);
    if (check)
    {
        size_t bad = 0;
        for (size_t i = 0; i < img.size(); i++)
            for (int s = 0; s < 32; s += 8)
                if (std::abs((int)((img[i] >> s) & 0xFF) - (int)((glImg[i] >> s) & 0xFF)) > 2) { bad++; break; }
        nCheck++;
        if (bad > img.size() / 100) asyncOk = false;
        std::fprintf(stderr, "[display] comprobacion de la presentacion asincrona %d/3: %zu de %zu pixeles distintos (memoria %08X, GPU %08X) -> %s\n",
                     nCheck, bad, img.size(), img[img.size() / 2], glImg[img.size() / 2], asyncOk ? "ok" : "DESACTIVADA, se usa la ruta de memoria");
    }
    DisplaySubmit(img.data(), w, h);
}

void CaptureDraw(uint32_t op, uint32_t count, uint32_t d)
{
    auto D = [&](uint32_t i) { return i < count ? GLoad32(d + 4 * i) : 0u; };
    uint32_t flags = op == 0x22 ? D(1) : D(0);
    uint32_t prim = flags & 0x3F, srcSel = (flags >> 6) & 3, nidx = flags >> 16, idx32 = (flags >> 11) & 1;
    CAP("[draw] #%u op=%02X prim=%u srcSel=%u idx32=%u n=%u", g_drawNo, op, prim, srcSel, idx32, nidx);
    if (op == 0x22) CAP(" idxdir=%08X idxtam=%08X", D(2), D(3));
    CAP(" vs=%08X ps=%08X\n", g_shaderHash[0], g_shaderHash[1]);
    for (int t = 0; t < 2; t++)
    {
        bool seen = false;
        for (uint32_t h : g_seenShaders) if (h == g_shaderHash[t]) seen = true;
        if (seen || g_shader[t].empty()) continue;
        g_seenShaders.push_back(g_shaderHash[t]);
        CAP("[shader] %s hash=%08X dwords=%zu:", t ? "pixel" : "vertice", g_shaderHash[t], g_shader[t].size());
        for (size_t i = 0; i < g_shader[t].size(); i++) CAP("%s%08X", i % 3 == 0 ? "\n    " : " ", g_shader[t][i]);
        CAP("\n");
    }
    // registros que cambiaron desde el dibujo anterior (estado de render y "fetch constants")
    CAP("[estado]");
    int k = 0;
    for (uint32_t r = 0x2000; r < 0x2400; r++) if (g_regs[r] != g_prevRegs[r]) { CAP(" %04X=%08X", r, g_regs[r]); if (++k % 8 == 0) CAP("\n        "); }
    CAP("\n[fetch]");
    for (uint32_t r = 0x4800; r < 0x4900; r++) if (g_regs[r] != g_prevRegs[r]) { CAP(" %04X=%08X", r, g_regs[r]); if (++k % 8 == 0) CAP("\n       "); }
    CAP("\n");
    if (g_drawNo < 400 || true)
    {   // constantes de vertices (primeras 8) y datos de los buffers de vertices usados
        CAP("[const-vs]");
        for (uint32_t i = 0; i < 32; i++) CAP(" %08X", g_regs[0x4000 + i]);
        CAP(" | c8..c11:"); for (uint32_t i = 32; i < 48; i++) { float f; std::memcpy(&f, &g_regs[0x4000 + i], 4); CAP(" %g", f); }
        CAP(" | vs c252..255:"); for (uint32_t i = 252 * 4; i < 256 * 4; i++) { float f; std::memcpy(&f, &g_regs[0x4000 + i], 4); CAP(" %g", f); }
        if (std::getenv("OBLIVION_CAPVSALL")) { CAP(" | vs c12..c251:"); for (uint32_t i = 12 * 4; i < 252 * 4; i++) { float f; std::memcpy(&f, &g_regs[0x4000 + i], 4); CAP(" %g", f); } }
        CAP("\n[const-ps]");
        for (uint32_t i = 0; i < 80; i++) { float f; std::memcpy(&f, &g_regs[0x4400 + i], 4); CAP(" %g", f); }
        CAP(" | c252..255:");
        for (uint32_t i = 252 * 4; i < 256 * 4; i++) { float f; std::memcpy(&f, &g_regs[0x4400 + i], 4); CAP(" %g", f); }
        CAP("\n");
        for (uint32_t k = 94; k < 96; k++)
        {   // 23BA: bufer de vertices de las fetch constants 94/95 (las que usan los shaders traducidos): hash de TODO el bufer
            uint32_t d0 = g_regs[0x4800 + 2 * k], d1 = g_regs[0x4801 + 2 * k];
            if ((d0 & 3) != 3) continue;
            uint32_t a = Phys(d0 & ~3u), n = (d1 >> 2) & 0xFFFFFF;
            if (!n || n > (4u << 20) || !Ok(a) || !Ok(a + 4 * n - 4)) continue;
            uint32_t h = 2166136261u; for (uint32_t i = 0; i < n; i++) { h ^= GLoad32(a + 4 * i); h *= 16777619u; }
            CAP("[vtxk] k%u dir=%08X dwords=%u hash=%08X:", k, d0 & ~3u, n, h);
            for (uint32_t i = 0; i < n && i < 24; i++) { uint32_t v = GLoad32(a + 4 * i); float f; std::memcpy(&f, &v, 4); CAP(" %g", f); }
            CAP("\n");
        }
        for (uint32_t c = 0; c < 4; c++)
        {
            uint32_t d0 = g_regs[0x4800 + 6 * c], d1 = g_regs[0x4800 + 6 * c + 1];
            if ((d0 & 3) != 3) continue;
            uint32_t a = Phys(d0 & ~3u);
            if (!Ok(a) || !Ok(a + 64)) continue;
            CAP("[vtx] c%u dir=%08X tam=%08X:", c, d0 & ~3u, d1);
            for (int i = 0; i < 16; i++) CAP(" %08X", GLoad32(a + 4 * i));
            CAP("\n");
        }
        if (op == 0x22 && srcSel == 0)
        {
            uint32_t a = Phys(D(2));
            if (Ok(a) && Ok(a + 32)) { CAP("[idx]"); for (int i = 0; i < 8; i++) CAP(" %08X", GLoad32(a + 4 * i)); CAP("\n"); }
        }
    }
    std::memcpy(g_prevRegs, g_regs, sizeof g_regs);
}

// Ejecuta un paquete que empieza en `p` (dwords restantes `left`). Devuelve los dwords consumidos.
// 30EY: orden de repdib.cpp. Si es "repite", se cambian los registros y sombreadores y se dibuja; los registros se devuelven al llegar
// cualquier paquete que no sea otra orden (RepdibRestaura en Packet)
// 30GK (medida): OBLIVION_NSDIB=1 da los ns por dibujo del hilo de la GPU (SoftDraw y repeticion); 2 = alterna GL30GK cada 120 fotogramas
static const int kNsDib = [] { const char* e = std::getenv("OBLIVION_NSDIB"); return e ? std::atoi(e) : 0; }();
static double g_nsT[2]; static long g_nsN[2];
struct NsDib
{
    std::chrono::steady_clock::time_point t;
    NsDib() { if (kNsDib) t = std::chrono::steady_clock::now(); }
    ~NsDib() { if (kNsDib) { g_nsT[g_gk30] += std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t).count(); g_nsN[g_gk30]++; } }
};
static void NsDibFotograma()
{
    static uint32_t f = 0; if (++f % 120) return;
    if (f % 960 == 0) std::fprintf(stderr, "[nsdib] con 30GK %.0f ns por dibujo (%ld), sin %.0f (%ld)\n", g_nsN[1] ? g_nsT[1] / g_nsN[1] : 0.0, g_nsN[1], g_nsN[0] ? g_nsT[0] / g_nsN[0] : 0.0, g_nsN[0]);
    if (f % 960 == 0) g_nsT[0] = g_nsT[1] = 0, g_nsN[0] = g_nsN[1] = 0;
    if (kNsDib == 2) g_gk30 = !g_gk30;
}
static void RepMarca()
{
    const uint32_t v = g_regs[kRepReg];
    RepDibujo* d = RepdibOrden(v, g_regs);
    if (!d) return;
    const uint32_t h0 = g_shaderHash[0], h1 = g_shaderHash[1];
    g_shader[0].swap(*d->vs); g_shader[1].swap(*d->ps); g_shaderHash[0] = d->hv; g_shaderHash[1] = d->hp;
    const NsDib ns_;
    RepdibPon(g_regs);
    if ((g_regs[0x2208] & 7) != 6)
    {
        g_drawNo++;
        g_curIdxA.store(d->idx, std::memory_order_relaxed); g_curIdxN.store(d->nidx * 4, std::memory_order_relaxed);
        if (g_aguaModo) AguaDibujo(g_regs, g_shader[1], g_shaderHash[1], g_shaderHash[0]);   // 30GL
        SoftDraw(g_regs, g_shader[0], g_shader[1], d->prim, d->nidx, d->autoIdx, d->idx, d->idx32, d->endian);
        AguaDibujado();
        if (const uint32_t tg = g_regs[kTapReg]) { g_tapDiag[0]++; if (!g_tapHecho) { g_tapDiag[1]++; TapResultado(tg, 1u << 24); } g_tapHecho = false; }
    }
    g_shader[0].swap(*d->vs); g_shader[1].swap(*d->ps); g_shaderHash[0] = h0; g_shaderHash[1] = h1;
}
uint32_t Packet(uint32_t p, uint32_t left, int depth)
{
    uint32_t hdr = GLoad32(p);
    uint32_t type = hdr >> 30;
    if (g_swaps == 0xFFFFFFFFu && g_pmLines < 900 && type != 2)
    {   // volcado completo de un fotograma (el 300) para estudiar que dibuja el juego
        g_pmLines++;
        uint32_t n = type == 3 ? ((hdr >> 16) & 0x3FFF) + 1 : ((hdr >> 16) & 0x3FFF) + 1;
        std::fprintf(stderr, "[pm4] n%d t%u %s=%02X cnt=%u:", depth, type, type == 3 ? "op" : (type == 0 ? "reg" : "t1"),
            type == 3 ? (hdr >> 8) & 0x7F : hdr & 0x7FFF, n);
        for (uint32_t i = 0; i < n && i < 10 && i < left - 1; i++) std::fprintf(stderr, " %08X", GLoad32(p + 4 + 4 * i));
        std::fprintf(stderr, "\n");
    }
    if (type == 2) return 1;
    if (g_repSucio && !(type == 0 && (hdr & 0x7FFF) == kRepReg)) RepdibRestaura(g_regs);   // 30EY
    if (type == 1)
    {   // 24BX: tipo 1 = dos escrituras de registro (indices de 11 bits). Antes se ignoraba.
        static const bool on = [] { const char* e = std::getenv("OBLIVION_PM4TYPE1"); return !(e && std::atoi(e) == 0); }();
        static std::atomic<long> n1{0}; if (n1++ < 5) std::fprintf(stderr, "[gpu] paquete tipo 1: %04X=%08X %04X=%08X\n", hdr & 0x7FF, left > 1 ? GLoad32(p + 4) : 0, (hdr >> 11) & 0x7FF, left > 2 ? GLoad32(p + 8) : 0);
        if (on && left >= 3) { g_regs[hdr & 0x7FF] = GLoad32(p + 4); g_regs[(hdr >> 11) & 0x7FF] = GLoad32(p + 8); }
        return std::min(left, 3u);
    }
    if (type == 0)
    {
        uint32_t n = ((hdr >> 16) & 0x3FFF) + 1, base = hdr & 0x7FFF; bool one = (hdr >> 15) & 1;
        const uint32_t m = left ? std::min(n, left - 1) : 0;
        static const bool kDiag0 = std::getenv("OBLIVION_FCLOG") || std::getenv("OBLIVION_VB95LOG") || g_traceC7 || !g_rapido;
        if (g_rapido && !one && base + m <= 0x8000) RegCopia(g_regs + base, p + 4, m);
        else for (uint32_t i = 0; i < m; i++) g_regs[(one ? base : base + i) & 0x7FFF] = GLoad32(p + 4 + 4 * i);
        static const bool kVer = std::getenv("OBLIVION_CTEVERIF") != nullptr;   // (prueba) ¿quedan los registros igual que leyendolos uno a uno?
        if (kVer && !one) { static long nr = 0, mal = 0; for (uint32_t i = 0; i < m; i++) { nr++; if (g_regs[(base + i) & 0x7FFF] != GLoad32(p + 4 + 4 * i)) mal++; } static long sig = 0; if (nr > sig) { sig = nr + 50000000; std::fprintf(stderr, "[regverif] %ld registros, %ld mal\n", nr, mal); } }
        if (base < 0x4800 && base + m > 0x4000)
        {   // que trozos de 16 registros de las constantes (vertices 0x4000, pixeles 0x4400) se han escrito
            const uint32_t a = base > 0x4000 ? (base - 0x4000) >> 4 : 0, b = std::min((base + m - 1 - 0x4000) >> 4, 127u);
            for (uint32_t c = a; c <= b; c++) g_cteEscritas[c >> 6] |= 1ull << (c & 63);
        }
        if (base + m > 0x8000) g_cteEscritas[0] = g_cteEscritas[1] = ~0ull;
        if (base == kRepReg && m && g_repActivo) RepMarca();   // 30EY: orden del anillo de repeticion
        // 30CB: lo que sigue recorre el paquete palabra a palabra: solo si toca los registros que mira (avisos a memoria 0x578-0x57F y
        // pantalla 0x1900-0x19FF) o con los diagnosticos. Antes eran 6 vueltas por CADA escritura (22 % del hilo que prepara los dibujos).
        if (!kDiag0 && base + m <= 0x8000 && !(base < 0x580 && base + m > 0x578) && !(base < 0x1A00 && base + m > 0x1900)) return std::min(left, n + 1);
        {   // 24CG diagnostico: escrituras a las fetch constants de las ranuras 4 y 5 (OBLIVION_FCLOG=1)
            static const bool fl = std::getenv("OBLIVION_FCLOG") != nullptr; static int nf = 0;
            if (fl) for (uint32_t i = 0; i < n && i + 1 < left && nf < 400; i++)
            {
                uint32_t r = (one ? base : base + i) & 0x7FFF;
                static uint32_t lastv[2] = {0, 0};
                uint32_t vv = GLoad32(p + 4 + 4 * i); int sl = r == 0x4800 + 6 * 4 + 1 ? 0 : r == 0x4800 + 6 * 5 + 1 ? 1 : -1;
                if (sl >= 0 && vv != 0 && vv != lastv[sl]) { lastv[sl] = vv; nf++; std::fprintf(stderr, "[fclog] dibujo %u ranura %u dword1=%08X (paquete tipo 0 base=%04X n=%u)\n", (unsigned)g_drawNo, (r - 0x4800) / 6, GLoad32(p + 4 + 4 * i), base, n); }
            }
        }
        if (g_traceC7) for (uint32_t i = 0; i < n && i + 1 < left; i++) { uint32_t r = (one ? base : base + i) & 0x7FFF; if (r >= 0x4000 && r < 0x4400) { g_regSrc[r - 0x4000] = p; g_regStamp[r - 0x4000] = g_drawNo; } }
        {   // 23AZ diagnostico: escrituras a los registros de pantalla (DC_*, curva de gamma) 0x1900-0x19FF
            static int ng = 0;
            for (uint32_t i = 0; i < n && i + 1 < left && ng < 80; i++)
            {
                uint32_t r = (one ? base : base + i) & 0x7FFF;
                if (r >= 0x1900 && r < 0x1A00 && r != 0x1925) { ng++; std::fprintf(stderr, "[gpu] registro de pantalla %04X = %08X\n", r, GLoad32(p + 4 + 4 * i)); }
            }
            // 23BC: "scratch writeback": al escribir SCRATCH_REG0-7 (0x578-0x57F) la GPU copia el valor a memoria, en
            // SCRATCH_ADDR (0x1DD) + 4*n. La D3D lo usa para sus avisos (InsertCallback): pone funcion/dato en 0x57C/0x57D, espera
            // (WAIT_REG_MEM) a ver el valor en memoria, lanza INTERRUPT y el manejador (sub_8255C268) lee la funcion de esa memoria
            // y la llama. Sin la copia, el aviso nunca llegaba (p. ej. el contador obj+640 de las bocas no bajaba nunca).
            for (uint32_t i = 0; i < n && i + 1 < left; i++)
            {
                uint32_t r = (one ? base : base + i) & 0x7FFF;
                if (r < 0x578 || r > 0x57F) continue;
                uint32_t sa = g_regs[0x1DD];
                if (!sa) sa = __builtin_bswap32(*(volatile uint32_t*)(g_base + kGpuMmio + 0x1DD * 4));
                if (!sa) continue;
                uint32_t a = Phys(sa & ~3u) + 4 * (r - 0x578);
                GpuCopyDrain();   // 29HS
                if (Ok(a)) GStore32(a, GLoad32(p + 4 + 4 * i));
                static int ns = 0; if (ns++ < 6) std::fprintf(stderr, "[gpu] scratch %u = %08X -> memoria %08X\n", r - 0x578, GLoad32(p + 4 + 4 * i), a);
            }
            // 23AZ: curva de gamma de la pantalla (DC_LUT): 0x1921 = indice, 0x1925 = entrada 10:10:10 (R<<20|G<<10|B), 256 entradas.
            // La consola la aplica al enviar la imagen a la tele; el juego oscurece mucho las sombras con ella.
            static uint32_t lutIdx = 0;
            for (uint32_t i = 0; i < n && i + 1 < left; i++)
            {
                uint32_t r = (one ? base : base + i) & 0x7FFF, v = GLoad32(p + 4 + 4 * i);
                if (r == 0x1921) lutIdx = v & 0xFF;
                else if (r == 0x1925)
                {
                    DisplaySetGamma(lutIdx, (v >> 20) & 0x3FF, (v >> 10) & 0x3FF, v & 0x3FF);
                    if (lutIdx == 255 || (lutIdx & 63) == 0) std::fprintf(stderr, "[gpu] curva de gamma: entrada %u = %u %u %u (de 1023)\n", lutIdx, (v >> 20) & 0x3FF, (v >> 10) & 0x3FF, v & 0x3FF);
                    lutIdx = (lutIdx + 1) & 0xFF;
                }
            }
        }
        {
            static int nv = 0;
            for (uint32_t i = 0; i < n && i + 1 < left && nv < 60 && g_swaps >= 430; i++)
            {
                uint32_t r = (one ? base : base + i) & 0x7FFF;
                if (r == 0x4800 + 190) { nv++; std::fprintf(stderr, "[vb95] paquete=%08X (nivel %d) fc0=%08X fc1(sig)=%08X\n", p, depth, GLoad32(p + 4 + 4 * i), i + 1 < n ? GLoad32(p + 8 + 4 * i) : 0u); }
            }
        }
        return std::min(left, n + 1);
    }
    uint32_t count = ((hdr >> 16) & 0x3FFF) + 1;
    uint32_t op = (hdr >> 8) & 0x7F;
    uint32_t used = std::min(left, count + 1);
    uint32_t d = p + 4;                                   // primer dword de datos
    auto D = [&](uint32_t i) { return i < count ? GLoad32(d + 4 * i) : 0u; };
    g_opCount[op]++;
    switch (op)
    {
        case 0x3F: case 0x37:                             // INDIRECT_BUFFER(_PFD)
        {
            uint32_t base = Phys(D(0)), len = D(1) & 0xFFFFF;
            GREC("IB dir=%08X dwords=%u", D(0), len);
            if (depth == 0) { uint32_t k = g_ibN++ % 4; g_ibAddr[k] = D(0); g_ibLen[k] = len; }
            GTR(0x3F, 25, "[gpu] IB dir=%08X dwords=%u (nivel %d)\n", D(0), len, depth);
            if (depth < 4 && Ok(base) && len) { g_ibStk[depth][0] = base; g_ibStk[depth][1] = len; g_ibDepthNow = depth + 1; Execute(base, len, depth + 1); g_ibDepthNow = depth; }
            break;
        }
        case 0x27:                                        // IM_LOAD: shader desde memoria
        {
            uint32_t t = D(0) & 3, a = Phys(D(0) & ~3u), sz = D(1) & 0xFFFF;
            if (t < 2 && sz && sz < 4096 && Ok(a) && Ok(a + 4 * sz))
            {
                const uint8_t* src = g_base + GFOLD(a);
                if (g_shLeidos.size() > 8192) { g_shLeidos.clear(); g_shPuesto[0] = g_shPuesto[1] = nullptr; }
                ShLeido& e = g_shLeidos[((uint64_t)a << 32) | sz];
                if (!g_rapido || e.raw.size() != 4 * (size_t)sz || std::memcmp(e.raw.data(), src, 4 * (size_t)sz) != 0)
                {
                    g_shPuesto[0] = g_shPuesto[1] = nullptr;
                    e.raw.assign(src, src + 4 * (size_t)sz); e.w.resize(sz);
                    for (uint32_t i = 0; i < sz; i++) { uint32_t v; std::memcpy(&v, e.raw.data() + 4 * i, 4); e.w[i] = __builtin_bswap32(v); }
                    e.hash = Hash32(e.w);
                }
                if (g_shPuesto[t] != &e) { g_shader[t].assign(e.w.begin(), e.w.end()); g_shaderHash[t] = e.hash; g_shPuesto[t] = &e; }
                static const bool kVer = std::getenv("OBLIVION_CTEVERIF") != nullptr;
                if (kVer) { static long ns = 0, mal = 0; bool ok = g_shader[t].size() == sz; for (uint32_t i = 0; ok && i < sz; i++) ok = g_shader[t][i] == GLoad32(a + 4 * i); if (!ok || g_shaderHash[t] != Hash32(g_shader[t])) mal++; if (ns++ % 200000 == 0) std::fprintf(stderr, "[shverif] %ld cargas, %ld mal, %zu distintos\n", ns, mal, g_shLeidos.size()); }
            }
            break;
        }
        case 0x2B:                                        // IM_LOAD_IMMEDIATE: shader dentro del paquete
        {
            uint32_t t = D(0) & 3, sz = D(1);
            if (t < 2 && sz && sz < 4096 && sz + 2 <= count)
            {
                g_shader[t].resize(sz); g_shPuesto[t] = nullptr;
                for (uint32_t i = 0; i < sz; i++) g_shader[t][i] = D(2 + i);
                g_shaderHash[t] = Hash32(g_shader[t]);
            }
            break;
        }
        case 0x22: case 0x36:                             // DRAW_INDX / DRAW_INDX_2
            {   // (prueba 29GN) OBLIVION_TEXEVICTPRUEBA=<n>: cada n dibujos suelta 64 MB de texturas a mitad de fotograma
                static const long every = [] { const char* e = std::getenv("OBLIVION_TEXEVICTPRUEBA"); return e ? std::atol(e) : 0L; }();
                static long nd = 0; if (every && ++nd % every == 0 && g_lowMemEvict) g_lowMemEvict(64u << 20, (nd / every) % 2 ? 2 : 20);
            }
        {
            g_drawNo++;
            if (g_swaps == g_capFrame) CaptureDraw(op, count, d);
            {
                uint32_t flags = op == 0x22 ? D(1) : D(0);
                uint32_t prim = flags & 0x3F, srcSel = (flags >> 6) & 3, nidx = flags >> 16;
                {   // 24BX diagnostico (OBLIVION_VBRACE): ¿el dibujo sale de un bufer indirecto que el juego reescribe mientras tanto?
                    static const uint32_t raceVs = [] { const char* e = std::getenv("OBLIVION_VBRACE"); return e ? (uint32_t)std::strtoul(e, nullptr, 16) : 0u; }();
                    if (raceVs)
                    {
                        uint32_t h = 2166136261u; for (uint32_t x : g_shader[0]) h = (h ^ x) * 16777619u;
                        if (h == raceVs)
                        {
                            static std::atomic<long> nIn{0}, nOut{0}; if (g_ibDepthNow) nIn++; else nOut++;
                            if (g_ibDepthNow)
                            {
                                uint32_t a = g_ibStk[g_ibDepthNow - 1][0], n = g_ibStk[g_ibDepthNow - 1][1];
                                auto hm = [](uint32_t a, uint32_t n) { uint32_t h = 2166136261u; for (uint32_t i = 0; i < n; i++) { h ^= *(uint32_t*)(g_base + a + 4 * i); h *= 16777619u; } return h; };
                                uint32_t h0 = hm(a, n); static std::atomic<int> live{0};
                                if (live < 8) { live++; std::thread([=]() {
                                    static std::atomic<long> nChk{0}, nChg{0}; int ch = -1; const int dl[3] = {300, 2000, 10000};
                                    for (int k = 0; k < 3; k++) { std::this_thread::sleep_for(std::chrono::microseconds(k ? dl[k] - dl[k - 1] : dl[0])); if (hm(a, n) != h0) { ch = dl[k]; break; } }
                                    nChk++; if (ch >= 0) nChg++;
                                    if (ch >= 0 || nChk % 200 == 0) std::fprintf(stderr, "[ibrace] IB %08X (%u dwords): %s (cambiados %ld de %ld)\n", a, n, ch >= 0 ? (ch <= 2000 ? "CAMBIA ENSEGUIDA" : "cambia a los 10 ms") : "estable", nChg.load(), nChk.load());
                                    live--; }).detach(); }
                            }
                            {   // ¿las constantes de las matas que usa este dibujo se escribieron para el (despues del dibujo anterior)?
                                uint32_t ia = op == 0x22 ? Phys(D(2)) : 0; bool i32 = (flags >> 11) & 1; uint32_t mx = 0;
                                if (ia && Ok(ia)) for (uint32_t i = 0; i < nidx; i++) { uint32_t v = i32 ? __builtin_bswap32(*(uint32_t*)(g_base + ia + 4 * i)) : __builtin_bswap16(*(uint16_t*)(g_base + ia + 2 * i)); if (v > mx && v < 1000000) mx = v; }
                                float c7y; std::memcpy(&c7y, &g_regs[0x401D], 4); uint32_t vpi = c7y > 0.5f ? (uint32_t)(c7y + 0.5f) : 1;
                                uint32_t need = 16 + mx / vpi; long stale = 0;
                                for (uint32_t c = 16; c <= need && c < 256; c++) if (g_regStamp[4 * c] + 1 < g_drawNo) stale++;
                                static std::atomic<long> nSt{0}, nTot{0}; nTot++; if (stale) nSt++;
                                static int nl = 0;
                                if (stale && nl++ < 12) std::fprintf(stderr, "[c7] dibujo hierba n=%u max indice %u (%u por mata) -> constantes c16..c%u; %ld VIEJAS (escritas antes del dibujo anterior)\n", nidx, mx, vpi, need, stale);
                                if (nTot % 500 == 0) std::fprintf(stderr, "[c7] %ld de %ld dibujos de hierba usan constantes viejas\n", nSt.load(), nTot.load());
                            }
                            { static int nl = 0; if (nl++ < 3) { std::fprintf(stderr, "[lit] hierba c253..c255:"); for (int k = 253 * 4; k < 256 * 4; k++) { float f; std::memcpy(&f, &g_regs[0x4000 + k], 4); std::fprintf(stderr, " %g", f); } std::fprintf(stderr, "\n"); } }
                            { static int ne = 0; if (ne++ < 3) std::fprintf(stderr, "[endian] hierba: constante de vertices 95 = %08X %08X (endian %u)\n", g_regs[0x4800 + 190], g_regs[0x4801 + 190], g_regs[0x4801 + 190] & 3); }
                            static int nSrc = 0;
                            if (nSrc++ < 6)
                            {
                                float c7y; std::memcpy(&c7y, &g_regs[0x401D], 4);
                                std::fprintf(stderr, "[c7] dibujo hierba n=%u: c7=(%08X %08X %08X %08X) y=%g escrito por paquete en %08X; c16 por %08X, c17 por %08X, c20 por %08X; IB actual %08X\n", nidx,
                                             g_regs[0x401C], g_regs[0x401D], g_regs[0x401E], g_regs[0x401F], c7y, g_regSrc[0x1D], g_regSrc[0x40], g_regSrc[0x44], g_regSrc[0x50], g_ibDepthNow ? g_ibStk[g_ibDepthNow - 1][0] : 0);
                                uint32_t pa = g_regSrc[0x1D];
                                if (pa && Ok(pa)) { std::fprintf(stderr, "[c7]   paquete:"); for (int k = 0; k < 10; k++) std::fprintf(stderr, " %08X", GLoad32(pa + 4 * k)); std::fprintf(stderr, "\n"); }
                            }
                            if ((nIn + nOut) % 500 == 1) std::fprintf(stderr, "[ibrace] dibujos de la hierba: %ld dentro de buferes indirectos, %ld en el anillo\n", nIn.load(), nOut.load());
                        }
                    }
                }
                if ((g_regs[0x2208] & 7) == 6) {
                    if (g_repActivo) ::RepdibResuelve(g_regs);
                    if (g_aguaModo) AguaResuelve(g_regs);   // 30GL
                    SoftResolve(g_regs); }
                else { g_curIdxA.store(op == 0x22 ? D(2) : 0, std::memory_order_relaxed); g_curIdxN.store(nidx * 4, std::memory_order_relaxed);
                struct T_ { RClk::time_point t = RClk::now(); ~T_() { g_drawMs += std::chrono::duration<double, std::milli>(RClk::now() - t).count(); } } t_;
                const NsDib ns_;
                if (g_aguaModo) AguaDibujo(g_regs, g_shader[1], g_shaderHash[1], g_shaderHash[0]);   // 30GL
                SoftDraw(g_regs, g_shader[0], g_shader[1], prim, nidx, op == 0x36 || srcSel == 2,
                              op == 0x22 ? D(2) : 0, (flags >> 11) & 1, op == 0x22 ? D(3) >> 30 : 0); 
                    AguaDibujado();
                    if (const uint32_t tg = g_regs[kTapReg]) { g_tapDiag[0]++; if (!g_tapHecho) { g_tapDiag[1]++; TapResultado(tg, 1u << 24); } g_tapHecho = false; }   // 30DJ: sin consulta cuenta como visible
                    if (g_repMira) ::RepdibDibujo(g_regs, g_shader, g_shaderHash, prim, nidx, op == 0x36 || srcSel == 2, op == 0x22 ? D(2) : 0, (flags >> 11) & 1, op == 0x22 ? D(3) >> 30 : 0);
                }
            }
            break;
        }
        case 0x58:                                        // EVENT_WRITE_SHD: fence
        {
            uint32_t initiator = D(0), value = (initiator >> 31) ? ++g_frame : D(2);
            GREC("FENCE init=%08X dir=%08X valor=%08X", initiator, D(1), value);
            GTR(0x58, 80, "[gpu] FENCE EVENT_WRITE_SHD init=%08X dir=%08X valor=%08X (escrito=%08X)\n", initiator, D(1), D(2), value);
            GpuWrite(D(1), value);
            break;
        }
        case 0x3D:                                        // MEM_WRITE
            GTR(0x3D, 20, "[gpu] MEM_WRITE dir=%08X n=%u d1=%08X\n", D(0), count, D(1));
            for (uint32_t i = 1; i < count; i++) GpuWrite((D(0) & ~3u) + 4 * (i - 1) + (D(0) & 3), D(i));
            break;
        case 0x45:                                        // COND_WRITE
        {
            uint32_t info = D(0), pollAddr = D(1), ref = D(2), mask = D(3), wAddr = D(4), wData = D(5);
            uint32_t v = 0;
            GTR(0x45, 20, "[gpu] COND_WRITE info=%08X pollDir=%08X ref=%08X mask=%08X wDir=%08X wDato=%08X\n", info, pollAddr, ref, mask, wAddr, wData);
            if (info & 0x10) { uint32_t a = Phys(pollAddr & ~3u); if (Ok(a)) v = SwapMode(*(uint32_t*)(g_base + a), pollAddr & 3); }
            if (Compare(info, v & mask, ref)) {
                if (info & 0x100) GpuWrite(wAddr, wData);
            }
            break;
        }
        case 0x3C:                                        // WAIT_REG_MEM: espera acotada
        {
            uint32_t info = D(0), pollAddr = D(1), ref = D(2), mask = D(3);
            GTR(0x3C, 20, "[gpu] WAIT_REG_MEM info=%08X dir=%08X ref=%08X mask=%08X\n", info, pollAddr, ref, mask);
            if (info & 0x10)
            {
                // Espera MUY corta (~0,5 ms): la GPU emulada ejecuta en orden, asi que casi nada
                // queda pendiente; esperar 50 ms por cada condicion imposible dejaba el juego a 5 fps.
                uint32_t v = 0; bool ok = false;
                // 23BH: esperas que nunca se han cumplido (p. ej. la del vblank sobre el scratch 1, que en el port no llega porque
                // el ritmo lo pone nuestro limitador de 60 fps) se comprueban UNA vez, sin perder 0,5 ms en cada una.
                static std::mutex lmu; static std::map<std::pair<uint32_t,uint32_t>, std::pair<long,long>> learned;   // (dir,ref) -> (exitos, fallos)
                int tries = 10;
                { std::lock_guard<std::mutex> lk(lmu); auto& L = learned[{pollAddr, ref}]; if (L.first == 0 && L.second > 50) tries = 1; }
                // 29EO: con OBLIVION_GPUSPIN (por defecto en la Switch) los primeros 0,3 ms se cede el nucleo y se vuelve a mirar enseguida
                // (el juego suele escribir el valor en microsegundos); despues, siestas de 50 us hasta ~0,5 ms. Las que nunca se cumplen
                // (tries == 1) se miran una vez y no duermen.
                static const bool wspin = [] { const char* e = std::getenv("OBLIVION_GPUSPIN"); return !(e && std::atoi(e) == 0); }();
                const auto tw0 = std::chrono::steady_clock::now();
                for (int i = 0; !ok; i++)
                {
                    uint32_t a = Phys(pollAddr & ~3u); v = Ok(a) ? SwapMode(*(uint32_t*)(g_base + a), pollAddr & 3) : 0;
                    ok = Compare(info, v & mask, ref);
                    if (ok || tries == 1) break;
                    const auto el = std::chrono::steady_clock::now() - tw0;
                    if (wspin && el < std::chrono::microseconds(300)) std::this_thread::yield();
                    else if (el < std::chrono::microseconds(800) && i < 2000) std::this_thread::sleep_for(std::chrono::microseconds(50));
                    else break;
                }
                { std::lock_guard<std::mutex> lk(lmu); auto& L = learned[{pollAddr, ref}]; if (ok) L.first++; else L.second++; }
                g_wrmMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tw0).count(); g_wrmN++; if (ok) g_wrmOk++;
                if (!ok)
                {
                    {   // 23BH: resumen de esperas sin cumplir por (direccion, referencia, funcion)
                        static std::mutex mu; static std::map<std::tuple<uint32_t,uint32_t,uint32_t>, std::pair<long,uint32_t>> agg; static auto last = std::chrono::steady_clock::now();
                        std::lock_guard<std::mutex> lk(mu);
                        auto& e = agg[{pollAddr, ref, info}]; e.first++; e.second = v;
                        auto now = std::chrono::steady_clock::now();
                        if (now - last > std::chrono::seconds(10))
                        {
                            last = now;
                            std::fprintf(stderr, "[gpu] esperas sin cumplir (10 s):");
                            for (auto& kv : agg) std::fprintf(stderr, " [dir %08X ref %X func %X: %ldx, valor %X]", std::get<0>(kv.first), std::get<1>(kv.first), std::get<2>(kv.first), kv.second.first, kv.second.second);
                            std::fprintf(stderr, "\n");
                            agg.clear();
                        }
                    }
                    g_waitTimeouts++;
                    static int shown = 0;
                    if (shown++ < 12)
                        std::fprintf(stderr, "[gpu] WAIT_REG_MEM sin cumplir: info=%08X dir=%08X ref=%08X mask=%08X valor=%08X\n", info, pollAddr, ref, mask, v);
                }
            }
            break;
        }
        case 0x54:                                        // INTERRUPT
            GREC("INTERRUPT mask=%08X", D(0));
            for (uint32_t n = 0; n < 6; n++) if (D(0) & (1u << n)) Interrupt(1, n);
            break;
        case 0x64:                                        // XE_SWAP: fin de fotograma
            g_swaps++;
            {   // (prueba 29GP, PC) OBLIVION_FOTMIN=<ms>: duracion minima de cada fotograma, para imitar los fps de la consola
                static const int fm = [] { const char* e = std::getenv("OBLIVION_FOTMIN"); return e ? std::atoi(e) : 0; }();
                static const int fv = [] { const char* e = std::getenv("OBLIVION_FOTVAR"); return e ? std::atoi(e) : 0; }();   // +- ms al azar
                if (fm) { static auto tp = std::chrono::steady_clock::now(); std::this_thread::sleep_until(tp + std::chrono::milliseconds(fm + (fv ? std::rand() % (2 * fv + 1) - fv : 0))); tp = std::chrono::steady_clock::now(); }
            }
            GREC("SWAP #%u", g_swaps);
            GpuCopyDrain();   // 29HS
            GpuFrameDone640();   // 23BB: la GPU ha terminado el fotograma (contador obj+640)
            {   // limite de 60 fotogramas/s (sin vsync real el juego iba a ~110 y quemaba CPU)
                // 29GU: OBLIVION_FPS=20..60 (ventana de configuracion). Con 30 y 20 el motor deko3d presenta cada 2 o 3 refrescos: ahi el
                // periodo es un pelo mas largo que el de la pantalla, para que las imagenes no se acumulen en la cola.
                static const int us = [] {
                    if (std::getenv("OBLIVION_SINTOPE")) return 0;   // 30FC: para medir
                    const char* e = std::getenv("OBLIVION_FPS"); const int f = e ? std::atoi(e) : 60;
                    if (f < 20 || f >= 60) return 16667;
                    return f == 30 ? 33400 : f == 20 ? 50100 : 1000000 / f; }();
                static auto next = std::chrono::steady_clock::now();
                next += std::chrono::microseconds(us);
                auto now = std::chrono::steady_clock::now();
                // 30GZ: tras una imagen lenta, las siguientes pueden ir mas deprisa hasta recuperar lo perdido (como mucho OBLIVION_RITMO_DEUDA
                // fotogramas); antes la cuenta empezaba de cero, la cola de la pantalla no se rellenaba y cada pico era un refresco perdido.
                // Solo a 60 con sincronia vertical: ahi quien pone el tope de verdad es la pantalla. 0 = como antes.
                static const std::chrono::microseconds deuda = [] {
                    const char* v = std::getenv("OBLIVION_DKVSYNC"); const char* e = std::getenv("OBLIVION_RITMO_DEUDA");
                    return std::chrono::microseconds(us == 16667 && !(v && std::atoi(v) == 0) ? (e ? std::max(0, std::min(3, std::atoi(e))) : 2) * us : 0); }();
                if (next > now) std::this_thread::sleep_until(next); else if (now - next > deuda) next = now - deuda;
            }
            PresentFrame(D(1));
            SoftFrameStart();
            if (kNsDib) NsDibFotograma();
            if (g_trace && g_swaps < 10) std::fprintf(stderr, "[gpu] swap #%u\n", g_swaps);
            break;
        default:                                          // dibujo, estado, constantes, etc.: se ignoran
            break;
    }
    return used;
}

void Execute(uint32_t addr, uint32_t dwords, int depth)
{
    uint32_t i = 0;
    while (i < dwords)
    {
        uint32_t n = Packet(addr + 4 * i, dwords - i, depth);
        i += n ? n : 1;
    }
}

uint32_t ReadWptr()
{
    uint32_t v = *(volatile uint32_t*)(g_base + kGpuMmio + kRegWptr);
    uint32_t dw = g_ringBytes / 4;
    if (v >= dw) v = __builtin_bswap32(v);
    return v;
}

void* GpuThread(void*)
{
    InstallAltStack();
    t_isGpuThread = true;
#ifdef __SWITCH__
    {   // 29DC: nucleos del juego (0-2), nunca el del sistema
        u32 c0 = svcGetCurrentProcessorNumber(); Result rc = 0; SwitchPinThread(1, "gpu");   // 29FJ: solo el nucleo 1
        Result rp = svcSetThreadPriority(CUR_THREAD_HANDLE, 59);   // 29DD: turnos repartidos con los hilos del juego
        std::fprintf(stderr, "[gpu] hilo de la GPU: arranca en el nucleo %u -> nucleo 1 (rc=%X), prioridad 59 (rc=%X)\n", c0, rc, rp);
        SwitchProfRegister("gpu");
    }
#endif
    DisplayStart();
#ifdef __SWITCH__
    std::fprintf(stderr, "[gpu] hilo de la GPU: memoria propia\n");
#endif
    uint32_t stackSize = 0x100000, stack = GuestVirtualAlloc(stackSize, 0x10000);
#ifdef __SWITCH__
    std::fprintf(stderr, "[gpu] hilo de la GPU: bucle de comandos\n");
#endif
    g_cpu.ctx.fpscr.loadFromHost();
    g_cpu.ctx.r1.u64 = stack + stackSize - 0x100;
    g_cpu.ctx.r13.u64 = CreateThreadBlock(0x7000, stack, stackSize);
    g_cpu.ready = true;
    WatchdogRegister(0x7000, &g_cpu.ctx);

    auto t0 = std::chrono::steady_clock::now(), lastVsync = t0, lastReport = t0;
    uint32_t lastWptrRaw = 0xFFFFFFFF, polls = 0;
    std::vector<uint32_t> prevRegs(0x10000 / 4, 0);
    int regLog = 0;
    bool seenWptr = false;
    for (;;)
    {
        {   // 23BA: con actividad reciente (comandos en los ultimos 3 ms) se sondea sin dormir (solo yield): el juego espera a la GPU
            // ~38 veces por fotograma y dormir 200 us en cada vuelta sumaba ~13 ms por fotograma. Sin actividad, se duerme 200 us.
            // OBLIVION_GPUSPIN=0 vuelve a dormir siempre.
            static const bool spin = [] { const char* e = std::getenv("OBLIVION_GPUSPIN"); return !(e && std::atoi(e) == 0); }();
            static auto lastAct = std::chrono::steady_clock::now();
            static uint32_t lastSeen = 0xFFFFFFFFu;
            uint32_t wr = *(volatile uint32_t*)(g_base + kGpuMmio + kRegWptr);
            auto tn = std::chrono::steady_clock::now();
            if (wr != lastSeen) { lastSeen = wr; lastAct = tn; }
            if (spin && tn - lastAct < std::chrono::milliseconds(3)) std::this_thread::yield();
            else std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        auto now = std::chrono::steady_clock::now();

        uint32_t raw = *(volatile uint32_t*)(g_base + kGpuMmio + kRegWptr);
        if (raw != lastWptrRaw && g_trace && regLog < 40) { std::fprintf(stderr, "[gpu] WPTR raw=%08X\n", raw); }
        lastWptrRaw = raw;
        if (raw) seenWptr = true;

        if (g_ringBase && g_ringBytes && seenWptr)
        {
            uint32_t wptr = ReadWptr(), dw = g_ringBytes / 4;
            if (wptr < dw)
            {
                bool moved = false;
                auto tb0 = std::chrono::steady_clock::now(); g_loteT0 = tb0; g_enLote = true;
                while (g_rptr != wptr)
                {
                    if (!GuestIsCommitted(g_ringBase + 4 * g_rptr)) { static int nl = 0; if (nl++ < 3) std::fprintf(stderr, "[gpu] el anillo ya no esta en memoria (el juego esta saliendo): no se lee\n"); g_rptr = wptr; break; }   // 29HX
                    uint32_t avail = (wptr >= g_rptr ? wptr : dw) - g_rptr;   // hasta el final del anillo o el WPTR
                    {   // 23AY: paquete que cruza el final del anillo (p. ej. cabecera de IB en la ultima posicion y sus datos al
                        // principio): se copia seguido a una zona propia y se analiza ahi. Antes se leia la memoria que hay
                        // DESPUES del anillo (ceros: "IB dir=00000000"), el analisis se desincronizaba, se perdian las "fences"
                        // siguientes y el juego esperaba 2 s cada vez que el anillo daba la vuelta.
                        uint32_t hdr = GLoad32(g_ringBase + 4 * g_rptr), ty = hdr >> 30;
                        uint32_t need = ty == 2 ? 1 : (ty == 1 ? 3 : ((hdr >> 16) & 0x3FFF) + 2);
                        uint32_t total = (wptr + dw - g_rptr) % dw;
                        if (need > avail && need <= total && need <= 0x4000)
                        {
                            static uint32_t scratch = 0;
                            // 29HX: al salir desde el menu, el juego libera su memoria y con ella esta zona: comprobarla y, si ya no esta, pedir otra
                            if (!scratch || !GuestIsCommitted(scratch) || !GuestIsCommitted(scratch + 0x10000 - 4)) scratch = Phys(GuestVirtualAlloc(0x10000 + 0x1000, 0x1000));
                            if (!scratch || !GuestIsCommitted(scratch)) { g_rptr = wptr; break; }
                            for (uint32_t i = 0; i < need; i++)
                                std::memcpy(g_base + scratch + 4 * i, g_base + g_ringBase + 4 * ((g_rptr + i) % dw), 4);
                            uint32_t usedW = Packet(scratch, need, 0);
                            static int nw = 0; if (nw++ < 3) std::fprintf(stderr, "[gpu] paquete que cruza el final del anillo (%u dwords, %u al final): leido dando la vuelta\n", need, avail);
                            g_rptr = (g_rptr + (usedW ? usedW : 1)) % dw;
                            moved = true;
                            continue;
                        }
                    }
                    auto tpk = std::chrono::steady_clock::now(); uint32_t wt0 = g_waitTimeouts.load();
                    uint32_t used = Packet(g_ringBase + 4 * g_rptr, avail, 0);
                    {   // 23AY: paquetes de primer nivel que tardan mucho (para cazar parones)
                        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tpk).count();
                        static int nl = 0;
                        if (ms > 300 && nl++ < 20)
                        {
                            uint32_t h = GLoad32(g_ringBase + 4 * g_rptr);
                            std::fprintf(stderr, "[gpu] paquete LENTO: %.0f ms, cabecera=%08X (op %02X) d1=%08X d2=%08X, esperas sin cumplir dentro: %u\n", ms, h, (h >> 8) & 0x7F,
                                         GLoad32(g_ringBase + 4 * ((g_rptr + 1) % dw)), GLoad32(g_ringBase + 4 * ((g_rptr + 2) % dw)), g_waitTimeouts.load() - wt0);
                        }
                    }
                    g_rptr = (g_rptr + (used ? used : 1)) % dw;
                    moved = true;
                    // 23AW: el avance se publica tras CADA paquete (antes solo al acabar el lote, ~un fotograma entero): el
                    // juego espera en bucle a que la GPU pase cierta posicion del anillo y no veia progreso hasta el final.
                    static const bool wbEach = [] { const char* e = std::getenv("OBLIVION_WBEACH"); return !(e && std::atoi(e) == 0); }();
                    if (wbEach)
                    {
                        GpuCopyDrainRing();   // 29HS
                        if (g_wbAddr) { uint32_t a = Phys(g_wbAddr); if (Ok(a)) GStore32(a, g_rptr); }
                        *(volatile uint32_t*)(g_base + kGpuMmio + 0x071C) = g_rptr;
                    }
                    // 22AL: el vsync sigue llegando mientras se procesa un fotograma largo (antes solo entre lotes,
                    // y el juego podia quedarse esperando un vblank que no llegaba hasta acabar el fotograma)
                    static const bool vsLoop = [] { const char* e = std::getenv("OBLIVION_VSYNCLOOP"); return e && std::atoi(e) != 0; }();   // OBLIVION_VSYNCLOOP=1 (no mejoro nada medible: desactivado)
                    if (vsLoop)
                    {
                        auto nv = std::chrono::steady_clock::now();
                        if (nv - lastVsync >= std::chrono::microseconds(16667)) { lastVsync = nv; Interrupt(0, 2); }
                    }
                }
                if (moved) g_ringBusyMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tb0).count();
                g_enLote = false;
                if (moved) GpuCopyDrainRing();   // 29HS
                if (moved && g_wbAddr)
                {
                    uint32_t a = Phys(g_wbAddr);
                    if (Ok(a)) GStore32(a, g_rptr);
                }
                *(volatile uint32_t*)(g_base + kGpuMmio + 0x071C) = g_rptr;
            }
        }

        // Vsync a 60 Hz una vez que el anillo está en marcha.
        if (seenWptr && now - lastVsync >= std::chrono::microseconds(16667))
        {
            lastVsync = now;
            Interrupt(0, 2);
        }

        // Diagnóstico: registros de la GPU que el juego escribe (solo con OBLIVION_TRACE_GPU=1).
        if (g_trace && now - lastReport >= std::chrono::milliseconds(200))
        {
            lastReport = now;
            for (uint32_t i = 0; i < 0x10000 / 4 && regLog < 80; i++)
            {
                uint32_t v = *(volatile uint32_t*)(g_base + kGpuMmio + 4 * i);
                if (v != prevRegs[i]) { std::fprintf(stderr, "[gpu] reg 0x%04X = %08X\n", 4 * i, v); prevRegs[i] = v; regLog++; }
            }
            if (++polls % 25 == 0)
            {
                uint32_t wb = 0; if (g_wbAddr && Ok(Phys(g_wbAddr))) wb = GLoad32(Phys(g_wbAddr));
                std::fprintf(stderr, "[gpu] ESTADO rptr=%u wptr=%u writeback=%u swaps=%u esperas-sin-cumplir=%u ops:", g_rptr, ReadWptr(), wb, g_swaps, g_waitTimeouts.load());
                for (int o = 0; o < 128; o++) if (g_opCount[o]) std::fprintf(stderr, " %02X=%u", o, g_opCount[o]);
                std::fprintf(stderr, "\n");
            }
        }
    }
    return nullptr;
}

void StartGpuThread()
{
    if (const char* c = std::getenv("OBLIVION_CAPTURE_FRAME")) g_capFrame = (uint32_t)std::atoi(c);
    bool expected = false;
    if (!g_started.compare_exchange_strong(expected, true)) return;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, HostStackSize(false));
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t th;
    pthread_create(&th, &attr, GpuThread, nullptr);
}
}  // namespace
double GpuRingBusyMsPub() { return g_ringBusyMs; }   // 29IB: para [tiron gl] (lo lee el mismo hilo de la GPU)
void GpuDesMs(double& hilo, double& dibujos)   // 30GS: con el lote en curso (lo llama el hilo de la GPU)
{ hilo = g_ringBusyMs + (g_enLote ? std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g_loteT0).count() : 0); dibujos = g_drawMs; }

// ---- Interfaz con kernel_vd.cpp --------------------------------------------------------------
void GpuSetRing(uint32_t physBase, uint32_t sizeLog2)
{
    g_ringBase = Phys(physBase);
    g_ringBytes = 1u << (sizeLog2 + 3);   // el parámetro es log2 del tamaño en qwords (el WPTR llegó a 2245 dwords > 8 KB)
    {   // 23AY: el juego escribe hasta la posicion ~32760 (dwords): el anillo mide el doble de lo que daba la formula.
        // Con la mitad, al pasar de 16384 el hilo de la GPU dejaba de leer y el juego esperaba 2 s y se "recuperaba" (parones).
        const char* e = std::getenv("OBLIVION_RINGSHIFT");
        int extra = e ? std::atoi(e) : 0;
        g_ringBytes <<= extra;
        std::fprintf(stderr, "[gpu] anillo: parametro log2=%u -> %u bytes (OBLIVION_RINGSHIFT=%d)\n", sizeLog2, g_ringBytes, extra);
    }
    GpuCopySetRing(g_ringBase, g_ringBytes);   // 29HS
    g_rptr = 0;
    std::fprintf(stderr, "[gpu] anillo base=%08X tam=%u bytes\n", g_ringBase, g_ringBytes);
    StartGpuThread();
}
void GpuSetWriteback(uint32_t physPtr) { g_wbAddr = physPtr; std::fprintf(stderr, "[gpu] write-back del RPTR en %08X\n", physPtr); }
void GpuSetCallback(uint32_t cb, uint32_t ctxArg) { g_cb = cb; g_cbCtx = ctxArg; }

// Escribe en `buffer` el paquete XE_SWAP (fin de fotograma) que VdSwap deja para la GPU.
void GpuWriteSwapPacket(uint32_t buffer, uint32_t frontBuffer)
{
    if (!buffer || !Ok(buffer + 0x100)) return;
    // Direct3D reserva 64 dwords para este paquete: se declara de 64 dwords (62+2) para que el
    // relleno no se interprete como paquetes tipo 0 (con 57 ceros, impares, se desalineaba).
    GStore32(buffer + 0x00, (3u << 30) | (62u << 16) | (0x64u << 8));  // type 3, 64 dwords, XE_SWAP
    GStore32(buffer + 0x04, 0x53574150);                               // 'SWAP'
    GStore32(buffer + 0x08, frontBuffer);
    GStore32(buffer + 0x0C, 1280);
    GStore32(buffer + 0x10, 720);
    GStore32(buffer + 0x14, 0);
}

uint32_t GpuSwapCount() { return g_swaps; }

// Vuelca los últimos eventos de la GPU y el estado de Direct3D (se llama cuando Direct3D declara "GPU hung").
void GpuDumpState()
{
    std::fprintf(stderr, "[gpu] === VOLCADO === rptr=%u swaps=%u frame=%u\n", g_rptr, g_swaps, g_frame);
    uint32_t n = g_recentN.load();
    for (uint32_t i = n > 40 ? n - 40 : 0; i < n; i++) { const GRec r = g_recent[i % 64]; char b[120] = ""; if (r.f) std::snprintf(b, sizeof b, r.f, r.a[0], r.a[1], r.a[2]); std::fprintf(stderr, "[gpu] reciente: %s\n", b); }
    std::fprintf(stderr, "[gpu] bloque de fences 03C10020:");
    for (int i = 0; i < 12; i++) std::fprintf(stderr, " %08X", GLoad32(0xA3C10020 + 4 * i));
    std::fprintf(stderr, "\n");
    {   // estado del anillo: WPTR crudo/interpretado y los paquetes que esperan tras RPTR
        uint32_t raw = *(volatile uint32_t*)(g_base + kGpuMmio + kRegWptr);
        std::fprintf(stderr, "[gpu] anillo: WPTR crudo=%08X interpretado=%u rptr=%u (dwords=%u) reg71C=%08X\n",
            raw, ReadWptr(), g_rptr, g_ringBytes / 4, *(volatile uint32_t*)(g_base + kGpuMmio + 0x071C));
        std::fprintf(stderr, "[gpu] anillo desde rptr-8:");
        uint32_t dw = g_ringBytes / 4;
        if (g_ringBase && dw)
            for (uint32_t i = 0; i < 72; i++)
            {
                if (i % 8 == 0) std::fprintf(stderr, "\n   ");
                std::fprintf(stderr, " %08X", GLoad32(g_ringBase + 4 * ((g_rptr + dw - 8 + i) % dw)));
            }
        std::fprintf(stderr, "\n");
    }
    for (int j = 1; j <= 2; j++)
    {   // cola de los dos ultimos IB del anillo y lo que hay justo despues
        uint32_t k = (g_ibN.load() + 4 - j) % 4, a = g_ibAddr[k], len = g_ibLen[k], b = Phys(a);
        if (!a || !Ok(b) || len < 4) continue;
        uint32_t from = len > 96 ? len - 96 : 0;
        std::fprintf(stderr, "[gpu] IB %08X (%u dwords): ultimos %u y 16 siguientes:", a, len, len - from);
        for (uint32_t i = from; i < len + 16; i++)
        {
            if ((i - from) % 8 == 0) std::fprintf(stderr, "\n   ");
            std::fprintf(stderr, " %08X", GLoad32(b + 4 * i));
        }
        std::fprintf(stderr, "\n");
    }
    uint32_t dev = g_cbCtx;
    if (dev && Ok(dev + 20500))
    {
        std::fprintf(stderr, "[gpu] D3D: +0=%08X +8=%08X +10444(wptr)=%08X +14028=%08X +14016=%08X +13572..=%08X %08X %08X %08X +20448=%08X\n",
            GLoad32(dev), GLoad32(dev + 8), GLoad32(dev + 10444), GLoad32(dev + 14028), GLoad32(dev + 14016),
            GLoad32(dev + 13572), GLoad32(dev + 13576), GLoad32(dev + 13580), GLoad32(dev + 13584), GLoad32(dev + 20448));
    }
    if (dev && Ok(dev + 14100))
    {
        std::fprintf(stderr, "[gpu] dispositivo %08X: +10376=%08X +10384=%08X +10396=%08X +10432=%08X +10488=%08X +13536=%08X +13992=%08X +14048=%08X\n",
            dev, GLoad32(dev + 10376), GLoad32(dev + 10384), GLoad32(dev + 10396), GLoad32(dev + 10432), GLoad32(dev + 10488), GLoad32(dev + 13536), GLoad32(dev + 13992), GLoad32(dev + 14048));
        uint32_t p = GLoad32(dev + 10384);
        if (p > 0x1000 && Ok(p)) std::fprintf(stderr, "[gpu] *(+10384)=%08X\n", GLoad32(p));
    }
}

// 23AT: captura de fotograma bajo demanda (orden "captura" de OBLIVION_PADFILE)
void SoftRequestCapture(uint32_t ahead);
void GpuRequestCapture(uint32_t ahead) { g_capFrame = g_swaps + ahead; g_capLines = 0; g_capMaxLines = 200000; SoftRequestCapture(ahead); }

// 29IR: huella de un shader cargado (ya calculada en IM_LOAD): el motor de dibujo la recalculaba en cada dibujo (GetVS / GetProg).
bool GpuShaderHashOf(const std::vector<uint32_t>* v, uint32_t* h)
{
    for (int t = 0; t < 2; t++) if (v == &g_shader[t]) { *h = g_shaderHash[t]; return true; }
    return false;
}
