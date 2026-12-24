// 30DN: sub_822130A8 = TESObjectCELL::RunAnimations. Una vez por fotograma y por cada zona cargada (25 en el campo) recorre TODAS sus
// referencias (piedras, arboles, sillas...) y llama a UpdateAnimation (vtable +352 = sub_8221EC88). Si la referencia no es personaje ni luz,
// el primer hijo de su 3D no tiene controladores y no lleva Animation, esa llamada no hace nada, pero cuesta 5-6 fallos de cache: 2,5 ms por
// fotograma en el campo (partida 39) y 0,9 en la ciudad. Aqui se apuntan esas referencias "quietas" y se saltan sin tocar su memoria; cada
// una se vuelve a mirar cada 8 fotogramas (repartidas), por si se le carga un 3D animado. La lista de la zona se lee siempre del juego, asi
// que nunca se toca una referencia borrada. Puertas, antorchas, banderas y demas (con controlador) se llaman siempre, como en el original.
// OBLIVION_SINANIM: 0 original, 1 normal, 2 comprobar (mira las que saltaria y cuenta las que ya no eran quietas). OBLIVION_SINANIM_LOG=1.
#include "guest.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
extern "C" PPC_FUNC(__imp__sub_822130A8);
extern "C" int NoxMitadAnim(uint32_t actor, uint8_t* base);
extern "C" void NoxMitadDespues(uint8_t* base);
PPC_EXTERN_FUNC(sub_82204AD0);
PPC_EXTERN_FUNC(sub_82204B80);
namespace
{
const int kModo = [] { const char* e = std::getenv("OBLIVION_SINANIM"); return e ? std::atoi(e) : 1; }();
const bool kLog = kModo == 2 || std::getenv("OBLIVION_SINANIM_LOG");
constexpr uint32_t kN = 32768, kAnim = 0x8221EC88u;
uint32_t g_q[kN];                                            // referencia quieta apuntada en cada hueco (si chocan dos, una no se salta)
struct Zona { uint32_t zona = 0, n = 0; }; Zona g_z[256];    // veces que se ha recorrido cada zona
long g_c[4]; uint32_t g_vueltas = 0;                         // referencias, saltadas, llamadas, (modo 2) ya no eran quietas
inline uint32_t Hueco(uint32_t r) { return (r >> 2) * 2654435761u >> 17; }
inline void Virtual(PPCContext& ctx, uint8_t* base, uint32_t obj, uint32_t desp)
{
    ctx.r3.u64 = obj; const uint32_t f = PPC_LOAD_U32(PPC_LOAD_U32(obj) + desp); PPC_CALL_INDIRECT_FUNC(f);
}
// con esto, sub_8221EC88 no hace nada (mismas comprobaciones que ella)
bool Quieta(PPCContext& ctx, uint8_t* base, uint32_t ref)
{
    if (PPC_LOAD_U32(PPC_LOAD_U32(ref) + 352) != kAnim) return false;
    const uint32_t b = PPC_LOAD_U32(ref + 28); if (!b) return false;
    const uint8_t t = PPC_LOAD_U8(b + 4); if (t == 26 || t == 35 || t == 36) return false;   // luz, PNJ, criatura
    Virtual(ctx, base, ref, 340); const uint32_t d3 = ctx.r3.u32;                            // Get3D
    if (d3 && PPC_LOAD_U16(d3 + 522)) { const uint32_t h = PPC_LOAD_U32(PPC_LOAD_U32(d3 + 516)); if (h && PPC_LOAD_U32(h + 12)) return false; }
    Virtual(ctx, base, ref, 356); return ctx.r3.u32 == 0;                                    // GetAnimation
}
}
extern "C" PPC_FUNC(QuiImp_822130A8)
{
    if (!kModo) { __imp__sub_822130A8(ctx, base); return; }
    const PPCContext antes = ctx; const uint32_t zona = ctx.r3.u32;
    ctx.r1.u32 -= 112; PPC_STORE_U32(ctx.r1.u32, antes.r1.u32);
    const uint64_t pila = ctx.r1.u64;
    sub_82204AD0(ctx, base);            // LockEnter
    if (PPC_LOAD_U8(zona + 38) == 6)
    {
        Zona& z = g_z[(zona >> 4) * 2654435761u >> 24]; if (z.zona != zona) z = {zona, 0};
        const uint32_t vez = z.n++;
        for (uint32_t p = zona + 72; p; )
        {
            const uint32_t ref = PPC_LOAD_U32(p); p = PPC_LOAD_U32(p + 4);
            if (!ref) continue;
            g_c[0]++;
            uint32_t& q = g_q[Hueco(ref)];
            const bool toca = (((ref >> 5) + vez) & 7) == 0;
            if (q == ref && !toca)
            {
                g_c[1]++;
                if (kModo != 2) continue;
                if (Quieta(ctx, base, ref)) continue;
                g_c[3]++; q = 0;
            }
            g_c[2]++;
            Virtual(ctx, base, ref, 400);                    // IsActor
            if (ctx.r3.u32 & 0xFF)
            {
                if (!PPC_LOAD_U8(ref + 120) || NoxMitadAnim(ref, base) < 0) continue;
                Virtual(ctx, base, ref, 352); NoxMitadDespues(base); continue;
            }
            Virtual(ctx, base, ref, 352); NoxMitadDespues(base);
            if (Quieta(ctx, base, ref)) q = ref; else if (q == ref) q = 0;
        }
    }
    ctx.r1.u64 = pila; ctx.r3.u64 = zona; sub_82204B80(ctx, base);   // LockLeave
    ctx.r1 = antes.r1;
    if (kLog && ++g_vueltas % 5000 == 0)
    {
        std::fprintf(stderr, "[sinanim] por zona y fotograma: %.1f referencias, %.1f saltadas, %.1f llamadas; ya no eran quietas (total) %ld\n", g_c[0] / 5000.0, g_c[1] / 5000.0, g_c[2] / 5000.0, g_c[3]);
        g_c[0] = g_c[1] = g_c[2] = 0;
    }
}
// 30DP: sub_8220B1D0 = TESObjectCELL::RunScripts (r4: tambien sin 3D, r5: sin personajes). Otra vez todas las referencias de cada zona, para
// ejecutar el guion de las que lo tienen (sub_8221DD28): 0,67 ms en la ciudad y 1,05 en el campo. Se apuntan las que no tienen guion propio
// (dato extra 18) ni son contenedor o personaje (23, 35, 36: pueden llevar objetos con guion) y se saltan; se vuelven a mirar cada 8 fotogramas.
// Como en el original, si un guion cambia la zona (devuelve cierto) se deja de recorrer. OBLIVION_SINGUION: 0 original, 1 normal, 2 comprobar.
extern "C" PPC_FUNC(__imp__sub_8220B1D0);
PPC_EXTERN_FUNC(sub_8221DD28);
PPC_EXTERN_FUNC(sub_821340E8);
namespace
{
const int kModoG = [] { const char* e = std::getenv("OBLIVION_SINGUION"); return e ? std::atoi(e) : 1; }();
const bool kLogG = kModoG == 2 || std::getenv("OBLIVION_SINANIM_LOG");
uint32_t g_qg[kN]; Zona g_zg[256]; long g_cg[4]; uint32_t g_vueltasG = 0;
bool SinGuion(PPCContext& ctx, uint8_t* base, uint32_t ref)
{
    Virtual(ctx, base, ref, 368); const uint32_t b = ctx.r3.u32; if (!b) return false;
    const uint8_t t = PPC_LOAD_U8(b + 4); if (t == 23 || t == 35 || t == 36) return false;
    ctx.r3.u64 = ref + 68; ctx.r4.u64 = 18; sub_821340E8(ctx, base); return ctx.r3.u32 == 0;
}
}
extern "C" PPC_FUNC(QuiImp_8220B1D0)
{
    if (!kModoG || (ctx.r4.u32 & 0xFF)) { __imp__sub_8220B1D0(ctx, base); return; }
    const PPCContext antes = ctx; const uint32_t zona = ctx.r3.u32; const bool sinPers = ctx.r5.u32 & 0xFF;
    ctx.r1.u32 -= 144; PPC_STORE_U32(ctx.r1.u32, antes.r1.u32); const uint64_t pila = ctx.r1.u64; bool cambio = false;
    sub_82204AD0(ctx, base);
    Zona& z = g_zg[(zona >> 4) * 2654435761u >> 24]; if (z.zona != zona) z = {zona, 0};
    const uint32_t vez = z.n++;
    for (uint32_t p = zona + 72; p; )
    {
        const uint32_t ref = PPC_LOAD_U32(p); p = PPC_LOAD_U32(p + 4);
        if (!ref) continue;
        g_cg[0]++;
        uint32_t& q = g_qg[Hueco(ref)];
        if (q == ref && (((ref >> 5) + vez) & 7))
        {
            g_cg[1]++;
            if (kModoG != 2) continue;
            if (SinGuion(ctx, base, ref)) continue;
            g_cg[3]++; q = 0;
        }
        if (SinGuion(ctx, base, ref)) { q = ref; continue; }     // sin guion: 8221DD28 no hace nada
        if (q == ref) q = 0;
        Virtual(ctx, base, ref, 340);                            // Get3D: sin 3D solo si esta desactivada (0x800)
        if (!ctx.r3.u32 && !(PPC_LOAD_U32(ref + 8) & 0x800)) continue;
        Virtual(ctx, base, ref, 400); if ((ctx.r3.u32 & 0xFF) && sinPers) continue;
        g_cg[2]++;
        ctx.r3.u64 = ref; sub_8221DD28(ctx, base);
        if (ctx.r3.u32 & 0xFF) { cambio = true; break; }
    }
    ctx.r1.u64 = pila; ctx.r3.u64 = zona; sub_82204B80(ctx, base);
    ctx.r1 = antes.r1; ctx.r3.u64 = cambio ? 1 : 0;
    if (kLogG && ++g_vueltasG % 5000 == 0)
    {
        std::fprintf(stderr, "[singuion] por zona y fotograma: %.1f referencias, %.1f saltadas, %.2f con guion; ya no estaban sin guion (total) %ld\n", g_cg[0] / 5000.0, g_cg[1] / 5000.0, g_cg[2] / 5000.0, g_cg[3]);
        g_cg[0] = g_cg[1] = g_cg[2] = 0;
    }
}
#ifndef NOX_FASES
#define NOX_AB_CRONO
PPC_FUNC(sub_822130A8) { NOX_AB_CRONO QuiImp_822130A8(ctx, base); }
PPC_FUNC(sub_8220B1D0) { QuiImp_8220B1D0(ctx, base); }
#endif
