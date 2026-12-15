#include <thread>
#include <chrono>
#include <mutex>
#include <vector>
#include "guest.h"
#include "pila_busca.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#ifdef __SWITCH__
#include <switch.h>
#include <malloc.h>
#include <algorithm>
#else
#include <sys/mman.h>
#endif
#include <mutex>
#include <vector>

uint8_t* g_base = nullptr;
bool g_trace = false;

// Páginas ya comprometidas (1 bit por página de 4 KB, 4 GB = 1M páginas). Comprometer de nuevo una
// página ya en uso NO debe borrar su contenido (igual que en Windows/Xbox).
static std::vector<uint8_t> g_committed(1u << 17, 0);
static std::mutex g_commitMutex;

// La memoria física de la consola (512 MB) se ve desde varias direcciones (alias) que apuntan a los MISMOS bytes:
// 0xA0000000 (páginas de 64 KB), 0xC0000000 (16 MB, sin caché) y 0xE0000000 (4 KB). El juego calcula una
// dirección física con MmGetPhysicalAddress y le suma otro alias, así que deben compartir contenido.
#ifdef __SWITCH__
// ---- Switch: memoria compartida de Horizon en vez de memfd/mmap ----------------------------------------------------
// La sonda (switch/sonda) comprobo en la consola que un bloque de memoria compartida se puede mapear varias veces dentro
// de una reserva de direcciones y que las vistas comparten contenido: es el equivalente del memfd de Linux.
// - Los 4 GB del invitado son una reserva de direcciones (virtmem) sin memoria.
// - La memoria fisica (512 MB) es un bloque compartido mapeado en 0xA0000000, 0xC0000000 y 0xE0000000.
// - El resto se compromete por bloques de 2 MB (un objeto de memoria compartida por tramo seguido): en Horizon no hay
//   memoria "perezosa", cada pagina comprometida es RAM real, y cada objeto gasta un handle del proceso.
static constexpr uint64_t kSwChunk = 2ull << 20;
static uint64_t g_swObjs = 0, g_swBytes = 0;
// 29DE: modo "ventana" (emulador Eden, sin memoria compartida): la memoria del juego 0x40000000-0xBFFFFFFF es el principio del
// monticulo (switch_platform.cpp), ya respaldada; los alias 0xC0../0xE0.. no existen y se pliegan por software (PPC_FOLD).
extern u8* g_swWindow;
static constexpr uint64_t kWinLo = 0x40000000ull, kWinHi = 0xC0000000ull;
// 29DN: modo "pila". La region de pila de Horizon (2 GB) admite svcMapMemory: se mueven ahi trozos del monticulo a la direccion exacta.
// base = inicio de la region + 4 MB - 0x40000000 (los primeros MB son la pila del hilo principal de libnx). Dos ventanas reservadas
// (que libnx no ponga pilas de hilos dentro): 0x40000000-0x83FFFFFF (memoria virtual, kernel, imagen) y 0xA0000000-0xBFBFFFFF (fisica,
// 4 MB menos). Se compromete por trozos de 16 MB alineados, solo lo que se usa. Los alias 0xC0/0xE0 se pliegan por software.
extern bool g_swPila;
// 29DO: la region de pila tiene ya algunas pilas de hilos en posiciones aleatorias: la memoria fisica se limita a 320 MB (el juego usa
// 219 como mucho) para que las dos ventanas dejen ~190 MB de margen, y se busca una base donde no pisen nada de lo que ya hay.
static constexpr uint64_t kPilaGran = 4ull << 20;   // 29DP: 4 MB (con 16 MB el juego ya ocupaba 544 MB virtuales en el menu)
static constexpr uint64_t kW1Lo = 0x40000000ull, kW1Hi = 0x84000000ull, kW2Lo = 0xA0000000ull;
static uint64_t kW2Hi = 0xB4000000ull;   // 30BU: 320 MB; menos si no hay sitio (pila_busca.h)
uint32_t g_physLimitSw = (uint32_t)(kW2Hi - kW2Lo);   // kernel_mem.cpp: limite del gestor de memoria fisica
static uint64_t g_pilaBase = 0; static bool g_pilaOk = false; static char g_pilaWhy[512] = "";
// 29DU: las pilas de hilos que ya hay en la region caen al azar y a veces no queda ninguna base libre (fallaba al arrancar). Ahora se
// admiten "agujeros": trozos de 4 MB de la ventana 1 que pisan algo ya mapeado, siempre que esten dentro de la zona del reservador de
// memoria virtual del juego (kVirtualBase..kVirtualEnd) y fuera de la TLS y la pila fijas. kernel_mem.cpp los marca ocupados
// (SwitchPilaHoles) y el juego usa el resto. Se elige la base con menos agujeros.
static std::vector<uint32_t> g_pilaHoles, g_pilaHolesFis;
// 1.0.9: eran 16 (64 MB). A veces el cargador pone el propio programa (72 MB seguidos) dentro de la region de pila y hacian falta ~20:
// el juego no arrancaba. El juego usa unos 300 MB de los 1008 de esta zona: 48 (192 MB) sobra.
static constexpr size_t kMaxHoles = 48;
const std::vector<uint32_t>& SwitchPilaHoles() { return g_pilaHoles; }
const std::vector<uint32_t>& SwitchPilaHolesFis() { return g_pilaHolesFis; }   // 30BU
template <class F> static void PilaTramosFis(F f)   // tramos seguidos de la memoria fisica, sin los agujeros
{
    uint64_t seg = kW2Lo;
    for (uint32_t h : g_pilaHolesFis) { if (h > seg) f(seg, h - seg); seg = h + kPilaGran; }
    if (seg < kW2Hi) f(seg, kW2Hi - seg);
}
void SwitchReservePila()
{
    if (!g_swPila) return;
    u64 st = 0, ss = 0; svcGetInfo(&st, InfoType_StackRegionAddress, CUR_PROCESS_HANDLE, 0); svcGetInfo(&ss, InfoType_StackRegionSize, CUR_PROCESS_HANDLE, 0);
    // lo que ya esta mapeado en la region
    std::vector<std::pair<uint64_t, uint64_t>> used;
    for (uint64_t a = st; a < st + ss;)
    {
        MemoryInfo mi{}; u32 pi = 0;
        if (R_FAILED(svcQueryMemory(&mi, &pi, a)) || mi.size == 0) break;
        if (mi.type != MemType_Unmapped) used.push_back({std::max<uint64_t>(mi.addr, st), std::min<uint64_t>(mi.addr + mi.size, st + ss)});
        a = mi.addr + mi.size;
    }
    auto holeOk = [](uint64_t g) {   // trozo de la ventana 1 (direccion del juego) que puede quedar como agujero
        if (g < kVirtualBase || g + kPilaGran > kVirtualEnd) return false;
        if (g < (uint64_t)kTlsBase + 0x1000000 && g + kPilaGran > kTlsBase) return false;
        if (g < (uint64_t)kStackBase + 0x1000000 && g + kPilaGran > kStackBase) return false;
        return true; };
    {   // 30BU
        PilaSitio p = PilaBusca(st, ss, used, kW1Lo, kW1Hi, kW2Lo, kPilaGran, kMaxHoles, holeOk);
        g_pilaBase = p.base; g_pilaHoles = p.agujeros; g_pilaHolesFis = p.agujerosFis; if (p.base) { kW2Hi = p.w2Hi; g_physLimitSw = (uint32_t)(kW2Hi - kW2Lo); }
    }
    if (!g_pilaBase)
    {
        int n = std::snprintf(g_pilaWhy, sizeof g_pilaWhy, "no hay hueco para las ventanas en la region %lx+%lx; mapeado:", st, ss);
        for (auto& u : used) if (n < (int)sizeof g_pilaWhy - 24) n += std::snprintf(g_pilaWhy + n, sizeof g_pilaWhy - n, " +%lx-%lx", u.first - st, u.second - st);
        return;
    }
    virtmemLock();
    uint64_t seg = kW1Lo;   // ventana 1 sin los agujeros
    for (uint32_t h : g_pilaHoles) { if (h > seg) virtmemAddReservation((void*)(g_pilaBase + seg), h - seg); seg = h + kPilaGran; }
    if (seg < kW1Hi) virtmemAddReservation((void*)(g_pilaBase + seg), kW1Hi - seg);
    PilaTramosFis([](uint64_t a, uint64_t n) { virtmemAddReservation((void*)(g_pilaBase + a), n); });
    virtmemUnlock();
    g_pilaOk = true;
}
extern u8* g_swPool; extern u64 g_swPoolSize;
static u64 g_poolUsed = 0;
static bool PilaMap(uint64_t guestAddr, uint64_t size)
{
    if (g_poolUsed + size > g_swPoolSize) { std::fprintf(stderr, "[memoria] FALLO: zona de memoria del juego agotada (%llu de %llu MB) al comprometer %08llX tam %llX\n",
                                                         (unsigned long long)(g_poolUsed >> 20), (unsigned long long)(g_swPoolSize >> 20), (unsigned long long)guestAddr, (unsigned long long)size); return false; }
    void* src = g_swPool + g_poolUsed; g_poolUsed += size;
    std::memset(src, 0, size);
    Result rc = svcMapMemory(g_base + guestAddr, src, size);
    if (R_FAILED(rc)) { std::fprintf(stderr, "[memoria] FALLO svcMapMemory %08llX tam %llX: rc=%X\n", (unsigned long long)guestAddr, (unsigned long long)size, rc); return false; }
    g_swObjs++; g_swBytes += size;
    return true;
}
uint8_t* GuestReserveSpace(uint64_t size)
{
    if (g_swPila)
    {
        if (!g_pilaOk) { std::fprintf(stderr, "[memoria] FALLO: no se pudo preparar la region de pila: %s\n", g_pilaWhy); return nullptr; }
        std::fprintf(stderr, "[memoria] modo pila: juego en la region de pila (base %lx), trozos de 4 MB de una zona propia de %llu MB\n", g_pilaBase, (unsigned long long)(g_swPoolSize >> 20));
        for (uint32_t h : g_pilaHoles) std::fprintf(stderr, "[memoria] agujero en %08X-%08X (alli hay una pila de otro hilo): el juego no lo usara\n", h, h + (uint32_t)kPilaGran - 1);
        for (uint32_t h : g_pilaHolesFis) std::fprintf(stderr, "[memoria] agujero en la memoria fisica %08X-%08X: el juego no lo usara\n", h, h + (uint32_t)kPilaGran - 1);
        return (uint8_t*)g_pilaBase;
    }
    if (g_swWindow)
    {
        std::fprintf(stderr, "[memoria] modo ventana (sin memoria compartida): juego 0x40000000-0xBFFFFFFF en el monticulo (%p)\n", g_swWindow);
        return g_swWindow - kWinLo;
    }
    virtmemLock();
    void* r = virtmemFindAslr(size + (256ull << 20), 0x10000);
    VirtmemReservation* rv = r ? virtmemAddReservation(r, size + (256ull << 20)) : nullptr;
    virtmemUnlock();
    if (!rv) { std::fprintf(stderr, "[memoria] no se pudo reservar el espacio del invitado\n"); return nullptr; }
    // 128 MB de guarda a cada lado (sin mapear), base alineada a 64 KB
    return (uint8_t*)(((uint64_t)r + (128ull << 20) + 0xFFFF) & ~0xFFFFull);
}
static bool SwMapNew(uint64_t guestAddr, uint64_t size)
{
    SharedMemory sm{};
    Result rc = shmemCreate(&sm, size, Perm_Rw, Perm_Rw);
    if (R_SUCCEEDED(rc)) rc = svcMapSharedMemory(sm.handle, g_base + guestAddr, size, Perm_Rw);
    if (R_FAILED(rc))
    {
        std::fprintf(stderr, "[memoria] FALLO al comprometer %08llX tam %llX: rc=%X (objetos %llu, %llu MB)\n", (unsigned long long)guestAddr,
                     (unsigned long long)size, rc, (unsigned long long)g_swObjs, (unsigned long long)(g_swBytes >> 20));
        return false;
    }
    std::memset(g_base + guestAddr, 0, size);   // memoria nueva siempre a cero (como mmap anonimo en PC)
    g_swObjs++; g_swBytes += size;   // el handle se queda abierto: la memoria vive mientras el proceso
    return true;
}
void GuestMapPhysicalAliases()
{
    constexpr uint64_t kPhysSize = 0x20000000;
    if (g_swPila)
    {   // la memoria fisica en un solo trozo (508 MB: los 4 MB de arriba no caben en la region de pila)
        std::lock_guard<std::mutex> lock(g_commitMutex);
        PilaTramosFis([](uint64_t a, uint64_t n) {
            if (!PilaMap(a, n)) std::exit(1);
            for (uint64_t pg = a >> 12; pg < (a + n) >> 12; pg++) g_committed[pg >> 3] |= (1u << (pg & 7)); });
        std::fprintf(stderr, "[memoria] memoria fisica de %u MB (un solo alias; 0xC0/0xE0 por software)\n", (unsigned)((kW2Hi - kW2Lo) >> 20));
        return;
    }
    if (g_swWindow)
    {   // la memoria fisica es la parte 0xA0000000-0xBFFFFFFF de la ventana; C0/E0 se pliegan sobre ella
        std::lock_guard<std::mutex> lock(g_commitMutex);
        for (uint64_t pg = 0xA0000000ull >> 12; pg < 0xC0000000ull >> 12; pg++) g_committed[pg >> 3] |= (1u << (pg & 7));
        std::fprintf(stderr, "[memoria] memoria fisica de 512 MB (un solo alias; 0xC0/0xE0 por software)\n");
        return;
    }
    SharedMemory sm{};
    Result rc = shmemCreate(&sm, kPhysSize, Perm_Rw, Perm_Rw);
    if (R_FAILED(rc)) { std::fprintf(stderr, "[memoria] FALLO memoria fisica (512 MB): rc=%X\n", rc); std::exit(1); }
    std::lock_guard<std::mutex> lock(g_commitMutex);
    for (uint64_t alias : { 0xA0000000ull, 0xC0000000ull, 0xE0000000ull })
    {
        rc = svcMapSharedMemory(sm.handle, g_base + alias, kPhysSize, Perm_Rw);
        if (R_FAILED(rc)) { std::fprintf(stderr, "[memoria] FALLO alias fisico %llX: rc=%X\n", (unsigned long long)alias, rc); std::exit(1); }
        for (uint64_t pg = alias >> 12; pg < (alias + kPhysSize) >> 12; pg++) g_committed[pg >> 3] |= (1u << (pg & 7));
    }
    std::fprintf(stderr, "[memoria] memoria fisica de 512 MB en sus tres alias\n");
}
#else
void GuestMapPhysicalAliases()
{
    constexpr uint64_t kPhysSize = 0x20000000;
    int fd = memfd_create("xbox-phys", 0);
    if (fd < 0 || ftruncate(fd, kPhysSize) != 0) { std::perror("memoria fisica (memfd)"); std::exit(1); }
    std::lock_guard<std::mutex> lock(g_commitMutex);
    static const bool trap = std::getenv("OBLIVION_ALIASTRAP") != nullptr;   // 29GT (prueba): sin los alias 0xC0/0xE0, para ver si alguien los usa
    for (uint64_t alias : { 0xA0000000ull, 0xC0000000ull, 0xE0000000ull })
    {
        if (trap && alias != 0xA0000000ull) continue;
        void* p = mmap(g_base + alias, kPhysSize, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, 0);
        if (p == MAP_FAILED) { std::perror("mmap alias fisico"); std::exit(1); }
        for (uint64_t pg = alias >> 12; pg < (alias + kPhysSize) >> 12; pg++) g_committed[pg >> 3] |= (1u << (pg & 7));
    }
    close(fd);
}
#endif

