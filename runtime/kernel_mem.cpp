// Memoria virtual del invitado (xboxkrnl: Nt*VirtualMemory).
#include "guest.h"

#include <cstring>

#include <iterator>
#include <algorithm>
#include <map>
#include <vector>
#include <deque>
#include <chrono>
#include <tuple>
#include <vector>
#include <mutex>
#ifndef __SWITCH__
#include <sys/mman.h>
#endif

static std::mutex g_vmMutex;

// Registro de reservas de memoria virtual (inicio -> tamaño). Un kernel real devuelve conflicto si se
// reserva una zona ya reservada; el juego depende de ello (prueba direcciones fijas hasta que una sirve).
static std::map<uint32_t, uint32_t> g_reservations;
constexpr uint32_t STATUS_CONFLICTING_ADDRESSES = 0xC0000018;

// ¿Solapa [addr, addr+size) con alguna reserva?
static bool Overlaps(uint32_t addr, uint32_t size)
{
    uint64_t end = (uint64_t)addr + size;
    auto it = g_reservations.upper_bound(addr);
    if (it != g_reservations.begin())
    {
        auto prev = std::prev(it);
        if ((uint64_t)prev->first + prev->second > addr) return true;
    }
    return it != g_reservations.end() && it->first < end;
}

// Primer hueco libre alineado dentro de la región de usuario (g_vmMutex ya tomado).
#ifdef __SWITCH__
const std::vector<uint32_t>& SwitchPilaHoles();   // guest.cpp
#endif
static uint32_t FindFree(uint32_t size, uint32_t align)
{
    // 23AR: la TLS y la pila del hilo principal (0x60000000 y 0x70000000) quedan dentro del rango ampliado: se marcan ocupadas
    static bool fixed = false;
    if (!fixed)
    {
        fixed = true; g_reservations[kTlsBase] = 0x1000000; g_reservations[kStackBase] = 0x1000000;
#ifdef __SWITCH__
        for (uint32_t h : SwitchPilaHoles()) g_reservations[h] = 4u << 20;   // 29DU: trozos que pisan pilas de hilos del sistema
#endif
    }
    uint32_t addr = kVirtualBase;
    for (;;)
    {
        addr = (addr + align - 1) & ~(align - 1);
        if ((uint64_t)addr + size > kVirtualEnd) return 0;
        auto it = g_reservations.upper_bound(addr);
        uint32_t next = addr;
        bool bad = false;
        if (it != g_reservations.begin())
        {
            auto prev = std::prev(it);
            if ((uint64_t)prev->first + prev->second > addr) { next = prev->first + prev->second; bad = true; }
        }
        if (!bad && it != g_reservations.end() && (uint64_t)addr + size > it->first) { next = it->first + it->second; bad = true; }
        if (!bad) return addr;
        addr = next;
    }
}

uint32_t GuestVirtualAlloc(uint32_t size, uint32_t align)
{
    size = (size + 0xFFF) & ~0xFFFu;
    std::lock_guard<std::mutex> g(g_vmMutex);
    uint32_t addr = FindFree(size, align);
    if (!addr) return 0;
    g_reservations[addr] = size;
    GuestCommit(addr, size);
    return addr;
}

