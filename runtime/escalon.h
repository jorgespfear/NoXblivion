// 30FC: interfaz del escalonado para los enganches que ya existian
#pragma once
#include <atomic>
extern std::atomic<bool> g_escSolapando;   // esperas activas: el pintor pinta mientras el juego calcula
int EscMotivo(const char* nombre);
void EscTocaLento(int motivo);             // si soy el hilo del juego: esperar a que el pintor acabe
void EscSuelta(uint8_t* base);             // entrada en sub_82782B10
// 30FF: proteccion dirigida. true = no llamar ahora (queda en la cola hasta que el pintor este libre)
bool EscDestruye(PPCContext& ctx, uint8_t* base, PPCFunc* f);   // borrador escalar (r3 = this, r4 & 1 = liberar)
bool EscAplaza(PPCContext& ctx, PPCFunc* f);                    // llamada sin resultado
// 30GC: con el pintor pintando, el juego no puede dejar datos a medias
bool EscProtege();                                              // hilo del juego, fuera del pintado y con el pintor en marcha
bool EscAplazaArbol(uint32_t nodo, void (*f)(PPCContext&, uint8_t*), uint64_t f1);   // f(nodo, f1 en r4:r5) al cambio de fotograma; el nodo, retenido
extern const int g_escArboles;                                  // OBLIVION_ESCALON_ARBOLES: 0 como antes, 1 normal, 2 comprobar las esferas
void EscVacia(PPCContext& ctx, uint8_t* base);                  // esperar al pintor y vaciar la cola
// 30FF parte D: apagado (ESCALON=0) los ganchos son una carga y un salto
extern bool g_escActivo;                    // ESCALON=2 (se fija antes de crear el pintor)
void EscTocaFrio(std::atomic<int>& motivo, const char* nombre) __attribute__((noinline, cold));
// 30GG: luces por turnos (luces_turno.cpp)
extern __thread unsigned t_luzDentro;       // dentro de 82786A08
struct LuzTurnoDentro { LuzTurnoDentro() { t_luzDentro++; } ~LuzTurnoDentro() { t_luzDentro--; } };
bool LuzTurnoSalta(PPCContext& ctx, uint8_t* base);
void LuzTurnoHaz(PPCContext& ctx, uint8_t* base);   // __imp__sub_82785410 y apuntar
void LuzTurnoVaciada(uint32_t luz);
// 30FJ: el valor de luz guardado por personaje (escalon_luz.cpp)
bool EscHiloJuego();                        // hilo del juego, fuera del pintado
bool EscPintorPinta();                      // ademas, con el pintor pintando y las esperas activas
void EscLuzFot(PPCContext& ctx, uint8_t* base);
void EscLuzVacia();
#define ESC_TOCA(nombre) do { if (__builtin_expect(g_escSolapando.load(std::memory_order_relaxed), 0)) { static std::atomic<int> m_{-1}; EscTocaFrio(m_, nombre); } } while (0)
// 30FR: zonas de datos privados (cargar animaciones = 1, buscar caminos = 2, copiar la secuencia = 4). Dentro, las piezas de tools/escalon_zonas.txt no
// esperan al pintor; todo lo demas espera igual. OBLIVION_ESCALON_ZONAS=0 lo apaga
extern int g_escLuzPend;                    // 30FS: ver EscLuzOrden
void EscLuzOrden(PPCContext& ctx, uint8_t* base, std::atomic<int>& motivo, const char* nombre);
bool EscAplazaLuz(PPCContext& ctx, void (*f)(PPCContext&, uint8_t*));   // 30FR: 82785410, al cambio de fotograma
extern __thread unsigned t_escZona;
extern const bool g_escZonas;
struct EscZona { const unsigned antes; EscZona(unsigned m, unsigned dentro) : antes(t_escZona) { if (g_escZonas && (antes & dentro) == dentro) t_escZona = antes | m; } ~EscZona() { t_escZona = antes; } };
#define ESC_TOCA_Z(nombre, m) do { if (__builtin_expect(g_escSolapando.load(std::memory_order_relaxed), 0) && !(t_escZona & (m))) { static std::atomic<int> m_{-1}; EscTocaFrio(m_, nombre); } } while (0)