// 29CT: memoria comprometida por zonas (MB), para dimensionar la Switch (alli cada pagina comprometida es RAM real)
void GuestMemReport()
{
    auto cnt = [](uint64_t a, uint64_t b) { uint64_t n = 0; for (uint64_t pg = a >> 12; pg < b >> 12; pg++) n += (g_committed[pg >> 3] >> (pg & 7)) & 1; return n >> 8; };
    std::fprintf(stderr, "[memoria] comprometida: virtual 40-7F %llu MB, 7F-82 %llu MB, imagen 82-A0 %llu MB (fisica 512 MB aparte)\n",
                 (unsigned long long)cnt(0x40000000, 0x7F000000), (unsigned long long)cnt(0x7F000000, 0x82000000), (unsigned long long)cnt(0x82000000, 0xA0000000));
#ifdef __SWITCH__
    u64 tot = 0, used = 0; svcGetInfo(&tot, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0); svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    std::fprintf(stderr, "[memoria] Switch: %llu objetos compartidos (%llu MB); proceso usa %llu de %llu MB\n", (unsigned long long)g_swObjs,
                 (unsigned long long)(g_swBytes >> 20), (unsigned long long)(used >> 20), (unsigned long long)(tot >> 20));
#endif
}

bool GuestIsCommitted(uint32_t addr)
{
    uint64_t pg = addr >> 12;
    return (g_committed[pg >> 3] >> (pg & 7)) & 1;
}

