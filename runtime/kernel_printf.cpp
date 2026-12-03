// Formato de texto (sprintf / _vsnprintf) y manejo de excepciones estructuradas.
// Los argumentos variables siguen el convenio de llamadas de la Xbox 360 (PowerPC de 64 bits):
// enteros en r3..r10 (los 8 primeros parámetros, contando los fijos), reales en f1..f13 y el
// resto en la pila desde r1 + 0x54, en casillas de 8 bytes. En `va_list` las casillas de 8 bytes
// están en memoria; un entero de 32 bits ocupa los 4 bytes bajos (big-endian).
#include "guest.h"

#include <cstring>
#include <string>

struct ArgReader
{
    PPCContext* ctx = nullptr;
    uint32_t vaList = 0;   // != 0: leer de una va_list en memoria
    int param = 0;         // índice de parámetro (0-based), cuenta enteros y reales
    int fpr = 0;           // reales ya consumidos de f1..f13

    uint64_t RegInt(int i) const
    {
        switch (i)
        {
        case 0: return ctx->r3.u64; case 1: return ctx->r4.u64; case 2: return ctx->r5.u64; case 3: return ctx->r6.u64;
        case 4: return ctx->r7.u64; case 5: return ctx->r8.u64; case 6: return ctx->r9.u64; default: return ctx->r10.u64;
        }
    }
    double RegFp(int i) const
    {
        const PPCRegister* f[13] = { &ctx->f1, &ctx->f2, &ctx->f3, &ctx->f4, &ctx->f5, &ctx->f6, &ctx->f7,
                                       &ctx->f8, &ctx->f9, &ctx->f10, &ctx->f11, &ctx->f12, &ctx->f13 };
        return f[i]->f64;
    }

    uint64_t NextInt(bool wide)
    {
        if (vaList)
        {
            uint64_t v = wide ? GLoad64(vaList) : GLoad32(vaList + 4);
            vaList += 8;
            return v;
        }
        int i = param++;
        if (i < 8) return wide ? RegInt(i) : (uint32_t)RegInt(i);
        uint32_t slot = ctx->r1.u32 + 0x50 + (i - 8) * 8;
        return wide ? GLoad64(slot) : GLoad32(slot + 4);
    }

    double NextDouble()
    {
        if (vaList)
        {
            uint64_t bits = GLoad64(vaList);
            vaList += 8;
            double d; std::memcpy(&d, &bits, 8);
            return d;
        }
        int i = param++;
        if (fpr < 13) return RegFp(fpr++);
        uint64_t bits = GLoad64(ctx->r1.u32 + 0x50 + (i - 8) * 8);
        double d; std::memcpy(&d, &bits, 8);
        return d;
    }
};