// NTSTATUS NtAllocateVirtualMemory(void** BaseAddress, uint32_t* RegionSize,
//                                  uint32_t AllocationType, uint32_t Protect, uint32_t DebugMemory)
// (en la Xbox 360 NO lleva el parámetro ZeroBits de Windows)
GUEST_IMPORT(NtAllocateVirtualMemory)
{
    TRACE_IMPORT("NtAllocateVirtualMemory");
    uint32_t pBase = ctx.r3.u32, pSize = ctx.r4.u32, type = ctx.r5.u32;
    uint32_t want = GLoad32(pBase);
    uint32_t size = (GLoad32(pSize) + 0xFFF) & ~0xFFFu;
    // 23BL: en la Xbox 360 la zona 0x40000000-0x7F000000 usa paginas de 64 KB (como en Xenia): la direccion se redondea hacia
    // abajo y el tamano hacia arriba a 64 KB, y se devuelven ajustados. El monticulo (RtlHeap) usa el tamano devuelto para saber
    // cuanto ha comprometido; con 4 KB sus cuentas no cuadraban con los descompromisos de 64 KB y acababa con bloques rotos
    // (fallos en sub_828E5AD0 / sub_828E72E8 al cambiar de zona o tras los videos). OBLIVION_PAGE64=0 vuelve a 4 KB.
    static const bool page64 = [] { const char* e = std::getenv("OBLIVION_PAGE64"); return !(e && std::atoi(e) == 0); }();
    if (page64 && (want == 0 || (want >= kVirtualBase && want < kVirtualEnd)))
    {
        uint32_t req = GLoad32(pSize);
        if (want) { uint32_t b = want & ~0xFFFFu; size = (uint32_t)((((uint64_t)want + req - b) + 0xFFFF) & ~0xFFFFull); want = b; }
        else size = (req + 0xFFFF) & ~0xFFFFu;
    }
    constexpr uint32_t MEM_COMMIT = 0x1000, MEM_RESERVE = 0x2000;

    std::lock_guard<std::mutex> g(g_vmMutex);
    uint32_t addr = want;
    if (addr == 0)
    {
        uint32_t align = (type & 0x40000000) ? 0x1000000 : 0x10000;  // (como antes de 22AO: los monticulos del juego crecen por encima de su reserva)
        addr = FindFree(size, align);
        if (!addr)
        {
            static int nfail = 0;
            if (nfail++ < 20) std::fprintf(stderr, "[mem] AVISO NtAllocateVirtualMemory sin hueco: tam=%08X (%u MB) tipo=%08X alineacion=%08X\n", size, size >> 20, type, align);
            if (nfail == 1)
            {   // mapa de reservas (fusionando contiguas) para ver que ocupa el rango
                std::fprintf(stderr, "[mem] mapa de reservas:");
                uint32_t cs = 0, ce = 0; int k = 0;
                for (auto& r : g_reservations)
                {
                    if (r.first == ce) { ce = r.first + r.second; continue; }
                    if (ce) std::fprintf(stderr, "%s %08X-%08X(%uK)", (k++ % 6) ? "" : "\n   ", cs, ce, (ce - cs) >> 10);
                    cs = r.first; ce = r.first + r.second;
                }
                if (ce) std::fprintf(stderr, " %08X-%08X(%uK)", cs, ce, (ce - cs) >> 10);
                std::fprintf(stderr, "\n");
            }
            ctx.r3.u64 = STATUS_NO_MEMORY; return;
        }
        g_reservations[addr] = size;
    }
    else if (type & MEM_RESERVE)
    {
        // Reserva en dirección fija: falla si ya está ocupada.
        if (Overlaps(addr, size))
        {
            { static int nconf = 0; if (g_trace && ++nconf <= 30) std::fprintf(stderr, "    -> NtAllocateVirtualMemory CONFLICTO pedido=%08X tam=%08X\n", want, size); }
            ctx.r3.u64 = STATUS_CONFLICTING_ADDRESSES;
            return;
        }
        g_reservations[addr] = size;
    }
    // (solo MEM_COMMIT con dirección: comprometer dentro de una reserva existente)
    // 23BL: si se compromete memoria fuera de toda reserva (los montículos del juego crecen por encima de la suya), esos huecos
    // se apuntan como reservados. Antes FindFree podía dárselos a otra petición y al liberarla (MEM_RELEASE pone a cero) se
    // borraba memoria viva del montículo: fallo en sub_828E5AD0 leyendo un enlace nulo tras ~10 minutos de juego.
    else if (type & MEM_COMMIT)
    {
        uint32_t cur = addr; const uint64_t end = (uint64_t)addr + size; int huecos = 0;
        while (cur < end)
        {
            auto it = g_reservations.upper_bound(cur);
            if (it != g_reservations.begin())
            {
                auto prev = std::prev(it);
                uint64_t pe = (uint64_t)prev->first + prev->second;
                if (pe > cur) { cur = (uint32_t)std::min<uint64_t>(pe, end); continue; }
            }
            uint64_t gapEnd = (it != g_reservations.end()) ? std::min<uint64_t>(it->first, end) : end;
            g_reservations[cur] = (uint32_t)(gapEnd - cur); huecos++;
            static int nlog = 0;
            if (nlog++ < 40) std::fprintf(stderr, "[mem] compromiso fuera de reserva: %08X-%08X (pedido %08X tam %08X lr=%08X): se marca reservado\n", cur, (uint32_t)gapEnd, addr, size, (uint32_t)ctx.lr);
            cur = (uint32_t)gapEnd;
        }
        (void)huecos;
    }
    { static int n = 0; if (std::getenv("OBLIVION_VMDIAG") && want && n++ < 4000) std::fprintf(stderr, "[vmdiag] NtAllocateVirtualMemory en %08X tam=%08X tipo=%08X lr=%08X\n", want, size, type, (uint32_t)ctx.lr); }
    GuestCommit(addr, size);
    GStore32(pBase, addr);
    GStore32(pSize, size);
    if (g_trace) std::fprintf(stderr, "    -> NtAllocateVirtualMemory pedido=%08X tam=%08X tipo=%08X resultado=%08X\n", want, size, type, addr);
    ctx.r3.u64 = STATUS_SUCCESS;
}