void GuestCommit(uint64_t guestAddr, uint64_t size)
{
    if (guestAddr >= 0x100000000ull || size > 0x100000000ull || guestAddr + size > 0x100000000ull)
    {
        // Una reserva fuera de los 4 GB del invitado pisaría memoria del anfitrión (p. ej. las pilas).
        std::fprintf(stderr, "[AVISO] GuestCommit fuera de rango: dir=%llX tam=%llX (ignorado)\n",
                     (unsigned long long)guestAddr, (unsigned long long)size);
        return;
    }
    uint64_t first = guestAddr >> 12;
    uint64_t last = (guestAddr + size + 0xFFF) >> 12;  // exclusivo
    std::lock_guard<std::mutex> lock(g_commitMutex);
    auto isSet = [&](uint64_t pg) { return (g_committed[pg >> 3] >> (pg & 7)) & 1; };
    uint64_t pg = first;
    while (pg < last)
    {
        if (isSet(pg)) { pg++; continue; }
        uint64_t runStart = pg;
        while (pg < last && !isSet(pg)) pg++;
#ifdef __SWITCH__
        if (g_swPila)
        {   // trozos de 16 MB alineados (los ya comprometidos se saltan: un trozo es todo o nada), dentro de las ventanas
            const uint64_t gp = kPilaGran >> 12;
            uint64_t a = runStart / gp * gp, b = (pg + gp - 1) / gp * gp;
            bool in1 = (a << 12) >= kW1Lo && (b << 12) <= kW1Hi, in2 = (a << 12) >= kW2Lo && (b << 12) <= kW2Hi;
            if (!in1 && !in2) { std::fprintf(stderr, "[memoria] FALLO: compromiso fuera de las ventanas %08llX-%08llX\n", (unsigned long long)(runStart << 12), (unsigned long long)(pg << 12)); std::exit(1); }
            while (a < b && isSet(a)) a += gp;
            while (b > a && isSet(b - 1)) b -= gp;
            if (a < b && !PilaMap(a << 12, (b - a) << 12)) std::exit(1);
            for (uint64_t i = a; i < b; i++) g_committed[i >> 3] |= (1u << (i & 7));
            pg = std::max(pg, b);
            continue;
        }
        if (g_swWindow)
        {   // ya respaldada: solo se apunta (fuera de la ventana no hay memoria)
            if ((runStart << 12) < kWinLo || (pg << 12) > kWinHi) { std::fprintf(stderr, "[memoria] FALLO: compromiso fuera de la ventana %08llX-%08llX\n", (unsigned long long)(runStart << 12), (unsigned long long)(pg << 12)); std::exit(1); }
            for (uint64_t i = runStart; i < pg; i++) g_committed[i >> 3] |= (1u << (i & 7));
            continue;
        }
        // se amplia el tramo a bloques de 2 MB enteros (sin tocar paginas ya comprometidas: un bloque es todo o nada)
        const uint64_t cpp = kSwChunk >> 12;   // paginas por bloque
        uint64_t a = runStart / cpp * cpp, b = (pg + cpp - 1) / cpp * cpp;
        while (a < runStart && isSet(a)) a++;   // (no deberia pasar: los bloques se comprometen enteros)
        while (b > pg && isSet(b - 1)) b--;
        if (!SwMapNew(a << 12, (b - a) << 12)) std::exit(1);
        for (uint64_t i = a; i < b; i++) g_committed[i >> 3] |= (1u << (i & 7));
        pg = b;
#else
        void* p = mmap(g_base + (runStart << 12), (pg - runStart) << 12, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        if (p == MAP_FAILED)
        {
            std::perror("mmap (commit)");
            std::exit(1);
        }
        for (uint64_t i = runStart; i < pg; i++) g_committed[i >> 3] |= (1u << (i & 7));
#endif
    }
}

static uint32_t g_kernelHeapTop = kKernelHeapBase;

uint32_t KernelAlloc(uint32_t size, uint32_t align)
{
    g_kernelHeapTop = (g_kernelHeapTop + align - 1) & ~(align - 1);
    uint32_t addr = g_kernelHeapTop;
    g_kernelHeapTop += size;
    if (g_kernelHeapTop > kKernelHeapBase + kKernelHeapSize)
    {
        std::fprintf(stderr, "Sin memoria en el heap del kernel\n");
        std::exit(1);
    }
    return addr;
}

// Variables que el juego importa del kernel (XEX de Oblivion, Xbox 360, disco 1).
// `slot` es la dirección de la tabla de imports donde el cargador debe escribir la dirección
// de la variable. `ordinal` se comprueba contra la imagen para detectar un XEX distinto.
struct KernelVar
{
    uint32_t slot;
    uint16_t ordinal;
    const char* name;
};

static const KernelVar kVars[] = {
    { 0x820004EC, 344, "XboxKrnlVersion" },
    { 0x82000500,  89, "KeDebugMonitorData" },
    { 0x8200052C, 449, "VdHSIOCalibrationLock" },
    { 0x8200053C, 448, "VdGpuClockInMHz" },
    { 0x820005E4, 173, "KeTimeStampBundle" },
    { 0x820005F0, 403, "XexExecutableModuleHandle" },
    { 0x82000640,  27, "ExThreadObjectType" },
    { 0x82000694, 430, "ExLoadedCommandLine" },
    { 0x820006A8, 614, "KeCertMonitorData" },
    { 0x820006D4, 446, "VdGlobalDevice" },
    { 0x820006D8, 447, "VdGlobalXamDevice" },
};

// KeTimeStampBundle { u64 InterruptTime; u64 SystemTime; u32 TickCount; ... }: el kernel real lo actualiza
// cada milisegundo. El juego lee TickCount (+0x10) como reloj; sin actualizarlo, el tiempo no avanzaba y
// la pantalla de carga (progreso por tiempo) no terminaba nunca.
static uint32_t g_timeBundle = 0;
static void StartTimeBundleThread()
{
    std::thread([] {
        auto t0 = std::chrono::steady_clock::now();
        for (;;)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            auto dt = std::chrono::steady_clock::now() - t0;
            uint64_t us = std::chrono::duration_cast<std::chrono::microseconds>(dt).count();
            uint64_t unix100ns = (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count() * 10;
            GStore64(g_timeBundle + 0x00, us * 10 + 0x100000);                  // InterruptTime (100 ns)
            GStore64(g_timeBundle + 0x08, unix100ns + 116444736000000000ull);   // SystemTime (FILETIME)
            GStore32(g_timeBundle + 0x10, (uint32_t)(us / 1000) + 60000);       // TickCount (ms)
        }
    }).detach();
}

void InitKernelVariables(const std::vector<uint8_t>& xexFile)
{
    GuestCommit(kKernelHeapBase, kKernelHeapSize);

    // Cabecera del XEX en memoria del invitado (la consulta RtlImageXexHeaderField).
    uint32_t headerSize = (uint32_t(xexFile[8]) << 24) | (uint32_t(xexFile[9]) << 16) |
                          (uint32_t(xexFile[10]) << 8) | xexFile[11];  // offset a los datos PE
    GuestCommit(kXexHeaderAddr, headerSize);
    std::memcpy(g_base + kXexHeaderAddr, xexFile.data(), headerSize);

    // Estructura mínima del "módulo" ejecutable: el campo +0x58 apunta a la cabecera del XEX.
    uint32_t moduleStruct = KernelAlloc(0x100);
    GStore32(moduleStruct + 0x58, kXexHeaderAddr);

    for (const KernelVar& v : kVars)
    {
        // Comprobación: el slot debe seguir conteniendo el ordinal esperado (formato little-endian
        // que deja XenonUtils al cargar). Si no, este XEX no es el que se analizó.
        uint32_t raw = *(uint32_t*)(g_base + v.slot);
        if ((raw & 0xFFFF) != v.ordinal)
        {
            std::fprintf(stderr, "AVISO: el slot %08X (%s) no coincide con el ordinal esperado\n", v.slot, v.name);
        }

        uint32_t size = 0x100;
        if (!std::strcmp(v.name, "VdGlobalDevice") || !std::strcmp(v.name, "VdGlobalXamDevice")) size = 0x400;
        if (!std::strcmp(v.name, "ExLoadedCommandLine")) size = 0x200;
        uint32_t storage = KernelAlloc(size);

        if (!std::strcmp(v.name, "XboxKrnlVersion"))
        {
            GStore16(storage + 0, 2);      // mayor
            GStore16(storage + 2, 0);      // menor
            GStore16(storage + 4, 17559);  // compilación
            GStore16(storage + 6, 0);      // QFE
        }
        else if (!std::strcmp(v.name, "VdGpuClockInMHz"))
        {
            GStore32(storage, 500);
        }
        else if (!std::strcmp(v.name, "XexExecutableModuleHandle"))
        {
            GStore32(storage, moduleStruct);
        }

        if (!std::strcmp(v.name, "KeTimeStampBundle")) g_timeBundle = storage;
        GStore32(v.slot, storage);
    }
    if (g_timeBundle) StartTimeBundleThread();

    g_trace = std::getenv("OBLIVION_TRACE") != nullptr;
}

// Busca una cabecera opcional del XEX en la copia del invitado (devuelve la dirección del dato).
uint32_t XexOptHeader(uint32_t key)
{
    uint32_t count = GLoad32(kXexHeaderAddr + 20);
    for (uint32_t i = 0; i < count; i++)
    {
        uint32_t entry = kXexHeaderAddr + 24 + i * 8;
        if (GLoad32(entry) == key)
        {
            uint32_t value = GLoad32(entry + 4);
            uint32_t kind = key & 0xFF;
            return (kind == 0x00 || kind == 0x01) ? entry + 4 : kXexHeaderAddr + value;  // valor en la entrada / desplazamiento
        }
    }
    return 0;
}

// Diseño del KPCR y del objeto de hilo según las estructuras de la consola (solo los campos
// que el juego usa; se amplía según haga falta).
// El asignador de memoria del juego lee un contador de milisegundos en KTHREAD+0x58 ([r13+0x100]+0x58)
// y espera a que pasen 2000 ms; con el campo a 0 esperaba para siempre. Un hilo lo actualiza cada 2 ms.
static std::mutex g_tickMutex;
static std::vector<uint32_t> g_tickThreads;
static void TickClockStart()
{
    static bool started = false;
    if (started) return;
    started = true;
    std::thread([] {
        auto t0 = std::chrono::steady_clock::now();
        for (;;)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            uint32_t ms = (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count() + 10000;
            std::lock_guard<std::mutex> g(g_tickMutex);
            for (uint32_t th : g_tickThreads) GStore32(th + 0x58, ms);
        }
    }).detach();
}

uint32_t CreateThreadBlock(uint32_t threadId, uint32_t stackBase, uint32_t stackSize)
{
    uint32_t pcr = KernelAlloc(0x1000, 0x1000);
    uint32_t thread = KernelAlloc(0x400, 0x10);

    // Zona TLS estática: se copia el bloque inicial descrito en la cabecera del XEX (0x20104).
    uint32_t tlsSize = 0x1000, tls = KernelAlloc(0x1000, 0x10);
    if (uint32_t info = XexOptHeader(0x20104))
    {
        uint32_t rawAddr = GLoad32(info + 4), dataSize = GLoad32(info + 8), rawSize = GLoad32(info + 12);
        if (dataSize > tlsSize) { tlsSize = (dataSize + 0xF) & ~0xFu; tls = KernelAlloc(tlsSize, 0x10); }
        std::memcpy(g_base + tls, g_base + rawAddr, rawSize);
    }

    GStore32(pcr + 0x000, tls);                       // puntero a la zona TLS
    GStore32(pcr + 0x030, pcr);                       // puntero al propio KPCR
    GStore32(pcr + 0x070, stackBase + stackSize);     // base de la pila (extremo alto)
    GStore32(pcr + 0x074, stackBase);                 // límite de la pila
    GStore32(pcr + 0x100, thread);                    // hilo actual
    GStore32(thread + 0x14C, threadId);               // identificador del hilo
    {
        std::lock_guard<std::mutex> g(g_tickMutex);
        g_tickThreads.push_back(thread);
        TickClockStart();
    }
    return pcr;
}
