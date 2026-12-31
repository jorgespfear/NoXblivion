// 30FC (prototipo, SOLO DE MEDIDA en la Switch): el pintado (sub_82118A70) corre en un hilo aparte, el «pintor», con pila, KPCR e id propios.
// OBLIVION_ESCALON=0 (por defecto) como siempre; 1 = el hilo del juego espera a que el pintor acabe todo;
// 2 = vuelve en el punto de suelta y calcula el fotograma siguiente mientras se pinta.
// OBLIVION_ESCALON_SIN=todas: sin esperas antes de tocar datos (INSEGURO, para medir el tope); o una lista de funciones.
// OBLIVION_ESCALON_NUCLEOS=a (pintor en el 0, juego en el 2) | b (juego en el 0, pintor en el 2). OBLIVION_ESCALON_VERIF=1.
#include "guest.h"
#include "kobj.h"
#include "escalon.h"
#include "escalon_manos.h"
#include "adelanta.h"   // 30FT
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <pthread.h>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <thread>
#include <vector>
#ifdef __SWITCH__
#include <switch.h>
void SwitchPinThread(int, const char*); void SwitchPinOnly(int); void SwitchProfRegister(const char*);   // switch_platform.cpp
#else
#include <condition_variable>
#include <csignal>
#include <execinfo.h>
#endif

extern "C" PPC_FUNC(__imp__sub_82117C18);
extern "C" PPC_FUNC(__imp__sub_82118A70);
extern "C" PPC_FUNC(__imp__sub_827876E0);
extern "C" PPC_FUNC(__imp__sub_82113F60);
extern "C" PPC_FUNC(__imp__sub_8276DAC0);
extern "C" PPC_FUNC(__imp__sub_82591EC0);
extern "C" PPC_FUNC(__imp__sub_8260A7E8);
extern "C" PPC_FUNC(__imp__sub_82133B30);
extern "C" PPC_FUNC(__imp__sub_82110068);
extern "C" PPC_FUNC(__imp__sub_82110E80);
extern "C" PPC_FUNC(__imp__sub_82776A90);
extern "C" PPC_FUNC(__imp__sub_82795A98);
extern "C" PPC_FUNC(__imp__sub_82764710);
extern "C" PPC_FUNC(__imp__sub_82795878);
PPC_EXTERN_FUNC(sub_822E0A08);
PPC_EXTERN_FUNC(sub_8211DEB8);
void InstallAltStack();
void GuestFpMode();
void SetHostThreadId(uint32_t id);
void WatchdogRegister(uint32_t id, PPCContext* ctx);
extern thread_local PPCContext* g_threadCtx;
extern thread_local bool t_isGameThread;
std::unordered_map<uint32_t, uint32_t>& TlsMapa();
extern thread_local std::atomic<uint32_t>* t_csEspera;   // kernel_sync.cpp

std::atomic<bool> g_escSolapando{false};   // esperas antes de tocar datos, activas

// 30GA: para el hilo de sonido (kernel_audio.cpp): 1 mientras el juego esta bloqueado esperando al pintor (su nucleo queda libre) y
// hora (ns, reloj estable) del ultimo fotograma repartido (0 = en serie)
std::atomic<int> g_escJuegoParado{0};
std::atomic<int64_t> g_escUltReparto{0};
namespace {
using Reloj = std::chrono::steady_clock;
// se leen en el primer fotograma: en la Switch config.txt se carga despues de los inicializadores
int kModo = 0; bool kTodas = false, kVerif = false, kNucleosB = false;
std::string g_sin;
constexpr uint32_t kIdPintor = 0x7100, kPila = 0x100000, kTls = 0x1000;
constexpr uint32_t kCacheIni = 0x3C, kCacheFin = 0x1BC;   // cache por hilo de datos extra (821340E8)
constexpr uint32_t kMonton = 0x82A86B84u;                  // el MemoryHeap principal (el de 82110108/82110120)

// ---- aviso entre hilos: en la Switch LEvent de libnx (sin variables de condicion); manual ----
#ifdef __SWITCH__
struct Aviso
{
    LEvent e; Aviso() { leventInit(&e, false, false); }
    void Senal() { leventSignal(&e); }
    void Borra() { leventClear(&e); }
    bool Espera(int s) { return leventWait(&e, s ? s * 1000000000ull : UINT64_MAX); }
    bool EsperaMs(int ms) { return leventWait(&e, ms * 1000000ull); }
};
#else
struct Aviso
{
    std::mutex m; std::condition_variable c; bool s = false;
    void Senal() { { std::lock_guard<std::mutex> l(m); s = true; } c.notify_all(); }
    void Borra() { std::lock_guard<std::mutex> l(m); s = false; }
    bool EsperaMs(int ms) { std::unique_lock<std::mutex> l(m); return c.wait_for(l, std::chrono::milliseconds(ms), [&] { return s; }); }
    bool Espera(int seg) { std::unique_lock<std::mutex> l(m); if (!seg) { c.wait(l, [&] { return s; }); return true; } return c.wait_for(l, std::chrono::seconds(seg), [&] { return s; }); }
};
#endif
Aviso g_avPide, g_avSuelta, g_avFin;
std::atomic<int> g_fase{0};                // 0 pintor libre; 1 antes del punto de suelta; 2 despues
std::atomic<bool> g_pintando{false};       // el juego calcula con el pintor ocupado: aplazar y retener liberaciones

thread_local bool t_juego = false, t_pintor = false;
thread_local int t_en87 = 0, t_enPintado = 0;
uint32_t g_r1Bucle = 0;
PPCContext g_pctx;
uint32_t g_pcr = 0, g_pila = 0, g_tls = 0;
std::unordered_map<uint32_t, uint32_t> g_mapaJuego;
bool g_nucleoSuelto = false;               // el hilo del juego esta fuera del nucleo 0
float g_reloj[2];                          // delta del juego y la otra lectura de 82113F60, guardadas al soltar

// ---- medidas ----
struct Fot { float total = 0, p = 0, d = 0, l = 0, solape = 0, espera = 0, ocio = 0, paso1 = 0, paso2 = 0; bool solapado = false; };
Fot g_f;
std::vector<Fot> g_fots;
Reloj::time_point g_tEntra, g_tPide, g_tArranca, g_tSuelta, g_tFin, g_tVuelve, g_tEspera1, g_tInforme;
bool g_hayEntra = false, g_huboEspera = false, g_huboSuelta = false, g_huboFin = false;
float g_ocio = 0, g_esperaL = 0;
std::vector<std::string> g_motivos;
constexpr int kTortura = 0;
constexpr bool kSuelto = false;
// 30FF: interbloqueo. El juego puede llegar a una espera con un cerrojo cogido que el pintor necesita: entonces no se espera
std::atomic<uint32_t> g_csPintor{0}; uint32_t g_duenoJuego = 0; long g_abandonos = 0;
long g_sinProt[3] = {0, 0, 0}; long g_vistos = 0;  // hechos en el acto con el pintor ocupado: borradores, liberaciones, sueltas
std::atomic<long> g_torGolpes{0}; float g_torProb = 0.05f; unsigned g_torSemilla = 12345;
struct Mot { long n = 0; double ms = 0, pos = 0; };
std::vector<Mot> g_mot(2048);
std::mutex g_muMot;
// 30FC ESC2: 82AFC554 = elemento que se esta dibujando (global de los pintores por lotes)
constexpr uint32_t kCursor = 0x82AFC554u;
// 30FW: fotogramas en serie tras cargar o cambiar de sitio (u «otra llamada») y tras un menu (antes 600 para todo: en una partida con
// dialogos, inventario y mapa el reparto estaba casi siempre apagado)
int kRetardo = 30, kRetardoMenu = 4, g_retardo = 30;   // 30GU: tras cargar, 30 (antes 600: ~12 s a 46-50 fps); OBLIVION_ESCALON_RETARDO=600 = antes
int kCargaMs = 500;   // un fotograma asi de largo es una carga: cargar partida y las puertas no encienden ni el hilo de carga ni 82B052D2
bool g_espCarga = true, g_cargaba = false;
struct DesdeCarga { long total, rep, menu, carga, espCarga, espMenu, otra, sinSuelta; };
DesdeCarga g_dc{};
bool g_avisaInicio = true;
std::atomic<long> g_saltados{0}, g_nulos{0};
long g_borraJuego[3], g_saltadosTotal = 0, g_serieRet = 0;
long g_serieMenu = 0, g_serieOtra = 0, g_aplazadas = 0, g_sinSuelta = 0, g_reflejo = 0, g_retenidas = 0, g_otroMonton = 0, g_destruidos = 0;

double Ms(Reloj::time_point a, Reloj::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); }