// NTSTATUS NtFreeVirtualMemory(void** BaseAddress, uint32_t* RegionSize, uint32_t FreeType, uint32_t DebugMemory)
// La memoria no se devuelve al anfitrión, pero MEM_RELEASE libera la reserva para poder reutilizarla.
GUEST_IMPORT(NtFreeVirtualMemory)
{
    TRACE_IMPORT("NtFreeVirtualMemory");
    uint32_t pBase = ctx.r3.u32, pSize = ctx.r4.u32, freeType = ctx.r5.u32;
    // 23AR: la memoria liberada o descomprometida vuelve a ser CERO (como en la consola: lo que se comprometa despues llega a cero).
    // Antes conservaba los datos viejos: tras los videos, el juego creaba un monticulo en el hueco que habia usado Bink y se
    // encontraba los datos del video en vez de ceros -> listas de bloques libres corruptas y fallo en el asignador del juego.
    auto zeroRange = [](uint32_t a, uint32_t n)
    {
        uint32_t a0 = a & ~0xFFFu, end = (a + n + 0xFFF) & ~0xFFFu;
#ifdef __SWITCH__
        // sin madvise: se ponen a cero las paginas comprometidas del rango (la memoria se queda comprometida)
        if (end > a0 && a0 >= kVirtualBase && end <= kVirtualEnd)
            for (uint32_t pg = a0; pg < end; pg += 0x1000) if (GuestIsCommitted(pg)) std::memset(g_base + pg, 0, 0x1000);
#else
        if (end > a0 && a0 >= kVirtualBase && end <= kVirtualEnd) madvise(g_base + a0, end - a0, MADV_DONTNEED);
#endif
    };
    uint32_t fbase = GLoad32(pBase), size = pSize ? GLoad32(pSize) : 0;
    { static int n = 0; if (std::getenv("OBLIVION_VMDIAG") && n++ < 4000) std::fprintf(stderr, "[vmdiag] NtFreeVirtualMemory base=%08X tam=%08X tipo=%08X lr=%08X\n", fbase, size, freeType, (uint32_t)ctx.lr); }
    std::lock_guard<std::mutex> g(g_vmMutex);
    if (freeType & 0x8000)  // MEM_RELEASE: toda la reserva
    {
        auto it = g_reservations.find(fbase);
        if (it != g_reservations.end()) { zeroRange(fbase, it->second); g_reservations.erase(it); }
        else { static int nl = 0; if (nl++ < 20) std::fprintf(stderr, "[mem] MEM_RELEASE de %08X sin reserva que empiece ahi (ignorado)\n", fbase); }
    }
    else if ((freeType & 0x4000) && size)   // MEM_DECOMMIT: solo ese rango
    {
        // 23AR: el descompromiso se RECHAZA. Con exito, el monticulo del juego (RtlHeap) sigue una ruta (rangos sin comprometer
        // de un segmento) que con nuestra emulacion acababa con una lista de bloques libres rota: tras reproducir cualquier video,
        // el asignador del juego fallaba al salir del menu (sub_828E72E8 leyendo un enlace nulo). Rechazado, el monticulo
        // conserva la memoria (el runtime nunca la devolvia al sistema de todos modos) y no falla. OBLIVION_DECOMMIT=1 lo permite.
        static const bool allow = [] { const char* e = std::getenv("OBLIVION_DECOMMIT"); const char* p = std::getenv("OBLIVION_PAGE64");
                                       return e ? std::atoi(e) != 0 : !(p && std::atoi(p) == 0); }();   // 23BL: con paginas de 64 KB se permite
        if (allow && fbase >= kVirtualBase && fbase < kVirtualEnd) { uint32_t b = fbase & ~0xFFFFu; size = (uint32_t)((((uint64_t)fbase + size - b) + 0xFFFF) & ~0xFFFFull); fbase = b; }
        if (!allow)
        {
            static int nl = 0; if (nl++ < 60) std::fprintf(stderr, "[mem] descompromiso rechazado: %08X tam %08X lr=%08X\n", fbase, size, (uint32_t)ctx.lr);
            ctx.r3.u64 = 0xC0000045; /*STATUS_INVALID_PAGE_PROTECTION*/ return;
        }
        zeroRange(fbase, size);
    }
    ctx.r3.u64 = STATUS_SUCCESS;
}

