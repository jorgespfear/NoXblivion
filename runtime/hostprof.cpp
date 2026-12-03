// 23AW: perfilador de la CPU del anfitrion (OBLIVION_HOSTPROF=1). Cada 2 ms interrumpe cada hilo del proceso con SIGPROF y
// anota en que funcion estaba (dladdr; el binario se enlaza con -rdynamic). Cada OBLIVION_HOSTPROF_S segundos (10) imprime
// los hilos con mas muestras y sus funciones mas frecuentes. Solo diagnostico.
#ifdef __SWITCH__
// Switch: sin señales ni mprotect; todo el diagnostico de este fichero queda vacio.
#include <cstdint>
void StartHostProfiler() {}
void StartTexHunt() {}
void StartWTrap() {}
void WTrapPrepWrite(void*, uint32_t) {}
void WTrapReport(uint32_t) {}
uint32_t WTrapSeq() { return 0; }
void VTrapArm(uint32_t, uint32_t) {}
void VTrapArmMulti(uint32_t, uint32_t, int) {}
void VTrapDump() {}
void VStepEnable() {}
void VStepDump() {}
#else
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <map>
#include <signal.h>
#include <string>
#include <sys/syscall.h>
#include <thread>
#include <ucontext.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>
#include <algorithm>

namespace {
struct Sample { int tid; void* pc; void* ret; };
constexpr uint32_t kRing = 1u << 18;
Sample g_ring[kRing];
std::atomic<uint32_t> g_head{0};

void Handler(int, siginfo_t*, void* ucv)
{
    auto* uc = (ucontext_t*)ucv;
    void* pc = (void*)uc->uc_mcontext.gregs[REG_RIP];
    // posible direccion de retorno en la cima de la pila (sirve para saber quien llamo a memcpy & cia.)
    void* ret = nullptr;
    uintptr_t sp = (uintptr_t)uc->uc_mcontext.gregs[REG_RSP];
    if (sp && !(sp & 7)) ret = *(void**)sp;
    uint32_t i = g_head.fetch_add(1, std::memory_order_relaxed);
    g_ring[i & (kRing - 1)] = {(int)syscall(SYS_gettid), pc, ret};
}

std::string Sym(void* pc)
{
    static std::unordered_map<void*, std::string> cache;
    auto it = cache.find(pc);
    if (it != cache.end()) return it->second;
    Dl_info di{};
    std::string s;
    if (dladdr(pc, &di) && di.dli_sname) s = di.dli_sname;
    else if (dladdr(pc, &di) && di.dli_fname)
    {
        const char* b = std::strrchr(di.dli_fname, '/'); s = std::string("[") + (b ? b + 1 : di.dli_fname) + "]";
        // 29CQ: en el propio ejecutable, la direccion relativa (se traduce luego con nm: funciones static sin simbolo dinamico)
        if (s == "[oblivion_port]") { char hx[32]; std::snprintf(hx, sizeof hx, "@%lx", (unsigned long)((uintptr_t)pc - (uintptr_t)di.dli_fbase)); s = hx; }
    }
    else s = "?";
    if (s.size() > 70) s.resize(70);
    return cache[pc] = s;
}

void Loop()
{
    {   // 29CQ: esperar antes de interrumpir hilos: en el arranque, una senal en mitad de la carga del ejecutable lo cerraba
        const char* d = std::getenv("OBLIVION_HOSTPROF_DELAY");
        std::this_thread::sleep_for(std::chrono::seconds(d ? std::atoi(d) : 25));
        std::fprintf(stderr, "[hostprof] muestreo activo\n");
    }
    const int self = (int)syscall(SYS_gettid), pid = getpid();
    const int every = [] { const char* e = std::getenv("OBLIVION_HOSTPROF_S"); return e ? std::atoi(e) : 10; }();
    uint32_t read = 0;
    auto last = std::chrono::steady_clock::now();
    std::map<int, std::map<std::string, long>> agg;
    std::map<int, long> per;
    for (;;)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (DIR* d = opendir("/proc/self/task"))
        {
            while (dirent* e = readdir(d))
            {
                int tid = std::atoi(e->d_name);
                if (tid > 0 && tid != self) syscall(SYS_tgkill, pid, tid, SIGPROF);
            }
            closedir(d);
        }
        uint32_t h = g_head.load();
        if (h - read > kRing) read = h - kRing;
        for (; read != h; read++)
        {
            const Sample& s = g_ring[read & (kRing - 1)];
            std::string n = Sym(s.pc);
            if (n[0] == '[' && s.ret) { std::string r = Sym(s.ret); if (r[0] != '[' && r != "?") n += " <- " + r; }
            agg[s.tid][n]++; per[s.tid]++;
        }
        auto now = std::chrono::steady_clock::now();
        if (now - last < std::chrono::seconds(every)) continue;
        last = now;
        // tiempo de CPU real de cada hilo (utime+stime de /proc) desde el informe anterior
        static std::map<int, long> prevCpu;
        auto cpuOf = [](int tid) -> long {
            char fn[64]; std::snprintf(fn, sizeof fn, "/proc/self/task/%d/stat", tid);
            FILE* f = std::fopen(fn, "r"); if (!f) return 0;
            char buf[1024] = {0}; size_t n = std::fread(buf, 1, sizeof buf - 1, f); std::fclose(f); buf[n] = 0;
            const char* q = std::strrchr(buf, ')'); if (!q) return 0;
            long ut = 0, st = 0; int field = 2;
            for (const char* c = q + 1; *c; c++) if (*c == ' ') { field++; if (field == 14) ut = std::atol(c + 1); if (field == 15) { st = std::atol(c + 1); break; } }
            return ut + st; };
        std::vector<std::pair<long, int>> th;
        for (auto& p : per) { long c = cpuOf(p.first); long d = c - prevCpu[p.first]; prevCpu[p.first] = c; th.push_back({d, p.first}); }
        std::sort(th.rbegin(), th.rend());
        long tot = 0; for (auto& p : per) tot += p.second;
        std::fprintf(stderr, "[hostprof] %ld muestras en %d s\n", tot, every);
        for (size_t i = 0; i < th.size() && i < 5; i++)
        {
            char cn[64] = "?"; { char fn[64]; std::snprintf(fn, sizeof fn, "/proc/self/task/%d/comm", th[i].second); if (FILE* f = std::fopen(fn, "r")) { if (std::fgets(cn, sizeof cn, f)) cn[std::strcspn(cn, "\n")] = 0; std::fclose(f); } }
            std::fprintf(stderr, "[hostprof]  hilo %d (%s): CPU %.0f%%\n", th[i].second, cn, 100.0 * th[i].first / (sysconf(_SC_CLK_TCK) * every));
            long nth = per[th[i].second]; if (!nth) continue;
            std::vector<std::pair<long, std::string>> fs; for (auto& p : agg[th[i].second]) fs.push_back({p.second, p.first});
            std::sort(fs.rbegin(), fs.rend());
            static const size_t topN = [] { const char* e = std::getenv("OBLIVION_HOSTPROF_N"); return e ? (size_t)std::atoi(e) : (size_t)12; }();
            for (size_t k = 0; k < fs.size() && k < topN; k++) std::fprintf(stderr, "[hostprof]     %5.1f%% %s\n", 100.0 * fs[k].first / nth, fs[k].second.c_str());
        }
        agg.clear(); per.clear();
    }
}
}  // namespace

