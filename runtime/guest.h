// Memoria del invitado y utilidades comunes de la capa del sistema Xbox.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "ppc_recomp_shared.h"

// Puntero al inicio de los 4 GB virtuales del invitado (mismo valor que el parámetro `base`).
extern uint8_t* g_base;

// ---- Mapa de memoria del invitado ------------------------------------------------------------
constexpr uint32_t kXexHeaderAddr = 0x80000000;  // copia de la cabecera del XEX (RtlImageXexHeaderField)
constexpr uint32_t kKernelHeapBase = 0x80100000; // objetos del kernel (variables, estructuras)
constexpr uint32_t kKernelHeapSize = 0x00F00000;
constexpr uint32_t kVirtualBase = 0x40000000;    // NtAllocateVirtualMemory (usuario)
constexpr uint32_t kVirtualEnd = 0x7F000000;     // 23AR: antes 0x60000000; el juego tantea huecos de 16 MB y lo llenaba (videos grandes sin memoria)
constexpr uint32_t kTlsBase = 0x60000000;        // r13 del hilo principal (provisional)
constexpr uint32_t kTlsSize = 0x00010000;
constexpr uint32_t kStackBase = 0x70000000;
constexpr uint32_t kStackSize = 0x00100000;

// Tamaño de pila del anfitrión para los hilos del juego (principal = hilo de arranque). En PC 256/64 MB (memoria virtual,
// solo se gasta lo que se toca); en la Switch la pila se reserva entera en RAM. OBLIVION_PILA_MB / OBLIVION_PILA_PRINCIPAL_MB.
inline size_t HostStackSize(bool principal)
{
    const char* e = std::getenv(principal ? "OBLIVION_PILA_PRINCIPAL_MB" : "OBLIVION_PILA_MB");
#ifdef __SWITCH__
    size_t def = principal ? 8 : 4;   // medido en PC: con 1 MB ya carga una partida y se juega
#else
    size_t def = principal ? 256 : 64;
#endif
    return (e ? (size_t)std::atoi(e) : def) << 20;
}

// Reserva memoria virtual del usuario (rango 0x40000000-0x7F000000), ya confirmada. Devuelve 0 si no hay.
uint32_t GuestVirtualAlloc(uint32_t size, uint32_t align = 0x10000);

// Hace utilizable (lectura/escritura) un rango del espacio reservado.
void GuestMapPhysicalAliases();
extern uint8_t* const g_committedBits;   // 30CB: en linea (se consulta miles de veces por fotograma)
inline bool GuestIsCommitted(uint32_t addr) { const uint32_t pg = addr >> 12; return (g_committedBits[pg >> 3] >> (pg & 7)) & 1; }
void GuestDumpStack(const char* tag, PPCContext& ctx);  // diagnóstico: retornos de la pila del hilo actual
void GuestCommit(uint64_t guestAddr, uint64_t size);

// ---- Acceso big-endian al invitado -----------------------------------------------------------
// En la Switch los alias 0xC0../0xE0.. de la memoria fisica se llevan a 0xA0.. (PPC_FOLD, switch_compat.h): asi da igual que
// existan las tres vistas (consola, memoria compartida) o solo una (emulador Eden).
#ifdef __SWITCH__
#define GFOLD(a) PPC_FOLD_REAL(a)
#else
#define GFOLD(a) (a)
#endif
inline uint8_t  GLoad8(uint32_t a)  { return *(uint8_t*)(g_base + GFOLD(a)); }
inline uint16_t GLoad16(uint32_t a) { return __builtin_bswap16(*(uint16_t*)(g_base + GFOLD(a))); }
inline uint32_t GLoad32(uint32_t a) { return __builtin_bswap32(*(uint32_t*)(g_base + GFOLD(a))); }
inline void GStore8(uint32_t a, uint8_t v)   { *(uint8_t*)(g_base + GFOLD(a)) = v; }
inline void GStore16(uint32_t a, uint16_t v) { *(uint16_t*)(g_base + GFOLD(a)) = __builtin_bswap16(v); }
inline void GStore32(uint32_t a, uint32_t v) { *(uint32_t*)(g_base + GFOLD(a)) = __builtin_bswap32(v); }


inline uint64_t GLoad64(uint32_t a) { return __builtin_bswap64(*(uint64_t*)(g_base + GFOLD(a))); }
inline void GStore64(uint32_t a, uint64_t v) { *(uint64_t*)(g_base + GFOLD(a)) = __builtin_bswap64(v); }
inline char* GPtr(uint32_t a) { return (char*)(g_base + GFOLD(a)); }

// NTSTATUS usados con frecuencia.
constexpr uint32_t STATUS_SUCCESS = 0x00000000;
constexpr uint32_t STATUS_TIMEOUT = 0x00000102;
constexpr uint32_t STATUS_PENDING = 0x00000103;
constexpr uint32_t STATUS_UNSUCCESSFUL = 0xC0000001;
constexpr uint32_t STATUS_INVALID_PARAMETER = 0xC000000D;
constexpr uint32_t STATUS_INVALID_DEVICE_REQUEST = 0xC0000010;
constexpr uint32_t STATUS_NO_SUCH_FILE = 0xC000000F;
constexpr uint32_t STATUS_NO_MORE_FILES = 0x80000006;
constexpr uint32_t STATUS_OBJECT_NAME_NOT_FOUND = 0xC0000034;
constexpr uint32_t STATUS_OBJECT_PATH_NOT_FOUND = 0xC000003A;
constexpr uint32_t STATUS_NO_MEMORY = 0xC0000017;
constexpr uint32_t STATUS_NOT_IMPLEMENTED = 0xC0000002;
constexpr uint32_t STATUS_END_OF_FILE = 0xC0000011;
constexpr uint32_t STATUS_ACCESS_DENIED = 0xC0000022;

// Escribe un IO_STATUS_BLOCK { u32 Status; u32 Information }.
inline void GStoreIoStatus(uint32_t iosb, uint32_t status, uint32_t info)
{
    if (iosb) { GStore32(iosb, status); GStore32(iosb + 4, info); }
}

// Reserva memoria del kernel (puesta a cero). Devuelve dirección del invitado.
uint32_t KernelAlloc(uint32_t size, uint32_t align = 16);

// Crea el bloque de control de un hilo del invitado (KPCR + objeto de hilo + zona TLS)
// y devuelve la dirección que debe ir en r13.
uint32_t CreateThreadBlock(uint32_t threadId, uint32_t stackBase, uint32_t stackSize);

// Dirección (en la copia de la cabecera del XEX) de una cabecera opcional; 0 si no existe.
uint32_t XexOptHeader(uint32_t key);

// Rellena las variables importadas del kernel y prepara la cabecera del XEX.
void InitKernelVariables(const std::vector<uint8_t>& xexFile);

// Define una función importada del sistema (sustituye al stub débil de imports_stub.cpp).
#define GUEST_IMPORT(name) PPC_FUNC(__imp__##name)

// Traza de llamadas al sistema (activar con OBLIVION_TRACE=1).
extern bool g_trace;
#define TRACE_IMPORT(name) do { if (g_trace) std::fprintf(stderr, "[sys] %s r3=%08X r4=%08X r5=%08X\n", name, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32); } while (0)
