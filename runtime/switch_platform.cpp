// Capa de plataforma de la Switch (libnx). En PC este fichero no compila nada.
//  - Registro: stdout/stderr van a sdmc:/oblivion/log.txt y, si hay alguien conectado, al puerto TCP 28771 de la consola
//    (desde el PC: tools/switch_log.sh <ip>). Por esa conexion tambien se mandan ordenes de mando (mismo formato que
//    OBLIVION_PADFILE: "a", "start", "stick_arriba 800", "foto"...) y "salir".
//  - Variables de entorno por defecto (OBLIVION_RENDER=gl, rutas en sdmc:/oblivion) y sdmc:/oblivion/config.txt (NOMBRE=valor).
//  - Monticulo: se usa el que prepara hbmenu, dejando libre memoria para la del juego (memoria compartida, ver guest.cpp).
//  - Fallos: __libnx_exception_handler escribe registros y la direccion relativa al ejecutable (para addr2line).
//  - dlopen/dlsym: EGL y SDL2 van enlazados de forma estatica; dlsym los busca en una tabla.
#ifdef __SWITCH__
#include "switch_update.h"
#include <switch.h>
#include <EGL/egl.h>
#include <SDL2/SDL.h>
#include <sys/iosupport.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <atomic>
#include <malloc.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <algorithm>
#include <cstring>
#include <string>
#include <thread>
#include "guest.h"
#include "switch_uam.h"
#include <pthread.h>
void SwitchPinThread(int role, const char* name);   // 29FJ (mas abajo)
bool NucleosFijosPub();

// ---- Monticulo -------------------------------------------------------------------------------------------------------
u8* g_swWindow = nullptr;   // 29DE: memoria del juego en el monticulo (emulador), o nullptr (consola: memoria compartida)
// 30BT: ¿consola de verdad? El emulador Eden contesta 0 MHz al preguntar por los relojes (y contesta como Atmosphere, asi que eso no vale).
// Para lo que el emulador no aguanta. Si no se puede saber, no.
bool SwitchEsConsola()
{
    static const bool si = [] {
        u32 hz = 0; Result rc;
        if (hosversionBefore(8, 0, 0)) { rc = pcvInitialize(); if (R_SUCCEEDED(rc)) { rc = pcvGetClockRate(PcvModule_EMC, &hz); pcvExit(); } }
        else if (R_SUCCEEDED(rc = clkrstInitialize()))
        {
            ClkrstSession cs{}; rc = clkrstOpenSession(&cs, PcvModuleId_EMC, 3);
            if (R_SUCCEEDED(rc)) { rc = clkrstGetClockRate(&cs, &hz); clkrstCloseSession(&cs); }
            clkrstExit();
        }
        const bool r = R_SUCCEEDED(rc) && hz > 100000000u;
        std::fprintf(stderr, "[switch] %s (memoria a %u MHz, rc %X)\n", r ? "consola de verdad" : "emulador", hz / 1000000, rc); return r; }();
    return si;
}
bool g_swPila = false;      // 29DN: memoria del juego en la region de pila (svcMapMemory por trozos de 16 MB, solo lo que se usa)
u8* g_swPool = nullptr; u64 g_swPoolSize = 0;   // 29DP: parte alta del monticulo reservada para la memoria del juego (fuera de malloc)
// 29GN: 928 MB (antes 1280): 320 de memoria fisica + lo que el juego va comprometiendo; lo maximo visto en la consola son 688 MB. Los
// 352 MB que sobraban van al monticulo: al cambiar de zona se quedaba sin sitio para las texturas (cierre 2359-0003).
static constexpr u64 kSwPool = 928ull << 20;
extern "C" {
extern char* fake_heap_start;
extern char* fake_heap_end;
// Memoria que se deja fuera del monticulo para el juego (512 MB de memoria fisica + ~300 MB de memoria virtual del juego +
// imagen y tabla de funciones + margen). Se puede cambiar con sdmc:/oblivion/memoria_juego_mb.txt (no hay entorno todavia).
static u64 GuestBudget()
{
    u64 mb = 1280;
    if (FILE* f = fopen("sdmc:/oblivion/memoria_juego_mb.txt", "r")) { unsigned v = 0; if (fscanf(f, "%u", &v) == 1 && v >= 600) mb = v; fclose(f); }
    return mb << 20;
}
void __libnx_initheap(void)
{
    const u64 budget = 1280ull << 20;   // (la SD aun no esta montada aqui: el valor del fichero se usa solo como informacion)
    if (envHasHeapOverride())
    {
        char* start = (char*)envGetHeapOverrideAddr();
        u64 size = envGetHeapOverrideSize();
        {   // 29DN: con region de pila de 2 GB, modo "pila": TODO el monticulo es para el anfitrion y la memoria del juego se toma de el a
            // trozos (guest.cpp). El modo ventana reservaba 2 GB enteros (el juego usa ~850 MB) y el juego se quedaba sin memoria.
            u64 ss = 0; svcGetInfo(&ss, InfoType_StackRegionSize, CUR_PROCESS_HANDLE, 0);
            if (ss == 0x80000000ull && size > kSwPool + (1152ull << 20))
            {   // 29DP: los trozos para el juego salen de una zona propia (la parte alta, 1152 MB), nunca de malloc: en la consola
                // svcMapMemory deja inaccesible el origen y, sacandolos con memalign, se perdian datos vivos del programa
                g_swPila = true; g_swPoolSize = kSwPool;
                g_swPool = (u8*)(((u64)start + size - g_swPoolSize) & ~0xFFFFull);
                g_swPoolSize = (u64)start + size - (u64)g_swPool;
                fake_heap_start = start; fake_heap_end = (char*)g_swPool; return;
            }
        }
        // 29DF: modo ventana tambien en la consola (es el que funciona en Eden): los primeros 2 GB del monticulo de hbmenu son la
        // memoria del juego y el resto el monticulo normal. Con memoria compartida la consola se congelaba ~1 s despues de arrancar.
        if (size >= (2ull << 30) + (768ull << 20))
        {
            g_swWindow = (u8*)start;
            fake_heap_start = start + (2ull << 30); fake_heap_end = start + size;
            return;
        }
        if (size > budget + (768ull << 20))
        {   // se recorta el monticulo por arriba (el principio lo usa el cargador) y la memoria vuelve al sistema
            u64 heapBase = 0; svcGetInfo(&heapBase, InfoType_HeapRegionAddress, CUR_PROCESS_HANDLE, 0);
            u64 want = size - budget;
            u64 total = ((u64)start - heapBase + want + 0x1FFFFF) & ~0x1FFFFFull;
            void* a = nullptr;
            if (R_SUCCEEDED(svcSetHeapSize(&a, total))) size = (u64)a + total - (u64)start;
        }
        fake_heap_start = start; fake_heap_end = start + size;
        return;
    }
    // 29DE: sin hbmenu (emulador Eden, que no tiene memoria compartida): un solo monticulo con TODO; sus primeros 2 GB son la
    // memoria del juego (0x40000000-0xBFFFFFFF, ya respaldada) y el resto es el monticulo normal. Ver guest.cpp (modo ventana).
    u64 tot = 0, used = 0; svcGetInfo(&tot, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0); svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    u64 size = tot > used + (96ull << 20) ? ((tot - used - (64ull << 20)) & ~0x1FFFFFull) : (512ull << 20);
    void* addr = nullptr;
    if (R_FAILED(svcSetHeapSize(&addr, size))) { size = 512ull << 20; svcSetHeapSize(&addr, size); }
    { u64 ss = 0; svcGetInfo(&ss, InfoType_StackRegionSize, CUR_PROCESS_HANDLE, 0);   // 29DN/29DP (ver arriba)
      if (ss == 0x80000000ull && size > kSwPool + (1152ull << 20)) { g_swPila = true; g_swPoolSize = kSwPool; g_swPool = (u8*)(((u64)addr + size - g_swPoolSize) & ~0xFFFFull); g_swPoolSize = (u64)addr + size - (u64)g_swPool; size = (u64)g_swPool - (u64)addr; } }
    if (!g_swPila && size >= (2ull << 30) + (640ull << 20)) { g_swWindow = (u8*)addr; addr = (u8*)addr + (2ull << 30); size -= 2ull << 30; }
    fake_heap_start = (char*)addr; fake_heap_end = (char*)addr + size;
}
}