// ---- Memoria física (la GPU y el audio la usan) ---------------------------------------------------
static std::mutex g_physMutex;
static uint32_t g_physOffset = 0x10000;   // siguiente byte físico libre (los alias comparten estos bytes)
#ifdef __SWITCH__
const std::vector<uint32_t>& SwitchPilaHolesFis();   // 30BU
extern uint32_t g_physLimitSw;   // guest.cpp: en el modo pila la memoria fisica es mas pequena (320 MB)
#define kPhysSize g_physLimitSw
#else
constexpr uint32_t kPhysSize = 0x20000000;
#endif

// 23BH: gestor de memoria fisica con liberacion y reutilizacion. Antes era un contador que solo crecia y
// MmFreePhysicalMemory no hacia nada: en partidas largas (el juego libera y vuelve a pedir al cambiar de zona) se
// agotarian los 512 MB. Ahora: bloques reservados (desplazamiento -> tamano) y huecos libres (desplazamiento -> tamano),
// primer hueco que encaje con la alineacion pedida; al liberar el bloque se pone a cero y se une a los huecos vecinos.
static std::map<uint32_t, uint32_t> g_physUsed, g_physFree;
struct PhysQ { uint32_t off, size; std::chrono::steady_clock::time_point t; };
static std::deque<PhysQ> g_physQuar;   // 24BW: bloques liberados en cuarentena
static void PhysReleaseLocked(uint32_t off, uint32_t size)
{
    std::memset(g_base + 0xA0000000ull + off, 0, size);   // la proxima reserva la recibe a cero
    uint32_t b = off, e = off + size;
    auto nx = g_physFree.lower_bound(b);
    if (nx != g_physFree.end() && nx->first == e) { e += nx->second; nx = g_physFree.erase(nx); }
    if (nx != g_physFree.begin()) { auto pv = std::prev(nx); if (pv->first + pv->second == b) { b = pv->first; g_physFree.erase(pv); } }
    g_physFree[b] = e - b;
}
static void PhysDrainQuarLocked(bool all)
{
    static const int quarMs = [] { const char* e = std::getenv("OBLIVION_PHYSQUAR"); return e ? std::atoi(e) : 0; }();
    auto now = std::chrono::steady_clock::now();
    while (!g_physQuar.empty() && (all || now - g_physQuar.front().t > std::chrono::milliseconds(quarMs)))
    { PhysReleaseLocked(g_physQuar.front().off, g_physQuar.front().size); g_physQuar.pop_front(); }
}
static uint64_t g_physInUse = 0, g_physPeak = 0, g_physFreedTotal = 0; static uint32_t g_physAllocs = 0, g_physFrees = 0;
static uint32_t PhysAllocLocked(uint32_t size, uint32_t align)
{
    if (align < 0x1000) align = 0x1000;
    {   // 30BU: trozos de la memoria fisica que no se pueden usar (Switch: alli hay otra cosa; ver pila_busca.h): todo pasa a ser huecos libres
        static bool hecho = false;
        if (!hecho)
        {
            hecho = true; std::vector<uint32_t> ag; uint32_t fin = (uint32_t)kPhysSize;
#ifdef __SWITCH__
            ag = SwitchPilaHolesFis();
#else
            if (const char* e = std::getenv("OBLIVION_FISHUECOS")) { fin = 0x14000000; for (uint32_t h = 0xA0000000u + ((uint32_t)std::atoi(e) << 20), k = 0; k < 19; k++, h += 4u << 20) ag.push_back(h); }   // (prueba, PC) 76 MB desde ese MB, 320 en total
#endif
            if (!ag.empty())
            {
                uint32_t seg = g_physOffset;
                for (uint32_t h : ag) { const uint32_t o = h - 0xA0000000u; if (o > seg) g_physFree[seg] = o - seg; seg = o + (4u << 20); }
                if (seg < fin) g_physFree[seg] = fin - seg;
                g_physOffset = (uint32_t)kPhysSize;
                std::fprintf(stderr, "[fisica] %zu agujeros de 4 MB: %zu tramos libres\n", ag.size(), g_physFree.size());
            }
        }
    }
    PhysDrainQuarLocked(false);
    // 1) reutilizar un hueco libre
    for (auto it = g_physFree.begin(); it != g_physFree.end(); ++it)
    {
        uint64_t b = it->first, e = b + it->second, a = (b + align - 1) & ~(uint64_t)(align - 1);
        if (a + size > e) continue;
        g_physFree.erase(it);
        if (a > b) g_physFree[(uint32_t)b] = (uint32_t)(a - b);
        if (a + size < e) g_physFree[(uint32_t)(a + size)] = (uint32_t)(e - a - size);
        g_physUsed[(uint32_t)a] = size;
        return (uint32_t)a;
    }
    // 2) memoria nueva al final
    uint64_t off = ((uint64_t)g_physOffset + align - 1) & ~(uint64_t)(align - 1);
    if (off + size > kPhysSize)
    {   // sin sitio: se vacia la cuarentena y se reintenta una vez
        if (!g_physQuar.empty()) { PhysDrainQuarLocked(true); return PhysAllocLocked(size, align); }
        return 0xFFFFFFFFu;
    }
    if (off > g_physOffset) g_physFree[g_physOffset] = (uint32_t)(off - g_physOffset);   // el relleno de alineacion queda libre
    g_physOffset = (uint32_t)(off + size);
    g_physUsed[(uint32_t)off] = size;
    return (uint32_t)off;
}
static void PhysStat(const char* what, uint32_t size)
{
    if ((g_physAllocs + g_physFrees) % 200 == 0 || size >= 0x1000000)
        std::fprintf(stderr, "[fisica] %s %X: en uso %llu MB (maximo %llu MB, liberados en total %llu MB), %u reservas, %u liberaciones, %zu huecos\n",
                     what, size, (unsigned long long)(g_physInUse >> 20), (unsigned long long)(g_physPeak >> 20), (unsigned long long)(g_physFreedTotal >> 20), g_physAllocs, g_physFrees, g_physFree.size());
}

