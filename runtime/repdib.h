// 30EY "repetir dibujos iguales": repetir dibujos en el hilo de la GPU sin pasar por el motor ni la D3D. Ver repdib.cpp.
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
constexpr uint32_t kRepReg = 0x7F03;   // registro de la GPU que no existe: orden n+1 del anillo propio (0 = fin de la orden)
extern bool g_repActivo;              // OBLIVION_REPDIB distinto de 0
extern bool g_repSucio;               // hay registros de una ficha puestos: devolverlos antes de cualquier otro paquete
extern bool g_repMira;                // se esta capturando: DrawVS cuenta lo que hace y tras el dibujo se llama a RepdibDibujo
struct RepDibujo { std::vector<uint32_t>* vs; std::vector<uint32_t>* ps; uint32_t hv, hp, prim, nidx, idx, endian; bool autoIdx, idx32; };
void RepdibInicia();   // al arrancar: reserva la memoria (solo activado) y lo dice en el registro
// hilo de la GPU
RepDibujo* RepdibOrden(uint32_t v, uint32_t* regs);   // no nulo: hay que repetir ese dibujo
void RepdibPon(uint32_t* regs); void RepdibRestaura(uint32_t* regs);
void RepdibDibujo(const uint32_t* regs, const std::vector<uint32_t>* shader, const uint32_t* hash, uint32_t prim, uint32_t nidx, bool autoIdx, uint32_t idx, bool idx32, uint32_t endian);
void RepdibResuelve(const uint32_t* regs);   // copia (resolve) a una textura
void RepdibMascaraPS(const void* prog, const std::string& src);
const uint64_t* RepdibMascara(const void* prog, const uint64_t* porDefecto);
void RepdibVS(uint32_t vs, uint32_t ps, const std::string& srcVs, const uint64_t* psMask, uint32_t texUsadas, const uint32_t* vbK, int nVb);
uint32_t RepdibCam();   // tapados.cpp
