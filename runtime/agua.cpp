// 30DT: las olas del agua, solo si hay agua. sub_821CFB78 = TESWaterSystem::UpdateWaterDisplacementSimulation (r3 = sistema): dibuja cada
// fotograma el mapa de alturas de las olas en una textura (+16) que solo usa el shader del agua (global 0x82B000A8). En la ciudad y en los
// interiores sin agua eran 0,45 ms del hilo del juego, y ademas trabajo de la grafica, para nada. g_aguaFot (tapados.cpp, Decide) = ultimo
// fotograma en que alguna lamina de agua pintaba pixeles o no se sabia (en la ciudad hay laminas bajo las calles: se dibujan y no se ven). Se salta si hace mas de 4, si no llueve (+24 = 0: con lluvia el temporizador
// avanza aqui dentro) y si las texturas (+8, +16) ya existen; aun asi se hace 1 de cada 8, para enterarse de que empieza a llover.
// Al volver a ver agua, el primer fotograma lleva las olas de hace un momento y el siguiente ya las nuevas. OBLIVION_AGUA=0: como el original.
//
// 30GY: con agua a la vista y la camara casi sin girar desde el ULTIMO REFLEJO PINTADO, el reflejo se pinta un fotograma si y otro no (el
// agua lee la imagen por posicion en pantalla: con un fotograma de retraso se mueve pocos pixeles). OBLIVION_AGUA_TURNO (1; 0 = como antes),
// OBLIVION_AGUA_GIRO (grados, 0.2: con 0,46 por fotograma el reflejo avanzaba a saltos), OBLIVION_AGUA_AVANCE (unidades, 40). Tambien se pinta si cambia el campo de vision (arco).
//
// 30GL: el reflejo (sub_821CF1F8, la llama solo sub_821CAAF8) pinta una escena entera aparte en cada fotograma. Ahora solo si el agua se ve.
// Lamina de agua = dibujo de la escena principal que LEE la imagen del reflejo (se aprende de las copias hechas mientras se pinta el
// reflejo), asi valen todas las variantes del shader. El hilo de la GPU le pone una consulta de pixeles; el que pinta decide con lo ultimo
// que se sabe. Si se salta no se toca nada: el shader del agua sigue con la imagen de la ultima vez (la funcion no deja estado que otros
// esperen: camara, destino y marca 82AFF250 se ponen y quitan dentro). Ante la duda, se pinta.
#include "guest.h"
#include "tapados.h"
#include "agua.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
uint32_t g_aguaFot = 0;
extern "C" PPC_FUNC(__imp__sub_821CFB78);
PPC_FUNC(sub_821CFB78)
{
    static const bool kOn = [] { const char* e = std::getenv("OBLIVION_AGUA"); return !(e && std::atoi(e) == 0); }();
    static const bool kLog = std::getenv("OBLIVION_AGUA_LOG");
    static uint32_t vez = 0; static long n[2];
    const uint32_t a = ctx.r3.u32, fot = g_tapFot.load(std::memory_order_relaxed);
    const bool salta = kOn && fot - g_aguaFot > 4 && PPC_LOAD_U32(a + 24) == 0 && PPC_LOAD_U32(a + 8) && PPC_LOAD_U32(a + 16) && (++vez & 7);
    n[salta]++;
    if (kLog && (n[0] + n[1]) % 500 == 0) std::fprintf(stderr, "[agua] olas hechas %ld, saltadas %ld; agua vista hace %u fotogramas\n", n[0], n[1], fot - g_aguaFot);
    if (!salta) __imp__sub_821CFB78(ctx, base);
}

