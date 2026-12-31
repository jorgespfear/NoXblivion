// Nucleo deko3d: ver dk_core.h. En PC no compila nada.
#ifdef __SWITCH__
#include "dk_core.h"
#include <switch.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <deque>
#include <algorithm>
#include <map>
#include <utility>
#include <vector>
#include <vector>

bool SwCanAlloc(size_t); void SwHeapLog(const char*, size_t);   // switch_platform.cpp (29GN)
size_t SwHeapFreeBytes();   // switch_platform.cpp (29ID)
extern void (*g_lowMemEvict)(size_t, uint32_t);               // gpu_soft.cpp (29GN)
#include "fps_digits.h"
namespace dkgl { void MarkFbDirty(); }
namespace dkc
{
void FreeImgNow(const ImgMem& m);   // 29IE (mas abajo)
static bool g_noReclaim = false;
double g_inflight = 0, g_pendEma = 1.0; uint64_t g_subAtWin = 0; double g_msPres = 0, g_msAcq = 0, g_msFenceRing = 0, g_msFenceOther = 0, g_msRead = 0, g_msCola = 0; int g_waitFrames = 0;   // 29EG: medidas de esperas
uint64_t g_nBarreras = 0, g_nBarDibujo = 0, g_nSubidas = 0, g_nBarK[8] = {};
namespace
{
dk::Device g_dev; dk::Queue g_queue; dk::CmdBuf g_cmd; dk::Swapchain g_swap;
bool g_ok = false, g_tried = false;

// ---- envios con vallas: cada envio termina con una DkFence; un anillo de kFences vallas y el numero de envio ----
constexpr uint32_t kFences = 64;
dk::Fence g_fence[kFences]; uint64_t g_subNo = 0;   // envio en grabacion = g_subNo (los anteriores ya enviados)
uint64_t g_done = 0;                                  // envios < g_done terminados seguro

// ---- memoria de ordenes: trozos de 512 KB que se dan al buffer de ordenes cuando se le acaba. Dentro de esa llamada NO se puede
// esperar ni enviar (deko3d esta a mitad de una orden): se reutiliza un trozo que la GPU ya termino o se crea uno nuevo ----
constexpr uint32_t kCmdChunk = 512u << 10;
// 29DY: el trozo actual se sigue llenando durante VARIOS envios: su marca es siempre el envio en grabacion (se renueva en cada
// Submit). Antes guardaba solo el primero; al terminar ese, el trozo se reutilizaba con la GPU aun leyendo ordenes de los
// siguientes -> ordenes basura ("GPU method error", cola en error y cuelgue al presentar).
struct CmdChunk { dk::MemBlock blk; uint64_t sub; };
std::vector<CmdChunk> g_cmdChunks; int g_curChunk = -1;

// ---- memoria transitoria: anillo de 64 MB en trozos de 1 MB, cada trozo apunta el envio que lo usa ----
constexpr uint32_t kTrSeg = 1u << 20, kTrSegs = 64;
dk::MemBlock g_tr; uint64_t g_trSegSub[kTrSegs]; uint32_t g_trSeg = 0, g_trOff = 0; bool g_trStarted = false;

std::deque<std::pair<uint64_t, dk::MemBlock>> g_destroy;
std::deque<std::pair<uint64_t, ImgMem>> g_freeImg;   // 29IE

// ---- 29ED: tiempo de la GPU por fotograma (marca de tiempo al empezar y al acabar cada fotograma; DkCounter_Timestamp = ns) ----
constexpr uint32_t kTsFrames = 16;
dk::MemBlock g_tsMem; uint64_t g_tsFrame = 0, g_tsRead = 0; uint64_t g_tsSub[kTsFrames];
double g_tsSum = 0, g_tsMax = 0, g_tsWait = 0, g_tsGap = 0, g_busyEma = -1; uint64_t g_tsPrevEnd = 0; bool g_tsSplit[kTsFrames];
uint64_t g_frSub[8], g_frN = 0;   // 29GW: ultimo envio con los dibujos de cada fotograma (el de la pantalla va aparte)
uint32_t g_tsN = 0;
double g_tsUlt[3]; uint64_t g_tsUltN = 0;   // 30GR: los 3 ultimos tiempos de GPU (para el salto de la resolucion dinamica)
DkGpuAddr TsAddr(uint64_t f, int end) { return g_tsMem.getGpuAddr() + (f % kTsFrames) * 64 + end * 16; }
const volatile uint64_t* TsCpu(uint64_t f, int end) { return (const volatile uint64_t*)((uint8_t*)g_tsMem.getCpuAddr() + (f % kTsFrames) * 64 + end * 16); }
// 30AK: OBLIVION_DKPASADAS=1 -> tiempo de la GPU por pasada (cada cambio de destino de dibujo pone una marca de tiempo). Cada 120
// fotogramas: "[pasadas]" con los destinos que mas GPU gastan (ancho x alto, c = color, p = profundidad) en ms por fotograma.
constexpr uint32_t kPm = 96;
dk::MemBlock g_pmMem; uint32_t g_pmN[kTsFrames]; uint32_t g_pmKey[kTsFrames][kPm]; uint32_t g_pmFrames = 0;
std::map<uint32_t, std::pair<double, long>> g_pmAcc;
// 30AM: OBLIVION_DKPASADAS=2 -> una marca tras CADA dibujo, copia y borrado. El tiempo entre dos marcas seguidas se apunta a la segunda
// y se agrupa por pareja de shaders (vertices/pixeles) y por pasada (numero de orden en el fotograma). Cada 60 fotogramas: "[dibujos]"
// y "[orden]". Se vacia al cambiar la escala, para comparar resoluciones.
constexpr uint32_t kDm = 2048;
struct DmE { uint32_t kind, vs, ps, count, pass; };
dk::MemBlock g_dmMem; uint32_t g_dmN[kTsFrames]; std::vector<DmE> g_dmE; uint32_t g_dmFrames = 0, g_dmPass = 0; int g_dmLast = -1, g_dmEscF[kTsFrames];
struct DmA { double ms = 0; long n = 0, idx = 0; };
std::map<uint64_t, DmA> g_dmAcc, g_dmKind; std::map<uint32_t, DmA> g_dmPAcc; uint32_t g_dmPDim[256];
static void DmReap(uint32_t f, uint64_t b, uint64_t e)
{
    auto ms_ = [](uint64_t d) { return (double)d * 625.0 / 384.0 / 1e6; };
    if (g_dmEscF[f] != g_dmLast) { g_dmLast = g_dmEscF[f]; g_dmAcc.clear(); g_dmKind.clear(); g_dmPAcc.clear(); g_dmFrames = 0; }
    const volatile uint64_t* t = (const volatile uint64_t*)g_dmMem.getCpuAddr(); uint64_t prev = b;
    for (uint32_t i = 0; i < std::min(g_dmN[f], kDm); i++)
    {
        const uint64_t x = t[(f * kDm + i) * 2 + 1]; if (x < prev || x > e) continue;
        const DmE& d = g_dmE[f * kDm + i]; const double m = ms_(x - prev); prev = x;
        auto add = [&](DmA& a) { a.ms += m; a.n++; a.idx += d.count; };
        add(g_dmKind[d.kind]); add(g_dmPAcc[d.pass]); if (d.kind == 0) add(g_dmAcc[((uint64_t)d.vs << 32) | d.ps]);
    }
    if (++g_dmFrames < 60) return;
    const double F = g_dmFrames; std::string s; char l[128];
    std::snprintf(l, sizeof l, "[dibujos] escala %d %%:", g_dmLast); s = l;
    for (auto& k : g_dmKind) { std::snprintf(l, sizeof l, " %s %.2f ms (x%.0f)", k.first == 0 ? "dibujos" : k.first == 1 ? "copias" : "borrados", k.second.ms / F, k.second.n / F); s += l; }
    std::vector<std::pair<uint64_t, DmA>> v(g_dmAcc.begin(), g_dmAcc.end()); std::sort(v.begin(), v.end(), [](auto& x, auto& y) { return x.second.ms > y.second.ms; });
    for (size_t i = 0; i < v.size() && i < 24; i++)
    {   std::snprintf(l, sizeof l, "\n[dibujos]   vs %08X ps %08X: %.2f ms, %.1f dibujos, %.1f mil triangulos", (uint32_t)(v[i].first >> 32), (uint32_t)v[i].first, v[i].second.ms / F, v[i].second.n / F, v[i].second.idx / 3000.0 / F); s += l; }
    s += "\n[orden]"; for (auto& p : g_dmPAcc) { std::snprintf(l, sizeof l, " %u:%ux%u %.2f ms/%.0f;", p.first, g_dmPDim[p.first & 255] >> 16, g_dmPDim[p.first & 255] & 0xFFFF, p.second.ms / F, p.second.n / F); s += l; }
    s += "\n"; std::fputs(s.c_str(), stderr);
    g_dmAcc.clear(); g_dmKind.clear(); g_dmPAcc.clear(); g_dmFrames = 0;
}

// ---- pantalla ----
constexpr int kFbN = 4;   // 29GW: 4 imagenes (1 en pantalla, 2 en cola y 1 dibujandose)
int g_fbCount = kFbN;   // 29EG: 3 imagenes en el swapchain (con 2 la presentacion bloqueaba ~17 % del hilo de la GPU)
dk::MemBlock g_fbMem[kFbN]; dk::Image g_fb[kFbN]; int g_acq = -1;
// fotogramas desde memoria (sin el motor de dibujo)
dk::MemBlock g_upMem; dk::Image g_upImg; uint32_t g_upW = 0, g_upH = 0;

void TsReap();
void Reap()
{
    while (g_done < g_subNo && dkFenceWait(&g_fence[g_done % kFences], 0) == DkResult_Success) g_done++;
    TsReap();
    while (!g_destroy.empty() && g_destroy.front().first < g_done) { g_destroy.front().second.destroy(); g_destroy.pop_front(); }
    while (!g_freeImg.empty() && g_freeImg.front().first < g_done) { FreeImgNow(g_freeImg.front().second); g_freeImg.pop_front(); }
}
void TsReap()
{
    if (!g_tsMem) return;
    while (g_tsRead < g_tsFrame && g_tsSub[g_tsRead % kTsFrames] < g_done)
    {
        uint64_t b = TsCpu(g_tsRead, 0)[1], e = TsCpu(g_tsRead, 1)[1];
        if (e > b)
        {   // 29EL: el contador de la GPU de la Switch no va en ns (x625/384, como NVN)
            auto ms_ = [](uint64_t d) { return (double)d * 625.0 / 384.0 / 1e6; };
            double wait = 0;   // 29GW: lo que espera la GPU a que la pantalla suelte una imagen no es trabajo suyo
            if (g_tsSplit[g_tsRead % kTsFrames])
            {
                const uint64_t ae = TsCpu(g_tsRead, 2)[1], bs = TsCpu(g_tsRead, 3)[1];
                if (ae >= b && bs >= ae && e >= bs) wait = ms_(bs - ae);
            }
            if (g_dmMem) DmReap(g_tsRead % kTsFrames, b, e);
            if (g_pmMem)
            {
                const uint32_t f = g_tsRead % kTsFrames, n = std::min(g_pmN[f], kPm); uint64_t prev = b; uint32_t pk = 0;   // 0 = antes del primer destino
                const volatile uint64_t* pm = (const volatile uint64_t*)g_pmMem.getCpuAddr();
                for (uint32_t i = 0; i <= n; i++)
                {
                    const uint64_t t = i < n ? pm[(f * kPm + i) * 2 + 1] : e;
                    if (t >= prev && t <= e) { auto& a = g_pmAcc[pk]; a.first += ms_(t - prev); a.second++; prev = t; }
                    if (i < n) pk = g_pmKey[f][i];
                }
                if (++g_pmFrames >= 120)
                {
                    std::vector<std::pair<uint32_t, std::pair<double, long>>> v(g_pmAcc.begin(), g_pmAcc.end());
                    std::sort(v.begin(), v.end(), [](auto& x, auto& y) { return x.second.first > y.second.first; });
                    char line[1000]; int k = std::snprintf(line, sizeof line, "[pasadas] GPU por fotograma (%u):", g_pmFrames);
                    for (size_t i = 0; i < v.size() && i < 10 && k < (int)sizeof line - 80; i++)
                    {
                        const uint32_t key = v[i].first;
                        if (!key) k += std::snprintf(line + k, sizeof line - k, " inicio %.2f ms;", v[i].second.first / g_pmFrames);
                        else k += std::snprintf(line + k, sizeof line - k, " %ux%u%s%s %.2f ms (x%.1f);", key >> 17, (key >> 2) & 0x7FFF, key & 1 ? " c" : "", key & 2 ? " p" : "",
                                                v[i].second.first / g_pmFrames, (double)v[i].second.second / g_pmFrames);
                    }
                    std::fprintf(stderr, "%s\n", line); g_pmAcc.clear(); g_pmFrames = 0;
                }
            }
            const double ms = ms_(e - b) - wait;
            g_tsUlt[g_tsUltN++ % 3] = ms;
            g_tsSum += ms; g_tsMax = std::max(g_tsMax, ms); g_tsWait += wait; g_tsN++;
            if (g_tsPrevEnd && b >= g_tsPrevEnd && e > g_tsPrevEnd)
            {   // parte del tiempo en la que la GPU trabaja (media movil): la usa la resolucion dinamica
                g_tsGap += ms_(b - g_tsPrevEnd);
                const double busy = ms / ms_(e - g_tsPrevEnd);
                g_busyEma = g_busyEma < 0 ? busy : 0.85 * g_busyEma + 0.15 * busy;
            }
            g_tsPrevEnd = e;
        }
        else g_tsPrevEnd = 0;
        g_tsRead++;
        if (g_tsN >= 120) { std::fprintf(stderr, "[deko3d] GPU por fotograma (ultimos %u): %.1f ms de media, %.1f ms el peor; esperando a la pantalla %.1f ms, parada entre fotogramas %.1f ms\n", g_tsN, g_tsSum / g_tsN, g_tsMax, g_tsWait / g_tsN, g_tsGap / g_tsN); g_tsSum = g_tsMax = g_tsWait = g_tsGap = 0; g_tsN = 0; }
    }
}
void CmdMemCallback(void*, DkCmdBuf cmd, size_t minReq)
{
    if (minReq > kCmdChunk) { std::fprintf(stderr, "[deko3d] FALLO: orden de %zu bytes\n", minReq); std::abort(); }
    while (g_done < g_subNo && dkFenceWait(&g_fence[g_done % kFences], 0) == DkResult_Success) g_done++;   // (sin esperar)
    if (g_curChunk >= 0) g_cmdChunks[g_curChunk].sub = g_subNo;   // el lleno tiene ordenes del envio en grabacion
    for (size_t i = 0; i < g_cmdChunks.size(); i++)
    {
        CmdChunk& c = g_cmdChunks[i];
        if ((int)i != g_curChunk && c.sub < g_done) { c.sub = g_subNo; g_curChunk = (int)i; dkCmdBufAddMemory(cmd, c.blk, 0, kCmdChunk); return; }
    }
    const bool nr = g_noReclaim; g_noReclaim = true;
    CmdChunk c{MakeBlock(kCmdChunk, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached), g_subNo};
    g_noReclaim = nr;
    if (!c.blk) { std::fprintf(stderr, "[deko3d] FALLO: sin memoria para ordenes\n"); std::abort(); }
    g_cmdChunks.push_back(c); g_curChunk = (int)g_cmdChunks.size() - 1;
    if ((g_cmdChunks.size() % 16) == 0) std::fprintf(stderr, "[deko3d] memoria de ordenes: %zu trozos de 512 KB\n", g_cmdChunks.size());
    dkCmdBufAddMemory(cmd, c.blk, 0, kCmdChunk);
}
}  // namespace

double GpuBusyEma() { return g_busyEma; }   // 29GW: parte del tiempo en la que la GPU trabaja (-1: no se sabe)
double GpuMsRecent()   // 30GR: mediana de los 3 ultimos (un pico suelto no cuenta); -1: no se sabe
{
    if (g_tsUltN < 3) return -1;
    const double a = g_tsUlt[0], b = g_tsUlt[1], c = g_tsUlt[2];
    return std::max(std::min(a, b), std::min(std::max(a, b), c));
}
double PendingEma() { return g_pendEma; }   // 29EN: envios que la GPU lleva por detras al presentar (media movil)
bool Enabled() { static const bool on = [] { const char* e = std::getenv("OBLIVION_RENDER"); return e && !std::strcmp(e, "deko3d"); }(); return on; }
dk::Device Dev() { return g_dev; }
dk::CmdBuf Cmd() { return g_cmd; }
uint64_t SubNo() { return g_subNo; }
bool SubDone(uint64_t n) { Reap(); return n < g_done; }

}
void LogSync(const char*);
namespace dkc {
static int g_trz = 0;
void LogSync(const char*);
#define DKTRAZA(...) do { if (g_trz < 300 && std::getenv("OBLIVION_DKTRAZA")) { g_trz++; char tb_[200]; std::snprintf(tb_, sizeof tb_, __VA_ARGS__); ::LogSync(tb_); } } while (0)
}  // namespace dkc
void GpuCopyDrain();   // gpu_soft.cpp (29HS): las copias de vertices del hilo ayudante, antes de que la GPU lea el anillo
namespace dkc {
uint64_t Submit()
{
    ::GpuCopyDrain();
    uint64_t n = g_subNo;
    DKTRAZA("[deko3d] envio %llu\n", (unsigned long long)n);
    if (g_subNo - g_done >= kFences - 1) WaitSub(g_subNo - (kFences - 2));   // no reutilizar una valla en vuelo
    g_cmd.signalFence(g_fence[n % kFences], true);
    g_queue.submitCommands(g_cmd.finishList());
    g_queue.flush();
    g_subNo++;
    // 29EJ: lo primero de cada envio: invalidar la L2 y las caches de texturas, shaders y descriptores (la CPU escribio datos, codigo
    // y descriptores mientras se grababa). Antes lo hacia dkgl en el primer dibujo, despues de las subidas y copias del principio.
    g_cmd.barrier(DkBarrier_None, DkInvalidateFlags_L2Cache | DkInvalidateFlags_Image | DkInvalidateFlags_Shader | DkInvalidateFlags_Descriptors);
    if (g_curChunk >= 0) g_cmdChunks[g_curChunk].sub = g_subNo;   // lo que quede del trozo actual lo usara el envio siguiente
    Reap();
    return n;
}

bool WaitSub(uint64_t n, int64_t timeoutNs)
{
    if (n < g_done) return true;
    if (n >= g_subNo) Submit();
    DKTRAZA("[deko3d] esperando el envio %llu (tiempo %lld)\n", (unsigned long long)n, (long long)timeoutNs);
    DkResult r = dkFenceWait(&g_fence[n % kFences], timeoutNs);
    DKTRAZA("[deko3d] espera del envio %llu: %d\n", (unsigned long long)n, (int)r);
    if (r != DkResult_Success) return false;
    Reap();
    if (g_done <= n) g_done = n + 1;
    return true;
}

bool Transient(uint32_t size, uint32_t align, uint8_t*& cpu, DkGpuAddr& gpu)
{
    if (size > kTrSeg) return false;
    uint32_t o = (g_trOff + align - 1) & ~(align - 1);
    if (!g_trStarted || o + size > kTrSeg)
    {   // trozo siguiente: si lo uso un envio que aun no ha terminado, se espera
        if (g_trStarted) g_trSeg = (g_trSeg + 1) % kTrSegs;
        g_trStarted = true;
        if (g_trSegSub[g_trSeg] != ~0ull) WaitSub(g_trSegSub[g_trSeg]);
        o = 0;
    }
    g_trSegSub[g_trSeg] = g_subNo;
    cpu = (uint8_t*)g_tr.getCpuAddr() + g_trSeg * kTrSeg + o;
    gpu = g_tr.getGpuAddr() + g_trSeg * kTrSeg + o;
    g_trOff = o + size;
    return true;
}

// 29GN: si no hay sitio, primero se libera lo que la GPU ya no usa, luego texturas viejas, y se reintenta (antes deko3d cortaba el
// programa: 2359-0003 al cargar una zona). Desde CmdMemCallback no se puede enviar nada: alli no se libera.
// 29ID: la prueba de SwCanAlloc pide y suelta un trozo del tamano del bloque: con el monticulo troceado tras un rato de juego cada
// peticion grande recorre muchos huecos, y se hacia dos veces por textura (la prueba y la de verdad): la subida de una textura pasaba
// de 1,1 a 4,8 ms. Si sobra memoria (mas de 400 MB sueltos, mirado con mallinfo cada 64 MB pedidos), los bloques de hasta 4 MB no se
// prueban. OBLIVION_ROOMFAST=0 lo quita.
static bool MakeRoom(uint32_t size)
{
    if (g_noReclaim) return true;
    static const bool kFast = [] { const char* e = std::getenv("OBLIVION_ROOMFAST"); return !(e && std::atoi(e) == 0); }();
    static uint64_t credit = 0;
    if (kFast && size <= (4u << 20))
    {
        if (credit >= size) { credit -= size; return true; }
        if (::SwHeapFreeBytes() > (400u << 20)) { credit = (64u << 20) - size; return true; }
        credit = 0;
    }
    if (::SwCanAlloc(size)) return true;
    ::SwHeapLog("sin sitio para un bloque", size);
    g_noReclaim = true;
    bool ok = false;
    for (int k = 0; k < 4 && !ok; k++)
    {
        static const uint32_t age[4] = {0, 120, 20, 2};
        if (k && ::g_lowMemEvict) ::g_lowMemEvict(std::max<size_t>(96u << 20, 2 * (size_t)size), age[k]);
        WaitSub(Submit());
        ok = ::SwCanAlloc(size);
    }
    g_noReclaim = false;
    ::SwHeapLog(ok ? "sitio conseguido" : "SIGUE SIN SITIO", size);
    return ok;
}
double g_msRoom = 0, g_msBlk = 0; long g_nBlk = 0;   // 29ID: tiempo en MakeRoom y en crear el bloque (para [tiron gl])
dk::MemBlock MakeBlock(uint32_t size, uint32_t flags)
{
    size = (size + DK_MEMBLOCK_ALIGNMENT - 1) & ~(DK_MEMBLOCK_ALIGNMENT - 1);
    const auto t0 = std::chrono::steady_clock::now();
    if (!MakeRoom(size)) return dk::MemBlock{};
    const auto t1 = std::chrono::steady_clock::now();
    dk::MemBlock b = dk::MemBlockMaker{g_dev, size}.setFlags(flags).create();
    const auto t2 = std::chrono::steady_clock::now();
    g_msRoom += std::chrono::duration<double, std::milli>(t1 - t0).count(); g_msBlk += std::chrono::duration<double, std::milli>(t2 - t1).count(); g_nBlk++;
    return b;
}
void DestroyLater(dk::MemBlock b) { if (b) g_destroy.push_back({g_subNo, b}); }

// ---- 29IE: reparto de bloques de 16 MB para las imagenes pequenas ----
struct Slab { dk::MemBlock blk; std::vector<std::pair<uint32_t, uint32_t>> fr; uint32_t used = 0; };   // huecos (inicio, tamano) ordenados
constexpr uint32_t kSlab = 16u << 20, kPoolMax = 1u << 20, kGran = 4096;
std::vector<Slab*> g_slabs; long g_slabMade = 0, g_slabGone = 0;
static bool PoolOn() { static const bool on = [] { const char* e = std::getenv("OBLIVION_TEXPOOL"); return !(e && std::atoi(e) == 0); }(); return on; }
static bool Carve(Slab* s, uint32_t size, uint32_t align, uint32_t& off)
{
    for (size_t i = 0; i < s->fr.size(); i++)
    {
        const uint32_t a = s->fr[i].first, e = a + s->fr[i].second, o = (a + align - 1) & ~(align - 1);
        if (o + size > e) continue;
        s->fr.erase(s->fr.begin() + i);
        size_t k = i;
        if (o > a) { s->fr.insert(s->fr.begin() + k, {a, o - a}); k++; }
        if (e > o + size) s->fr.insert(s->fr.begin() + k, {o + size, e - (o + size)});
        s->used += size; off = o; return true;
    }
    return false;
}
ImgMem AllocImg(uint32_t size, uint32_t align)
{
    ImgMem m;
    align = std::max(align, kGran); size = (size + kGran - 1) & ~(kGran - 1);
    const uint32_t fl = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    if (PoolOn() && size <= kPoolMax && align <= (64u << 10))
    {
        for (Slab* s : g_slabs) if (kSlab - s->used >= size && Carve(s, size, align, m.off)) { m.blk = s->blk; m.size = size; m.slab = s; return m; }
        dk::MemBlock b = MakeBlock(kSlab, fl);
        if (b)
        {
            Slab* s = new Slab; s->blk = b; s->fr.push_back({0, kSlab}); g_slabs.push_back(s); g_slabMade++;
            if (Carve(s, size, align, m.off)) { m.blk = b; m.size = size; m.slab = s; return m; }
        }
    }
    m.blk = MakeBlock(size + (align > DK_MEMBLOCK_ALIGNMENT ? align : 0), fl); m.size = size; m.off = 0;
    return m;
}
void FreeImgNow(const ImgMem& m)
{
    if (!m.slab) { dk::MemBlock b = m.blk; if (b) b.destroy(); return; }
    Slab* s = m.slab; auto& fr = s->fr;
    auto it = std::lower_bound(fr.begin(), fr.end(), std::make_pair(m.off, 0u));
    it = fr.insert(it, {m.off, m.size});
    if (it + 1 != fr.end() && it->first + it->second == (it + 1)->first) { it->second += (it + 1)->second; fr.erase(it + 1); }
    if (it != fr.begin() && (it - 1)->first + (it - 1)->second == it->first) { (it - 1)->second += it->second; fr.erase(it); }
    s->used -= m.size;
    if (s->used == 0)
    {   // vacio: se devuelve al sistema si ya hay otro vacio de reserva
        int empty = 0; for (Slab* o : g_slabs) if (o->used == 0) empty++;
        if (empty > 1) { s->blk.destroy(); g_slabs.erase(std::find(g_slabs.begin(), g_slabs.end(), s)); delete s; g_slabGone++; }
    }
}
void FreeLater(ImgMem& m) { if (m) g_freeImg.push_back({g_subNo, m}); m = ImgMem{}; }
long SlabCount() { return (long)g_slabs.size(); }
}   // namespace dkc
namespace dkc { long SlabCount(); }
double DkBlockMs(int k) { return k == 0 ? dkc::g_msRoom : k == 1 ? dkc::g_msBlk : k == 2 ? (double)dkc::g_nBlk : (double)dkc::SlabCount(); }   // 29ID (para [tiron gl])
namespace dkc {

// 29GW: antes de pedir la imagen de pantalla se envia lo dibujado. deko3d hace que la GPU espere a que la pantalla suelte la imagen
// ANTES de lo que se envie despues; con todo el fotograma en un solo envio, la GPU se quedaba parada hasta el refresco y solo entonces
// empezaba a dibujar. Ahora solo espera la copia final.
bool g_dmOn = false; int g_dmEscala = 100; uint32_t g_dmVs = 0, g_dmPs = 0;
void DrawMark(uint32_t kind, uint32_t count)
{
    const uint32_t f = g_tsFrame % kTsFrames; uint32_t& n = g_dmN[f]; if (!g_dmMem || n >= kDm) return;
    g_dmE[f * kDm + n] = {kind, g_dmVs, g_dmPs, count, g_dmPass};
    g_cmd.reportCounter(DkCounter_Timestamp, g_dmMem.getGpuAddr() + (uint64_t)(f * kDm + n) * 16); n++;
}
void PassMark(uint32_t w, uint32_t h, bool color, bool depth)
{
    if (g_dmMem) { g_dmPass++; g_dmPDim[g_dmPass & 255] = (w << 16) | (h & 0xFFFF); }
    if (!g_pmMem) return;
    const uint32_t f = g_tsFrame % kTsFrames; uint32_t& n = g_pmN[f];
    if (n >= kPm) return;
    g_pmKey[f][n] = ((w & 0x7FFF) << 17) | ((h & 0x7FFF) << 2) | (depth ? 2u : 0u) | (color ? 1u : 0u);
    g_cmd.reportCounter(DkCounter_Timestamp, g_pmMem.getGpuAddr() + (uint64_t)(f * kPm + n) * 16);
    n++;
}
void SubmitBeforeAcquire()
{
    if (g_acq >= 0) return;
    const bool ts = (bool)g_tsMem;
    if (ts) g_cmd.reportCounter(DkCounter_Timestamp, TsAddr(g_tsFrame, 2));
    g_frSub[g_frN++ % 8] = Submit();
    g_tsSplit[g_tsFrame % kTsFrames] = ts;
    dk::Image* img; AcquireFb(img);
    if (ts) g_cmd.reportCounter(DkCounter_Timestamp, TsAddr(g_tsFrame, 3));
}
int AcquireFb(dk::Image*& img)
{
    if (g_acq < 0) { DKTRAZA("[deko3d] pidiendo imagen de pantalla\n"); auto t0 = std::chrono::steady_clock::now(); g_acq = g_queue.acquireImage(g_swap); g_msAcq += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); DKTRAZA("[deko3d] imagen de pantalla %d\n", g_acq); }
    img = &g_fb[g_acq];
    return g_acq;
}
uint32_t g_outW = 1280, g_outH = 720;   // 30AW
// 29GV: contador de fps (ventana de configuracion, OBLIVION_CONTADOR=1): media del ultimo medio segundo, arriba a la izquierda
static void FpsOverlay()
{
    static const bool on = [] { const char* e = std::getenv("OBLIVION_CONTADOR"); return e && std::atoi(e) != 0; }();
    if (!on) return;
    static auto t0 = std::chrono::steady_clock::now(); static int frames = 0, shown = 0;
    frames++;
    const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (dt >= 0.5) { shown = (int)(frames / dt + 0.5); frames = 0; t0 = std::chrono::steady_clock::now(); }
    g_cmd.barrier(DkBarrier_Full, DkInvalidateFlags_Image);
    dk::ImageView v{g_fb[g_acq]}; g_cmd.bindRenderTargets(&v);
    // la pantalla va como en OpenGL (fila 0 abajo)
    const int q = (int)g_outH;   // 30AW: medidas pensadas para 720 lineas
    auto rect = [&](int x, int y, int w, int h, float r, float g, float b) { w = (x + w) * q / 720 - x * q / 720; h = (y + h) * q / 720 - y * q / 720; x = x * q / 720; y = y * q / 720; g_cmd.setScissors(0, {DkScissor{(uint32_t)x, (uint32_t)((int)g_outH - y - h), (uint32_t)w, (uint32_t)h}}); g_cmd.clearColor(0, DkColorMask_RGBA, r, g, b, 1.0f); };
    rect(kFpsX, kFpsY, FpsBoxW(shown), FpsBoxH(), 0.03f, 0.03f, 0.03f);
    FpsDigits(shown, [&](int x, int y, int w, int h) { rect(x, y, w, h, 1.0f, 0.85f, 0.35f); });
    dkgl::MarkFbDirty();   // destino y recorte cambiados
}
void Present()
{
    if (g_acq < 0) return;
    if (g_tsMem && !g_tsSplit[g_tsFrame % kTsFrames]) g_frSub[g_frN++ % 8] = g_subNo;   // (sin envio aparte)
    FpsOverlay();
    if (g_tsMem) { g_cmd.reportCounter(DkCounter_Timestamp, TsAddr(g_tsFrame, 1)); g_tsSub[g_tsFrame % kTsFrames] = g_subNo; }
    Submit();
    DKTRAZA("[deko3d] presentando %d\n", g_acq);
    { auto t0 = std::chrono::steady_clock::now(); g_queue.presentImage(g_swap, g_acq); g_msPres += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); }
    g_acq = -1;
    Reap(); g_inflight += (double)(g_subNo - g_done); { int pf = 0; for (uint64_t k = g_frN > 8 ? g_frN - 8 : 0; k < g_frN; k++) if (g_frSub[k % 8] >= g_done) pf++;   // 29GW: en fotogramas, no en envios
      g_pendEma = 0.85 * g_pendEma + 0.15 * (double)pf; }
    {   // 29HA: como mucho N fotogramas en cola (OBLIVION_DKCOLA, 2 por defecto; 0 = sin limite). Con la GPU al limite se juntaban 3
        // (el anillo transitorio era el que paraba): ~1 fotograma mas de retardo entre el mando y la pantalla.
        static const int cola = [] { const char* e = std::getenv("OBLIVION_DKCOLA"); return e ? std::atoi(e) : 2; }();
        if (cola > 0 && g_frN > (uint64_t)cola)
        {
            const uint64_t n = g_frSub[(g_frN - 1 - cola) % 8];
            if (n >= g_done) { auto t0 = std::chrono::steady_clock::now(); WaitSub(n); g_msCola += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); }
        }
    }
    if (++g_waitFrames >= 120)
    {
        std::fprintf(stderr, "[deko3d] envios pendientes en la GPU al presentar: %.1f de media; envios por fotograma: %.1f\n", g_inflight / g_waitFrames, (double)(g_subNo - g_subAtWin) / g_waitFrames); g_inflight = 0; g_subAtWin = g_subNo;
        std::fprintf(stderr, "[deko3d] esperas por fotograma: presentar %.1f ms, pedir imagen %.1f ms, vallas del anillo %.1f ms, otras vallas %.1f ms, lecturas a la CPU %.1f ms, cola de fotogramas %.1f ms\n",
                     g_msPres / g_waitFrames, g_msAcq / g_waitFrames, g_msFenceRing / g_waitFrames, g_msFenceOther / g_waitFrames, g_msRead / g_waitFrames, g_msCola / g_waitFrames);
        std::fprintf(stderr, "[deko3d] por fotograma: %.1f barreras completas (%.1f de subidas de texturas), %.1f subidas de texturas\n", (double)g_nBarreras / g_waitFrames, (double)g_nBarDibujo / g_waitFrames, (double)g_nSubidas / g_waitFrames);
        {   const double w = g_waitFrames; std::fprintf(stderr, "[deko3d] barreras por origen: subir textura %.1f, cambio de destino %.1f, dibujo tras subida %.1f, mipmaps %.1f, blit %.1f, copia a textura %.1f, lectura %.1f\n",
                g_nBarK[1] / w, g_nBarK[2] / w, g_nBarK[3] / w, g_nBarK[4] / w, g_nBarK[5] / w, g_nBarK[6] / w, g_nBarK[7] / w); for (auto& x : g_nBarK) x = 0; }
        g_nBarreras = g_nBarDibujo = g_nSubidas = 0;
        g_msPres = g_msAcq = g_msFenceRing = g_msFenceOther = g_msRead = g_msCola = 0; g_waitFrames = 0;
    }
    if (g_tsMem)
    {   // (si la GPU va mas de kTsFrames fotogramas por detras, se descartan las medidas viejas)
        g_tsFrame++; g_tsSplit[g_tsFrame % kTsFrames] = false; g_pmN[g_tsFrame % kTsFrames] = 0;
        g_dmN[g_tsFrame % kTsFrames] = 0; g_dmEscF[g_tsFrame % kTsFrames] = g_dmEscala; g_dmPass = 0;
        if (g_tsFrame - g_tsRead >= kTsFrames) g_tsRead = g_tsFrame - kTsFrames + 1;
        g_cmd.reportCounter(DkCounter_Timestamp, TsAddr(g_tsFrame, 0));
    }
}