// 29GP: OBLIVION_HOSTINC=<s>: perfil INCLUSIVO del hilo del juego (pila del anfitrion cada 2 ms, desde <s> segundos): para cada funcion
// recompilada, % de muestras en las que esta en la pila, y las cadenas mas frecuentes (los padres). Solo diagnostico en el PC.
#include <execinfo.h>
extern std::atomic<int> g_hiloJuego;
namespace {
struct IncS { int n; void* f[48]; };
IncS g_inc[8192]; std::atomic<uint32_t> g_incH{0}; 
void IncHandler(int, siginfo_t*, void*) { IncS& s = g_inc[g_incH.load() & 8191]; s.n = backtrace(s.f, 48); g_incH++; }
void IncLoop(int delay)
{
    std::this_thread::sleep_for(std::chrono::seconds(delay));
    const int pid = getpid(), tid = g_hiloJuego.load();
    std::fprintf(stderr, "[inc] hilo del juego: %d\n", tid); if (!tid) return;
    const int secs = [] { const char* e = std::getenv("OBLIVION_HOSTINC_S"); return e ? std::atoi(e) : 30; }();
    // 29GR: OBLIVION_HOSTINC_DE=<texto>: solo se cuentan las muestras con algun simbolo que lo contenga, y se vuelcan las cadenas de llamadores
    const char* de = std::getenv("OBLIVION_HOSTINC_DE"); const std::string deS = de ? de : ""; const bool filt = !deS.empty();
    for (;;)
    {
        std::map<std::string, long> inc, leaf; std::map<std::string, long> edge, chain; long tot = 0, all = 0; uint32_t rd = g_incH.load();
        auto t0 = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() - t0 < std::chrono::seconds(secs))
        {
            syscall(SYS_tgkill, pid, tid, SIGUSR2); std::this_thread::sleep_for(std::chrono::milliseconds(2));
            for (uint32_t h = g_incH.load(); rd != h; rd++)
            {
                const IncS& s = g_inc[rd & 8191]; std::vector<std::string> v;
                for (int i = 2; i < s.n; i++) v.push_back(Sym(s.f[i]));
                if (v.empty()) continue;
                all++; bool wait = false; for (auto& x : v) if (x.find("sub_8255CE38") != std::string::npos || x.find("pthread_cond_wait") != std::string::npos) wait = true;
                if (wait) continue;   // esperas a la GPU (OBLIVION_FOTMIN)
                if (filt)
                {   // 29GR: marco mas externo que contiene el texto (en recursion: el de fuera); cadena = ese marco y hasta 9 padres
                    int m = -1; for (size_t i = 0; i < v.size(); i++) if (v[i].find(deS) != std::string::npos) m = (int)i;
                    if (m < 0) continue;
                    std::string c; for (size_t i = (size_t)m; i < v.size() && i < (size_t)m + 10; i++) { if (i > (size_t)m) c += " < "; c += v[i]; }
                    chain[c]++;
                }
                tot++; leaf[v[0]]++;
                std::map<std::string, int> seen; for (auto& x : v) if (!seen[x]++) inc[x]++;
                std::map<std::string, int> se; for (size_t i = 0; i + 1 < v.size(); i++) { std::string k = v[i + 1] + " > " + v[i]; if (!se[k]++) edge[k]++; }
            }
        }
        auto dump = [&](const char* t, std::map<std::string, long>& m, size_t n) { std::vector<std::pair<long, std::string>> o; for (auto& p : m) o.push_back({p.second, p.first}); std::sort(o.rbegin(), o.rend());
            std::fprintf(stderr, "[inc] ---- %s (%ld muestras)\n", t, tot); for (size_t i = 0; i < o.size() && i < n; i++) std::fprintf(stderr, "[inc] %5.1f%% %s\n", 100.0 * o[i].first / std::max(1L, tot), o[i].second.c_str()); };
        std::fprintf(stderr, "[inc] trabajando %.1f%% del tiempo (%ld de %ld muestras)\n", 100.0 * tot / std::max(1L, all), tot, all);
        dump("inclusivo", inc, 260); dump("propio", leaf, 40); dump("llamadas", edge, 160);
        if (filt) dump("cadenas", chain, 25);
    }
}
}
void StartIncProfiler()
{
    const char* e = std::getenv("OBLIVION_HOSTINC"); if (!e) return;
    void* w[4]; backtrace(w, 4);   // carga libgcc fuera del manejador
    struct sigaction sa{}; sa.sa_sigaction = IncHandler; sa.sa_flags = SA_SIGINFO | SA_RESTART; sigemptyset(&sa.sa_mask); sigaction(SIGUSR2, &sa, nullptr);
    std::thread(IncLoop, std::atoi(e)).detach();
}