// Con SIN=todas solo quedan las imprescindibles para no cerrarse:
// 822F9CF8: actualiza las piezas 3D del HUD/menus mientras el pintado las usa (senal 11 en 823003C0 -> 82592E58, +0x90)
constexpr const char* kImprescindibles[] = {"822F9CF8"};
bool Sin(const char* n)
{
    if (kTodas) { for (const char* i : kImprescindibles) if (!std::strcmp(i, n)) return false; return true; }
    return !g_sin.empty() && g_sin.find(n) != std::string::npos;
}
std::atomic<bool> g_salta[2048];

void Vigilante(int s, const char* motivo)
{
    std::fprintf(stderr, "[escalon] ATASCO %d s esperando por «%s» (fase %d); pintor lr=%08X r1=%08X r3=%08X\n", s, motivo, g_fase.load(), (uint32_t)g_pctx.lr, g_pctx.r1.u32, g_pctx.r3.u32);
    if (g_threadCtx) std::fprintf(stderr, "[escalon] juego lr=%08X r1=%08X r3=%08X\n", (uint32_t)g_threadCtx->lr, g_threadCtx->r1.u32, g_threadCtx->r3.u32);
}

// 30GG: en la espera de fin de D (corta) no se avisa al sonido: si mezcla ahi, el juego tarda ~0,3 ms mas en despertar (mismo nucleo).
// OBLIVION_ESCALON_HUECOFIN=1: como antes
bool g_finCorto = false;
const bool kHuecoFin = [] { const char* e = std::getenv("OBLIVION_ESCALON_HUECOFIN"); return e && std::atoi(e) != 0; }();
// Espera (hilo del juego) a que el pintor llegue al punto de suelta o acabe
void Espera(Aviso& a, const char* motivo)
{
    g_escJuegoParado.store(g_finCorto ? 0 : 1, std::memory_order_relaxed);   // 30GA
    for (int s = 0; !a.Espera(5); ) if (++s <= 6) Vigilante(s * 5, motivo);
    g_escJuegoParado.store(0, std::memory_order_relaxed);
}
// 30FI: hay un fotograma pedido al pintor cuyo aviso de fin no se ha recogido (solo lo toca el hilo del juego). No vale mirar
// g_fase: con g_fase==0 los avisos pueden estar aun sin dar, y llegarian como nuevos en el fotograma siguiente
bool g_pedido = false;
void EsperaTodo(const char* motivo) { if (g_pedido) Espera(g_avFin, motivo); g_pedido = false; }

// ---- hilo pintor ----
void* Pintor(void*)
{
    InstallAltStack();
    GuestFpMode();
#ifdef __SWITCH__
    SwitchPinThread(0, "pintor");            // papel 0: cuenta como hilo del juego (t_swGameThread, [sys])
    SwitchPinOnly(kNucleosB ? 2 : 0);
    svcSetThreadPriority(CUR_THREAD_HANDLE, 59);
    SwitchProfRegister("pintor");
#endif
    SetHostThreadId(kIdPintor);
    t_isGameThread = true;              // sus esperas a la GPU cuentan como las del juego
    t_pintor = true;
    t_csEspera = &g_csPintor;
    g_threadCtx = &g_pctx;
    WatchdogRegister(kIdPintor, &g_pctx);
    TlsMapa() = g_mapaJuego;
    uint8_t* base = g_base;
    for (;;)
    {
        g_avPide.Espera(0);
        g_avPide.Borra();
        EscManosFin();   // 30FK: ningun fotograma empieza con la copia del anterior
        g_tArranca = Reloj::now();
        g_ocio = g_huboFin ? (float)Ms(g_tFin, g_tArranca) : 0.f;
        g_pctx.fpscr.setcsr(g_pctx.fpscr.csr);   // el generado solo escribe el registro cuando cambia
        if (kTortura) { const long h = g_torGolpes.exchange(0); if (h) g_torProb = std::min(1.f, kTortura / (0.45f * (float)h)); }
        t_enPintado++;
        __imp__sub_82118A70(g_pctx, base);
        t_enPintado--;
        EscManosFin();
        g_tFin = Reloj::now(); g_huboFin = true;
        // 30FI: el orden importa. g_avFin, lo ULTIMO: despues el pintor no toca nada compartido hasta el siguiente g_avPide
        g_escSolapando.store(false); g_pintando.store(false);
        g_fase.store(0);
        g_avSuelta.Senal();
        g_avFin.Senal();
    }
    return nullptr;
}