// 29DX: mensajes de deko3d (con libdeko3dd: usos incorrectos de la API y, si la GPU falla, el tipo de fallo y la direccion).
// Van directos al registro (sincrono): tras un error deko3d detiene el programa.
static void DebugCb(void*, const char* ctx, DkResult res, const char* msg)
{
    char b[600]; std::snprintf(b, sizeof b, "[deko3d] %s %s (%s): %s\n", res == DkResult_Success ? "aviso" : "ERROR", ctx ? ctx : "?", res == DkResult_Success ? "-" : std::to_string((int)res).c_str(), msg ? msg : "");
    ::LogSync(b);
    std::fputs(b, stderr);
}
// Imagenes de la pantalla (swapchain de la ventana de la Switch) de g_outW x g_outH
static bool MakeScreen()
{
    dk::ImageLayout fbl;
    dk::ImageLayoutMaker{g_dev}.setFlags(DkImageFlags_UsageRender | DkImageFlags_UsagePresent | DkImageFlags_Usage2DEngine | DkImageFlags_HwCompression)
        .setFormat(DkImageFormat_RGBA8_Unorm).setDimensions(g_outW, g_outH).initialize(fbl);
    DkImage const* fbs[kFbN];
    for (int i = 0; i < g_fbCount; i++)
    {
        g_fbMem[i] = MakeBlock((uint32_t)fbl.getSize() + fbl.getAlignment(), DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
        if (!g_fbMem[i]) { std::fprintf(stderr, "[deko3d] sin memoria para la pantalla\n"); return false; }
        g_fb[i].initialize(fbl, g_fbMem[i], 0); fbs[i] = &g_fb[i];
    }
    g_swap = dk::SwapchainMaker{g_dev, nwindowGetDefault(), fbs, (uint32_t)g_fbCount}.create();
    if (!g_swap) { std::fprintf(stderr, "[deko3d] no se pudo crear el swapchain\n"); return false; }
    {   // 29GU: sincronia vertical y limite de fps (ventana de configuracion). OBLIVION_DKVSYNC=0: intervalo 0 (sale siempre la ultima
        // imagen terminada). Con vsync y limite 30 o 20: una imagen nueva cada 2 o 3 refrescos exactos.
        const char* v = std::getenv("OBLIVION_DKVSYNC"); const char* f = std::getenv("OBLIVION_FPS");
        const int fps = f ? std::atoi(f) : 60, iv = v && !std::atoi(v) ? 0 : fps == 30 ? 2 : fps == 20 ? 3 : 1;
        g_swap.setSwapInterval((uint32_t)iv);
        std::fprintf(stderr, "[deko3d] sincronia vertical %s (intervalo %d), limite %d fps\n", iv ? "activada" : "desactivada", iv, fps);
    }
    return true;
}
bool Docked() { return appletGetOperationMode() == AppletOperationMode_Console; }
bool SetOutput(uint32_t w, uint32_t h)
{
    if (!g_ok || g_acq >= 0) return false;   // (imagen ya pedida: se intenta en el fotograma siguiente)
    if (w == g_outW && h == g_outH) return true;
    static uint32_t noCabe = 0; if (w == noCabe) return false;   // ya fallo una vez: no se reintenta en cada fotograma
    const uint32_t ow = g_outW, oh = g_outH;
    Submit(); g_queue.waitIdle();
    g_swap.destroy();
    for (int i = 0; i < g_fbCount; i++) if (g_fbMem[i]) { g_fbMem[i].destroy(); g_fbMem[i] = nullptr; }
    g_outW = w; g_outH = h;
    const bool ok = MakeScreen();
    if (!ok)
    {   // sin memoria: se vuelve al tamano de antes
        std::fprintf(stderr, "[deko3d] no se puede poner la pantalla a %ux%u: sigue a %ux%u\n", w, h, ow, oh);
        for (int i = 0; i < g_fbCount; i++) if (g_fbMem[i]) { g_fbMem[i].destroy(); g_fbMem[i] = nullptr; }
        noCabe = w; g_outW = ow; g_outH = oh; MakeScreen();
    }
    dkgl::MarkFbDirty();
    return ok;
}
bool Init()
{
    if (g_tried) return g_ok;
    g_tried = true;
    auto t0 = std::chrono::steady_clock::now();
    // convenciones de OpenGL (origen abajo a la izquierda, profundidad -1..1): el motor de dibujo se escribio para OpenGL
    g_dev = dk::DeviceMaker{}.setFlags(DkDeviceFlags_DepthMinusOneToOne | DkDeviceFlags_OriginLowerLeft).setCbDebug(DebugCb).create();
    if (!g_dev) { std::fprintf(stderr, "[deko3d] no se pudo crear el dispositivo\n"); return false; }
    g_queue = dk::QueueMaker{g_dev}.setFlags(DkQueueFlags_Graphics).create();
    g_tr = MakeBlock(kTrSeg * kTrSegs, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    if (!g_queue || !g_tr) { std::fprintf(stderr, "[deko3d] sin memoria para el nucleo\n"); return false; }
    for (auto& s : g_trSegSub) s = ~0ull;
    g_cmd = dk::CmdBufMaker{g_dev}.setCbAddMem(CmdMemCallback).create();
    g_tsMem = MakeBlock(4096, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    if (g_tsMem) { std::memset(g_tsMem.getCpuAddr(), 0, 4096); g_cmd.reportCounter(DkCounter_Timestamp, TsAddr(0, 0)); }
    if (g_tsMem && [] { const char* e = std::getenv("OBLIVION_DKPASADAS"); return e && std::atoi(e) != 0; }())
    {
        g_pmMem = MakeBlock(kTsFrames * kPm * 16, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
        std::fprintf(stderr, "[pasadas] tiempo de la GPU por destino de dibujo: %s\n", g_pmMem ? "activo" : "sin memoria");
        if (std::atoi(std::getenv("OBLIVION_DKPASADAS")) == 2)
        {
            g_dmMem = MakeBlock(kTsFrames * kDm * 16, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached); g_dmE.resize(kTsFrames * kDm); g_dmOn = (bool)g_dmMem;
            std::fprintf(stderr, "[dibujos] tiempo de la GPU por dibujo: %s\n", g_dmOn ? "activo" : "sin memoria");
        }
    }
    if (const char* e = std::getenv("OBLIVION_SALIDA")) if (!std::strcmp(e, "1080") || (!std::strcmp(e, "auto") && Docked())) { g_outW = 1920; g_outH = 1080; }   // 30AW
    if (const char* c = std::getenv("OBLIVION_DKIMAGENES")) { int k = std::atoi(c); if (k >= 2 && k <= kFbN) g_fbCount = k; }   // (prueba) 3 = como antes
    if (!MakeScreen()) return false;
    // OBLIVION_DKXFORM=n cambia el giro de la pantalla (0 nada, 1 espejo horizontal, 2 vertical, 3 = 180 grados). deko3d pone 2.
    if (const char* x = std::getenv("OBLIVION_DKXFORM")) { nwindowSetTransform(nwindowGetDefault(), (u32)std::atoi(x)); std::fprintf(stderr, "[deko3d] giro de pantalla %s\n", x); }
    g_ok = true;
    std::fprintf(stderr, "[deko3d] listo en %.0f ms: pantalla %ux%u\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), g_outW, g_outH);
    return true;
}

bool ShowPixels(const uint32_t* argb, uint32_t w, uint32_t h)
{
    if (!Init() || !argb || !w || !h || w > 2048 || h > 2048) return false;
    if (w != g_upW || h != g_upH)
    {
        dk::ImageLayout l;
        dk::ImageLayoutMaker{g_dev}.setFlags(DkImageFlags_Usage2DEngine).setFormat(DkImageFormat_BGRA8_Unorm).setDimensions(w, h).initialize(l);
        DestroyLater(g_upMem);
        g_upMem = MakeBlock((uint32_t)l.getSize() + l.getAlignment(), DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image);
        if (!g_upMem) return false;
        g_upImg.initialize(l, g_upMem, 0);
        g_upW = w; g_upH = h;
        std::fprintf(stderr, "[deko3d] fotogramas desde memoria: %ux%u\n", w, h);
    }
    uint8_t* cpu; DkGpuAddr gpu;
    const uint32_t rowB = w * 4;
    // el anillo transitorio da trozos de 1 MB: se sube por franjas de filas
    dk::ImageView src{g_upImg};
    for (uint32_t y = 0; y < h;)
    {
        uint32_t rows = std::min<uint32_t>(h - y, (kTrSeg - 256) / rowB);
        if (!Transient(rows * rowB, 256, cpu, gpu)) return false;
        std::memcpy(cpu, argb + (size_t)y * w, (size_t)rows * rowB);   // ARGB8888 en memoria = B,G,R,A = BGRA8
        g_cmd.copyBufferToImage({gpu, rowB, rows}, src, {0, y, 0, w, rows, 1}, 0);
        y += rows;
    }
    SubmitBeforeAcquire();
    dk::Image* fb; AcquireFb(fb);
    dk::ImageView dst{*fb};
    // con el origen abajo a la izquierda la pantalla va como en OpenGL (fila 0 abajo; la Switch la voltea al mostrarla):
    // la fila 0 del fotograma (arriba) va a la ultima fila de la imagen
    g_cmd.barrier(DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
    g_cmd.blitImage(src, {0, 0, 0, w, h, 1}, dst, {0, 0, 0, g_outW, g_outH, 1}, DkBlitFlag_FilterLinear | DkBlitFlag_FlipY, 0);
    Present();
    static int n = 0; if (n++ == 0) std::fprintf(stderr, "[deko3d] primer fotograma mostrado con deko3d\n");
    return true;
}
}  // namespace dkc
#endif