static std::string FormatGuest(uint32_t fmtAddr, ArgReader& args)
{
    std::string out;
    const char* f = GPtr(fmtAddr);
    char tmp[512];
    while (*f)
    {
        if (*f != '%') { out += *f++; continue; }
        f++;
        if (*f == '%') { out += '%'; f++; continue; }

        std::string spec = "%";
        while (*f && std::strchr("-+ #0", *f)) spec += *f++;
        if (*f == '*') { spec += std::to_string((int)args.NextInt(false)); f++; }
        else while (*f >= '0' && *f <= '9') spec += *f++;
        if (*f == '.')
        {
            spec += *f++;
            if (*f == '*') { spec += std::to_string((int)args.NextInt(false)); f++; }
            else while (*f >= '0' && *f <= '9') spec += *f++;
        }
        bool wide64 = false, wideStr = false;
        if (f[0] == 'I' && f[1] == '6' && f[2] == '4') { wide64 = true; f += 3; }
        else if (f[0] == 'l' && f[1] == 'l')            { wide64 = true; f += 2; }
        else if (f[0] == 'l')                           { wideStr = true; f++; }   // long = 32 bits; %ls = cadena ancha
        else if (f[0] == 'h' && f[1] == 'h')            { f += 2; }
        else if (f[0] == 'h')                           { f++; }

        char c = *f ? *f++ : '\0';
        switch (c)
        {
        case 'd': case 'i':
            if (wide64) { std::snprintf(tmp, sizeof tmp, (spec + "lld").c_str(), (long long)args.NextInt(true)); }
            else        { std::snprintf(tmp, sizeof tmp, (spec + "d").c_str(), (int)(int32_t)args.NextInt(false)); }
            out += tmp; break;
        case 'u': case 'x': case 'X': case 'o':
            if (wide64) { std::snprintf(tmp, sizeof tmp, (spec + "ll" + c).c_str(), (unsigned long long)args.NextInt(true)); }
            else        { std::snprintf(tmp, sizeof tmp, (spec + c).c_str(), (unsigned)args.NextInt(false)); }
            out += tmp; break;
        case 'c':
            std::snprintf(tmp, sizeof tmp, (spec + "c").c_str(), (int)args.NextInt(false)); out += tmp; break;
        case 'p':
            std::snprintf(tmp, sizeof tmp, "%08X", (unsigned)args.NextInt(false)); out += tmp; break;
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G':
            std::snprintf(tmp, sizeof tmp, (spec + c).c_str(), args.NextDouble()); out += tmp; break;
        case 's': case 'S':
        {
            uint32_t p = (uint32_t)args.NextInt(false);
            std::string s;
            if (!p) s = "(null)";
            else if (wideStr || c == 'S') for (uint32_t i = 0; GLoad16(p + i * 2); i++) { uint16_t ch = GLoad16(p + i * 2); s += ch < 0x80 ? (char)ch : '?'; }
            else s = GPtr(p);
            std::snprintf(tmp, sizeof tmp, (spec + "s").c_str(), s.c_str());
            out += tmp;
            break;
        }
        default: out += '%'; if (c) out += c; break;
        }
    }
    return out;
}

// int sprintf(char* buffer, const char* format, ...)
GUEST_IMPORT(sprintf)
{
    ArgReader a; a.ctx = &ctx; a.param = 2;  // buffer y formato ya ocupan dos parámetros
    std::string s = FormatGuest(ctx.r4.u32, a);
    std::memcpy(GPtr(ctx.r3.u32), s.c_str(), s.size() + 1);
    ctx.r3.u64 = (uint32_t)s.size();
}

// int _vsnprintf(char* buffer, size_t count, const char* format, va_list args)
// Semántica de Microsoft: devuelve -1 si el resultado no cabe.
GUEST_IMPORT(_vsnprintf)
{
    ArgReader a; a.ctx = &ctx; a.vaList = ctx.r6.u32;
    std::string s = FormatGuest(ctx.r5.u32, a);
    uint32_t buf = ctx.r3.u32, count = ctx.r4.u32;
    if (s.size() <= count)
    {
        std::memcpy(GPtr(buf), s.data(), s.size());
        if (s.size() < count) GStore8(buf + (uint32_t)s.size(), 0);
        ctx.r3.u64 = (uint32_t)s.size();
    }
    else
    {
        if (count) std::memcpy(GPtr(buf), s.data(), count);
        ctx.r3.u64 = (uint32_t)-1;
    }
}

// ---- Excepciones estructuradas (SEH) -----------------------------------------------------------------
// __C_specific_handler solo se referencia desde las tablas de desenrollado, no se llama directamente.
// Devuelve ExceptionContinueSearch (1).
GUEST_IMPORT(__C_specific_handler) { ctx.r3.u64 = 1; }

// RtlUnwind(targetFrame, targetIp, exceptionRecord, returnValue): no soportado todavía.
GUEST_IMPORT(RtlUnwind)
{
    std::fprintf(stderr, "\n[RtlUnwind] desenrollado de excepciones sin implementar (objetivo=%08X)\n", ctx.r3.u32);
    std::exit(3);
}