// Una sola vez, con el hilo del juego parado: KPCR, TLS y KTHREAD copiados del juego y la cache de datos extra vacia
void Arranca(PPCContext& ctx, uint8_t* base)
{
#ifndef __SWITCH__
    signal(SIGRTMIN + 6, [](int) { void* bt[40]; const int n = backtrace(bt, 40); backtrace_symbols_fd(bt, n, 2); });
#endif
    g_pila = GuestVirtualAlloc(kPila, 0x10000);
    g_pcr = CreateThreadBlock(kIdPintor, g_pila, kPila);
    g_tls = GLoad32(g_pcr); const uint32_t hilo = GLoad32(g_pcr + 0x100);
    const uint32_t pcrJ = ctx.r13.u32, tlsJ = GLoad32(pcrJ), hiloJ = GLoad32(pcrJ + 0x100);
    std::memcpy(base + g_pcr, base + pcrJ, 0x1000);
    std::memcpy(base + g_tls, base + tlsJ, kTls);
    std::memcpy(base + hilo, base + hiloJ, 0x400);
    std::memset(base + g_tls + kCacheIni, 0, kCacheFin - kCacheIni);
    GStore32(g_pcr + 0x000, g_tls); GStore32(g_pcr + 0x030, g_pcr);
    GStore32(g_pcr + 0x070, g_pila + kPila); GStore32(g_pcr + 0x074, g_pila);
    GStore32(g_pcr + 0x100, hilo); GStore32(hilo + 0x14C, kIdPintor);
    g_mapaJuego = TlsMapa();
    pthread_attr_t a; pthread_attr_init(&a);
#ifdef __SWITCH__
    pthread_attr_setstacksize(&a, HostStackSize(true));      // la misma que el hilo del juego
#else
    pthread_attr_setstacksize(&a, 256u << 20);
#endif
    pthread_t th; const int rc = pthread_create(&th, &a, Pintor, nullptr);
    std::fprintf(stderr, "[escalon] modo %d, pintor id=%u pila=%08X pcr=%08X (rc %d); monton principal %08X byte+373=%u\n", kModo, kIdPintor, g_pila, g_pcr, rc, kMonton, base[kMonton + 373]);
}

// ---- llamadas aplazadas y liberaciones retenidas de L (una sola cola, en el orden del programa) ----
struct Aplaz { PPCFunc* f; uint32_t r3, r4, r5, cuenta; };   // f nulo = liberacion de r4; cuenta = referencias de un borrador
std::vector<Aplaz> g_aplaz;
std::unordered_set<uint32_t> g_pend;          // objetos con el borrador pendiente
constexpr uint32_t kSinCuenta = 0xFFFFFFFFu;
constexpr uint32_t kLuz = 0xFFFFFFFEu;        // 30FS: alta de luz aplazada (y sus dos sueltas)
long g_luzOrden = 0, g_luzAltas = 0, g_luzSoltadas = 0;
long g_maxLib = 0, g_maxLlam = 0, g_nLib = 0, g_resucitados = 0, g_repetidos = 0, g_borradores = 0, g_venenos = 0, g_sinTam = 0;
bool g_vaciando = false;
long g_morfos = 0;   // 30GM: morfos aplazados desde el informe anterior
std::unordered_map<uint32_t, uint32_t> g_tam; std::mutex g_muTam;   // solo con tortura
// 30FF tortura: quien lo lea tarde, que falle a la vista. Toda liberacion olvida el tamano (si no, uno viejo pisaria otro bloque)
void Envenena(uint8_t* base, uint32_t p, bool llena = true)
{
    uint32_t n = 0;
    { std::lock_guard<std::mutex> l(g_muTam); auto it = g_tam.find(p); if (it != g_tam.end()) { n = it->second; g_tam.erase(it); } }
    if (!llena) return;
    if (n && n < (16u << 20)) { std::memset(base + p, 0xDD, n); g_venenos++; } else g_sinTam++;
}
void Sincroniza(PPCContext& ctx, uint8_t* base)   // con el pintor libre, en el hilo del juego
{
    long lib = 0, llam = 0;
    g_vaciando = true;
    for (size_t i = 0; i < g_aplaz.size(); i++)   // por indice: lo que se encole al vaciar tambien se ejecuta
    {
        const Aplaz a = g_aplaz[i];
        PPCContext c = ctx;
        if (!a.f)
        {
            lib++;
            if (kTortura) Envenena(base, a.r4);
            c.r3.u64 = kMonton; c.r4.u64 = a.r4; __imp__sub_82110E80(c, base); continue;
        }
        llam++;
        if (a.cuenta < kLuz)
        {
            g_pend.erase(a.r3);
            if (a.cuenta == 0 && GLoad32(a.r3 + 4) != 0) { g_resucitados++; continue; }   // alguien lo recogio: ya lo soltara
        }
        c.r3.u64 = a.r3; c.r4.u64 = a.r4; c.r5.u64 = a.r5; a.f(c, base);
    }
    g_vaciando = false;
    g_aplaz.clear(); g_pend.clear(); g_escLuzPend = 0;
    g_retenidas += lib; g_aplazadas += llam;
    g_maxLib = std::max(g_maxLib, lib); g_maxLlam = std::max(g_maxLlam, llam);
}
bool Protege() { return !kTodas && !kSuelto && g_pintando.load(std::memory_order_relaxed) && t_juego && !t_enPintado; }

void Linea(const char* n, float Fot::*m, bool soloSolapados)
{
    std::vector<float> v;
    for (auto& f : g_fots) if (!soloSolapados || f.solapado) v.push_back(f.*m);
    if (v.empty()) { std::fprintf(stderr, " %s=-", n); return; }
    std::sort(v.begin(), v.end());
    std::fprintf(stderr, " %s=%.2f/%.2f", n, v[v.size() / 2], v[v.size() * 9 / 10]);
}

