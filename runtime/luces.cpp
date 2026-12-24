// 30DL: preparacion de luces por objeto del hilo del juego, en C++ nativo con el mismo resultado bit a bit:
//   827A52A8  deja los 8 huecos "sin luz"     827A70C0  reparte segun la propiedad     827A64D8  vuelca posicion y color de una luz
// OBLIVION_LUCES: 0 = codigo original; 1 = nativo (por defecto); 2 = comprobar (calcula sin escribir, ejecuta el original y compara;
// linea [luces]). Los casos raros van enteros al original y se cuentan.
//
// La referencia al NiLight (luz+256): el original suma 1 a su contador (+4) y acto seguido lo resta (8211C090 -> 82110068), ANTES de
// usar el objeto: es el temporal de un puntero con contador y no protege nada del resto de la funcion. Par sumar/restar sin efecto salvo
// que el contador valga 0 antes (entonces la resta lo destruiria); con contador 0 se va al original. luz+256 ya guarda su referencia.
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "guest.h"

extern "C" PPC_FUNC(__imp__sub_827A52A8);
extern "C" PPC_FUNC(__imp__sub_827A70C0);
extern "C" PPC_FUNC(__imp__sub_827A64D8);
PPC_FUNC(sub_821569E0);   // asignar puntero con contador (soltar el viejo, guardar y sumar el nuevo)
PPC_FUNC(sub_822C5660);   // IsKindOf(objeto r3, tipo r4)
PPC_FUNC(sub_827A64D8);