void GuestMemReport();   // guest.cpp
// ---- Registro ----------------------------------------------------------------------------------------------------------
namespace
{
std::mutex g_logMu;
int g_logFd = -1;   // escritura directa (sin bufer de stdio): lo escrito llega a la SD aunque el programa se cierre de golpe
std::string g_ring;                 // ultimos ~512 KB (se envian al conectarse)
std::atomic<int> g_cli{-1};
std::atomic<bool> g_logDirty{false};

// 29DL: el registro se acumula en memoria y un hilo lo escribe en la SD cada 100 ms. Escribirlo directo (una peticion al sistema
// de ficheros por cada trozo de cada fprintf) se llevaba ~25% del hilo de la GPU en la consola. Si el juego falla, el manejador
// de fallos escribe lo pendiente antes de cerrar (LogFlush).
std::string g_pend; std::atomic<bool> g_netOn{false};
void LogFlush(bool tryOnly)
{
    std::string out;
    if (tryOnly) { if (!g_logMu.try_lock()) return; out.swap(g_pend); g_logMu.unlock(); }
    else { std::lock_guard<std::mutex> lk(g_logMu); out.swap(g_pend); }
    if (g_logFd >= 0 && !out.empty()) (void)!write(g_logFd, out.data(), out.size());
}
void LogWriter()
{
    SwitchPinThread(2, nullptr);
    for (;;) { svcSleepThread(100000000ull); LogFlush(false); }
}
void LogAppend(const char* p, size_t n)
{
    std::lock_guard<std::mutex> lk(g_logMu);
    g_pend.append(p, n);
    if (!g_netOn.load()) return;
    g_ring.append(p, n);
    if (g_ring.size() > (768u << 10)) g_ring.erase(0, g_ring.size() - (512u << 10));
    int c = g_cli.load();
    if (c >= 0)
    {
        size_t off = 0;
        while (off < n) { ssize_t k = send(c, p + off, n - off, 0); if (k <= 0) { close(c); g_cli = -1; break; } off += (size_t)k; }
    }
}
ssize_t DotWrite(struct _reent*, void*, const char* ptr, size_t len) { LogAppend(ptr, len); return (ssize_t)len; }
}  // namespace
// 29DS: escritura directa y sincrona al registro (sin cerrojo ni hilo escritor): para trazas de cuelgues
void LogSync(const char* s) { if (g_logFd >= 0) (void)!write(g_logFd, s, std::strlen(s)); }
namespace
{
devoptab_t g_dot;

// Ordenes recibidas por la red -> fichero de ordenes del mando (lo lee XamInputGetState cada 100 ms, una linea cada vez)
std::mutex g_cmdMu; std::deque<std::string> g_cmds;
void CmdPump()
{
    for (;;)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
        {   // vuelca el registro a la SD cada ~0,5 s
            static int n = 0;
            (void)n;
        }
        std::string c;
        { std::lock_guard<std::mutex> lk(g_cmdMu); if (g_cmds.empty()) continue; c = g_cmds.front(); }
        const char* pf = std::getenv("OBLIVION_PADFILE");
        if (!pf) continue;
        bool empty = true;
        if (FILE* f = fopen(pf, "r")) { empty = fgetc(f) == EOF; fclose(f); }
        if (!empty) continue;
        if (FILE* f = fopen(pf, "w")) { fprintf(f, "%s\n", c.c_str()); fclose(f); }
        std::lock_guard<std::mutex> lk(g_cmdMu); g_cmds.pop_front();
    }
}
void HandleCmd(std::string c)
{
    while (!c.empty() && (c.back() == '\r' || c.back() == '\n' || c.back() == ' ')) c.pop_back();
    if (c.empty()) return;
    if (c == "salir") { std::fprintf(stderr, "[red] orden de salir\n"); std::exit(0); }   // (atexit escribe lo pendiente)
    if (c == "memoria") { GuestMemReport(); return; }
    std::lock_guard<std::mutex> lk(g_cmdMu); g_cmds.push_back(c);
}
void LogServer()
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) { std::fprintf(stderr, "[red] sin socket\n"); return; }
    int one = 1; setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(28771); a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s, (sockaddr*)&a, sizeof a) < 0 || listen(s, 1) < 0) { std::fprintf(stderr, "[red] no se pudo escuchar en el puerto 28771\n"); close(s); return; }
    std::fprintf(stderr, "[red] registro y ordenes en el puerto 28771 (IP de la consola: %s)\n", [] { static in_addr ia; ia.s_addr = (in_addr_t)gethostid(); return inet_ntoa(ia); }());
    for (;;)
    {
        int c = accept(s, nullptr, nullptr);
        if (c < 0) { std::this_thread::sleep_for(std::chrono::seconds(1)); continue; }
        {   // lo acumulado hasta ahora y despues en directo
            std::lock_guard<std::mutex> lk(g_logMu);
            int old = g_cli.exchange(-1); if (old >= 0) close(old);
            size_t off = 0; while (off < g_ring.size()) { ssize_t k = send(c, g_ring.data() + off, g_ring.size() - off, 0); if (k <= 0) break; off += (size_t)k; }
            g_cli = c;
        }
        std::string line; char buf[256];
        for (;;)
        {
            ssize_t k = recv(c, buf, sizeof buf, 0);
            if (k <= 0) break;
            for (ssize_t i = 0; i < k; i++) { if (buf[i] == '\n') { HandleCmd(line); line.clear(); } else line += buf[i]; }
        }
        std::lock_guard<std::mutex> lk(g_logMu);
        if (g_cli.load() == c) { close(c); g_cli = -1; }
    }
}
}  // namespace

// ---- Fallos ---------------------------------------------------------------------------------------------------------------
extern "C" {
alignas(16) u8 __nx_exception_stack[0x10000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);
extern char _start[];   // principio del ejecutable (__start__ es un simbolo absoluto 0: no sirve)
}
extern thread_local PPCContext* g_threadCtx;
void ClkFallo();   // 30BP: a que velocidad iba la consola
extern "C" {
void __libnx_exception_handler(ThreadExceptionDump* ctx)
{
    char b[1024]; int n = 0;
    const u64 img = (u64)_start;
    auto rel = [&](u64 a) -> u64 { return a >= img && a < img + (512ull << 20) ? a - img : 0; };
    n += snprintf(b + n, sizeof b - n, "\n[FALLO] excepcion %u (esr=%08X) en pc=%016lX (ejecutable +0x%lX) lr=%016lX (+0x%lX)\n",
                  ctx->error_desc, ctx->esr, ctx->pc.x, rel(ctx->pc.x), ctx->lr.x, rel(ctx->lr.x));
    u64 far = ctx->far.x, gb = (u64)g_base;
    n += snprintf(b + n, sizeof b - n, "[FALLO] direccion %016lX", far);
    if (gb && far - gb < 0x100000000ull) n += snprintf(b + n, sizeof b - n, " = direccion del JUEGO 0x%08X", (unsigned)(far - gb));
    n += snprintf(b + n, sizeof b - n, "\n[FALLO] sp=%016lX x0=%lX x1=%lX x2=%lX x3=%lX x19=%lX x20=%lX x21=%lX\n", ctx->sp.x,
                  ctx->cpu_gprs[0].x, ctx->cpu_gprs[1].x, ctx->cpu_gprs[2].x, ctx->cpu_gprs[3].x, ctx->cpu_gprs[19].x, ctx->cpu_gprs[20].x, ctx->cpu_gprs[21].x);
    if (PPCContext* pc = g_threadCtx) n += snprintf(b + n, sizeof b - n, "[FALLO] juego: lr=%08X r1=%08X r3=%08X r4=%08X\n", (unsigned)pc->lr, pc->r1.u32, pc->r3.u32, pc->r4.u32);
    // pila del anfitrion: posibles direcciones de retorno dentro del ejecutable
    n += snprintf(b + n, sizeof b - n, "[FALLO] retornos en la pila:");
    const u64* sp = (const u64*)ctx->sp.x; int found = 0;
    for (int i = 0; i < 512 && found < 12; i++) { u64 v = sp[i]; if (rel(v) && rel(v) < (256ull << 20)) { n += snprintf(b + n, sizeof b - n, " +0x%lX", rel(v)); found++; } }
    n += snprintf(b + n, sizeof b - n, "\n");
    static std::atomic<int> depth{0};
    if (depth++ > 0) { svcExitProcess(); }   // fallo dentro del propio informe
    LogAppend(b, (size_t)n);
    LogFlush(true);   // lo pendiente del registro, antes de cerrar
    ClkFallo();
    svcSleepThread(300000000ull);   // que salga por la red
    // 29CZ: svcReturnFromException con error NO cierra el programa en un proceso sin depurador: vuelve a entrar aqui sin fin
    // (pantalla negra). Se aborta con svcBreak: Atmosphere guarda un informe y cierra el programa.
    diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_ShouldNotHappen));
}
}

// ---- Arranque ----------------------------------------------------------------------------------------------------------------
// 29DM: config.txt se lee ANTES de los constructores globales (que leen variables como OBLIVION_GPUTIME al arrancar): con prioridad
// 101 este constructor va primero; la SD ya esta montada (libnx la monta en __appInit, antes de los constructores).
static std::string g_cfgLines;
void SwitchReservePila();   // guest.cpp
std::string SwitchConfigMenu();   // config_menu.cpp
void LogSync(const char* s);
__attribute__((constructor(101))) static void EarlyConfig()
{
    SwitchReservePila();   // 29DN: antes de crear ningun hilo (sus pilas tambien van a la region de pila)
    setenv("OBLIVION_RENDER", "gl", 0);
    setenv("OBLIVION_GAME_DIR", "sdmc:/oblivion/disco1", 0);
    setenv("OBLIVION_DATA_DIR", "sdmc:/oblivion/hdd", 0);
    setenv("OBLIVION_PADFILE", "sdmc:/oblivion/orden.txt", 0);
    setenv("OBLIVION_GPUSPIN", "1", 0);   // 29EO: cede el nucleo los primeros ms en vez de dormir 200 us (el perfil daba el hilo de la GPU 44 % dormido en el ping-pong con el juego). 29DC lo tenia a 0.
    setenv("OBLIVION_PRESENTTHREAD", "0", 0);   // 29DG: el EGL de la Switch no comparte contextos: sin hilo de presentacion aparte
    if (FILE* f = fopen("sdmc:/oblivion/config.txt", "r"))
    {
        char line[512];
        while (fgets(line, sizeof line, f))
        {
            std::string l(line); while (!l.empty() && (l.back() == '\n' || l.back() == '\r' || l.back() == ' ')) l.pop_back();
            if (l.empty() || l[0] == '#') continue;
            size_t eq = l.find('='); if (eq == std::string::npos) continue;
            setenv(l.substr(0, eq).c_str(), l.substr(eq + 1).c_str(), 1);
            g_cfgLines += "[config] " + l + "\n";
        }
        fclose(f);
    }
    g_cfgLines += SwitchConfigMenu();   // 29GS: ventana de configuracion (ajustes.txt manda sobre config.txt)
}

