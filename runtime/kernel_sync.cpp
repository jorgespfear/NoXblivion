// Sincronización: secciones críticas, spinlocks e IRQL (xboxkrnl: Rtl*, Ke*, Kf*).
// Los hilos del invitado son hilos del anfitrión, así que los bloqueos son mutex reales
// identificados por la dirección de la estructura en memoria del invitado.
#include "guest.h"
#include "kobj.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <thread>
#include <condition_variable>
#include <algorithm>
#include <unordered_map>

static std::mutex g_mapMutex;
static std::unordered_map<uint32_t, std::unique_ptr<std::recursive_mutex>> g_locks;

static std::recursive_mutex& LockFor(uint32_t guestAddr)
{
    std::lock_guard<std::mutex> g(g_mapMutex);
    auto& p = g_locks[guestAddr];
    if (!p) p = std::make_unique<std::recursive_mutex>();
    return *p;
}


// ---- 24BY: secciones criticas en la memoria del juego, como Xenia (xboxkrnl_rtl.cc) -------------------------------------
// RTL_CRITICAL_SECTION: DISPATCHER_HEADER (16 bytes; Absolute = vueltas/256), +16 LockCount (-1 libre), +20 RecursionCount,
// +24 OwningThread (KTHREAD del duenio). Antes el estado vivia solo en un mutex del anfitrion y la estructura del juego se
// quedaba siempre "libre": el codigo del juego que la consulta (o la usa en linea) no veia el bloqueo. OBLIVION_GUESTCS=0 vuelve.
static const bool kGuestCs = [] { const char* e = std::getenv("OBLIVION_GUESTCS"); return !(e && std::atoi(e) == 0); }();
struct CsWait { std::mutex m; std::condition_variable cv; int sig = 0; };
static std::unordered_map<uint32_t, std::unique_ptr<CsWait>> g_csWait;
static CsWait& CsWaitFor(uint32_t a)
{
    std::lock_guard<std::mutex> g(g_mapMutex);
    auto& p = g_csWait[a];
    if (!p) p = std::make_unique<CsWait>();
    return *p;
}
static inline volatile uint32_t* CsLockCountPtr(uint32_t cs) { return reinterpret_cast<volatile uint32_t*>(g_base + cs + 16); }
static int32_t CsAddLockCount(uint32_t cs, int32_t delta)
{
    volatile uint32_t* p = CsLockCountPtr(cs);
    for (;;)
    {
        uint32_t oldRaw = *p; int32_t nv = (int32_t)__builtin_bswap32(oldRaw) + delta;
        uint32_t expected = oldRaw;
        if (__atomic_compare_exchange_n(const_cast<uint32_t*>(p), &expected, __builtin_bswap32((uint32_t)nv), false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) return nv;
    }
}
static inline bool CsCasFree(uint32_t cs)   // LockCount -1 -> 0 (30AC: basta con adquirir: es la entrada del cerrojo)
{
    uint32_t expected = 0xFFFFFFFFu;
    return __atomic_compare_exchange_n(const_cast<uint32_t*>(CsLockCountPtr(cs)), &expected, 0u, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}
static void CsInit(uint32_t cs, uint32_t spin)
{
    GStore8(cs + 0, 1);                       // evento de sincronizacion
    GStore8(cs + 1, (uint8_t)std::min<uint32_t>((spin + 255) / 256, 255));
    GStore32(cs + 4, 0);
    GStore32(cs + 16, 0xFFFFFFFFu); GStore32(cs + 20, 0); GStore32(cs + 24, 0);
}
static void CsFixUninit(uint32_t cs)
{   // seccion critica que no paso por RtlInitializeCriticalSection (memoria a cero = "LockCount 0" = ocupada): se inicializa
    if (GLoad8(cs) != 1 && GLoad32(cs + 16) == 0 && GLoad32(cs + 20) == 0 && GLoad32(cs + 24) == 0)
    {
        static std::atomic<int> n{0}; if (n++ < 10) std::fprintf(stderr, "[cs] seccion critica %08X sin inicializar: se inicializa\n", cs);
        CsInit(cs, 0);
    }
}
static void CsEnter(uint32_t cs, uint32_t me)
{
    // 29FR: camino rapido (libre: LockCount -1 -> 0) antes de nada
    if (CsCasFree(cs)) { GStore32(cs + 24, me); GStore32(cs + 20, 1); return; }
    CsFixUninit(cs);
    if (GLoad32(cs + 24) == me) { CsAddLockCount(cs, 1); GStore32(cs + 20, GLoad32(cs + 20) + 1); return; }
    // 29FR: al menos ~1000 vueltas de espera activa antes de dormir (antes 0 si el juego no pidio vueltas): quien la tiene suele estar
    // en otro nucleo (nucleos fijos desde la 29FJ) y la suelta en microsegundos; dormir y despertar costaba mucho mas. Se mira el
    // valor antes de intentar el CAS para no pelear por la linea de cache.
    uint32_t spin = std::max<uint32_t>(GLoad8(cs + 1) * 256u, 1000u);
    while (spin--)
    {
        if (*CsLockCountPtr(cs) == 0xFFFFFFFFu && CsCasFree(cs)) { GStore32(cs + 24, me); GStore32(cs + 20, 1); return; }
#if defined(__aarch64__)
        __asm__ __volatile__("yield");
#elif defined(__x86_64__)
        __builtin_ia32_pause();
#endif
    }
    if (CsAddLockCount(cs, 1) != 0)
    {   // hay otro dentro: esperar al aviso de su salida
        CsWait& w = CsWaitFor(cs);
        std::unique_lock<std::mutex> lk(w.m);
        w.cv.wait(lk, [&] { return w.sig > 0; });
        w.sig--;
    }
    GStore32(cs + 24, me); GStore32(cs + 20, 1);
}
static bool CsTryEnter(uint32_t cs, uint32_t me)
{
    CsFixUninit(cs);
    if (CsCasFree(cs)) { GStore32(cs + 24, me); GStore32(cs + 20, 1); return true; }
    if (GLoad32(cs + 24) == me) { CsAddLockCount(cs, 1); GStore32(cs + 20, GLoad32(cs + 20) + 1); return true; }
    return false;
}
static void CsLeave(uint32_t cs)
{
    uint32_t rc = GLoad32(cs + 20);
    if (rc > 1) { GStore32(cs + 20, rc - 1); CsAddLockCount(cs, -1); return; }
    GStore32(cs + 20, 0); GStore32(cs + 24, 0);
    if (CsAddLockCount(cs, -1) != -1)
    {   // habia hilos esperando: despertar a uno
        CsWait& w = CsWaitFor(cs);
        { std::lock_guard<std::mutex> lk(w.m); w.sig++; }
        w.cv.notify_one();
    }
}
static inline uint32_t CsMe(PPCContext& ctx) { return GLoad32(ctx.r13.u32 + 0x100); }

GUEST_IMPORT(RtlInitializeCriticalSection)
{
    TRACE_IMPORT("RtlInitializeCriticalSection");
    if (kGuestCs) CsInit(ctx.r3.u32, 0); else LockFor(ctx.r3.u32);
}

GUEST_IMPORT(RtlInitializeCriticalSectionAndSpinCount)
{
    TRACE_IMPORT("RtlInitializeCriticalSectionAndSpinCount");
    if (kGuestCs) CsInit(ctx.r3.u32, ctx.r4.u32); else LockFor(ctx.r3.u32);
    ctx.r3.u64 = 0;  // STATUS_SUCCESS
}

uint32_t CurrentThreadId();
// diagnostico: OBLIVION_CSDIAG=<dir hex> registra quien entra/sale de las secciones criticas en [dir, dir+0x1000)
// 29GK: constantes fuera de las funciones (antes cada entrada pasaba por dos "static" con guarda: ~1 % del hilo del juego)
static const uint32_t kCsDiagLo = [] { const char* e = std::getenv("OBLIVION_CSDIAG"); return e ? (uint32_t)std::strtoul(e, nullptr, 16) : 0u; }();
static const bool kHeapLockDiag = std::getenv("OBLIVION_HEAPLOCKDIAG") != nullptr;
static const bool kCsSlow = kCsDiagLo || kHeapLockDiag || !kGuestCs;
static void CsDiag(const char* what, uint32_t a, uint32_t lr)
{
    const uint32_t lo = kCsDiagLo;
    static std::atomic<int> n{0};
    if (lo && a >= lo && a < lo + 0x1000 && n++ < 200) std::fprintf(stderr, "[csdiag] %s %08X hilo=%u lr=%08X\n", what, a, CurrentThreadId(), lr);
}
// 30AG: caminos rapidos de las secciones criticas (perfil de la consola con la 1.0.8+: Enter 0,9 % + CsLeave 0,8 % del hilo del juego).
// La parte lenta va en funciones aparte (antes el camino rapido de Enter guardaba y restauraba 6 registros en cada llamada solo porque
// el diagnostico estaba en la misma funcion) y se escribe directamente en g_base + cs, sin el plegado de alias 0xC0/0xE0 de
// GLoad/GStore (3 instrucciones por acceso): CsLockCountPtr ya lo hacia asi; el duenio se copia tal cual (doble bswap = nada).
static void __attribute__((noinline)) RtlEnterCsLento(PPCContext& ctx);
thread_local std::atomic<uint32_t>* t_csEspera = nullptr;   // 30FF: el pintor del escalonado publica por que cerrojo espera
static void __attribute__((noinline)) CsEnterEsperando(PPCContext& ctx)
{
    const uint32_t cs = ctx.r3.u32;
    WAIT_TAG(cs);
    if (__builtin_expect(t_csEspera != nullptr, 0)) { t_csEspera->store(cs); CsEnter(cs, CsMe(ctx)); t_csEspera->store(0); return; }
    CsEnter(cs, CsMe(ctx));
}
static void __attribute__((noinline)) CsLeaveConEspera(uint32_t cs) { CsLeave(cs); }
GUEST_IMPORT(RtlEnterCriticalSection)
{
    if (__builtin_expect(!kCsSlow, 1))
    {
        uint8_t* const p = g_base + ctx.r3.u32;
        uint32_t expected = 0xFFFFFFFFu;
        if (__builtin_expect(__atomic_compare_exchange_n(reinterpret_cast<uint32_t*>(p + 16), &expected, 0u, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED), 1))
        {
            *reinterpret_cast<uint32_t*>(p + 24) = *reinterpret_cast<const uint32_t*>(g_base + ctx.r13.u32 + 0x100);   // duenio (ya en big-endian)
            *reinterpret_cast<uint32_t*>(p + 20) = 0x01000000u;                                                          // RecursionCount = 1
            return;
        }
        CsEnterEsperando(ctx); return;
    }
    RtlEnterCsLento(ctx);
}
static void RtlEnterCsLento(PPCContext& ctx)
{
    CsDiag("entra", ctx.r3.u32, (uint32_t)ctx.lr);
    // diagnostico: OBLIVION_HEAPLOCKDIAG=1 cuenta, por cerrojo e hilo, las entradas desde el asignador del juego (lr 828E7390)
    const bool hd = kHeapLockDiag;
    if (hd) { static std::atomic<int> k{0}; if ((uint32_t)ctx.lr - 0x828E7000u < 0x2000u && k++ < 8) std::fprintf(stderr, "[heaplock] cs=%08X hilo=%u lr=%08X\n", ctx.r3.u32, CurrentThreadId(), (uint32_t)ctx.lr); }
    if (hd && (uint32_t)ctx.lr == 0x828E7390u)
    {
        static std::mutex m; static std::unordered_map<uint64_t, long> cnt; static long tot = 0;
        std::lock_guard<std::mutex> g(m);
        cnt[((uint64_t)ctx.r3.u32 << 32) | CurrentThreadId()]++;
        if (++tot % 500 == 0)
        {
            std::fprintf(stderr, "[heaplock] %ld entradas del asignador:", tot);
            for (auto& e : cnt) std::fprintf(stderr, " cs=%08X/hilo%u=%ld", (uint32_t)(e.first >> 32), (uint32_t)e.first, e.second);
            std::fprintf(stderr, "\n");
        }
    }
    if (kGuestCs) { CsEnter(ctx.r3.u32, CsMe(ctx)); return; }
    LockFor(ctx.r3.u32).lock();
}
static void __attribute__((noinline)) RtlLeaveCsLento(PPCContext& ctx);
GUEST_IMPORT(RtlLeaveCriticalSection)
{
    if (__builtin_expect(!kCsSlow, 1))
    {
        const uint32_t cs = ctx.r3.u32; uint8_t* const p = g_base + cs;
        const uint32_t rc = __builtin_bswap32(*reinterpret_cast<const uint32_t*>(p + 20));
        if (__builtin_expect(rc <= 1, 1))
        {
            *reinterpret_cast<uint32_t*>(p + 20) = 0; *reinterpret_cast<uint32_t*>(p + 24) = 0;
            uint32_t expected = 0;   // LockCount 0 -> -1: nadie espera (si no, CsLeave resta y despierta a uno)
            if (__builtin_expect(__atomic_compare_exchange_n(reinterpret_cast<uint32_t*>(p + 16), &expected, 0xFFFFFFFFu, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED), 1)) return;
            *reinterpret_cast<uint32_t*>(p + 20) = __builtin_bswap32(rc);   // (CsLeave lo vuelve a leer y pone 0)
        }
        CsLeaveConEspera(cs); return;
    }
    RtlLeaveCsLento(ctx);
}
static void __attribute__((noinline)) RtlLeaveCsLento(PPCContext& ctx) { CsDiag("sale ", ctx.r3.u32, (uint32_t)ctx.lr); if (kGuestCs) { CsLeave(ctx.r3.u32); return; } LockFor(ctx.r3.u32).unlock(); }

// Spinlocks. 24BZ: como Xenia (xboxkrnl_threading.cc): la palabra del bloqueo en memoria del juego guarda el PCR del duenio
// (CAS 0 -> PCR; liberar = 0). Antes era un mutex del anfitrion y la palabra se quedaba en 0 (el codigo del juego que la mira
// o la usa en linea no veia el bloqueo). OBLIVION_GUESTSPIN=0 vuelve atras. El IRQL no se emula.
static const bool kGuestSpin = [] { const char* e = std::getenv("OBLIVION_GUESTSPIN"); return !(e && std::atoi(e) == 0); }();
static void SpinAcquire(uint32_t lk, uint32_t pcr)
{
    uint32_t* p = reinterpret_cast<uint32_t*>(g_base + lk);
    const uint32_t me = __builtin_bswap32(pcr);
    for (int n = 0;; n++)
    {
        uint32_t expected = 0;
        if (__atomic_compare_exchange_n(p, &expected, me, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) return;
        if (expected == me) return;   // (no deberia pasar: recursivo)
        if (n > 64) std::this_thread::yield();
    }
}
static void SpinRelease(uint32_t lk) { __atomic_store_n(reinterpret_cast<uint32_t*>(g_base + lk), 0u, __ATOMIC_SEQ_CST); }
GUEST_IMPORT(KeAcquireSpinLockAtRaisedIrql)   { if (kGuestSpin) SpinAcquire(ctx.r3.u32, ctx.r13.u32); else LockFor(ctx.r3.u32).lock(); }
GUEST_IMPORT(KeReleaseSpinLockFromRaisedIrql) { if (kGuestSpin) SpinRelease(ctx.r3.u32); else LockFor(ctx.r3.u32).unlock(); }
GUEST_IMPORT(KfAcquireSpinLock)               { if (kGuestSpin) SpinAcquire(ctx.r3.u32, ctx.r13.u32); else LockFor(ctx.r3.u32).lock(); ctx.r3.u64 = 0; }  // devuelve IRQL anterior
GUEST_IMPORT(KfReleaseSpinLock)               { if (kGuestSpin) SpinRelease(ctx.r3.u32); else LockFor(ctx.r3.u32).unlock(); }
GUEST_IMPORT(KfLowerIrql)                     { }
GUEST_IMPORT(KeRaiseIrqlToDpcLevel)           { ctx.r3.u64 = 0; }  // IRQL anterior
GUEST_IMPORT(KeGetCurrentProcessType)         { ctx.r3.u64 = 1; }  // 1 = proceso de usuario (título)

// BOOL RtlTryEnterCriticalSection(RTL_CRITICAL_SECTION* cs) -> 1 si se ha obtenido el bloqueo
GUEST_IMPORT(RtlTryEnterCriticalSection)
{
    if (kGuestCs) { ctx.r3.u64 = CsTryEnter(ctx.r3.u32, CsMe(ctx)) ? 1 : 0; return; }
    ctx.r3.u64 = LockFor(ctx.r3.u32).try_lock() ? 1 : 0;
}