// ================= 30GL: el reflejo =================
const int g_aguaModo = [] { const char* e = std::getenv("OBLIVION_AGUA_VISTA"); return e && *e ? std::atoi(e) : 1; }();
uint32_t g_aguaDib = 0;
bool g_enReflejo = false;
bool g_aguaHecho = false;
uint32_t AguaUsedTex(const std::vector<uint32_t>& sh);   // gpu_soft.cpp
namespace
{
constexpr uint32_t kViejo = 30;   // nunca mas de tantos fotogramas sin pintarlo
constexpr uint32_t kVisto = 8;    // con pixeles en los ultimos tantos fotogramas: se ve (la GPU contesta 2-3 fotogramas tarde)
constexpr uint32_t kHueco = 16;   // sin mandarse agua mas de tantos: «entra en la vista» (tapados la revisa cada 4-8: eso no es entrar)
// lo que publica el hilo de la GPU (numeros de fotograma del reflejo)
std::atomic<uint32_t> g_ultPix{0}, g_ultRes{0}, g_ultMandado{0}, g_ultEntrada{0};
std::atomic<uint32_t> g_nMandado{0}, g_nPix{0};
std::atomic<bool> g_conocida{false};
std::atomic<uint32_t> g_edad[256];   // fotogramas de retraso que llevaria el reflejo en cada fotograma
std::atomic<long> g_hist[7];         // auditoria: retraso en los fotogramas con agua a la vista: 0, 1, 2, 3, 4, 5-30, mas
// hilo de la GPU
uint32_t g_dir[4]; uint32_t g_nDir = 0;   // destinos de las copias del ultimo reflejo pintado (la imagen que lee el agua)
}
void AguaResuelve(const uint32_t* regs)
{
    if (!(regs[kRegAgua] & 1) || (regs[0x2318] & 7) >= 4) return;   // solo copias de color hechas mientras se pinta el reflejo
    const uint32_t d = regs[0x2319] & 0x1FFFF000u; if (!d) return;
    const uint32_t n = regs[kRegAgua] >> 1;
    static uint32_t deQue = 0, antes = 0; static int nl = 0;
    if (n != deQue) { deQue = n; g_nDir = 0; }   // solo valen las del ultimo reflejo pintado: al cambiar de sitio la memoria se reusa
    if (g_nDir < 4) g_dir[g_nDir++] = d;
    g_conocida.store(true, std::memory_order_release);
    if (d != antes && nl < 12) { nl++; std::fprintf(stderr, "[agua] imagen del reflejo en %08X\n", d); }
    antes = d;
}
void AguaDibujo(const uint32_t* regs, const std::vector<uint32_t>& ps, uint32_t hashPs, uint32_t hashVs)
{
    g_aguaDib = 0; g_aguaHecho = false;
    const uint32_t v = regs[kRegAgua], n = v >> 1;
    // superficie de la escena: las pasadas pequenas (ondas del agua, mapas de 128-256) no cuentan
    if (!g_nDir || (v & 1) || !n || (regs[0x2208] & 7) == 6 || (regs[0x2000] & 0x3FFF) < 512) return;
    static struct { uint32_t h = 0, n = 0, m = 0; } cache[512];
    auto& c = cache[hashPs & 511];
    if (c.h != hashPs || c.n != (uint32_t)ps.size()) c = {hashPs, (uint32_t)ps.size(), AguaUsedTex(ps) & 0xFFFFu};
    bool agua = false;
    for (uint32_t u = c.m; u && !agua; u &= u - 1)
    {
        const uint32_t* t = regs + 0x4800 + 6 * __builtin_ctz(u);
        // ademas la forma de la imagen (formato 6, 256x256): UsedTex puede pasarse y la memoria vieja la reusan otras texturas
        if ((t[1] & 0x3F) != 6 || (t[2] & 0x03FFFFFFu) != (255u | 255u << 13)) continue;
        for (uint32_t i = 0; i < g_nDir; i++) agua |= (t[1] & 0x1FFFF000u) == g_dir[i];
    }
    if (!agua) return;
    g_aguaDib = n;
    {   // variantes vistas
        static uint64_t vistas[32]; static int nv = 0; const uint64_t k = (uint64_t)hashVs << 32 | hashPs; int i = 0;
        while (i < nv && vistas[i] != k) i++;
        if (i == nv && nv < 32) { vistas[nv++] = k; std::fprintf(stderr, "[agua] variante %d: vs %08X ps %08X\n", nv, hashVs, hashPs); }
    }
    const uint32_t ult = g_ultMandado.load(std::memory_order_relaxed);
    if (ult != n)
    {
        if (n - ult > kHueco) g_ultEntrada.store(n, std::memory_order_release);
        g_ultMandado.store(n, std::memory_order_release); g_nMandado.fetch_add(1, std::memory_order_relaxed);
    }
}
void AguaDibujado()
{
    if (g_aguaDib && !g_aguaHecho) AguaResultado(g_aguaDib, 1);
    g_aguaDib = 0;
}
void AguaResultado(uint32_t n, uint32_t pixeles)
{
    if (pixeles && n > g_ultPix.load(std::memory_order_relaxed))
    {
        g_ultPix.store(n, std::memory_order_release); g_nPix.fetch_add(1, std::memory_order_relaxed);
        const uint32_t e = g_edad[n & 255].load(std::memory_order_relaxed);
        g_hist[e <= 4 ? e : e <= kViejo ? 5 : 6].fetch_add(1, std::memory_order_relaxed);
        if (g_aguaModo == 2 && e > 1) { static int nl = 0; if (nl++ < 200) std::fprintf(stderr, "[agua] auditoria: fotograma %u a la vista con %u de retraso\n", n, e); }
    }
    if (n > g_ultRes.load(std::memory_order_relaxed)) g_ultRes.store(n, std::memory_order_release);
}