void StartHostProfiler()
{
    StartIncProfiler();
    if (!std::getenv("OBLIVION_HOSTPROF")) return;
    struct sigaction sa{};
    sa.sa_sigaction = Handler; sa.sa_flags = SA_SIGINFO | SA_RESTART; sigemptyset(&sa.sa_mask);
    sigaction(SIGPROF, &sa, nullptr);
    std::thread(Loop).detach();
    std::fprintf(stderr, "[hostprof] perfilador del anfitrion activo\n");
}

// 24CF: cazador de texturas (OBLIVION_TEXHUNT=<dword hex tal como lo lee Raw(), p. ej. 7F746E67>). Un hilo recorre la memoria
// fisica (0..64 MB) buscando paginas cuyas primeras palabras valen ese dword; en cuanto aparece una nueva, interrumpe todos
// los hilos del proceso y anota su pila del anfitrion (las funciones recompiladas sub_82XXXXXX se llaman entre si, asi que
// la pila muestra la cadena de llamadas del juego). Solo diagnostico.
#include <execinfo.h>
#include <sys/mman.h>
#include "guest.h"
namespace {
struct HuntSlot { std::atomic<int> tid{0}; int n = 0; void* fr[24]; };
HuntSlot g_hunt[256];
std::atomic<int> g_huntN{0};
// muestras periodicas (OBLIVION_TEXHUNT_MS): pila de cada hilo con marca de tiempo, en un anillo
struct HSample { std::atomic<uint64_t> t{0}; int tid = 0; int n = 0; void* fr[16]; };
constexpr uint32_t kHRing = 1u << 15;
HSample g_hs[kHRing];
std::atomic<uint32_t> g_hsHead{0};
std::atomic<int> g_huntMode{0};   // 0 = instantanea al detectar, 1 = muestreo periodico
uint64_t NowUs() { return (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
std::atomic<long> g_huntSigs{0};
void HuntHandler(int, siginfo_t*, void* ucv)
{
    g_huntSigs.fetch_add(1, std::memory_order_relaxed);
    if (g_huntMode.load(std::memory_order_relaxed) == 1)
    {
        uint32_t k = g_hsHead.fetch_add(1, std::memory_order_relaxed) & (kHRing - 1);
        HSample& h = g_hs[k];
        h.t.store(0, std::memory_order_relaxed);
        h.tid = (int)syscall(SYS_gettid);
        h.n = backtrace(h.fr, 16);
        h.t.store(NowUs(), std::memory_order_release);
        return;
    }
    int i = g_huntN.fetch_add(1);
    if (i >= 256) return;
    auto* uc = (ucontext_t*)ucv;
    g_hunt[i].fr[0] = (void*)uc->uc_mcontext.gregs[REG_RIP];
    g_hunt[i].n = 1 + backtrace(g_hunt[i].fr + 1, 23);
    g_hunt[i].tid.store((int)syscall(SYS_gettid));
}
void HuntLoop(uint32_t val)
{
    const int self = (int)syscall(SYS_gettid), pid = getpid();
    std::vector<uint32_t> seen;
    int reports = 0;
    for (;;)
    {
        for (uint32_t p = 0; p < 0x04000000u; p += 4096)
        {
            uint32_t a = 0xA0000000u | p;
            if (!GuestIsCommitted(a)) continue;
            const uint32_t* w = (const uint32_t*)(g_base + a);
            if (w[0] != val || w[1] != val) continue;
            if (std::find(seen.begin(), seen.end(), p) != seen.end()) continue;
            seen.push_back(p);
            int filled = 0; for (int k = 0; k < 1024; k++) filled += w[k] == val;
            if (g_huntMode.load() == 1)
            {   // cadenas de funciones del juego vistas en los ultimos 60 ms
                const uint64_t now = NowUs();
                std::map<std::string, int> chains;
                for (uint32_t k = 0; k < kHRing; k++)
                {
                    uint64_t t = g_hs[k].t.load(std::memory_order_acquire);
                    if (!t || now - t > 60000) continue;
                    std::string c; int depth = 0;
                    for (int f = 0; f < g_hs[k].n && depth < 7; f++) { std::string sname = Sym(g_hs[k].fr[f]); size_t q = sname.find("sub_8"); if (q != std::string::npos && q + 12 <= sname.size()) { std::string fn = sname.substr(q + 4, 8); if (c.size() < 9 || c.compare(c.size() - 8, 8, fn) != 0) { c += " " + fn; depth++; } } }
                    if (!c.empty()) chains[c]++;
                }
                {   int shown = 0, recent = 0;
                    for (uint32_t k = 0; k < kHRing; k++) { uint64_t t = g_hs[k].t.load(); if (t && now - t <= 60000) recent++; }
                    std::fprintf(stderr, "[texhunt] muestras recientes: %d (senales recibidas en total %ld, anillo %u)\n", recent, g_huntSigs.load(), g_hsHead.load());
                    for (uint32_t k = 0; k < kHRing && shown < 6; k++)
                    {
                        uint64_t t = g_hs[k].t.load(); if (!t || now - t > 60000 || g_hs[k].n < 3) continue;
                        std::string l; for (int f = 0; f < g_hs[k].n; f++) l += " " + Sym(g_hs[k].fr[f]);
                        std::fprintf(stderr, "[texhunt]   muestra n=%d:%s\n", g_hs[k].n, l.c_str()); shown++;
                    }
                }
                std::vector<std::pair<int, std::string>> v; for (auto& kv : chains) v.push_back({kv.second, kv.first});
                std::sort(v.rbegin(), v.rend());
                std::fprintf(stderr, "[texhunt] pagina fisica %08X con %08X (%d/1024); funciones del juego en los ultimos 60 ms (llamada <- llamante):\n", p, val, filled);
                for (size_t i = 0; i < v.size() && i < 25; i++) std::fprintf(stderr, "[texhunt]   %4d x%s\n", v[i].first, v[i].second.c_str());
                if (++reports >= 12) return;
                continue;
            }
            g_huntN.store(0);
            for (auto& s : g_hunt) s.tid.store(0);
            std::vector<int> tids;
            if (DIR* d = opendir("/proc/self/task")) { while (dirent* e = readdir(d)) { int t = std::atoi(e->d_name); if (t > 0 && t != self) tids.push_back(t); } closedir(d); }
            for (int t : tids) syscall(SYS_tgkill, pid, t, SIGRTMIN + 3);
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            int filled2 = 0; for (int k = 0; k < 1024; k++) filled2 += w[k] == val;
            std::fprintf(stderr, "[texhunt] pagina fisica %08X con %08X: %d/1024 palabras al detectarla, %d tras 30 ms\n", p, val, filled, filled2);
            int n = std::min(g_huntN.load(), 256);
            for (int i = 0; i < n; i++)
            {
                if (!g_hunt[i].tid.load()) continue;
                std::string line; int guest = 0;
                for (int f = 0; f < g_hunt[i].n; f++)
                {
                    std::string s = Sym(g_hunt[i].fr[f]);
                    if (s.find("sub_8") != std::string::npos) guest++;
                    line += " " + s;
                }
                if (guest) std::fprintf(stderr, "[texhunt]   hilo %d:%s\n", g_hunt[i].tid.load(), line.c_str());
            }
            if (++reports >= 12) return;
        }
    }
}
}  // namespace
void StartTexHunt()
{
    const char* e = std::getenv("OBLIVION_TEXHUNT");
    if (!e) return;
    uint32_t val = (uint32_t)std::strtoul(e, nullptr, 16);
    { void* tmp[4]; backtrace(tmp, 4); }   // carga libgcc ahora (dentro de una senal podria bloquearse)
    struct sigaction sa{}; sa.sa_sigaction = HuntHandler; sa.sa_flags = SA_SIGINFO | SA_RESTART; sigemptyset(&sa.sa_mask);
    sigaction(SIGRTMIN + 3, &sa, nullptr);
    if (const char* ms = std::getenv("OBLIVION_TEXHUNT_US"))
    {
        g_huntMode.store(1);
        const int us = std::max(100, std::atoi(ms));
        std::thread([us] {
            const int self = (int)syscall(SYS_gettid), pid = getpid();
            {   const char* d = std::getenv("OBLIVION_TEXHUNT_DELAY"); std::this_thread::sleep_for(std::chrono::seconds(d ? std::atoi(d) : 25)); }
            std::fprintf(stderr, "[texhunt] muestreo de pilas activo cada %d us\n", us);
            for (;;)
            {
                std::vector<int> tids;
                if (DIR* d = opendir("/proc/self/task")) { while (dirent* e = readdir(d)) { int t = std::atoi(e->d_name); if (t > 0 && t != self) tids.push_back(t); } closedir(d); }
                for (int t : tids) syscall(SYS_tgkill, pid, t, SIGRTMIN + 3);
                std::this_thread::sleep_for(std::chrono::microseconds(us));
            }
        }).detach();
    }
    std::thread(HuntLoop, val).detach();
    std::fprintf(stderr, "[texhunt] buscando paginas con %08X\n", val);
}

// 24CG: trampa de escritura en la memoria fisica (OBLIVION_WTRAP=1). Pasados OBLIVION_WTRAP_DELAY segundos (25), protege
// contra escritura los primeros 128 MB fisicos en sus tres alias (0xA0000000, 0xC0000000, 0xE0000000). La primera escritura
// a cada pagina da un SIGSEGV: se anota la pila de quien escribe, se desprotege la pagina y sigue. WTrapReport(fisica)
// imprime quien escribio primero esa pagina. Las lecturas de archivo (pread directo a memoria del invitado) desprotegen antes.
namespace {
constexpr uint32_t kTrapRange = 0x08000000u, kTrapPages = kTrapRange >> 12;
const uint64_t kAliases[3] = {0xA0000000ull, 0xC0000000ull, 0xE0000000ull};
struct WEv { int tid = 0; int n = 0; uint32_t seq = 0; void* fr[14]; };
struct FirstW { std::atomic<int> lock{0}; std::atomic<int> state{0}; uint32_t cnt = 0; WEv ev[3]; };   // ultimas 3 escrituras
std::atomic<uint32_t> g_wseq{0};
FirstW* g_firstW = nullptr;
std::atomic<uint8_t>* g_prot = nullptr;
std::atomic<bool> g_trapOn{false};
struct sigaction g_oldSegv{};
void Unprotect(uint32_t page)
{
    for (uint64_t al : kAliases) mprotect(g_base + al + ((uint64_t)page << 12), 4096, PROT_READ | PROT_WRITE);
}
bool PageOf(void* addr, uint32_t& page)
{
    uintptr_t a = (uintptr_t)addr, b = (uintptr_t)g_base;
    for (uint64_t al : kAliases)
        if (a >= b + al && a < b + al + kTrapRange) { page = (uint32_t)((a - b - al) >> 12); return true; }
    return false;
}
void Record(uint32_t page, int nfr, void** fr)
{
    FirstW& f = g_firstW[page];
    int z = 0;
    if (!f.lock.compare_exchange_strong(z, 1)) return;   // otro hilo anotando la misma pagina: se pierde esta
    WEv& e = f.ev[f.cnt % 3]; f.cnt++;
    e.tid = (int)syscall(SYS_gettid); e.seq = g_wseq.fetch_add(1);
    e.n = nfr; for (int i = 0; i < nfr; i++) e.fr[i] = fr[i];
    f.state.store(2);
    f.lock.store(0);
}
struct VRange { std::atomic<int> on{0}; std::atomic<int> armed{0}; std::atomic<int> left{0}; uintptr_t a = 0, b = 0, ea = 0, eb = 0; };
VRange g_vr[8];
bool g_vstep = false;
thread_local uintptr_t t_stepPage = 0;
std::atomic<void*> g_srip[64];
std::atomic<long> g_scnt[64];
struct SEv { uint32_t addr = 0; int n = 0; void* fr[16]; };
SEv g_sev[64];
struct sigaction g_oldTrap{};
void TrapHandler(int sig, siginfo_t* si, void* uc)
{
    if (t_stepPage)
    {
        mprotect((void*)t_stepPage, 4096, PROT_READ);
        t_stepPage = 0;
        ((ucontext_t*)uc)->uc_mcontext.gregs[REG_EFL] &= ~0x100LL;
        return;
    }
    if (g_oldTrap.sa_flags & SA_SIGINFO) g_oldTrap.sa_sigaction(sig, si, uc);
}
struct VEv { std::atomic<int> used{0}; uint32_t addr = 0; int tid = 0; int n = 0; void* fr[16]; };
VEv g_vev[64];
std::atomic<int> g_vevN{0};
void SegvHandler(int sig, siginfo_t* si, void* uc)
{
    uintptr_t fa = (uintptr_t)si->si_addr;
    for (auto& r : g_vr)
        if (r.on.load() && r.armed.load() && fa >= r.a && fa < r.b)
        {
            if (g_vstep)
            {   // 24CH: paso a paso: desprotege solo esa pagina, ejecuta una instruccion (TF) y SIGTRAP la vuelve a proteger
                uintptr_t pg = fa & ~(uintptr_t)4095;
                if (fa >= r.ea && fa < r.eb)
                {
                    void* rip = (void*)((ucontext_t*)uc)->uc_mcontext.gregs[REG_RIP];
                    int slot = -1;
                    for (int i = 0; i < 64; i++) { void* cur = g_srip[i].load(); if (cur == rip) { slot = i; break; } if (!cur) { void* z = nullptr; if (g_srip[i].compare_exchange_strong(z, rip)) { slot = i; g_sev[i].n = 1 + backtrace(g_sev[i].fr + 1, 15); g_sev[i].fr[0] = rip; g_sev[i].addr = (uint32_t)(fa - (uintptr_t)g_base); break; } if (g_srip[i].load() == rip) { slot = i; break; } } }
                    if (slot >= 0) g_scnt[slot].fetch_add(1);
                }
                t_stepPage = pg;
                mprotect((void*)pg, 4096, PROT_READ | PROT_WRITE);
                ((ucontext_t*)uc)->uc_mcontext.gregs[REG_EFL] |= 0x100;
                return;
            }
            if (fa < r.ea || fa >= r.eb) { r.armed.store(0); mprotect((void*)r.a, r.b - r.a, PROT_READ | PROT_WRITE); return; }   // vecino de la misma pagina
            int k = g_vevN.fetch_add(1);
            if (k < 64)
            {
                VEv& e = g_vev[k];
                e.addr = (uint32_t)(fa - (uintptr_t)g_base); e.tid = (int)syscall(SYS_gettid);
                e.fr[0] = (void*)((ucontext_t*)uc)->uc_mcontext.gregs[REG_RIP]; e.n = 1 + backtrace(e.fr + 1, 15);
                e.used.store(1);
            }
            r.armed.store(0);
            if (r.left.fetch_sub(1) <= 1) r.on.store(0);
            mprotect((void*)r.a, r.b - r.a, PROT_READ | PROT_WRITE);
            return;
        }
    uint32_t page;
    if (g_trapOn.load(std::memory_order_relaxed) && si->si_code == SEGV_ACCERR && PageOf(si->si_addr, page))
    {
        void* fr[14]; int n = 0;
        fr[0] = (void*)((ucontext_t*)uc)->uc_mcontext.gregs[REG_RIP]; n = 1 + backtrace(fr + 1, 13);
        Record(page, n, fr);
        g_prot[page].store(0);
        Unprotect(page);
        return;
    }
    if (g_oldSegv.sa_flags & SA_SIGINFO) g_oldSegv.sa_sigaction(sig, si, uc);
    else if (g_oldSegv.sa_handler != SIG_DFL && g_oldSegv.sa_handler != SIG_IGN) g_oldSegv.sa_handler(sig);
    else { signal(sig, SIG_DFL); raise(sig); }
}
}  // namespace

// La llama kernel_file antes de un pread directo a memoria del invitado.
void WTrapPrepWrite(void* hostPtr, uint32_t len)
{
    {   // trampas virtuales (VTrapArm) que pise la lectura: se desactivan
        uintptr_t a = (uintptr_t)hostPtr, b = a + len;
        for (auto& r : g_vr) if (r.on.load() && a < r.b && b > r.a) { r.on.store(0); r.armed.store(0); mprotect((void*)r.a, r.b - r.a, PROT_READ | PROT_WRITE); }
    }
    if (!g_trapOn.load(std::memory_order_relaxed) || !len) return;
    uint32_t p0, p1;
    if (!PageOf(hostPtr, p0) || !PageOf((uint8_t*)hostPtr + len - 1, p1)) return;
    for (uint32_t p = p0; p <= p1; p++)
        if (g_prot[p].exchange(0)) { void* tag[1] = {(void*)&WTrapPrepWrite}; Record(p, 1, tag); Unprotect(p); }
}

void WTrapReport(uint32_t phys)
{
    if (!g_firstW) return;
    uint32_t page = (phys & 0x1FFFFFFFu) >> 12;
    if (page >= kTrapPages) return;
    FirstW& f = g_firstW[page];
    if (f.state.load() != 2) { std::fprintf(stderr, "[wtrap] pagina fisica %08X: sin escritura anotada (protegida=%d)\n", page << 12, (int)g_prot[page].load()); return; }
    uint32_t cnt = f.cnt;
    for (uint32_t k = (cnt > 3 ? cnt - 3 : 0); k < cnt; k++)
    {
        const WEv& e = f.ev[k % 3];
        std::string line;
        for (int i = 0; i < e.n; i++)
        {
            std::string s = (e.n == 1 && e.fr[0] == (void*)&WTrapPrepWrite) ? std::string("LECTURA_DE_ARCHIVO") : Sym(e.fr[i]);
            size_t q = s.find("sub_8");
            line += " " + (q != std::string::npos ? s.substr(q, 12) : s);
        }
        std::fprintf(stderr, "[wtrap] pagina fisica %08X escritura %u de %u (orden global %u, ahora %u), hilo %d:%s\n", page << 12, k + 1, cnt, e.seq, g_wseq.load(), e.tid, line.c_str());
    }
}

void StartWTrap()
{
    if (!std::getenv("OBLIVION_WTRAP")) return;
    g_firstW = new FirstW[kTrapPages];
    g_prot = new std::atomic<uint8_t>[kTrapPages];
    for (uint32_t i = 0; i < kTrapPages; i++) g_prot[i].store(0);
    { void* tmp[4]; backtrace(tmp, 4); }
    struct sigaction sa{}; sa.sa_sigaction = SegvHandler; sa.sa_flags = SA_SIGINFO | SA_NODEFER; sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, &g_oldSegv);
    std::thread([] {
        const char* d = std::getenv("OBLIVION_WTRAP_DELAY");
        std::this_thread::sleep_for(std::chrono::seconds(d ? std::atoi(d) : 25));
        for (uint32_t i = 0; i < kTrapPages; i++) g_prot[i].store(1);
        g_trapOn.store(true);
        for (uint64_t al : kAliases) mprotect(g_base + al, kTrapRange, PROT_READ);
        std::fprintf(stderr, "[wtrap] memoria fisica 0..%08X protegida contra escritura\n", kTrapRange);
        const char* r = std::getenv("OBLIVION_WTRAP_REARM_MS");
        const int ms = r ? std::atoi(r) : 200;
        for (long it = 1; ms > 0; it++)
        {   // vuelve a proteger todo para anotar tambien las escrituras siguientes
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
            for (uint32_t i = 0; i < kTrapPages; i++) g_prot[i].store(1);
            for (uint64_t al : kAliases) mprotect(g_base + al, kTrapRange, PROT_READ);
            if (it % 50 == 0) std::fprintf(stderr, "[wtrap] %u escrituras anotadas\n", g_wseq.load());
        }
    }).detach();
}

uint32_t WTrapSeq() { return g_wseq.load(); }

// 24CH: trampa de un solo uso sobre un rango de memoria virtual del invitado (paginas completas).
void VTrapArm(uint32_t a, uint32_t b)
{
    static bool inst = false;
    if (!inst)
    {   inst = true; { void* tmp[4]; backtrace(tmp, 4); }
        if (!g_firstW) { struct sigaction sa{}; sa.sa_sigaction = SegvHandler; sa.sa_flags = SA_SIGINFO | SA_NODEFER; sigemptyset(&sa.sa_mask); sigaction(SIGSEGV, &sa, &g_oldSegv); } }
    uintptr_t pa = ((uintptr_t)g_base + a) & ~(uintptr_t)4095, pb = ((uintptr_t)g_base + b + 4095) & ~(uintptr_t)4095;
    for (auto& r : g_vr) if (!r.on.load()) { r.a = pa; r.b = pb; r.ea = (uintptr_t)g_base + a; r.eb = (uintptr_t)g_base + b; r.left.store(1); mprotect((void*)pa, pb - pa, PROT_READ); r.armed.store(1); r.on.store(1); return; }
}
// Varias escrituras: se vuelve a proteger cada milisegundo hasta anotar `events`.
void VTrapArmMulti(uint32_t a, uint32_t b, int events)
{
    static bool th = false;
    VTrapArm(a, b);
    uintptr_t pa = ((uintptr_t)g_base + a) & ~(uintptr_t)4095;
    for (auto& r : g_vr) if (r.on.load() && r.a == pa) r.left.store(events);
    if (!th)
    {   th = true;
        std::thread([] { for (;;) { std::this_thread::sleep_for(std::chrono::microseconds(500));
            for (auto& r : g_vr) if (r.on.load() && !r.armed.load()) { mprotect((void*)r.a, r.b - r.a, PROT_READ); r.armed.store(1); } } }).detach(); }
}
void VTrapDump()
{
    int n = std::min(g_vevN.load(), 64);
    for (int k = 0; k < n; k++)
    {
        VEv& e = g_vev[k]; if (e.used.load() != 1) continue; e.used.store(2);
        std::string line;
        for (int i = 0; i < e.n; i++) { std::string s = Sym(e.fr[i]); size_t q = s.find("sub_8"); line += " " + (q != std::string::npos ? s.substr(q, 12) : s); }
        std::fprintf(stderr, "[vtrap] escritura en %08X por el hilo %d:%s\n", e.addr, e.tid, line.c_str());
        if (k == n - 1 && n >= 32) std::fprintf(stderr, "[vtrap] (lleno: 32 escrituras)\n");
    }
}

// 24CH: OBLIVION_VSTEP=1: las trampas virtuales anotan TODAS las escrituras (paso a paso), agrupadas por instruccion.
void VStepEnable()
{
    g_vstep = true;
    struct sigaction sa{}; sa.sa_sigaction = TrapHandler; sa.sa_flags = SA_SIGINFO | SA_NODEFER; sigemptyset(&sa.sa_mask);
    sigaction(SIGTRAP, &sa, &g_oldTrap);
}
void VStepDump()
{
    for (int i = 0; i < 64; i++)
    {
        void* rip = g_srip[i].load(); if (!rip) break;
        std::string line;
        for (int k = 0; k < g_sev[i].n; k++) { std::string s = Sym(g_sev[i].fr[k]); size_t q = s.find("sub_8"); line += " " + (q != std::string::npos ? s.substr(q, 12) : s); }
        std::fprintf(stderr, "[vstep] %ld escrituras (primera en %08X):%s\n", g_scnt[i].load(), g_sev[i].addr, line.c_str());
    }
}
#endif
