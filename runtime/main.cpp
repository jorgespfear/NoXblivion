// Cargador mínimo del port de Oblivion (Xbox 360) -> código recompilado.
// Estado: ESQUELETO. Reserva la memoria de la consola, coloca el ejecutable,
// rellena la tabla de funciones y arranca el punto de entrada del juego.
// Todo lo que el juego pida al "sistema Xbox" cae en un stub que avisa (imports_stub.cpp).
//
// Uso:  oblivion_port default.xex
namespace dkgl { void ShPackPrueba(); }   // dkgl.cpp
#include "version.h"
#include "repdib.h"   // 30EY
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>
#include <thread>
#include <chrono>
#include <atomic>

#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>
#include <exception>
#ifdef __SWITCH__
#include <switch.h>
#endif
#ifndef __SWITCH__
#include <execinfo.h>
#include <ucontext.h>
#include <signal.h>
#include <sys/mman.h>
#endif

#include "guest.h"
#include <image.h>
#include <string>
#ifndef __SWITCH__
#include <xmmintrin.h>
#endif
// 23BL: modo de coma flotante como la Xbox 360 (idea de NXOblivion/ReXGlue): FZ + DAZ en MXCSR, los numeros denormales se tratan
// como cero (las VMX de Xenon no los usan) y no frenan la CPU. OBLIVION_FPMODE=0 lo quita.
void GuestFpMode()
{
    static const bool on = [] { const char* e = std::getenv("OBLIVION_FPMODE"); return !(e && std::atoi(e) == 0); }();
#ifdef __SWITCH__
    // ARM: FPCR.FZ (bit 24) trata los denormales como cero en entradas y resultados (= FZ + DAZ de x86)
    if (on) { uint64_t c; __asm__ __volatile__("mrs %0, fpcr" : "=r"(c)); c |= 1ull << 24; __asm__ __volatile__("msr fpcr, %0" : : "r"(c)); }
#else
    if (on) _mm_setcsr(_mm_getcsr() | 0x8040u);   // FZ (bit 15) + DAZ (bit 6)
#endif
}

static constexpr uint64_t kGuestSpace = 0x100000000ull;  // 4 GB virtuales

