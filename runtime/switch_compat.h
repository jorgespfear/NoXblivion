// Compatibilidad para compilar con el GCC de devkitA64 (Switch) el codigo que XenonRecomp genera pensando en clang.
// Se incluye a la fuerza (-include) en todos los ficheros en la compilacion de Switch.
#pragma once
#include <cstdint>
#ifndef __clang__
static inline uint64_t ppc_rotl64(uint64_t x, uint64_t n) { n &= 63; return n ? (x << n) | (x >> (64 - n)) : x; }
static inline uint32_t ppc_rotl32(uint32_t x, uint32_t n) { n &= 31; return n ? (x << n) | (x >> (32 - n)) : x; }
#define __builtin_rotateleft64(x, n) ppc_rotl64((x), (n))
#define __builtin_rotateleft32(x, n) ppc_rotl32((x), (n))
#define __builtin_assume(x) ((void)0)
#define __builtin_debugtrap() __builtin_trap()
#endif
#ifdef __SWITCH__
#include <ctime>
extern "C" time_t timegm(struct tm*);          // switch_platform.cpp (newlib no lo trae)
#ifndef CLOCK_PROCESS_CPUTIME_ID
#define CLOCK_PROCESS_CPUTIME_ID CLOCK_MONOTONIC  // sin reloj de CPU del proceso: se usa el monotono
#endif
#endif
#if defined(__SWITCH__) || defined(PPC_SW_ON_PC)   // 30AA: PPC_SW_ON_PC = el codigo de la Switch compilado en el PC (tools/build_pc_opt.sh)
// 29DE: alias de la memoria fisica por software. La Xbox ve los mismos 512 MB en 0xA0000000, 0xC0000000 y 0xE0000000; en la
// consola real eso se hace con memoria compartida (tres vistas), pero el emulador Eden no la tiene. Todos los accesos del codigo
// recompilado pasan por PPC_FOLD, que lleva 0xC0../0xE0.. a 0xA0.. (3 instrucciones). Asi funciona igual con o sin vistas.
// 29FM: mismo resultado (comprobado en las 2^32 direcciones), pero la direccion queda lista en 2 pasos encadenados en vez de 4
// (bfxil pone los 29 bits bajos sobre 0xA0000000; tst mira si los dos bits altos son 11, en paralelo). Los accesos dependientes
// (un puntero leido de memoria que se usa enseguida) esperan menos.
static inline uint32_t PPC_FOLD_REAL(uint32_t a)
{
    if (__builtin_constant_p(a)) return a >= 0xC0000000u ? (a & 0x1FFFFFFFu) | 0xA0000000u : a;
#ifdef __aarch64__
    uint32_t f = 0xA0000000u;
    __asm__("bfxil %w0, %w1, #0, #29" : "+r"(f) : "r"(a));
#else
    const uint32_t f = (a & 0x1FFFFFFFu) | 0xA0000000u;
#endif
    return (int32_t)(a & (a << 1)) < 0 ? f : a;
}
// 29GT: el codigo del juego ya no fabrica direcciones 0xC0/0xE0 (tools/alias_a0.py + MmAllocatePhysicalMemoryEx siempre en 0xA0; probado
// en el PC con OBLIVION_ALIASTRAP=1, que deja esas zonas sin memoria), asi que sus accesos van directos (build_switch.sh lo compila con
// -DPPC_NOFOLD): sobraban ~4 instrucciones por acceso. El runtime (GFOLD, FoldAddr) sigue plegando. SWITCH_FOLD=1 lo vuelve a poner.
#ifdef PPC_NOFOLD
static inline uint32_t PPC_FOLD(uint32_t a) { return a; }
#else
static inline uint32_t PPC_FOLD(uint32_t a) { return PPC_FOLD_REAL(a); }
#endif
// 29FP: accesos a la memoria del juego SIN volatile (como plain_guest_accesses de NXOblivion; masseffect-nx midio +15-20 % en la
// consola). volatile obligaba al compilador a leer y escribir la memoria del juego exactamente como el PowerPC, sin poder guardar nada
// en registros ni juntar accesos. Lo que lo hace seguro (tools/switch_fold.py):
//  - PPC_LOOP_BARRIER() en cada cabecera de bucle (etiqueta a la que salta un goto posterior): el bucle vuelve a leer la memoria del
//    juego en cada vuelta (esperas activas de un hilo a otro). Solo cubre la memoria del juego (el contexto sigue en registros).
//  - sync/lwsync/eieio del PowerPC -> barrera completa (antes no generaban nada).
//  - Los accesos a registros de la GPU (PPC_MM_*) siguen siendo volatile.
// SWITCH_VOLATILE=1 en build_switch.sh vuelve a volatile en todos.
#ifdef PPC_ACCESS_VOLATILE
#define PPC_VOL volatile
#else
#define PPC_VOL
#endif
#define PPC_LOOP_BARRIER() __asm__ __volatile__("" : "+m"(*(uint8_t(*)[0x100000000ull])base))
#define PPC_MM_LOAD_U8(x) *(volatile uint8_t*)(base + PPC_FOLD(x))
#define PPC_MM_LOAD_U16(x) __builtin_bswap16(*(volatile uint16_t*)(base + PPC_FOLD(x)))
#define PPC_MM_LOAD_U32(x) __builtin_bswap32(*(volatile uint32_t*)(base + PPC_FOLD(x)))
#define PPC_MM_LOAD_U64(x) __builtin_bswap64(*(volatile uint64_t*)(base + PPC_FOLD(x)))
#define PPC_MM_STORE_U8(x, y) *(volatile uint8_t*)(base + PPC_FOLD(x)) = (y)
#define PPC_MM_STORE_U16(x, y) *(volatile uint16_t*)(base + PPC_FOLD(x)) = __builtin_bswap16(y)
#define PPC_MM_STORE_U32(x, y) *(volatile uint32_t*)(base + PPC_FOLD(x)) = __builtin_bswap32(y)
#define PPC_MM_STORE_U64(x, y) *(volatile uint64_t*)(base + PPC_FOLD(x)) = __builtin_bswap64(y)
#define PPC_LOAD_U8(x) *(PPC_VOL uint8_t*)(base + PPC_FOLD(x))
#define PPC_LOAD_U16(x) __builtin_bswap16(*(PPC_VOL uint16_t*)(base + PPC_FOLD(x)))
#define PPC_LOAD_U32(x) __builtin_bswap32(*(PPC_VOL uint32_t*)(base + PPC_FOLD(x)))
#define PPC_LOAD_U64(x) __builtin_bswap64(*(PPC_VOL uint64_t*)(base + PPC_FOLD(x)))
#define PPC_STORE_U8(x, y) *(PPC_VOL uint8_t*)(base + PPC_FOLD(x)) = (y)
#define PPC_STORE_U16(x, y) *(PPC_VOL uint16_t*)(base + PPC_FOLD(x)) = __builtin_bswap16(y)
#define PPC_STORE_U32(x, y) *(PPC_VOL uint32_t*)(base + PPC_FOLD(x)) = __builtin_bswap32(y)
#define PPC_STORE_U64(x, y) *(PPC_VOL uint64_t*)(base + PPC_FOLD(x)) = __builtin_bswap64(y)
// 29FK: accesos a la pila (r1 + constante, los reescribe tools/switch_fold.py): las pilas del juego estan en 0x40000000-0x7FFFFFFF
// (kVirtualBase..kVirtualEnd y kStackBase), nunca en los alias 0xC0/0xE0, asi que no hace falta plegar la direccion
#define PPC_LOAD_U8_S(x) *(PPC_VOL uint8_t*)(base + (uint32_t)(x))
#define PPC_LOAD_U16_S(x) __builtin_bswap16(*(PPC_VOL uint16_t*)(base + (uint32_t)(x)))
#define PPC_LOAD_U32_S(x) __builtin_bswap32(*(PPC_VOL uint32_t*)(base + (uint32_t)(x)))
#define PPC_LOAD_U64_S(x) __builtin_bswap64(*(PPC_VOL uint64_t*)(base + (uint32_t)(x)))
#define PPC_STORE_U8_S(x, y) *(PPC_VOL uint8_t*)(base + (uint32_t)(x)) = (y)
#define PPC_STORE_U16_S(x, y) *(PPC_VOL uint16_t*)(base + (uint32_t)(x)) = __builtin_bswap16(y)
#define PPC_STORE_U32_S(x, y) *(PPC_VOL uint32_t*)(base + (uint32_t)(x)) = __builtin_bswap32(y)
#define PPC_STORE_U64_S(x, y) *(PPC_VOL uint64_t*)(base + (uint32_t)(x)) = __builtin_bswap64(y)
#endif