void Informa()
{
    long sol = 0; for (auto& f : g_fots) sol += f.solapado;
    const double n = g_fots.empty() ? 1 : (double)g_fots.size();
    std::fprintf(stderr, "[escalon] modo %d%s nucleos %c: %zu fot (escalonados %ld; serie menu/carga %ld, otra llamada %ld; sin suelta %ld; sin soltar por reflejo %ld; aplazadas %ld; liberaciones retenidas %.1f/fot, de otros montones %ld, destructores aplazados %ld) ms med/p90:",
                 kModo, kTodas ? " SIN=todas" : "", kNucleosB ? 'b' : 'a', g_fots.size(), sol, g_serieMenu, g_serieOtra, g_sinSuelta, g_reflejo, g_aplazadas, g_retenidas / n, g_otroMonton, g_destruidos);
    std::fprintf(stderr, " esperas abandonadas %ld; cola max %ld liberaciones + %ld llamadas; borradores aplazados %ld (resucitados %ld, repetidos %ld)", g_abandonos, g_maxLib, g_maxLlam, g_borradores, g_resucitados, g_repetidos);
    if (kTortura) std::fprintf(stderr, "; sin proteger: %ld borradores, %ld liberaciones, %ld sueltas", g_sinProt[0], g_sinProt[1], g_sinProt[2]);
    g_sinProt[0] = g_sinProt[1] = g_sinProt[2] = 0;
    if (kTortura) std::fprintf(stderr, "; tortura %d ms: envenenados %ld, sin tamano %ld, sin soltar %zu", kTortura, g_venenos, g_sinTam, g_tam.size());
    std::fprintf(stderr, "; borradores vistos %ld", g_vistos); g_vistos = 0;
    std::fprintf(stderr, "; morfos aplazados %.2f/fot", g_morfos / n); g_morfos = 0;
    g_abandonos = 0;
    g_maxLib = g_maxLlam = g_borradores = g_resucitados = g_repetidos = g_venenos = g_sinTam = 0;
    Linea("fotograma", &Fot::total, false); Linea("P", &Fot::p, false); Linea("D", &Fot::d, false); Linea("L", &Fot::l, false);
    Linea("solape", &Fot::solape, false); Linea("espera_juego", &Fot::espera, false); Linea("espera_pintor", &Fot::ocio, false);
    Linea("paso_arranque", &Fot::paso1, true); Linea("paso_vuelta", &Fot::paso2, true);
    const long salt = g_saltados.exchange(0); g_saltadosTotal += salt;
    std::fprintf(stderr, " | dibujos saltados %.3f/fot (total %ld), cursor nulo al entrar %ld; el juego reinicia el cursor solapando (82795A98 evitado/82764710/82795878): %ld/%ld/%ld; en serie por retardo %ld", salt / n, g_saltadosTotal, g_nulos.exchange(0), g_borraJuego[0], g_borraJuego[1], g_borraJuego[2], g_serieRet);
    g_borraJuego[0] = g_borraJuego[1] = g_borraJuego[2] = g_serieRet = 0;
    std::fprintf(stderr, "\n[escalon] desde la ultima carga: %ld fot, repartidos %.1f %%; en serie: menu %ld, cargando %ld, espera tras carga %ld, espera tras menu %ld, otra llamada %ld, sin suelta %ld",
                 g_dc.total, g_dc.total ? 100.0 * g_dc.rep / g_dc.total : 0.0, g_dc.menu, g_dc.carga, g_dc.espCarga, g_dc.espMenu, g_dc.otra, g_dc.sinSuelta);
    std::fprintf(stderr, "\n");
    if (g_luzOrden) std::fprintf(stderr, "[escalon] luz-orden: %ld veces, %ld altas adelantadas, %ld tiradas\n", g_luzOrden, g_luzAltas, g_luzSoltadas);
    g_luzOrden = g_luzAltas = g_luzSoltadas = 0;
    {
        std::lock_guard<std::mutex> lk(g_muMot);
        for (size_t i = 0; i < g_motivos.size(); i++)
            if (g_mot[i].n) std::fprintf(stderr, "[escalon] motivo %s: %ld veces, %.2f ms/vez, %.2f ms/fotograma, %.2f ms tras soltar\n", g_motivos[i].c_str(), g_mot[i].n, g_mot[i].ms / g_mot[i].n, g_mot[i].ms / n, g_mot[i].pos / g_mot[i].n);
        for (auto& m : g_mot) m = Mot();
    }
    g_fots.clear(); g_serieMenu = g_serieOtra = g_aplazadas = g_sinSuelta = g_reflejo = g_retenidas = g_otroMonton = g_destruidos = 0;
}

// Cierra las medidas del fotograma anterior: llega = entrada en el gancho, t = ya con el pintor libre
void Cierra(Reloj::time_point llega, Reloj::time_point t)
{
    if (!g_hayEntra) { g_tInforme = t; return; }
    g_f.total = Ms(g_tEntra, t);
    g_f.espera = g_esperaL + (float)Ms(llega, t);
    if (g_huboSuelta)
    {
        g_f.p = Ms(g_tArranca, g_tSuelta); g_f.d = Ms(g_tSuelta, g_tFin);
        g_f.l = std::max(0.0, Ms(g_tVuelve, llega) - g_esperaL);
    }
    if (g_f.solapado)
    {
        auto fin = g_tFin < llega ? g_tFin : llega;
        if (g_huboEspera && g_tEspera1 < fin) fin = g_tEspera1;
        g_f.solape = std::max(0.0, Ms(g_tVuelve, fin));
    }
    g_fots.push_back(g_f);
    AdelantaMedidas(g_huboSuelta, g_f.p, g_f.d, g_f.l);   // 30FT
    if (t - g_tInforme >= std::chrono::seconds(5)) { Informa(); g_tInforme = t; }
}

void Inicia()
{
    const char* e = std::getenv("OBLIVION_ESCALON"); kModo = e ? std::atoi(e) : 0;
    e = std::getenv("OBLIVION_ESCALON_SIN"); g_sin = e ? e : ""; kTodas = g_sin == "todas";
    e = std::getenv("OBLIVION_ESCALON_NUCLEOS"); kNucleosB = e && e[0] == 'b';
    kVerif = std::getenv("OBLIVION_ESCALON_VERIF") != nullptr;
    g_escActivo = kModo == 2;
    e = std::getenv("OBLIVION_ESCALON_RETARDO"); if (e && *e) kRetardo = std::max(0, std::atoi(e)); g_retardo = kRetardo;
    e = std::getenv("OBLIVION_ESCALON_RETARDO_MENU"); if (e && *e) kRetardoMenu = std::max(0, std::atoi(e));
    e = std::getenv("OBLIVION_ESCALON_CARGA_MS"); if (e && *e) kCargaMs = std::max(0, std::atoi(e));   // 0 = solo las dos marcas del juego
    std::fprintf(stderr, "[escalon] OBLIVION_ESCALON=%d nucleos=%c retardo=%d retardo_menu=%d\n", kModo, kNucleosB ? 'b' : 'a', kRetardo, kRetardoMenu);
    if (kModo == 2 && kTodas) std::fprintf(stderr, "[escalon] AVISO: SIN=todas. sin esperas antes de tocar datos salvo 822F9CF8 (HUD): INSEGURO, SOLO PARA MEDIR (puede parpadear o cerrarse)\n");
}