void SwitchInit()
{
    mkdir("sdmc:/oblivion", 0777);
    g_logFd = open("sdmc:/oblivion/log.txt", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    std::thread(LogWriter).detach();
    std::memset(&g_dot, 0, sizeof g_dot);
    g_dot.name = "log"; g_dot.structSize = 0; g_dot.write_r = DotWrite;
    devoptab_list[STD_OUT] = &g_dot; devoptab_list[STD_ERR] = &g_dot;
    setvbuf(stdout, nullptr, _IONBF, 0); setvbuf(stderr, nullptr, _IONBF, 0);
    std::fprintf(stderr, "[switch] Oblivion para Switch. Registro en sdmc:/oblivion/log.txt\n");
    if (FILE* w = fopen("sdmc:/oblivion/orden.txt", "w")) fclose(w);
    std::fprintf(stderr, "%s", g_cfgLines.c_str());   // (config.txt ya se leyo en EarlyConfig)
    chdir("sdmc:/oblivion");
    {
        u64 tot = 0, used = 0; svcGetInfo(&tot, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0); svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
        AppletType at = appletGetAppletType();
        std::fprintf(stderr, "[switch] modo %s, memoria %lu MB (usada %lu MB), monticulo %lu MB\n", at == AppletType_Application ? "aplicacion" : "APPLET (poca memoria: abre hbmenu manteniendo R sobre un juego)",
                     tot >> 20, used >> 20, (u64)(fake_heap_end - fake_heap_start) >> 20);
        (void)GuestBudget;
        SwitchEsConsola();   // 30BT: (lo anota)
    }
    // 29CV: el servidor de registro por red queda DESACTIVADO por defecto: en las primeras pruebas el servicio de red de la
    // consola (bsdsocket, 0100000000000012) se cayo con un accept() pendiente al cerrarse el juego. OBLIVION_RED=1 lo activa.
    const char* red = std::getenv("OBLIVION_RED");
    if (!(red && std::atoi(red) == 1)) std::fprintf(stderr, "[red] registro por red desactivado (OBLIVION_RED=1 en config.txt para activarlo)\n");
    else if (NetOpen())
    {
        g_netOn = true;
        std::thread(LogServer).detach();
        // lanzado con nxlink (desde el PC): se espera hasta 30 s a que el PC se conecte al registro, para no perder el principio
        if (__nxlink_host.s_addr)
        {
            std::fprintf(stderr, "[red] lanzado desde el PC: esperando hasta 30 s a que se conecte el registro...\n");
            for (int i = 0; i < 300 && g_cli.load() < 0; i++) svcSleepThread(100000000ull);
            std::fprintf(stderr, g_cli.load() >= 0 ? "[red] registro conectado\n" : "[red] nadie conectado: se sigue\n");
        }
    }
    else std::fprintf(stderr, "[red] sin red (socketInitialize fallo)\n");
    if (const char* ut = std::getenv("OBLIVION_UAMTEST"); ut && std::atoi(ut) == 1)
    {   // 29DQ: prueba del compilador de shaders de deko3d (uam) dentro del programa: compila un shader de pixeles y mide el tiempo
        pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 8u << 20);
        pthread_t th; pthread_create(&th, &at, [](void*) -> void* {
            static const char* src = "#version 460\nlayout(location=0) in vec4 vC;\nlayout(location=0) out vec4 oC;\n"
                                     "layout(binding=0) uniform sampler2D uT;\nlayout(std140, binding=0) uniform B { vec4 k; };\n"
                                     "void main() { oC = texture(uT, vC.xy) * k + vC; }\n";
            std::vector<unsigned char> out; auto t0 = std::chrono::steady_clock::now();
            bool ok = UamCompile(4, src, out);
            std::fprintf(stderr, "[uam] prueba: %s, %zu bytes de DKSH en %.0f ms\n", ok ? "compilado" : "FALLO", out.size(),
                         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
            return nullptr; }, nullptr);
        pthread_join(th, nullptr);
    }
    std::fprintf(stderr, "[arranque] hilo de ordenes (hilo principal en el nucleo %u)\n", svcGetCurrentProcessorNumber());
    std::thread([] { SwitchPinThread(2, nullptr); CmdPump(); }).detach();
    std::thread([] {   // latido: muestra hasta cuando sigue vivo el programa (para cuelgues de la consola)
        { s32 pc = -9; u64 aff = 0; svcGetThreadCoreMask(&pc, &aff, CUR_THREAD_HANDLE);
          std::fprintf(stderr, "[latido] un hilo nuevo (std::thread) empieza en el nucleo %u (preferido %d, mascara %lX)\n", svcGetCurrentProcessorNumber(), pc, aff); }
        SwitchPinThread(2, nullptr);
        auto t0 = std::chrono::steady_clock::now();
        for (;;) { std::this_thread::sleep_for(std::chrono::seconds(2));
                   u64 used = 0; svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
                   struct mallinfo mi = mallinfo();   // 29DN: cuanto monticulo queda (el juego se quedo sin memoria en el modo ventana)
                   char lb[160]; std::snprintf(lb, sizeof lb, "[latido] %.0f s, memoria usada %lu MB, monticulo en uso %u de %lu MB\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), used >> 20,
                                (unsigned)(mi.uordblks >> 20), (u64)(fake_heap_end - fake_heap_start) >> 20);
                   if (std::getenv("OBLIVION_DKTRAZA")) LogSync(lb); else std::fputs(lb, stderr); }
    }).detach();
    std::fprintf(stderr, "[arranque] atexit\n");
    std::atexit([] { std::fprintf(stderr, "[salida] exit() del proceso\n"); LogFlush(false); });
    // los 3 nucleos del juego: el hilo principal puede ir a cualquiera
    std::fprintf(stderr, "[arranque] nucleos del hilo principal\n");
    { u64 nm = 0; const Result rn = svcGetInfo(&nm, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0); std::fprintf(stderr, "[arranque] nucleos que el sistema permite: mascara %llX (rc %x)\n", (unsigned long long)nm, rn); }
    { Result rc = NucleosFijosPub() ? svcSetThreadCoreMask(CUR_THREAD_HANDLE, 2, 0x6) : svcSetThreadCoreMask(CUR_THREAD_HANDLE, -1, 0x7); std::fprintf(stderr, "[arranque] svcSetThreadCoreMask rc=%X\n", rc); }
}

// 29HW: salida definitiva. Antes se volvia al cargador (exit -> __libnx_exit) con hilos propios aun dormidos (LogWriter, ordenes, latido,
// informes...): al despertar, su codigo ya no estaba y Atmosphere guardaba un fallo de hbloader (Instruction Abort). Ahora se escribe
// lo pendiente del registro y se termina el proceso entero de una vez.
[[noreturn]] void SwitchExitNow(const char* why)
{
    { void ClockRestore(); ClockRestore(); }   // 29IT: devolver la velocidad del sistema
    std::fprintf(stderr, "[salida] %s: fin del proceso\n", why);
    std::fflush(stderr); std::fflush(stdout);
    LogFlush(false);
    if (g_logFd >= 0) fsync(g_logFd);   // 29IA: sin esto el final del registro se perdia (la SD no apuntaba el tamano nuevo del fichero)
    // 1.0.9: avisar al sistema (ISelfController::Exit) antes de terminar: si el proceso de una aplicacion desaparece sin mas, la consola
    // ensena "Se ha cerrado el programa a causa de un error". El sistema cierra el proceso enseguida; si no, se cierra aqui.
    if (R_SUCCEEDED(serviceDispatch(appletGetServiceSession_SelfController(), 0))) svcSleepThread(3000000000ll);
    svcExitProcess();
    __builtin_unreachable();
}
// 29IA: TODA salida que vuelva al cargador (exit(), _exit(), fin de main, los std::exit de los errores del juego...) pasa por aqui:
// libnx la define debil. Con hilos nuestros aun vivos, volver al cargador acababa en un informe de fallo de hbloader (29HV, y otra vez
// con la 29HZ por un camino aun sin identificar). Se apunta el codigo y se termina el proceso entero.
extern "C" [[noreturn]] void __libnx_exit(int rc)
{
    char why[64]; std::snprintf(why, sizeof why, "salida con codigo %d (exit/_exit)", rc);
    SwitchExitNow(why);
}
#include "reloj_control.h"
// ---- 29IT: velocidad del procesador y de la grafica (ventana de ajustes: OBLIVION_CPU_MHZ, OBLIVION_GPU_MHZ; 0 = la del sistema) ----
// Cada medio segundo (hilo principal): si el sistema cambio la velocidad (base/portatil, vuelta del menu HOME) se toma la nueva como
// "la del sistema" y se vuelve a poner la elegida. El procesador nunca baja de la del sistema; la grafica elegida solo se pone en
// portatil (exacta: 307, 384 o 460,8) y en la base se deja la del sistema (768 MHz). La memoria (29IW), solo en portatil y sin bajar
// nunca de la del sistema. Sin el foco
// (menu HOME) y al salir se devuelve la del sistema. Con 8.0.0 o mas se usa clkrst; antes, pcv.
namespace
{
struct ClkMod { const char* name; PcvModuleId id; PcvModule old; u32 want, sys, set; bool open, failLogged, oc; ClkrstSession s; };
ClkMod g_clk[3] = {{"procesador", PcvModuleId_CpuBus, PcvModule_CpuBus}, {"grafica", PcvModuleId_GPU, PcvModule_GPU}, {"memoria", PcvModuleId_EMC, PcvModule_EMC}};
bool g_clkInit, g_clkOn, g_clkNew, g_clkLee; int g_clkLogs;
u32 ClkGet(ClkMod& m) { u32 hz = 0; const Result rc = g_clkNew ? clkrstGetClockRate(&m.s, &hz) : pcvGetClockRate(m.old, &hz); return R_SUCCEEDED(rc) ? hz : 0; }
Result ClkSet(ClkMod& m, u32 hz) { return g_clkNew ? clkrstSetClockRate(&m.s, hz) : pcvSetClockRate(m.old, hz); }
u32 ClkNearest(ClkMod& m, u32 want)
{   // la velocidad de la tabla de la consola mas cercana a la pedida (y la tabla al registro)
    if (!g_clkNew) return want;
    u32 r[64]; PcvClockRatesListType t; s32 n = 0;
    if (R_FAILED(clkrstGetPossibleClockRates(&m.s, r, 64, &t, &n)) || n <= 0 || t != PcvClockRatesListType_Discrete) return want;
    char l[512]; int k = std::snprintf(l, sizeof l, "[relojes] velocidades posibles de la %s (MHz):", m.name);
    u32 best = r[0];
    for (s32 i = 0; i < n && i < 64; i++)
    {
        if (k < (int)sizeof l) k += std::snprintf(l + k, sizeof l - k, " %.1f", r[i] / 1e6);
        if ((r[i] > want ? r[i] - want : want - r[i]) < (best > want ? best - want : want - best)) best = r[i];
    }
    std::fprintf(stderr, "%s\n", l);
    return best;
}
void ClkLog(ClkMod& m, const char* what, u32 a, u32 b, Result rc)
{
    if (g_clkLogs++ < 40) std::fprintf(stderr, "[relojes] %s %s: %.1f -> %.1f MHz (rc %X)\n", m.name, what, a / 1e6, b / 1e6, rc);
}
// 30BP: velocidades reales de los tres, para los fallos con overclock. Al registro cada 30 s y cuando cambian; ClkFallo apunta la ultima
// lectura (como mucho de medio segundo antes) cuando algo falla.
std::atomic<u32> g_clkAhora[3]; std::atomic<u64> g_clkCuando;
int ClkTexto(char* b, size_t cap, const char* que, const u32 v[3])
{
    // sin decimales de coma flotante: newlib pide memoria para escribirlos y esto se usa tambien tras un fallo
    auto e = [](u32 hz) { return (unsigned)(hz / 1000000); }; auto d = [](u32 hz) { return (unsigned)(hz / 100000 % 10); };
    return std::snprintf(b, cap, "[relojes] %s: procesador %u.%u, grafica %u.%u, memoria %u.%u MHz%s", que, e(v[0]), d(v[0]), e(v[1]), d(v[1]), e(v[2]), d(v[2]),
                         v[0] && v[1] && v[2] ? "" : " (0.0 = no se sabe)");
}
void ClkApunta()
{
    if (!g_clkLee) return;
    static u32 ant[3]; static u64 tAnt; static int cambios;
    u32 v[3]; bool cambia = false;
    for (int i = 0; i < 3; i++) { v[i] = g_clk[i].open ? ClkGet(g_clk[i]) : 0; g_clkAhora[i].store(v[i], std::memory_order_relaxed); cambia |= v[i] != ant[i]; }
    const u64 t = armGetSystemTick(); g_clkCuando.store(t, std::memory_order_relaxed);
    const bool toca = !tAnt || armTicksToNs(t - tAnt) > 30000000000ull;
    if (!toca && !(cambia && cambios < 400)) return;
    cambios += cambia; tAnt = t; std::memcpy(ant, v, sizeof ant);
    char b[200]; ClkTexto(b, sizeof b, cambia ? "cambio" : "ahora", v); std::fprintf(stderr, "%s\n", b);
    static bool prueba = std::getenv("OBLIVION_CLKFALLO") != nullptr; if (prueba) { prueba = false; ClkFallo(); }
}
}  // namespace
void ClkFallo()   // OBLIVION_CLKFALLO=1: probarlo una vez. Desde cualquier hilo: no llama a ningun servicio
{
    const u64 c = g_clkCuando.load(std::memory_order_relaxed); if (!c) return;
    u32 v[3]; for (int i = 0; i < 3; i++) v[i] = g_clkAhora[i].load(std::memory_order_relaxed);
    char b[260]; const int k = ClkTexto(b, sizeof b, "AL FALLAR", v);
    std::snprintf(b + k, sizeof b - k, ", leidas hace %u ms\n", (unsigned)(armTicksToNs(armGetSystemTick() - c) / 1000000)); LogSync(b);
}
void ClockRestore()
{
    if (!g_clkOn) return;
    for (ClkMod& m : g_clk) if (m.set && m.sys) { const Result rc = ClkSet(m, m.sys); ClkLog(m, "devuelta (salida)", m.set, m.sys, rc); m.set = 0; }
}
static void ClockTick()
{
    static u32 n; if (n++ % 30) return;
    if (!g_clkInit)
    {
        g_clkInit = true;
        const char* ec = std::getenv("OBLIVION_CPU_MHZ"); const char* eg = std::getenv("OBLIVION_GPU_MHZ");
        const int mc = ec ? std::atoi(ec) : 0, mg = eg ? std::atoi(eg) : 0;
        g_clk[0].want = mc > 0 ? (u32)mc * 1000000u : 0;
        g_clk[1].want = mg == 460 ? 460800000u : mg == 384 ? 384000000u : mg == 307 ? 307200000u : mg > 0 ? (u32)mg * 1000000u : 0;
        const char* em = std::getenv("OBLIVION_MEM_MHZ"); const int mm = em ? std::atoi(em) : 0;   // 29IW
        g_clk[2].want = mm > 0 ? (u32)mm * 1000000u : 0;
        if (!g_clk[0].want && !g_clk[1].want && !g_clk[2].want) std::fprintf(stderr, "[relojes] procesador, grafica y memoria: los del sistema\n");
        g_clkNew = hosversionAtLeast(8, 0, 0);
        const Result rc = g_clkNew ? clkrstInitialize() : pcvInitialize();
        if (R_FAILED(rc)) { std::fprintf(stderr, "[relojes] no se puede usar %s (rc %X): velocidades del sistema\n", g_clkNew ? "clkrst" : "pcv", rc); return; }
        bool any = false;
        for (ClkMod& m : g_clk)
        {
            if (g_clkNew) { const Result r2 = clkrstOpenSession(&m.s, m.id, 3); if (R_FAILED(r2)) { std::fprintf(stderr, "[relojes] %s: clkrstOpenSession rc %X\n", m.name, r2); m.want = 0; continue; } }
            m.open = true; g_clkLee = true; if (!m.want) continue;   // sin velocidad pedida: solo para leerla
            m.want = ClkNearest(m, m.want); any = true;
            std::fprintf(stderr, "[relojes] %s: pedida %.1f MHz (ahora %.1f)\n", m.name, m.want / 1e6, ClkGet(m) / 1e6);
        }
        g_clkOn = any;
    }
    struct Lee { ~Lee() { ClkApunta(); } } lee;   // al salir, con lo que haya quedado puesto
    if (!g_clkOn) return;
    const bool focus = appletGetFocusState() == AppletFocusState_InFocus;
    const bool handheld = appletGetOperationMode() == AppletOperationMode_Handheld;   // 29IV: la grafica (y la memoria, 29IW) elegida solo en portatil
    for (ClkMod& m : g_clk)
    {
        if (!m.want) continue;
        const u32 cur = ClkGet(m); if (!cur) continue;
        if (cur != m.set) { if (m.set) ClkLog(m, "cambiada por el sistema", m.set, cur, 0); m.sys = cur; m.set = 0; }
        const int cual = (int)(&m - g_clk); const bool hh = cual != 0;   // grafica y memoria (29IW): solo en portatil
        if (!focus || (hh && !handheld)) { if (m.set) { const Result rc = ClkSet(m, m.sys); ClkLog(m, focus ? "devuelta (en la base)" : "devuelta (sin foco)", m.set, m.sys, rc); m.set = 0; } continue; }
        // 1.1 (reloj_control.h): si la consola ya va mas rapida que lo oficial (overclock), ese no se toca. Si no, la grafica la elegida
        // (puede bajar de 384 a 307) y el procesador y la memoria nunca por debajo de la del sistema.
        const bool oc = ClkOverclock(cual, m.sys);
        if (oc != m.oc) { m.oc = oc; if (g_clkLogs++ < 40) std::fprintf(stderr, oc ? "[relojes] %s: la consola ya va a %.1f MHz (overclock): no se toca\n" : "[relojes] %s: la consola vuelve a %.1f MHz: se usa la elegida\n", m.name, m.sys / 1e6); }
        const u32 target = ClkObjetivo(cual, m.want, m.sys, handheld, focus);
        if (!target) continue;
        if (target == cur || m.set) continue;
        const Result rc = ClkSet(m, target);
        if (R_SUCCEEDED(rc)) { m.set = ClkGet(m); ClkLog(m, "puesta", cur, m.set, rc); if (!m.set) m.set = target; }
        else if (!m.failLogged) { m.failLogged = true; ClkLog(m, "NO se puede poner", cur, target, rc); }
    }
}
bool SwitchMainLoop()
{
    svcSleepThread(16000000ull);
    ClockTick();   // 29IT
    return appletMainLoop();
}

uint32_t GpuSwapCount();   // kernel_gpu.cpp
static inline uint32_t GpuSwapCountSw() { return GpuSwapCount(); }
// ---- Perfilador de muestreo (OBLIVION_PERFIL=1) -----------------------------------------------------------------------------
// En la Switch no hay SIGPROF. Un hilo de mas prioridad pausa cada 2 ms los hilos apuntados (svcSetThreadActivity), lee su PC y LR
// (svcGetThreadContext3) y los deja seguir. Cada OBLIVION_PERFIL_S segundos (10) escribe las direcciones mas frecuentes como
// desplazamientos dentro del ejecutable: tools/switch_perfil.py las traduce a funciones con el oblivion.elf de esa compilacion.
// Sin reservar memoria con el hilo pausado (podria tener el cerrojo de malloc): tablas fijas.
extern "C" char _start[];
extern "C" void _init();
namespace
{
struct ProfTab { u64 key[4096]; u32 cnt[4096]; void Add(u64 k) { u32 i = (u32)((k >> 2) * 2654435761u) & 4095; for (int n = 0; n < 4096; n++, i = (i + 1) & 4095) { if (key[i] == k) { cnt[i]++; return; } if (!key[i]) { key[i] = k; cnt[i] = 1; return; } } } };
struct ProfBig { u64 key[65536]; u32 cnt[65536]; u64 total; void Add(u64 k) { total++; u32 i = (u32)((k >> 2) * 2654435761u) & 65535; for (int n = 0; n < 65536; n++, i = (i + 1) & 65535) { if (key[i] == k) { cnt[i]++; return; } if (!key[i]) { key[i] = k; cnt[i] = 1; return; } } } };
// 29GE: ultimas muestras de cada hilo (8 s a 2 ms) para volcar lo que hacia durante un tiron
struct ProfSamp { u64 t; u64 pc; u64 st[10]; };
struct ProfRing { ProfSamp s[4096]; u32 w; };
struct ProfThread { Handle h; char name[16]; ProfTab pc, lr, st; u32 total, fails; ProfBig* big; ProfRing* ring; };
ProfThread* g_profT[8]; std::atomic<int> g_profN{0};
bool ProfOn() { static const bool on = [] { const char* e = std::getenv("OBLIVION_PERFIL"); return e && std::atoi(e) >= 1; }(); return on; }
// 30FD / 30GA: OBLIVION_PERFIL_HILO=juego|gpu|pintor|sonido: que hilo lleva el perfil completo (perfil_<hilo>.txt) y las pilas
const char* ProfHilo() { static const char* h = [] { const char* e = std::getenv("OBLIVION_PERFIL_HILO"); return e && !std::strcmp(e, "gpu") ? "gpu" : e && !std::strcmp(e, "pintor") ? "pintor" : e && !std::strcmp(e, "sonido") ? "sonido" : "juego"; }(); return h; }
// 30FD: OBLIVION_PERFIL_DESDE=<s desde el arranque>: antes de eso el perfil completo no acumula (deja fuera la carga)
const u64 g_profT0 = armGetSystemTick();
bool ProfBigOn() { static const u64 s = [] { const char* e = std::getenv("OBLIVION_PERFIL_DESDE"); return e ? (u64)std::atoll(e) : 0ull; }(); return (armGetSystemTick() - g_profT0) / 19200000ull >= s; }
// 29GK: OBLIVION_PERFIL=2 alterna 12 s con muestreo y 12 s sin el, y apunta los fps de cada ventana (cuanto cuesta el perfilador)
bool ProfAlt() { static const bool on = [] { const char* e = std::getenv("OBLIVION_PERFIL"); return e && std::atoi(e) == 2; }(); return on; }
void ProfDump()
{
    const u64 img = (u64)_start;
    {   // 29FM: perfil completo del hilo del juego (todas las direcciones, acumulado desde el arranque) cada 30 s en
        // sdmc:/oblivion/perfil_juego.txt: tools/switch_perfil_completo.py lo agrupa por funcion con el .elf de la compilacion
        static int nd = 0;
        if (++nd % 3 == 0)
            for (int t = 0; t < g_profN.load(); t++)
                if (ProfBig* B = g_profT[t]->big)
                    if (FILE* f = std::fopen(!std::strcmp(g_profT[t]->name, "gpu") ? "sdmc:/oblivion/perfil_gpu.txt" : !std::strcmp(g_profT[t]->name, "pintor") ? "sdmc:/oblivion/perfil_pintor.txt" : !std::strcmp(g_profT[t]->name, "sonido") ? "sdmc:/oblivion/perfil_sonido.txt" : "sdmc:/oblivion/perfil_juego.txt", "w"))   // 30FC/30FD
                    {
                        std::fprintf(f, "# muestras %llu (cada 2 ms; desplazamientos en el ejecutable)\n", (unsigned long long)B->total);
                        for (int i = 0; i < 65536; i++) if (B->cnt[i]) std::fprintf(f, "%lx %u\n", B->key[i] >= img ? B->key[i] - img : 0, B->cnt[i]);
                        std::fclose(f);
                    }
    }
    for (int t = 0; t < g_profN.load(); t++)
    {
        ProfThread* P = g_profT[t];
        for (int which = 0; which < 3; which++)
        {
            ProfTab& T = which == 2 ? P->st : which ? P->lr : P->pc;
            int idx[48]; int ni = 0;
            for (int k = 0; k < 48; k++)
            {
                int best = -1;
                for (int i = 0; i < 4096; i++) if (T.cnt[i] && (best < 0 || T.cnt[i] > T.cnt[best])) { bool used = false; for (int j = 0; j < ni; j++) used |= idx[j] == i; if (!used) best = i; }
                if (best < 0) break;
                idx[ni++] = best;
            }
            char line[2048]; int n = snprintf(line, sizeof line, "[perfil] %s %s muestras=%u fallos=%u |", P->name, which == 2 ? "pila" : which ? "lr" : "pc", P->total, P->fails);
            for (int j = 0; j < ni && n < (int)sizeof line - 40; j++) { u64 k = T.key[idx[j]]; n += snprintf(line + n, sizeof line - n, " %lx:%u", k >= img ? k - img : 0, T.cnt[idx[j]]); }
            std::fprintf(stderr, "%s\n", line);
            std::memset(&T, 0, sizeof T);
        }
        P->total = P->fails = 0;
    }
}
std::atomic<u64> g_ioN[2], g_ioBytes[2], g_ioUs[2], g_ioLockUs[2];   // 29GE: lecturas de ficheros [0] hilo del juego, [1] los demas
// 29GE: vuelca lo que hicieron el juego y la GPU entre dos instantes (un tiron): direcciones mas frecuentes (pc) e inclusivas (pila)
void HitchDump(u64 t0, u64 t1, u32 frame)
{
    static u64 lio[8]; u64 io[8];
    for (int k = 0; k < 2; k++) { io[4 * k] = g_ioN[k]; io[4 * k + 1] = g_ioBytes[k]; io[4 * k + 2] = g_ioUs[k]; io[4 * k + 3] = g_ioLockUs[k]; }
    std::fprintf(stderr, "[tiron] fotograma %u: %.0f ms | lecturas desde el tiron anterior: juego %llu (%llu KB, %.0f ms, de ellos %.0f esperando el cerrojo), otros %llu (%llu KB, %.0f ms, cerrojo %.0f)\n", frame, (t1 - t0) / 19200.0,
                 (unsigned long long)(io[0] - lio[0]), (unsigned long long)((io[1] - lio[1]) >> 10), (io[2] - lio[2]) / 1000.0, (io[3] - lio[3]) / 1000.0,
                 (unsigned long long)(io[4] - lio[4]), (unsigned long long)((io[5] - lio[5]) >> 10), (io[6] - lio[6]) / 1000.0, (io[7] - lio[7]) / 1000.0);
    std::memcpy(lio, io, sizeof lio);
    const u64 img = (u64)_start; static ProfTab a, b;
    for (int t = 0; t < g_profN.load(); t++)
    {
        ProfThread* P = g_profT[t]; if (!P->ring) continue;
        std::memset(&a, 0, sizeof a); std::memset(&b, 0, sizeof b); u32 n = 0;
        for (u32 i = 0; i < 4096; i++)
        {
            const ProfSamp& r = P->ring->s[i]; if (r.t < t0 || r.t > t1) continue;
            n++; a.Add(r.pc); for (int j = 0; j < 10; j++) if (r.st[j]) b.Add(r.st[j]);
        }
        for (int w = 0; w < 2; w++)
        {
            ProfTab& T = w ? b : a; char line[1400]; int k = std::snprintf(line, sizeof line, "[tiron] %s %s muestras=%u |", P->name, w ? "pila" : "pc", n);
            for (int z = 0; z < (w ? 40 : 16); z++)
            {
                int best = -1; for (int i = 0; i < 4096; i++) if (T.cnt[i] && (best < 0 || T.cnt[i] > T.cnt[best])) best = i;
                if (best < 0 || k > (int)sizeof line - 40) break;
                k += std::snprintf(line + k, sizeof line - k, " %lx:%u", T.key[best] >= img ? T.key[best] - img : 0, T.cnt[best]); T.cnt[best] = 0;
            }
            std::fprintf(stderr, "%s\n", line);
        }
    }
}
void ProfLoop()
{
    u32 lastSwap = 0; u64 lastSwapT = armGetSystemTick(); int nHitch = 0;
    svcSetThreadPriority(CUR_THREAD_HANDLE, 0x2A);
    const char* e = std::getenv("OBLIVION_PERFIL_S"); const int every = e ? std::atoi(e) : 10;
    const char* et = std::getenv("OBLIVION_TIRON_MS"); const u64 tironMs = et && std::atoi(et) >= 40 ? std::atoi(et) : 350;   // 30BF: captura tambien los tirones cortos
    auto last = std::chrono::steady_clock::now();
    for (;;)
    {
        svcSleepThread(2000000ull);
        bool sample = true;
        if (ProfAlt())
        {
            static u64 w0 = armGetSystemTick(); static u32 f0 = GpuSwapCountSw(); static bool on = true; static double acc[2], accS[2];
            const u64 now = armGetSystemTick(); const double s = (now - w0) / 19200000.0;
            if (s >= 12.0)
            {
                const u32 f = GpuSwapCountSw(); acc[on] += f - f0; accS[on] += s;
                std::fprintf(stderr, "[perfil] ventana %s muestreo: %.1f fps (acumulado: con %.1f, sin %.1f)\n", on ? "CON" : "SIN", (f - f0) / s, accS[1] ? acc[1] / accS[1] : 0, accS[0] ? acc[0] / accS[0] : 0);
                on = !on; w0 = now; f0 = f;
            }
            sample = on;
        }
        if (sample) for (int t = 0; t < g_profN.load(); t++)
        {
            ProfThread* P = g_profT[t];
            if (R_FAILED(svcSetThreadActivity(P->h, ThreadActivity_Paused))) { P->fails++; continue; }
            ThreadContext tc; Result rc = 1;
            for (int k = 0; k < 20 && R_FAILED(rc); k++) { rc = svcGetThreadContext3(&tc, P->h); if (R_FAILED(rc)) svcSleepThread(20000ull); }
            svcSetThreadActivity(P->h, ThreadActivity_Runnable);
            if (R_FAILED(rc)) { P->fails++; continue; }
            P->pc.Add(tc.pc.x); P->lr.Add(tc.lr); P->total++;
            if (P->big && ProfBigOn()) P->big->Add(tc.pc.x);
            {   // 29DK: "pila": direcciones de retorno dentro del ejecutable en la pila del hilo (las 6 primeras distintas, una vez por
                // muestra): da el tiempo INCLUSIVO aproximado (quien llamo a quien llamo al sistema)
                const u64 img = (u64)_start, end = (u64)&_init;   // solo codigo (.text va de _start a .init)
                const u64* sp = (const u64*)tc.sp; u64 seen[10]; int ns = 0;
                for (int i = 0; i < 1024 && ns < 10; i++)
                {
                    u64 v = sp[i];
                    if (v < img || v >= end || (v & 3)) continue;
                    bool dup = false; for (int j = 0; j < ns; j++) dup |= seen[j] == v;
                    if (!dup) { seen[ns++] = v; if (ns <= 6) P->st.Add(v); }
                }
                if (P->ring)
                {
                    ProfSamp& r = P->ring->s[P->ring->w++ & 4095]; r.t = armGetSystemTick(); r.pc = tc.pc.x;
                    for (int j = 0; j < 10; j++) r.st[j] = j < ns ? seen[j] : 0;
                }
            }
        }
        {   // 29GE: ¿ha llegado un fotograma nuevo despues de mas de 350 ms? (hasta 60 tirones)
            const u32 sw = GpuSwapCountSw(); const u64 now = armGetSystemTick();
            static u64 prevIter = now; static u64 iterGap = 0; iterGap = std::max(iterGap, now - prevIter); prevIter = now;
            if (sw != lastSwap)
            {
                // 29GF: si el propio perfilador estuvo parado (escribiendo su fichero en la SD), el hueco no es un tiron de verdad
                if (lastSwap > 30 && now - lastSwapT > tironMs * 19200ull && iterGap < tironMs / 2 * 19200ull && nHitch++ < 60) HitchDump(lastSwapT, now, sw);
                lastSwap = sw; lastSwapT = armGetSystemTick(); iterGap = 0;
            }
        }
        if (std::chrono::steady_clock::now() - last > std::chrono::seconds(every)) { ProfDump(); last = std::chrono::steady_clock::now(); }
    }
}
}  // namespace
// Apunta el hilo actual en el perfilador (si OBLIVION_PERFIL=1)
void SwitchProfRegister(const char* name)
{
    if (!ProfOn()) return;
    int i = g_profN.load();
    if (i >= 8) return;
    ProfThread* P = (ProfThread*)std::calloc(1, sizeof(ProfThread));
    P->h = threadGetCurHandle(); std::snprintf(P->name, sizeof P->name, "%s", name);
    if (!std::strcmp(name, ProfHilo())) P->big = (ProfBig*)std::calloc(1, sizeof(ProfBig));
    P->ring = (ProfRing*)std::calloc(1, sizeof(ProfRing));
    g_profT[i] = P; g_profN = i + 1;
    static std::atomic<bool> started{false}; bool exp = false;
    if (started.compare_exchange_strong(exp, true)) { std::thread(ProfLoop).detach(); std::fprintf(stderr, "[perfil] perfilador de muestreo activo (cada 2 ms)\n"); }
    std::fprintf(stderr, "[perfil] hilo apuntado: %s%s\n", name, P->big ? " (perfil completo y pilas)" : "");
}

// ---- 29GG: memoria grafica ----------------------------------------------------------------------------------------------------
// Memoria de trabajo del sistema grafico (nvservices: tablas de paginas, descriptores de bloques): 8 MB de serie; cada imagen de
// deko3d se mapea 3 veces. Y registro de los fallos al registrar/mapear bloques (deko3d corta el programa sin decir cual fue).
extern "C" { u32 __nx_nv_transfermem_size = 24u << 20; }
static std::atomic<long> g_nvN{0}, g_nvBytes{0}, g_nvMaps{0};
extern "C" Result __real_nvMapCreate(NvMap*, void*, u32, u32, NvKind, bool);
extern "C" Result __wrap_nvMapCreate(NvMap* m, void* p, u32 size, u32 al, NvKind k, bool c)
{
    Result r = __real_nvMapCreate(m, p, size, al, k, c);
    if (R_SUCCEEDED(r)) { g_nvN++; g_nvBytes += size; return r; }
    char b[300]; struct mallinfo mi = mallinfo();
    std::snprintf(b, sizeof b, "[nvmap] FALLO nvMapCreate rc=%X tam=%u KB: bloques %ld (%ld MB), mapeos %ld, monticulo %u MB en uso\n", r, size >> 10, g_nvN.load(), g_nvBytes.load() >> 20, g_nvMaps.load(), (unsigned)(mi.uordblks >> 20));
    LogSync(b); return r;
}
extern "C" void __real_nvMapClose(NvMap*);
extern "C" void __wrap_nvMapClose(NvMap* m) { if (m && m->has_init) { g_nvN--; g_nvBytes -= m->size; } __real_nvMapClose(m); }
extern "C" Result __real_nvAddressSpaceMap(NvAddressSpace*, u32, bool, NvKind, iova_t*);
extern "C" Result __wrap_nvAddressSpaceMap(NvAddressSpace* a, u32 h, bool c, NvKind k, iova_t* o)
{
    Result r = __real_nvAddressSpaceMap(a, h, c, k, o);
    if (R_SUCCEEDED(r)) { g_nvMaps++; return r; }
    char b[300]; std::snprintf(b, sizeof b, "[nvmap] FALLO nvAddressSpaceMap rc=%X tipo=%X: bloques %ld (%ld MB), mapeos %ld\n", r, (unsigned)k, g_nvN.load(), g_nvBytes.load() >> 20, g_nvMaps.load());
    LogSync(b); return r;
}
extern "C" Result __real_nvAddressSpaceUnmap(NvAddressSpace*, iova_t);
extern "C" Result __wrap_nvAddressSpaceUnmap(NvAddressSpace* a, iova_t o) { g_nvMaps--; return __real_nvAddressSpaceUnmap(a, o); }
// El otro cierre de la 29GF (09:19) fue en Queue::flush (misma clave 2359-0001): el envio a la GPU fallo, o la cola ya estaba en error.
extern "C" Result __real_nvGpuChannelKickoff(NvGpuChannel*);
extern "C" Result __wrap_nvGpuChannelKickoff(NvGpuChannel* c)
{
    // 29GO: el nucleo rechaza (rc=D5C) los envios de 2046 entradas o mas, y la cola de libnx admite 2048: si viene casi llena, en dos partes
    const u32 ents = c->num_entries; Result r;
    static u32 maxEnts = 0;
    if (ents > maxEnts) { if (ents >= 256 && (ents >> 8) != (maxEnts >> 8)) std::fprintf(stderr, "[nvmap] envio mas grande hasta ahora: %u entradas\n", ents); maxEnts = ents; }
    if (ents > 1536 && ents <= GPFIFO_QUEUE_SIZE)
    {
        const u32 inc = c->fence_incr, n1 = ents / 2;
        c->fence_incr = 0; c->num_entries = n1;
        r = __real_nvGpuChannelKickoff(c);
        c->fence_incr = inc;
        if (R_SUCCEEDED(r)) { std::memmove(&c->entries[0], &c->entries[n1], (ents - n1) * sizeof c->entries[0]); c->num_entries = ents - n1; r = __real_nvGpuChannelKickoff(c); }
    }
    else r = __real_nvGpuChannelKickoff(c);
    if (R_SUCCEEDED(r)) return r;
    { char e[80]; std::snprintf(e, sizeof e, "[nvmap] entradas del envio: %u (quedan %u)\n", ents, c->num_entries); LogSync(e); }
    char b[300]; struct mallinfo mi = mallinfo();
    std::snprintf(b, sizeof b, "[nvmap] FALLO nvGpuChannelKickoff rc=%X: bloques %ld (%ld MB), mapeos %ld, monticulo %u MB en uso\n", r, g_nvN.load(), g_nvBytes.load() >> 20, g_nvMaps.load(), (unsigned)(mi.uordblks >> 20));
    LogSync(b); ClkFallo(); return r;
}
extern "C" Result __real_nvGpuChannelGetErrorNotification(NvGpuChannel*, NvNotification*);
extern "C" Result __wrap_nvGpuChannelGetErrorNotification(NvGpuChannel* c, NvNotification* n)
{
    Result r = __real_nvGpuChannelGetErrorNotification(c, n);
    if (R_FAILED(r) || !n || !n->status) return r;
    char b[200]; std::snprintf(b, sizeof b, "[nvmap] ERROR DE LA GPU: info32=%X info16=%X estado=%X\n", (unsigned)n->info32, (unsigned)n->info16, (unsigned)n->status);
    LogSync(b); return r;
}
extern "C" Result __real_nvGpuChannelGetErrorInfo(NvGpuChannel*, NvError*);
extern "C" Result __wrap_nvGpuChannelGetErrorInfo(NvGpuChannel* c, NvError* e)
{
    Result r = __real_nvGpuChannelGetErrorInfo(c, e);
    if (R_FAILED(r) || !e) return r;
    char b[400]; int k = std::snprintf(b, sizeof b, "[nvmap] detalle del error de la GPU: tipo=%X", (unsigned)e->type);
    for (int i = 0; i < 12 && k < 380; i++) k += std::snprintf(b + k, sizeof b - k, " %08X", (unsigned)e->info[i]);
    std::snprintf(b + k, sizeof b - k, "\n"); LogSync(b); return r;
}
static size_t SwHeapFree()
{
    const struct mallinfo mi = mallinfo(); const size_t tot = (size_t)(fake_heap_end - fake_heap_start);
    // (prueba) OBLIVION_MEMPRUEBA=<MB>: como si el monticulo tuviera ese tamano
    static const size_t lim = [] { const char* e = getenv("OBLIVION_MEMPRUEBA"); return e ? (size_t)atoi(e) << 20 : 0; }();
    const size_t t = lim && lim < tot ? lim : tot;
    return t > (size_t)mi.uordblks ? t - (size_t)mi.uordblks : 0;
}
// 29GN: ¿hay sitio para un bloque de "size" bytes? (deko3d corta el programa si su malloc falla)
bool SwCanAlloc(size_t size)
{
    static const bool test = getenv("OBLIVION_MEMPRUEBA") != nullptr;
    if (test && SwHeapFree() < size) return false;
    void* p = memalign(0x10000, size); if (!p) return false;
    free(p); return true;
}
bool SwHeapTight() { return SwHeapFree() < (350u << 20); }
size_t SwHeapFreeBytes() { return SwHeapFree(); }   // 29ID
void SwHeapLog(const char* what, size_t size)
{
    const struct mallinfo mi = mallinfo(); char b[260];
    std::snprintf(b, sizeof b, "[mem] %s (%zu KB): monticulo %u MB en uso, %u MB sueltos, %zu MB pedidos al sistema de %zu; bloques GPU %ld (%ld MB)\n", what, size >> 10,
                  (unsigned)(mi.uordblks >> 20), (unsigned)(mi.fordblks >> 20), (size_t)mi.arena >> 20, (size_t)(fake_heap_end - fake_heap_start) >> 20, g_nvN.load(), g_nvBytes.load() >> 20);
    LogSync(b);
}
bool SwHeapLow()
{
    const struct mallinfo mi = mallinfo(); const size_t tot = (size_t)(fake_heap_end - fake_heap_start);
    static int n = 0; if (n++ % 20 == 0) std::fprintf(stderr, "[nvmap] bloques %ld (%ld MB), mapeos %ld; monticulo %zu de %zu MB\n", g_nvN.load(), g_nvBytes.load() >> 20, g_nvMaps.load(), (size_t)mi.uordblks >> 20, tot >> 20);
    return (size_t)mi.uordblks + (300u << 20) > tot;
}
// ---- 29FO: peticiones al sistema, cerrojos y esperas del HILO DEL JUEGO, por sitio --------------------------------------------
// El perfil completo da ~4 % del hilo del juego en svcSendSyncRequest (peticiones IPC a servicios del sistema), ~2,7 % en
// svcArbitrateLock (cerrojos ocupados) y ~1,5 % en svcWaitProcessWideKeyAtomic, sin saber desde donde. El enlazador desvia las tres
// (--wrap en build_switch.sh) a estas funciones, que en el hilo del juego apuntan la direccion de retorno (funcion de libnx o del
// runtime) y el LR del invitado (que funcion del juego llamo al sistema), con el tiempo. El informe [cpu] los resume cada 10 s.
thread_local bool t_swGameThread = false;
extern thread_local uint64_t t_waitTag; extern thread_local uint32_t t_waitObj;   // 29IN/29IO (kobj.h)
namespace
{
struct SysSite { u64 ra; u32 glr; u8 kind; u32 n; u64 ticks; };
SysSite g_sys[256]; std::atomic<u32> g_sysLost{0};
inline void SysNote(u8 kind, u64 ra, u64 dt, u32 owner = 0)
{
    const u32 glr = kind == 1 || kind == 2 ? owner : g_threadCtx ? (u32)g_threadCtx->lr : 0;   // 29IO: en esperas, el objeto esperado   // 29HF: en cerrojos, el hilo que lo tenia (el LR del juego no vale)
    u32 i = (u32)(((ra >> 2) ^ glr ^ kind) * 2654435761u) & 255;
    for (int k = 0; k < 256; k++, i = (i + 1) & 255)
    {
        SysSite& e = g_sys[i];
        if (e.n && e.ra == ra && e.glr == glr && e.kind == kind) { e.n++; e.ticks += dt; return; }
        if (!e.n) { e.ra = ra; e.glr = glr; e.kind = kind; e.ticks = dt; e.n = 1; return; }
    }
    g_sysLost++;
}
}  // namespace
extern "C" Result __real_svcSendSyncRequest(Handle);
extern "C" Result __wrap_svcSendSyncRequest(Handle h)
{
    if (!t_swGameThread) return __real_svcSendSyncRequest(h);
    const u64 t0 = armGetSystemTick(); Result r = __real_svcSendSyncRequest(h);
    SysNote(0, (u64)__builtin_return_address(0), armGetSystemTick() - t0); return r;
}
extern "C" Result __real_svcArbitrateLock(u32, u32*, u32);
extern "C" Result __wrap_svcArbitrateLock(u32 owner, u32* addr, u32 tag)
{
    if (!t_swGameThread) return __real_svcArbitrateLock(owner, addr, tag);
    const u64 t0 = armGetSystemTick(); Result r = __real_svcArbitrateLock(owner, addr, tag);
    SysNote(1, (u64)addr, armGetSystemTick() - t0, owner); return r;   // 29HF: la direccion del cerrojo (antes, la vuelta: siempre mutexLock)
}
// 29HF: mutexLock de libnx duerme en el nucleo (svcArbitrateLock) en cuanto el cerrojo esta ocupado, y despertar cuesta ~17 us (medido en
// el hilo del juego: ~7000 por 10 s, ~1,2 % de su tiempo), aunque el otro hilo lo suelte enseguida (los cerrojos del runtime se tienen
// muy poco: copias de bloqueos, colas). Ahora se reintenta hasta ~4 us antes de dormir (los hilos del juego y de la GPU van en nucleos
// distintos). OBLIVION_GIRO=0 lo quita. [sys] cuenta los que se resuelven asi.
static const u64 kGiroTicks = [] { const char* e = std::getenv("OBLIVION_GIRO"); return e ? (u64)std::atoi(e) : 77u; }();   // 19,2 MHz: 77 = 4 us
static std::atomic<u32> g_giroOk{0};
extern "C" void __real_mutexLock(Mutex* m);
extern "C" void __wrap_mutexLock(Mutex* m)
{
    if (mutexTryLock(m)) return;
    if (kGiroTicks)
    {
        const u64 t0 = armGetSystemTick();
        do
        {
            for (int i = 0; i < 8; i++) __asm__ __volatile__("yield");
            if (mutexTryLock(m)) { if (t_swGameThread) g_giroOk.fetch_add(1, std::memory_order_relaxed); return; }
        } while (armGetSystemTick() - t0 < kGiroTicks);
    }
    __real_mutexLock(m);
}
extern "C" Result __real_svcWaitProcessWideKeyAtomic(u32*, u32*, u32, s64);
extern "C" Result __wrap_svcWaitProcessWideKeyAtomic(u32* a, u32* b, u32 tag, s64 ns)
{
    if (!t_swGameThread) return __real_svcWaitProcessWideKeyAtomic(a, b, tag, ns);
    const u64 t0 = armGetSystemTick(); Result r = __real_svcWaitProcessWideKeyAtomic(a, b, tag, ns);
    SysNote(2, t_waitTag ? t_waitTag : (u64)__builtin_return_address(0), armGetSystemTick() - t0, t_waitObj); return r;   // 29IN/29IO: quien del juego espera y a que
}
// resumen (y vacia la tabla): las 12 entradas con mas tiempo
const char* SwThreadName(u32 h);
static void SysReport()
{
    SysSite cp[256]; std::memcpy(cp, g_sys, sizeof cp); std::memset(g_sys, 0, sizeof g_sys);
    u64 tot[3] = {}; u32 cnt[3] = {};
    for (auto& e : cp) if (e.n) { tot[e.kind] += e.ticks; cnt[e.kind] += e.n; }
    std::sort(cp, cp + 256, [](const SysSite& x, const SysSite& y) { return x.ticks > y.ticks; });
    const u64 img = (u64)_start;
    char line[1536]; int n = std::snprintf(line, sizeof line, "[sys] hilo del juego (10 s): peticiones %u (%.0f ms), cerrojos %u (%.0f ms; %u resueltos sin dormir), esperas %u (%.0f ms) |",
                                           cnt[0], tot[0] / 19200.0, cnt[1], tot[1] / 19200.0, g_giroOk.exchange(0), cnt[2], tot[2] / 19200.0);
    static const char* kn[3] = {"pet", "cerr", "esp"};
    for (int i = 0; i < 12 && cp[i].n && n < (int)sizeof line - 80; i++)
    {
        if (cp[i].kind == 1) n += std::snprintf(line + n, sizeof line - n, " cerr %lx de=%s n=%u %.1fms;", cp[i].ra >= img && cp[i].ra - img < 0x8000000u ? cp[i].ra - img : cp[i].ra, SwThreadName(cp[i].glr), cp[i].n, cp[i].ticks / 19200.0);
        else if (cp[i].kind == 2) n += std::snprintf(line + n, sizeof line - n, " esp ra=%lx obj=%08X n=%u %.1fms;", cp[i].ra >= img && cp[i].ra - img < 0x8000000u ? cp[i].ra - img : cp[i].ra, cp[i].glr, cp[i].n, cp[i].ticks / 19200.0);
        else n += std::snprintf(line + n, sizeof line - n, " %s ra=%lx n=%u %.1fms;", kn[cp[i].kind], cp[i].ra >= img && cp[i].ra - img < 0x8000000u ? cp[i].ra - img : cp[i].ra, cp[i].n, cp[i].ticks / 19200.0);
    }
    std::fprintf(stderr, "%s\n", line);
}

// ---- 29FJ: reparto fijo de nucleos e informe de uso por nucleo y por hilo -------------------------------------------------------
// Antes todos los hilos podian ir a los 3 nucleos (mascara 7) y el hilo del juego y el de la GPU arrancaban en el mismo. Con la
// misma prioridad (59), Horizon reparte un nucleo compartido en turnos de 10 ms. Ahora: hilo del juego solo en el nucleo 0, hilo de
// la GPU solo en el 1, y el resto (hilos de trabajo del juego, sonido, mando, registro) en los nucleos 1 y 2: nunca le quitan el
// nucleo al juego. OBLIVION_NUCLEOS=libre vuelve al reparto anterior.
namespace
{
struct SwThr { Handle h; char name[24]; u64 last; bool used; };
SwThr g_swThr[48]; std::mutex g_swThrMu;
bool NucleosFijos() { static const bool f = [] { const char* e = std::getenv("OBLIVION_NUCLEOS"); return !(e && !std::strcmp(e, "libre")); }(); return f; }
void CpuReportLoop()
{
    svcSetThreadCoreMask(CUR_THREAD_HANDLE, 2, 0x7);
    u64 lastIdle[3] = {}, lastNow[3] = {}; bool first = true;
    for (;;)
    {
        svcSleepThread(first ? 2000000000ull : 10000000000ull);
        char line[1536]; int n = std::snprintf(line, sizeof line, "[cpu] uso de los nucleos:");
        for (int c = 0; c < 3; c++)
        {   // el tiempo libre de un nucleo solo se puede leer desde ese nucleo: el hilo salta a cada uno
            svcSetThreadCoreMask(CUR_THREAD_HANDLE, c, 1u << c);
            for (int k = 0; k < 10 && (int)svcGetCurrentProcessorNumber() != c; k++) svcSleepThread(100000ull);
            u64 idle = 0; Result rc = svcGetInfo(&idle, InfoType_IdleTickCount, INVALID_HANDLE, (u64)c); u64 now = armGetSystemTick();
            if (R_FAILED(rc)) n += std::snprintf(line + n, sizeof line - n, " %d:rc=%X", c, rc);
            else if (!first && now > lastNow[c]) n += std::snprintf(line + n, sizeof line - n, " %d:%.0f%%", c, 100.0 - 100.0 * (double)(idle - lastIdle[c]) / (double)(now - lastNow[c]));
            lastIdle[c] = idle; lastNow[c] = now;
        }
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, 2, NucleosFijos() ? 0x6 : 0x7);
        n += std::snprintf(line + n, sizeof line - n, " | hilos:");
        {
            std::lock_guard<std::mutex> lk(g_swThrMu);
            static u64 lastT = 0; u64 now = armGetSystemTick();
            for (auto& t : g_swThr)
            {
                if (!t.used) continue;
                u64 v = 0; Result rc = svcGetInfo(&v, InfoType_ThreadTickCount, t.h, UINT64_MAX);
                if (R_FAILED(rc)) rc = svcGetInfo(&v, InfoType_ThreadTickCountDeprecated, t.h, UINT64_MAX);
                if (R_FAILED(rc)) { if (n < (int)sizeof line - 40) n += std::snprintf(line + n, sizeof line - n, " %s:rc=%X", t.name, rc); continue; }
                double pct = (lastT && now > lastT && t.last) ? 100.0 * (double)(v - t.last) / (double)(now - lastT) : -1;
                if (pct >= 1 && n < (int)sizeof line - 40) n += std::snprintf(line + n, sizeof line - n, " %s:%.0f%%", t.name, pct);
                t.last = v;
            }
            lastT = now;
        }
        if (!first) { std::strcat(line, "\n"); std::fputs(line, stderr); SysReport(); }
        first = false;
    }
}
}  // namespace
// Fija el nucleo del hilo actual segun su papel (0 = hilo del juego, 1 = hilo de la GPU, 2 = el resto) y lo apunta en el informe
void SwitchPinThread(int role, const char* name)
{
    static const int prefLibre[3] = {0, 1, 2};
    static std::atomic<int> rr{0};
    int pref; u32 mask;
    { extern thread_local bool t_swGameThread; if (role == 0) t_swGameThread = true; }
    if (!NucleosFijos()) { pref = role == 2 ? (rr++ % 3) : prefLibre[role]; mask = 0x7; }
    else if (role == 0) { pref = 0; mask = 0x1; }
    else if (role == 1) { pref = 1; mask = 0x2; }
    // 29HG: los hilos de Havok (8268EBA8 x3) se despertaban en el nucleo 1, ocupado al 80-95 % por el hilo de la GPU, y tardaban en
    // correr con g_kobjMutex ya en su poder (el nucleo se lo da al despertar): el hilo del juego esperaba ~3000 veces por 10 s, hasta
    // ~60 us. Ahora todos los del resto empiezan en el nucleo 2 (20-35 % de uso); con la mascara 1|2 el sistema aun puede llevarlos al 1
    // si el 2 se llena. OBLIVION_NUCLEOS=alterna vuelve a repartirlos 1/2.
    else { static const bool alt = [] { const char* e = std::getenv("OBLIVION_NUCLEOS"); return e && !std::strcmp(e, "alterna"); }(); pref = alt ? ((rr++ & 1) ? 1 : 2) : 2; mask = 0x6; }
    svcSetThreadCoreMask(CUR_THREAD_HANDLE, pref, mask);
    if (!name) return;
    std::lock_guard<std::mutex> lk(g_swThrMu);
    for (auto& t : g_swThr) if (!t.used) { t.used = true; t.h = threadGetCurHandle(); t.last = 0; std::snprintf(t.name, sizeof t.name, "%s", name); break; }
    static bool started = false;
    if (!started) { started = true; std::thread(CpuReportLoop).detach(); }
}
bool NucleosFijosPub() { return NucleosFijos(); }
void SwitchIoTotals(uint64_t out[3]) { out[0] = g_ioN[0] + g_ioN[1]; out[1] = g_ioBytes[0] + g_ioBytes[1]; out[2] = g_ioUs[0] + g_ioUs[1]; }   // 29IA
void SwitchWorkerCores()   // 29IP (kernel_obj.cpp)
{
    // 29IQ: apagado de serie. En la consola la prioridad 60 no se puede poner (rc E001: 59 es la mas baja permitida), asi que en el
    // nucleo 0 compartian turnos de 10 ms con el hilo del juego; en la consola no se vio ganancia (22,7 frente a 22,6 fps con ~1100
    // dibujos). OBLIVION_AYUDANTES=1 lo enciende.
    static const bool on = [] { const char* e = std::getenv("OBLIVION_AYUDANTES"); return e && std::atoi(e) == 1; }();
    if (!on || !NucleosFijos()) return;
    Result r1 = svcSetThreadCoreMask(CUR_THREAD_HANDLE, 2, 0x5), r2 = svcSetThreadPriority(CUR_THREAD_HANDLE, 60);
    static std::atomic<int> nl{0};
    if (nl++ < 3) std::fprintf(stderr, "[nucleos] hilo de trabajo del juego: nucleos 0 y 2, prioridad 60 (rc %X %X)\n", (unsigned)r1, (unsigned)r2);
}
void SwitchPinOnly(int core) { if (NucleosFijos()) svcSetThreadCoreMask(CUR_THREAD_HANDLE, core, 1u << core); }   // 29HS: el hilo ayudante de copias, solo en su nucleo
// 29HF: nombre del hilo (de los apuntados para el informe [cpu]) con ese handle; el SysNote de cerrojos agrupa por (cerrojo, dueno)
const char* SwThreadName(u32 h)
{
    static thread_local char buf[4][24]; static thread_local int k = 0;
    std::lock_guard<std::mutex> lk(g_swThrMu);
    for (auto& t : g_swThr) if (t.used && t.h == h) return t.name;
    char* b = buf[k++ & 3]; std::snprintf(b, 24, "h%X", h); return b;
}
// Quita el hilo actual del informe (antes de terminar: su handle deja de valer)
void SwitchThreadForget()
{
    Handle h = threadGetCurHandle();
    std::lock_guard<std::mutex> lk(g_swThrMu);
    for (auto& t : g_swThr) if (t.used && t.h == h) t.used = false;
}

