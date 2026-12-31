// 30EK: pedir por adelantado. El perfil por instrucciones (work/herr/calor_g.py, LI en la calle de la 44) dice que ~4 ms del fotograma del hilo del
// juego son unas 60 lecturas que esperan a la memoria: objetos repartidos por toda la memoria a los que se llega siguiendo punteros. Se piden antes, varias
// a la vez, y mientras se sigue trabajando. No se cambia ninguna cuenta. OBLIVION_PIDE=0 lo quita. Sitios:
//  - lista de dibujos de una pasada (sub_82780E10, desde tapados.cpp): malla -> propiedades (sub_82594C70) y datos -> buferes (sub_8282ADA8);
//  - hijos de los nodos: dibujar (nodos.cpp), actualizar (sub_8259F148, debug_hooks.cpp) y sombras (caras_sombras.cpp);
//  - texturas de una pasada (sub_82760160, debug_hooks.cpp); huesos que mueve un controlador (sub_821A9AF0) y personajes cercanos (sub_8242F918), aqui.
#include "pide.h"
#include "adelanta.h"
#include <cstdlib>
bool g_pideOn = true;
extern const bool kPide = [] { const char* e = std::getenv("OBLIVION_PIDE"); return !e || std::atoi(e) != 0; }();
void PideLote(const uint8_t* base, uint32_t nodo)
{
    if (!PideHay()) return;
    enum { N = 64 };
    while (nodo)
    {
        uint32_t a[N], b[N], c[N]; int n = 0;
        for (; nodo && n < N; nodo = PPC_LOAD_U32(nodo)) if (const uint32_t p = PPC_LOAD_U32(nodo + 8)) { a[n++] = p; Pide(p); }
        int m = 0;
        for (int i = 0; i < n; i++) if (const uint32_t g = PPC_LOAD_U32(a[i])) { b[m++] = g; TapAdelanta(g); Adel(g + 264); Pide(g + 420); Pide(g + 520); Pide2(g); Pide2(g + 352); }
        for (int i = 0; i < m; i++)
        {
            const uint32_t l = PPC_LOAD_U32(b[i] + 420), d = PPC_LOAD_U32(b[i] + 520), s = PPC_LOAD_U32(b[i] + 528);
            a[i] = l; b[i] = d; if (l) Pide(l); if (d) { Pide(d + 56); Pide2(d); } if (s) Pide2(s);
        }
        for (int i = 0; i < m; i++)
        {
            const uint32_t l = a[i], x = b[i] ? PPC_LOAD_U32(b[i] + 56) : 0;
            a[i] = l ? PPC_LOAD_U32(l) : 0; c[i] = l ? PPC_LOAD_U32(l + 8) : 0; b[i] = x;
            if (a[i]) Pide(a[i]); if (c[i]) Pide2(c[i]); if (x) { Pide(x + 28); if (((x + 28) ^ (x + 76)) & ~63u) Pide2(x + 76); }
        }
        for (int i = 0; i < m; i++)
        {
            if (a[i]) if (const uint32_t o = PPC_LOAD_U32(a[i] + 8)) Pide2(o);
            b[i] = b[i] && PPC_LOAD_U32(b[i] + 28) ? PPC_LOAD_U32(b[i] + 36) : 0; if (b[i]) Pide(b[i]);
        }
        for (int i = 0; i < m; i++) if (b[i]) if (const uint32_t s = PPC_LOAD_U32(b[i])) Pide2(s + 8);
    }
}
extern "C" PPC_FUNC(__imp__sub_821A9AF0);
PPC_FUNC(sub_821A9AF0)   // NiMultiTargetTransformController::Update(control r3, tiempo f1): objetos que mueve (+64 punteros, +68 cuantos)
{
    if (PideHay())
        if (const uint32_t t = PPC_LOAD_U32(ctx.r3.u32 + 64))
            for (uint32_t i = 0, n = PPC_LOAD_U16(ctx.r3.u32 + 68); i < n && i < 256; i++)
                if (const uint32_t o = PPC_LOAD_U32(t + 4 * i)) { Pide2(o); Pide2(o + 256); Pide2(o + 320); }
    __imp__sub_821A9AF0(ctx, base);
}
extern "C" PPC_FUNC(__imp__sub_8242F918);
PPC_FUNC(sub_8242F918)   // recorre la lista de personajes (r3+24: {personaje, siguiente})
{
    if (PideHay())
    {
        uint32_t r[256]; int n = 0;
        for (uint32_t l = ctx.r3.u32 + 24; l && n < 256; l = PPC_LOAD_U32(l + 4)) if (const uint32_t o = PPC_LOAD_U32(l)) { r[n++] = o; Pide2(o); Pide2(o + 64); }
        for (int i = 0; i < n; i++) if (const uint32_t p = PPC_LOAD_U32(r[i] + 88)) Pide2(p);
    }
    __imp__sub_8242F918(ctx, base);
}