// void* MmAllocatePhysicalMemoryEx(type, size, protect, minAddr, maxAddr, alignment)
// Devuelve la direccion en el alias que corresponde al tamano de pagina pedido; el contenido es comun.
GUEST_IMPORT(MmAllocatePhysicalMemoryEx)
{
    TRACE_IMPORT("MmAllocatePhysicalMemoryEx");
    uint32_t size = (ctx.r4.u32 + 0xFFF) & ~0xFFFu, align = ctx.r8.u32 ? ctx.r8.u32 : 0x1000;
    uint32_t aliasBase = 0xA0000000u;   // 29GT: nunca el alias 0xC0000000 (antes con align >= 16 MB): ver tools/alias_a0.py
    std::lock_guard<std::mutex> g(g_physMutex);
    uint32_t off = PhysAllocLocked(size, align);
    if (off == 0xFFFFFFFFu) { std::fprintf(stderr, "[fisica] AGOTADA: pedido %X (en uso %llu MB)\n", size, (unsigned long long)(g_physInUse >> 20)); ctx.r3.u64 = 0; return; }
    g_physAllocs++; g_physInUse += size; if (g_physInUse > g_physPeak) g_physPeak = g_physInUse;
    PhysStat("reserva", size);
    ctx.r3.u64 = aliasBase + off;
}