// El hilo del juego vuelve a su nucleo de siempre
void NucleoJuego(bool suelto)
{
    if (suelto == g_nucleoSuelto) return;
    g_nucleoSuelto = suelto;
#ifdef __SWITCH__
    if (!kNucleosB) SwitchPinOnly(suelto ? 2 : 0);
#endif
}
}

bool g_escActivo = false;
const int g_escArboles = [] { const char* e = std::getenv("OBLIVION_ESCALON_ARBOLES"); return e ? std::atoi(e) : 1; }();
__thread unsigned t_escZona = 0;   // 30FR
int g_escLuzPend = 0;                        // 30FS: altas de luz aplazadas sin hacer (hilo del juego)
const bool g_escZonas = [] { const char* e = std::getenv("OBLIVION_ESCALON_ZONAS"); return !e || std::atoi(e) != 0; }();
namespace { std::mutex g_lkMu; }
extern "C" void EscLkEntra() { g_lkMu.lock(); }   // 30FF: candado de LockBump (gpu_soft.cpp), solo con ESCALON=2
extern "C" void EscLkSale() { g_lkMu.unlock(); }
bool EscAplaza(PPCContext& ctx, PPCFunc* f)
{
    if (!Protege()) return false;
    g_aplaz.push_back({f, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, kSinCuenta}); return true;
}
// 30FR: 82785410(propiedad r3, luz r4) desde 82786A08, que no usa lo que devuelve. Se hace con el pintor libre, antes de que
// empiece el fotograma siguiente (que es quien lee la lista). Propiedad y luz se retienen con una referencia hasta entonces
namespace { inline void Retiene(uint32_t obj) {
    uint32_t* c = reinterpret_cast<uint32_t*>(g_base + obj + 4); uint32_t v = __atomic_load_n(c, __ATOMIC_RELAXED);
    while (!__atomic_compare_exchange_n(c, &v, __builtin_bswap32(__builtin_bswap32(v) + 1), false, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED)) {} } }
bool EscAplazaLuz(PPCContext& ctx, PPCFunc* f)
{
    static const bool kNo = [] { const char* e = std::getenv("OBLIVION_ESCALON_LUZ"); return e && std::atoi(e) == 0; }();   // solo esta parte
    if (kNo || !(t_escZona & 8) || !Protege()) return false;
    const uint32_t p = ctx.r3.u32, luz = ctx.r4.u32;
    if (!p || !luz || p - ctx.r1.u32 < 0x100000u || luz - ctx.r1.u32 < 0x100000u || !GLoad32(p + 4) || !GLoad32(luz + 4)) return false;
    Retiene(p); Retiene(luz);
    g_aplaz.push_back({f, p, luz, ctx.r5.u32, kLuz});
    g_aplaz.push_back({__imp__sub_82110068, p, 0, 0, kLuz});
    g_aplaz.push_back({__imp__sub_82110068, luz, 0, 0, kLuz});
    g_escLuzPend++; return true;
}
// 30GC: con el reparto, el juego no toca arboles ni esferas que el pintor este leyendo (salian a radio 0: el arbol desaparecia un fotograma)
bool EscProtege() { return Protege(); }
bool EscAplazaArbol(uint32_t nodo, PPCFunc* f, uint64_t f1)
{
    if (!Protege() || !GLoad32(nodo + 4)) return false;
    Retiene(nodo);   // que siga vivo aunque lo suelten antes de vaciar la cola (tambien por los caminos que esperan sin vaciarla)
    g_aplaz.push_back({f, nodo, (uint32_t)(f1 >> 32), (uint32_t)f1, kSinCuenta});
    g_aplaz.push_back({__imp__sub_82110068, nodo, 0, 0, kSinCuenta});
    return true;
}
// 30GM: NiGeomMorpherController::Update (this, tiempo; void): con el pintor en marcha, al cambio de fotograma, como los arboles.
// OBLIVION_ESCALON_MORFO=0 vuelve a esperar al pintor
static void MorfoTarde(PPCContext& ctx, uint8_t* base)
{
    const uint32_t csr = ctx.fpscr.csr;
    const uint64_t t = (uint64_t)ctx.r4.u32 << 32 | ctx.r5.u32;
    std::memcpy(&ctx.f1.f64, &t, 8);
    __imp__sub_8260A7E8(ctx, base);
    ctx.fpscr.setcsr(csr);
}
PPC_FUNC(sub_8260A7E8)
{
    static const bool kAplaza = [] { const char* e = std::getenv("OBLIVION_ESCALON_MORFO"); return !e || std::atoi(e) != 0; }();
    const uint32_t p = ctx.r3.u32;
    if (__builtin_expect(g_escActivo, 0) && kAplaza && !g_base[0x82A98199] && p && p - ctx.r1.u32 >= 0x100000u)   // ese byte: morfos con tareas en otro hilo (0 siempre visto; si no, se espera)
    {
        const double f1 = ctx.f1.f64; uint64_t t; std::memcpy(&t, &f1, 8);
        if (EscAplazaArbol(p, MorfoTarde, t))
        {
            g_morfos++;
            return;
        }
    }
    ESC_TOCA("8260A7E8");
    __imp__sub_8260A7E8(ctx, base);
}
// 30FS: antes de tocar las listas de luces (quitar, rehacer), las altas aplazadas se hacen ya, para no quedar detras de la baja.
// Con el pintor libre; si no se pudo esperar (cerrojo), se tiran soltando las referencias
void EscLuzOrden(PPCContext& ctx, uint8_t* base, std::atomic<int>& motivo, const char* nombre)
{
    if (!t_juego || t_enPintado || g_vaciando) return;
    if (g_escSolapando.load(std::memory_order_relaxed)) EscTocaFrio(motivo, nombre);
    const bool libre = g_fase.load() == 0 || !g_escSolapando.load();
    std::vector<Aplaz> altas; size_t q = 0;
    for (const Aplaz& a : g_aplaz) if (a.cuenta == kLuz) altas.push_back(a); else g_aplaz[q++] = a;
    g_aplaz.resize(q); g_escLuzPend = 0; g_luzOrden++;
    for (const Aplaz& a : altas)
    {
        if (a.f != __imp__sub_82110068) { if (!libre) { g_luzSoltadas++; continue; } g_luzAltas++; }
        PPCContext c = ctx; c.r3.u64 = a.r3; c.r4.u64 = a.r4; c.r5.u64 = a.r5; a.f(c, base);
    }
    ctx.fpscr.setcsr(ctx.fpscr.csr);
}
bool EscDestruye(PPCContext& ctx, uint8_t* base, PPCFunc* f)
{
    if ((kSuelto || kTodas) && g_pintando.load(std::memory_order_relaxed) && t_juego && !t_enPintado) g_sinProt[0]++;
    if (t_juego && !t_enPintado) g_vistos++;   // borradores de Gamebryo que corren en calcular (aplazados o no)
    if (!Protege()) return false;
    const uint32_t p = ctx.r3.u32;
    if (!p || p - ctx.r1.u32 < 0x100000u) return false;      // en la pila: el pintor no lo ve
    if (!(ctx.r4.u32 & 1)) { ESC_TOCA("borrador-en-sitio"); return false; }
    if (!g_pend.insert(p).second) { g_repetidos++; return true; }
    g_aplaz.push_back({f, p, ctx.r4.u32, ctx.r5.u32, GLoad32(p + 4)}); g_borradores++; return true;
}
void EscVacia(PPCContext& ctx, uint8_t* base)
{
    if (!g_escActivo || !t_juego || t_enPintado) return;
    ESC_TOCA("vaciado");
    if (!g_pintando.load()) Sincroniza(ctx, base);
}

