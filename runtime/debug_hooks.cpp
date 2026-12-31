#include "guest.h"
#include "escalon.h"   // 30FC
#include <cstring>
#include <atomic>
#include <ctime>
// Ganchos de diagnóstico: sustituyen (por ser débiles las originales) funciones del juego
// para registrar lo que ocurre sin tocar el código recompilado.
#include "pide.h"
#include "adelanta.h"   // 30FT
#include "guest.h"
#ifdef NOX_FASES
#include "relojr.h"
#endif
#include <chrono>
#include <cstdio>

extern "C" PPC_FUNC(__imp__sub_82110650);
extern "C" PPC_FUNC(__imp__sub_8255CE38);
extern "C" PPC_FUNC(__imp__sub_82789040);
// 30AA (medida): tiempo del hilo del juego dentro de las esperas a la GPU (dan vueltas: en el PC cuentan como CPU). [cpujuego] lo resta.
thread_local bool t_isGameThread = false; std::atomic<long long> g_gameWaitNs{0};
static thread_local int t_gwDepth = 0;
struct GameWaitScope
{
    std::chrono::steady_clock::time_point t0; bool on;
    GameWaitScope() : on(t_isGameThread && t_gwDepth++ == 0) { if (on) t0 = std::chrono::steady_clock::now(); else if (t_isGameThread) {} }
    ~GameWaitScope() { if (t_isGameThread) { if (on) g_gameWaitNs += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(); t_gwDepth--; } }
};
extern "C" PPC_FUNC(__imp__sub_827890A0);
extern "C" PPC_FUNC(__imp__sub_82789018);
void GpuDumpState();
uint32_t GpuSwapCount();
uint32_t CurrentThreadId();
static uint32_t CurrentThreadIdForDebug() { return CurrentThreadId(); }

// sub_82110650(pool, tamaño, alineación?) = reserva de memoria del juego. Si devuelve 0 lo anotamos.
PPC_FUNC(sub_82110650)
{
    uint32_t pool = ctx.r3.u32, size = ctx.r4.u32, r5 = ctx.r5.u32, lr = (uint32_t)ctx.lr;
    __imp__sub_82110650(ctx, base);
    {   // 24CH: OBLIVION_VTRAP=1 vigila los bloques de 16 KB (bufer de floats FaceGen de 32x32) reservados tras 40 s
        static const bool vt = std::getenv("OBLIVION_VTRAP") != nullptr;
        static int armed = 0;
        static const char* vlr = std::getenv("OBLIVION_VTRAP_LR");   // solo bloques reservados desde este lr (hex)
        static const uint32_t wantLr = vlr ? (uint32_t)std::strtoul(vlr, nullptr, 16) : 0u;
        if (vt && size == 16384 && ctx.r3.u32 && !wantLr) { static int nl = 0; if (nl++ < 300) std::fprintf(stderr, "[alloc16k] %08X lr=%08X\n", ctx.r3.u32, lr); }
        if (vt && size == 16384 && ctx.r3.u32 && armed < 1 && wantLr && lr == wantLr)
        {
            static auto t0 = std::chrono::steady_clock::now();
            if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(0))
            {
                armed++;
                static const bool vs = std::getenv("OBLIVION_VSTEP") != nullptr;
                if (vs) { static bool en = false; if (!en) { en = true; void VStepEnable(); VStepEnable(); } }
                void VTrapArmMulti(uint32_t, uint32_t, int); VTrapArmMulti(ctx.r3.u32, ctx.r3.u32 + 16384, vs ? 1000000 : 30);
                std::fprintf(stderr, "[vtrap] bloque de 16 KB reservado en %08X (lr=%08X): vigilando 5 escrituras\n", ctx.r3.u32, lr);
            }
        }
    }
    static int fallos = 0;
    if (ctx.r3.u32 == 0 && fallos < 40)
    {
        fallos++;
        uint32_t w[16] = {};
        if (pool > 0x1000 && GuestIsCommitted(pool) && GuestIsCommitted(pool + 0x40))
            for (int i = 0; i < 16; i++) w[i] = __builtin_bswap32(*(uint32_t*)((char*)base + pool + 4 * i));
        fprintf(stderr, "[ALLOC-NULL] reserva fallida: pool=%08X tam=%u r5=%u lr=%08X\n  pool:", pool, size, r5, lr);
        for (int i = 0; i < 16; i++) fprintf(stderr, " %08X", w[i]);
        fprintf(stderr, "\n");
    }
}

// Recorre la cadena de marcos de pila del invitado y escribe las direcciones de retorno guardadas.
void GuestDumpStack(const char* tag, PPCContext& ctx)
{
    std::fprintf(stderr, "[pila] %s hilo=%u lr=%08X r1=%08X\n  retornos:", tag, CurrentThreadIdForDebug(), (unsigned)ctx.lr, ctx.r1.u32);
    uint32_t sp = ctx.r1.u32;
    for (int i = 0; i < 16 && sp > 0x1000 && GuestIsCommitted(sp); i++)
    {
        uint32_t next = GLoad32(sp);
        if (next <= sp || (next & 3) || next >= 0xF0000000u || !GuestIsCommitted(next - 8)) break;
        std::fprintf(stderr, " %08X", GLoad32(next - 8));
        sp = next;
    }
    std::fprintf(stderr, "\n");
}

// ---- Vigilante: cada 10 s escribe dónde está cada hilo del juego --------------------------------
// ctx.lr se actualiza antes de cada llamada del código recompilado, así que indica la última
// llamada que hizo el hilo; junto con la cadena de marcos da una idea de en qué punto está.
#include <unordered_map>
#include <cmath>
#include <map>
#include <mutex>
#include <thread>
#include <chrono>
#include <algorithm>
#include <tuple>
#include <vector>
#include <cstdlib>
static std::mutex g_wdMutex;
static std::map<uint32_t, PPCContext*> g_wdThreads;

void WatchdogRegister(uint32_t id, PPCContext* ctx)
{
    std::lock_guard<std::mutex> g(g_wdMutex);
    g_wdThreads[id] = ctx;
}
void WatchdogUnregister(uint32_t id)
{
    std::lock_guard<std::mutex> g(g_wdMutex);
    g_wdThreads.erase(id);
}
static std::atomic<long> g_fenceWaitUs{0};
static std::atomic<long> g_realWaits{0};   // 29FX: esperas con la valla aun pendiente
static std::atomic<uint32_t> g_fenceWaits{0};
// Perfilador por muestreo (OBLIVION_PROFILE=1): 1000 veces por segundo anota el lr (ultima llamada) de cada hilo
// del juego y cada 20 s escribe los 12 lr mas frecuentes por hilo. lr apunta justo despues de la llamada.
static void Report640();
static void ProfilerStart()
{
    if (!std::getenv("OBLIVION_PROFILE")) return;
    std::thread([] {
        std::map<uint32_t, std::map<std::tuple<uint32_t, uint32_t, uint32_t>, uint32_t>> hist;   // hilo -> (lr, retorno 1, retorno 2) -> muestras
        auto last = std::chrono::steady_clock::now();
        for (;;)
        {
            std::this_thread::sleep_for(std::chrono::microseconds(1000));
            {
                std::lock_guard<std::mutex> g(g_wdMutex);
                for (auto& kv : g_wdThreads)
                {
                    uint32_t r[2] = {0, 0}, sp = kv.second->r1.u32;
                    for (int i = 0; i < 2 && sp > 0x1000 && sp < 0xF0000000u && !(sp & 3) && GuestIsCommitted(sp); i++)
                    {
                        uint32_t next = GLoad32(sp);
                        if (next <= sp || (next & 3) || next >= 0xF0000000u || !GuestIsCommitted(next - 8)) break;
                        r[i] = GLoad32(next - 8); sp = next;
                    }
                    hist[kv.first][{(uint32_t)kv.second->lr, r[0], r[1]}]++;
                }
            }
            static const int every = [] { const char* e = std::getenv("OBLIVION_PROFILE_S"); return e ? std::atoi(e) : 20; }();
            if (std::chrono::steady_clock::now() - last < std::chrono::seconds(every)) continue;
            last = std::chrono::steady_clock::now();
            for (auto& th : hist)
            {
                uint64_t tot = 0; std::vector<std::pair<uint32_t, std::tuple<uint32_t, uint32_t, uint32_t>>> v;
                for (auto& e : th.second) { tot += e.second; v.push_back({e.second, e.first}); }
                std::sort(v.rbegin(), v.rend());
                std::fprintf(stderr, "[perfil] hilo=%u muestras=%llu:", th.first, (unsigned long long)tot);
                for (size_t i = 0; i < v.size() && i < 10; i++)
                    if (v[i].first * 50 >= tot)
                        std::fprintf(stderr, " %08X<%08X<%08X=%.0f%%", std::get<0>(v[i].second), std::get<1>(v[i].second), std::get<2>(v[i].second), 100.0 * v[i].first / tot);
                std::fprintf(stderr, "\n");
            }
            hist.clear();
            Report640();
        }
    }).detach();
}

// Vigia de memoria (OBLIVION_WATCH=<direccion hex>): cuando cambia el valor de esa palabra del invitado, anota el lr de cada hilo.
static void MemWatchStart()
{
    const char* e = std::getenv("OBLIVION_WATCH");
    if (!e) return;
    uint32_t addr = (uint32_t)std::strtoul(e, nullptr, 16);
    std::thread([addr] {
        std::map<std::pair<uint32_t, uint32_t>, uint32_t> hist; long changes = 0, down = 0, up = 0;
        uint32_t last = 0; auto tl = std::chrono::steady_clock::now();
        for (;;)
        {
            if (!GuestIsCommitted(addr)) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); continue; }
            uint32_t v = GLoad32(addr);
            if (v != last)
            {
                static int imm = 0;
                if (imm++ < 40)
                {
                    std::fprintf(stderr, "[vigia %08X] %08X -> %08X; hilos:", addr, last, v);
                    std::lock_guard<std::mutex> g(g_wdMutex);
                    for (auto& kv : g_wdThreads) std::fprintf(stderr, " %u/%08X", kv.first, (uint32_t)kv.second->lr);
                    std::fprintf(stderr, "\n");
                }
                changes++; if (v < last) down++; else up++;
                std::lock_guard<std::mutex> g(g_wdMutex);
                for (auto& kv : g_wdThreads) hist[{kv.first, (uint32_t)kv.second->lr}]++;
                last = v;
            }
            if (std::chrono::steady_clock::now() - tl > std::chrono::seconds(10))
            {
                tl = std::chrono::steady_clock::now();
                std::vector<std::pair<uint32_t, std::pair<uint32_t, uint32_t>>> vv;
                for (auto& h : hist) vv.push_back({h.second, h.first});
                std::sort(vv.rbegin(), vv.rend());
                std::fprintf(stderr, "[vigia %08X] valor=%u cambios=%ld (bajadas %ld, subidas %ld); hilo/lr al cambiar:", addr, last, changes, down, up);
                for (size_t i = 0; i < vv.size() && i < 16; i++) std::fprintf(stderr, " %u/%08X=%u", vv[i].second.first, vv[i].second.second, vv[i].first);
                std::fprintf(stderr, "\n");
                hist.clear(); changes = down = up = 0;
            }
        }
    }).detach();
}

// 23AX: detector de parones: si pasan mas de 0,8 s sin fotograma nuevo, anota que hace cada hilo del juego (varias veces
// durante el paron) y cuanto duro. OBLIVION_STALLDET=0 lo quita.
std::atomic<uint32_t> g_waitDev{0}, g_waitArg{0};
static void DumpGuestThreads(const char* tag)
{
    for (auto& kv : g_wdThreads)
    {
        PPCContext& c = *kv.second;
        uint32_t sp = c.r1.u32;
        std::fprintf(stderr, "%s hilo=%u lr=%08X r3=%08X ret:", tag, kv.first, (unsigned)c.lr, c.r3.u32);
        for (int i = 0; i < 12 && sp > 0x1000 && sp < 0xF0000000u && !(sp & 3) && GuestIsCommitted(sp); i++)
        {
            uint32_t next = GLoad32(sp);
            if (next <= sp || (next & 3) || next >= 0xF0000000u || !GuestIsCommitted(next - 8)) break;
            std::fprintf(stderr, " %08X", GLoad32(next - 8));
            sp = next;
        }
        std::fprintf(stderr, "\n");
    }
}
void DumpGuestThreadsPub(const char* tag) { std::lock_guard<std::mutex> g(g_wdMutex); DumpGuestThreads(tag); }
// 30FH (solo tortura, PC): con 8 s sin fotogramas, pila del anfitrion de TODOS los hilos y quien espera en que manejador
static void StallDetectorStart()
{
    const char* e = std::getenv("OBLIVION_STALLDET"); if (e && std::atoi(e) == 0) return;
    std::thread([] {
        uint32_t last = GpuSwapCount(); auto tLast = std::chrono::steady_clock::now(); int dumps = 0, stalls = 0;
        for (;;)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            uint32_t sw = GpuSwapCount(); auto now = std::chrono::steady_clock::now();
            double gap = std::chrono::duration<double>(now - tLast).count();
            if (sw != last)
            {
                if (dumps) std::fprintf(stderr, "[paron] #%d terminado: %.1f s sin fotogramas\n", stalls, gap);
                last = sw; tLast = now; dumps = 0; continue;
            }
            if (last == 0 || stalls > 40) continue;
            if (gap > 0.8 && dumps < 3 && gap > 0.8 + 0.5 * dumps)
            {
                if (!dumps) stalls++;
                dumps++;
                std::lock_guard<std::mutex> g(g_wdMutex);
                std::fprintf(stderr, "[paron] #%d: %.1f s sin fotograma nuevo (fotogramas=%u); estado de los hilos:\n", stalls, gap, sw);
                DumpGuestThreads("[paron]");
                if (stalls <= 2 && dumps == 1) GpuDumpState();
                if (uint32_t dv = g_waitDev.load())
                {
                    std::fprintf(stderr, "[paron] espera sub_8255CE38 arg=%u dispositivo=%08X campos +10368..+10400:", g_waitArg.load(), dv);
                    for (uint32_t o = 10368; o <= 10400; o += 4) std::fprintf(stderr, " +%u=%08X", o, GLoad32(dv + o));
                    uint32_t p = GLoad32(dv + 10384); std::fprintf(stderr, " | *(+10384)=%08X +13536=%08X\n", GuestIsCommitted(p) ? GLoad32(p) : 0xDEADDEADu, GLoad32(dv + 13536));
                }
            }
        }
    }).detach();
}

// 29HN: prueba A/B en la misma partida (OBLIVION_AB=<segundos por tramo>, p. ej. 15): alterna "todo", "sin atajos nativos" y "sin el
// atajo de los bloqueos de indices" y apunta los fps de cada tramo (los 2 primeros segundos de cada tramo no cuentan) y la media de cada
// estado. Para medir cambios pequenos quieto en el mismo sitio (el recorrido cambia los fps mucho mas que el codigo).
std::atomic<bool> g_abSinAtajos{false}, g_abSinInd{false};
std::atomic<int> g_abEscala{0};   // 29HT: resolucion fija de la prueba A/B (0 = la normal)
std::atomic<int> g_abVar{0};   // 30CI: 1 = sombra de la hierba como en la KD
std::atomic<int> g_abSalta{0};   // 30CS: 1 = la sombra de la hierba siempre
std::atomic<int> g_abFsr{0};   // 30CL: 1 = ampliacion en dos pasadas; 30CQ: 3 = una pasada como la KI (sin la ligera)
std::atomic<int> g_abR11{0};   // 30CN: 1 = escena HDR ampliada en 16 bits (como antes)
std::atomic<int> g_abOrden{0};   // 30CI: hierba: 1 = solo ordenada, 2 = como antes
std::atomic<int> g_abHierba{0};  // 30CG: prueba A/B del suelo y la hierba (1 = como antes, 2 = sin el filtro de triangulos)
std::atomic<int> g_abCaras{0};   // 30AN: prueba A/B de las caras traseras (1 = con todas, 2 = sin pintar pixeles)
static inline const uint8_t* base_ab() { return g_base; }
static void SinPoseStart(bool forzar)
{   // 29HN: quieto mas de 30 s, el juego pone la camara de pose (gira alrededor del personaje: otra vista, otros fps). El ajuste
    // fVanityModeAutoDelay lo carga Oblivion.esm despues del arranque (120 s), asi que se reescribe cada 5 s. Con OBLIVION_AB o
    // OBLIVION_SINPOSE=1 (pruebas quieto, p. ej. con el perfilador).
    const char* e = std::getenv("OBLIVION_SINPOSE");
    if (!forzar && !(e && std::atoi(e) == 1)) return;
    std::thread([] {
        // 29HV: el usuario vio la camara girando al final de una prueba de la 29HT aunque el retardo estaba en 1e7 (¿se pasa a
        // milisegundos en un entero y se desborda?). Ahora 1e5 s, y ademas velocidades de giro 0: aunque se active, no gira.
        static const char* nms[3] = {"fVanityModeAutoDelay", "fVanityModeAutoXSpeed", "fVanityModeAutoYSpeed"};
        static const float val[3] = {1e5f, 0.0f, 0.0f};
        uint32_t at[3] = {};
        for (uint32_t a = 0x82A50000u; a < 0x82B0F340u; a += 4)
        {
            const uint32_t p = GLoad32(a);
            if (p < 0x82000400u || p >= 0x820C5000u) continue;
            for (int i = 0; i < 3; i++) if (!at[i] && !std::strcmp((const char*)(base_ab() + p), nms[i])) at[i] = a - 4;
        }
        if (!at[0]) return;
        for (int k = 0;; k++)
        {
            for (int i = 0; i < 3; i++)
            {
                if (!at[i]) continue;
                const uint32_t v = GLoad32(at[i]); float f; std::memcpy(&f, &v, 4);
                if (f != val[i]) { if (k < 100) std::fprintf(stderr, "[pose] %s: %g -> %g\n", nms[i], f, val[i]); uint32_t u; std::memcpy(&u, &val[i], 4); GStore32(at[i], u); }
            }
            std::this_thread::sleep_for(std::chrono::seconds(5));
        }
    }).detach();
}
static void AbStart()
{
    const char* e = std::getenv("OBLIVION_AB"); const int seg = e ? std::atoi(e) : 0;
    SinPoseStart(seg >= 5);
    if (seg < 5) return;
    // 29HP: OBLIVION_AB_PRUEBA=fp (por defecto): modos de coma flotante 0 / 1 / 2 (g_fpModo); =atajos: la de la 29HN;
    // 29HS: =hilo: copias de vertices con / sin el hilo ayudante
    const char* pr = std::getenv("OBLIVION_AB_PRUEBA");
    const int modo = pr && !std::strcmp(pr, "atajos") ? 1 : pr && !std::strcmp(pr, "hilo") ? 2 : pr && !std::strcmp(pr, "escala") ? 3 : pr && !std::strcmp(pr, "caras") ? 4 : pr && !std::strcmp(pr, "hierba") ? 5 : pr && !std::strcmp(pr, "cull") ? 6 : pr && !std::strcmp(pr, "orden") ? 7 : pr && !std::strcmp(pr, "fsr") ? 8 : pr && !std::strcmp(pr, "r11") ? 9 : pr && !std::strcmp(pr, "lig") ? 10 : pr && !std::strcmp(pr, "salta") ? 11 : 0;
    static const char* desc[12] = {"coma flotante: modo 0 / 1 / 2", "todo / sin atajos / sin indices", "copias con / sin hilo ayudante", "resolucion fija 50 / 75 / 100 %", "sin caras traseras (100) / con todas (75) / sin pintar pixeles (50)", "suelo y hierba: nuevo / como antes / sin filtro de triangulos", "sombra de la hierba: triangulos enteros / recorte con margen (KD)", "hierba: ordenada y en dos pasadas / solo ordenada / como antes", "ampliacion: una pasada / dos pasadas", "escena HDR ampliada: 11-11-10 (nuevo) / 16 bits (antes)", "ampliacion: ligera (30CQ) / como la KI", "sombra de la hierba: saltar si no pinta / siempre"};
    std::fprintf(stderr, "[ab] prueba A/B activa: tramos de %d s (%s)\n", seg, desc[modo]);
    std::thread([seg, modo] {
        extern int g_fpModo; extern std::atomic<bool> g_abSinHilo;
        static const char* nmA[3] = {"todo", "sin-atajos", "sin-indices"}; static const char* nmF[3] = {"fpmodo0", "fpmodo1", "fpmodo2"}; static const char* nmH[3] = {"con-hilo", "sin-hilo", "-"}; static const char* nmE[3] = {"escala50", "escala75", "escala100"};
        static const char* nmC[3] = {"sin-traseras", "con-todas", "sin-pixeles"}; static const char* nmG[3] = {"nuevo", "como-antes", "como-KB"}; static const char* nmUp[3] = {"una-verde", "dos-pasadas", "una-rgb"}; static const char* nmR[3] = {"r11-nuevo", "fp16-antes", "-"}; static const char* nmL[3] = {"ligera", "como-KI", "-"}; static const char* nmS[3] = {"salta", "siempre", "-"}; static const char* nmO[3] = {"dos-pasadas", "ordenada", "como-antes"}; static const char* nmV[3] = {"nuevo", "como-KD", "-"}; const char* const* nm = modo == 11 ? nmS : modo == 10 ? nmL : modo == 9 ? nmR : modo == 8 ? nmUp : modo == 7 ? nmO : modo == 6 ? nmV : modo == 5 ? nmG : modo == 4 ? nmC : modo == 0 ? nmF : modo == 1 ? nmA : modo == 2 ? nmH : nmE;
        const int ns = modo == 2 || modo == 6 || modo == 9 || modo == 10 || modo == 11 ? 2 : 3;
        double sumF[3] = {}, sumS[3] = {}; int st = 0;
        for (int k = 0;; k++, st = (st + 1) % ns)
        {
            if (modo == 0) g_fpModo = st; else if (modo == 1) { g_abSinAtajos = st == 1; g_abSinInd = st == 2; } else if (modo == 2) g_abSinHilo = st == 1; else if (modo == 4) { g_abEscala = 100; g_abCaras = st; } else if (modo == 5) g_abHierba = st; else if (modo == 6) g_abVar = st; else if (modo == 7) g_abOrden = st; else if (modo == 8) g_abFsr = st; else if (modo == 9) g_abR11 = st; else if (modo == 10) g_abFsr = st == 0 ? 0 : 3; else if (modo == 11) g_abSalta = st; else g_abEscala = st == 0 ? 50 : st == 1 ? 75 : 100;
            std::this_thread::sleep_for(std::chrono::seconds(2));
            const uint32_t f0 = GpuSwapCount(); const auto t0 = std::chrono::steady_clock::now();
            std::this_thread::sleep_for(std::chrono::seconds(seg - 2));
            const uint32_t f1 = GpuSwapCount(); const double sd = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            const double fps = (f1 - f0) / sd;
            if (fps > 5) { sumF[st] += f1 - f0; sumS[st] += sd; }
            std::fprintf(stderr, "[ab] tramo %d %s: %.2f fps | medias: %s %.2f, %s %.2f, %s %.2f\n", k, nm[st], fps, nm[0],
                         sumS[0] ? sumF[0] / sumS[0] : 0, nm[1], sumS[1] ? sumF[1] / sumS[1] : 0, nm[2], sumS[2] ? sumF[2] / sumS[2] : 0);
        }
    }).detach();
}
void WatchdogStart()
{
    AbStart();
    ProfilerStart();
    MemWatchStart();
    StallDetectorStart();
    std::thread([] {
        uint32_t lastSwaps = 0; long lastWait = 0, lastCpu = 0; uint32_t lastN = 0;
        for (int n = 1; n <= 60; n++)
        {
            std::this_thread::sleep_for(std::chrono::seconds(10));
            std::lock_guard<std::mutex> g(g_wdMutex);
            {   // rendimiento: fotogramas, tiempo esperando barreras de la GPU y CPU del proceso
                struct timespec ts; clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
                long cpuMs = ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
                uint32_t sw = GpuSwapCount(), wn = g_fenceWaits.load(); long wu = g_fenceWaitUs.load();
                std::fprintf(stderr, "[perf] t=%ds fotogramas=%u (+%u en 10 s) esperas-fence=%u (+%u) tiempo-en-espera=%ld ms (en 10 s) CPU-proceso=%ld ms (en 10 s)\n",
                    n * 10, sw, sw - lastSwaps, wn, wn - lastN, (wu - lastWait) / 1000, cpuMs - lastCpu);
                lastSwaps = sw; lastWait = wu; lastCpu = cpuMs; lastN = wn;
            }
            { void FenceReport(); FenceReport(); void LockReport(); LockReport(); void OtraEsperaReport(); OtraEsperaReport(); void GpuCopyReport(); GpuCopyReport(); }
            std::fprintf(stderr, "[vigilante] t=%ds hilos=%zu\n", n * 10, g_wdThreads.size());
            for (auto& kv : g_wdThreads)
            {
                PPCContext& c = *kv.second;
                uint32_t sp = c.r1.u32;
                std::fprintf(stderr, "[vigilante] hilo=%u lr=%08X r1=%08X r3=%08X ret:", kv.first, (unsigned)c.lr, sp, c.r3.u32);
                for (int i = 0; i < 10 && sp > 0x1000 && sp < 0xF0000000u && !(sp & 3) && GuestIsCommitted(sp); i++)
                {
                    uint32_t next = GLoad32(sp);
                    if (next <= sp || (next & 3) || next >= 0xF0000000u || !GuestIsCommitted(next - 8)) break;
                    std::fprintf(stderr, " %08X", GLoad32(next - 8));
                    sp = next;
                }
                std::fprintf(stderr, "\n");
            }
        }
    }).detach();
}

#ifdef __SWITCH__
extern "C" char _start[];
#endif
// 29FW: resumen de esperas a vallas por sitio
static std::mutex g_fnMu;
struct FenceSite { long n = 0, us = 0; uint64_t distIss = 0, distDone = 0; uint32_t type = 0; };
static std::map<uintptr_t, FenceSite> g_fn;
void FenceNote(const void* ra, uint32_t distIssued, uint32_t distDone, uint32_t type, long us)
{
    std::lock_guard<std::mutex> g(g_fnMu);
    FenceSite& f = g_fn[(uintptr_t)ra]; f.n++; f.us += us; f.distIss += distIssued; f.distDone += distDone; f.type = type;
}
// 29HK: desglose del tiempo de BlockOnFence (antes de la primera vuelta / vueltas de Check sin atajo)
std::atomic<long> g_bofPreUs{0}, g_bofN{0}, g_bofChecks{0}, g_bofArmadas{0}, g_bofAtajo{0};
thread_local std::chrono::steady_clock::time_point t_bofT0; thread_local bool t_inBof = false;
void FenceReport()
{
    std::fprintf(stderr, "[vallas] desglose (10 s): %ld BlockOnFence (%ld armadas, %ld por el atajo), %ld us antes de la primera vuelta, %ld vueltas de Check sin atajo\n",
                 g_bofN.exchange(0), g_bofArmadas.exchange(0), g_bofAtajo.exchange(0), g_bofPreUs.exchange(0), g_bofChecks.exchange(0));
    std::lock_guard<std::mutex> g(g_fnMu);
    std::vector<std::pair<uintptr_t, FenceSite>> v(g_fn.begin(), g_fn.end());
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second.us > b.second.us; });
#ifdef __SWITCH__
    const uintptr_t img = (uintptr_t)_start;