// 22AP: reserva de memoria fisica para el runtime (p. ej. el array de contextos XMA). Devuelve la direccion en el alias 0xA0000000.
uint32_t PhysAlloc(uint32_t size, uint32_t align)
{
    size = (size + 0xFFF) & ~0xFFFu;
    std::lock_guard<std::mutex> g(g_physMutex);
    uint32_t off = PhysAllocLocked(size, align);
    if (off == 0xFFFFFFFFu) return 0;
    g_physInUse += size;
    return 0xA0000000u + off;
}

// 23BI: registro de liberaciones para que la GPU no vuelque datos viejos sobre memoria ya reutilizada
static std::vector<std::tuple<uint32_t, uint32_t, uint64_t>> g_physFreedLog;   // (desplazamiento, tamano, generacion)
static uint64_t g_physFreeGenCtr = 1;
uint64_t PhysFreeGen() { std::lock_guard<std::mutex> g(g_physMutex); return g_physFreeGenCtr; }
bool PhysFreedSince(uint32_t phys, uint32_t bytes, uint64_t gen)
{
    std::lock_guard<std::mutex> g(g_physMutex);
    for (auto it = g_physFreedLog.rbegin(); it != g_physFreedLog.rend(); ++it)
    {
        if (std::get<2>(*it) < gen) break;   // (ordenado por generacion)
        uint32_t o = std::get<0>(*it), n = std::get<1>(*it);
        if (phys < o + n && o < phys + bytes) return true;
    }
    return false;
}
// 23BN: liberaciones internas del sub-asignador del juego (sub_82111568) dentro de memoria fisica: tambien cuentan
void PhysNoteFreed(uint32_t phys, uint32_t size)
{
    std::lock_guard<std::mutex> g(g_physMutex);
    g_physFreedLog.emplace_back(phys, size, g_physFreeGenCtr++);
    if (g_physFreedLog.size() > 200000) g_physFreedLog.erase(g_physFreedLog.begin(), g_physFreedLog.begin() + 100000);
}
// VOID MmFreePhysicalMemory(type, address)
GUEST_IMPORT(MmFreePhysicalMemory)
{
    TRACE_IMPORT("MmFreePhysicalMemory");
    static const bool keep = std::getenv("OBLIVION_PHYSNOFREE") != nullptr;   // diagnostico: no reutilizar (comportamiento anterior)
    uint32_t off = ctx.r4.u32 & 0x1FFFFFFFu;
    std::lock_guard<std::mutex> g(g_physMutex);
    auto it = g_physUsed.find(off);
    if (it == g_physUsed.end()) { static int n = 0; if (n++ < 10) std::fprintf(stderr, "[fisica] liberacion de %08X desconocida\n", ctx.r4.u32); return; }
    uint32_t size = it->second;
    g_physUsed.erase(it);
    g_physFrees++; g_physInUse -= size; g_physFreedTotal += size;
    g_physFreedLog.emplace_back(off, size, g_physFreeGenCtr++);
    if (g_physFreedLog.size() > 100000) g_physFreedLog.erase(g_physFreedLog.begin(), g_physFreedLog.begin() + 50000);
    PhysStat("libera", size);
    if (keep) return;
    // 24BW: CUARENTENA. El juego sigue leyendo un momento la memoria que acaba de liberar (en la Xbox conserva sus datos): la
    // hierba se generaba en un bloque liberado y reutilizado al instante, y salia en franjas estiradas segun el ritmo de los hilos.
    // Ahora el bloque queda intacto y sin reutilizar durante unos segundos; despues se pone a cero y vuelve a los huecos.
    // OBLIVION_PHYSQUAR=<ms> (por defecto 0 = desactivada: probado, no era la causa de la hierba).
    static const int quarMs = [] { const char* e = std::getenv("OBLIVION_PHYSQUAR"); return e ? std::atoi(e) : 0; }();
    if (quarMs > 0) { g_physQuar.push_back({off, size, std::chrono::steady_clock::now()}); return; }
    PhysReleaseLocked(off, size);
}
GUEST_IMPORT(MmGetPhysicalAddress)   { ctx.r3.u64 = ctx.r3.u32 & 0x1FFFFFFF; }
GUEST_IMPORT(MmQueryAddressProtect)  { ctx.r3.u64 = 4; }        // PAGE_READWRITE
// SIZE_T MmQueryAllocationSize(address): tamano real del bloque (antes siempre 4 KB)
GUEST_IMPORT(MmQueryAllocationSize)
{
    uint32_t off = ctx.r3.u32 & 0x1FFFFFFFu;
    std::lock_guard<std::mutex> g(g_physMutex);
    auto it = g_physUsed.upper_bound(off);
    if (it != g_physUsed.begin()) { --it; if (off >= it->first && off < it->first + it->second) { ctx.r3.u64 = it->second; return; } }
    ctx.r3.u64 = 0x1000;
}