bool EscHiloJuego() { return t_juego && !t_enPintado; }
bool EscPintorPinta() { return g_escSolapando.load(std::memory_order_relaxed) && g_fase.load() != 0; }

bool EscalonSolapa() { const char* e = std::getenv("OBLIVION_ESCALON"); return e && std::atoi(e) == 2; }   // (sonido: prioridad)

void EscTocaFrio(std::atomic<int>& motivo, const char* nombre)
{
    int m = motivo.load(std::memory_order_acquire);
    if (m < 0) { m = EscMotivo(nombre); motivo.store(m, std::memory_order_release); }
    EscTocaLento(m);
}

int EscMotivo(const char* nombre)
{
    std::lock_guard<std::mutex> lk(g_muMot);
    for (size_t i = 0; i < g_motivos.size(); i++) if (g_motivos[i] == nombre) return (int)i;
    g_salta[g_motivos.size()] = Sin(nombre);
    g_motivos.push_back(nombre); return (int)g_motivos.size() - 1;
}

void EscTocaLento(int m)
{
    if (!t_juego || t_enPintado || g_salta[m].load(std::memory_order_relaxed)) return;
    const auto t0 = Reloj::now();
    if (g_fase.load() == 0) return;
    g_escSolapando.store(false);
    g_escJuegoParado.store(1, std::memory_order_relaxed);   // 30GA
    for (int ms = 1; !g_avFin.EsperaMs(1) && g_fase.load() != 0; ms++)
    {
        const uint32_t cs = g_csPintor.load();
        if (cs && GLoad32(cs + 24) == g_duenoJuego)
        {   // el pintor espera un cerrojo mio: seguir sin esperar (las colas siguen reteniendo) y volver a intentarlo mas adelante
            g_abandonos++; g_escSolapando.store(true); g_escJuegoParado.store(0, std::memory_order_relaxed); return;
        }
        if (ms % 5000 == 0 && ms <= 30000) Vigilante(ms / 1000, g_motivos[m].c_str());
    }
    g_escJuegoParado.store(0, std::memory_order_relaxed);
    const auto t1 = Reloj::now();
    if (!g_huboEspera) { g_huboEspera = true; g_tEspera1 = t0; }
    g_esperaL += (float)Ms(t0, t1);
    std::lock_guard<std::mutex> lm(g_muMot);
    g_mot[m].n++; g_mot[m].ms += Ms(t0, t1); g_mot[m].pos += Ms(g_tVuelve, t0);
}

void EscSuelta(uint8_t* base)
{
    if (!t_en87 || !t_enPintado || g_huboSuelta) return;
    // 30FO: el reflejo del agua (82AFF250) pinta la escena antes que la de verdad: si se suelta ahi, la principal se recorre con el juego
    // moviendo nodos y parpadean los personajes. OBLIVION_ESCALON_REFLEJO=0 lo deja como antes (pruebas).
    static const bool kNoEnReflejo = [] { const char* e = std::getenv("OBLIVION_ESCALON_REFLEJO"); return !(e && std::atoi(e) == 0); }();
    if (kNoEnReflejo && GLoad32(0x82AFF250) >> 24) { if (t_pintor) g_reflejo++; return; }
    g_huboSuelta = true;
    g_tSuelta = Reloj::now();
    const uint32_t obj = GLoad32(0x82B059CC + 12);
    uint32_t v = GLoad32(0x82B06530); std::memcpy(&g_reloj[0], &v, 4);
    float a, b; v = obj ? GLoad32(obj + 36) : GLoad32(0x820B3D04); std::memcpy(&a, &v, 4); v = GLoad32(0x820B3A6C); std::memcpy(&b, &v, 4);
    g_reloj[1] = a * b;
    if (t_pintor) { EscManosSuelta(base, g_pctx); g_fase.store(2); g_avSuelta.Senal(); }   // 30FK: copia con el juego parado
}


PPC_FUNC(sub_82117C18)
{
    static bool listo = (Inicia(), true); (void)listo;
    g_r1Bucle = ctx.r1.u32 - 272;       // 272 = su marco (stwu r1,-272)
    t_juego = true;
    g_duenoJuego = GLoad32(ctx.r13.u32 + 0x100);
    __imp__sub_82117C18(ctx, base);
}

PPC_FUNC(sub_827876E0)
{
    t_en87++;
    if (t_pintor && !g_huboSuelta && !(GLoad32(0x82AFF250) >> 24)) EscPostEmpieza();   // 30FQ: el recorrido principal apunta los personajes
    __imp__sub_827876E0(ctx, base);
    PonMarca(g_apuntaHilo, false);
    t_en87--;
}

