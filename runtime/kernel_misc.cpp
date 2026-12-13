// Tiempo, depuración, utilidades Rtl varias y consultas de configuración (xboxkrnl: Ke*, Rtl*, Dbg*, Ex*).
#include <atomic>
#include "guest.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <ctime>
#include <thread>

// ---- Tiempo ----------------------------------------------------------------------------------
// FILETIME de Windows: intervalos de 100 ns desde el 1 de enero de 1601.
static constexpr uint64_t kEpochDiff100ns = 116444736000000000ull;  // 1601 -> 1970

static uint64_t NowFileTime()
{
    using namespace std::chrono;
    uint64_t ns = duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count();
    return ns / 100 + kEpochDiff100ns;
}

// void KeQuerySystemTime(LARGE_INTEGER* time)
GUEST_IMPORT(KeQuerySystemTime)
{
    TRACE_IMPORT("KeQuerySystemTime");
    GStore64(ctx.r3.u32, NowFileTime());
}

// uint64_t KeQueryPerformanceFrequency()  -> la base de tiempos de la Xbox 360 es de 50 MHz
GUEST_IMPORT(KeQueryPerformanceFrequency)
{
    TRACE_IMPORT("KeQueryPerformanceFrequency");
    ctx.r3.u64 = 50000000ull;
}

#ifndef __SWITCH__
#include <execinfo.h>
#include <cstdlib>
#include <vector>
#include <map>
#include <mutex>
#include <sys/syscall.h>
#include <unistd.h>
extern std::atomic<int> g_hiloJuego;
static void SleepDiag(int64_t interval)
{
    static std::mutex mu; static std::map<std::vector<void*>, std::pair<long, int64_t>> m; static auto t0 = std::chrono::steady_clock::now();
    void* bt[8]; int n = backtrace(bt, 8);
    std::lock_guard<std::mutex> g(mu);
    auto& e = m[std::vector<void*>(bt + 2, bt + n)]; e.first++; e.second = interval;
    if (std::chrono::steady_clock::now() - t0 < std::chrono::seconds(10)) return;
    t0 = std::chrono::steady_clock::now();
    for (auto& [k, v] : m)
    {
        std::fprintf(stderr, "[sleepdiag] %ld llamadas intervalo=%lld:", v.first, (long long)v.second);
        char** sy = backtrace_symbols(k.data(), (int)k.size());
        for (size_t i = 0; i < k.size(); i++) { const char* q = std::strchr(sy[i], '('); std::fprintf(stderr, " %.60s", q ? q + 1 : sy[i]); }
        std::fprintf(stderr, "\n"); std::free(sy);
    }
    m.clear();
}
#endif
// NTSTATUS KeDelayExecutionThread(KPROCESSOR_MODE mode, BOOLEAN alertable, LARGE_INTEGER* interval)
// interval < 0: relativo, en unidades de 100 ns.
GUEST_IMPORT(KeDelayExecutionThread)
{
    int64_t interval = ctx.r5.u32 ? (int64_t)GLoad64(ctx.r5.u32) : 0;
    {
        // Detector de esperas en bucle: sin esto un juego que sondea una condición llena el log.
        static std::atomic<uint64_t> n{0};
        uint64_t k = ++n;
        if (g_trace && k <= 20) TRACE_IMPORT("KeDelayExecutionThread");
        if (k == 2000 || k == 200000)
        {
            std::fprintf(stderr, "[espera] KeDelayExecutionThread llamada #%llu intervalo=%lld (x100ns) lr=%08X r1=%08X\n  pila:",
                         (unsigned long long)k, (long long)interval, (unsigned)ctx.lr, ctx.r1.u32);
            uint32_t sp = ctx.r1.u32;
            for (int i = 0; i < 12 && sp > 0x1000 && GuestIsCommitted(sp); i++)
            {
                uint32_t next = GLoad32(sp);
                if (next <= sp || !GuestIsCommitted(next - 8)) break;
                std::fprintf(stderr, " %08X", GLoad32(next - 8));
                sp = next;
            }
            std::fprintf(stderr, "\n");
        }
    }
#ifndef __SWITCH__
    // 30AH (diagnostico, PC): OBLIVION_SLEEPDIAG=1 cuenta los Sleep del hilo del juego por pila del anfitrion (cada 10 s)
    static const bool sdiag = std::getenv("OBLIVION_SLEEPDIAG") != nullptr;
    if (sdiag && (int)syscall(SYS_gettid) == g_hiloJuego.load(std::memory_order_relaxed)) SleepDiag(interval);
#endif
    if (interval < 0)
        std::this_thread::sleep_for(std::chrono::nanoseconds((-interval) * 100));
    else
    {
        // 23BJ: un hilo del juego (entrada 82647A98) hace Sleep(0) en bucle sin trabajo entre medias y gastaba un nucleo entero
        // (en un portatil eso quita turbo al hilo principal). Tras 200 llamadas seguidas muy juntas, duerme 0,25 ms.
        // OBLIVION_YIELDSLEEP=0 vuelve a ceder siempre.
        static const bool nap = [] { const char* e = std::getenv("OBLIVION_YIELDSLEEP"); return !(e && std::atoi(e) == 0); }();
        thread_local std::chrono::steady_clock::time_point last{}; thread_local int seguidas = 0;
        auto now = std::chrono::steady_clock::now();
        seguidas = (now - last < std::chrono::microseconds(50)) ? seguidas + 1 : 0;
        if (nap && seguidas > 200) std::this_thread::sleep_for(std::chrono::microseconds(250));
        else std::this_thread::yield();
        last = std::chrono::steady_clock::now();
    }
    ctx.r3.u64 = STATUS_SUCCESS;
}

