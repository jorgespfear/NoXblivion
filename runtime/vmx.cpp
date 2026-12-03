// Instrucciones VMX128 que XenonRecomp no traduce (las sustituye tools/fixvmx.py por llamadas a aquí).
// Disposición de los registros vectoriales en el recompilado: el byte i (orden PowerPC, "big endian") está
// en el byte 15-i del registro del host; la palabra w de PowerPC es el u32 número 3-w del host, con su
// valor numérico normal.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace
{
// 29GR: half -> bits de float sin ldexp (resultado identico bit a bit; NaN con signo como antes)
inline uint32_t HalfBits(uint32_t h)
{
    uint32_t s = (h & 0x8000u) << 16, e = (h >> 10) & 31, m = h & 1023;
    if (e == 0)
    {
        if (m == 0) return s;                          // +-0
        uint32_t hb = 31 - (uint32_t)__builtin_clz(m); // bit alto de m: valor = m * 2^-24 exacto
        return s | ((hb + 103) << 23) | ((m << (23 - hb)) & 0x7FFFFFu);
    }
    if (e == 31) return s | (m ? 0x7FC00000u : 0x7F800000u);
    return s | ((e + 112) << 23) | (m << 13);
}
}  // namespace

// vupkd3d128 vD,vB,imm: desempaqueta formatos de vértice de Direct3D. imm>>2 = tipo.
// 29GR: sin arrays temporales; palabra PowerPC 3 = u32 en src+0, palabra 2 = u32 en src+4;
// resultado: palabra PowerPC i en dst+4*(3-i).
extern "C" void VmxUnpackD3D(uint8_t* dst, const uint8_t* src, unsigned imm)
{
    uint32_t w3, w2;
    std::memcpy(&w3, src, 4);
    std::memcpy(&w2, src + 4, 4);
    uint32_t o0, o1, o2, o3;
    switch (imm >> 2)
    {
        case 3:  // FLOAT16_2: dos medios flotantes de la palabra 3
            o0 = HalfBits(w3 >> 16); o1 = HalfBits(w3 & 0xFFFF); o2 = 0; o3 = 0x3F800000u; break;
        case 5:  // FLOAT16_4: cuatro medios flotantes de las palabras 2 y 3
            o0 = HalfBits(w2 >> 16); o1 = HalfBits(w2 & 0xFFFF); o2 = HalfBits(w3 >> 16); o3 = HalfBits(w3 & 0xFFFF); break;
        default:
        {
            static int n = 0;
            if (n++ < 5) std::fprintf(stderr, "[vmx] vupkd3d128 tipo %u (imm=%u) sin implementar\n", imm >> 2, imm);
            __builtin_trap();
        }
    }
    std::memcpy(dst, &o3, 4);
    std::memcpy(dst + 4, &o2, 4);
    std::memcpy(dst + 8, &o1, 4);
    std::memcpy(dst + 12, &o0, 4);
}