// 30FW: 0 = se puede repartir, 1 = menu, 2 = cargando (hilo de carga vivo o 82B052D2)
static int Estado(PPCContext& ctx, uint8_t* base)
{
    PPCContext c = ctx; sub_8211DEB8(c, base); const bool cargando = c.r3.u32 & 0xFF;
    if (cargando || base[0x82B052D2]) return 2;
    c = ctx; sub_822E0A08(c, base); return (c.r3.u32 & 0xFF) ? 1 : 0;
}
// pone la espera que toca (nunca acorta una mas larga pendiente) y lo apunta en el registro al dejar de repartir
static void Aparta(int estado, const char* que, uint32_t lr)
{
    const bool nuevaCarga = estado == 2 && !g_cargaba;
    if (nuevaCarga) g_dc = {};
    g_cargaba = estado == 2;
    const int n = estado >= 2 ? kRetardo : kRetardoMenu;   // 3 = «otra llamada»: el juego repinta a mitad de una carga de celda
    if (n >= g_retardo) { g_retardo = n; g_espCarga = estado >= 2; }
    if (!g_avisaInicio || nuevaCarga) { g_avisaInicio = true; std::fprintf(stderr, "[escalon] en serie: %s (lr=%08X)\n", que, lr); }
}

PPC_FUNC(sub_82118A70)
{
    if (t_pintor || t_enPintado || !t_juego) { __imp__sub_82118A70(ctx, base); return; }
    if (!kModo) { __imp__sub_82118A70(ctx, base); return; }   // 30FF: apagado, ni medidas ni informe
    if (ctx.r1.u32 != g_r1Bucle)
    {   // cargas, videos y esperas: en serie y sin nadie pintando
        if (g_pedido)
        {
            const auto a = Reloj::now();
            g_escSolapando.store(false);
            EsperaTodo("otra-llamada");
            if (!g_huboEspera) { g_huboEspera = true; g_tEspera1 = a; }
            g_esperaL += (float)Ms(a, Reloj::now());
        }
        g_pintando.store(false);
        g_escUltReparto.store(0, std::memory_order_relaxed);   // 30GA
        if (kModo == 2) { Sincroniza(ctx, base); NucleoJuego(false); }
        {
            const int e = Estado(ctx, base);
            Aparta(e == 2 ? 2 : 3, e == 2 ? "otra llamada, cargando" : "otra llamada", (uint32_t)ctx.lr);
            g_serieOtra++; g_dc.total++; g_dc.otra++;
        }
        EscLuzVacia();
        __imp__sub_82118A70(ctx, base);
        return;
    }
    const auto llega = Reloj::now();
    if (kModo)
    {
        g_escSolapando.store(false);
        g_finCorto = !kHuecoFin; EsperaTodo("siguiente-fotograma"); g_finCorto = false;   // 30GG
        g_pintando.store(false);
        Sincroniza(ctx, base);
    }
    const auto t0 = Reloj::now();      // frontera del fotograma: ya sin nadie pintando
    EscLuzFot(ctx, base);
    const double largo = g_hayEntra ? Ms(g_tEntra, llega) : 0.0;   // 30FW: duracion del fotograma que acaba
    Cierra(llega, t0);
    g_f = Fot(); g_hayEntra = true; g_tEntra = t0; g_huboEspera = false; g_huboSuelta = false; g_esperaL = 0;

    bool serie = !kModo;
    if (!serie)
    {
        int e = Estado(ctx, base);
        if (e != 2 && kCargaMs && largo > kCargaMs) { e = 2; std::fprintf(stderr, "[escalon] fotograma de %.0f ms: se trata como carga\n", largo); }
        g_dc.total++;
        if (e)
        {
            serie = true; g_serieMenu++;
            Aparta(e, e == 2 ? "cargando" : "menu", (uint32_t)ctx.lr);
            if (e == 2) g_dc.carga++; else g_dc.menu++;
        }
        else
        {
            g_cargaba = false;
            if (g_retardo > 0) { serie = true; g_retardo--; g_serieRet++; if (g_espCarga) g_dc.espCarga++; else g_dc.espMenu++; }
            else if (g_avisaInicio) { g_avisaInicio = false; std::fprintf(stderr, "[escalon] empieza a escalonar (modo %d, %ld en serie desde la ultima carga)\n", kModo, g_dc.total - 1 - g_dc.rep); }
        }
    }
    if (serie)
    {
        g_escUltReparto.store(0, std::memory_order_relaxed);   // 30GA
        EscLuzVacia();
        if (kModo == 2) NucleoJuego(false);
        t_enPintado++; g_tArranca = Reloj::now();
        __imp__sub_82118A70(ctx, base);
        t_enPintado--;
        g_tFin = g_tVuelve = Reloj::now();
        return;
    }
    static bool listo = (Arranca(ctx, base), true); (void)listo;
    if (kModo == 2) NucleoJuego(true);
    g_pctx = ctx;                       // los registros del juego no se tocan: tras volver quedan como estaban
    g_pctx.r1.u64 = g_pila + kPila - 0x200;
    g_pctx.r13.u64 = g_pcr;
    g_avSuelta.Borra(); g_avFin.Borra();
    { void EscBrazosFoto(); EscBrazosFoto(); }   // 30GE: bit de los brazos antes de pintar
    g_fase.store(1);
    g_tPide = Reloj::now();
    if (kModo == 2) g_escUltReparto.store(std::chrono::duration_cast<std::chrono::nanoseconds>(g_tPide.time_since_epoch()).count(), std::memory_order_relaxed);   // 30GA
    g_pedido = true;
    g_avPide.Senal();
    Espera(kModo == 2 ? g_avSuelta : g_avFin, "punto de suelta");
    g_tVuelve = Reloj::now();
    g_f.paso1 = Ms(g_tPide, g_tArranca);
    g_f.ocio = g_ocio;
    if (g_huboSuelta) g_f.paso2 = Ms(kModo == 2 ? g_tSuelta : g_tFin, g_tVuelve);
    else g_sinSuelta++;
    if (g_huboSuelta) g_dc.rep++; else g_dc.sinSuelta++;
    if (kModo == 2 && g_fase.load() != 0) { g_f.solapado = true; g_pintando.store(true); g_escSolapando.store(true); }
}

// El pintado lee el reloj del juego que habia al soltar, no el que L esta cambiando
PPC_FUNC(sub_82113F60)
{
    if (!t_pintor || kModo != 2 || !g_huboSuelta) { __imp__sub_82113F60(ctx, base); return; }
    if (ctx.r3.u32 & 0xFF)
    {
        PPCContext c = ctx; sub_822E0A08(c, base);
        if (c.r3.u32 & 0xFF) { uint32_t v = GLoad32(0x82083468); float f; std::memcpy(&f, &v, 4); ctx.f1.f64 = f; }
        else ctx.f1.f64 = g_reloj[0];
    }
    else ctx.f1.f64 = g_reloj[1];
}