// ---- TIME_FIELDS <-> FILETIME ------------------------------------------------------------------
// TIME_FIELDS: u16 Year, Month, Day, Hour, Minute, Second, Milliseconds, Weekday

// BOOLEAN RtlTimeFieldsToTime(TIME_FIELDS* fields, LARGE_INTEGER* time)
GUEST_IMPORT(RtlTimeFieldsToTime)
{
    TRACE_IMPORT("RtlTimeFieldsToTime");
    uint32_t tf = ctx.r3.u32;
    std::tm t{};
    t.tm_year = GLoad16(tf + 0) - 1900;
    t.tm_mon = GLoad16(tf + 2) - 1;
    t.tm_mday = GLoad16(tf + 4);
    t.tm_hour = GLoad16(tf + 6);
    t.tm_min = GLoad16(tf + 8);
    t.tm_sec = GLoad16(tf + 10);
    uint32_t ms = GLoad16(tf + 12);
    int64_t secs = (int64_t)timegm(&t);
    GStore64(ctx.r4.u32, (uint64_t)(secs * 10000000ll + ms * 10000ll) + kEpochDiff100ns);
    ctx.r3.u64 = 1;
}

// void RtlTimeToTimeFields(LARGE_INTEGER* time, TIME_FIELDS* fields)
GUEST_IMPORT(RtlTimeToTimeFields)
{
    TRACE_IMPORT("RtlTimeToTimeFields");
    int64_t ft = (int64_t)GLoad64(ctx.r3.u32) - (int64_t)kEpochDiff100ns;
    time_t secs = (time_t)(ft / 10000000ll);
    uint32_t ms = (uint32_t)((ft % 10000000ll) / 10000);
    std::tm t{};
    gmtime_r(&secs, &t);
    uint32_t tf = ctx.r4.u32;
    GStore16(tf + 0, (uint16_t)(t.tm_year + 1900));
    GStore16(tf + 2, (uint16_t)(t.tm_mon + 1));
    GStore16(tf + 4, (uint16_t)t.tm_mday);
    GStore16(tf + 6, (uint16_t)t.tm_hour);
    GStore16(tf + 8, (uint16_t)t.tm_min);
    GStore16(tf + 10, (uint16_t)t.tm_sec);
    GStore16(tf + 12, (uint16_t)ms);
    GStore16(tf + 14, (uint16_t)t.tm_wday);
}