// NTSTATUS MmQueryStatistics(MM_STATISTICS* stats)
GUEST_IMPORT(MmQueryStatistics)
{
    TRACE_IMPORT("MmQueryStatistics");
    uint32_t s = ctx.r3.u32;
    uint32_t length = GLoad32(s);
    std::memset(GPtr(s), 0, length ? length : 0x48);
    GStore32(s + 0x00, length ? length : 0x48);
    GStore32(s + 0x04, 0x20000);  // páginas físicas totales (512 MB)
    GStore32(s + 0x0C, 0x1C000);  // páginas disponibles para el título
    ctx.r3.u64 = STATUS_SUCCESS;
}

// NTSTATUS NtQueryVirtualMemory(void* addr, MEMORY_BASIC_INFORMATION* info)
GUEST_IMPORT(NtQueryVirtualMemory)
{
    TRACE_IMPORT("NtQueryVirtualMemory");
    uint32_t addr = ctx.r3.u32, info = ctx.r4.u32;
    uint32_t page = addr & ~0xFFFu;
    GStore32(info + 0x00, page);      // BaseAddress
    GStore32(info + 0x04, page);      // AllocationBase
    GStore32(info + 0x08, 4);         // AllocationProtect
    GStore32(info + 0x0C, 0x1000);    // RegionSize
    GStore32(info + 0x10, 0x1000);    // State = MEM_COMMIT
    GStore32(info + 0x14, 4);         // Protect = PAGE_READWRITE
    GStore32(info + 0x18, 0x20000);   // Type = MEM_PRIVATE
    ctx.r3.u64 = STATUS_SUCCESS;
}