namespace
{
const int kLuces = [] { const char* e = std::getenv("OBLIVION_LUCES"); return e ? std::atoi(e) : 1; }();

// globales del juego
constexpr uint32_t kEstado = 0x82AFFA70u;    // 8 palabras: 0 sin luz, 1 normal, 2 especial
constexpr uint32_t kTablas = 0x82AFFDC8u;    // filas de 16 bytes: [0] ambiente, [1+i] color, [9+i] posicion especial, [17+i] direccion
constexpr uint32_t kTextura = 0x82AFFFF8u;   // puntero con contador (luces especiales con luz+244)
constexpr uint32_t kUltimo = 0x82AFC5E0u;    // byte: ultima luz especial
constexpr uint32_t kZona0 = kEstado, kZona1 = 0x82B00000u;   // zona que se compara entera en el modo 2
constexpr uint32_t kDefecto = 0x82AFFFFCu;   // vector por defecto de la direccion (se rellena la primera vez)
constexpr uint32_t kVacio = 0x82A65ED0u;     // vector por defecto del color

enum Raro { kIdx, kNula, kSinNi, kRefs0, kPasada, kProp27, kVt, kInit, kRaros };
struct Cuenta { std::atomic<long> v{0}; void operator++(int) { v.store(v.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); } long Get() const { return v.load(std::memory_order_relaxed); } };
Cuenta g_objetos, g_luces, g_nativas, g_especiales, g_textura, g_raro[kRaros], g_comp52, g_comp64, g_palabras, g_mal;

void Informe()
{
    static Cuenta n; n++;
    if (n.Get() & 1023) return;
    static auto t0 = std::chrono::steady_clock::now();
    const auto t = std::chrono::steady_clock::now();
    if (t - t0 < std::chrono::seconds(5)) return;
    t0 = t;
    std::fprintf(stderr, "[luces] total: %ld objetos, %ld luces (%.2f por objeto), %ld nativas (%ld especiales, %ld con textura); al original: indice %ld, luz nula %ld, sin NiLight %ld, contador 0 %ld, pasada %ld, propiedad27 %ld, vt[28] rara %ld, primera vez %ld",
        g_objetos.Get(), g_luces.Get(), g_objetos.Get() ? (double)g_luces.Get() / g_objetos.Get() : 0.0, g_nativas.Get(), g_especiales.Get(), g_textura.Get(),
        g_raro[kIdx].Get(), g_raro[kNula].Get(), g_raro[kSinNi].Get(), g_raro[kRefs0].Get(), g_raro[kPasada].Get(), g_raro[kProp27].Get(), g_raro[kVt].Get(), g_raro[kInit].Get());
    if (kLuces == 2) std::fprintf(stderr, "; comprobadas 52A8 %ld, 64D8 %ld, %ld palabras escritas, %ld DISTINTAS", g_comp52.Get(), g_comp64.Get(), g_palabras.Get(), g_mal.Get());
    std::fprintf(stderr, "\n");
}

// Escrituras: directas (modo 1) o apuntadas para compararlas con las del original (modo 2)
struct Directo
{
    static constexpr bool escribe = true;
    void W32(uint32_t a, uint32_t v) { GStore32(a, v); }
    void B8(uint32_t a, uint8_t v) { GStore8(a, v); }
};
struct Apunta
{
    static constexpr bool escribe = false;
    uint32_t dir[96], val[96]; int n = 0; bool hayByte = false; uint8_t byte = 0;
    void W32(uint32_t a, uint32_t v) { dir[n] = a; val[n] = v; n++; }
    void B8(uint32_t, uint8_t v) { hayByte = true; byte = v; }
};

// compara la zona de las tablas (antes + lo apuntado) con lo que ha dejado el original
struct Foto
{
    uint8_t z[kZona1 - kZona0]; uint8_t ult;
    void Toma() { std::memcpy(z, GPtr(kZona0), sizeof z); ult = GLoad8(kUltimo); }
    void Compara(const char* quien, const Apunta& a)
    {
        for (int i = 0; i < a.n; i++) { const uint32_t v = __builtin_bswap32(a.val[i]); std::memcpy(z + (a.dir[i] - kZona0), &v, 4); }
        g_palabras.v.store(g_palabras.Get() + a.n + (a.hayByte ? 1 : 0), std::memory_order_relaxed);
        for (uint32_t o = 0; o < sizeof z; o += 4)
        {
            const uint32_t o0 = GLoad32(kZona0 + o); uint32_t n0; std::memcpy(&n0, z + o, 4); n0 = __builtin_bswap32(n0);
            if (o0 != n0) { g_mal++; if (g_mal.Get() < 30) std::fprintf(stderr, "[luces] DISTINTO %s en %08X: nativo %08X original %08X\n", quien, kZona0 + o, n0, o0); }
        }
        const uint8_t u = a.hayByte ? a.byte : ult;
        if (GLoad8(kUltimo) != u) { g_mal++; if (g_mal.Get() < 30) std::fprintf(stderr, "[luces] DISTINTO %s byte: nativo %02X original %02X\n", quien, u, GLoad8(kUltimo)); }
    }
};

// ---- 827A52A8 ----
template <class S> void SinLuz(S& s)
{
    for (int i = 0; i < 8; i++) s.W32(kEstado + 4 * i, 0);
    uint32_t c[4], d[4];
    for (int k = 0; k < 4; k++) { d[k] = GLoad32(kDefecto + 4 * k); c[k] = GLoad32(kVacio + 4 * k); }   // constantes: no las pisa el bucle
    for (uint32_t i = 1; i <= 8; i++)
    {
        for (int k = 0; k < 4; k++) s.W32(kTablas + (i + 16) * 16 + 4 * k, d[k]);
        for (int k = 0; k < 4; k++) s.W32(kTablas + i * 16 + 4 * k, c[k]);
    }
}

// ---- 827A64D8 ----
inline double LeeF(uint32_t a) { const uint32_t w = GLoad32(a); float f; std::memcpy(&f, &w, 4); return double(f); }   // lfs
inline uint32_t Palabra(double d) { const float f = float(d); uint32_t w; std::memcpy(&w, &f, 4); return w; }           // stfs
template <class S> inline void Fila(S& s, uint32_t fila, uint32_t x, uint32_t y, uint32_t z, uint32_t w)
{
    const uint32_t a = kTablas + fila * 16;
    s.W32(a, x); s.W32(a + 4, y); s.W32(a + 8, z); s.W32(a + 12, w);
}
inline bool PasadaEspecial()
{
    const uint32_t p = GLoad32(0x82AFC538u) & 0xFFFF;
    return (p >= 208 && p <= 228) || p == 292 || p == 294 || (p >= 300 && p <= 302);
}
// false = caso raro (no se ha tocado nada): al original
bool CasoNormal(uint32_t idx, uint32_t luz)
{
    if (idx >= 8) { g_raro[kIdx]++; return false; }
    if (!luz) { g_raro[kNula]++; return false; }
    const uint32_t ni = GLoad32(luz + 256);
    if (!ni) { g_raro[kSinNi]++; return false; }
    if (!GLoad32(ni + 4)) { g_raro[kRefs0]++; return false; }
    if (PasadaEspecial()) { g_raro[kPasada]++; return false; }   // multiplica ademas por una propiedad de la geometria
    return true;
}
template <class S> void VuelcaLuz(S& s, PPCContext& __restrict ctx, uint8_t* base, uint32_t idx, uint32_t luz)
{
    ctx.fpscr.disableFlushMode();
    const double f28 = ctx.f1.f64;
    const uint32_t ni = GLoad32(luz + 256);
    const uint8_t esp = GLoad8(luz + 252);
    const double f27 = LeeF(0x820B3A04u), f26 = LeeF(0x82083468u);
    if (!esp)
    {   // direccion normalizada (8211FB88)
        const double x = LeeF(ni + 768), y = LeeF(ni + 772), z = LeeF(ni + 776);
        const double yy = double(float(y * y));
        const double xy = double(float(x * x + yy));
        const double l2 = double(float(z * z + xy));
        const double lon = double(float(std::sqrt(l2)));
        const uint64_t q = GLoad64(0x820B3AB8u); double cero; std::memcpy(&cero, &q, 8);
        const double sel = double(float(lon - LeeF(0x820B3E74u)));
        const double inv = double(float(LeeF(0x820B3A04u) / lon));
        const double iy = double(float(inv * y)), ix = double(float(x * inv)), iz = double(float(inv * z));
        const double ny = sel >= 0.0 ? iy : cero, nx = sel >= 0.0 ? ix : cero, nz = sel >= 0.0 ? iz : cero;
        Fila(s, idx + 17, Palabra(double(float(nx))), Palabra(double(float(ny))), Palabra(double(float(nz))), Palabra(f27));
    }
    else
    {   // posicion (luz especial)
        g_especiales++;
        Fila(s, idx + 9, Palabra(LeeF(ni + 400)), Palabra(LeeF(ni + 404)), Palabra(LeeF(ni + 408)), Palabra(f27));
        if (GLoad8(luz + 244))
        {
            g_textura++;
            const uint32_t t = GLoad32(luz + 276), v = t ? GLoad32(t + 32) : 0;   // 82113598
            if constexpr (S::escribe)
            {
                if (GLoad32(kTextura) != v)
                {
                    const uint32_t r1 = ctx.r1.u32;
                    ctx.r1.u32 = r1 - 352; ctx.r3.u64 = kTextura; ctx.r4.u64 = v;
                    sub_821569E0(ctx, base);
                    ctx.r1.u32 = r1;
                    ctx.fpscr.disableFlushMode();
                }
            }
            else s.W32(kTextura, v);
        }
    }
    const uint32_t marca = 0x82A678C0u;
    // ambiente (solo luz normal y, si el interruptor esta puesto, solo si el NiLight es de ese tipo)
    if (!esp)
    {
        bool pone = true;
        if (GLoad8(0x82AFC55Au))
        {
            const uint32_t r1 = ctx.r1.u32;
            ctx.r1.u32 = r1 - 352; ctx.r3.u64 = ni; ctx.r4.u64 = 0x82A980CCu;
            sub_822C5660(ctx, base);
            ctx.r1.u32 = r1;
            pone = (ctx.r3.u32 & 0xFF) != 0;
            ctx.fpscr.disableFlushMode();
        }
        if (pone)
        {
            double f0 = LeeF(ni + 640);
            if (!GLoad8(marca) && f0 > f27) f0 = f27;
            const double r = LeeF(ni + 644), g = LeeF(ni + 648), b = LeeF(ni + 652);
            const double hdr = LeeF(0x82B0061Cu);
            double f11 = double(float(r * f0));
            double f12 = double(float(g * f0));
            f0 = double(float(b * f0));
            if (hdr > f26)
            {
                const double f5 = double(float(f11 + f27));
                const double k1 = LeeF(0x820B3DD4u), k2 = LeeF(0x820B4234u);
                const double f4 = double(float(f12 * k2));
                const double f3 = double(float(f5 * k1 + f4));
                double f10 = double(float(f3 + f0));
                if (f10 > f26 || std::isunordered(f10, f26))
                {
                    if (hdr < f10) f10 = f27;
                    else f10 = double(float(hdr / f10));
                    const double k3 = LeeF(0x820B3A80u);
                    const double f2 = double(float(f11 + k3)), f1 = double(float(f12 + k3));
                    f0 = double(float(f0 + k3));
                    f11 = double(float(double(float(f2 * f10))));
                    f12 = double(float(double(float(f1 * f10))));
                    f0 = double(float(double(float(f0 * f10))));
                }
                else f11 = f12 = f0 = double(float(hdr));
            }
            Fila(s, 0, Palabra(double(float(f11 * f28))), Palabra(double(float(f12 * f28))), Palabra(double(float(f0 * f28))), Palabra(f27));
        }
    }
    // color difuso
    const uint8_t m = GLoad8(marca);
    double dim = LeeF(ni + 640);
    if (!m && dim > f27) dim = f27;
    const double f0 = LeeF(luz + 212);
    const double cr = double(float(LeeF(ni + 656) * dim)), cg = double(float(LeeF(ni + 660) * dim)), cb = double(float(LeeF(ni + 664) * dim));
    double f31 = double(float(f0 * double(float(cr * f28))));
    double f30 = double(float(f0 * double(float(double(float(cg)) * f28))));
    double f29 = double(float(f0 * double(float(double(float(cb)) * f28))));
    if (esp)
    {
        if (f28 < f27) { f31 = LeeF(0x82A96658u); f30 = LeeF(0x82A9665Cu); f29 = LeeF(0x82A96660u); }
    }
    else if (m && !GLoad8(0x82AFC716u))
    {
        const double k = LeeF(0x82AFC5ECu);
        f31 = double(float(f31 * k)); f30 = double(float(f30 * k)); f29 = double(float(f29 * k));
    }
    Fila(s, idx + 1, Palabra(f31), Palabra(f30), Palabra(f29), Palabra(LeeF(luz + 216)));
    if (esp) Fila(s, idx + 17, Palabra(LeeF(ni + 668)), Palabra(f26), Palabra(f26), Palabra(f27));
    s.B8(kUltimo, esp);
    s.W32(kEstado + 4 * idx, esp ? 2 : 1);
}

// r3 = indice, r4 = luz, f1
void Luz(PPCContext& __restrict ctx, uint8_t* base)
{
    const uint32_t idx = ctx.r3.u32, luz = ctx.r4.u32;
    if (!CasoNormal(idx, luz)) { __imp__sub_827A64D8(ctx, base); return; }
    g_nativas++;
    if (kLuces != 2)
    {
        Directo s; VuelcaLuz(s, ctx, base, idx, luz);
        ctx.r3.u64 = idx << 2;
        return;
    }
    const uint32_t ni = GLoad32(luz + 256), refs = GLoad32(ni + 4);
    const PPCContext c = ctx;
    Foto f; f.Toma();
    Apunta a; VuelcaLuz(a, ctx, base, idx, luz);
    ctx = c;
    __imp__sub_827A64D8(ctx, base);
    g_comp64++;
    f.Compara("827A64D8", a);
    if (GLoad32(ni + 4) != refs) { g_mal++; if (g_mal.Get() < 30) std::fprintf(stderr, "[luces] DISTINTO contador del NiLight %08X: %u -> %u\n", ni, refs, GLoad32(ni + 4)); }
    if (ctx.r3.u32 != (idx << 2)) { g_mal++; if (g_mal.Get() < 30) std::fprintf(stderr, "[luces] DISTINTO r3: nativo %08X original %08X\n", idx << 2, ctx.r3.u32); }
}
}