PPC_FUNC(sub_8276DAC0)
{
    if (!kSuelto && g_pintando.load(std::memory_order_relaxed) && t_juego && !t_enPintado) { g_aplaz.push_back({__imp__sub_8276DAC0, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, kSinCuenta}); return; }
    __imp__sub_8276DAC0(ctx, base);
}
PPC_FUNC(sub_82591EC0)
{
    if (!kSuelto && g_pintando.load(std::memory_order_relaxed) && t_juego && !t_enPintado) { g_aplaz.push_back({__imp__sub_82591EC0, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, kSinCuenta}); return; }
    __imp__sub_82591EC0(ctx, base);
}

// Liberaciones de L con el pintor ocupado: se hacen al sincronizar, para que D no lea memoria reutilizada
PPC_FUNC(sub_82110E80)
{
    if (g_pintando.load(std::memory_order_relaxed) && t_juego && !t_enPintado)
    {
        if (ctx.r3.u32 == kMonton && kSuelto) { g_sinProt[1]++; if (ctx.r4.u32) Envenena(base, ctx.r4.u32); }
        else if (ctx.r3.u32 == kMonton)
        {
            if (ctx.r4.u32) g_aplaz.push_back({nullptr, ctx.r3.u32, ctx.r4.u32, 0, kSinCuenta});
            return;
        }
        g_otroMonton++;
    }
    if (__builtin_expect(kTortura, 0) && ctx.r3.u32 == kMonton && ctx.r4.u32 && !(kSuelto && g_pintando.load() && t_juego && !t_enPintado)) Envenena(base, ctx.r4.u32, g_vaciando && t_juego);
    __imp__sub_82110E80(ctx, base);
}

// Soltar un objeto: la ultima referencia llama al destructor. Se aplaza al sincronizar (el pintor puede estar dibujandolo); los
// objetos de la pila no se aplazan.
PPC_FUNC(sub_82110068)
{
    if (__builtin_expect(g_pintando.load(std::memory_order_relaxed), 0) && t_juego && !t_enPintado && ctx.r3.u32 && ctx.r3.u32 - ctx.r1.u32 >= 0x100000 && GLoad32(ctx.r3.u32 + 4) == 1)
    {
        if (kSuelto) { g_sinProt[2]++; __imp__sub_82110068(ctx, base); return; }
        g_aplaz.push_back({__imp__sub_82110068, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, kSinCuenta}); g_destruidos++; return;   // se aplaza la resta entera
    }
    __imp__sub_82110068(ctx, base);
}

// 82795A98 (tools/cursor.py): 0 = no limpiar el cursor de dibujo (lo llama el juego con el pintor ocupado)
extern "C" int NoxCursorLibre() { return !(g_pintando.load(std::memory_order_relaxed) && t_juego && !t_enPintado); }

// Dibujo con piel (solo lo llama 827D90C0): si el juego dejo el cursor a cero mientras se solapa, se salta
PPC_FUNC(sub_82776A90)
{
    if (__builtin_expect(g_escActivo, 0) && !GLoad32(kCursor))
    {
        g_nulos++;
        if (kModo == 2 && t_pintor && g_pintando.load()) { g_saltados++; return; }
    }
    EscManosDibuja(ctx, base, __imp__sub_82776A90);   // 30FK
}
// Los que ponen el cursor a cero: cuantas veces los llama el juego con el pintor ocupado
#define BORRA(f, i) PPC_FUNC(sub_##f) { if (g_pintando.load(std::memory_order_relaxed) && t_juego && !t_enPintado) g_borraJuego[i]++; __imp__sub_##f(ctx, base); }
// (nombres escritos enteros para switch_muertos: sub_82795A98 sub_82764710 sub_82795878)
// 30GG: 82795A98 ademas vacia la lista de la luz (r3): se apunta para repasarla en cuanto vuelva a pedirse
PPC_FUNC(sub_82795A98) { if (g_pintando.load(std::memory_order_relaxed) && t_juego && !t_enPintado) g_borraJuego[0]++; const uint32_t luz = ctx.r3.u32; __imp__sub_82795A98(ctx, base); LuzTurnoVaciada(luz); }
BORRA(82764710, 1)
BORRA(82795878, 2)

// Vacia la cache de datos extra: la generacion global se sube con atomico (la pueden llamar los dos hilos)
static void Invalida(PPCContext& ctx, uint8_t* base)
{
    uint32_t* g = reinterpret_cast<uint32_t*>(base + 0x82B051E0);
    uint32_t v = __atomic_load_n(g, __ATOMIC_RELAXED);
    while (!__atomic_compare_exchange_n(g, &v, __builtin_bswap32(__builtin_bswap32(v) + 1), false, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED)) {}
    const uint32_t tls = GLoad32(ctx.r13.u32);
    GStore32(tls + 64, GLoad32(tls + 64) + 1);
    if (ctx.r3.u32 == GLoad32(tls + 60)) { std::memset(base + tls + 72, 0, 372); GStore32(tls + 60, 0); }
}
PPC_FUNC(sub_82133B30)
{
    if (!kModo) { __imp__sub_82133B30(ctx, base); return; }
    if (kVerif && !t_pintor && !g_pintando.load(std::memory_order_relaxed))
    {   // compara con la original (solo con un hilo)
        static long n = 0, mal = 0;
        const uint32_t tls = GLoad32(ctx.r13.u32);
        static uint8_t a[0x180], m[0x180]; uint32_t ga, gm; const PPCContext c0 = ctx;
        std::memcpy(a, base + tls + 60, 0x180); ga = GLoad32(0x82B051E0);
        Invalida(ctx, base);
        std::memcpy(m, base + tls + 60, 0x180); gm = GLoad32(0x82B051E0);
        std::memcpy(base + tls + 60, a, 0x180); GStore32(0x82B051E0, ga); ctx = c0;
        __imp__sub_82133B30(ctx, base);
        if (std::memcmp(m, base + tls + 60, 0x180) || gm != GLoad32(0x82B051E0)) mal++;
        if (++n % 2000 == 1) std::fprintf(stderr, "[escalon] verif 82133B30: %ld comparadas, %ld distintas\n", n, mal);
        return;
    }
    Invalida(ctx, base);
}


extern "C" PPC_FUNC(__imp__sub_827CC648);
PPC_FUNC(sub_827CC648)
{
    EscManosDibuja(ctx, base, __imp__sub_827CC648);   // 30FK
}
