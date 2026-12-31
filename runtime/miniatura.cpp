// 30GT: la captura de la miniatura al guardar (sub_8211ED00, TakeSaveGameScreenShot; la llama solo la escritura de la cabecera de la
// partida, sub_82187020, asi que vale para guardar normal, rapido y automatico). Dibuja la escena reducida, hace el resolve y la lee con
// la CPU antes de volver. Mientras esta en curso, ResolveRT vuelca a memoria los resolves que la GPU no ha leido (regla 24CL).
#include <atomic>
#include <cstdio>
#include "guest.h"

std::atomic<int> g_miniCaptura{0};       // > 0: captura en curso (lo mira el hilo de la GPU)
std::atomic<long> g_miniVolcados{0};     // volcados de 256x256 formato 6 hechos dentro de una captura
static thread_local bool t_mini = false;

extern "C" PPC_FUNC(__imp__sub_8211ED00);
PPC_FUNC(sub_8211ED00)
{
    g_miniCaptura.fetch_add(1); t_mini = true;
    __imp__sub_8211ED00(ctx, base);
    t_mini = false; g_miniCaptura.fetch_sub(1);
}
// XGUntileSurface: dentro de la captura es la lectura de la miniatura; antes tiene que haberse volcado (el juego ha esperado a la GPU).
extern "C" PPC_FUNC(__imp__sub_828EB828);
PPC_FUNC(sub_828EB828)
{
    if (__builtin_expect(t_mini, 0))
    {
        static long antes = 0; const long n = g_miniVolcados.load();
        std::fprintf(stderr, "[mini] el juego lee la miniatura: %ld volcados en la captura%s\n", n - antes, n == antes ? " (NINGUNO: saldra negra)" : "");
        antes = n;
    }
    __imp__sub_828EB828(ctx, base);
}