#else
    const uintptr_t img = 0;
#endif
    char line[1200]; int n = std::snprintf(line, sizeof line, "[vallas] esperas reales (10 s):");
    for (size_t i = 0; i < v.size() && i < 8 && n < (int)sizeof line - 120; i++)
        n += std::snprintf(line + n, sizeof line - n, " ra=%lx n=%ld %.0fms tras-emitida=%.1f por-hacer=%.1f tipo=%u;", (unsigned long)(v[i].first - img), v[i].second.n, v[i].second.us / 1000.0,
                           (double)v[i].second.distIss / v[i].second.n, (double)v[i].second.distDone / v[i].second.n, v[i].second.type);
    std::fprintf(stderr, "%s\n", line);
    g_fn.clear();
}
// sub_8255CE38(heap, tamaño, ?, alineación) = reserva del asignador principal. Anota las grandes y las que tardan.
PPC_FUNC(sub_8255CE38)
{ 
    uint32_t heap = ctx.r3.u32, size = ctx.r4.u32, r5 = ctx.r5.u32, r6 = ctx.r6.u32, lr = (uint32_t)ctx.lr;
    g_waitDev = heap; g_waitArg = size;
    static int grandes = 0;
    if (size >= 0x100000 && grandes < 30)
    {
        grandes++;
        std::fprintf(stderr, "[ALLOC-GRANDE] heap=%08X tam=%u (0x%X) r5=%08X r6=%08X lr=%08X\n", heap, size, size, r5, r6, lr);
    }
    // 29FW: BlockOnFence(dispositivo r3, valla r4, tipo r6). dispositivo+10396 = ultima valla emitida, *(dispositivo+10384) = ultima
    // completada por la GPU. Se apunta por sitio de llamada (direccion de vuelta en el codigo generado) cuantas esperas reales hay, su
    // tiempo y a cuantas vallas iba la GPU por detras de la emitida: el informe [vallas] cada 10 s dice que espera el juego.
    const uint32_t issued = GLoad32(heap + 10396), donep = GLoad32(heap + 10384), done = (donep && GuestIsCommitted(donep)) ? GLoad32(donep) : 0;
    const bool pend = size && (int32_t)(done - size) < 0;
    const void* ra = __builtin_return_address(0);
    { extern thread_local uint32_t t_bofDev, t_bofR1; extern thread_local bool t_lkArm; if (t_lkArm) { t_bofDev = heap; t_bofR1 = ctx.r1.u32; } }
    auto t0 = std::chrono::steady_clock::now();
    g_bofN++; { extern thread_local bool t_lkArm; if (t_lkArm) g_bofArmadas++; }
    t_bofT0 = t0; t_inBof = true;
    { GameWaitScope gw; __imp__sub_8255CE38(ctx, base); }
    t_inBof = false;
    const long wus = (long)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
    g_fenceWaitUs += wus;
    g_fenceWaits++;
    if (pend) { g_realWaits++; void FenceNote(const void*, uint32_t, uint32_t, uint32_t, long); FenceNote(ra, issued - size, size - done, r5, wus); }
    long ms = (long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    static int lentas = 0;
    if (ms > 500 && lentas < 20)
    {
        lentas++;
        if (lentas <= 2) GpuDumpState();
        std::fprintf(stderr, "[ALLOC-LENTA] heap=%08X tam=%u r6=%08X lr=%08X tardo=%ld ms resultado=%08X\n", heap, size, r6, lr, ms, ctx.r3.u32);
    }
}

// ---- 22AL: espera del contador obj+640 ---------------------------------------------------------------
// sub_82789018(obj) = obj->640++ (el bucle principal, una vez por fotograma), sub_827890A0(obj) = obj->640-- (por puntero
// a funcion: parece un callback que en la consola llega desde la GPU; en el port AUN NO SE LLAMA NUNCA),
// sub_82789040(obj, max) = while (obj->640 && i++ <= max) Sleep(0); devuelve obj->640 == 0.
// Como el contador nunca baja, cada espera agotaba sus 30000 vueltas (~8 ms, ~9 por fotograma = ~73 ms) y el juego seguia
// igual. Mientras no se haya visto NINGUN decremento, el resultado ya se sabe: se comprueba una vez y se vuelve.
// En cuanto llegue un decremento (cuando se emule lo que falta) se usa la espera original. OBLIVION_WAIT640=1 la fuerza siempre.
uint32_t CurrentThreadId();
extern thread_local bool t_isGpuThread;
static std::atomic<long> g_w640Us{0}, g_w640N{0}, g_d640N{0};
static std::atomic<bool> g_d640Seen{false};
static std::atomic<uint32_t> g_d640Thread[64];
// 23BB: objeto cuyo contador obj+640 = "fotogramas que la GPU aun no ha terminado". El juego lo sube cada fotograma
// (sub_82789018) y en la consola lo baja un aviso de la GPU (sub_827890A0) que en el port no llega. Ahora lo baja el hilo de
// la GPU al procesar el fin de cada fotograma (GpuFrameDone640). Sin esto, quien espera a la GPU (p. ej. la deformacion de
// las caras al hablar, sub_822BFA08) se rendia y no escribia: las bocas no se movian. OBLIVION_FRAME640=0 lo desactiva.
std::atomic<uint32_t> g_640obj{0};
static const bool g_frame640 = [] { const char* e = std::getenv("OBLIVION_FRAME640"); return !(e && std::atoi(e) == 0); }();
void GpuFrameDone640()
{
    uint32_t obj = g_640obj.load();
    if (!g_frame640 || !obj || !GuestIsCommitted(obj + 640) || g_d640Seen.load()) return;   // con avisos reales de la GPU, no hace falta
    uint32_t* p = (uint32_t*)(g_base + obj + 640);
    uint32_t cur = __atomic_load_n(p, __ATOMIC_SEQ_CST);
    for (;;)
    {
        uint32_t v = __builtin_bswap32(cur);
        if (v == 0) return;
        uint32_t nv = __builtin_bswap32(v - 1);
        if (__atomic_compare_exchange_n(p, &cur, nv, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) return;
    }
}
// 29GM: caras sin esperar. Antes de rehacer la malla de una cara (sub_822B41F8 = RefreshMeshFromBaseMorphExtraData; despues le suman
// los gestos sub_822BF350/5D0/880/BFA08 = ApplyMorph) el juego espera aqui a que la GPU acabe el fotograma anterior (7-13 % del hilo
// del juego en la ciudad). Ahora, si la GPU aun no ha acabado, se copian los vertices viejos (GpuShadowAdd): la GPU emulada los lee de la
// copia hasta el aviso de fin de ese fotograma, y el juego sigue. OBLIVION_COPIACARAS=0 lo quita.
static const bool g_copiaCaras = [] { const char* e = std::getenv("OBLIVION_COPIACARAS"); return !(e && std::atoi(e) == 0); }();
bool GpuShadowAdd2(uint32_t cpuAddr, uint32_t n, uint32_t fence, uint32_t donePtr);
extern std::atomic<uint32_t> g_dec640;
static std::atomic<long> g_caraN{0}, g_caraKB{0}, g_caraSalta{0}, g_esperaOtras{0}, g_esperaOtrasUs{0};
struct CaraCopia { uint32_t a, until; };
static thread_local CaraCopia t_cara[64]; static thread_local int t_caraN = 0; static thread_local bool t_caraSkip = false;
static bool CaraPend(uint32_t& v0)
{
    const uint32_t obj = g_640obj.load();
    if (!g_copiaCaras || !obj || t_isGpuThread || !g_d640Seen.load(std::memory_order_relaxed)) return false;
    v0 = GLoad32(obj + 640);
    return v0 != 0 && v0 < 8;
}
static bool CaraCopiada(uint32_t a)
{
    const uint32_t d = g_dec640.load();
    for (int i = 0; i < t_caraN; i++) if (t_cara[i].a == a && (int32_t)(t_cara[i].until - d) > 0) return true;
    return false;
}
extern "C" PPC_FUNC(__imp__sub_822B41F8); extern "C" PPC_FUNC(MenImp_822B41F8);
PPC_EXTERN_FUNC(sub_828E34C8);
PPC_FUNC(sub_822B41F8)
{ 
    uint32_t v0 = 0; const bool prev = t_caraSkip; t_caraSkip = false;
    if (CaraPend(v0))
    {
        const uint32_t it = ctx.r4.u32, geo = ctx.r3.u32;
        const uint32_t dst = GuestIsCommitted(it) ? GLoad32(it) : 0, st = GuestIsCommitted(it + 4) ? GLoad32(it + 4) : 0;
        const uint32_t dat = GuestIsCommitted(geo + 520) ? GLoad32(geo + 520) : 0, nv = dat && GuestIsCommitted(dat + 8) ? (GLoad32(dat + 8) >> 16) : 0;
        if (dst >= 0xA0000000u && st >= 8 && st <= 128 && nv)
        {   // primero se lee el contador y luego los avisos: como mucho la copia dura un fotograma de mas, nunca de menos
            const uint32_t until = g_dec640.load() + v0;
            if (CaraCopiada(dst)) t_caraSkip = true;
            else if (GpuShadowAdd2(dst, st * nv, until, 0))
            {
                int k = 0; const uint32_t d = g_dec640.load();
                for (int i = 0; i < t_caraN; i++) if ((int32_t)(t_cara[i].until - d) > 0) t_cara[k++] = t_cara[i];
                t_caraN = k < 64 ? k : 63; t_cara[t_caraN++] = {dst, until};
                t_caraSkip = true; g_caraN++; g_caraKB += st * nv >> 10;
            }
        }
    }
    MenImp_822B41F8(ctx, base);   // 30EL (menudo.cpp)
    t_caraSkip = prev;
}
// gestos sobre una cara ya copiada: tampoco esperan
struct CaraApply { bool prev; CaraApply(uint32_t it) { prev = t_caraSkip; uint32_t v0; t_caraSkip = t_caraN && CaraPend(v0) && GuestIsCommitted(it) && CaraCopiada(GLoad32(it)); } ~CaraApply() { t_caraSkip = prev; } };
// 29GP: personajes quietos. sub_82651BE0 = bhkCharacterController::Move (lo llama Actor::Move, sub_8238DF40, para cada personaje cercano en
// cada fotograma): busca el suelo y los choques con trazados de Havok aunque este sentado sin moverse (24 % del hilo del juego en una
// taberna). Si en las ultimas 8 veces no se ha movido (sin desplazamiento, misma posicion, angulo, indicadores y objeto, sin empujones ni
// temporizadores), solo se repite 1 de cada OBLIVION_QUIETOS veces (8; 0 o 1 lo quitan). Nunca con el jugador (82B05140).
static const int g_quietos = [] { const char* e = std::getenv("OBLIVION_QUIETOS"); return e ? std::atoi(e) : 8; }();   // 29GR: 8 (antes 4)
static std::atomic<long> g_movN{0}, g_movSalta{0}, g_movJug{0};
static thread_local uint32_t t_moveActor = 0;
struct Quieto { uint32_t ang[3], dir, flags, obj; float pos[3], disp[3]; uint32_t res; int still, skip; float aPos[3], aDisp[3]; uint32_t aAng[3], aDir, aObj; int aN; };
PPC_EXTERN_FUNC(sub_8266FA20);   // hkCharacterProxy::getPosition
static bool QuietoPos(PPCContext& ctx, uint8_t* base, uint32_t obj, float* p)
{
    if (!GuestIsCommitted(obj)) return false;
    const auto r3 = ctx.r3, r4 = ctx.r4; const auto lr = ctx.lr;
    ctx.r3.u64 = obj; sub_8266FA20(ctx, base);
    const uint32_t a = ctx.r3.u32; ctx.r3 = r3; ctx.r4 = r4; ctx.lr = lr;
    if (!GuestIsCommitted(a) || !GuestIsCommitted(a + 8)) return false;
    for (int i = 0; i < 3; i++) { const uint32_t u = GLoad32(a + 4 * i); std::memcpy(&p[i], &u, 4); }
    return true;
}
extern "C" PPC_FUNC(__imp__sub_8238DF40);
PPC_FUNC(sub_8238DF40) { const uint32_t prev = t_moveActor; t_moveActor = ctx.r3.u32; __imp__sub_8238DF40(ctx, base); t_moveActor = prev; }
// 30BK: personajes FUERA de la pantalla y a mas de 512 unidades del jugador (en una calle llena todos andan: el atajo de los quietos no
// les sirve). Con la prueba del propio juego (sub_821AE658, esfera del nodo raiz contra la camara; Actor::Move ya la usa):
//  - el esqueleto (sub_8219DD90 = Animation::UpdateSceneGraphNoController) se recalcula 1 de cada OBLIVION_FUERA veces (3; 0 lo quita);
//  - el movimiento (sub_82651BE0) de los que andan por el suelo sin nada raro se hace 1 de cada 2 veces, con el tiempo y el
//    desplazamiento de las dos juntas: recorren lo mismo, como si el juego fuera a la mitad de fotogramas para ellos.
// Al entrar en la pantalla vuelven a lo normal en ese fotograma. Los que no pasan por Move (muertos, 1a persona...) no se tocan.
static const int g_fueraN0 = [] { const char* e = std::getenv("OBLIVION_FUERA"); return e ? std::atoi(e) : 3; }();
static int g_fueraN = g_fueraN0;
static const bool g_fueraMov = [] { const char* e = std::getenv("OBLIVION_FUERAMOV"); return !(e && e[0] == '0'); }();
static std::atomic<long> g_fuMov{0}, g_fuFuera{0}, g_fuSalta{0}, g_fuAni{0}, g_fuAniSalta{0};
uint32_t GpuSwapCount();
static std::atomic<long> g_fuDist[6];   // los que se ven, por distancia: <512, <1024, <2048, <3072, <4096, mas
struct FueraR { uint32_t raiz = 0, fot = 0; int n = 0; bool fuera = false; };
static thread_local FueraR t_fuera[128];   // por nodo raiz
static thread_local float t_jugPos[3]; static thread_local bool t_jugOk = false;
PPC_EXTERN_FUNC(sub_821AE658);
// OBLIVION_FUERAAB=1 (medida): lo enciende y lo apaga cada 60 fotogramas y apunta cuanto tarda el juego en procesar a los personajes
// (sub_823707F0) en cada fotograma, en tiempo de procesador del hilo (PC) o de reloj (Switch)
static const bool g_fueraAB = std::getenv("OBLIVION_FUERAAB") != nullptr;
static double FueraReloj()
{
#ifdef __SWITCH__
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
#else
    timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
#endif
}
static double g_abMs = 0;
static void FueraAB()
{
    static long fot = 0, nm = 0; static double sum[2] = {}, per[2] = {}; static long n[2] = {};
    const int modo = fot / 60 & 1; const long m = g_fuMov.load();
    if (fot % 60 >= 4 && g_abMs < 100) { sum[modo] += g_abMs; n[modo]++; per[modo] += std::max(0L, m - nm); }
    g_abMs = 0; nm = m; fot++;
    g_fueraN = (fot / 60 & 1) ? g_fueraN0 : 0;
    if (fot % 240 == 0 && n[0] && n[1])
    {
        std::fprintf(stderr, "[fueraAB] sin: %.2f ms (%.1f personajes) | con: %.2f ms (%.1f personajes)\n", sum[0] / n[0], per[0] / n[0], sum[1] / n[1], per[1] / n[1]);
        for (int i = 0; i < 2; i++) sum[i] = per[i] = n[i] = 0;
    }
}
static inline float FuF(uint32_t a) { const uint32_t u = GLoad32(a); float f; std::memcpy(&f, &u, 4); return f; }
// true = este personaje (no el jugador) esta fuera de la pantalla y lejos. Apunta su nodo raiz para el hook de la animacion.
static bool FueraDePantalla(PPCContext& ctx, uint8_t* base, uint32_t act, bool jugador)
{
    if (g_fueraN < 2 && !g_fueraAB) return false;
    const PPCContext guarda = ctx;
    ctx.r3.u64 = act;
    PPC_CALL_INDIRECT_FUNC(GLoad32(GLoad32(act) + 340));   // Get3D
    const uint32_t raiz = ctx.r3.u32; bool fuera = false;
    if (raiz && GuestIsCommitted(raiz) && GuestIsCommitted(raiz + 276))
    {
        const float p[3] = {FuF(raiz + 264), FuF(raiz + 268), FuF(raiz + 272)};
        if (jugador) { std::memcpy(t_jugPos, p, 12); t_jugOk = true; }
        else if (t_jugOk)
        {
            const float dx = p[0] - t_jugPos[0], dy = p[1] - t_jugPos[1], dz = p[2] - t_jugPos[2];
            const uint32_t w = GLoad32(0x82B05A14), cam = w && GuestIsCommitted(w + 640) ? GLoad32(w + 640) : 0;
            if (cam && dx * dx + dy * dy + dz * dz > 512.0f * 512.0f)
            {
                ctx.r3.u64 = raiz; ctx.r4.u64 = cam; sub_821AE658(ctx, base);
                fuera = (ctx.r3.u32 & 0xFF) == 0;
            }
            if (!fuera) { const float D = std::sqrt(dx * dx + dy * dy + dz * dz); g_fuDist[D < 512 ? 0 : D < 1024 ? 1 : D < 2048 ? 2 : D < 3072 ? 3 : D < 4096 ? 4 : 5]++; }
            FueraR& f = t_fuera[(raiz >> 4) * 2654435761u >> 25];
            if (f.raiz != raiz) { f.raiz = raiz; f.n = (int)(raiz >> 5 & 7); }
            f.fot = GpuSwapCount(); f.fuera = fuera;
        }
    }
    ctx = guarda;
    return fuera;
}
extern "C" PPC_FUNC(__imp__sub_823707F0);
PPC_FUNC(sub_823707F0)
{
    static thread_local int dentro = 0;
    if (!g_fueraAB || dentro) { __imp__sub_823707F0(ctx, base); return; }
    dentro = 1; const double t = FueraReloj(); __imp__sub_823707F0(ctx, base); g_abMs += FueraReloj() - t; dentro = 0;
}
extern "C" PPC_FUNC(__imp__sub_8219DD90);
PPC_FUNC(sub_8219DD90)
{
    if (g_fueraN >= 2)
    {
        const uint32_t raiz = GLoad32(ctx.r3.u32 + 4);
        g_fuAni++;
        if (raiz)
        {
            FueraR& f = t_fuera[(raiz >> 4) * 2654435761u >> 25];
            if (f.raiz == raiz && f.fuera && GpuSwapCount() - f.fot <= 4 && ++f.n % g_fueraN) { g_fuAniSalta++; return; }
        }
    }
    __imp__sub_8219DD90(ctx, base);
}
extern "C" PPC_FUNC(__imp__sub_82651BE0);
static void MoveFuera(PPCContext& ctx, uint8_t* base, uint32_t self, uint32_t md, bool puede)
{   // une dos movimientos seguidos en uno; si algo cambia (entra en pantalla, salta, lo empujan) hace ya lo que tenia pendiente
    struct Pend { float dt = 0, d[3] = {0, 0, 0}; uint32_t fot = 0, res = 0; };
    static thread_local std::unordered_map<uint32_t, Pend> pend;
    if (pend.size() > 256) pend.clear();
    auto it = pend.find(self);
    if (!puede && it == pend.end()) { __imp__sub_82651BE0(ctx, base); return; }
    Pend& q = it == pend.end() ? pend[self] : it->second;
    const uint32_t fot = GpuSwapCount();
    if (q.dt > 0 && fot - q.fot > 4) q = Pend{};   // viejo: otro personaje o una carga por medio
    if (puede && q.dt == 0 && q.fot && fot - q.fot <= 4 && FuF(md) < 0.05f)
    {
        q.dt = FuF(md); for (int i = 0; i < 3; i++) q.d[i] = FuF(md + 16 + 4 * i);
        q.fot = fot; g_fuSalta++; ctx.r3.u64 = q.res; return;
    }
    uint32_t antes[4] = {GLoad32(md), GLoad32(md + 16), GLoad32(md + 20), GLoad32(md + 24)};
    if (q.dt > 0)
    {
        auto pon = [](uint32_t a, float f) { uint32_t u; std::memcpy(&u, &f, 4); GStore32(a, u); };
        pon(md, FuF(md) + q.dt); for (int i = 0; i < 3; i++) pon(md + 16 + 4 * i, FuF(md + 16 + 4 * i) + q.d[i]);
        __imp__sub_82651BE0(ctx, base);
        GStore32(md, antes[0]); for (int i = 0; i < 3; i++) GStore32(md + 16 + 4 * i, antes[1 + i]);
    }
    else __imp__sub_82651BE0(ctx, base);
    if (!puede) { pend.erase(self); return; }
    q = Pend{}; q.fot = fot; q.res = ctx.r3.u32;
}
PPC_FUNC(sub_82651BE0)
{
    const uint32_t self = ctx.r3.u32, md = ctx.r4.u32, act = t_moveActor;
    g_movN++;
    if (g_quietos < 2 || !act || act == GLoad32(0x82B05140)) { if (act) { g_movJug++; if (g_fueraAB) FueraAB(); FueraDePantalla(ctx, base, act, true); } __imp__sub_82651BE0(ctx, base); return; }
    const bool fuera = FueraDePantalla(ctx, base, act, false); g_fuMov++; g_fuFuera += fuera;
    thread_local std::unordered_map<uint32_t, Quieto> map;
    if (map.size() > 512) map.clear();
    Quieto& q = map[self];
    auto fl = [](uint32_t a) { const uint32_t u = GLoad32(a); float f; std::memcpy(&f, &u, 4); return f; };
    const uint32_t obj = GLoad32(self + 8);
    float pos[3], d[3] = {fl(md + 16), fl(md + 20), fl(md + 24)};
    auto near = [](const float* a, const float* b, float e) { return std::fabs(a[0] - b[0]) < e && std::fabs(a[1] - b[1]) < e && std::fabs(a[2] - b[2]) < e; };
    static const float zero[3] = {0, 0, 0};
    // 29GP: los sentados piden siempre el mismo desplazamiento (hacia la silla) y acaban en el mismo sitio: vale igual que estar quieto
    const bool quiet = obj && fl(md) > 0.0f && fl(self + 768) <= 0.0f && GLoad32(self + 864) == 0 && (fl(self + 780) <= 0.0f || !near(d, zero, 0.009f))
                    && GLoad32(self + 752) == 0 && GLoad32(self + 756) == 0 && GLoad32(self + 760) == 0 && QuietoPos(ctx, base, obj, pos);
    const bool same = quiet && q.obj == obj && q.flags == GLoad32(self + 500) && q.dir == GLoad32(md + 28) && q.ang[0] == GLoad32(md + 4) && q.ang[1] == GLoad32(md + 8)
                   && q.ang[2] == GLoad32(md + 12) && near(q.pos, pos, 0.001f) && near(q.disp, d, near(d, zero, 0.009f) ? 0.02f : 0.25f);
    // 29GQ: sentados que se mecen (nunca repiten posicion: oscilan un par de unidades, ~3 cm, hacia la silla). Se guarda un punto de
    // referencia; si en 20 veces no se han alejado mas de 2,5 unidades ni ha cambiado mucho lo pedido, tambien se saltan. Solo con un
    // desplazamiento pedido grande (la silla): los que andan se alejan de la referencia en un par de fotogramas.
    const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    const bool mece = quiet && dl > 20.0f && q.aObj == obj && near(q.aPos, pos, 2.5f) && near(q.aDisp, d, 0.35f * dl) && q.aDir == GLoad32(md + 28)
                   && q.aAng[0] == GLoad32(md + 4) && q.aAng[1] == GLoad32(md + 8) && q.aAng[2] == GLoad32(md + 12);
    if (g_fueraAB && fuera && quiet)
    {   // medida: camino recorrido (unidades de Havok, 1/7) frente al pedido, y salto de altura, con y sin juntar
        struct U { float p[3]; uint32_t fot; }; static std::unordered_map<uint32_t, U> ult; static double cam[2], ped[2], alt[2]; static long nn[2], par[2];
        U& u = ult[self]; const uint32_t ft = GpuSwapCount(); const int mo = g_fueraN >= 2;
        if (ft - u.fot <= 2) { const float ax = pos[0] - u.p[0], ay = pos[1] - u.p[1], az = std::fabs(pos[2] - u.p[2]); const double c = std::sqrt(ax * ax + ay * ay); if (c < 5) { cam[mo] += c * 7; ped[mo] += dl; alt[mo] = std::max(alt[mo], (double)az * 7); nn[mo]++; par[mo] += c < 0.01 && dl > 1; } }
        u = {{pos[0], pos[1], pos[2]}, ft};
        static long k = 0; if (++k % 3000 == 0) std::fprintf(stderr, "[fueraAB] camino/pedido sin %.3f (%ld, parados %ld, salto de altura max %.1f) con %.3f (%ld, parados %ld, salto %.1f)\n", cam[0] / std::max(1.0, ped[0]), nn[0], par[0], alt[0], cam[1] / std::max(1.0, ped[1]), nn[1], par[1], alt[1]);
    }
    if (!mece) { q.aObj = quiet ? obj : 0; q.aN = 0; q.aDir = GLoad32(md + 28); for (int i = 0; i < 3; i++) { q.aPos[i] = pos[i]; q.aDisp[i] = d[i]; q.aAng[i] = GLoad32(md + 4 + 4 * i); } }
    else if (q.aN < 1000) q.aN++;
    if (((same && q.still >= 8) || q.aN >= 20) && ++q.skip < g_quietos) { g_movSalta++; ctx.r3.u64 = q.res; return; }
    q.skip = 0;
    const uint32_t ang[3] = {GLoad32(md + 4), GLoad32(md + 8), GLoad32(md + 12)}, dir = GLoad32(md + 28);
    MoveFuera(ctx, base, self, md, g_fueraN >= 2 && g_fueraMov && fuera && quiet && (GLoad32(self + 500) & 0xF7) == 0);
    float p2[3] = {0, 0, 0};
    const bool still = quiet && QuietoPos(ctx, base, obj, p2) && near(p2, pos, 0.001f);
    const uint32_t flags = GLoad32(self + 500), res = ctx.r3.u32;
    static const bool diag = std::getenv("OBLIVION_QUIETOSDIAG") != nullptr;
    if (diag) { static std::map<uint32_t, int> cnt; if (!(same && still) && q.aN < 20 && cnt[self]++ % 100 == 40) std::fprintf(stderr, "[quieto?] actor %08X quiet %d same %d still %d: pos %g %g %g -> %g %g %g (antes %g %g %g), desp %g %g %g (antes %g %g %g), flags %08X/%08X, res %X/%X, ang %08X/%08X, push %08X %08X %08X t %g %g r864 %08X\n", act, quiet, same, still, pos[0], pos[1], pos[2], p2[0], p2[1], p2[2], q.pos[0], q.pos[1], q.pos[2], d[0], d[1], d[2], q.disp[0], q.disp[1], q.disp[2], q.flags, flags, q.res, res, q.ang[2], ang[2], GLoad32(self + 752), GLoad32(self + 756), GLoad32(self + 760), fl(self + 768), fl(self + 780), GLoad32(self + 864)); }
    if (!still) q.still = 0;
    else if (q.still == 0 || (same && q.res == res && q.flags == flags)) { if (q.still < 1000) q.still++; }
    else q.still = 1;
    q.obj = obj; q.flags = flags; q.res = res; q.dir = dir;
    for (int i = 0; i < 3; i++) { q.ang[i] = ang[i]; q.pos[i] = p2[i]; q.disp[i] = d[i]; }
}
// 29GR: sub_82594C70 = NiAVObject::GetProperty(tipo): recorre la lista de propiedades (this+420; nodo: sig +0, objeto +8) llamando por
// vtable+76 a NiProperty::Type(), que casi siempre es `li r3,N; blr`. Se lee ese codigo del invitado y se evita la llamada indirecta.
// Cache directa sin cerrojos: (direccion << 32) | (0x10000 | imm16) si es ese patron, (direccion << 32) | 0 si no lo es.
// Si algun Type() no es del patron se llama al original entero. OBLIVION_GETPROP=0 lo desactiva.
extern "C" PPC_FUNC(__imp__sub_82594C70);
static const bool g_getPropOn = [] { const char* e = std::getenv("OBLIVION_GETPROP"); return !(e && e[0] == '0'); }();
static std::atomic<uint64_t> g_gpCache[1024];
static std::atomic<long> g_gpHit{0}, g_gpFallback{0};
static const bool g_gpDiag = std::getenv("OBLIVION_GETPROPDIAG") != nullptr;
// 1 = tipo resuelto en ty; 0 = no es el patron
static inline int GpResolve(uint32_t fn, int32_t& ty)
{
    std::atomic<uint64_t>& e = g_gpCache[((fn >> 2) ^ (fn >> 12)) & 1023];
    const uint64_t v = e.load(std::memory_order_relaxed);
    if ((uint32_t)(v >> 32) == fn)
    {
        ty = (int32_t)(int16_t)(uint16_t)v;
        return (int)((v >> 16) & 1);
    }
    int ok = 0; int32_t t = 0;
    if (fn >= 0x82110000u && fn < 0x82B60000u - 8 && (fn & 3) == 0)
    {
        const uint32_t i0 = GLoad32(fn), i1 = GLoad32(fn + 4);
        if ((i0 >> 16) == 0x3860 && i1 == 0x4E800020u) { ok = 1; t = (int32_t)(int16_t)(uint16_t)i0; }
    }
    e.store(((uint64_t)fn << 32) | (ok ? 0x10000u : 0u) | (uint16_t)t, std::memory_order_relaxed);
    ty = t;
    return ok;
}
PPC_FUNC(sub_82594C70)
{
    if (!g_getPropOn) { __imp__sub_82594C70(ctx, base); return; }
    const int32_t want = ctx.r4.s32;
    if (want >= 10) { ctx.r3.u64 = 0; return; }
    uint32_t node = GLoad32(ctx.r3.u32 + 420);
    while (node)
    {
        const uint32_t next = GLoad32(node), obj = GLoad32(node + 8);   // el siguiente se lee antes que el objeto, como el original
        if (obj)
        {
            int32_t ty;
            if (!GpResolve(GLoad32(GLoad32(obj) + 76), ty)) { g_gpFallback.store(g_gpFallback.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); __imp__sub_82594C70(ctx, base); return; }
            if (ty == want) { g_gpHit.store(g_gpHit.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); ctx.r3.u64 = obj; return; }
        }
        node = next;
    }
    g_gpHit.store(g_gpHit.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    ctx.r3.u64 = 0;
}
extern std::atomic<long> g_shEsp, g_shLibre;   // 29GQ
void CarasReport()
{
    std::fprintf(stderr, "[copias] 10 s: %ld esperas al dibujo en curso, %ld evitadas\n", g_shEsp.exchange(0), g_shLibre.exchange(0));
    if (g_gpDiag) std::fprintf(stderr, "[getprop] 10 s: %ld nativas, %ld al original\n", g_gpHit.exchange(0), g_gpFallback.exchange(0));
    if (const long n = g_movN.exchange(0)) std::fprintf(stderr, "[quietos] 10 s: %ld movimientos de personajes (%ld del jugador), %ld saltados por estar quietos\n", n, g_movJug.exchange(0), g_movSalta.exchange(0));
    if (const long n = g_fuMov.exchange(0)) std::fprintf(stderr, "[fuera] 10 s: %ld movimientos de otros personajes, %ld fuera de la pantalla, %ld juntados; %ld esqueletos, %ld saltados; a la vista por distancia (512/1024/2048/3072/4096) %ld %ld %ld %ld %ld %ld\n", n, g_fuFuera.exchange(0), g_fuSalta.exchange(0), g_fuAni.exchange(0), g_fuAniSalta.exchange(0), g_fuDist[0].exchange(0), g_fuDist[1].exchange(0), g_fuDist[2].exchange(0), g_fuDist[3].exchange(0), g_fuDist[4].exchange(0), g_fuDist[5].exchange(0));   // 30BK
    std::fprintf(stderr, "[caras] 10 s: %ld mallas copiadas (%ld KB), %ld esperas evitadas; otras esperas a la GPU %ld (%ld ms)\n", g_caraN.exchange(0), g_caraKB.exchange(0), g_caraSalta.exchange(0), g_esperaOtras.exchange(0), g_esperaOtrasUs.exchange(0) / 1000);
}
PPC_FUNC(sub_82789040)
{
    GameWaitScope gw;   // 30AA
    if (t_caraSkip) { g_caraSalta++; ctx.r3.u64 = 1; return; }
    static const bool prof = std::getenv("OBLIVION_PROFILE") != nullptr, force = std::getenv("OBLIVION_WAIT640") != nullptr;
    const uint32_t obj = ctx.r3.u32;
    if (!force && !g_d640Seen.load(std::memory_order_relaxed) && GuestIsCommitted(obj + 640))
    {
        if (g_frame640 && GLoad32(obj + 640) != 0 && !t_isGpuThread)
        {   // 23BB: el contador baja cuando el hilo de la GPU termina el fotograma: se espera como mucho 30 ms
            auto t0 = std::chrono::steady_clock::now();
            while (GLoad32(obj + 640) != 0 && std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(30)) std::this_thread::yield();
        }
        ctx.r3.u64 = GLoad32(obj + 640) == 0 ? 1 : 0;
        {
            static std::atomic<long> ok{0}, no{0};
            if (ctx.r3.u64) ok++; else no++;
            if ((ok + no) % 2000 == 0) std::fprintf(stderr, "[espera640] %ld esperas resueltas, %ld agotadas (valor actual %u)\n", ok.load(), no.load(), GLoad32(obj + 640));
        }
        if (prof) g_w640N++;
        return;
    }
    if (!prof)
    {   // 24BW: cuenta las veces que la espera de fotogramas en vuelo se agota (el juego seguiria con la GPU atrasada)
        uint32_t v0 = GuestIsCommitted(obj + 640) ? GLoad32(obj + 640) : 0;
        auto t0 = std::chrono::steady_clock::now();
        if (g_copiaCaras && !force && v0 && !t_isGpuThread)
        {   // 29GM: sin la espera de las caras la cola de la GPU ya no se vacia en cada fotograma, y quien espera "a cero" (cargas,
            // inventario) agotaba los 30000 intentos (2 s). Se espera a los fotogramas pendientes al entrar, que es lo que hace falta.
            const uint32_t d0 = g_dec640.load(), mx = ctx.r4.u32; bool ok = false;
            for (uint32_t i = 0; !(ok = GLoad32(obj + 640) == 0 || g_dec640.load() - d0 >= v0) && i < mx; i++) { ctx.r3.u64 = 0; sub_828E34C8(ctx, base); }
            ctx.r3.u64 = ok ? 1 : 0;
            static std::atomic<int> nl{0};
            const long ms = (long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            if (ms > 500 && nl++ < 20) std::fprintf(stderr, "[espera640] larga: %ld ms hilo=%u inicial=%u ahora=%u avisos=%u max=%u lr=%08X\n", ms, CurrentThreadId(), v0, GLoad32(obj + 640), g_dec640.load() - d0, mx, (uint32_t)ctx.lr);
        }
        else __imp__sub_82789040(ctx, base);
        static std::atomic<long> nOk{0}, nNo{0}, nWait{0}; static std::atomic<long long> usTot{0};
        long us = (long)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
        if (ctx.r3.u32) nOk++; else nNo++;
        if (v0) { nWait++; usTot += us; g_esperaOtras++; g_esperaOtrasUs += us; }
        if ((nOk + nNo) % 1200 == 0) std::fprintf(stderr, "[espera640] %ld bien, %ld AGOTADAS, %ld tuvieron que esperar (media %lld us)\n", nOk.load(), nNo.load(), nWait.load(), nWait ? usTot.load() / nWait.load() : 0);
        return;
    }
    uint32_t mx = ctx.r4.u32, lr = (uint32_t)ctx.lr;
    uint32_t v0 = GuestIsCommitted(obj + 640) ? GLoad32(obj + 640) : 0;
    auto t0 = std::chrono::steady_clock::now();
    __imp__sub_82789040(ctx, base);
    long us = (long)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
    g_w640Us += us; g_w640N++;
    static int shown = 0;
    if (us > 5000 && shown++ < 15)
        std::fprintf(stderr, "[espera640] hilo=%u obj=%08X max=%u contador-inicial=%u tardo=%ld us lr=%08X resultado=%u\n", CurrentThreadId(), obj, mx, v0, us, lr, ctx.r3.u32);
}
// Resumen cada 10 s (con OBLIVION_PROFILE=1); se llama desde el perfilador.
static void Report640()
{
    std::fprintf(stderr, "[espera640] ultimos 10 s: %ld llamadas, %ld ms esperando; decrementos %ld por hilo (0 = hilo de la GPU):", g_w640N.exchange(0), g_w640Us.exchange(0) / 1000, g_d640N.exchange(0));
    for (int i = 0; i < 64; i++) if (uint32_t n = g_d640Thread[i].exchange(0)) std::fprintf(stderr, " %d=%u", i, n);
    std::fprintf(stderr, "\n");
}
PPC_FUNC(sub_827890A0)
{
    static const bool prof = std::getenv("OBLIVION_PROFILE") != nullptr;
    if (!g_d640Seen.exchange(true)) std::fprintf(stderr, "[espera640] primer decremento del contador: se vuelve a la espera original\n");
    if (prof) { g_d640N++; uint32_t t = t_isGpuThread ? 0 : CurrentThreadId(); g_d640Thread[t < 64 ? t : 63]++; }
    g_dec640++;   // 29GM: antes que el contador del juego (ver sub_822B41F8)
    // 29HL: el juego pone el contador a 0 (al cargar) aunque la GPU emulada aun deba avisos de fotogramas viejos (en la consola nunca va
    // tantos por detras). Esos avisos lo bajaban a 0xFFFFFFFF y toda espera "a cero" (las cabezas al cargar: 70000 vueltas = 20-30 s cada
    // una) se agotaba: la carga parecia colgada en cuanto el juego dejo de esperar a la GPU en los bloqueos de indices. Con el contador ya
    // a 0 el aviso no lo baja. OBLIVION_TOPE640=0 lo quita.
    static const bool kTope = [] { const char* e = std::getenv("OBLIVION_TOPE640"); return !(e && std::atoi(e) == 0); }();
    if (kTope && GuestIsCommitted(ctx.r3.u32 + 640))
    {   // el original es un lwarx/stwcx (resta atomica): aqui igual, pero sin pasar de 0
        uint32_t* p = (uint32_t*)(base + ctx.r3.u32 + 640);
        uint32_t cur = __atomic_load_n(p, __ATOMIC_ACQUIRE);
        for (;;)
        {
            const uint32_t v = __builtin_bswap32(cur);
            if (v == 0)
            {
                static std::atomic<int> nl{0};
                if (nl++ < 5) std::fprintf(stderr, "[espera640] aviso de fin de fotograma con el contador a 0 (lo habia puesto a 0 el juego): no se baja\n");
                return;
            }
            if (__atomic_compare_exchange_n(p, &cur, __builtin_bswap32(v - 1), false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return;
        }
    }
    __imp__sub_827890A0(ctx, base);
}
std::atomic<int> g_hiloJuego{0};   // 29GP (PC): hilo del sistema del juego, para OBLIVION_HOSTINC
#ifndef __SWITCH__
#include <sys/syscall.h>
#include <unistd.h>
#endif
PPC_FUNC(sub_82789018)
{
    g_640obj = ctx.r3.u32;
#ifndef __SWITCH__
    if (!g_hiloJuego.load(std::memory_order_relaxed)) g_hiloJuego = (int)syscall(SYS_gettid);
#endif
    static const bool prof = std::getenv("OBLIVION_PROFILE") != nullptr;
    static std::atomic<int> shown{0};
    if (prof && shown++ < 12)
    {
        std::fprintf(stderr, "[inc640] hilo=%u obj=%08X valor=%u lr=%08X pila:", t_isGpuThread ? 0 : CurrentThreadId(), ctx.r3.u32, GLoad32(ctx.r3.u32 + 640), (uint32_t)ctx.lr);
        uint32_t sp = ctx.r1.u32;
        for (int i = 0; i < 8 && sp > 0x1000 && sp < 0xF0000000u && !(sp & 3) && GuestIsCommitted(sp); i++)
        {
            uint32_t next = GLoad32(sp);
            if (next <= sp || (next & 3) || next >= 0xF0000000u || !GuestIsCommitted(next - 8)) break;
            std::fprintf(stderr, " %08X", GLoad32(next - 8)); sp = next;
        }
        std::fprintf(stderr, "\n");
    }
    __imp__sub_82789018(ctx, base);
}

// 23AR diagnostico (OBLIVION_HEAPDIAG=1): que hilos usan cada monticulo del juego y con que opciones.
// sub_828E72E8(heap, flags, size) = RtlAllocateHeap del juego; heap+20 = Flags, heap+24 = ForceFlags (bit 0 = HEAP_NO_SERIALIZE)
extern "C" PPC_FUNC(__imp__sub_828E72E8);
PPC_FUNC(sub_828E72E8)
{
    static const bool hd = std::getenv("OBLIVION_HEAPDIAG") != nullptr;
    if (hd)
    {
        static std::mutex m; static std::map<uint64_t, long> cnt; static long tot = 0;
        uint32_t heap = ctx.r3.u32, fl = ctx.r4.u32;
        uint32_t hf = GuestIsCommitted(heap + 24) ? GLoad32(heap + 20) : 0, hff = GuestIsCommitted(heap + 24) ? GLoad32(heap + 24) : 0;
        uint32_t tid = t_isGpuThread ? 0 : CurrentThreadId();
        std::lock_guard<std::mutex> g(m);
        long& c = cnt[((uint64_t)heap << 32) | tid];
        if (c++ == 0) std::fprintf(stderr, "[heapdiag] hilo %u usa el monticulo %08X (Flags=%08X ForceFlags=%08X flags llamada=%08X -> %s) lr=%08X\n",
                                   tid, heap, hf, hff, fl, ((hff | fl) & 1) ? "SIN cerrojo" : "con cerrojo", (uint32_t)ctx.lr);
        ++tot;
    }
    __imp__sub_828E72E8(ctx, base);
}

// ---- 23BB: diagnostico de la sincronizacion labial (solo con OBLIVION_FACEDIAG=1)
static const bool g_faceDiag = std::getenv("OBLIVION_FACEDIAG") != nullptr;
// sub_821C7A28(ruta) cambia la extension de la ruta de voz por ".lip"; la llaman sub_8222AAE8 y sub_8238A3A0.
static std::string GuestCStr(uint32_t a, size_t max = 200)
{
    std::string s;
    for (size_t i = 0; i < max && a && GuestIsCommitted(a + (uint32_t)i); i++) { char c = (char)GLoad8(a + (uint32_t)i); if (!c) break; s += (c >= 32 && c < 127) ? c : '?'; }
    return s;
}
static std::atomic<int> g_lipLog{0};
PPC_FUNC_IMPL(__imp__sub_821C7A28);
PPC_FUNC(sub_821C7A28)
{
    uint32_t p = ctx.r3.u32, lr = (uint32_t)ctx.lr;
    std::string before = GuestCStr(p);
    __imp__sub_821C7A28(ctx, base);
    if (g_faceDiag && g_lipLog++ < 40) std::fprintf(stderr, "[labios] nombre .lip: '%s' -> '%s' (resultado %u, desde %08X)\n", before.c_str(), GuestCStr(p).c_str(), ctx.r3.u32, lr);
}
PPC_FUNC_IMPL(__imp__sub_8222AAE8);
PPC_FUNC(sub_8222AAE8)
{
    uint32_t r3 = ctx.r3.u32, r4 = ctx.r4.u32, r5 = ctx.r5.u32, lr = (uint32_t)ctx.lr;
    __imp__sub_8222AAE8(ctx, base);
    if (g_faceDiag && g_lipLog++ < 40) std::fprintf(stderr, "[labios] sub_8222AAE8(r3=%08X r4=%08X '%s' r5=%08X) -> %08X desde %08X\n", r3, r4, GuestCStr(r4, 120).c_str(), r5, ctx.r3.u32, lr);
}
PPC_FUNC_IMPL(__imp__sub_8238A3A0);
PPC_FUNC(sub_8238A3A0)
{
    uint32_t r3 = ctx.r3.u32, r4 = ctx.r4.u32, r5 = ctx.r5.u32, lr = (uint32_t)ctx.lr;
    __imp__sub_8238A3A0(ctx, base);
    if (g_faceDiag && g_lipLog++ < 40) std::fprintf(stderr, "[labios] sub_8238A3A0(r3=%08X r4=%08X '%s' r5=%08X) -> %08X desde %08X\n", r3, r4, GuestCStr(r4, 120).c_str(), r5, ctx.r3.u32, lr);
}
#define LIP_HOOK(fn) \
PPC_FUNC_IMPL(__imp__##fn); \
PPC_FUNC(fn) \
{ \
    uint32_t r3 = ctx.r3.u32, r4 = ctx.r4.u32, r5 = ctx.r5.u32, lr = (uint32_t)ctx.lr; \
    std::string s3 = GuestCStr(r3, 120), s4 = GuestCStr(r4, 120); \
    __imp__##fn(ctx, base); \
    static std::atomic<int> n{0}; \
    if (g_faceDiag && n++ < 25) std::fprintf(stderr, "[labios] " #fn "(r3=%08X '%s' r4=%08X '%s' r5=%08X) -> %08X desde %08X\n", r3, s3.c_str(), r4, s4.c_str(), r5, ctx.r3.u32, lr); \
}
LIP_HOOK(sub_823ECEC8)
PPC_FUNC_IMPL(__imp__sub_821C7320);
PPC_FUNC(sub_821C7320)
{
    std::string path = GuestCStr(ctx.r3.u32, 160); uint32_t r4 = ctx.r4.u32;
    __imp__sub_821C7320(ctx, base);
    uint32_t obj = ctx.r3.u32;
    static std::atomic<int> n{0};
    if (g_faceDiag && n++ < 3 && obj)
    {
        std::fprintf(stderr, "[labios] LipTask %08X creada para '%s' (r4=%u); se vigila su contenido\n", obj, path.c_str(), r4);
        std::thread([obj] {
            for (int t = 0; t < 12; t++)
            {
                std::fprintf(stderr, "[labios] tarea %08X t=%.1fs:", obj, t * 0.5);
                for (int i = 0; i < 16; i++) std::fprintf(stderr, " %08X", GuestIsCommitted(obj + 4 * i) ? GLoad32(obj + 4 * i) : 0xDEADDEADu);
                std::fprintf(stderr, "\n");
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
            }
        }).detach();
    }
}
LIP_HOOK(sub_821C7848)

// ---- 23BB: contadores de llamadas a funciones de FaceGen (diagnostico de las bocas) ----
static std::atomic<long> g_fgCnt[30];
static const char* g_fgName[30] = {"822BFA08","822BF880","822BF5D0","822BF350","822AAF50","822AB128","822AB3F0","822AD710","822AD818","822AB610","822AB720","822AB8E8","822ABC28","822ABD18","822ABE58","822ABEB8","822AC028","822AC1E0","822AC230","822ABB58","822AC3B0","822AC2A8","822AC4F0","822ACAB0","822ACB20","822AD0F8","822C2D18","8259F268","825A1628","825A12B8"};
PPC_FUNC_IMPL(__imp__sub_822BFA08);
static std::mutex g_fgMu; static std::map<uint32_t, std::pair<uint32_t,long>> g_fgDst;   // destino -> (vertices, llamadas)
PPC_FUNC(sub_822BFA08) { CaraApply caraApply(ctx.r4.u32); if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[0]++; { uint32_t q = ctx.r4.u32; uint32_t dst = GuestIsCommitted(q) ? GLoad32(q) : 0, st = GuestIsCommitted(q + 4) ? GLoad32(q + 4) : 0; if (g_faceDiag) { std::lock_guard<std::mutex> lk(g_fgMu); auto& e = g_fgDst[dst]; e.first = ctx.r5.u32 | (st << 20); e.second++; if (ctx.r5.u32 > 1000) { static double mx = 0; static long nz = 0, tot = 0; tot++; if (ctx.f1.f64 != 0) nz++; if (ctx.f1.f64 > mx) mx = ctx.f1.f64; if (tot <= 6) { uint32_t m = ctx.r3.u32, dp = GLoad32(m + 4), cnt = GLoad32(m + 8); long nzb = 0; uint32_t bytes = std::min<uint32_t>(cnt * 12, 65536); for (uint32_t b2 = 0; b2 < bytes; b2 += 4) if (GuestIsCommitted(dp + b2) && GLoad32(dp + b2)) nzb++; std::fprintf(stderr, "[facegen] morph cabeza %08X: datos %08X, %u vertices, palabras no nulas %ld de %u; primeras:", m, dp, cnt, nzb, bytes / 4); for (int k = 0; k < 8; k++) std::fprintf(stderr, " %08X", GuestIsCommitted(dp + 4*k) ? GLoad32(dp + 4 * k) : 0); std::fprintf(stderr, " | morph:"); for (int k = 0; k < 8; k++) std::fprintf(stderr, " %08X", GLoad32(m + 4*k)); std::fprintf(stderr, "\n"); }
 if (tot % 100 == 0) std::fprintf(stderr, "[facegen] cabeza: %ld morphs, %ld con peso no nulo, peso maximo %g (ultimo morph %08X peso %g)\n", tot, nz, mx, ctx.r3.u32, ctx.f1.f64); } } } uint32_t vbq = GuestIsCommitted(ctx.r4.u32) ? GLoad32(ctx.r4.u32) : 0; uint32_t nv = ctx.r5.u32;
    { static int once = 0; if (g_faceDiag && !once++) { uint32_t obj = GLoad32(0x82A96628), vt = obj ? GLoad32(obj) : 0, fn = vt ? GLoad32(vt + 76) : 0; std::fprintf(stderr, "[facegen] objeto del bloqueo %08X vtable %08X funcion+76 = %08X\n", obj, vt, fn); } }
    __imp__sub_822BFA08(ctx, base);
    if (g_faceDiag && nv > 1000 && vbq) { static int nh = 0; if (nh++ % 40 == 0) { uint32_t h = 2166136261u; for (uint32_t i = 0; i < nv * 12; i++) { h ^= GLoad32(vbq + 4 * i); h *= 16777619u; } std::fprintf(stderr, "[facegen] tras morph: bufer %08X hash %08X (llamada %d)\n", vbq, h, nh); } } }
static struct FgDstRep { FgDstRep() { if (std::getenv("OBLIVION_FACEDIAG")) std::thread([] { for (;;) { std::this_thread::sleep_for(std::chrono::seconds(4)); std::lock_guard<std::mutex> lk(g_fgMu); if (g_fgDst.empty()) continue; std::string s; for (auto& kv : g_fgDst) { char b[80]; std::snprintf(b, sizeof b, " %08X(v%u,st%u)x%ld", kv.first, kv.second.first & 0xFFFFF, kv.second.first >> 20, kv.second.second); s += b; } std::fprintf(stderr, "[facegen] destinos de morphs estadisticos en 4 s:%s\n", s.c_str()); g_fgDst.clear(); } }).detach(); } } g_fgDstRep;
PPC_FUNC_IMPL(__imp__sub_822BF880);
PPC_FUNC(sub_822BF880) { CaraApply caraApply(ctx.r4.u32); if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[1]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822BF880 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822BF880(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822BF5D0);
PPC_FUNC(sub_822BF5D0) { CaraApply caraApply(ctx.r4.u32); if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[2]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 4) { uint32_t q = ctx.r4.u32; std::fprintf(stderr, "[facegen] sub_822BF5D0 r3=%08X r5=%u f1=%g desde %08X; *r3:", ctx.r3.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); for (int k = 0; k < 8; k++) std::fprintf(stderr, " %08X", GLoad32(ctx.r3.u32 + 4*k)); std::fprintf(stderr, " | *r4(%08X):", q); for (int k = 0; k < 8; k++) std::fprintf(stderr, " %08X", GuestIsCommitted(q+4*k) ? GLoad32(q + 4*k) : 0); std::fprintf(stderr, "\n"); } __imp__sub_822BF5D0(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822BF350);
PPC_FUNC(sub_822BF350) { CaraApply caraApply(ctx.r4.u32); if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[3]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822BF350 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822BF350(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822AAF50);
PPC_FUNC(sub_822AAF50) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[4]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822AAF50 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822AAF50(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822AB128);
PPC_FUNC(sub_822AB128) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[5]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822AB128 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822AB128(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822AB3F0);
PPC_FUNC(sub_822AB3F0) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[6]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822AB3F0 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822AB3F0(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822AD710);
PPC_FUNC(sub_822AD710) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[7]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822AD710 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822AD710(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822AD818);
PPC_FUNC(sub_822AD818) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[8]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822AD818 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822AD818(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822AB610);
PPC_FUNC(sub_822AB610) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[9]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822AB610 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822AB610(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822AB720);
PPC_FUNC(sub_822AB720) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[10]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822AB720 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822AB720(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822AB8E8);
PPC_FUNC(sub_822AB8E8) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[11]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822AB8E8 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822AB8E8(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822ABC28);
PPC_FUNC(sub_822ABC28) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[12]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822ABC28 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822ABC28(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822ABD18);
PPC_FUNC(sub_822ABD18) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[13]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822ABD18 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822ABD18(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822ABE58);
PPC_FUNC(sub_822ABE58) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[14]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822ABE58 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822ABE58(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822ABEB8);
PPC_FUNC(sub_822ABEB8) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[15]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822ABEB8 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822ABEB8(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822AC028);
PPC_FUNC(sub_822AC028) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[16]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822AC028 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822AC028(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822AC1E0);
PPC_FUNC(sub_822AC1E0) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[17]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822AC1E0 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822AC1E0(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822AC230);
PPC_FUNC(sub_822AC230) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[18]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822AC230 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822AC230(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822ABB58);
PPC_FUNC(sub_822ABB58) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[19]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822ABB58 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822ABB58(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822AC3B0);
PPC_FUNC(sub_822AC3B0) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[20]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822AC3B0 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822AC3B0(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822AC2A8);
PPC_FUNC(sub_822AC2A8) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[21]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822AC2A8 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822AC2A8(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822AC4F0);
PPC_FUNC(sub_822AC4F0) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[22]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822AC4F0 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822AC4F0(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822ACAB0);
PPC_FUNC(sub_822ACAB0) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[23]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822ACAB0 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822ACAB0(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822ACB20);
PPC_FUNC(sub_822ACB20) { ESC_TOCA("822ACB20"); if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[24]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822ACB20 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822ACB20(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822AD0F8);
PPC_FUNC(sub_822AD0F8) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[25]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822AD0F8 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822AD0F8(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822C2D18);
PPC_FUNC(sub_822C2D18) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[26]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_822C2D18 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_822C2D18(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_8259F268);
static void Nodo8259F268(PPCContext& ctx, uint8_t* base);   // 30GC, mas abajo
PPC_FUNC(sub_8259F268) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[27]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_8259F268 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); Nodo8259F268(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_825A1628);
// (sub_825A1628: ver 30EE)
PPC_FUNC_IMPL(__imp__sub_825A12B8);
PPC_FUNC(sub_825A12B8) { if (__builtin_expect(g_faceDiag, 0)) g_fgCnt[29]++; static std::atomic<int> n{0}; if (g_faceDiag && n++ < 2) std::fprintf(stderr, "[facegen] sub_825A12B8 r3=%08X r4=%08X r5=%08X f1=%g desde %08X\n", ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.f1.f64, (uint32_t)ctx.lr); __imp__sub_825A12B8(ctx, base); }
static struct FgReporter { FgReporter() { if (std::getenv("OBLIVION_FACEDIAG")) std::thread([] { long last[30] = {}; for (;;) { std::this_thread::sleep_for(std::chrono::seconds(3)); std::string s; for (int i = 0; i < 30; i++) { long c = g_fgCnt[i].load(); if (c != last[i]) { char b[64]; std::snprintf(b, sizeof b, " %s:+%ld", g_fgName[i], c - last[i]); s += b; last[i] = c; } } if (!s.empty()) std::fprintf(stderr, "[facegen] llamadas en 3 s:%s\n", s.c_str()); } }).detach(); } } g_fgReporter;

// ---- 23BD: diagnostico del cierre al guardar (sub_8235A520 llama a sub_82186808, que separa una ruta, con r6) ----
PPC_FUNC_IMPL(__imp__sub_8235A520);
PPC_FUNC(sub_8235A520)
{
    static std::atomic<int> n{0};
    if (n++ < 20)
    {
        std::fprintf(stderr, "[guardar-diag] sub_8235A520 r3=%08X r4=%08X r5=%08X r6=%08X r7=%08X desde %08X; r6 texto='%s' r4 texto='%s'\n",
                     ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, (uint32_t)ctx.lr, GuestCStr(ctx.r6.u32, 80).c_str(), GuestCStr(ctx.r4.u32, 80).c_str());
        if (ctx.r6.u32 && GuestIsCommitted(ctx.r6.u32))
        {
            std::fprintf(stderr, "[guardar-diag]   r6 bytes:");
            for (int k = 0; k < 16; k++) std::fprintf(stderr, " %08X", GLoad32(ctx.r6.u32 + 4 * k));
            uint32_t p0 = GLoad32(ctx.r6.u32);
            std::fprintf(stderr, "\n[guardar-diag]   *r6=%08X texto='%s'; r6+4 -> '%s'\n", p0, GuestCStr(p0, 80).c_str(), GuestCStr(GLoad32(ctx.r6.u32 + 4), 80).c_str());
            uint32_t f428 = GLoad32(ctx.r6.u32 + 428);
            std::fprintf(stderr, "[guardar-diag]   campo +428=%08X; +416..+440:", f428);
            for (int k = 0; k < 7; k++) std::fprintf(stderr, " %08X", GLoad32(ctx.r6.u32 + 416 + 4 * k));
            if (f428 && GuestIsCommitted(f428)) { std::fprintf(stderr, "\n[guardar-diag]   *+428:"); for (int k = 0; k < 12; k++) std::fprintf(stderr, " %08X", GLoad32(f428 + 4 * k)); std::fprintf(stderr, " nombre fichero='%s'", GuestCStr(f428 + 0x108, 42).c_str()); std::string dn; for (int k = 0; k < 128; k++) { uint16_t c = GLoad16(f428 + 8 + 2 * k); if (!c) break; dn += (c >= 32 && c < 127) ? (char)c : '?'; } std::fprintf(stderr, " nombre visible='%s'", dn.c_str()); }
            std::fprintf(stderr, "\n");
        }
        std::fflush(stderr);
    }
    __imp__sub_8235A520(ctx, base);
}

// ---- 23BF: cierre al guardar partida ----------------------------------------------------------------------
// sub_82185A68 construye un SaveGameFile (448 bytes) por partida y sub_8214A530 copia ahi su XCONTENT_DATA en un bloque
// apuntado por el campo +428, que solo reserva si el campo vale 0. El constructor no inicializa ese campo (cuenta con memoria
// a cero) y en el port llegaba con basura (p. ej. 2): copiaba a la direccion 2 y luego el menu de guardar fallaba al leerla.
// Si el campo no es un puntero valido del juego, se pone a 0 para que se reserve el bloque.
PPC_FUNC_IMPL(__imp__sub_8214A530);
PPC_FUNC(sub_8214A530)
{
    uint32_t obj = ctx.r3.u32;
    if (obj && GuestIsCommitted(obj + 428))
    {
        uint32_t f = GLoad32(obj + 428);
        if (f && (f < 0x40000000u || !GuestIsCommitted(f)))
        {
            static int n = 0; if (n++ < 5) std::fprintf(stderr, "[guardar] SaveGameFile %08X: campo +428 con basura (%08X), se pone a 0\n", obj, f);
            GStore32(obj + 428, 0);
        }
    }
    __imp__sub_8214A530(ctx, base);
}

// ---- 23BN: el sub-asignador del juego (memoria fisica de recursos de D3D) libera bloques sin pasar por el sistema ----------
// sub_82111568(asignador r3, bloque r4) mete el bloque en su lista de libres (cabecera: +4 tamano en los 28 bits bajos, +8/+12
// enlaces). Si despues volcabamos a esa memoria un resolve viejo que guardabamos en la GPU (FlushRT), pisaba las cabeceras y el
// juego se cerraba al salir a la calle (sub_82111568 escribiendo en 0x3F800008). Se anota la liberacion para que FlushRT la vea.
void PhysNoteFreed(uint32_t phys, uint32_t size);
PPC_FUNC_IMPL(__imp__sub_82111568);
PPC_FUNC(sub_82111568)
{
    uint32_t blk = ctx.r4.u32;
    if (blk >= 0xA0000000u && GuestIsCommitted(blk + 4))
    {
        uint32_t size = GLoad32(blk + 4) & 0x0FFFFFFFu;
        if (size >= 16 && size < 0x10000000u) PhysNoteFreed(blk & 0x1FFFFFFFu, size);
    }
    __imp__sub_82111568(ctx, base);
}

// ---- 24CH diagnostico (OBLIVION_TEXLOADLOG=1): el cargador de texturas del juego (827A3A50) y quien lo llama para las
// texturas FaceGen de las manos (822AF388 / 822B2A98). Anota los argumentos y el texto (ruta) al que apunten.
static std::string GuestStr(uint32_t a)
{
    std::string s;
    if (a < 0x40000000u || a >= 0xF0000000u || !GuestIsCommitted(a)) return s;
    for (int i = 0; i < 120; i++) { uint8_t c = *(g_base + a + i); if (!c) break; if (c < 32 || c > 126) return std::string(); s += (char)c; }
    return s.size() >= 4 ? s : std::string();
}
static void TexLogArgs(const char* tag, PPCContext& ctx)
{
    static const bool on = std::getenv("OBLIVION_TEXLOADLOG") != nullptr;
    static int n = 0;
    if (!on || n++ > 400) return;
    uint32_t r[6] = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32};
    std::string strs;
    for (int i = 0; i < 6; i++)
    {
        std::string s = GuestStr(r[i]);
        if (!s.empty()) strs += " r" + std::to_string(i + 3) + "=\"" + s + "\"";
        if (GuestIsCommitted(r[i]) && r[i] >= 0x40000000u)   // tambien un nivel de indireccion (objetos con nombre)
            for (int k = 0; k < 16; k++) { std::string t = GuestStr(GLoad32(r[i] + 4 * k)); if (!t.empty()) { strs += " *(r" + std::to_string(i + 3) + "+" + std::to_string(4 * k) + ")=\"" + t + "\""; break; } }
    }
    std::fprintf(stderr, "[texload] %s r3=%08X r4=%08X r5=%08X r6=%08X r7=%08X r8=%08X lr=%08X%s\n", tag, r[0], r[1], r[2], r[3], r[4], r[5], (uint32_t)ctx.lr, strs.c_str());
}
PPC_FUNC_IMPL(__imp__sub_827A3A50);
PPC_FUNC(sub_827A3A50) { TexLogArgs("827A3A50", ctx); __imp__sub_827A3A50(ctx, base); }
PPC_FUNC_IMPL(__imp__sub_822AF388);
PPC_FUNC(sub_822AF388)
{
    TexLogArgs("822AF388", ctx);
    static const bool on = std::getenv("OBLIVION_TEXLOADLOG") != nullptr;
    if (on)
    {
        auto F = [](uint32_t a) { uint32_t v = GLoad32(a); float f; std::memcpy(&f, &v, 4); return f; };
        uint64_t dv = ((uint64_t)GLoad32(0x820B3A90) << 32) | GLoad32(0x820B3A94); double d; std::memcpy(&d, &dv, 8);
        uint32_t o = ctx.r3.u32, w = GLoad32(o + 28), h = GLoad32(o + 32), b = GLoad32(o + 12 + 4), e = GLoad32(o + 12 + 8);
        std::fprintf(stderr, "[facegen] bufer %08X-%08X  f31(82A86B08)=%g f0(820B40EC)=%g relleno(82083468)=%g\n", GLoad32(o + 16), GLoad32(o + 20), F(0x82A86B08), F(0x820B40EC), F(0x82083468));
        std::fprintf(stderr, "[facegen] 822AF388: min(f13)=%g max(f9)=%g escala(f10)=%g f11=%g  %ux%u texeles=%u\n", F(0x820B3F6C), F(0x820B3F68), F(0x8206E0D0), d, w, h, (e - b) / 16);
        for (uint32_t i = 0; i < 6 && b + 16 * i < e; i++)
            std::fprintf(stderr, "[facegen]   texel %u: %g %g %g %g\n", i, F(b + 16 * i), F(b + 16 * i + 4), F(b + 16 * i + 8), F(b + 16 * i + 12));
    }
    uint32_t o3 = ctx.r3.u32, vb = GLoad32(o3 + 12 + 4), ve = GLoad32(o3 + 12 + 8);
    { void VTrapDump(); VTrapDump(); static const bool vs = std::getenv("OBLIVION_VSTEP") != nullptr; if (vs) { void VStepDump(); VStepDump(); } }
    __imp__sub_822AF388(ctx, base);
    static const bool vt = std::getenv("OBLIVION_VTRAP") != nullptr;
    (void)vt;
}
PPC_FUNC_IMPL(__imp__sub_822B2A98);
PPC_FUNC(sub_822B2A98) { TexLogArgs("822B2A98", ctx); __imp__sub_822B2A98(ctx, base); }


// ---- 29CQ diagnostico: OBLIVION_SETTINGS=<prefijos separados por comas> (p. ej. fLOD,uGrid,fGrass): a los 30 s busca en la
// imagen del juego los nombres de ajustes (estilo INI "nombre:Seccion") que empiezan por esos prefijos, los objetos que apuntan a
// cada nombre (valor de 4 bytes justo antes del puntero) y muestra el valor como float y como entero.
static void SettingsScanStart()
{
    const char* e = std::getenv("OBLIVION_SETTINGS");
    if (!e) return;
    std::string pref(e);
    std::thread([pref] {
        std::this_thread::sleep_for(std::chrono::seconds(30));
        std::vector<std::string> ps; size_t a = 0;
        while (a < pref.size()) { size_t b = pref.find(',', a); if (b == std::string::npos) b = pref.size(); ps.push_back(pref.substr(a, b - a)); a = b + 1; }
        const uint32_t lo = 0x82000000u, hi = 0x83000000u;
        std::vector<std::pair<uint32_t, std::string>> names;
        for (uint32_t ad = lo; ad < hi; ad++)
        {
            if (!GuestIsCommitted(ad)) { ad = (ad | 0xFFF); continue; }
            for (auto& p : ps)
                if (std::memcmp(g_base + ad, p.c_str(), p.size()) == 0 && (ad == lo || g_base[ad - 1] == 0))
                {
                    std::string s; for (uint32_t k = 0; k < 64 && g_base[ad + k]; k++) s += (char)g_base[ad + k];
                    if (s.find(':') != std::string::npos) names.push_back({ad, s});
                }
        }
        std::fprintf(stderr, "[ajustes] %zu nombres encontrados\n", names.size());
        for (auto& n : names)
        {
            int found = 0;
            for (uint32_t ad = 0x82000000u; ad < 0x83000000u && found < 3; ad += 4)
            {
                if (!GuestIsCommitted(ad)) { ad = (ad | 0xFFF) - 3; continue; }
                if (GLoad32(ad) != n.first) continue;
                uint32_t v = GLoad32(ad - 4); float f; std::memcpy(&f, &v, 4);
                std::fprintf(stderr, "[ajustes] %-40s nombre@%08X objeto@%08X valor=%08X (float %g, entero %d)\n", n.second.c_str(), n.first, ad - 4, v, f, (int)v);
                found++;
            }
            if (!found) std::fprintf(stderr, "[ajustes] %-40s nombre@%08X sin objeto\n", n.second.c_str(), n.first);
        }
    }).detach();
}
static struct SettingsScanInit { SettingsScanInit() { SettingsScanStart(); } } g_settingsScanInit;

// ---- 29CQ: OBLIVION_AJUSTES="nombre:Seccion=valor,..." cambia ajustes internos del juego (la version de Xbox no lee Oblivion.ini).
// Localiza cada ajuste por su nombre (objeto de 8 bytes: valor + puntero al nombre) y escribe el valor (float si el nombre empieza
// por 'f', entero si no). Se aplica en cuanto el ajuste tiene su valor inicial y se vuelve a imponer durante 2 minutos por si el
// juego lo reinicia al arrancar.
static void AjustesStart()
{
    // Perfiles con nombre: OBLIVION_DISTANCIA=medio|alto (medido en la ultima partida: Xbox 32 fps, medio 26, alto 21)
    std::string spec;
    if (const char* d = std::getenv("OBLIVION_DISTANCIA"))
    {
        if (!std::strcmp(d, "medio")) spec = "fLODFadeOutMultObjects:LOD=10,fLODFadeOutMultItems:LOD=5,fLODFadeOutMultActors:LOD=10,fGrassStartFadeDistance:Grass=3500,fGrassEndDistance:Grass=4500";
        else if (!std::strcmp(d, "alto")) spec = "fLODFadeOutMultObjects:LOD=15,fLODFadeOutMultItems:LOD=15,fLODFadeOutMultActors:LOD=15,fGrassStartFadeDistance:Grass=7000,fGrassEndDistance:Grass=8000";
    }
    if (const char* e = std::getenv("OBLIVION_AJUSTES")) { if (*e) { if (!spec.empty()) spec += ","; spec += e; } }
    if (spec.empty()) return;
    std::thread([spec] {
        struct A { std::string name; std::string val; uint32_t obj = 0; };
        std::vector<A> as; size_t a = 0;
        while (a < spec.size())
        {
            size_t b = spec.find(',', a); if (b == std::string::npos) b = spec.size();
            std::string it = spec.substr(a, b - a); a = b + 1;
            size_t eq = it.find('='); if (eq == std::string::npos) continue;
            as.push_back({it.substr(0, eq), it.substr(eq + 1)});
        }
        auto findObj = [](const std::string& nm) -> uint32_t {
            uint32_t nameAd = 0;
            for (uint32_t ad = 0x82000000u; ad < 0x83000000u && !nameAd; ad++)
            {
                if (!GuestIsCommitted(ad)) { ad |= 0xFFF; continue; }
                if (g_base[ad] == (uint8_t)nm[0] && std::memcmp(g_base + ad, nm.c_str(), nm.size() + 1) == 0) nameAd = ad;
            }
            if (!nameAd) return 0;
            for (uint32_t ad = 0x82000000u; ad < 0x83000000u; ad += 4)
            {
                if (!GuestIsCommitted(ad)) { ad = (ad | 0xFFF) - 3; continue; }
                if (GLoad32(ad) == nameAd) return ad - 4;
            }
            return 0;
        };
        std::this_thread::sleep_for(std::chrono::seconds(10));   // no recorrer la memoria mientras se carga el ejecutable
        for (int t = 0; t < 1200; t++)
        {
            for (auto& x : as)
            {
                if (!x.obj) { x.obj = findObj(x.name); if (!x.obj) continue; std::fprintf(stderr, "[ajustes] %s en %08X (valor inicial %08X)\n", x.name.c_str(), x.obj, GLoad32(x.obj)); }
                uint32_t v;
                if (x.name[0] == 'f') { float f = (float)std::atof(x.val.c_str()); std::memcpy(&v, &f, 4); }
                else v = (uint32_t)std::strtoul(x.val.c_str(), nullptr, 0);
                if (GLoad32(x.obj) != v) { GStore32(x.obj, v); if (t < 50 || t % 100 == 0) std::fprintf(stderr, "[ajustes] %s = %s\n", x.name.c_str(), x.val.c_str()); }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }).detach();
}
static struct AjustesInit { AjustesInit() { AjustesStart(); } } g_ajustesInit;

// ---- 29FN: memcpy del juego (sub_828CE600, la del CRT de la Xbox: 264 instrucciones PowerPC copiando de 8 en 8) con la nativa ----
// memcpy(r3 = destino, r4 = origen, r5 = bytes) -> r3 = destino. ~1 % del hilo del juego. Si las zonas se solapan con el destino
// por delante del origen (la copia hacia delante de la original "arrastra" datos), se usa la original para dar el mismo resultado.
// OBLIVION_MEMCPYNATIVA=0 la quita.
extern "C" PPC_FUNC(__imp__sub_828CE600);
static inline uint32_t FoldAddr(uint32_t a)
{
#ifdef __SWITCH__
    return PPC_FOLD_REAL(a);
#else
    return a;   // en el PC los alias 0xC0/0xE0 existen de verdad
#endif
}
PPC_FUNC(sub_828CE600)
{
    static const bool on = [] { const char* e = std::getenv("OBLIVION_MEMCPYNATIVA"); return !(e && std::atoi(e) == 0); }();
    const uint32_t d = ctx.r3.u32, s = ctx.r4.u32, n = ctx.r5.u32;
    if (!on || (d > s && d - s < n) || (uint64_t)d + n > 0x100000000ull || (uint64_t)s + n > 0x100000000ull) { __imp__sub_828CE600(ctx, base); return; }
    if (n) std::memmove(base + FoldAddr(d), base + FoldAddr(s), n);
    ctx.r3.u64 = d;
}

// ---- 29FO: sub_8227BE68(obj, nombre): busqueda por nombre sin distinguir mayusculas (3,2 % del hilo del juego) --------------------
// La original mide el texto (strlen), reserva sitio en la pila (alloca), copia el texto en minusculas letra a letra
// (tolower = sub_828CB750: 'A'..'Z' -> +32, el resto igual) y llama a sub_8283F1F8(obj, copia). Aqui la longitud y la copia se hacen
// en nativo; la copia queda en la pila del invitado igual que en la original (marco de 144 bytes + texto), y luego se llama a la
// misma funcion. Los registros r25-r31 que la original guarda y restaura no se tocan. OBLIVION_NOMBRENATIVO=0 la quita.
extern "C" PPC_FUNC(__imp__sub_8227BE68);
PPC_FUNC(sub_8283F1F8);
PPC_FUNC(sub_8227BE68)
{
    static const bool on = [] { const char* e = std::getenv("OBLIVION_NOMBRENATIVO"); return !(e && std::atoi(e) == 0); }();
    const uint32_t s = ctx.r4.u32;
    if (!on || !s) { __imp__sub_8227BE68(ctx, base); return; }
    const uint8_t* src = base + FoldAddr(s);
    const size_t len = std::strlen((const char*)src);
    if (len > 0x10000) { __imp__sub_8227BE68(ctx, base); return; }
    const uint32_t r1 = ctx.r1.u32, frame = 144 + (uint32_t)((len + 1 + 15) & ~(size_t)15);
    const uint32_t nr1 = r1 - frame, buf = nr1 + 80;
    GStore32(nr1, r1);   // enlace al marco anterior (como stwu)
    uint8_t* dst = base + buf;
    for (size_t i = 0; i < len; i++) { uint8_t c = src[i]; dst[i] = (uint8_t)(c - 'A') < 26u ? (uint8_t)(c + 32) : c; }
    dst[len] = 0;
    ctx.r1.u64 = nr1;
    ctx.r4.u64 = buf;   // r3 = obj sin cambiar
    ctx.lr = 0x8227BF04u;   // (direccion de vuelta de la llamada original)
    sub_8283F1F8(ctx, base);
    ctx.r1.u64 = r1;
}

// ---- 29FR: cache del dynamic_cast del juego para herencia multiple (sub_828C9100 = FindMITargetTypeInstance del CRT de MSVC) ----
// __RTDynamicCast (sub_828C94D8) la llama con r3 = objeto completo, r4 = localizador (COL), r5 = tipo de origen, r6 = desplazamiento
// del subobjeto de origen, r7 = tipo de destino, y devuelve r3 = descriptor de la clase base (dato fijo de la imagen) o 0. Recorre
// todas las bases comparando nombres de tipo con strcmp: 1,7 % del hilo del juego. Si ninguna base usa herencia virtual (pdisp < 0
// en todas: entonces el objeto no interviene), el resultado solo depende de (COL, origen, desplazamiento, destino) y se guarda en una
// cache por hilo. OBLIVION_RTTICACHE=0 la quita.
extern "C" PPC_FUNC(__imp__sub_828C9100);
PPC_FUNC(sub_828C9100)
{
    static const bool on = [] { const char* e = std::getenv("OBLIVION_RTTICACHE"); return !(e && std::atoi(e) == 0); }();
    if (!on) { __imp__sub_828C9100(ctx, base); return; }
    struct E { uint32_t col, src, off, tgt, res; bool ok; };
    static thread_local E cache[1024];
    const uint32_t col = ctx.r4.u32, src = ctx.r5.u32, off = ctx.r6.u32, tgt = ctx.r7.u32;
    E& e = cache[((col >> 2) ^ (src >> 3) ^ (tgt >> 1) ^ (off * 2654435761u)) & 1023];
    if (e.ok && e.col == col && e.src == src && e.off == off && e.tgt == tgt) { ctx.r3.u64 = e.res; return; }
    __imp__sub_828C9100(ctx, base);
    // solo si ninguna base usa herencia virtual: CHD = COL+16; n = CHD+8; bases = CHD+12; pdisp = BCD+12
    const uint32_t chd = GLoad32(col + 16), n = GLoad32(chd + 8), arr = GLoad32(chd + 12);
    if (n == 0 || n > 256) return;
    for (uint32_t i = 0; i < n; i++) if ((int32_t)GLoad32(GLoad32(arr + 4 * i) + 12) >= 0) return;
    e = {col, src, off, tgt, ctx.r3.u32, true};
}

// ---- 29FX (medida): LockResource del Direct3D del juego (sub_8255EC78): (recurso r3, valla r4, tipo r5 = 46 vertices / 47 indices /
// 48 textura, mip r6, base r7, mip r8, direccion r9, tamano r10, indicadores sp+84). Cuenta por tipo cuantos bloqueos esperan a la GPU
// (valla aun no completada) y cuantos bytes. Informe [bloqueos] cada 10 s junto a [vallas].
extern "C" PPC_FUNC(__imp__sub_8255EC78);
static std::atomic<long> g_lkN[3], g_lkWait[3], g_lkBytes[3], g_lkWaitBytes[3];
static std::atomic<long> g_lkFlags[3][4];
// 29GH: bloqueos de vertices abiertos en este hilo (recurso, direccion, tamano)
void GpuLockNote(uint32_t, uint32_t);
struct OpenLock { uint32_t res, a, n; };
static thread_local OpenLock t_open[64]; static thread_local int t_openN = 0;
static std::atomic<long> g_lkClosed{0}, g_lkLost{0};
static const bool g_lockFin = [] { const char* e = std::getenv("OBLIVION_LOCKFIN"); return !(e && std::atoi(e) == 0); }();
static void LockOpen(uint32_t res, uint32_t a, uint32_t n)
{
    if (!g_lockFin || !n) return;
    GpuLockNote(a, n);
    for (int i = 0; i < t_openN; i++) if (t_open[i].res == res && t_open[i].a == a && t_open[i].n == n) return;
    if (t_openN == 64) { GpuLockNote(t_open[0].a, t_open[0].n); std::memmove(t_open, t_open + 1, 63 * sizeof(OpenLock)); t_openN = 63; g_lkLost++; }
    t_open[t_openN++] = {res, a, n};
}
static void LockClose(uint32_t res)
{
    int k = 0;
    for (int i = 0; i < t_openN; i++)
    {
        const bool hit = t_open[i].res == res;
        if (hit) { GpuLockNote(t_open[i].a, t_open[i].n); g_lkClosed++; }
        if (!hit) t_open[k++] = t_open[i];
    }
    t_openN = k;
}
extern "C" PPC_FUNC(__imp__sub_8255EE98);   // UnlockResource(recurso, base, mip)
PPC_FUNC(sub_8255EE98) { const uint32_t res = ctx.r3.u32; __imp__sub_8255EE98(ctx, base); if (t_openN) LockClose(res); }
extern "C" PPC_FUNC(__imp__sub_82789E28);   // escribe los vertices en el bufer bloqueado por sub_8278DD40 (que no lo suelta)
PPC_FUNC(sub_82789E28) { __imp__sub_82789E28(ctx, base); if (t_openN) { const OpenLock o = t_open[--t_openN]; GpuLockNote(o.a, o.n); g_lkClosed++; } }   // el ultimo abierto
PPC_FUNC(sub_8255EC78)
{
    const uint32_t res = ctx.r3.u32, fence = ctx.r4.u32, type = ctx.r5.u32, size = ctx.r10.u32;
    const uint32_t flags = GLoad32(ctx.r1.u32 + 84);
    const int t = type == 46 ? 0 : type == 47 ? 1 : 2;
    bool pend = false;
    if (fence)
    {   // misma cuenta que BlockOnFence: dispositivo global (VdGlobalDevice en 0x82000750 o 0x82000754)
        static uint32_t devp = 0;
        (void)devp;
    }
    g_lkN[t]++; g_lkBytes[t] += size;
    g_lkFlags[t][(flags & 0x1000) ? 1 : (flags & 0x2000) ? 2 : (flags & 0x10) ? 3 : 0]++;
    static const bool kCopia = [] { const char* e = std::getenv("OBLIVION_COPIABLOQUEO"); return !(e && std::atoi(e) == 0); }();
    extern thread_local uint32_t t_lkAddr, t_lkSize, t_bofDev, t_bofR1; extern thread_local bool t_lkArm;
    // 29HK: antes solo con indicadores 0. Los bloqueos de indices de 12 bytes (un rectangulo) que siguen a cada bloqueo de vertices
    // llevan el indicador 0x2 y se quedaban esperando a que el hilo de la GPU se pusiera al dia (~30 vallas por detras: milisegundos cada
    // uno). Copiar es siempre correcto (los dibujos de antes del bloqueo ven los bytes de entonces). Sin copia solo los que no esperan
    // de todas formas: sin sobrescribir 0x1000, descartar 0x2000, solo lectura 0x10.
    // PROBADO Y DESCARTADO (29HK): con la copia en esos bloqueos de indices la partida se queda en la pantalla de carga (PC, el usuario
    // y la prueba automatica). Causa (29HL): el contador de fotogramas obj+640 bajaba de 0 (ver sub_827890A0). Arreglado eso, vuelve a
    // estar encendido; OBLIVION_COPIAIND=0 lo quita.
    static const bool kTodosInd = [] { const char* e = std::getenv("OBLIVION_COPIAIND"); return !(e && std::atoi(e) == 0); }();
    extern std::atomic<bool> g_abSinInd; const bool kInd = kTodosInd && !g_abSinInd.load(std::memory_order_relaxed);
    t_lkArm = kCopia && (type == 46 || type == 47) && (kInd ? (flags & 0x3010) == 0 : (flags & 0xFFFF) == 0) && size > 0 && size <= 65536;
    t_lkAddr = ctx.r9.u32; t_lkSize = size; t_bofDev = 0; { extern thread_local uint32_t t_lkFence; t_lkFence = fence; }
    const bool kArmado = t_lkArm;
    { void GpuLockNote(uint32_t, uint32_t); GpuLockNote(ctx.r9.u32, size); }   // 29GD
    const long w0 = g_realWaits.load();
    const uint32_t lkA = ctx.r9.u32;
    __imp__sub_8255EC78(ctx, base);
    // 29GH: la marca del principio no basta: durante la espera la GPU emulada aun puede leer los bytes viejos (ya con la marca nueva), y
    // el juego escribe DESPUES de salir de aqui. Se marca otra vez tras la espera y al soltar el bloqueo (sub_8255EE98) o, si no se
    // suelta (sub_8278DD40), tras la funcion que escribe (sub_82789E28). OBLIVION_LOCKFIN=0 lo quita (para comparar).
    if (t == 0) LockOpen(res, lkA, size);
    // (prueba) OBLIVION_LOCKRETRASO=<us>: alarga el hueco entre bloquear y escribir, para ver carreras
    static const int kRet = [] { const char* e = std::getenv("OBLIVION_LOCKRETRASO"); return e ? std::atoi(e) : 0; }();
    if (kRet && t == 0 && size) std::this_thread::sleep_for(std::chrono::microseconds(kRet));
    pend = g_realWaits.load() != w0;
    {   // 29HK: bloqueos que esperan sin atajo (por que no se armaron)
        static std::atomic<int> nl{0};
        if (pend && !kArmado && nl++ < 12) std::fprintf(stderr, "[bloqueos] espera sin atajo: tipo %u tam %u indicadores %08X recurso %08X\n", type, size, flags, res);
    }
    if (kArmado && t_lkArm && fence)
    {   // 29IH (medida): bloqueo armado que no llego a la espera (la biblioteca vio la valla ya pasada): no hay copia y el juego escribe
        // ya. Si nuestro hilo de la GPU aun no ha hecho el dibujo que lee esos bytes, ese dibujo vera los nuevos (parpadeo del HUD).
        static std::atomic<long> nNo{0}; static std::atomic<int> nl{0}; nNo++;
        uint32_t GpuShadowDoneNow(); const uint32_t done = GpuShadowDoneNow();
        if (nl++ < 60) std::fprintf(stderr, "[bloqueos] SIN ESPERA NI COPIA: zona %08X+%u tipo %u valla del recurso %u, vallas hechas %u (%+d), recurso %08X (%ld)\n", lkA, size, type, fence, done, (int)(fence - done), res, nNo.load());
    }
    t_lkArm = false;
    if (pend) { g_lkWait[t]++; g_lkWaitBytes[t] += size; }
    }
void CarasReport();
void LockReport()
{
    static const char* tn[3] = {"vertices", "indices", "texturas"};
    char line[600]; int n = std::snprintf(line, sizeof line, "[bloqueos] 10 s:");
    for (int t = 0; t < 3; t++)
    {
        n += std::snprintf(line + n, sizeof line - n, " %s %ld (%ld KB), esperan %ld (%ld KB), indicadores normal/sinsobrescribir/descartar/sinesperar %ld/%ld/%ld/%ld;", tn[t],
                           g_lkN[t].exchange(0), g_lkBytes[t].exchange(0) >> 10, g_lkWait[t].exchange(0), g_lkWaitBytes[t].exchange(0) >> 10,
                           g_lkFlags[t][0].exchange(0), g_lkFlags[t][1].exchange(0), g_lkFlags[t][2].exchange(0), g_lkFlags[t][3].exchange(0));
    }
    std::fprintf(stderr, "%s cierres marcados %ld, perdidos %ld\n", line, g_lkClosed.exchange(0), g_lkLost.exchange(0));
    CarasReport();
}

// ---- 29FX: CBlocker::Check (sub_82569A20): una vuelta de la espera de BlockOnFence. Si la espera viene de un bloqueo pequeno de
// vertices armado arriba: la valla ya se ha enviado (BlockOnFence hace KickOff antes de la primera vuelta), asi que se copian los bytes
// que el juego va a reescribir con la valla que se espera (la de BlockOnFence, en su marco: r1 de entrada + 28) y se responde "hecho".
thread_local uint32_t t_lkAddr = 0, t_lkSize = 0, t_bofDev = 0, t_bofR1 = 0, t_lkFence = 0; thread_local bool t_lkArm = false;
extern "C" PPC_FUNC(__imp__sub_82569A20);
bool GpuShadowAdd2(uint32_t cpuAddr, uint32_t n, uint32_t fence, uint32_t donePtr);
// 29HK: CBlocker::Check tambien lo usan otras esperas de la biblioteca grafica: falta de sitio en el anillo (sub_8255C070, desde
// ReserveSpace), sub_8255BFC0 y sub_8256E200. BlockOnFence hace KickOff ANTES de su bucle y, si el anillo estaba lleno, KickOff esperaba
// sitio con ese mismo Check: el atajo de arriba respondia "hecho" ahi (el juego seguia escribiendo en el anillo sin sitio) y la espera de
// BlockOnFence, ya desarmada, daba vueltas a la antigua (~3-4 % del hilo del juego en la ciudad con el hilo de la GPU ocupado). Ahora
// dentro de esas esperas el atajo no actua. [copias] cuenta cuantas veces se habria equivocado.
static thread_local int t_otraEspera = 0;
static std::atomic<long> g_otraArmada{0}, g_otraN{0};
extern "C" PPC_FUNC(__imp__sub_8255C070); extern "C" PPC_FUNC(__imp__sub_8255BFC0); extern "C" PPC_FUNC(__imp__sub_8256E200);
PPC_FUNC(sub_8255C070) { GameWaitScope gw; g_otraN++; t_otraEspera++; __imp__sub_8255C070(ctx, base); t_otraEspera--; }
PPC_FUNC(sub_8255BFC0) { GameWaitScope gw; g_otraN++; t_otraEspera++; __imp__sub_8255BFC0(ctx, base); t_otraEspera--; }
PPC_FUNC(sub_8256E200) { GameWaitScope gw; g_otraN++; t_otraEspera++; __imp__sub_8256E200(ctx, base); t_otraEspera--; }
void OtraEsperaReport()
{
    std::fprintf(stderr, "[copias] 10 s: otras esperas de la GPU (anillo lleno...) %ld llamadas; %ld vueltas durante un bloqueo armado (antes: falso hecho)\n", g_otraN.exchange(0), g_otraArmada.exchange(0));
}
// ---- 30AF: parametros del bufer de ordenes de Direct3D (sub_8255D7A8 = SetRingBufferParameters(dispositivo, parametros)) ----------
// parametros: +0 Flags, +4 PrimarySize (0 = 32 KB), +8 pPrimary, +12 SecondarySize (0 = 2 MB), +16 pSecondary, +20 SegmentCount (0 = 32).
// El juego pide 64 KB / 2 MB / 32 trozos (registro del PC). OJO: la espera de tipo 15 (sub_8255D210, ~5 % del hilo del juego en la
// consola) NO es falta de sitio en este anillo: sale una vez por fotograma desde Present (sub_8255F5E0) y espera la valla del fotograma
// de hace dos (+14040/+14044 alternando): es el limite de Direct3D de 2 fotogramas en cola. Agrandar el anillo no la cambia.
// OBLIVION_ANILLO_MB=n pone el secundario a n MB si el juego no da su propia memoria (prueba; 0 = como lo pida el juego).
extern "C" PPC_FUNC(__imp__sub_8255D7A8);
PPC_FUNC(sub_8255D7A8)
{
    const uint32_t p = ctx.r4.u32;
    static const uint32_t kMb = [] { const char* e = std::getenv("OBLIVION_ANILLO_MB"); return e ? (uint32_t)std::atoi(e) : 0u; }();
    if (p)
    {
        std::fprintf(stderr, "[anillo] SetRingBufferParameters: flags=%08X primario=%u (%08X) secundario=%u (%08X) trozos=%u\n",
                     GLoad32(p), GLoad32(p + 4), GLoad32(p + 8), GLoad32(p + 12), GLoad32(p + 16), GLoad32(p + 20));
        if (kMb && GLoad32(p + 16) == 0)
        {
            const uint32_t viejo = GLoad32(p + 12) ? GLoad32(p + 12) : 0x200000u, nuevo = kMb << 20;
            if (nuevo > viejo)
            {
                const uint32_t tr = GLoad32(p + 20) ? GLoad32(p + 20) : 32u;
                GStore32(p + 12, nuevo); GStore32(p + 20, tr * (nuevo / viejo));   // mismo tamano de trozo, mas trozos
                std::fprintf(stderr, "[anillo] secundario %u -> %u bytes, trozos %u -> %u\n", viejo, nuevo, tr, GLoad32(p + 20));
            }
        }
    }
    __imp__sub_8255D7A8(ctx, base);
}
PPC_FUNC(sub_82569A20)
{ ESC_TOCA("82569A20");
    if (t_otraEspera && t_lkArm && t_bofDev) g_otraArmada++;   // (la 29HJ y anteriores respondian "hecho" aqui)
    extern std::atomic<long> g_bofPreUs, g_bofChecks, g_bofAtajo; extern thread_local std::chrono::steady_clock::time_point t_bofT0; extern thread_local bool t_inBof;
    if (t_inBof && !t_otraEspera)
    {
        if (t_lkArm && t_bofDev) { g_bofAtajo++; g_bofPreUs += (long)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t_bofT0).count(); }
        else g_bofChecks++;
    }
    if (t_lkArm && t_bofDev && t_otraEspera == 0)
    {
        // 29IH: la valla de la copia es la del recurso bloqueado (argumento de la funcion de bloqueo). Antes se leia del marco de pila
        // de BlockOnFence (r1+28) y, de vez en cuando (~1 de cada 20000 en la ciudad, siempre en el bufer del HUD), ese hueco ya estaba
        // machacado y valia 0: la copia se daba por caducada al momento, el dibujo pendiente leia los vertices que el juego escribia
        // para el SIGUIENTE elemento del HUD y durante un fotograma una barra o la brujula salian estiradas o con otra textura.
        const uint32_t fPila = GLoad32(t_bofR1 + 28), fence = t_lkFence ? t_lkFence : fPila, donePtr = GLoad32(t_bofDev + 10384);
        {   static std::atomic<long> nMal{0}; static std::atomic<int> nl{0};
            if (fPila != fence) { nMal++; if (nl++ < 20) std::fprintf(stderr, "[copias] valla de la pila %u distinta de la del recurso %u en %08X+%u (%ld veces): se usa la del recurso\n", fPila, fence, t_lkAddr, t_lkSize, nMal.load()); }
        }
        GpuShadowAdd2(t_lkAddr, t_lkSize, fence, donePtr);
        t_lkArm = false;
        ctx.r3.u64 = 0;   // "hecho": BlockOnFence sale del bucle
        return;
    }
    // 30AD: vigilante de Direct3D desarmado. Check apunta en blocker+4 el ultimo instante (KTHREAD+88 del hilo, ms) en que la valla
    // avanzo; si pasan 2000 sin avanzar declara "The GPU appears to be hung", marca el dispositivo como colgado (+10433 |= 6) y desde
    // entonces todas las esperas salen sin esperar: el juego se queda para siempre a 0 fps. En Eden pasaba en la carga de la ciudad (la GPU
    // tarda >2 s con dibujos por software lentos) segun como cayeran los tiempos del hilo del juego; en la consola podria pasar con una
    // compilacion de shaders larga. Ahora se renueva ese instante en cada vuelta (la espera sigue hasta que la valla llega) y se avisa con
    // [vigia]. OBLIVION_VIGIA=1 lo deja como en la consola original.
    {
        static const bool kVigia = [] { const char* e = std::getenv("OBLIVION_VIGIA"); return e && std::atoi(e) == 1; }();
        const uint32_t blk = ctx.r3.u32;
        if (!kVigia && blk)
        {
            const uint32_t now = GLoad32(GLoad32(ctx.r13.u32 + 256) + 88), dev = GLoad32(blk);
            const uint32_t dp = dev ? GLoad32(dev + 10384) : 0, valla = dp ? GLoad32(dp) : 0;
            static thread_local uint32_t t_vBlk = 0, t_vValla = 0, t_vT = 0; static thread_local bool t_vAvisado = false;
            if (blk != t_vBlk || valla != t_vValla) { t_vBlk = blk; t_vValla = valla; t_vT = now; t_vAvisado = false; }
            else if (now - t_vT >= 2000 && !t_vAvisado)
            {
                t_vAvisado = true; static std::atomic<int> nv{0};
                if (nv++ < 20) std::fprintf(stderr, "[vigia] la GPU lleva %u ms sin avanzar la valla: Direct3D la habria dado por colgada (se sigue esperando)\n", now - t_vT);
            }
            GStore32(blk + 4, now);
        }
    }
    __imp__sub_82569A20(ctx, base);
}

// ---- 29HJ: atajos nativos ------------------------------------------------------------------------------------------------------
// sub_825A60F8(dst r3, A r4, B r5): producto de dos matrices 3x3 del juego (filas de 16 bytes; la cuarta columna de dst = la constante
// de 0x82083468). En la consola, ~1,7 % del hilo del juego. El codigo generado guarda cada registro de coma flotante en el contexto y
// convierte en cada paso; aqui se leen las 18 cifras, se calcula con LAS MISMAS operaciones y redondeos (transcritas instruccion a
// instruccion: ver el diario de la 29HJ) y se escriben las 12. Solo si dst no se solapa con A ni con B (si se solapa, el orden
// de lecturas y escrituras importa: se usa el original). OBLIVION_ATAJOS=0 los quita; OBLIVION_ATAJOVERIF=1 (PC) calcula los dos y
// compara bit a bit (linea [atajos]).
static const bool kAtajos0 = [] { const char* e = std::getenv("OBLIVION_ATAJOS"); return !(e && std::atoi(e) == 0); }();
extern std::atomic<bool> g_abSinAtajos;
#define kAtajos (kAtajos0 && !g_abSinAtajos.load(std::memory_order_relaxed))
static const bool kAtajoVerif = std::getenv("OBLIVION_ATAJOVERIF") != nullptr;
static std::atomic<long> g_atN{0}, g_atMal{0}, g_atSolapa{0};
static inline float GuestF(const uint8_t* p, int off) { uint32_t v; std::memcpy(&v, p + off, 4); v = __builtin_bswap32(v); float f; std::memcpy(&f, &v, 4); return f; }
static inline void Mat33(const uint8_t* mA, const uint8_t* mB, float kZero, float* o)
{
    auto L = [](const uint8_t* p, int off) { return GuestF(p, off); };
        const double f0_0 = (double)kZero;
        o[3] = (float)f0_0;
        o[7] = (float)f0_0;
        o[11] = (float)f0_0;
        const double f0_4 = (double)L(mB, 0);
        const double f13_5 = (double)L(mA, 0);
        const double f12_6 = (double)(float)(f0_4 * f13_5);
        const double f11_7 = (double)L(mA, 32);
        const double f10_8 = (double)L(mB, 8);
        const double f8_9 = (double)L(mA, 16);
        const double f7_10 = (double)L(mB, 4);
        const double f9_11 = (double)(float)(f11_7 * f10_8 + f12_6);
        const double f6_12 = (double)(float)(f8_9 * f7_10 + f9_11);
        o[0] = (float)f6_12;
        const double f5_14 = (double)L(mB, 20);
        const double f4_15 = (double)L(mA, 16);
        const double f3_16 = (double)(float)(f5_14 * f4_15);
        const double f2_17 = (double)L(mA, 32);
        const double f1_18 = (double)L(mB, 24);
        const double f0_19 = (double)L(mB, 16);
        const double f13_20 = (double)L(mA, 0);
        const double f12_21 = (double)(float)(f2_17 * f1_18 + f3_16);
        const double f11_22 = (double)(float)(f0_19 * f13_20 + f12_21);
        o[4] = (float)f11_22;
        const double f10_24 = (double)L(mB, 36);
        const double f9_25 = (double)L(mA, 16);
        const double f8_26 = (double)(float)(f10_24 * f9_25);
        const double f7_27 = (double)L(mA, 32);
        const double f6_28 = (double)L(mB, 40);
        const double f5_29 = (double)L(mB, 32);
        const double f4_30 = (double)L(mA, 0);
        const double f3_31 = (double)(float)(f7_27 * f6_28 + f8_26);
        const double f2_32 = (double)(float)(f5_29 * f4_30 + f3_31);
        o[8] = (float)f2_32;
        const double f1_34 = (double)L(mA, 4);
        const double f0_35 = (double)L(mB, 0);
        const double f13_36 = (double)(float)(f1_34 * f0_35);
        const double f12_37 = (double)L(mA, 20);
        const double f11_38 = (double)L(mB, 4);
        const double f10_39 = (double)L(mB, 8);
        const double f9_40 = (double)L(mA, 36);
        const double f8_41 = (double)(float)(f12_37 * f11_38 + f13_36);
        const double f7_42 = (double)(float)(f10_39 * f9_40 + f8_41);
        o[1] = (float)f7_42;
        const double f6_44 = (double)L(mB, 20);
        const double f5_45 = (double)L(mA, 20);
        const double f4_46 = (double)(float)(f6_44 * f5_45);
        const double f3_47 = (double)L(mA, 36);
        const double f2_48 = (double)L(mB, 24);
        const double f1_49 = (double)L(mB, 16);
        const double f0_50 = (double)L(mA, 4);
        const double f13_51 = (double)(float)(f3_47 * f2_48 + f4_46);
        const double f12_52 = (double)(float)(f1_49 * f0_50 + f13_51);
        o[5] = (float)f12_52;
        const double f11_54 = (double)L(mB, 36);
        const double f10_55 = (double)L(mA, 20);
        const double f9_56 = (double)(float)(f11_54 * f10_55);
        const double f8_57 = (double)L(mA, 36);
        const double f7_58 = (double)L(mB, 40);
        const double f6_59 = (double)L(mB, 32);
        const double f5_60 = (double)L(mA, 4);
        const double f4_61 = (double)(float)(f8_57 * f7_58 + f9_56);
        const double f3_62 = (double)(float)(f6_59 * f5_60 + f4_61);
        o[9] = (float)f3_62;
        const double f2_64 = (double)L(mB, 8);
        const double f11_65 = (double)L(mA, 40);
        const double f10_66 = (double)(float)(f11_65 * f2_64);
        const double f1_67 = (double)L(mB, 0);
        const double f0_68 = (double)L(mA, 8);
        const double f13_69 = (double)L(mB, 4);
        const double f12_70 = (double)L(mA, 24);
        const double f9_71 = (double)(float)(f1_67 * f0_68 + f10_66);
        const double f8_72 = (double)(float)(f13_69 * f12_70 + f9_71);
        o[2] = (float)f8_72;
        const double f7_74 = (double)L(mB, 16);
        const double f6_75 = (double)L(mA, 8);
        const double f4_76 = (double)L(mB, 20);
        const double f5_77 = (double)(float)(f7_74 * f6_75);
        const double f3_78 = (double)L(mA, 24);
        const double f2_79 = (double)L(mA, 40);
        const double f0_80 = (double)(float)(f4_76 * f3_78 + f5_77);
        const double f1_81 = (double)L(mB, 24);
        const double f13_82 = (double)(float)(f2_79 * f1_81 + f0_80);
        o[6] = (float)f13_82;
        const double f12_84 = (double)L(mB, 32);
        const double f11_85 = (double)L(mA, 8);
        const double f10_86 = (double)(float)(f12_84 * f11_85);
        const double f9_87 = (double)L(mB, 36);
        const double f8_88 = (double)L(mA, 24);
        const double f7_89 = (double)L(mA, 40);
        const double f6_90 = (double)L(mB, 40);
        const double f5_91 = (double)(float)(f9_87 * f8_88 + f10_86);
        const double f4_92 = (double)(float)(f7_89 * f6_90 + f5_91);
        o[10] = (float)f4_92;
}
// 29HM: sub_825A6360(dst r3, M r4, v r5): matriz 3x3 del juego por vector (transpuesta: dst[i] = M[0][i] v0 + M[1][i] v1 + M[2][i] v2).
// ~0,7 % del hilo del juego. Todas las lecturas van antes de las escrituras: el solape no importa. Mismo orden y redondeos que el codigo
// generado (transcrito linea a linea).
static inline void MatVec(const uint8_t* M, const uint8_t* v, float* o)
{
    const double f0 = GuestF(v, 8), f11a = GuestF(M, 32), f13 = GuestF(v, 4);
    const double f2 = (double)(float)(f11a * f0);
    const double f10a = GuestF(M, 20), f9a = GuestF(M, 24);
    const double f1 = (double)(float)(f10a * f13);
    const double f11 = (double)(float)(f9a * f13);
    const double f8a = GuestF(M, 16), f12 = GuestF(v, 0), f7a = GuestF(M, 4), f6a = GuestF(M, 8), f5a = GuestF(M, 0), f4 = GuestF(M, 36), f3 = GuestF(M, 40);
    const double f10 = (double)(float)(f8a * f13 + f2);
    const double f9 = (double)(float)(f7a * f12 + f1);
    const double f8 = (double)(float)(f6a * f12 + f11);
    const double f7 = (double)(float)(f12 * f5a + f10);
    o[0] = (float)f7;
    const double f6 = (double)(float)(f4 * f0 + f9);
    o[1] = (float)f6;
    const double f5 = (double)(float)(f3 * f0 + f8);
    o[2] = (float)f5;
}
#if defined(__aarch64__)
static inline void FpBarrera(float& f) { __asm__ __volatile__("" : "+w"(f)); }
#else
static inline void FpBarrera(float& f) { __asm__ __volatile__("" : "+x"(f)); }
#endif
static inline void GuestPutF(uint8_t* p, const float* o, int n) { for (int i = 0; i < n; i++) { uint32_t v; std::memcpy(&v, &o[i], 4); v = __builtin_bswap32(v); std::memcpy(p + 4 * i, &v, 4); } }
static bool AtajoCompara(const char* nm, const float* o, const uint8_t* g, int n)
{
    static std::atomic<long> mal{0};
    for (int i = 0; i < n; i++)
    {
        uint32_t v; std::memcpy(&v, &o[i], 4); uint32_t w; std::memcpy(&w, g + 4 * i, 4); w = __builtin_bswap32(w);
        if (v != w) { if (mal++ < 20) std::fprintf(stderr, "[atajos] %s DISTINTO en %d: nativo %08X original %08X\n", nm, i, v, w); return false; }
    }
    return true;
}
static std::atomic<long> g_atMvN{0}, g_atMvMal{0}, g_atTrN{0}, g_atTrMal{0}, g_atTrSol{0};
extern "C" PPC_FUNC(__imp__sub_825A6360);
PPC_FUNC(sub_825A6360)
{
    if (!kAtajos) { __imp__sub_825A6360(ctx, base); return; }
    const uint32_t d = ctx.r3.u32;
    ctx.fpscr.disableFlushMode();
    float o[3]; MatVec(base + ctx.r4.u32, base + ctx.r5.u32, o);
    if (kAtajoVerif)
    {
        __imp__sub_825A6360(ctx, base);
        const long n = ++g_atMvN; if (!AtajoCompara("825A6360", o, base + d, 3)) g_atMvMal++;
        if (n % 500000 == 0) std::fprintf(stderr, "[atajos] 825A6360: %ld comprobadas, %ld distintas\n", n, g_atMvMal.load());
        return;
    }
    GuestPutF(base + d, o, 3);
}
// 30CD: transformaciones (rotacion 3x3 por filas, traslacion + escala) por filas enteras. En la rotacion o[i][j] = suma de A[k][j]*B[i][k] con
// k = 0, 1, 2, pero el original no suma todos los elementos en el mismo orden (y eso cambia el ultimo digito): cada terno de vectores lleva
// el orden de su elemento. fmuls redondea y fmadds redondea una vez el total (en el PC, en doble, como el codigo generado).
typedef float F4 __attribute__((vector_size(16)));
typedef uint8_t B16 __attribute__((vector_size(16)));
static inline F4 F4Lee(const uint8_t* p) { B16 v; std::memcpy(&v, p, 16); v = __builtin_shufflevector(v, v, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12); return (F4)v; }
static inline void F4Pon(uint8_t* p, F4 f) { B16 v = (B16)f; v = __builtin_shufflevector(v, v, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12); std::memcpy(p, &v, 16); }
static inline void F4Pon3(uint8_t* p, F4 f) { B16 v = (B16)f; v = __builtin_shufflevector(v, v, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12); std::memcpy(p, &v, 12); }
#if defined(__aarch64__)
static inline F4 F4Por(F4 a, F4 b) { F4 r = a * b; __asm__("" : "+w"(r)); return r; }   // (la barrera impide fundirlo con la suma de despues)
static inline F4 F4Fma(F4 a, F4 b, F4 c) { return (F4)vfmaq_f32((float32x4_t)c, (float32x4_t)a, (float32x4_t)b); }
#else
static inline F4 F4Por(F4 a, F4 b) { return a * b; }
static inline F4 F4Fma(F4 a, F4 b, F4 c) { F4 r; for (int i = 0; i < 4; i++) r[i] = (float)((double)a[i] * (double)b[i] + (double)c[i]); return r; }
#endif
static inline F4 F4Igual(float k) { return F4{k, k, k, k}; }
struct TrLado { F4 a1, a2, a3, b2, b3, v1, v2, v3, t; };   // lado izquierdo (A) con sus filas repartidas segun el orden de cada elemento
static inline TrLado TrPrepara(F4 r0, F4 r1, F4 r2, F4 t)
{
    TrLado L;
    L.a1 = __builtin_shufflevector(r1, r0, 0, 1, 6, 7); L.a2 = __builtin_shufflevector(r2, r1, 0, 1, 6, 7); L.a3 = __builtin_shufflevector(r0, r2, 0, 1, 6, 7);
    const F4 x = __builtin_shufflevector(r1, r0, 1, 1, 6, 7), y = __builtin_shufflevector(r2, r1, 1, 1, 6, 7);
    L.b2 = __builtin_shufflevector(r2, x, 0, 5, 6, 7); L.b3 = __builtin_shufflevector(r1, y, 0, 5, 6, 7);
    L.v1 = __builtin_shufflevector(r2, r1, 0, 5, 6, 7); L.v2 = __builtin_shufflevector(r1, r0, 0, 5, 6, 7); L.v3 = __builtin_shufflevector(r0, r2, 0, 5, 6, 7);
    L.t = t; return L;
}
static inline F4 TrFila0(const TrLado& L, F4 b)
{
    const F4 q1 = __builtin_shufflevector(b, b, 0, 0, 2, 3), q2 = __builtin_shufflevector(b, b, 2, 1, 0, 3), q3 = __builtin_shufflevector(b, b, 1, 2, 1, 3);
    return F4Fma(L.b3, q3, F4Fma(L.b2, q2, L.a3 * q1));
}
static inline F4 TrFila12(const TrLado& L, F4 b)
{
    const F4 q1 = __builtin_shufflevector(b, b, 1, 1, 0, 3), q2 = __builtin_shufflevector(b, b, 2, 2, 1, 3), q3 = __builtin_shufflevector(b, b, 0, 0, 2, 3);
    return F4Fma(L.a3, q3, F4Fma(L.a2, q2, L.a1 * q1));
}
static inline void TrMul(const TrLado& L, const F4* b, float cero, F4* o)   // o = A * B
{
    const float s = L.t[3], bs = b[3][3]; const F4 v = b[3];
    const F4 f0 = TrFila0(L, b[0]), f1 = TrFila12(L, b[1]), f2 = TrFila12(L, b[2]);
    const F4 q1 = __builtin_shufflevector(v, v, 2, 1, 1, 3), q2 = __builtin_shufflevector(v, v, 1, 0, 0, 3), q3 = __builtin_shufflevector(v, v, 0, 2, 2, 3);
    const F4 m = F4Fma(L.v3, q3, F4Fma(L.v2, q2, L.v1 * q1));
    F4 t = L.t + F4Por(m, F4Igual(s)); t[3] = bs * s;
    o[0] = f0; o[1] = f1; o[2] = f2; o[3] = t; o[0][3] = cero; o[1][3] = cero; o[2][3] = cero;
}
// 29HM: sub_8229DDA0(dst r3, A r4, B r5) = NiTransform dst = A * B (rotacion A.rot*B.rot, traslacion A.t + A.rot*B.t*A.s, escala
// A.s*B.s; 64 bytes). ~1,2 % del hilo del juego (sobre todo entrada y salida de la funcion y las copias por la pila). Si dst se solapa
// con A o B el original escribe la escala antes de leer A: se usa el original. Devuelve dst en r3, como el original.
static inline void Mat33(const uint8_t* mA, const uint8_t* mB, float kZero, float* o);
extern "C" PPC_FUNC(__imp__sub_8229DDA0);
PPC_FUNC(sub_8229DDA0)
{
    const uint32_t d = ctx.r3.u32, a = ctx.r4.u32, b = ctx.r5.u32;
    if (!kAtajos || (d < a + 64 && a < d + 64) || (d < b + 64 && b < d + 64)) { if (kAtajos) g_atTrSol++; __imp__sub_8229DDA0(ctx, base); return; }
    ctx.fpscr.disableFlushMode();
    const float kZero = GuestF(base + 0x82083468ull, 0);
    F4 bb[4], r[4]; for (int i = 0; i < 4; i++) bb[i] = F4Lee(base + b + 16 * i);
    TrMul(TrPrepara(F4Lee(base + a), F4Lee(base + a + 16), F4Lee(base + a + 32), F4Lee(base + a + 48)), bb, kZero, r);
    if (kAtajoVerif)
    {
        __imp__sub_8229DDA0(ctx, base);
        const long n = ++g_atTrN; if (!AtajoCompara("8229DDA0", (const float*)r, base + d, 16)) g_atTrMal++;
        if (n % 200000 == 0) std::fprintf(stderr, "[atajos] 8229DDA0: %ld comprobadas, %ld distintas, %ld solapadas (original)\n", n, g_atTrMal.load(), g_atTrSol.load());
        return;
    }
    for (int i = 0; i < 4; i++) F4Pon(base + d + 16 * i, r[i]);
    ctx.r3.u64 = d;
}
// 30EE: sub_825A1628(nodo r3) = NiAVObject::UpdateWorldData: mundo (+352) = mundo del padre * local (+288), o el local si no tiene padre, y avisar al objeto de
// choque (+432). Antes: el producto a la pila y copia de 64 bytes (y el contador de diagnostico [facegen] en cada nodo).
extern bool g_edOn;   // fisica.cpp
static std::atomic<long> g_atWdN{0}, g_atWdMal{0}, g_atWdSin{0};
static inline void LlamaMarco(PPCContext& ctx, uint8_t* base, uint32_t fn, uint32_t marco)
{
    const uint32_t r1 = ctx.r1.u32; const uint64_t lr = ctx.lr;
    GStore32(r1 - marco, r1); ctx.r1.u32 = r1 - marco; PPC_CALL_INDIRECT_FUNC(fn); ctx.r1.u32 = r1; ctx.lr = lr;
}
PPC_FUNC(sub_825A1628)
{ 
    if (!kAtajos || !g_edOn) { __imp__sub_825A1628(ctx, base); return; }
    const uint32_t n = ctx.r3.u32, p = GLoad32(n + 260); uint8_t w[64];
    if (p)
    {
        ctx.fpscr.disableFlushMode(); F4 bb[4], r[4]; for (int i = 0; i < 4; i++) bb[i] = F4Lee(base + n + 288 + 16 * i);
        const uint8_t* a = base + p + 352;
        TrMul(TrPrepara(F4Lee(a), F4Lee(a + 16), F4Lee(a + 32), F4Lee(a + 48)), bb, GuestF(base + 0x82083468ull, 0), r);
        for (int i = 0; i < 4; i++) F4Pon(w + 16 * i, r[i]);
    }
    else std::memcpy(w, base + n + 288, 64);
    if (kAtajoVerif)
    {
        __imp__sub_825A1628(ctx, base); const long c = ++g_atWdN;
        if (std::memcmp(w, base + n + 352, 64)) { if (g_atWdMal++ < 10) std::fprintf(stderr, "[atajos] 825A1628 DISTINTO en %08X (padre %08X), choque %08X\n", n, p, GLoad32(n + 432)); if (!GLoad32(n + 432)) g_atWdSin++; }
        if (c % 200000 == 0) std::fprintf(stderr, "[atajos] 825A1628: %ld comprobadas, %ld distintas (%ld sin objeto de choque)\n", c, g_atWdMal.load(), g_atWdSin.load());
        return;
    }
    std::memcpy(base + n + 352, w, 64);
    if (const uint32_t c = GLoad32(n + 432)) { ctx.r3.u64 = c; LlamaMarco(ctx, base, GLoad32(GLoad32(c) + 80), 160); }
}
// 30EF: sub_821A97B0(objeto r3, tiempo f1, propiedades r5) = NiAVObject::UpdateObjectControllers: casi ningun objeto tiene controladores: se mira sin llamadas.
extern "C" PPC_FUNC(__imp__sub_821A97B0);
PPC_FUNC(sub_821A97B0)
{
    if (!kAtajos || !g_edOn) { __imp__sub_821A97B0(ctx, base); return; }
    const uint32_t n = ctx.r3.u32; const double t = ctx.f1.f64;
    if (ctx.r5.u32 & 0xFF)
        for (uint32_t e = GLoad32(n + 420); e;)
        {
            const uint32_t pr = GLoad32(e + 8); e = GLoad32(e);
            if (pr && GLoad32(pr + 12)) { ctx.r3.u64 = pr; ctx.f1.f64 = t; LlamaMarco(ctx, base, GLoad32(GLoad32(pr) + 80), 112); }
        }
    for (uint32_t c = GLoad32(n + 12); c; c = GLoad32(c + 52)) { ctx.r3.u64 = c; ctx.f1.f64 = t; LlamaMarco(ctx, base, GLoad32(GLoad32(c) + 84), 112); }
}
// 30CC: multiplicar matrices de 4x4 (fila por columna): sub_82499490(dst r3, A r4, B r5) = A*B y sub_824997C0 = lo mismo traspuesto. Varias por
// dibujo (constantes de los shaders). El original lo hace con las instrucciones vectoriales de la Xbox imitadas una a una (16 productos
// escalares, 16 escrituras sueltas). Aqui por filas. Cada elemento es (x+y)+(z+w), como vmsum4fp128 en el codigo generado, con los
// denormales a cero y sin fundir producto y suma: sale identico bit a bit (OBLIVION_ATAJOVERIF=1 lo comprueba). Todo se lee antes de
// escribir, asi que dst puede ser A o B.
#if defined(__aarch64__)
#include <arm_neon.h>
using M4F = float32x4_t;
static inline M4F M4Lee(const uint8_t* p) { return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(p))); }
static inline void M4Pon(uint8_t* p, M4F v) { vst1q_u8(p, vrev32q_u8(vreinterpretq_u8_f32(v))); }
static inline M4F M4Por(M4F v, float k) { M4F r = vmulq_n_f32(v, k); __asm__("" : "+w"(r)); return r; }   // (la barrera impide el fmla)
static inline M4F M4Mas(M4F a, M4F b) { return vaddq_f32(a, b); }
static inline void M4Tras(M4F* r)
{
    const M4F a = vzip1q_f32(r[0], r[2]), b = vzip2q_f32(r[0], r[2]), c = vzip1q_f32(r[1], r[3]), d = vzip2q_f32(r[1], r[3]);
    r[0] = vzip1q_f32(a, c); r[1] = vzip2q_f32(a, c); r[2] = vzip1q_f32(b, d); r[3] = vzip2q_f32(b, d);
}
#else
#include <immintrin.h>
using M4F = __m128;
static inline __m128i M4Gira(__m128i v) { v = _mm_or_si128(_mm_slli_epi16(v, 8), _mm_srli_epi16(v, 8)); return _mm_shufflehi_epi16(_mm_shufflelo_epi16(v, 0xB1), 0xB1); }
static inline M4F M4Lee(const uint8_t* p) { return _mm_castsi128_ps(M4Gira(_mm_loadu_si128((const __m128i*)p))); }
static inline void M4Pon(uint8_t* p, M4F v) { _mm_storeu_si128((__m128i*)p, M4Gira(_mm_castps_si128(v))); }
static inline M4F M4Por(M4F v, float k) { return _mm_mul_ps(v, _mm_set1_ps(k)); }
static inline M4F M4Mas(M4F a, M4F b) { return _mm_add_ps(a, b); }
static inline void M4Tras(M4F* r) { _MM_TRANSPOSE4_PS(r[0], r[1], r[2], r[3]); }
#endif
static std::atomic<long> g_atM4N{0}, g_atM4Mal{0}, g_atExN{0}, g_atExVacia{0}, g_atExMal{0};
static inline void M4Mul(const uint8_t* pa, const uint8_t* pb, bool tras, M4F* r)
{
    const M4F b0 = M4Lee(pb), b1 = M4Lee(pb + 16), b2 = M4Lee(pb + 32), b3 = M4Lee(pb + 48);
    for (int i = 0; i < 4; i++)
    {
        const uint8_t* f = pa + 16 * i;
        r[i] = M4Mas(M4Mas(M4Por(b0, GuestF(f, 0)), M4Por(b1, GuestF(f, 4))), M4Mas(M4Por(b2, GuestF(f, 8)), M4Por(b3, GuestF(f, 12))));
    }
    if (tras) M4Tras(r);
}
extern "C" PPC_FUNC(__imp__sub_82499490);
extern "C" PPC_FUNC(__imp__sub_824997C0);
static inline void M4Atajo(PPCContext& ctx, uint8_t* base, bool tras)
{
    if (!kAtajos || (ctx.r3.u32 & 3)) { if (tras) __imp__sub_824997C0(ctx, base); else __imp__sub_82499490(ctx, base); return; }
    const uint32_t d = ctx.r3.u32; ctx.fpscr.enableFlushMode();
    M4F r[4]; M4Mul(base + ctx.r4.u32, base + ctx.r5.u32, tras, r);
    if (kAtajoVerif)
    {
        if (tras) __imp__sub_824997C0(ctx, base); else __imp__sub_82499490(ctx, base);
        const long n = ++g_atM4N; if (!AtajoCompara(tras ? "824997C0" : "82499490", (const float*)r, base + d, 16)) g_atM4Mal++;
        if (n % 200000 == 0) std::fprintf(stderr, "[atajos] matrices 4x4: %ld comprobadas, %ld distintas\n", n, g_atM4Mal.load());
        return;
    }
    for (int i = 0; i < 4; i++) M4Pon(base + d + 16 * i, r[i]);
}
PPC_FUNC(sub_82499490) { M4Atajo(ctx, base, false); }
PPC_FUNC(sub_824997C0) { M4Atajo(ctx, base, true); }
// 30CC: sub_82593360(objeto r3, nombre r4) = NiObjectNET::GetExtraData: busca por nombre en la lista ordenada del objeto (+16 punteros, +20
// cuantos) dentro de un cerrojo (+128). Se llama varias veces por dibujo y casi siempre la lista esta vacia: entonces la respuesta es 0 y
// no hace falta ni el cerrojo (es una sola lectura de 16 bits, que vale lo mismo antes que despues de cogerlo). Con algo, el original.
extern "C" PPC_FUNC(__imp__sub_82593360);
PPC_FUNC(sub_82593360)
{
    const uint32_t o = ctx.r3.u32;
    uint16_t c; std::memcpy(&c, base + o + 20, 2); const bool vacia = !ctx.r4.u32 || (int16_t)(__builtin_bswap16(c) - 1) < 0;
    if (kAtajoVerif)
    {
        __imp__sub_82593360(ctx, base);
        const long n = ++g_atExN; if (vacia) { g_atExVacia++; if (ctx.r3.u32) g_atExMal++; }
        if (n % 200000 == 0) std::fprintf(stderr, "[atajos] datos extra: %ld busquedas, %ld en lista vacia (%.1f %%), %ld distintas\n", n, g_atExVacia.load(), 100.0 * g_atExVacia / n, g_atExMal.load());
        return;
    }
    if (kAtajos && vacia) { ctx.r3.u64 = 0; return; }
    __imp__sub_82593360(ctx, base);
}
#include "escalon_manos.h"
// 30CD: sub_8278D790 (dibujante r3, piel r4, transformacion r5, r6 = traspuesta, r7 = filas por hueso, r8 = sin multiplicar por la raiz) =
// matrices de los huesos de una malla con esqueleto para el shader, una vez por fotograma y malla. El original hace por hueso dos
// sub_8229DDA0 con copias por la pila y escribe los numeros de uno en uno. Aqui igual, pero por filas. Si hay que reservar memoria (la
// primera vez, o si cambia el numero de huesos), el original. OBLIVION_HUESOS=0 lo quita; OBLIVION_ATAJOVERIF=1 lo compara.
static std::atomic<long> g_huN{0}, g_huMal{0}, g_huHuesos{0};
extern "C" PPC_FUNC(__imp__sub_8278D790);
PPC_FUNC(sub_8278B798);
static const bool kHuesos = [] { const char* e = std::getenv("OBLIVION_HUESOS"); return !e || std::atoi(e) != 0; }();
PPC_FUNC(sub_8278D790)
{
    const uint32_t dib = ctx.r3.u32, piel = ctx.r4.u32, mundo = ctx.r5.u32, filas = ctx.r7.u32; const bool suelta = (ctx.r8.u32 & 0xFF) != 0;
    const uint32_t fot = GLoad32(GLoad32(dib + 2060) + 60);
    if (GLoad32(piel + 24) == fot) return;
    const uint32_t datos = GLoad32(piel + 8), n = GLoad32(datos + 80), sal = GLoad32(piel + 32), raiz = GLoad32(piel + 40);
    if (!kHuesos || !kAtajos || n > GLoad32(piel + 28) || filas != GLoad32(piel + 36) || (suelta && !raiz))
    {
        if (HayManos() && n && EscMano(GLoad32(GLoad32(piel + 20)))) EscManosOriginal();   // 30FK: esta lee los huesos vivos
        __imp__sub_8278D790(ctx, base); return;
    }
    const bool tras = filas == 3 || (ctx.r6.u32 & 0xFF) != 0;
    const PPCContext antes = ctx;
    // raiz: transformacion del mundo * (piel * inversa de la raiz)
    ctx.r1.u64 = ctx.r1.u32 - 464; ctx.r3.u64 = piel; ctx.r4.u64 = ctx.r1.u32 + 208; const uint32_t tmp = ctx.r4.u32;
    if (HayManos())
        if (const uint8_t* rm = EscMano(GLoad32(piel + 16)))
        {   // 30FK: 8278B798 solo lee +8 y +16 de la piel; se le da una de mentira cuyo nodo raiz tiene la copia en +352
            const uint32_t falsa = ctx.r1.u32 + 288, mundoR = ctx.r1.u32 + 320;
            GStore32(falsa + 8, GLoad32(piel + 8)); GStore32(falsa + 16, mundoR - 352); std::memcpy(base + GFOLD(mundoR), rm, 64);
            ctx.r3.u64 = falsa;
        }
    sub_8278B798(ctx, base); ctx.r1 = antes.r1;
    ctx.fpscr.disableFlushMode();
    const float hi = GuestF(base + 0x820B3F64ull, 0), lo = GuestF(base + 0x8203AC4Cull, 0), cero = GuestF(base + 0x82083468ull, 0);
    auto lee = [&](uint32_t d, F4* f) { for (int i = 0; i < 4; i++) f[i] = F4Lee(base + d + 16 * i); };
    F4 a[4], b[4], R[4]; lee(mundo, a); lee(tmp, b);
    TrMul(TrPrepara(a[0], a[1], a[2], a[3]), b, cero, R);
    bool marca = b[3][3] < hi && b[3][3] > lo;
    static thread_local std::vector<uint8_t> vbuf; uint8_t vr[64]; uint8_t* pr = base + raiz; uint8_t* ps = base + sal;
    const uint32_t paso = filas == 4 ? 64 : 48;
    if (kAtajoVerif) { vbuf.assign(ps, ps + n * paso); ps = vbuf.data(); if (suelta) { std::memcpy(vr, base + raiz, 64); pr = vr; } }
    if (suelta) { const F4 k = F4Igual(R[3][3]); for (int i = 0; i < 3; i++) F4Pon3(pr + 16 * i, R[i] * k); F4Pon3(pr + 48, R[3]); }
    const TrLado LR = TrPrepara(R[0], R[1], R[2], R[3]);
    const uint32_t lista = GLoad32(piel + 20), bind = GLoad32(datos + 84); F4 org = F4Lee(base + 0x82A9662Cull); org[3] = 0;
    static const uint8_t* hm[256];   // 30FQb: las copias de todos los huesos de una vez (30FT: solo el pintor, con HayManos)
    const bool copias = HayManos() && n && n <= 256;
    if (copias) EscManoHuesos(base, piel, lista, n, hm);
    for (uint32_t h = 0; h < n; h++)
    {
        const uint32_t hueso = GLoad32(lista + 4 * h); F4 T[4]; lee(hueso + 352, a); lee(bind + 96 * h, b);
        if (h + 3 < n) { const uint32_t h3 = AdelLee(lista + 4 * h + 12); Adel(h3 + 352); Adel(h3 + 384); Adel(bind + 96 * (h + 3)); }   // 30FT
        if (const uint8_t* m = copias ? hm[h] : HayManos() ? EscMano(hueso) : nullptr) for (int i = 0; i < 4; i++) a[i] = F4Lee(m + 16 * i);   // 30FK
        TrMul(TrPrepara(a[0], a[1], a[2], a[3]), b, cero, T);
        if (a[3][3] < hi && a[3][3] > lo) marca = true;
        if (!suelta) { F4 U[4]; TrMul(LR, T, cero, U); T[0] = U[0]; T[1] = U[1]; T[2] = U[2]; T[3] = U[3]; }
        const F4 k = F4Igual(T[3][3]), m0 = F4Por(T[0], k), m1 = F4Por(T[1], k), m2 = F4Por(T[2], k), d = T[3] - org; uint8_t* q = ps + paso * h;
        if (filas == 4 && !tras) { F4Pon3(q, m0); F4Pon3(q + 16, m1); F4Pon3(q + 32, m2); F4Pon3(q + 48, d); continue; }
        const F4 x0 = __builtin_shufflevector(m0, m1, 0, 4, 1, 5), x1 = __builtin_shufflevector(m2, d, 0, 4, 1, 5);
        const F4 y0 = __builtin_shufflevector(m0, m1, 2, 6, 3, 7), y1 = __builtin_shufflevector(m2, d, 2, 6, 3, 7);
        F4Pon(q, __builtin_shufflevector(x0, x1, 0, 1, 4, 5)); F4Pon(q + 16, __builtin_shufflevector(x0, x1, 2, 3, 6, 7)); F4Pon(q + 32, __builtin_shufflevector(y0, y1, 0, 1, 4, 5));
    }
    const uint32_t aviso = GLoad32(dib + 2056) + 3777;
    if (kAtajoVerif)
    {
        ctx = antes; __imp__sub_8278D790(ctx, base);
        const bool mal = std::memcmp(vbuf.data(), base + sal, n * paso) != 0 || (suelta && std::memcmp(vr, base + raiz, 64) != 0) || base[aviso] != (uint8_t)marca;
        if (mal && g_huMal++ < 12)
        {
            uint32_t i = 0; while (i < n * paso && vbuf[i] == base[sal + i]) i++;
            i &= ~3u; std::fprintf(stderr, "[huesos] DISTINTO: %u huesos, filas %u, tras %d, suelta %d, marca %d/%d, primero en +%u: nativo %08X original %08X\n", n, filas, tras, suelta, marca, base[aviso], i,
                                   i < n * paso ? __builtin_bswap32(*(uint32_t*)&vbuf[i]) : 0u, i < n * paso ? GLoad32(sal + i) : 0u);
        }
        g_huHuesos += n; const long c = ++g_huN;
        if (c % 5000 == 0) std::fprintf(stderr, "[huesos] %ld mallas, %.1f huesos de media, %ld distintas\n", c, (double)g_huHuesos / c, g_huMal.load());
        return;
    }
    base[aviso] = marca; GStore32(piel + 24, fot);
}
// 29HQ: sub_825ADBC0(this r3, otra r4) = NiBound::Merge: une la esfera envolvente de this {x, y, z, r} con otra (~1 % del hilo del juego
// en la escena quieta de la partida 29). Mismas operaciones, redondeos y comparaciones (con NaN incluidos) que el codigo generado;
// sub_828CA300 es fsqrt (doble). Si las dos esferas se solapan sin ser la misma, el original.
static std::atomic<long> g_atBdN{0}, g_atBdMal{0};
static inline void BoundMerge(uint8_t* t, const uint8_t* o, const float K[4])
{
    auto L = [](const uint8_t* p, int off) { return (double)GuestF(p, off); };
    auto S = [](uint8_t* p, int off, double v) { float f = (float)v; uint32_t u; std::memcpy(&u, &f, 4); u = __builtin_bswap32(u); std::memcpy(p + off, &u, 4); };
    const double f29 = (double)(float)(L(t, 8) - L(o, 8));
    const double f30 = (double)(float)(L(t, 0) - L(o, 0));
    const double f28 = (double)(float)(L(t, 4) - L(o, 4));
    const double f31 = (double)(float)(L(o, 12) - L(t, 12));
    const double f0 = K[0];
    const double f6 = (double)(float)(f29 * f29);
    const double f13 = (double)(float)(f31 * f31);
    const double f5 = (double)(float)(f30 * f30 + f6);
    const double f1 = (double)(float)(f28 * f28 + f5);
    bool calc;
    if (!(f31 < f0) && !std::isunordered(f31, f0))
    {   // f31 >= 0
        if ((f13 < f1) || std::isunordered(f13, f1)) calc = true;
        else
        {
            std::memcpy(t, o, 12);   // lwz/stw: los bits tal cual
            S(t, 12, L(o, 12));      // lfs/stfs
            return;
        }
    }
    else calc = !(f13 >= f1);
    if (!calc) return;
    const double r = (double)(float)std::sqrt(f1);
    if (!(r <= (double)K[1]))   // ble: con NaN tambien calcula
    {
        const double a = (double)(float)(r - f31), b = (double)(float)(r * (double)K[2]);
        const double q = (double)(float)(a / b);
        float fx = (float)(f30 * q), fy = (float)(f28 * q), fz = (float)(f29 * q);
        FpBarrera(fx); FpBarrera(fy); FpBarrera(fz);   // sin esto GCC funde fmuls+fadds en un fmadd s (ver 8229DDA0)
        const double dx = fx, dy = fy, dz = fz;
        const double ox = L(o, 0), oy = L(o, 4), oz = L(o, 8);
        S(t, 0, ox + dx); S(t, 4, dy + oy); S(t, 8, oz + dz);
    }
    const double r1 = (double)(float)(L(o, 12) + r);
    const double r2 = (double)(float)(r1 + L(t, 12));
    S(t, 12, r2 * (double)K[3]);
}
extern "C" PPC_FUNC(__imp__sub_825ADBC0);
PPC_FUNC(sub_825ADBC0)
{
    const uint32_t t = ctx.r3.u32, o = ctx.r4.u32;
    if (!kAtajos || (t != o && t < o + 16 && o < t + 16)) { __imp__sub_825ADBC0(ctx, base); return; }
    ctx.fpscr.disableFlushMode();
    const float K[4] = {GuestF(base + 0x82083468ull, 0), GuestF(base + 0x82A65F88ull, 0), GuestF(base + 0x82001410ull, 0), GuestF(base + 0x8200140Cull, 0)};
    if (kAtajoVerif)
    {
        uint8_t mine[16]; std::memcpy(mine, base + t, 16); uint8_t oc[16]; std::memcpy(oc, base + o, 16);
        BoundMerge(mine, t == o ? mine : oc, K);
        __imp__sub_825ADBC0(ctx, base);
        const long n = ++g_atBdN;
        if (std::memcmp(mine, base + t, 16))
        {
            if (g_atBdMal++ < 20) { uint32_t a[4], b[4]; std::memcpy(a, mine, 16); std::memcpy(b, base + t, 16); std::fprintf(stderr, "[atajos] 825ADBC0 DISTINTO: nativo %08X %08X %08X %08X original %08X %08X %08X %08X\n", __builtin_bswap32(a[0]), __builtin_bswap32(a[1]), __builtin_bswap32(a[2]), __builtin_bswap32(a[3]), __builtin_bswap32(b[0]), __builtin_bswap32(b[1]), __builtin_bswap32(b[2]), __builtin_bswap32(b[3])); }
        }
        if (n % 200000 == 0) std::fprintf(stderr, "[atajos] 825ADBC0: %ld comprobadas, %ld distintas\n", n, g_atBdMal.load());
        return;
    }
    BoundMerge(base + t, base + o, K);
}
// 29HQ: sub_825A3108(recorte r3, objeto r4): prueba de la esfera del objeto (objeto+264..276) contra los planos activos del recorte
// (mascara en recorte+140, planos de 16 bytes desde recorte+44). Si queda dentro, llama a objeto->vfunc124(objeto, recorte) con los
// planos que ya contienen la esfera entera desactivados, y luego deja la mascara como estaba (~1 % del hilo del juego en la escena
// quieta). Mismas operaciones y comparaciones (NaN incluidos) que el codigo generado; misma llamada indirecta, con su marco de pila.
extern "C" PPC_FUNC(__imp__sub_825A3108);
static std::atomic<long> g_atCuN{0};
PPC_FUNC(sub_825A3108)
{
    const bool mano = __builtin_expect(HayManos(), 0) && EscManoArbol(ctx.r4.u32);   // 30FL: arbol en primera persona, sin recorte
    if ((!kAtajos && !mano) || kAtajoVerif) { __imp__sub_825A3108(ctx, base); return; }
    const uint32_t cu = ctx.r3.u32, ob = ctx.r4.u32;
    const uint32_t mask0 = GLoad32(cu + 140);
    auto vcall = [&]() {
        const uint32_t r1 = ctx.r1.u32, nr1 = r1 - 112;
        GStore32(nr1, r1); ctx.r1.u32 = nr1;
        const uint64_t lr = ctx.lr;
        ctx.r3.u64 = ob; ctx.r4.u64 = cu;
        const uint32_t fn = GLoad32(GLoad32(ob) + 124);
        ctx.lr = 0x825A3218;
        PPC_CALL_INDIRECT_FUNC(fn);
        ctx.r1.u32 = r1; ctx.lr = lr;
    };
    if (mask0 == 0) { vcall(); return; }
    if (mano) { GStore32(cu + 140, 0); vcall(); GStore32(cu + 140, mask0); return; }
    ctx.fpscr.disableFlushMode();
    const double ox = GuestF(base + ob, 264), oy = GuestF(base + ob, 268), oz = GuestF(base + ob, 272), rad = GuestF(base + ob, 276);
    int i = 0;
    for (; i < 6; i++)
    {
        const uint32_t bit = 1u << i;
        if (!(GLoad32(cu + 140) & bit)) continue;
        const uint32_t pl = cu + 44 + 16 * i;
        const double nx = GuestF(base + pl, 0), ny = GuestF(base + pl, 4), nz = GuestF(base + pl, 8), d = GuestF(base + pl, 12);
        const double f9 = (double)(float)(nx * ox);
        const double f6 = (double)(float)(nz * oz + f9);
        const double f5 = (double)(float)(oy * ny + f6);
        const double dist = (double)(float)(f5 - d);
        const double neg = -rad;
        if (!std::isunordered(dist, neg) && !(dist > neg)) break;   // fuera de este plano: no se dibuja
        if ((dist < rad) || std::isunordered(dist, rad)) continue;
        GStore32(cu + 140, GLoad32(cu + 140) & ~bit);              // la esfera entera dentro: los hijos no lo miran
    }
    if (i == 6) vcall();
    GStore32(cu + 140, mask0);
    g_atCuN++;
}
// 29HR: llamadas del codigo nativo a funciones del juego por puntero, con un marco de pila como el del original (cadena hacia atras en
// el nuevo r1) para que la funcion llamada guarde sus registros donde lo haria.
static inline void GuestCallFrame(PPCContext& ctx, uint8_t* base, uint32_t fn, uint32_t frame, uint32_t ret)
{
    const uint32_t r1 = ctx.r1.u32, nr1 = r1 - frame;
    GStore32(nr1, r1); ctx.r1.u32 = nr1;
    const uint64_t lr = ctx.lr; ctx.lr = ret;
    PPC_CALL_INDIRECT_FUNC(fn);
    ctx.r1.u32 = r1; ctx.lr = lr;
}
// 29HR: sub_8259F148(nodo r3, fTiempo f1, bActualizar r5) = NiNode::UpdateDownwardPass: controladores (sub_821A97B0) si r5, datos del
// mundo (vfunc116), cada hijo (vfunc96, recursivo) y la esfera del nodo = union de las de los hijos con radio distinto de K0 (la
// primera se copia, las demas con NiBound::Merge). ~0,9 % del hilo del juego (sin contar los hijos). Mismas lecturas (el numero de
// hijos y la tabla se releen en cada vuelta), comparaciones y llamadas que el original.
PPC_EXTERN_FUNC(sub_821A97B0);
// 30GC: la esfera de un nodo (+264, 16 bytes) es la union de las de sus hijos, y el original la rehace empezando por radio 0. Con el pintor
// en marcha eso se ve (el nodo entero desaparece un fotograma): entonces se une aparte, en la pila del invitado, y se escribe al final.
static inline bool EsferaAparte() { return __builtin_expect(g_escArboles && g_escActivo, 0) && EscProtege(); }
static inline void UneHijo(PPCContext& ctx, uint8_t* base, uint32_t dest, uint32_t ch, double k0, uint32_t lr)
{
    const double cr = GuestF(base + ch, 276);
    if (!(cr == k0)) // bne: distinto o NaN
    {
        const double nrad = GuestF(base + dest, 12);
        if (nrad == k0) std::memcpy(base + dest, base + ch + 264, 16);
        else { ctx.r3.u64 = dest; ctx.r4.u64 = ch + 264; ctx.lr = lr; sub_825ADBC0(ctx, base); }
    }
}
// OBLIVION_ESCALON_ARBOLES=2: la union tambien como el original (en el nodo, desde radio 0) y se compara byte a byte
static void EsferaComprueba(PPCContext& ctx, uint8_t* base, uint32_t node, uint32_t tmp, const uint8_t* antes, double k0)
{
    static std::atomic<long> n{0}, mal{0};
    uint8_t mia[16]; std::memcpy(mia, base + tmp, 16); std::memcpy(base + node + 264, antes, 16);
    { float f = (float)k0; uint32_t u; std::memcpy(&u, &f, 4); GStore32(node + 276, u); }
    for (uint32_t i = 0; i < GLoad16(node + 522); i++) if (const uint32_t ch = GLoad32(GLoad32(node + 516) + 4 * i)) UneHijo(ctx, base, node + 264, ch, k0, 0x8259F240);
    if (std::memcmp(mia, base + node + 264, 16) && mal++ < 20) std::fprintf(stderr, "[esfera] DISTINTA en el nodo %08X\n", node);
    if (++n % 5000 == 0) std::fprintf(stderr, "[esfera] %ld comprobadas, %ld distintas\n", n.load(), mal.load());
}
// Los tres comparten el final: preparar la copia aparte, unir y escribir
struct Esfera
{
    uint32_t node, dest, tmp; double k0; uint8_t antes[16];
    Esfera(uint8_t* base, uint32_t node, uint32_t tmp) : node(node), tmp(tmp)
    {
        dest = EsferaAparte() ? tmp : node + 264;
        k0 = GuestF(base + 0x82083468ull, 0);
        std::memcpy(antes, base + node + 264, 16);
        if (dest == tmp) std::memcpy(base + tmp, antes, 16);
        float f = (float)k0; uint32_t u; std::memcpy(&u, &f, 4); GStore32(dest + 12, u);
    }
    void Fin(PPCContext& ctx, uint8_t* base)
    {
        if (dest != tmp) return;
        if (g_escArboles == 2) EsferaComprueba(ctx, base, node, tmp, antes, k0);
        std::memcpy(base + node + 264, base + tmp, 16);
    }
};
// sub_8259EC30(nodo r3) = la union hacia arriba (sin actualizar a los hijos). Solo la version aparte; si no, el original
extern "C" PPC_FUNC(__imp__sub_8259EC30);
PPC_FUNC(sub_8259EC30)
{
    if (!EsferaAparte()) { __imp__sub_8259EC30(ctx, base); return; }
    const uint32_t node = ctx.r3.u32, r1 = ctx.r1.u32, nr1 = r1 - 128; const uint64_t lr = ctx.lr;
    GStore32(nr1, r1); ctx.r1.u32 = nr1;
    ctx.fpscr.disableFlushMode();
    Esfera e(base, node, nr1 + 80);
    for (uint32_t i = 0; i < GLoad16(node + 522); i++) if (const uint32_t ch = GLoad32(GLoad32(node + 516) + 4 * i)) UneHijo(ctx, base, e.dest, ch, e.k0, 0x8259ECD8);
    e.Fin(ctx, base);
    ctx.r1.u32 = r1; ctx.lr = lr;
}
extern "C" PPC_FUNC(__imp__sub_8259F148);
PPC_FUNC(sub_8259F148)
{ 
    if ((!kAtajos || kAtajoVerif) && !EsferaAparte()) { __imp__sub_8259F148(ctx, base); return; }
    const uint32_t node = ctx.r3.u32; const double ft = ctx.f1.f64; const uint64_t r5in = ctx.r5.u64;
    const uint32_t r1 = ctx.r1.u32, nr1 = r1 - 144; const uint64_t lr = ctx.lr;
    GStore32(nr1, r1); ctx.r1.u32 = nr1;
    if (r5in & 0xFF) { ctx.r5.u64 = 1; ctx.lr = 0x8259F17C; sub_821A97B0(ctx, base); }
    ctx.r3.u64 = node; ctx.lr = 0x8259F190;
    PPC_CALL_INDIRECT_FUNC(GLoad32(GLoad32(node) + 116));
    ctx.fpscr.disableFlushMode();
    Esfera e(base, node, nr1 + 96);
    for (uint32_t i = 0; i < GLoad16(node + 522); i++)
    {
        const uint32_t ch = GLoad32(GLoad32(node + 516) + 4 * i);
        if (PideHay() && i + 1u < GLoad16(node + 522)) if (const uint32_t h = GLoad32(GLoad32(node + 516) + 4 * i + 4)) { Pide(h); Pide(h + 256); Pide(h + 320); Pide(h + 384); Pide(h + 420); }   // 30EK
        if (!ch) continue;
        ctx.r3.u64 = ch; ctx.r5.u64 = r5in; ctx.f1.f64 = ft; ctx.lr = 0x8259F1DC;
        PPC_CALL_INDIRECT_FUNC(GLoad32(GLoad32(ch) + 96));
        ctx.fpscr.disableFlushMode();
        UneHijo(ctx, base, e.dest, ch, e.k0, 0x8259F240);
    }
    e.Fin(ctx, base);
    ctx.r1.u32 = r1; ctx.lr = lr;
}
// 30GC: sub_8259F268 = NiNode::UpdateSelectedDownwardPass. Como 8259F148 pero solo actualiza los hijos marcados (+256 & 2); los
// controladores y los datos del mundo, segun las marcas del nodo (8 y 4). Solo se usa la version nativa con el pintor en marcha.
static void Nodo8259F268(PPCContext& ctx, uint8_t* base)
{
    if (!EsferaAparte()) { __imp__sub_8259F268(ctx, base); return; }
    const uint32_t node = ctx.r3.u32; const double ft = ctx.f1.f64;
    const uint32_t r1 = ctx.r1.u32, nr1 = r1 - 144; const uint64_t lr = ctx.lr;
    GStore32(nr1, r1); ctx.r1.u32 = nr1;
    ctx.r5.u64 = (GLoad16(node + 256) & 8) != 0; ctx.f1.f64 = ft; ctx.r3.u64 = node; ctx.lr = 0x8259F2AC; sub_821A97B0(ctx, base);
    if (GLoad16(node + 256) & 4) { ctx.r3.u64 = node; const uint32_t vt = GLoad32(node); ctx.r4.u64 = GLoad32(vt + 116); ctx.r5.u64 = vt; ctx.lr = 0x8259F2E4; PPC_CALL_INDIRECT_FUNC(ctx.r4.u32); }
    ctx.fpscr.disableFlushMode();
    Esfera e(base, node, nr1 + 96);
    for (uint32_t i = 0; i < GLoad16(node + 522); i++)
    {
        const uint32_t ch = GLoad32(GLoad32(node + 516) + 4 * i);
        if (!ch) continue;
        const uint32_t fl = GLoad16(ch + 256);
        if (fl & 2)
        {
            const bool sel = (fl & 0x10) != 0; const uint32_t vt = GLoad32(ch);
            ctx.r3.u64 = ch; ctx.r4.u64 = vt; ctx.r5.u64 = sel; ctx.f1.f64 = ft; ctx.lr = 0x8259F380;
            PPC_CALL_INDIRECT_FUNC(GLoad32(vt + (sel ? 104 : 100)));
            ctx.fpscr.disableFlushMode();
        }
        UneHijo(ctx, base, e.dest, ch, e.k0, 0x8259F3E4);
    }
    e.Fin(ctx, base);
    ctx.r1.u32 = r1; ctx.lr = lr;
}
extern "C" PPC_FUNC(__imp__sub_825A60F8);
PPC_FUNC(sub_825A60F8)
{
    const uint32_t d = ctx.r3.u32, a = ctx.r4.u32, b = ctx.r5.u32;
    if (!kAtajos || (d < a + 44 && a < d + 48) || (d < b + 44 && b < d + 48)) { if (kAtajos) g_atSolapa++; __imp__sub_825A60F8(ctx, base); return; }
    ctx.fpscr.disableFlushMode();
    float o[12];
    Mat33(base + a, base + b, GuestF(base + 0x82083468ull, 0), o);
    if (kAtajoVerif)
    {
        __imp__sub_825A60F8(ctx, base);
        const long n = ++g_atN;
        for (int i = 0; i < 12; i++)
        {
            uint32_t v; std::memcpy(&v, &o[i], 4);
            if (__builtin_bswap32(v) != *(const uint32_t*)(base + d + 4 * i))
            {
                if (g_atMal++ < 10) std::fprintf(stderr, "[atajos] 825A60F8 DISTINTO en %d: nativo %08X original %08X\n", i, v, __builtin_bswap32(*(const uint32_t*)(base + d + 4 * i)));
                break;
            }
        }
        if (n % 200000 == 0) std::fprintf(stderr, "[atajos] 825A60F8: %ld comprobadas, %ld distintas, %ld solapadas (original)\n", n, g_atMal.load(), g_atSolapa.load());
        return;
    }
    for (int i = 0; i < 12; i++) { uint32_t v; std::memcpy(&v, &o[i], 4); v = __builtin_bswap32(v); std::memcpy(base + d + 4 * i, &v, 4); }
}

// ---- 29IP (medida): quien llama a WaitForSingleObject del juego (sub_828E2948 -> sub_828E8F98 -> NtWaitForSingleObjectEx) -------
// La 29IO dijo que casi todas las esperas del hilo del juego (0,3-0,65 s de cada 10 en la mazmorra de la consola) pasan por aqui, pero
// tiene 27 llamadores. Aqui se apunta la vuelta en el anfitrion (dentro del llamador traducido) para el informe [sys] de la Switch, y
// en el PC se suma el tiempo por (hilo, llamador) y se escribe cada 10 s (OBLIVION_ESPERAS=1).
#include "kobj.h"
#ifndef __SWITCH__
#include <dlfcn.h>
#endif
extern "C" PPC_FUNC(__imp__sub_828E2948);
thread_local uint64_t t_waitOuter = 0;
PPC_FUNC(sub_828E2948)
{
    static const bool kLog = [] { const char* e = std::getenv("OBLIVION_ESPERAS"); return e && std::atoi(e) == 1; }();
    const uint64_t ra = (uint64_t)__builtin_return_address(0); const uint32_t h = ctx.r3.u32, to = ctx.r4.u32;
    t_waitOuter = ra;
#ifdef __SWITCH__
    (void)kLog; (void)h; (void)to; __imp__sub_828E2948(ctx, base); t_waitOuter = 0;
#else
    if (!kLog) { __imp__sub_828E2948(ctx, base); t_waitOuter = 0; return; }
    const auto t0 = std::chrono::steady_clock::now();
    __imp__sub_828E2948(ctx, base); t_waitOuter = 0;
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    struct E { long n = 0; double ms = 0; uint32_t h = 0, to = 0; };
    static std::mutex mu; static std::map<std::pair<uint32_t, uint64_t>, E> m; static auto tl = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> g(mu);
    E& e = m[{CurrentThreadIdForDebug(), ra}]; e.n++; e.ms += ms; e.h = h; e.to = to;
    if (std::chrono::steady_clock::now() - tl > std::chrono::seconds(10))
    {
        tl = std::chrono::steady_clock::now();
        std::vector<std::pair<double, std::pair<std::pair<uint32_t, uint64_t>, E>>> v; for (auto& kv : m) v.push_back({kv.second.ms, kv});
        std::sort(v.rbegin(), v.rend(), [](auto& a, auto& b) { return a.first < b.first; });
        std::fprintf(stderr, "[esperas] WaitForSingleObject del juego (10 s), por hilo y llamador:");
        for (size_t i = 0; i < v.size() && i < 8; i++) { Dl_info di{}; const char* nm = dladdr((void*)v[i].second.first.second, &di) && di.dli_sname ? di.dli_sname : "?";
            std::fprintf(stderr, " hilo %u %s n=%ld %.1fms (handle %08X, espera %08X);", v[i].second.first.first, nm, v[i].second.second.n, v[i].second.second.ms, v[i].second.second.h, v[i].second.second.to); }
        std::fprintf(stderr, "\n"); m.clear();
    }
#endif
}
// 30AH (diagnostico): OBLIVION_FGLIST=1 mide la lista que recorre sub_822B8440 (BSFaceGenManager, 1,1 % propio del hilo del
// juego en la consola): nodos por llamada y cuantos piden trabajo. Cada 10 s.
extern "C" PPC_FUNC(__imp__sub_822B8440);
PPC_FUNC(sub_822B8440)
{
    static const bool diag = std::getenv("OBLIVION_FGLIST") != nullptr;
    if (diag)
    {
        static std::atomic<long> llamadas{0}, nodos{0}, trabajo{0}; static auto t0 = std::chrono::steady_clock::now();
        long n = 0, w = 0;
        for (uint32_t p = GLoad32(0x82A8B824u + 4); p && n < 100000; p = GLoad32(p), n++)
        {
            const uint32_t e = GLoad32(p + 8), o = GLoad32(e);
            if (o && GLoad32(o + 60) && GLoad8(e + 9) == 1 && !GLoad8(e + 10) && !GLoad8(e + 11)) w++;
        }
        llamadas++; nodos += n; trabajo += w;
        if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(10))
        {
            t0 = std::chrono::steady_clock::now(); const long c = llamadas.exchange(0);
            std::fprintf(stderr, "[fglist] 10 s: %ld llamadas, %.1f nodos por llamada, %ld con trabajo\n", c, c ? (double)nodos.exchange(0) / c : 0.0, trabajo.exchange(0));
        }
    }
    __imp__sub_822B8440(ctx, base);
}
// 30BA: sub_827CA990(grupo r3, etapa r4) = aplicar los ajustes de muestreo (repeticion, filtros, borde) de una textura. El original los
// escribe en el dispositivo de Direct3D sin mirar si ya estaban y marca la etapa como cambiada: Direct3D la vuelve a preparar y mandar en
// el dibujo siguiente. Aqui se calculan los mismos bits (transcritos de 827CA990, 82563688, 82563088, 82562EF8 y 82563218) y solo se
// escribe y se marca si cambia algo. (Idea: no repetir estados ya puestos.) OBLIVION_ETAPAS=0 lo quita; OBLIVION_ETAPAS=2 (prueba)
// ejecuta el original y compara: linea [etapas].
namespace
{
inline uint32_t Rotl(uint32_t v, int n) { return n ? (v << n) | (v >> (32 - n)) : v; }
constexpr uint32_t MaskPpc(int mb, int me) { return (0xFFFFFFFFu >> mb) & (0xFFFFFFFFu << (31 - me)); }   // (mb <= me)
inline uint32_t Rlwimi(uint32_t a, uint32_t s, int sh, int mb, int me) { const uint32_t m = MaskPpc(mb, me); return (Rotl(s, sh) & m) | (a & ~m); }
// filtro de ampliar (mag = true, 82563088) o de reducir (82562EF8)
inline void FiltroEtapa(uint32_t& w3, uint32_t& w4, uint32_t v, uint32_t tabla, uint32_t aux, bool mag)
{
    uint32_t r10 = v >> 2, r4 = (Rotl(w4, mag ? 21 : 22) & 1u) | r10;
    w4 = mag ? Rlwimi(w4, r10, 10, 21, 21) : Rlwimi(w4, r10, 11, 20, 20);
    const uint32_t t = tabla & ~(r4 - 1u);
    r10 = (mag ? Rotl(t, 6) & MaskPpc(0, 25) : Rotl(t, 4) & MaskPpc(0, 27)) | r10 | v;
    w3 = mag ? Rlwimi(w3, r10, 19, 11, 12) : Rlwimi(w3, r10, 21, 9, 10);
    w3 = Rlwimi(w3, r10, mag ? 19 : 21, 4, 6);
    uint32_t q = Rlwimi(w3, w3, 31, 13, 31); q = Rlwimi(q, w3, 31, 1, 11);
    const uint32_t m = (aux >> 2) - 1u;
    w4 = ((Rotl(q, 13) & 0xFFFu & m) + (aux & ~m)) & 3u | (w4 & ~3u);
}
std::atomic<long> g_etN{0}, g_etIgual{0}, g_etMal{0};
const int kEtapas = [] { const char* e = std::getenv("OBLIVION_ETAPAS"); return e ? std::atoi(e) : 1; }();
// 30CD: ultima llamada de cada etapa en la que no cambio nada: mismos ajustes pedidos, mismas palabras del dispositivo y mismas tablas =
// otra vez nada que cambiar, sin repetir las cuentas (el resultado solo depende de esto). Bytes tal cual (big-endian).
struct EtapaMemo { uint8_t g[25]; uint8_t t0, t1; uint32_t a0, a3, a4; uint32_t dev; };
EtapaMemo g_etMemo[26]; std::atomic<long> g_etMemoN{0}, g_etMemoMal{0};
inline void EtapaClave(EtapaMemo& m, const uint8_t* base, uint32_t grp, uint32_t dev, uint32_t st, uint32_t a0, uint32_t a3, uint32_t a4)
{ std::memcpy(m.g, base + grp + 64, 25); m.t0 = base[dev + 12020 + st]; m.t1 = base[dev + 12098 + st]; m.a0 = a0; m.a3 = a3; m.a4 = a4; m.dev = dev; }
inline bool EtapaMisma(const EtapaMemo& m, const uint8_t* base, uint32_t grp, uint32_t dev, uint32_t st, uint32_t a0, uint32_t a3, uint32_t a4)
{
    return m.dev == dev && m.a0 == a0 && m.a3 == a3 && m.a4 == a4 && m.t0 == base[dev + 12020 + st] && m.t1 == base[dev + 12098 + st] && std::memcmp(m.g, base + grp + 64, 25) == 0;
}
}
extern "C" PPC_FUNC(__imp__sub_827CA990);
PPC_FUNC(sub_827CA990)
{
    const int modo = kEtapas;   // (30CD: constante de fichero; como static local costaba una comprobacion por llamada)
    const uint32_t grp = ctx.r3.u32, st = ctx.r4.u32, rs = GLoad32(0x82B00000u + 1908u);   // (lis r29,-32080)
    const uint32_t dev = rs ? GLoad32(rs + 3780) : 0;
    if (!modo || st >= 26 || !dev || !kAtajos || GLoad32(dev + 488) != 0x82563688u || GLoad32(dev + 508) != 0x82563218u) { __imp__sub_827CA990(ctx, base); return; }
    const uint32_t fc = dev + (48 + st) * 24, cu = rs + st * 40 + 3404;
    const uint32_t a0 = GLoad32(fc), a3 = GLoad32(fc + 12), a4 = GLoad32(fc + 16); uint32_t w0 = a0, w3 = a3, w4 = a4, v[5]; bool hay[5];
    const bool misma = EtapaMisma(g_etMemo[st], base, grp, dev, st, a0, a3, a4);
    if (misma && modo != 2)
    {
        for (int i = 0; i < 5; i++) if (base[grp + 84 + i]) std::memcpy(base + cu + 8 * i, base + grp + 64 + 4 * i, 4);
        ctx.r3.u64 = 0; return;
    }
    for (int i = 0; i < 5; i++) { hay[i] = base[grp + 84 + i] != 0; v[i] = GLoad32(grp + 64 + 4 * i); }
    if (hay[0]) w0 = Rlwimi(w0, v[0], 10, 19, 21);
    if (hay[1]) w0 = Rlwimi(w0, v[1], 13, 16, 18);
    if (hay[2] || hay[3])
    {
        const uint32_t tabla = GLoad32(0x82020000u + 13712u + 4u * base[dev + 12020 + st]), aux = base[dev + 12098 + st];
        if (hay[2]) FiltroEtapa(w3, w4, v[2], tabla, aux, true);
        if (hay[3]) FiltroEtapa(w3, w4, v[3], tabla, aux, false);
    }
    if (hay[4]) w3 = Rlwimi(w3, v[4], 23, 7, 8);
    const bool igual = w0 == a0 && w3 == a3 && w4 == a4;
    if (modo == 2 && misma) { g_etMemoN++; if (!igual && g_etMemoMal++ < 10) std::fprintf(stderr, "[etapas] MEMO DISTINTO etapa %u\n", st); }
    if (igual) EtapaClave(g_etMemo[st], base, grp, dev, st, a0, a3, a4);
    if (modo == 2)
    {
        __imp__sub_827CA990(ctx, base);
        const uint32_t b0 = GLoad32(fc), b3 = GLoad32(fc + 12), b4 = GLoad32(fc + 16);
        if ((b0 != w0 || b3 != w3 || b4 != w4) && g_etMal++ < 10) std::fprintf(stderr, "[etapas] DISTINTO etapa %u: nativo %08X %08X %08X original %08X %08X %08X (antes %08X %08X %08X)\n", st, w0, w3, w4, b0, b3, b4, a0, a3, a4);
        if (igual) g_etIgual++;
        const long n = ++g_etN; if (n % 200000 == 0) std::fprintf(stderr, "[etapas] %ld llamadas, %ld sin cambios (%.1f %%), %ld distintas del original; %ld ya sabidas, %ld mal\n", n, g_etIgual.load(), 100.0 * g_etIgual / n, g_etMal.load(), g_etMemoN.load(), g_etMemoMal.load());
        return;
    }
    for (int i = 0; i < 5; i++) if (hay[i]) GStore32(cu + 8 * i, v[i]);
    if (!igual)
    {
        GStore32(fc, w0); GStore32(fc + 12, w3); GStore32(fc + 16, w4);
        uint64_t m; std::memcpy(&m, base + dev + 32, 8); m = __builtin_bswap64(m) | (0x8000000000000000ull >> st); m = __builtin_bswap64(m); std::memcpy(base + dev + 32, &m, 8);
    }
    ctx.r3.u64 = 0;
}
// 30CD: sub_82760160(pasada r3) = poner las texturas de una pasada: estados de la pasada (+48) y despues, por cada etapa (+36 punteros, +42
// cuantas), ajustes de muestreo y textura (sub_827C9E58). El original suma uno al contador de referencias de cada textura y lo resta acto
// seguido, solo para mirar si hay textura: dos operaciones atomicas que se anulan (el puntero esta en la etapa, asi que el contador nunca
// llega a cero ahi). Lo demas, igual y en el mismo orden. OBLIVION_PASADATEX=0 lo quita.
extern "C" PPC_FUNC(__imp__sub_82760160);
PPC_FUNC(sub_827C8070);
PPC_FUNC(sub_827C9BC8);
static const bool kPasadaTex = [] { const char* e = std::getenv("OBLIVION_PASADATEX"); return !e || std::atoi(e) != 0; }();
PPC_FUNC(sub_82760160)
{
    if (!kPasadaTex || !kAtajos) { __imp__sub_82760160(ctx, base); return; }
    const uint32_t p = ctx.r3.u32; uint64_t ult = 0;
    if (const uint32_t est = GLoad32(p + 48)) { ctx.r3.u64 = est; sub_827C8070(ctx, base); }
    uint16_t n; std::memcpy(&n, base + p + 42, 2); n = __builtin_bswap16(n);
    if (PideHay())   // 30EK: etapa -> textura -> datos de Direct3D
    {
        uint32_t x[16]; const uint32_t c = n < 16 ? n : 16, t = GLoad32(p + 36);
        for (uint32_t i = 0; i < c; i++) { x[i] = GLoad32(t + 4 * i); if (x[i]) Pide(x[i]); }
        for (uint32_t i = 0; i < c; i++) { if (x[i]) x[i] = GLoad32(x[i] + 4); if (x[i]) Pide(x[i] + 268); }
        for (uint32_t i = 0; i < c; i++) if (x[i]) if (const uint32_t d = GLoad32(x[i] + 268)) { Pide(d); Pide(d + 80); Pide(d + 168); }
    }
    for (uint32_t i = 0; i < n; i++)
    {
        const uint32_t e = GLoad32(GLoad32(p + 36) + 4 * i);
        if (!e) break;
        if (!GLoad32(e + 4)) continue;
        ctx.r4.u64 = GLoad32(e); ctx.r3.u64 = GLoad32(e + 12);   // sub_827C9E58(e), en linea
        sub_827CA990(ctx, base);
        if (ctx.r3.u32) { ult = 0; continue; }
        ctx.r3.u64 = e; sub_827C9BC8(ctx, base); ult = 1;
    }
    ctx.r3.u64 = ult;
}
// 30CV: sub_827C9BC8(etapa r3) = poner la textura de una etapa (lo llama 82760160 ~5 veces por dibujo, ~2.600 por fotograma en la
// ciudad). El original llama a 823A29C8 (no hace nada: li r3,0), pide la textura de Direct3D al gestor de texturas (vt[2] = 8282D578,
// que en el camino normal llama dos veces a (tex+268)->vt[5], un lector de un campo: 827A2BF8 = +80 u 8282CEE8 = +168, y pone
// "mas de un nivel" = (+92) > 1), y la pone en el dispositivo (8255B230) solo si cambia, y despues 827C9B08 y 827C9B68. Aqui se hace
// lo mismo sin las llamadas intermedias; cualquier otro caso (otro gestor u otra clase, textura sin datos, lector que da 0) va entero
// por el original. OBLIVION_TEXETAPA=0 lo quita; =2 (prueba) calcula la textura, ejecuta el original y compara (linea [atajos]).
extern "C" PPC_FUNC(__imp__sub_827C9BC8);
PPC_FUNC(sub_827C9B08);
PPC_FUNC(sub_827C9B68);
PPC_FUNC(sub_8255B230);
static const int kTexEtapa = [] { const char* e = std::getenv("OBLIVION_TEXETAPA"); return e ? std::atoi(e) : 1; }();
static std::atomic<long> g_teN{0}, g_teMal{0}, g_teLento{0};
// textura de Direct3D de la etapa e como la daria el original; false = caso no previsto (ir por el original)
static bool TexEtapa(uint32_t e, uint32_t& tx, uint32_t& varios)
{
    tx = 0; varios = 0;
    const uint32_t t = GLoad32(e + 4);
    if (!t) return true;
    const uint32_t ren = GLoad32(0x82B0063Cu), m = ren ? GLoad32(ren + 2068) : 0;
    if (!m || GLoad32(GLoad32(m) + 8) != 0x8282D578u) return false;
    const uint32_t d = GLoad32(t + 268);
    if (!d) return false;
    const uint32_t g = GLoad32(GLoad32(d) + 20);
    if (g == 0x827A2BF8u) tx = GLoad32(d + 80); else if (g == 0x8282CEE8u) tx = GLoad32(d + 168); else return false;
    if (!tx) return false;
    varios = GLoad32(d + 92) > 1 ? 1 : 0;
    return true;
}
PPC_FUNC(sub_827C9BC8)
{
    if (!kTexEtapa || !kAtajos) { __imp__sub_827C9BC8(ctx, base); return; }
    const uint32_t e = ctx.r3.u32; uint32_t tx, varios;
    if (!TexEtapa(e, tx, varios)) { g_teLento.fetch_add(1, std::memory_order_relaxed); __imp__sub_827C9BC8(ctx, base); return; }
    const uint32_t st = GLoad32(e), dev = GLoad32(0x82B00640u), hueco = dev + 4 * (st + 931);
    if (kTexEtapa == 2)
    {
        __imp__sub_827C9BC8(ctx, base);
        const long n = g_teN.fetch_add(1, std::memory_order_relaxed) + 1;
        if (GLoad32(hueco) != tx && g_teMal.fetch_add(1) < 20) std::fprintf(stderr, "[atajos] 827C9BC8 DISTINTO: etapa %u nativo %08X original %08X\n", st, tx, GLoad32(hueco));
        if (n % 500000 == 0) std::fprintf(stderr, "[atajos] 827C9BC8: %ld comprobadas, %ld distintas, %ld por el original\n", n, g_teMal.load(), g_teLento.load());
        return;
    }
    if (GLoad32(hueco) != tx) { GStore32(hueco, tx); ctx.r3.u64 = GLoad32(dev + 3780); ctx.r4.u64 = st; ctx.r5.u64 = tx; sub_8255B230(ctx, base); }
    if (tx) { ctx.r3.u64 = e; ctx.r4.u64 = varios; ctx.r5.u64 = 1; sub_827C9B08(ctx, base); ctx.r3.u64 = e; sub_827C9B68(ctx, base); }
}
// 30DH: personajes lejanos a media velocidad (tools/mitad.py lo pone en sub_82430550 = ProcessLists::UpdateHighList). El juego llama a
// Actor::Process (vtable +448) de cada personaje de proceso alto en cada fotograma (si no lo salta CanSkipActorUpdate: quietos y fuera de
// camara). Aqui, los que estan a mas de OBLIVION_MITAD unidades del jugador (1500 por defecto, unos 21 m; 0 = apagado) se procesan un fotograma si y otro no (la
// mitad en los pares y la otra mitad en los impares) y, cuando toca, con el tiempo del fotograma (appTimer 0x82B06524, segundos en +12)
// multiplicado por los fotogramas que han pasado (max. 2), para que no anden a camara lenta. Todo lo de Process lee ese tiempo.
// La animacion NO avanza en Process sino antes, en el mismo fotograma: sub_822130A8 (TESObjectCELL::RunAnimations) -> UpdateAnimation
// (vtable +352), y Process solo recoge el ultimo avance (movementDelta). Saltar solo Process dejaba a los lejanos a la mitad de velocidad
// (61 en vez de 122 u/s). Por eso se decide UNA vez, al ir a animar (NoxMitadAnim), y Process obedece la misma decision.
// OBLIVION_MITAD_MIDE=1: no salta a nadie, solo mide; =2 (control): salta pero SIN multiplicar el tiempo (deben ir a la mitad).
// OBLIVION_MITAD_LOG=1: linea [mitadv] por personaje lejano y segundo de juego (identidad, velocidad, distancia), igual en todos los modos. Linea [mitad] cada 600 fotogramas: procesados cerca/lejos, y saltados.
// 30EW: el menu ofrece "desde mas cerca" (OBLIVION_MITAD=900): en consola, calle de la 44, 23,86 -> 22,91 ms; los que andan a 900-1500
// unidades van igual de rapido. De serie sigue 1500.
// Posicion del personaje en +44/+48/+52.
namespace
{
const float kMitadDist = [] { const char* e = std::getenv("OBLIVION_MITAD"); return e ? (float)std::atof(e) : 1500.0f; }();
float g_miDist = kMitadDist;   // 30EW: distancia de "lejos"
const int kMitadMide = [] { const char* e = std::getenv("OBLIVION_MITAD_MIDE"); return e ? std::atoi(e) : 0; }();
const int kMitadLog = [] { const char* e = std::getenv("OBLIVION_MITAD_LOG"); return e ? std::atoi(e) : 0; }();
struct MitadVel { uint32_t actor; float x, y, t; };
MitadVel g_miV[1024];
constexpr uint32_t kTimerSeg = 0x82B06530u;
constexpr uint32_t kJugador = 0x82B05140u;   // puntero al jugador (20800 desde 0x82B00000, como en sub_82430550)
struct MitadEnt { uint32_t actor, fot, decFot; int dec; float debe, seg; };   // debe = segundos saltados; seg = tiempo con el que toca procesarlo
//   // fot = ultimo fotograma en que el juego quiso procesarlo
MitadEnt g_miT[1024];
uint32_t g_miFot = 0; float g_miReloj = 0.0f;
bool g_miCambiado = false; uint32_t g_miGuardado = 0;
uint32_t g_miCerca = 0, g_miLejos = 0, g_miSalta = 0;
inline uint32_t MiLee32(const uint8_t* base, uint32_t a) { uint32_t v; std::memcpy(&v, base + a, 4); return __builtin_bswap32(v); }
inline float MiLeeF(const uint8_t* base, uint32_t a) { uint32_t v = MiLee32(base, a); float f; std::memcpy(&f, &v, 4); return f; }
inline void MiPon32(uint8_t* base, uint32_t a, uint32_t v) { v = __builtin_bswap32(v); std::memcpy(base + a, &v, 4); }
MitadEnt* MiBusca(uint32_t actor, bool crea)
{
    for (uint32_t i = 0; i < 8; i++) { MitadEnt* e = &g_miT[((actor >> 4) + i) & 1023]; if (e->actor == actor) return e; }
    if (!crea) return nullptr;
    MitadEnt* m = nullptr;                 // hueco, o el que lleva mas tiempo sin usarse
    for (uint32_t i = 0; i < 8; i++) { MitadEnt* e = &g_miT[((actor >> 4) + i) & 1023]; if (!m || e->fot < m->fot) m = e; }
    *m = MitadEnt{actor, 0, 0, 0, 0.0f, 0.0f};
    return m;
}
// 30DX: los que quedan fuera de la vista (y no estan pegados al jugador) tampoco hacen falta en cada fotograma: con 6 ciudadanos cerca y
// 2 o 3 a la vista, los demas iban a velocidad completa. OBLIVION_MITAD_VISTA = segundos entre actualizaciones de los de cerca que no se ven (0.045;
// los que ademas estan lejos, el doble; 0 = apagado). Con un +-15 % segun el personaje, para que no caigan todos en el mismo fotograma.
// Camara del mundo: (0x82B05A14 = Main::spWorldRoot) +640; NiAVObject: giro en el mundo +352 (filas de 16 bytes), posicion +400. Mira hacia la primera columna.
const float kMitadVista = [] { const char* e = std::getenv("OBLIVION_MITAD_VISTA"); return e ? (float)std::atof(e) : 0.045f; }();
constexpr float kVistaCerca = 600.0f, kVistaCos = 0.5f;   // a menos de 600 unidades (8,5 m) o a menos de 60 grados del centro de la vista: se ve
uint32_t g_miFuera = 0;
bool g_miVista = true;
bool MiFueraDeVista(const uint8_t* base, uint32_t actor)
{
    const uint32_t raiz = MiLee32(base, 0x82B05A14u), cam = raiz ? MiLee32(base, raiz + 640) : 0;
    if (!cam) return false;
    float dp = 0, d2 = 0;
    for (uint32_t k = 0; k < 3; k++)
    {
        const float d = MiLeeF(base, actor + 44 + 4 * k) + (k == 2 ? 64.0f : 0.0f) - MiLeeF(base, cam + 400 + 4 * k);
        d2 += d * d; dp += d * MiLeeF(base, cam + 352 + 16 * k);
    }
    return d2 > kVistaCerca * kVistaCerca && dp < kVistaCos * std::sqrt(d2);   // (con numeros raros, false: se procesa)
}
void MiDobla(uint8_t* base, float s)
{
    if (kMitadMide == 2) return;
    g_miGuardado = MiLee32(base, kTimerSeg);
    uint32_t v; std::memcpy(&v, &s, 4); MiPon32(base, kTimerSeg, v); g_miCambiado = true;
}
}
extern "C" void NoxMitadFot(uint8_t* base)
{
    if (kMitadDist <= 0.0f) return;
    g_miFot++;
    g_miReloj += MiLeeF(base, kTimerSeg);
    if (g_miFot % 600 == 0)
    {
        std::fprintf(stderr, "[mitad] dist=%.0f mide=%d cerca=%.1f lejos=%.1f saltados=%.1f fuera de la vista=%.1f (por fot)\n",
                     kMitadDist, kMitadMide, g_miCerca / 600.0, g_miLejos / 600.0, g_miSalta / 600.0, g_miFuera / 600.0);
        g_miCerca = g_miLejos = g_miSalta = g_miFuera = 0;
    }
}
// <0: saltar este Process. Si toca con tiempo multiplicado, lo cambia y NoxMitadDespues lo deja como estaba.
extern "C" int NoxMitadAntes(uint32_t actor, uint32_t esActor, uint32_t jugador, double dist, uint8_t* base)
{
    g_miCambiado = false;
    if (kMitadDist <= 0.0f || !esActor || actor == jugador) return 0;
    if (kMitadLog)
    {
        MitadVel& v = g_miV[(actor >> 4) & 1023];
        const float vx = MiLeeF(base, actor + 44), vy = MiLeeF(base, actor + 48);
        const float desde = kMitadLog == 2 ? kVistaCerca : kMitadDist;   // =2: todos los que pueden saltarse
        if (v.actor != actor || dist <= desde) { v.actor = dist <= desde ? 0u : actor; v.x = vx; v.y = vy; v.t = g_miReloj; }
        else if (g_miReloj - v.t >= 1.0f)
        {
            const float dt = g_miReloj - v.t;
            std::fprintf(stderr, "[mitadv] id=%08X vel=%.1f dist=%.0f dt=%.3f seg=%.4f fuera=%d\n", MiLee32(base, actor + 12),
                         std::sqrt((vx - v.x) * (vx - v.x) + (vy - v.y) * (vy - v.y)) / dt, dist, dt, MiLeeF(base, kTimerSeg), (int)MiFueraDeVista(base, actor));
            v.x = vx; v.y = vy; v.t = g_miReloj;
        }
    }
    MitadEnt* e = MiBusca(actor, true);
    e->fot = g_miFot;
    if (dist <= g_miDist) g_miCerca++; else g_miLejos++;   // 30EW
    if (e->decFot != g_miFot) return 0;   // no paso por NoxMitadAnim en este fotograma: normal
    if (e->dec < 0)
    {
        g_miSalta++;
        return -1;
    }
    if (e->dec > 1) MiDobla(base, e->seg);
    return 0;
}
// antes de UpdateAnimation de cada personaje (sub_822130A8). <0: saltar la animacion (y luego su Process).
extern "C" int NoxMitadAnim(uint32_t actor, uint8_t* base)
{
    g_miCambiado = false;
    if (kMitadDist <= 0.0f || kMitadMide == 1 || actor == MiLee32(base, kJugador)) return 0;
    MitadEnt* e = MiBusca(actor, false);
    if (!e) return 0;
    const float debe = e->debe; e->debe = 0.0f;
    if (e->fot != g_miFot) return 0;       // el juego no lo proceso en el fotograma anterior: no tocarlo
    const uint32_t sig = g_miFot + 1;      // UpdateHighList de este fotograma viene despues
    e->decFot = sig; e->dec = 1;
    const float dt = MiLeeF(base, kTimerSeg);
    const uint32_t j = MiLee32(base, kJugador);
    bool salta = false;
    if (j && dt <= 0.05f)
    {
        const float dx = MiLeeF(base, actor + 44) - MiLeeF(base, j + 44), dy = MiLeeF(base, actor + 48) - MiLeeF(base, j + 48),
                    dz = MiLeeF(base, actor + 52) - MiLeeF(base, j + 52), d2 = dx * dx + dy * dy + dz * dz;
        const bool lejos = d2 > g_miDist * g_miDist;   // 30EW
        if (kMitadVista > 0.0f && g_miVista && d2 > kVistaCerca * kVistaCerca && MiFueraDeVista(base, actor))
        {
            const float cada = kMitadVista * (lejos ? 2.0f : 1.0f) * (0.85f + 0.3f * (float)((actor * 2654435761u) >> 24) / 255.0f);
            salta = debe + dt < cada - 0.3f * dt; g_miFuera++;
        }
        else salta = lejos && debe == 0.0f && !(((actor >> 5) ^ sig) & 1);
    }
    if (!salta) { if (debe > 0.0f) { e->dec = 2; e->seg = debe + dt; MiDobla(base, e->seg); } return 0; }
    e->dec = -1; e->debe = debe + dt;
    return -1;
}
extern "C" void NoxMitadDespues(uint8_t* base)
{
    if (g_miCambiado) { MiPon32(base, kTimerSeg, g_miGuardado); g_miCambiado = false; }
}
// 30BG: sub_82112350(cabeza r3) = ordenar por direccion la lista de huecos libres de un monton de bloques pequenos (nodo: +0 anterior,
// +4 siguiente); devuelve la cabeza nueva. Lo llama sub_82112238 para los 129 montones cada vez que se cambia de zona andando: es una
// mezcla de listas enlazadas, log2(n) pasadas saltando por toda la memoria, y causaba los tirones de 150-300 ms jugando (README 30BG).
// Las direcciones son todas distintas, asi que el resultado es unico: aqui se recorre la lista una vez, se ordena en un vector aparte y
// se escriben los enlaces en orden. Va dentro del mismo cerrojo que el original (lo coge sub_8215A198).
// OBLIVION_LISTAS=0 lo quita; OBLIVION_LISTAS=2 (prueba) ejecuta el original y compara; linea [listas].
namespace
{
std::vector<uint32_t> g_liA, g_liB; std::mutex g_liMu;
// ordena v de menor a mayor (tmp: sitio para trabajar): por cifras de 11 bits si es larga
void OrdenaDir(std::vector<uint32_t>& v, std::vector<uint32_t>& tmp)
{
    const size_t n = v.size();
    if (n < 2048) { std::sort(v.begin(), v.end()); return; }
    tmp.resize(n); static uint32_t h[3][2048]; std::memset(h, 0, sizeof h);
    for (uint32_t x : v) { h[0][x & 2047]++; h[1][(x >> 11) & 2047]++; h[2][x >> 22]++; }
    uint32_t* s = v.data(); uint32_t* d = tmp.data(); bool enTmp = false;
    for (int p = 0; p < 3; p++)
    {
        const int sh = 11 * p; uint32_t* c = h[p];
        if (c[(s[0] >> sh) & 2047] == n) continue;      // todas con la misma cifra
        uint32_t t = 0; for (int i = 0; i < 2048; i++) { const uint32_t k = c[i]; c[i] = t; t += k; }
        for (size_t i = 0; i < n; i++) d[c[(s[i] >> sh) & 2047]++] = s[i];
        std::swap(s, d); enTmp = !enTmp;
    }
    if (enTmp) v.swap(tmp);
}
}
extern "C" PPC_FUNC(__imp__sub_82112350);
PPC_FUNC(sub_82112350)
{
    static const int modo = [] { const char* e = std::getenv("OBLIVION_LISTAS"); return e ? std::atoi(e) : 1; }();
    const uint32_t cab = ctx.r3.u32;
    if (!modo || !kAtajos || !cab) { __imp__sub_82112350(ctx, base); return; }
    std::lock_guard<std::mutex> lk(g_liMu);
    const auto t0 = std::chrono::steady_clock::now();
    auto lee = [base](uint32_t a) { uint32_t v; std::memcpy(&v, base + a, 4); return __builtin_bswap32(v); };
    auto pon = [base](uint32_t a, uint32_t v) { v = __builtin_bswap32(v); std::memcpy(base + a, &v, 4); };
    std::vector<uint32_t>& v = g_liA; v.clear(); bool yaOrdenada = true; uint32_t ant = 0;
    constexpr size_t kMax = 8u << 20;
    for (uint32_t p = cab; p && v.size() < kMax; p = lee(p + 4)) { yaOrdenada &= p > ant && lee(p) == ant; v.push_back(p); ant = p; }
    if (v.size() >= kMax) { __imp__sub_82112350(ctx, base); return; }      // lista rota (en bucle): lo que haga el original
    if (!yaOrdenada) OrdenaDir(v, g_liB);
    static long nL = 0, nN = 0, nYa = 0, nMal = 0, nMax = 0; static double ms = 0, msOrig = 0;
    if (modo == 2)
    {
        const auto t1 = std::chrono::steady_clock::now(); ms += std::chrono::duration<double, std::milli>(t1 - t0).count();
        __imp__sub_82112350(ctx, base);
        msOrig += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
        size_t i = 0; uint32_t pr = 0; bool mal = ctx.r3.u32 != v[0];
        for (uint32_t p = ctx.r3.u32; p && i < v.size() + 1; p = lee(p + 4), i++) { mal |= i >= v.size() || v[i] != p || lee(p) != pr; pr = p; }
        if (mal || i != v.size()) { if (nMal++ < 10) std::fprintf(stderr, "[listas] DISTINTA: %zu huecos, cabeza nativa %08X original %08X\n", v.size(), v[0], ctx.r3.u32); }
    }
    else
    {
        if (!yaOrdenada) for (size_t i = 0, n = v.size(); i < n; i++) { pon(v[i], i ? v[i - 1] : 0); pon(v[i] + 4, i + 1 < n ? v[i + 1] : 0); }
        ctx.r3.u64 = v[0];
    }
    nL++; nN += (long)v.size(); nYa += yaOrdenada; nMax = std::max(nMax, (long)v.size()); if (modo != 2) ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    static int nGr = 0;
    if (nL == 1 || nL % (modo == 2 ? 10 : 100) == 0 || (v.size() > 20000 && nGr++ < 60)) std::fprintf(stderr, "[listas] %ld listas de huecos ordenadas (%ld ya lo estaban), %ld huecos, la mayor %ld; %.1f ms en total (prueba: original %.1f ms); %ld distintas del original\n", nL, nYa, nN, nMax, ms, msOrig, nMal);
}
// 30AJ (diagnostico, PC): OBLIVION_IDLEDIAG=1 cuenta quien llama a sub_8255D6D8 (esperar a que la GPU acabe todo; tipo 14, 2,5 % del
// hilo del juego en la consola) por pila del anfitrion, cada 10 s.
#ifndef __SWITCH__
#include <execinfo.h>
#endif
extern "C" PPC_FUNC(__imp__sub_8255D6D8);
PPC_FUNC(sub_8255D6D8)
{
#ifndef __SWITCH__
    static const bool diag = std::getenv("OBLIVION_IDLEDIAG") != nullptr;
    if (diag)
    {
        static std::mutex mu; static std::map<std::vector<void*>, long> m; static auto t0 = std::chrono::steady_clock::now();
        void* bt[7]; int n = backtrace(bt, 7);
        std::lock_guard<std::mutex> g(mu); m[std::vector<void*>(bt + 1, bt + n)]++;
        if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(10))
        {
            t0 = std::chrono::steady_clock::now();
            for (auto& [k, v] : m)
            {
                std::fprintf(stderr, "[idlediag] %ld llamadas:", v);
                char** sy = backtrace_symbols(k.data(), (int)k.size());
                for (size_t i = 0; i < k.size(); i++) { const char* q = std::strchr(sy[i], '('); std::fprintf(stderr, " %.40s", q ? q + 1 : sy[i]); }
                std::fprintf(stderr, "\n"); std::free(sy);
            }
            m.clear();
        }
    }
#endif
    __imp__sub_8255D6D8(ctx, base);
}