extern "C" PPC_FUNC(__imp__sub_821CF1F8);
PPC_EXTERN_FUNC(sub_822E0A08);   // menu
PPC_EXTERN_FUNC(sub_8211DEB8);   // cargando
PPC_EXTERN_FUNC(sub_8255D488);   // hace sitio en la cola de ordenes
namespace
{
void Marca(PPCContext& ctx, uint8_t* base, uint32_t dev, uint32_t v)
{
    uint32_t p = PPC_LOAD_U32(dev);
    if (p > PPC_LOAD_U32(dev + 8)) { const PPCContext c = ctx; ctx.r3.u64 = dev; sub_8255D488(ctx, base); ctx = c; p = PPC_LOAD_U32(dev); }
    PPC_STORE_U32(p + 4, kRegAgua); PPC_STORE_U32(p + 8, v); PPC_STORE_U32(dev, p + 8);
}
float F32(uint8_t* base, uint32_t a) { const uint32_t v = PPC_LOAD_U32(a); float f; std::memcpy(&f, &v, 4); return f; }
// 30GY: lo que mira la camara (NiCamera). Giro del mundo en +352 (tres filas de 4 floats), posicion en +400 y mundo->pantalla en +512
// (el largo de su primera fila es 1/tan del medio campo de vision).
struct Mira { float r[9], p[3], fov; };
Mira LeeMira(uint8_t* base, uint32_t c)
{
    Mira m;
    for (int i = 0; i < 9; i++) m.r[i] = F32(base, c + 352 + 16 * (i / 3) + 4 * (i % 3));
    for (int i = 0; i < 3; i++) m.p[i] = F32(base, c + 400 + 4 * i);
    const float x = F32(base, c + 512), y = F32(base, c + 516), z = F32(base, c + 520); m.fov = std::sqrt(x * x + y * y + z * z);
    return m;
}
float Grados(const Mira& a, const Mira& b)
{
    float d = 0; for (int i = 0; i < 9; i++) d += (a.r[i] - b.r[i]) * (a.r[i] - b.r[i]);
    return 2.0f * std::asin(std::min(1.0f, std::sqrt(d) / 2.828427f)) * 57.29578f;
}
}
PPC_FUNC(sub_821CF1F8)
{
    const uint32_t rend = g_aguaModo ? PPC_LOAD_U32(0x82A96628u) : 0, dev = rend ? PPC_LOAD_U32(rend + 652) : 0;
    if (!dev) { g_enReflejo = true; __imp__sub_821CF1F8(ctx, base); g_enReflejo = false; return; }
    static const bool kTurno = [] { const char* e = std::getenv("OBLIVION_AGUA_TURNO"); return !(e && std::atoi(e) == 0); }();
    static const float kGiro = [] { const char* e = std::getenv("OBLIVION_AGUA_GIRO"); return e && *e ? (float)std::atof(e) : 0.2f; }();
    static const float kAvance = [] { const char* e = std::getenv("OBLIVION_AGUA_AVANCE"); return e && *e ? (float)std::atof(e) : 40.0f; }();
    static Mira pintada{}; static long nAlterno = 0, nGiro = 0;
    static uint32_t n = 0, ultPintado = 0, fotAntes = 0, forzado = kViejo;
    static long nPintados = 0, nLlamadas = 0, nEntrar = 0, nTurno = 0, nForzado = 0; static float cam[3];
    n++;
    const uint32_t fot = g_tapFot.load(std::memory_order_relaxed);
    Mira mira{}; bool hayCam = false;
    bool duda = fot - fotAntes > 2;   // la funcion no se ha llamado en un rato (interior, carga)
    fotAntes = fot;
    {
        PPCContext c = ctx; sub_8211DEB8(c, base); duda |= (c.r3.u32 & 0xFF) != 0 || base[0x82B052D2];
        c = ctx; sub_822E0A08(c, base); duda |= (c.r3.u32 & 0xFF) != 0;   // menu
        const uint32_t raiz = PPC_LOAD_U32(0x82B05A14u), camara = raiz > 0x10000u ? PPC_LOAD_U32(raiz + 640) : 0;
        if (camara > 0x10000u) { mira = LeeMira(base, camara); hayCam = true; }
        if (camara > 0x10000u)
        {   // puertas y viajes: la camara salta
            float p[3], d = 0; for (int k = 0; k < 3; k++) { p[k] = F32(base, camara + 400 + 4 * k); d += std::fabs(p[k] - cam[k]); cam[k] = p[k]; }
            duda |= d > 400.0f;
        }
    }
    if (duda) forzado = kViejo;
    const uint32_t sis = ctx.r3.u32, sombreador = PPC_LOAD_U32(0x82B000A8u);
    // sin camara, destino o textura puesta en el shader (primera vez, o los libera el juego), o sin saber aun donde queda la imagen
    const bool falta = !sis || !PPC_LOAD_U32(sis) || !PPC_LOAD_U32(sis + 4) || !sombreador || !PPC_LOAD_U32(sombreador + 264) || !g_conocida.load(std::memory_order_acquire);
    const uint32_t pix = g_ultPix.load(std::memory_order_acquire), res = g_ultRes.load(std::memory_order_acquire),
                   mandado = g_ultMandado.load(std::memory_order_acquire), entrada = g_ultEntrada.load(std::memory_order_acquire);
    // visto: pixeles hace poco, o quedan consultas sin contestar y lo ultimo contestado se veia
    const bool visto = (pix && n - pix <= kVisto) || (pix && res < mandado && res - pix <= 4 && n - mandado <= kViejo);
    const bool entra = entrada && (res < entrada || n - entrada <= 4) && n - entrada < kViejo;   // recien entrada, sin contestar
    const bool turno = n - ultPintado >= kViejo;
    // 30GY: si solo manda «visto» y el fotograma anterior se pinto, este puede quedarse con la imagen de hace uno
    float giro = 0, avance = 0; bool quieta = false;
    if (hayCam)
    {
        giro = Grados(pintada, mira);
        for (int k = 0; k < 3; k++) avance += (mira.p[k] - pintada.p[k]) * (mira.p[k] - pintada.p[k]);
        avance = std::sqrt(avance);
        quieta = giro < kGiro && avance < kAvance && std::fabs(mira.fov - pintada.fov) <= 0.001f * mira.fov;
    }
    const bool solo = visto && !forzado && !falta && !entra && n - ultPintado == 1;
    const bool alterna = kTurno && solo && quieta;
    if (alterna) nAlterno++; else if (kTurno && solo) nGiro++;
    const bool pinta = !alterna && (forzado || falta || visto || entra || turno);
    if (pinta) pintada = mira;
    if (!visto && !forzado && !falta) { if (entra) nEntrar++; else if (turno) nTurno++; }
    if (forzado) { forzado--; nForzado++; } else if (falta) nForzado++;
    g_edad[n & 255].store(pinta ? 0u : n - ultPintado, std::memory_order_relaxed);
    if (pinta) { ultPintado = n; nPintados++; }
    if (++nLlamadas == 600)
    {
        std::fprintf(stderr, "[agua] reflejos pintados %ld de %ld; agua mandada en %u, con pixeles en %u; por entrar %ld, por turno %ld (por duda %ld); saltados por turno alterno %ld, pintados por giro %ld\n",
                     nPintados, nLlamadas, g_nMandado.exchange(0), g_nPix.exchange(0), nEntrar, nTurno, nForzado, nAlterno, nGiro);
        if (g_aguaModo == 2)
            std::fprintf(stderr, "[agua] auditoria, retraso a la vista (acumulado): 0:%ld 1:%ld 2:%ld 3:%ld 4:%ld 5-30:%ld mas:%ld\n",
                         g_hist[0].load(), g_hist[1].load(), g_hist[2].load(), g_hist[3].load(), g_hist[4].load(), g_hist[5].load(), g_hist[6].load());
        nPintados = nLlamadas = nEntrar = nTurno = nForzado = nAlterno = nGiro = 0;
    }
    if (pinta || g_aguaModo == 2)
    {
        Marca(ctx, base, dev, n << 1 | 1);
        g_enReflejo = true; __imp__sub_821CF1F8(ctx, base); g_enReflejo = false;
    }
    Marca(ctx, base, dev, n << 1);
}
