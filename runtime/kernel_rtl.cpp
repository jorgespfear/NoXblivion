// Utilidades de cadenas y cabecera del XEX (xboxkrnl: Rtl*).
#include "guest.h"

#include <cstring>

// void RtlInitAnsiString(ANSI_STRING* dest, const char* src)
// ANSI_STRING: u16 Length, u16 MaximumLength, u32 Buffer
GUEST_IMPORT(RtlInitAnsiString)
{
    TRACE_IMPORT("RtlInitAnsiString");
    uint32_t dest = ctx.r3.u32, src = ctx.r4.u32;
    uint32_t len = src ? (uint32_t)std::strlen((const char*)(g_base + src)) : 0;
    GStore16(dest + 0, (uint16_t)len);
    GStore16(dest + 2, src ? (uint16_t)(len + 1) : 0);
    GStore32(dest + 4, src);
}

// void* RtlImageXexHeaderField(void* xexHeader, uint32_t key)
// Busca `key` en las cabeceras opcionales del XEX y devuelve el valor o un puntero a los datos.
GUEST_IMPORT(RtlImageXexHeaderField)
{
    TRACE_IMPORT("RtlImageXexHeaderField");
    uint32_t header = ctx.r3.u32, key = ctx.r4.u32;
    uint32_t count = GLoad32(header + 20);
    for (uint32_t i = 0; i < count; i++)
    {
        uint32_t entry = header + 24 + i * 8;
        if (GLoad32(entry) != key) continue;

        uint32_t value = GLoad32(entry + 4);
        uint32_t kind = key & 0xFF;
        if (kind == 0x00 || kind == 0x01) ctx.r3.u64 = value;            // valor incluido en la entrada
        else                              ctx.r3.u64 = header + value;   // desplazamiento a los datos
        return;
    }
    ctx.r3.u64 = 0;
}