// (con NOX_FASES los sub_ de 52A8 y 70C0 los define fases.cpp, que mide y llama a estos LucImp_)
extern "C" PPC_FUNC(LucImp_827A52A8)
{
    if (!kLuces) { __imp__sub_827A52A8(ctx, base); return; }
    g_objetos++; Informe();
    if (!(GLoad32(0x82B0000Cu) & 1)) { g_raro[kInit]++; __imp__sub_827A52A8(ctx, base); return; }
    if (kLuces != 2) { Directo s; SinLuz(s); ctx.r3.u64 = kVacio; return; }
    Foto f; f.Toma();
    Apunta a; SinLuz(a);
    __imp__sub_827A52A8(ctx, base);
    g_comp52++;
    f.Compara("827A52A8", a);
    if (ctx.r3.u32 != kVacio) { g_mal++; if (g_mal.Get() < 30) std::fprintf(stderr, "[luces] DISTINTO r3 de 52A8: %08X\n", ctx.r3.u32); }
}

extern "C" PPC_FUNC(LucImp_827A70C0)
{
    if (!kLuces) { __imp__sub_827A70C0(ctx, base); return; }
    g_luces++; Informe();
    // el tipo de la propiedad (vt[28]) se lee de su codigo, "li r3,N; blr", como en GetProperty (29GR)
    const uint32_t p = GLoad32(GLoad32(GLoad32(0x82AFC554u)) + 528), fn = GLoad32(GLoad32(p) + 28);
    uint32_t i0 = 0, i1 = 0;
    if (fn >= 0x82110000u && fn < 0x82B60000u - 8 && !(fn & 3)) { i0 = GLoad32(fn); i1 = GLoad32(fn + 4); }
    if ((i0 >> 16) != 0x3860 || i1 != 0x4E800020u) { g_raro[kVt]++; __imp__sub_827A70C0(ctx, base); return; }
    const int32_t tipo = (int16_t)(uint16_t)i0;
    if (tipo == 27) { g_raro[kProp27]++; __imp__sub_827A70C0(ctx, base); return; }
    if (kLuces == 2)
    {
        const PPCContext c = ctx;
        ctx.r3.u64 = p; PPC_CALL_INDIRECT_FUNC(fn);
        if (ctx.r3.s32 != tipo) { g_mal++; if (g_mal.Get() < 30) std::fprintf(stderr, "[luces] DISTINTO tipo de propiedad: %d / %d\n", tipo, ctx.r3.s32); }
        ctx = c;
    }
    Luz(ctx, base);
}

PPC_FUNC(sub_827A64D8)
{
    if (!kLuces) { __imp__sub_827A64D8(ctx, base); return; }
    Luz(ctx, base);
}

#ifndef NOX_FASES
PPC_FUNC(sub_827A52A8) { LucImp_827A52A8(ctx, base); }
PPC_FUNC(sub_827A70C0) { LucImp_827A70C0(ctx, base); }
#endif