// ---- pthread_detach: libnx no implementa __syscall_thread_detach y pthread_detach devuelve ENOSYS; std::thread::detach()
// lo convierte en una excepcion y el programa abortaba sin mensaje nada mas crear su primer hilo (29CW). Los hilos del
// runtime viven lo mismo que el programa: "desacoplar" es simplemente no esperarlos (el objeto del hilo no se libera).
extern "C" int __syscall_thread_detach(struct __pthread_t*) { return 0; }

// ---- timegm (no esta en newlib) -----------------------------------------------------------------------------------------------
extern "C" time_t timegm(struct tm* t)
{
    static const int cum[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    long y = t->tm_year + 1900, m = t->tm_mon;
    long days = (y - 1970) * 365 + ((y - 1969) / 4) - ((y - 1901) / 100) + ((y - 1601) / 400) + cum[m] + t->tm_mday - 1;
    if (m > 1 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) days++;
    return (time_t)(((days * 24 + t->tm_hour) * 60 + t->tm_min) * 60 + t->tm_sec);
}

// ---- pread/pwrite (newlib no los trae) y mmap minimo ----------------------------------------------------------------------
// pread/pwrite con lseek + read bajo un cerrojo (la posicion del descriptor es compartida entre hilos)
static std::mutex g_prwMu;
// 29FH: cache de lectura para los ficheros abiertos SOLO para leer (los datos del juego): cada pread pequeno era una peticion al
// sistema de ficheros de la consola (svcSendSyncRequest, ~5 % del hilo del juego). Las lecturas de menos de 32 KB se sirven de un
// bloque de 64 KB leido de una vez; las grandes van directas. Se activa al abrir en solo lectura y se borra al cerrar.
struct SwRdCache { off_t start = -1; size_t len = 0; std::vector<uint8_t> buf; };
static std::unordered_map<int, SwRdCache> g_rdCache;
static long g_rdHit = 0, g_rdMiss = 0, g_rdBig = 0;
void SwReadCacheEnable(int fd) { std::lock_guard<std::mutex> lk(g_prwMu); g_rdCache[fd] = SwRdCache{}; }
void SwReadCacheDrop(int fd) { std::lock_guard<std::mutex> lk(g_prwMu); g_rdCache.erase(fd); }
static ssize_t PreadRaw(int fd, void* buf, size_t n, off_t off)
{
    off_t old = lseek(fd, 0, SEEK_CUR);
    if (lseek(fd, off, SEEK_SET) < 0) return -1;
    ssize_t r = read(fd, buf, n);
    lseek(fd, old, SEEK_SET);
    return r;
}
extern "C" ssize_t pread(int fd, void* buf, size_t n, off_t off)
{
    const u64 io0 = armGetSystemTick(); const int ioK = t_swGameThread ? 0 : 1;
    std::lock_guard<std::mutex> lk(g_prwMu);
    g_ioLockUs[ioK] += (armGetSystemTick() - io0) * 10 / 192; g_ioN[ioK]++; g_ioBytes[ioK] += n;
    struct IoT { u64 t; int k; ~IoT() { g_ioUs[k] += (armGetSystemTick() - t) * 10 / 192; } } ioT{io0, ioK};   // 29GE
    auto it = g_rdCache.find(fd);
    if (it != g_rdCache.end())
    {
        SwRdCache& c = it->second;
        if (n >= (32u << 10)) { g_rdBig++; return PreadRaw(fd, buf, n, off); }
        if (!(c.start >= 0 && off >= c.start && (size_t)(off - c.start) + n <= c.len))
        {
            c.buf.resize(64u << 10);
            ssize_t r = PreadRaw(fd, c.buf.data(), c.buf.size(), off);
            if (r < 0) { c.start = -1; return r; }
            c.start = off; c.len = (size_t)r; g_rdMiss++;
        }
        else g_rdHit++;
        if (((g_rdHit + g_rdMiss) & 16383) == 0) std::fprintf(stderr, "[ficheros] cache de lectura: %ld aciertos, %ld lecturas de 64 KB, %ld lecturas grandes directas\n", g_rdHit, g_rdMiss, g_rdBig);
        size_t avail = c.len > (size_t)(off - c.start) ? c.len - (size_t)(off - c.start) : 0;
        size_t k = std::min(n, avail);
        std::memcpy(buf, c.buf.data() + (off - c.start), k);
        return (ssize_t)k;
    }
    off_t old = lseek(fd, 0, SEEK_CUR);
    if (lseek(fd, off, SEEK_SET) < 0) return -1;
    ssize_t r = read(fd, buf, n);
    lseek(fd, old, SEEK_SET);
    return r;
}
extern "C" ssize_t pwrite(int fd, const void* buf, size_t n, off_t off)
{
    std::lock_guard<std::mutex> lk(g_prwMu);
    { auto it = g_rdCache.find(fd); if (it != g_rdCache.end()) it->second.start = -1; }   // 29FH
    off_t old = lseek(fd, 0, SEEK_CUR);
    if (lseek(fd, off, SEEK_SET) < 0) return -1;
    ssize_t r = write(fd, buf, n);
    lseek(fd, old, SEEK_SET);
    return r;
}
extern "C" void* mmap(void*, size_t len, int, int flags, int fd, off_t off)
{
    void* p = std::malloc(len ? len : 1);
    if (!p) return (void*)-1;
    if (flags & 0x20) { std::memset(p, 0, len); return p; }
    if (pread(fd, p, len, off) < 0) { std::free(p); return (void*)-1; }
    return p;
}
extern "C" int munmap(void* p, size_t) { std::free(p); return 0; }

// ---- dlopen/dlsym con funciones enlazadas -----------------------------------------------------------------------------------
namespace
{
struct Sym { const char* n; void* p; };
#define E(f) {#f, (void*)&f}
const Sym kEgl[] = {E(eglGetProcAddress), E(eglInitialize), E(eglBindAPI), E(eglChooseConfig), E(eglCreateContext), E(eglMakeCurrent), E(eglGetDisplay),
                    E(eglCreatePbufferSurface), E(eglCreateWindowSurface), E(eglSwapBuffers), E(eglSwapInterval), E(eglQuerySurface), E(eglGetError), E(eglTerminate)};
const Sym kSdl[] = {E(SDL_Init), E(SDL_InitSubSystem), E(SDL_GetError), E(SDL_OpenAudioDevice), E(SDL_PauseAudioDevice), E(SDL_QueueAudio), E(SDL_GetQueuedAudioSize)};
#undef E
char g_dlerr[96];
}
extern "C" void* dlopen(const char* file, int)
{
    if (!file) return nullptr;
    if (std::strstr(file, "libEGL")) return (void*)kEgl;
    if (std::strstr(file, "libSDL2")) return (void*)kSdl;
    snprintf(g_dlerr, sizeof g_dlerr, "%s no existe en la Switch", file);
    return nullptr;
}
extern "C" void* dlsym(void* h, const char* name)
{
    if (h == (void*)kEgl) { for (auto& s : kEgl) if (!std::strcmp(s.n, name)) return s.p; return (void*)eglGetProcAddress(name); }
    if (h == (void*)kSdl) for (auto& s : kSdl) if (!std::strcmp(s.n, name)) return s.p;
    return nullptr;
}
extern "C" int dlclose(void*) { return 0; }
extern "C" char* dlerror(void) { return g_dlerr; }
#endif

// ---- 29GK: medida para la compilacion guiada por perfil (solo con -DOBLIVION_PGO_GEN: tools/build_switch.sh con PGO=gen) -----------
// El codigo del juego lleva contadores (GCC -fprofile-generate). Cada 30 s se vuelcan todos a sdmc:/oblivion/pgo.bin como una lista de
// [nombre][datos .gcda]; tools/switch_pgo.py los separa para PGO=use.
#ifdef OBLIVION_PGO_GEN
extern "C"
{
struct gcov_info;
extern const struct gcov_info* const __start_gcovinfo[];
extern const struct gcov_info* const __stop_gcovinfo[];
void __gcov_info_to_gcda(const struct gcov_info*, void (*)(const char*, void*), void (*)(const void*, unsigned, void*), void* (*)(unsigned, void*), void*);
}
void SwitchPgoStart()
{
    std::thread([] {
        SwitchPinThread(2, nullptr);
        std::fprintf(stderr, "[pgo] compilacion de medida: %d ficheros con contadores; se guarda cada 30 s en sdmc:/oblivion/pgo.bin\n", (int)(__stop_gcovinfo - __start_gcovinfo));
        for (int n = 1;; n++)
        {
            std::this_thread::sleep_for(std::chrono::seconds(30));
            const u64 t0 = armGetSystemTick();
            struct W { FILE* f; std::vector<unsigned char> b; std::vector<void*> al; std::string name; size_t tot; } w{};
            w.f = std::fopen("sdmc:/oblivion/pgo.tmp", "wb"); if (!w.f) { std::fprintf(stderr, "[pgo] no se pudo abrir pgo.tmp\n"); continue; }
            for (auto p = __start_gcovinfo; p != __stop_gcovinfo; ++p)
            {
                w.b.clear(); w.name.clear();
                __gcov_info_to_gcda(*p, [](const char* nm, void* a) { ((W*)a)->name = nm ? nm : "?"; },
                    [](const void* d, unsigned len, void* a) { auto* q = (const unsigned char*)d; ((W*)a)->b.insert(((W*)a)->b.end(), q, q + len); },
                    [](unsigned len, void* a) -> void* { void* m = std::calloc(1, len); ((W*)a)->al.push_back(m); return m; }, &w);
                for (void* m : w.al) std::free(m); w.al.clear();
                u32 h[2] = {(u32)w.name.size(), (u32)w.b.size()};
                std::fwrite(h, 1, sizeof h, w.f); std::fwrite(w.name.data(), 1, w.name.size(), w.f); std::fwrite(w.b.data(), 1, w.b.size(), w.f);
                w.tot += w.b.size() + w.name.size() + 8;
            }
            const bool ok = !std::ferror(w.f); std::fclose(w.f);
            if (ok) { std::remove("sdmc:/oblivion/pgo.bin"); std::rename("sdmc:/oblivion/pgo.tmp", "sdmc:/oblivion/pgo.bin"); }
            std::fprintf(stderr, "[pgo] volcado %d: %zu KB en %.0f ms%s\n", n, w.tot >> 10, (armGetSystemTick() - t0) / 19200.0, ok ? "" : " CON ERROR");
        }
    }).detach();
}
#else
void SwitchPgoStart() {}
#endif
