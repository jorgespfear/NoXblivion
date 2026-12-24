#pragma once
// 30DI: ritmo de la precompilacion de shaders del paquete del juego (PreFeedTick). Al estrenar version el hilo de los shaders se comia
// el 70 % de un nucleo mientras se jugaba (15-25 % menos de fotogramas durante minutos). Aparte para probarlo en el PC
// 

// enCola: encargos de precompilacion sin terminar; msUltimo: lo que tardo la ultima compilacion real (0 = ninguna aun);
// msDesdeFin: tiempo desde que termino; pct: parte del tiempo que se puede compilar mientras se juega (OBLIVION_SHPRE_JUEGO).
inline bool RitmoPuedeEncargar(bool jugando, int enCola, double msUltimo, double msDesdeFin, int pct)
{
    if (!jugando || pct >= 100) return enCola < 2;   // menus y cargas: como antes
    if (pct <= 0 || enCola != 0) return false;
    return msUltimo <= 0 || msDesdeFin >= msUltimo * (100 - pct) / pct;   // asi compila como mucho el pct % del tiempo
}

// "jugando" = 30 fotogramas seguidos con dibujos >= umbral; deja de serlo tras 30 seguidos por debajo.
struct RitmoJugando
{
    bool jugando = false; int seguidos = 0;   // seguidos: fotogramas que contradicen el estado actual
    bool Paso(long dibujos, long umbral)   // una vez por fotograma; devuelve true si cambia el estado
    {
        if ((dibujos >= umbral) == jugando) { seguidos = 0; return false; }
        if (++seguidos < 30) return false;
        jugando = !jugando; seguidos = 0; return true;
    }
};