[[noreturn]] void GuestUnimplementedImport(const char* name, PPCContext& ctx)
{
    std::fprintf(stderr,
        "\n[IMPORT SIN IMPLEMENTAR] %s\n"
        "  r3=%08X r4=%08X r5=%08X r6=%08X  (argumentos del invitado)\n",
        name, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
    std::exit(2);
}

// Informe de fallos: dice qué dirección se tocó, en qué función de anfitrión ocurrió y qué funciones
// recompiladas del juego había activas (se buscan direcciones de retorno en la pila).
thread_local PPCContext* g_threadCtx = nullptr;  // contexto de CPU del hilo actual (para el informe de fallos)

#ifdef __SWITCH__
// Switch: sin señales. Los fallos los recoge __libnx_exception_handler (switch_platform.cpp).
void InstallAltStack() {}
static void InstallCrashHandler() { GuestFpMode(); std::atexit([] { std::fprintf(stderr, "[salida] el proceso termina con exit() normal\n"); }); }
#else
static void PrintSym(void* addr)
{
    Dl_info di{};
    char line[300];
    int n;
    if (dladdr(addr, &di) && di.dli_sname)
        n = snprintf(line, sizeof line, "   %s +0x%lx\n", di.dli_sname, (unsigned long)((char*)addr - (char*)di.dli_saddr));
    else
        n = snprintf(line, sizeof line, "   ?? %p (base %p)\n", addr, di.dli_fbase);
    write(2, line, n);
}

static void CrashHandler(int sig, siginfo_t* info, void* uctx)
{
    char msg[600];
    uintptr_t a = (uintptr_t)info->si_addr;
    uintptr_t b = (uintptr_t)g_base;
    ucontext_t* uc = (ucontext_t*)uctx;
    int n = snprintf(msg, sizeof msg, "\n[FALLO] senal %d, direccion host %p", sig, info->si_addr);
    if (a - b < 0x100000000ull)
        n += snprintf(msg + n, sizeof msg - n, " = direccion del JUEGO 0x%08X", (unsigned)(a - b));
    n += snprintf(msg + n, sizeof msg - n, "\n[FALLO] instruccion que fallo:\n");
    write(2, msg, n);
    uintptr_t rip = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
    uintptr_t rsp = (uintptr_t)uc->uc_mcontext.gregs[REG_RSP];
    PrintSym((void*)rip);
    {
        auto& g = uc->uc_mcontext.gregs;
        char hb[900];
        int k = snprintf(hb, sizeof hb,
            "[FALLO] host: rip=%p base=%p ctx=%p\n[FALLO] host: rax=%llx rcx=%llx rdx=%llx rbx=%llx rbp=%llx rsi=%llx rdi=%llx\n[FALLO] bytes en rip:",
            (void*)rip, g_base, (void*)g_threadCtx,
            (unsigned long long)g[REG_RAX], (unsigned long long)g[REG_RCX], (unsigned long long)g[REG_RDX],
            (unsigned long long)g[REG_RBX], (unsigned long long)g[REG_RBP], (unsigned long long)g[REG_RSI],
            (unsigned long long)g[REG_RDI]);
        for (int i = 0; i < 16; i++) k += snprintf(hb + k, sizeof hb - k, " %02x", ((unsigned char*)rip)[i]);
        k += snprintf(hb + k, sizeof hb - k, "\n[FALLO] bytes ANTES de rip (-48..-1):");
        for (int i = -48; i < 0; i++) k += snprintf(hb + k, sizeof hb - k, " %02x", ((unsigned char*)rip)[i]);
        k += snprintf(hb + k, sizeof hb - k, "\n");
        write(2, hb, k);
        // 22AO: con -O2 rbp es un registro mas: solo se lee el marco si rbp apunta a la pila de este hilo (si no, el
        // propio informe fallaba y se perdia el resto). Antes de nada, la pila de llamadas del anfitrion (tablas de unwind).
        {
            write(2, "[FALLO] pila de llamadas (backtrace):\n", 38);
            void* bt[48]; int nb = backtrace(bt, 48);
            for (int i = 0; i < nb; i++) PrintSym(bt[i]);
        }
        uintptr_t stLo = 0, stHi = 0;
        { pthread_attr_t at0; void* sb0 = nullptr; size_t ss0 = 0; if (pthread_getattr_np(pthread_self(), &at0) == 0) { pthread_attr_getstack(&at0, &sb0, &ss0); stLo = (uintptr_t)sb0; stHi = stLo + ss0; pthread_attr_destroy(&at0); } }
        if ((uintptr_t)g[REG_RBP] >= stLo + 0x100 && (uintptr_t)g[REG_RBP] + 0x20 < stHi)
        // Marco de pila de la función que falló (para ver si el puntero a ctx guardado en [rbp-8] se corrompió).
        {
            uintptr_t fp0 = (uintptr_t)g[REG_RBP];
            char fb[900]; int q = snprintf(fb, sizeof fb, "[FALLO] marco de pila (rbp-0x60 .. rbp+0x10):");
            for (int i = -12; i <= 2; i++)
            {
                if (i % 4 == 0) q += snprintf(fb + q, sizeof fb - q, "\n   ");
                q += snprintf(fb + q, sizeof fb - q, " %016llx", (unsigned long long)*(uint64_t*)(fp0 + i * 8));
            }
            q += snprintf(fb + q, sizeof fb - q, "\n");
            write(2, fb, q);
        }
        // Pila de llamadas real: con -O0 cada función del juego conserva la cadena de rbp.
        write(2, "[FALLO] pila de llamadas (cadena rbp):\n", 39);
        uintptr_t fp = (uintptr_t)g[REG_RBP];
        pthread_attr_t at; void* sb = nullptr; size_t ss = 0;
        uintptr_t lo = 0, hi = ~(uintptr_t)0;
        if (pthread_getattr_np(pthread_self(), &at) == 0) { pthread_attr_getstack(&at, &sb, &ss); lo = (uintptr_t)sb; hi = lo + ss; }
        for (int i = 0; i < 40 && fp >= lo && fp + 16 <= hi && (fp & 7) == 0; i++)
        {
            uintptr_t ret = *(uintptr_t*)(fp + 8), nfp = *(uintptr_t*)fp;
            PrintSym((void*)ret);
            if (nfp <= fp) break;
            fp = nfp;
        }
    }
    if (g_threadCtx)
    {
        PPCContext& c = *g_threadCtx;
        n = snprintf(msg, sizeof msg,
            "[FALLO] registros del juego en este hilo: ctr=%08X lr=%08X r1=%08X r3=%08X r4=%08X r5=%08X r10=%08X r11=%08X r12=%08X\n"
            "[FALLO] registros (64 bits): r0=%016llX r28=%016llX r29=%016llX r30=%016llX r31=%016llX\n",
#ifdef PPC_CONFIG_CTR_AS_LOCAL
            0u, (unsigned)c.lr,   // 30AA: codigo de la Switch compilado en el PC (ctr es variable local)
#else
            c.ctr.u32, (unsigned)c.lr,
#endif c.r1.u32, c.r3.u32, c.r4.u32, c.r5.u32, c.r10.u32, c.r11.u32, c.r12.u32,
            (unsigned long long)c.r0.u64, (unsigned long long)c.r28.u64, (unsigned long long)c.r29.u64,
            (unsigned long long)c.r30.u64, (unsigned long long)c.r31.u64);
        write(2, msg, n);
        {   // tabla de saltos de sub_82120610 (debe contener direcciones 0x8212xxxx)
            n = snprintf(msg, sizeof msg, "[FALLO] tabla 82120688 (+0x3c=idx15):");
            write(2, msg, n);
            for (int i = 0; i < 40; i++)
            {
                if (i % 8 == 0) write(2, "\n   ", 4);
                uint32_t be = *(uint32_t*)((char*)g_base + 0x82120688u + 4 * i);
                n = snprintf(msg, sizeof msg, " %08X", __builtin_bswap32(be));
                write(2, msg, n);
            }
            write(2, "\n", 1);
        }
        // Volcado de los objetos a los que apuntan r28..r31 y r3 (para ver qué campos están rellenos).
        struct { const char* nm; uint32_t v; } rs[] = { {"r31", c.r31.u32}, {"r30", c.r30.u32}, {"r29", c.r29.u32}, {"r28", c.r28.u32}, {"r3", c.r3.u32} };
        for (auto& r : rs)
        {
            if (r.v < 0x1000 || r.v > 0xFFFFFF00 || !GuestIsCommitted(r.v) || !GuestIsCommitted(r.v + 0x7F)) continue;
            n = snprintf(msg, sizeof msg, "[FALLO] memoria en %s=%08X:", r.nm, r.v);
            write(2, msg, n);
            for (int i = 0; i < 32; i++)
            {
                if (i % 8 == 0) write(2, "\n   ", 4);
                uint32_t be = *(uint32_t*)((char*)g_base + r.v + 4 * i);
                n = snprintf(msg, sizeof msg, " %08X", __builtin_bswap32(be));
                write(2, msg, n);
            }
            write(2, "\n", 1);
        }
    }
    {   // diagnostico: OBLIVION_CRASHDUMP=<dir hex>,<tam hex>: guarda esa memoria del juego en fallo_memoria.bin
        const char* e = std::getenv("OBLIVION_CRASHDUMP");
        if (e)
        {
            uint32_t a = (uint32_t)std::strtoul(e, nullptr, 16); const char* c = std::strchr(e, ',');
            uint32_t len = c ? (uint32_t)std::strtoul(c + 1, nullptr, 16) : 0x1000;
            int fd = open("fallo_memoria.bin", O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd >= 0) { for (uint32_t o = 0; o < len; o += 0x1000) if (GuestIsCommitted(a + o)) write(fd, (char*)g_base + a + o, 0x1000); else { static char z[0x1000]; write(fd, z, 0x1000); } close(fd); }
            write(2, "[FALLO] memoria guardada en fallo_memoria.bin\n", 46);
        }
    }
    static const char hdr[] = "[FALLO] funciones activas (de mas reciente a mas antigua):\n";
    write(2, hdr, sizeof hdr - 1);
    int shown = 0;
    uintptr_t stackEnd = rsp + 6000 * sizeof(void*);
    pthread_attr_t pa;
    if (pthread_getattr_np(pthread_self(), &pa) == 0)
    {
        void* sa; size_t ssz;
        if (pthread_attr_getstack(&pa, &sa, &ssz) == 0) stackEnd = (uintptr_t)sa + ssz;
        pthread_attr_destroy(&pa);
    }
    for (int i = 0; rsp + (i + 1) * sizeof(void*) <= stackEnd && i < 20000 && shown < 24; i++)
    {
        void* v = ((void**)rsp)[i];
        Dl_info di{};
        if (dladdr(v, &di) && di.dli_sname && (std::strncmp(di.dli_sname, "__imp__", 7) == 0 || std::strncmp(di.dli_sname, "sub_", 4) == 0))
        { PrintSym(v); shown++; }
    }
    _exit(128 + sig);
}

// Pila alternativa por hilo: así el informe de fallo también sale si el fallo es un desbordamiento de pila.
void InstallAltStack()
{
    static thread_local bool done = false;
    if (done) return;
    done = true;
    const size_t sz = 256 * 1024;
    void* p = mmap(nullptr, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return;
    stack_t ss{}; ss.ss_sp = p; ss.ss_size = sz; ss.ss_flags = 0;
    sigaltstack(&ss, nullptr);
}

static void ExitNote() { static const char t[] = "[salida] el proceso termina con exit() normal\n"; (void)!write(2, t, sizeof t - 1); }

static void InstallCrashHandler()
{
    InstallAltStack();
    GuestFpMode();
    std::atexit(ExitNote);
    struct sigaction sa{}; sa.sa_sigaction = CrashHandler; sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, nullptr); sigaction(SIGFPE, &sa, nullptr);
    sigaction(SIGBUS, &sa, nullptr); sigaction(SIGILL, &sa, nullptr);
    sigaction(SIGTRAP, &sa, nullptr); sigaction(SIGABRT, &sa, nullptr); sigaction(SIGTERM, &sa, nullptr); sigaction(SIGHUP, &sa, nullptr);
}
#endif

void WatchdogRegister(uint32_t id, PPCContext* ctx);
void WatchdogStart();
// 29HP: modo de coma flotante del codigo generado (switch_fold.py lo usa en ppc_context.h; el del PC no lo mira). 0 = como lo genera
// XenonRecomp, 1 = sin msr fpcr repetidos (exacto, por defecto), 2 = un solo modo (no exacto con desnormales escalares).
int g_fpModo = [] { const char* e = std::getenv("OBLIVION_FPMODO"); return e ? std::atoi(e) : 1; }();
int main(int argc, char** argv)
{
#define OBLIVION_VERSION "2026-12-31LX28 (NoXblivion " NOX_VERSION ")"
    std::fprintf(stderr, "[version] runtime " OBLIVION_VERSION ", compilado %s %s\n", __DATE__, __TIME__);
#ifdef __SWITCH__
    void SwitchInit(); SwitchInit();   // registro en la SD y por red, variables por defecto, sockets
    void SwitchPgoStart(); SwitchPgoStart();   // 29GK: solo hace algo en la compilacion de medida (PGO=gen)
    std::fprintf(stderr, "[version] runtime " OBLIVION_VERSION ", compilado %s %s\n", __DATE__, __TIME__);
    std::set_terminate([] {
        const char* what = "(sin excepcion)";
        try { if (auto e = std::current_exception()) std::rethrow_exception(e); } catch (const std::exception& x) { what = x.what(); } catch (...) { what = "(excepcion desconocida)"; }
        std::fprintf(stderr, "[FALLO] std::terminate: %s\n", what); svcSleepThread(500000000ull); std::_Exit(3); });
    // desde hbmenu no hay argumentos: default.xex en su sitio de la SD
    static char defXex[] = "sdmc:/oblivion/default.xex";
    static char* swArgv[2] = {argv && argc > 0 ? argv[0] : defXex, defXex};
    if (argc < 2) { argv = swArgv; argc = 2; }
#define SWTRAZA(x) std::fprintf(stderr, "[arranque] %s\n", x)
#else
#define SWTRAZA(x) ((void)0)
#endif
    if (argc < 2)
    {
        std::fprintf(stderr, "Uso: %s default.xex\n", argv[0]);
        return 1;
    }

    RepdibInicia();   // 30EY
    SWTRAZA("manejador de fallos");
    InstallCrashHandler();
    { void StartHostProfiler(); StartHostProfiler(); }
    { void StartTexHunt(); StartTexHunt(); }
    { void StartWTrap(); StartWTrap(); }
    SWTRAZA(argv[1]);
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<uint8_t> file((std::istreambuf_iterator<char>(f)), {});
    { char b[64]; std::snprintf(b, sizeof b, "xex leido: %zu bytes", file.size()); SWTRAZA(b); }
    if (file.empty())
    {
        std::fprintf(stderr, "No se pudo leer %s\n", argv[1]);
        return 1;
    }

    Image image = Image::ParseImage(file.data(), file.size());
    SWTRAZA("imagen analizada");
    if (image.base != PPC_IMAGE_BASE || image.size != PPC_IMAGE_SIZE)
    {
        std::fprintf(stderr, "El ejecutable no coincide con el código recompilado "
                             "(base=%zX size=%X; se esperaba %llX / %llX).\n",
                     image.base, image.size,
                     (unsigned long long)PPC_IMAGE_BASE, (unsigned long long)PPC_IMAGE_SIZE);
        return 1;
    }

    // 1) Reservar los 4 GB de direcciones del invitado (sin memoria física todavía).
    // Con 2 GB de guarda a cada lado (PROT_NONE): una direccion mal extendida
    // en signo (base + int64 negativo) falla en la instruccion culpable en vez
    // de pisar la pila del anfitrion.
#ifdef __SWITCH__
    { uint8_t* GuestReserveSpace(uint64_t); g_base = GuestReserveSpace(kGuestSpace); if (!g_base) return 1;
      std::fprintf(stderr, "[memoria] espacio del invitado en %p\n", g_base); }
#else
    const uint64_t kGuard = 2ull << 30;
    void* reservedAll = mmap(nullptr, kGuestSpace + 2 * kGuard, PROT_NONE,
                             MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    void* reserved = reservedAll == MAP_FAILED ? reservedAll
                         : static_cast<uint8_t*>(reservedAll) + kGuard;
    if (reserved == MAP_FAILED)
    {
        std::perror("mmap (reserva de 4 GB)");
        return 1;
    }
    g_base = static_cast<uint8_t*>(reserved);
    if (std::getenv("OBLIVION_BASEBAJA"))
    {   // 30EN (prueba): como en la consola con la region de pila en 0x25C00000: 0x40000000 del juego en 0x26000000 y la base "negativa"
        const uint64_t lo = 0x26000000ull, n = 0x100000000ull - 0x40000000ull;
        void* p = mmap((void*)lo, n, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
        if (p != (void*)lo) { std::perror("mmap (base baja)"); return 1; }
        g_base = (uint8_t*)(lo - 0x40000000ull);
        std::fprintf(stderr, "[memoria] prueba: base negativa %p\n", g_base);
    }
#endif

    // 2) Imagen del ejecutable.
    GuestCommit(PPC_IMAGE_BASE, PPC_IMAGE_SIZE);
    std::memcpy(g_base + PPC_IMAGE_BASE, image.data.get(), image.size);
    if (const char* pk = std::getenv("OBLIVION_POKE"))
    {   // 23BB diagnostico: OBLIVION_POKE=dir=byte,dir=byte (hex): cambia bytes de la imagen al cargar (p. ej. ajustes por defecto del juego)
        std::string all(pk); size_t pos = 0;
        while (pos < all.size())
        {
            size_t e = all.find(',', pos); if (e == std::string::npos) e = all.size();
            std::string it = all.substr(pos, e - pos); size_t eq = it.find('=');
            if (eq != std::string::npos)
            {
                uint32_t a = (uint32_t)std::strtoul(it.substr(0, eq).c_str(), nullptr, 16), v = (uint32_t)std::strtoul(it.substr(eq + 1).c_str(), nullptr, 16);
                if (a >= PPC_IMAGE_BASE && a < PPC_IMAGE_BASE + image.size) { std::fprintf(stderr, "[diag] poke %08X: %02X -> %02X\n", a, g_base[a], v & 0xFF); g_base[a] = (uint8_t)v; }
            }
            pos = e + 1;
        }
    }
    if (const char* dp = std::getenv("OBLIVION_DUMPIMAGE"))
    {   // 23BB diagnostico: guarda la imagen descomprimida del ejecutable (para buscar textos y datos)
        if (FILE* f = std::fopen(dp, "wb")) { std::fwrite(image.data.get(), 1, image.size, f); std::fclose(f); std::fprintf(stderr, "[diag] imagen guardada en %s (base %08zX, %zu bytes)\n", dp, (size_t)image.base, (size_t)image.size); }
    }
    InitKernelVariables(file);  // variables importadas (necesita la imagen ya cargada) + cabecera del XEX

    // 3) Tabla de funciones (8 bytes por cada 4 de código), justo tras la imagen.
    const uint64_t tableBase = PPC_IMAGE_BASE + PPC_IMAGE_SIZE;
    GuestCommit(tableBase, PPC_CODE_SIZE * 2);
    for (size_t i = 0; PPCFuncMappings[i].guest != 0; i++)
    {
        auto** slot = reinterpret_cast<PPCFunc**>(
            g_base + tableBase + (PPCFuncMappings[i].guest - PPC_CODE_BASE) * 2);
        *slot = PPCFuncMappings[i].host;
    }

    // 4) Pila y datos por hilo del hilo principal.
    GuestMapPhysicalAliases();
    GuestCommit(kStackBase, kStackSize);

    // Registros de hardware accesibles directamente desde el juego (en la consola son MMIO):
    // GPU Xenos (0x7FC80000) y decodificador de audio XMA (0x7FEA0000). Por ahora son memoria
    // normal a cero: las lecturas devuelven 0 y las escrituras no hacen nada. PENDIENTE: emular
    // su comportamiento (estado de la GPU, contextos XMA) cuando se implementen gráficos y audio.
    GuestCommit(0x7FC80000, 0x00080000);
    GuestCommit(0x7FEA0000, 0x00010000);

    PPCContext ctx{};
    ctx.fpscr.loadFromHost();
    ctx.r1.u64  = kStackBase + kStackSize - 0x100;
    ctx.r13.u64 = CreateThreadBlock(1, kStackBase, kStackSize);

    {   // 29GM: opciones internas del motor (las de Oblivion.ini; en la Xbox van en el ejecutable: 638). OBLIVION_INI="nombre=valor;..."
        // con el nombre completo, p. ej. "fMaxTime:HAVOK=0.033". Cada opcion es {valor, puntero al nombre} en la zona de datos.
        if (const char* q = std::getenv("OBLIVION_INI_LISTA"))   // 29HE: lista las opciones cuyo nombre contiene q (con su valor)
            for (uint32_t a = 0x82A50000u; a < 0x82B0F340u; a += 4)
            {
                const uint32_t p = GLoad32(a);
                if (p < 0x82000400u || p >= 0x820C5000u) continue;
                const char* nm = (const char*)(g_base + p); size_t ln = strnlen(nm, 80);
                if (ln < 3 || ln >= 80 || !std::strstr(nm, q)) continue;
                bool ok = true; for (size_t k = 0; k < ln; k++) if (nm[k] < 32 || nm[k] > 126) ok = false;
                if (!ok || !std::strchr("fbiusS", nm[0])) continue;
                const uint32_t v = GLoad32(a - 4); float f; std::memcpy(&f, &v, 4);
                std::fprintf(stderr, "[ini-lista] %s = %08X (%s)\n", nm, v, nm[0] == 'f' ? std::to_string(f).c_str() : nm[0] == 'b' ? std::to_string(v >> 24).c_str() : std::to_string((int32_t)v).c_str());
            }
        const char* ini = std::getenv("OBLIVION_INI");
        std::string l = ini ? ini : "";
        if (const char* m = std::getenv("OBLIVION_INI_MENU"); m && *m) { if (!l.empty()) l += ";"; l += m; }   // 29GS: ventana de configuracion (manda sobre config.txt)
        for (size_t i = 0; i < l.size();)
        {
            size_t e = l.find(';', i); if (e == std::string::npos) e = l.size();
            std::string kv = l.substr(i, e - i); i = e + 1;
            const size_t q = kv.find('='); if (q == std::string::npos || !q) continue;
            const std::string name = kv.substr(0, q), val = kv.substr(q + 1);
            uint32_t at = 0, n = 0;
            for (uint32_t a = 0x82A50000u; a < 0x82B0F340u; a += 4)
            {
                const uint32_t p = GLoad32(a);
                if (p < 0x82000400u || p >= 0x820C5000u || std::strncmp((const char*)(g_base + p), name.c_str(), name.size() + 1)) continue;
                at = a - 4; n++;
            }
            if (n != 1) { std::fprintf(stderr, "[ini] %s: %s\n", name.c_str(), n ? "repetida, no se cambia" : "no existe"); continue; }
            const uint32_t old = GLoad32(at);
            if (name[0] == 'f') { float f = (float)std::atof(val.c_str()); uint32_t u; std::memcpy(&u, &f, 4); GStore32(at, u); }
            else if (name[0] == 'b') GStore8(at, std::atoi(val.c_str()) ? 1 : 0);
            else if (name[0] == 'i' || name[0] == 'u') GStore32(at, (uint32_t)std::strtol(val.c_str(), nullptr, 0));
            else { std::fprintf(stderr, "[ini] %s: tipo no admitido\n", name.c_str()); continue; }
            std::fprintf(stderr, "[ini] %s (%08X): %08X -> %08X\n", name.c_str(), at, old, GLoad32(at));
        }
    }

    // 5) Punto de entrada del juego.
    auto* entry = *reinterpret_cast<PPCFunc**>(
        g_base + tableBase + (image.entry_point - PPC_CODE_BASE) * 2);
    std::fprintf(stderr, "Memoria lista. Entrando en 0x%zX...\n", image.entry_point);

    // El código recompilado usa mucha pila del anfitrión: el hilo principal del juego corre en un
    // hilo propio con 256 MB de pila (los hilos secundarios usan 64 MB).
    struct Boot { PPCFunc* entry; PPCContext* ctx; } boot{ entry, &ctx };
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, HostStackSize(true));
    // Diagnostico: la pagina de codigo de sub_82120610 no debe escribirse nunca;
    // si alguien la escribe, el fallo senala a la funcion culpable.
#ifndef __SWITCH__
    if (!getenv("OBLIVION_NOWP"))
        mprotect(g_base + 0x82120000u, 0x1000, PROT_READ);
#endif
    {   // 29CT: informe de memoria comprometida cada 30 s
        void GuestMemReport();
        std::thread([] { for (;;) { std::this_thread::sleep_for(std::chrono::seconds(30)); GuestMemReport(); } }).detach();
    }
    WatchdogRegister(1, &ctx);
    WatchdogStart();
    pthread_t th;
    auto run = [](void* p) -> void* {
#ifdef __SWITCH__
        { void SwitchPinThread(int, const char*); SwitchPinThread(0, "juego"); } svcSetThreadPriority(CUR_THREAD_HANDLE, 59);   // 29DD/29FJ: ver kernel_obj.cpp
        { s32 pr = 0; svcGetThreadPriority(&pr, CUR_THREAD_HANDLE); std::fprintf(stderr, "[arranque] hilo principal del juego: prioridad %d, nucleo %u\n", pr, svcGetCurrentProcessorNumber()); }
        { void SwitchProfRegister(const char*); SwitchProfRegister("juego"); }
#endif
#ifndef __SWITCH__
        {   // 30AA (medida, PC): tiempo de procesador del hilo del juego por fotograma, cada 10 s ([cpujuego])
            extern thread_local bool t_isGameThread; t_isGameThread = true;
            clockid_t cid; if (pthread_getcpuclockid(pthread_self(), &cid) == 0)
                std::thread([cid] {
                    extern std::atomic<long long> g_gameWaitNs;
                    uint32_t GpuSwapCount();
                    auto cpu = [cid] { timespec t{}; clock_gettime(cid, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; };
                    double c0 = cpu(); uint32_t f0 = GpuSwapCount(); auto w0 = std::chrono::steady_clock::now(); long long g0 = g_gameWaitNs.load();
                    for (;;)
                    {
                        std::this_thread::sleep_for(std::chrono::seconds(10));
                        const double c1 = cpu(); const uint32_t f1 = GpuSwapCount(); const auto w1 = std::chrono::steady_clock::now();
                        const double wall = std::chrono::duration<double, std::milli>(w1 - w0).count(); const uint32_t nf = f1 - f0;
                        const long long g1 = g_gameWaitNs.load(); const double wms = (g1 - g0) / 1e6;
                        std::fprintf(stderr, "[cpujuego] hilo del juego: %.2f ms de CPU por fotograma, %.2f sin las esperas a la GPU (%u fotogramas, %.1f fps, ocupado %.0f %%, esperas %.0f %%)\n",
                                     nf ? (c1 - c0) / nf : 0.0, nf ? (c1 - c0 - wms) / nf : 0.0, nf, nf * 1000.0 / wall, 100.0 * (c1 - c0) / wall, 100.0 * wms / wall);
                        c0 = c1; f0 = f1; w0 = w1; g0 = g1;
                    }
                }).detach();
        }
#endif
        auto* b = static_cast<Boot*>(p); g_threadCtx = b->ctx; b->entry(*b->ctx, g_base); return nullptr; };
#ifdef __SWITCH__
    if (std::getenv("OBLIVION_SHPACKTEST")) dkgl::ShPackPrueba();   // 30BI (prueba)
#endif
    if (pthread_create(&th, &attr, run, &boot) != 0)
    {
        std::perror("pthread_create");
        return 1;
    }
#ifdef __SWITCH__
    // el hilo inicial atiende los mensajes del sistema (boton HOME, suspension); si se cierra el programa, se sale
    { bool SwitchMainLoop(); [[noreturn]] void SwitchExitNow(const char*); while (SwitchMainLoop()) {} SwitchExitNow("cerrado desde el sistema"); }
#endif
    pthread_join(th, nullptr);

    std::fprintf(stderr, "El punto de entrada terminó.\n");
    return 0;
}
