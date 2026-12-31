// Hilos y TLS (xboxkrnl: KeTls*, Ex*Thread). Cada hilo del invitado es un hilo del anfitrión.
#include "guest.h"

#include <atomic>
#include <unordered_map>

static std::atomic<uint32_t> g_nextTls{0};
static thread_local std::unordered_map<uint32_t, uint32_t> t_tls;

// uint32_t KeTlsAlloc()  -> índice (o -1 si falla)
GUEST_IMPORT(KeTlsAlloc)
{
    TRACE_IMPORT("KeTlsAlloc");
    ctx.r3.u64 = g_nextTls.fetch_add(1);
}

// BOOL KeTlsFree(uint32_t index)
GUEST_IMPORT(KeTlsFree)
{
    TRACE_IMPORT("KeTlsFree");
    t_tls.erase(ctx.r3.u32);
    ctx.r3.u64 = 1;
}

// uint32_t KeTlsGetValue(uint32_t index)
GUEST_IMPORT(KeTlsGetValue)
{
    auto it = t_tls.find(ctx.r3.u32);
    ctx.r3.u64 = it == t_tls.end() ? 0 : it->second;
}

// BOOL KeTlsSetValue(uint32_t index, uint32_t value)
GUEST_IMPORT(KeTlsSetValue)
{
    t_tls[ctx.r3.u32] = ctx.r4.u32;
    ctx.r3.u64 = 1;
}

// 30FC: mapa KeTls del hilo actual (el pintor recibe una copia del del hilo del juego)
std::unordered_map<uint32_t, uint32_t>& TlsMapa() { return t_tls; }