// ---- Depuración y errores fatales ---------------------------------------------------------------
GUEST_IMPORT(DbgBreakPoint) { TRACE_IMPORT("DbgBreakPoint"); }

// uint32_t DbgPrint(const char* fmt, ...)  -> solo se muestra el texto sin formatear
GUEST_IMPORT(DbgPrint)
{
    if (ctx.r3.u32) std::fprintf(stderr, "[DbgPrint] %s\n", GPtr(ctx.r3.u32));
    ctx.r3.u64 = 0;
}

GUEST_IMPORT(KeBugCheck)
{
    std::fprintf(stderr, "\n[KeBugCheck] código=%08X\n", ctx.r3.u32);
    std::exit(3);
}

GUEST_IMPORT(KeBugCheckEx)
{
    std::fprintf(stderr, "\n[KeBugCheckEx] código=%08X (%08X, %08X, %08X, %08X)\n",
                 ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
    std::exit(3);
}

GUEST_IMPORT(RtlRaiseException)
{
    uint32_t rec = ctx.r3.u32;  // EXCEPTION_RECORD: u32 ExceptionCode, ...
    std::fprintf(stderr, "\n[RtlRaiseException] excepción %08X en el invitado\n", rec ? GLoad32(rec) : 0);
    std::exit(3);
}

// ---- Entorno del procesador ------------------------------------------------------------------
GUEST_IMPORT(KeEnableFpuExceptions)   { ctx.r3.u64 = 0; }
GUEST_IMPORT(KeEnterCriticalRegion)   { }
GUEST_IMPORT(KeLeaveCriticalRegion)   { }
GUEST_IMPORT(KeLockL2)                { ctx.r3.u64 = 0; }
GUEST_IMPORT(KeUnlockL2)              { }
GUEST_IMPORT(RtlCaptureContext)       { }  // el contexto del invitado no se usa por ahora

// ---- Memoria / cadenas Rtl -------------------------------------------------------------------
// uint32_t RtlCompareMemoryUlong(void* src, uint32_t len, uint32_t pattern) -> bytes que coinciden
GUEST_IMPORT(RtlCompareMemoryUlong)
{
    uint32_t src = ctx.r3.u32, len = ctx.r4.u32 & ~3u, pattern = ctx.r5.u32, n = 0;
    while (n < len && GLoad32(src + n) == pattern) n += 4;
    ctx.r3.u64 = n;
}

// void RtlFillMemoryUlong(void* dest, uint32_t len, uint32_t pattern)
GUEST_IMPORT(RtlFillMemoryUlong)
{
    uint32_t dest = ctx.r3.u32, len = ctx.r4.u32 & ~3u, pattern = ctx.r5.u32;
    for (uint32_t i = 0; i < len; i += 4) GStore32(dest + i, pattern);
}

// NTSTATUS RtlMultiByteToUnicodeN(wchar_t* dest, uint32_t destBytes, uint32_t* written, const char* src, uint32_t srcBytes)
// Conversión ASCII -> UTF-16 big-endian (suficiente para nombres de fichero y textos básicos).
GUEST_IMPORT(RtlMultiByteToUnicodeN)
{
    uint32_t dest = ctx.r3.u32, destBytes = ctx.r4.u32, pWritten = ctx.r5.u32, src = ctx.r6.u32, srcBytes = ctx.r7.u32;
    uint32_t n = std::min(srcBytes, destBytes / 2);
    for (uint32_t i = 0; i < n; i++) GStore16(dest + i * 2, GLoad8(src + i));
    if (pWritten) GStore32(pWritten, n * 2);
    ctx.r3.u64 = STATUS_SUCCESS;
}

// NTSTATUS RtlUnicodeToMultiByteN(char* dest, uint32_t destBytes, uint32_t* written, const wchar_t* src, uint32_t srcBytes)
GUEST_IMPORT(RtlUnicodeToMultiByteN)
{
    uint32_t dest = ctx.r3.u32, destBytes = ctx.r4.u32, pWritten = ctx.r5.u32, src = ctx.r6.u32, srcBytes = ctx.r7.u32;
    uint32_t n = std::min(srcBytes / 2, destBytes);
    for (uint32_t i = 0; i < n; i++)
    {
        uint16_t c = GLoad16(src + i * 2);
        GStore8(dest + i, c < 0x100 ? (uint8_t)c : '?');
    }
    if (pWritten) GStore32(pWritten, n);
    ctx.r3.u64 = STATUS_SUCCESS;
}

// uint32_t RtlNtStatusToDosError(NTSTATUS status)
GUEST_IMPORT(RtlNtStatusToDosError)
{
    switch (ctx.r3.u32)
    {
    case STATUS_SUCCESS:                ctx.r3.u64 = 0;   break;  // ERROR_SUCCESS
    case STATUS_NO_SUCH_FILE:
    case STATUS_OBJECT_NAME_NOT_FOUND:  ctx.r3.u64 = 2;   break;  // ERROR_FILE_NOT_FOUND
    case STATUS_OBJECT_PATH_NOT_FOUND:  ctx.r3.u64 = 3;   break;  // ERROR_PATH_NOT_FOUND
    case STATUS_ACCESS_DENIED:          ctx.r3.u64 = 5;   break;  // ERROR_ACCESS_DENIED
    case STATUS_NO_MEMORY:              ctx.r3.u64 = 8;   break;  // ERROR_NOT_ENOUGH_MEMORY
    case STATUS_INVALID_PARAMETER:      ctx.r3.u64 = 87;  break;  // ERROR_INVALID_PARAMETER
    case STATUS_END_OF_FILE:            ctx.r3.u64 = 38;  break;  // ERROR_HANDLE_EOF
    case STATUS_NO_MORE_FILES:          ctx.r3.u64 = 18;  break;  // ERROR_NO_MORE_FILES
    default:                            ctx.r3.u64 = 317; break;  // ERROR_MR_MID_NOT_FOUND (genérico)
    }
}

// ---- Configuración de la consola --------------------------------------------------------------
// NTSTATUS ExGetXConfigSetting(uint16_t category, uint16_t setting, void* buffer, uint16_t size, uint16_t* required)
// Devuelve valores por defecto (todo a cero salvo los que el juego usa para elegir idioma y vídeo).
GUEST_IMPORT(ExGetXConfigSetting)
{
    TRACE_IMPORT("ExGetXConfigSetting");
    uint16_t category = ctx.r3.u16, setting = ctx.r4.u16;
    uint32_t buffer = ctx.r5.u32, size = ctx.r6.u16, pRequired = ctx.r7.u32;
    uint32_t value = 0, valueSize = 4;
    if (category == 0x0003 && setting == 0x0009) value = 1;   // XCONFIG_USER_LANGUAGE = inglés
    if (category == 0x0003 && setting == 0x000A) value = 0x00000F;  // XCONFIG_USER_VIDEO_FLAGS (16:9, HD)
    if (pRequired) GStore16(pRequired, (uint16_t)valueSize);
    if (buffer && size >= valueSize) GStore32(buffer, value);
    ctx.r3.u64 = STATUS_SUCCESS;
}

GUEST_IMPORT(XGetLanguage) { ctx.r3.u64 = 1; }  // 1 = inglés (XC_LANGUAGE_ENGLISH)

// uint32_t XGetVideoMode(XVIDEO_MODE* mode)
// XVIDEO_MODE: u32 width, height, isInterlaced, isWideScreen, isHiDef, float refreshRate, u32 videoStandard, ...
GUEST_IMPORT(XGetVideoMode)
{
    uint32_t m = ctx.r3.u32;
    std::memset(GPtr(m), 0, 0x30);
    GStore32(m + 0x00, 1280);
    GStore32(m + 0x04, 720);
    GStore32(m + 0x08, 0);
    GStore32(m + 0x0C, 1);
    GStore32(m + 0x10, 1);
    float refresh = 60.0f; uint32_t bits; std::memcpy(&bits, &refresh, 4);
    GStore32(m + 0x14, bits);
}
