// 29IJ: traductor de shaders de pixeles de Xenos (microcodigo de la Xbox 360) a GLSL, sacado de gpu_gl_impl.h sin cambios para que
// tools/shader_cache.cpp (el instalador, en el PC) genere exactamente el mismo GLSL que el juego. Se incluye dentro de namespace glr.
// Ojo: cualquier cambio aqui cambia los nombres de la cache de shaders de la SD (se recompilan solos en la consola).

// 30CF: la prueba de alfa general decide en CADA pixel que comparacion toca (~66 de las ~88 instrucciones de las hojas de los arboles), y
// es la misma para todo el dibujo. Con alfa = los 5 bits bajos de RB_COLORCONTROL el compilador la deja en una comparacion. kAlfaGen = general.
constexpr uint32_t kAlfaGen = 0x100, kAlfaPre = 0x0C;   // Pre: la unica que usa el juego (pasa si alfa > referencia), para la precarga
const char* kGenHead = R"(#version 330 core
in vec4 vI[15];
layout(location=0) out vec4 oC;
layout(std140) uniform PCB { vec4 uC[256]; uvec4 uB[2]; uvec4 uAT; };
bool alphaFails(float a) {
  // 23BJ: prueba de alfa de Xenos (RB_COLORCONTROL 0x2202: bits 0-2 funcion, bit 3 activa, bit 4 alfa a cobertura; RB_ALPHA_REF 0x210E)
  uint cc = uAT.x;
  if ((cc & 8u) != 0u) {
    float r = uintBitsToFloat(uAT.y); uint f = cc & 7u;
    bool pass = f == 0u ? false : f == 1u ? a < r : f == 2u ? a == r : f == 3u ? a <= r : f == 4u ? a > r : f == 5u ? a != r : f == 6u ? a >= r : true;
    if (!pass) return true;
  }
  if ((cc & 16u) != 0u && uAT.z != 0u && a < uintBitsToFloat(uAT.z)) return true;
  return false;
}
uniform int uSwz[16];
uniform sampler2D uT0; uniform sampler2D uT1; uniform sampler2D uT2; uniform sampler2D uT3;
uniform sampler2D uT4; uniform sampler2D uT5; uniform sampler2D uT6; uniform sampler2D uT7;
uniform sampler2D uT8; uniform sampler2D uT9; uniform sampler2D uT10; uniform sampler2D uT11;
uniform sampler2D uT12; uniform sampler2D uT13; uniform sampler2D uT14; uniform sampler2D uT15;
float mulx(float a, float b) { return (a == 0.0 || b == 0.0) ? 0.0 : a * b; }
vec4 mulx4(vec4 a, vec4 b) { return vec4(mulx(a.x,b.x), mulx(a.y,b.y), mulx(a.z,b.z), mulx(a.w,b.w)); }
vec4 vmax(vec4 a, vec4 b) { return vec4(a.x>=b.x?a.x:b.x, a.y>=b.y?a.y:b.y, a.z>=b.z?a.z:b.z, a.w>=b.w?a.w:b.w); }
vec4 vmin(vec4 a, vec4 b) { return vec4(a.x<b.x?a.x:b.x, a.y<b.y?a.y:b.y, a.z<b.z?a.z:b.z, a.w<b.w?a.w:b.w); }
vec4 vsel(bvec4 k, vec4 x, vec4 y) { return vec4(k.x?x.x:y.x, k.y?x.y:y.y, k.z?x.z:y.z, k.w?x.w:y.w); }
// 29EP: producto normal (rapido, con FMA) y solo si sale NaN (0*inf: en la Xbox 0*x = 0) se repite a la manera exacta. Antes cada dp4
// eran 4 mulx (2 comparaciones + seleccion cada una): ~23 instrucciones en vez de ~4, y las transformaciones de vertices son casi
// todo dp4. El resultado es el mismo: el caso exacto solo difiere del normal cuando el normal da NaN.
vec4 mulf4(vec4 a, vec4 b) { vec4 r = a * b; if (any(isnan(r))) r = mulx4(a, b); return r; }
vec4 madf4(vec4 a, vec4 b, vec4 c) { vec4 r = a * b; if (any(isnan(r))) r = mulx4(a, b); return r + c; }
float dp4f(vec4 a, vec4 b) { float r = dot(a, b); if (isnan(r)) r = mulx(a.x,b.x) + mulx(a.y,b.y) + mulx(a.z,b.z) + mulx(a.w,b.w); return r; }
float dp3f(vec3 a, vec3 b) { float r = dot(a, b); if (isnan(r)) r = mulx(a.x,b.x) + mulx(a.y,b.y) + mulx(a.z,b.z); return r; }
float dp2f(vec2 a, vec2 b) { float r = dot(a, b); if (isnan(r)) r = mulx(a.x,b.x) + mulx(a.y,b.y); return r; }
float xeGam(float c) { c = clamp(c, 0.0, 1.0); return c < 0.25 ? c * 0.25 : (c < 0.375 ? c * 0.5 - 0.0625 : (c < 0.75 ? c - 0.25 : c * 2.0 - 1.0)); }
vec4 fsw(int sw, vec4 o) {
  int sg = (sw >> 12) & 255;
  if (sg != 0) for (int k = 0; k < 4; k++) {
    int m = (sg >> (2*k)) & 3;
    if (m == 1) { float v = floor(o[k] * 255.0 + 0.5); if (v > 127.0) v -= 256.0; o[k] = max(v / 127.0, -1.0); }
    else if (m == 2) o[k] = o[k] * 2.0 - 1.0;
    else if (m == 3) o[k] = xeGam(o[k]);
  }
  vec4 r; for (int k = 0; k < 4; k++) { int s = (sw >> (3*k)) & 7; r[k] = s < 4 ? o[s] : (s == 4 ? 0.0 : 1.0); } return r; }
)";

// ---- Traductor: microcodigo Xenos -> GLSL especifico de cada shader --------------------------------------
struct VSlot { uint32_t k = 0, stride = 0; int32_t lo = 0x7FFFFFFF, hi = -0x7FFFFFFF; };   // uso de una "fetch constant" de vertices
// 30AO: lectura de vertices que hace la propia GPU (atributo): k = fetch constant, off/stride en dwords, fmt = formato de Xenos
struct VAttr { uint32_t k, stride; int32_t off; uint32_t fmt; bool sgn, integer; };
struct Gen
{
    std::string body;
    VAttr pos{0, 0, 0, 0, false, false}; bool hayPos = false; uint32_t posSwz = 0;   // 30GI
    bool wantAttr = false; std::vector<VAttr> attrs;   // 30AO
    std::set<int> regs;
    std::map<int, uint32_t> wm;   // 23BO: componentes escritos de cada registro (en orden de emision)
    bool usesGrad = false;
    int nFetch = 0; bool usesDbg = false;
    bool a0u = false, killu = false;
    // 22AM: el mismo traductor sirve para shaders de vertices
    bool vs = false, bad = false;
    int memexp = 0;   // 23BA: escrituras a eA/eM (exportacion a memoria), aun sin emular
    std::string why, cname = "uC", bname = "uB";
    uint32_t lastConst = 0, lastStride = 0;
    std::map<uint32_t, VSlot> slots;
    std::string R(int i) { regs.insert(i); return "r" + std::to_string(i); }
};
const char* kC = "xyzw";
// 30FV: sombreadores de vertices mas cortos. OBLIVION_VSCORTO, mascara: 1 = vC[a0+N] sin la vuelta de 256, 2 = a0 sin limitar (medido
// en 6 partidas: a0+N siempre en 0..255), 4 = variante con el VTE y los recortes de los dibujos 3D fijos (gpu_gl_impl.h). Sin definir = 7
static inline int VsCorto() { static const int m = [] { const char* e = std::getenv("OBLIVION_VSCORTO"); return e ? std::atoi(e) : 7; }(); return m; }
static inline std::string ConstRel(const Gen& g, uint32_t n) { return g.vs && (VsCorto() & 1) ? g.cname + "[a0+" + std::to_string(n) + "]" : g.cname + "[(" + std::to_string(n) + "+a0)&255]"; }
static inline std::string A0De(const Gen& g, const std::string& e) { return g.vs && (VsCorto() & 2) ? "int(" + e + ")" : "int(max(-256.0, min(255.0, " + e + ")))"; }

std::string SrcE(Gen& g, int n, uint32_t w0, uint32_t w1, uint32_t w2)
{
    bool temp = n == 1 ? (w2 >> 31) & 1 : (n == 2 ? (w2 >> 30) & 1 : (w2 >> 29) & 1);
    uint32_t reg = n == 1 ? (w2 >> 16) & 0xFF : (n == 2 ? (w2 >> 8) & 0xFF : w2 & 0xFF);
    uint32_t swz = n == 1 ? (w1 >> 16) & 0xFF : (n == 2 ? (w1 >> 8) & 0xFF : w1 & 0xFF);
    bool neg = n == 1 ? (w1 >> 26) & 1 : (n == 2 ? (w1 >> 25) & 1 : (w1 >> 24) & 1);
    std::string base; bool absv;
    if (temp) { base = g.R(reg & 0x7F); absv = (reg >> 7) & 1; }
    else
    {
        // 23BM: cada constante leida tiene su propio bit de direccionamiento relativo: la primera constante de la instruccion
        // (en orden src1, src2, src3) usa el bit 31 de w1 y la segunda el bit 30. Antes se usaba el 31 para todas: en la
        // vegetacion (c[15+a0] * c254) la segunda tambien se desplazaba y las hojas salian disparadas. OBLIVION_CONSTREL=0 vuelve.
        static const bool kSlotRel = [] { const char* e = std::getenv("OBLIVION_CONSTREL"); return !(e && std::atoi(e) == 0); }();
        int slot = 0;
        for (int k = 1; k < n; k++) { bool tk = k == 1 ? (w2 >> 31) & 1 : (w2 >> 30) & 1; if (!tk) slot++; }
        bool rel = kSlotRel ? ((w1 >> (slot == 0 ? 31 : 30)) & 1) : ((w1 >> 31) & 1);
        // 24BV: (como Xenia) el bit 29 de w1 dice si la constante relativa lo es a a0 (1) o al contador de bucle aL (0, que
        // fuera de bucles vale 0). Antes se sumaba siempre a0: la hierba cercana (C30D4280) salia en franjas estiradas.
        static const bool kRelReg = [] { const char* e = std::getenv("OBLIVION_CONSTRELREG"); return !(e && std::atoi(e) == 0); }();
        if (rel && kRelReg && !((w1 >> 29) & 1)) rel = false;   // relativa a aL (sin bucles: 0)
        if (rel) { g.a0u = true; base = ConstRel(g, reg); }
        else base = g.cname + "[" + std::to_string(reg & 255) + "]";
        absv = (w0 >> 7) & 1;
    }
    std::string sw; for (int i = 0; i < 4; i++) sw += kC[(((swz >> (2 * i)) & 3) + i) & 3];
    std::string e = base + "." + sw;
    if (absv) e = "abs(" + e + ")";
    if (neg) e = "-(" + e + ")";
    return e;
}

void EmitWrite(Gen& g, bool exp, uint32_t dest, uint32_t mask, const char* var, bool clamp)
{
    std::string comps; for (int i = 0; i < 4; i++) if ((mask >> i) & 1) comps += kC[i];
    if (comps.empty()) return;
    if (exp && g.vs && (dest & 63) >= 32 && (dest & 63) <= 37) g.memexp++;
    std::string tgt = !exp ? g.R(dest & 127) : g.vs ? ((dest & 63) < 16 ? "oI[" + std::to_string(dest & 63) + "]" : (dest & 63) == 62 ? "oP" : "")
                                                    : (((dest & 63) == 0) ? "O0" : "");
    if (tgt.empty()) return;
    std::string rhs = std::string(var) + "." + comps;
    if (clamp) rhs = "clamp(" + rhs + ",0.0,1.0)";
    g.body += "    " + tgt + "." + comps + " = " + rhs + ";\n";
    if (!exp) g.wm[dest & 127] |= mask;
}

static const bool kSetZeroG = [] { const char* e = std::getenv("OBLIVION_SETZERO"); return !(e && std::atoi(e) == 0); }();
void EmitAlu(Gen& g, uint32_t w0, uint32_t w1, uint32_t w2)
{
    bool isPred = (w1 >> 28) & 1, predCond = (w1 >> 27) & 1;
    uint32_t vop = (w2 >> 24) & 0x1F, sop = w0 >> 26;
    uint32_t vdest = w0 & 0x3F, sdest = (w0 >> 8) & 0x3F, vmask = (w0 >> 16) & 0xF, smask = (w0 >> 20) & 15;
    bool exp = (w0 >> 15) & 1, vclamp = (w0 >> 24) & 1, sclamp = (w0 >> 25) & 1;
    if (exp && sdest == 0 && vdest != 0 && vdest < 16) sdest = vdest;
    bool needB = !(vop == 8 || vop == 9 || vop == 10 || vop == 19 || vop == 29);
    bool needC = sop != 50 || vop == 11 || vop == 12 || vop == 13 || vop == 14 || vop == 17;
    g.body += isPred ? (predCond ? "  if (pred) {\n" : "  if (!pred) {\n") : "  {\n";
    { char cb[96]; std::snprintf(cb, sizeof cb, "    // alu b31=%u b30=%u b29=%u sel=%u%u%u\n", (w1 >> 31) & 1, (w1 >> 30) & 1, (w1 >> 29) & 1, (w2 >> 31) & 1, (w2 >> 30) & 1, (w2 >> 29) & 1); g.body += cb; }
    g.body += "    vec4 a = " + SrcE(g, 1, w0, w1, w2) + ";\n";
    if (needB) g.body += "    vec4 b = " + SrcE(g, 2, w0, w1, w2) + ";\n";
    if (needC) g.body += "    vec4 c = " + SrcE(g, 3, w0, w1, w2) + ";\n";
    g.body += "    vec4 res = vec4(0.0);\n";
    bool wrote = true;
    auto S = [&](const char* s) { g.body += std::string("    res = ") + s + ";\n"; };
    switch (vop)
    {
        case 0: S("a + b"); break;
        case 1: S("mulf4(a, b)"); break;
        case 2: S("vmax(a, b)"); break;
        case 3: S("vmin(a, b)"); break;
        case 4: S("vec4(equal(a, b))"); break;
        case 5: S("vec4(greaterThan(a, b))"); break;
        case 6: S("vec4(greaterThanEqual(a, b))"); break;
        case 7: S("vec4(notEqual(a, b))"); break;
        case 8: S("a - floor(a)"); break;
        case 9: S("trunc(a)"); break;
        case 10: S("floor(a)"); break;
        case 11: S("madf4(a, b, c)"); break;
        case 12: S("vsel(equal(a, vec4(0.0)), b, c)"); break;
        case 13: S("vsel(greaterThanEqual(a, vec4(0.0)), b, c)"); break;
        case 14: S("vsel(greaterThan(a, vec4(0.0)), b, c)"); break;
        case 15: S("vec4(dp4f(a, b))"); break;
        case 16: S("vec4(dp3f(a.xyz, b.xyz))"); break;
        case 17: S("vec4(dp2f(a.xy, b.xy) + c.x)"); break;
        case 19: S("vec4(max(max(a.x,a.y),max(a.z,a.w)))"); break;
        case 20: case 21: case 22: case 23:
        {
            // 23AV: PRED_SETxx_PUSHv: pred = (src0.w == 0 && src1.w <cmp> 0); dest = pred ? 0 : src0.x + 1 (antes se usaba b.x y
            // el resultado era 0 cuando src0.x == 0 aunque pred fuese falso: el shader de sombras tomaba el camino equivocado)
            const char* cmp = vop == 20 ? "b.w == 0.0" : vop == 21 ? "b.w != 0.0" : vop == 22 ? "b.w > 0.0" : "b.w >= 0.0";
            g.body += std::string("    pred = (a.w == 0.0 && ") + cmp + ");\n";
            S("vec4(pred ? 0.0 : a.x + 1.0)");
            break;
        }
        case 24: case 25: case 26: case 27:
        {
            const char* fn = vop == 24 ? "equal" : vop == 25 ? "greaterThan" : vop == 26 ? "greaterThanEqual" : "notEqual";
            g.killu = true;
            g.body += std::string("    bvec4 k = ") + fn + "(a, b);\n    if (any(k)) killed = true;\n";
            S("vec4(k)");
            break;
        }
        case 28: S("vec4(1.0, mulx(a.y,b.y), a.z, b.w)"); break;
        case 29: g.a0u = true; g.body += "    a0 = " + A0De(g, "floor(a.w + 0.5)") + ";\n"; wrote = false; break;
        default: wrote = false; if (g.vs) { g.bad = true; g.why = "operacion vectorial " + std::to_string(vop); } break;
    }
    // 24CD (Xenia ucode.h): mascaras de exportacion (ver Alu en gpu_soft.cpp)
    static const bool kExpMaskG = [] { const char* e = std::getenv("OBLIVION_EXPMASK"); return !(e && std::atoi(e) == 0); }();
    uint32_t one = 0, zero = 0;
    if (exp && kExpMaskG) { sdest = vdest; one = vmask & smask; zero = ((w0 >> 14) & 1) ? (~(vmask | smask) & 15) : 0; uint32_t vm = vmask & ~smask; smask &= ~vmask; vmask = vm; }
    if (wrote) EmitWrite(g, exp, vdest, vmask, "res", vclamp);
    if (kExpMaskG && sop == 50 && smask) { g.body += "    vec4 svp = vec4(prevS);\n"; EmitWrite(g, exp, sdest, smask, "svp", sclamp); }
    if (one) { g.body += "    vec4 k1 = vec4(1.0);\n"; EmitWrite(g, exp, vdest, one, "k1", false); }
    if (zero) { g.body += "    vec4 k0 = vec4(0.0);\n"; EmitWrite(g, exp, vdest, zero, "k0", false); }
    if (sop != 50)
    {
        {   // 24BZ (Xenia shader_translator.cc): el `b` escalar es c.z si la operacion vectorial usa 3 operandos (mad, cnd*, dp2add)
            static const bool kZ = [] { const char* e = std::getenv("OBLIVION_SCALARB"); return !(e && std::atoi(e) == 0); }();
            bool v3 = vop == 11 || vop == 12 || vop == 13 || vop == 14 || vop == 17;
            g.body += (kZ && v3) ? "    float x = c.w, y = c.z, s = 0.0, sb = 0.0;\n" : "    float x = c.w, y = c.x, s = 0.0, sb = 0.0;\n";
        }
        if (sop >= 42 && sop <= 47)
        {
            uint32_t swz3 = w1 & 0xFF, ci = w2 & 0xFF;
            std::string cx;
            {   // 24BV: constante del operando escalar (mulsc/addsc/subsc): bit 31 si no hay constantes vectoriales, si no bit 30;
                // relativa a a0 solo si el bit 29 esta puesto
                static const bool kRelReg2 = [] { const char* e = std::getenv("OBLIVION_CONSTRELREG"); return !(e && std::atoi(e) == 0); }();
                bool t1 = (w2 >> 31) & 1, t2 = (w2 >> 30) & 1;
                bool relc = kRelReg2 ? (((w1 >> ((t1 && t2) ? 31 : 30)) & 1) && ((w1 >> 29) & 1)) : ((w1 >> 31) & 1);
                if (relc) { g.a0u = true; cx = ConstRel(g, ci); } else cx = g.cname + "[" + std::to_string(ci) + "]";
            }
            cx += std::string(".") + kC[((swz3 >> 6) + 3) & 3];
            if ((w0 >> 7) & 1) cx = "abs(" + cx + ")";
            std::string rb = g.R(((sop & 1) | (((w2 >> 29) & 1) << 1) | (swz3 & 0x3C)) & 0x7F) + "." + kC[swz3 & 3];
            if ((w1 >> 24) & 1) { cx = "-(" + cx + ")"; rb = "-(" + rb + ")"; }
            g.body += "    x = " + cx + "; sb = " + rb + ";\n";
        }
        bool ok = true;
        std::string e;
        switch (sop)
        {
            case 0: e = "s = x + y;"; break;
            case 2: e = "s = mulx(x, y);"; break;
            case 5: e = "s = x >= y ? x : y;"; break;
            case 6: e = "s = x < y ? x : y;"; break;
            // 24BZ: comparaciones escalares de un operando contra 0 (como Xenia). OBLIVION_SETZERO=0 vuelve a comparar con y.
            case 7: e = kSetZeroG ? "s = x == 0.0 ? 1.0 : 0.0;" : "s = x == y ? 1.0 : 0.0;"; break;
            case 8: e = kSetZeroG ? "s = x > 0.0 ? 1.0 : 0.0;" : "s = x > y ? 1.0 : 0.0;"; break;
            case 9: e = kSetZeroG ? "s = x >= 0.0 ? 1.0 : 0.0;" : "s = x >= y ? 1.0 : 0.0;"; break;
            case 10: e = kSetZeroG ? "s = x != 0.0 ? 1.0 : 0.0;" : "s = x != y ? 1.0 : 0.0;"; break;
            case 11: e = "s = x - floor(x);"; break;
            case 12: e = "s = trunc(x);"; break;
            case 13: e = "s = floor(x);"; break;
            case 14: e = "s = exp2(x);"; break;
            // 29HB: variantes _CLAMP (resultado infinito -> +-FLT_MAX) y _FF (infinito -> 0) como en Xenos; _IEEE tal cual. Con el
            // limite, 0 * resultado ya da 0 sin la emulacion de 0*inf (pow con log2(0), normalizar un vector nulo...).
            case 15: e = "s = max(log2(x), -3.402823e38);"; break;
            case 16: e = "s = log2(x);"; break;
            case 17: e = "s = clamp(1.0 / x, -3.402823e38, 3.402823e38);"; break;
            case 18: e = "s = 1.0 / x; if (isinf(s)) s = 0.0;"; break;
            case 19: e = "s = 1.0 / x;"; break;
            case 20: e = "s = min(inversesqrt(x), 3.402823e38);"; break;
            case 21: e = "s = inversesqrt(x); if (isinf(s)) s = 0.0;"; break;
            case 22: e = "s = 1.0 / sqrt(x);"; break;
            case 23: case 24:
                g.a0u = true;
                e = "a0 = " + A0De(g, sop == 23 ? "floor(x + 0.5)" : "floor(x)") + "; s = x >= y ? x : y;";
                break;
            case 25: e = "s = x - y;"; break;
            case 42: case 43: e = "s = x * sb;"; break;
            case 44: case 45: e = "s = x + sb;"; break;
            case 46: case 47: e = "s = x - sb;"; break;
            case 40: e = "s = sqrt(x);"; break;
            case 48: e = "s = sin(x);"; break;
            case 49: e = "s = cos(x);"; break;
            case 1: e = "s = x + prevS;"; break;
            case 3: case 4: e = "s = x * prevS;"; break;
            case 26: e = "s = x - prevS;"; break;
            case 27: e = "pred = (x == 0.0); s = pred ? 0.0 : 1.0;"; break;
            case 28: e = "pred = (x != 0.0); s = pred ? 0.0 : 1.0;"; break;
            case 29: e = "pred = (x > 0.0); s = pred ? 0.0 : 1.0;"; break;
            case 30: e = "pred = (x >= 0.0); s = pred ? 0.0 : 1.0;"; break;
            case 31: e = "pred = (x == 1.0); s = pred ? 0.0 : ((x == 0.0) ? 1.0 : x);"; break;
            case 32: e = "{ float v = x - 1.0; pred = (v <= 0.0); s = pred ? 0.0 : v; }"; break;
            case 33: e = "pred = false; s = 3.4e38;"; break;
            case 34: e = "pred = (x == 0.0); s = pred ? 0.0 : x;"; break;
            default: ok = false; if (g.vs && smask) { g.bad = true; g.why = "operacion escalar " + std::to_string(sop); } break;
        }
        if (ok) g.body += "    " + e + "\n";
        if (ok && smask) { g.body += "    vec4 sv = vec4(s);\n"; EmitWrite(g, exp, sdest, smask, "sv", sclamp); }
        g.body += "    prevS = s;\n";
    }
    g.body += "  }\n";
}

void EmitFetch(Gen& g, uint32_t w0, uint32_t w1, uint32_t w2)
{
    uint32_t dst = (w0 >> 12) & 0x3F, src = (w0 >> 5) & 0x3F, ci = (w0 >> 20) & 0x1F, swz = w1 & 0xFFF;
    // 23AW: con mipmaps, nivel de detalle automatico (texture); sin ellos, nivel 0
    // 23BJ: el registro de coordenadas lleva su propio swizzle (bits 26-31 de w0, 2 bits por componente, absoluto: 0=x..3=w).
    // Antes se usaba siempre .xy: los desenfoques que guardan dos coordenadas en un registro (.xy y .zw) leian dos veces el
    // mismo punto (copias "fantasma" en anillos al recibir golpes) y los shaders con .yx/.wz leian con u/v cambiadas.
    static const bool kSrcSwz = [] { const char* e = std::getenv("OBLIVION_TFSWZ"); return !(e && std::atoi(e) == 0); }();
    std::string co = ".xy";
    if (kSrcSwz) { uint32_t ss = (w0 >> 26) & 0x3F; co = std::string(".") + kC[ss & 3] + kC[(ss >> 2) & 3]; }
    // 23BO: las derivadas implicitas de texture() no estan definidas dentro de bucles/condicionales (los shaders de luces con
    // saltos): la GPU elegia el mip mas pequeno (piel naranja lisa, rocas lavadas). Si la coordenada es una interpolante sin
    // modificar, se usa textureGrad con derivadas calculadas al principio del shader. OBLIVION_TEXGRAD=0 lo quita.
    static const bool kGrad = [] { const char* e = std::getenv("OBLIVION_TEXGRAD"); return !(e && std::atoi(e) == 0); }();
    std::string samp;
    if (g_mips && !g.vs)
    {
        uint32_t cm = 0; for (int k = 1; k < 3; k++) cm |= 1u << (std::strchr(kC, co[k]) - kC);
        if (kGrad && src < 15 && !(g.wm[src] & cm))
        {
            g.usesGrad = true;
            samp = "TXG(uT" + std::to_string(ci) + ", vI[" + std::to_string(src) + "]" + co + ", gX[" + std::to_string(src) + "]" + co + ", gY[" + std::to_string(src) + "]" + co + ")";   // 29EW: GenFS decide textureGrad o texture
        }
        else samp = "texture(uT" + std::to_string(ci) + ", " + g.R(src) + co + ")";
    }
    else samp = "textureLod(uT" + std::to_string(ci) + ", " + g.R(src) + co + ", 0.0)";
    std::string s = ci < 16 ? samp : "vec4(0.0, 0.0, 0.0, 1.0)";
    // 29ET: fsw (swizzle de la Xbox + modos con signo/gamma, decididos en cada dibujo) solo si la textura no tiene el orden normal sin
    // modos (0x688 = x,y,z,w). Era el 63 % del codigo de los shaders de pixeles y casi todas las lecturas no lo necesitan.
    const std::string fswG = ci < 16 ? "    if (uSwz[" + std::to_string(ci) + "] != 1672) t = fsw(uSwz[" + std::to_string(ci) + "], t);\n" : "";
    { char c[96]; std::snprintf(c, sizeof c, "  // tfetch srcswz=%02X denorm=%u w1=%08X w2=%08X\n", (w0 >> 26) & 0x3F, (w0 >> 25) & 1, w1, w2); g.body += c; }
    // 24BQ: lecturas predicadas (bit 31 de w1 = predicada, bit 31 de w2 = condicion): solo se ejecutan si el predicado coincide.
    // Antes se ejecutaban siempre y pisaban registros (agua con rayas y cortes al girar la camara). OBLIVION_FETCHPRED=0 lo quita.
    static const bool kFPred = [] { const char* e = std::getenv("OBLIVION_FETCHPRED"); return !(e && std::atoi(e) == 0); }();
    const bool fpred = kFPred && ((w1 >> 31) & 1);
    {   // diagnostico: OBLIVION_PSPEEK="<hash>:<n>:<expresion vec3>" guarda la expresion justo ANTES de la lectura n (0, 1...) del
        // shader de pixeles y la pinta como color final
        extern uint32_t g_curPsHash;
        static const char* pk = std::getenv("OBLIVION_PSPEEK");
        if (pk && !g.vs)
        {
            char hs[16]; std::snprintf(hs, sizeof hs, "%08X:", g_curPsHash);
            std::string spec(pk);
            if (spec.compare(0, 9, hs) == 0)
            {
                size_t c2 = spec.find(':', 9);
                if (c2 != std::string::npos && std::atoi(spec.c_str() + 9) == g.nFetch) { g.body += "  dbgV = vec4(" + spec.substr(c2 + 1) + ", 1.0);\n"; g.usesDbg = true; }
            }
        }
        if (!g.vs) g.nFetch++;
    }
    if (fpred && s.compare(0, 4, "TXG(") == 0) s.replace(0, 4, "textureGrad(");   // 29EW: dentro de una condicion por pixel, gradientes explicitos siempre
    g.body += fpred ? (((w2 >> 31) & 1) ? "  if (pred) {\n    vec4 t = " + s + ";\n" : "  if (!pred) {\n    vec4 t = " + s + ";\n") : "  {\n    vec4 t = " + s + ";\n";
    g.body += fswG;
    for (int k = 0; k < 4; k++)
    {
        uint32_t m = (swz >> (3 * k)) & 7;
        if (m < 4) g.body += std::string("    ") + g.R(dst) + "." + kC[k] + " = t." + kC[m] + ";\n";
        else if (m == 4) g.body += std::string("    ") + g.R(dst) + "." + kC[k] + " = 0.0;\n";
        else if (m == 5) g.body += std::string("    ") + g.R(dst) + "." + kC[k] + " = 1.0;\n";
        if (m < 6) g.wm[dst] |= 1u << k;
    }
    g.body += "  }\n";
}

// 22AM: lectura de vertices (misma logica que VFetch de la CPU). Los dwords crudos del bufer del juego estan en uVB
// (usamplerBuffer); vS[k].x = posicion en uVB del dword 0 de la "fetch constant" k, vS[k].y = endian.
void EmitVFetch(Gen& g, uint32_t w0, uint32_t w1, uint32_t w2)
{
    uint32_t dst = (w0 >> 12) & 0x3F, src = (w0 >> 5) & 0x3F, ci = (w0 >> 20) & 0x1F, sel = (w0 >> 25) & 3;
    uint32_t fmt = (w1 >> 16) & 0x3F, swz = w1 & 0xFFF;
    static const bool kFix = [] { const char* e = std::getenv("OBLIVION_VFETCHFIX"); return !(e && std::atoi(e) == 0); }();
    // 24BZ: bit 12 = con signo, bit 13 = entero, bit 15 = indice redondeado, bits 24-29 = ajuste de exponente (Xenia)
    bool mini = (w1 >> 30) & 1, integer = kFix ? (w1 >> 13) & 1 : (w1 >> 12) & 1, sgn = kFix ? (w1 >> 12) & 1 : (w1 >> 13) & 1;
    const int expAdj = kFix ? ((int)((w1 >> 24) & 63) ^ 32) - 32 : 0;
    const bool idxRound = (w1 >> 15) & 1;
    int32_t off = (int32_t)((w2 >> 8) & 0x7FFFFF); if (off & 0x400000) off -= 0x800000;
    if (!mini) { g.lastConst = ci * 3 + sel; g.lastStride = w2 & 0xFF; }
    const uint32_t k = g.lastConst, stride = g.lastStride;
    int nd = 0;   // dwords leidos a partir de 'off'
    switch (fmt) { case 38: nd = 4; break; case 57: nd = 3; break; case 37: nd = 2; break; case 36: nd = 1; break; case 6: nd = 1; break;
                   case 25: nd = 1; break; case 26: nd = 2; break; case 31: nd = 1; break; case 32: nd = 2; break;
                   default: g.bad = true; g.why = "formato de vertice " + std::to_string(fmt); return; }
    VSlot& sl = g.slots[k]; sl.k = k;
    if (!g.hayPos && off == 0 && (fmt == 57 || fmt == 38 || fmt == 32)) { g.hayPos = true; g.pos = {k, stride, off, fmt, sgn, integer}; g.posSwz = swz; }   // 30GI: la posicion
    if (sl.stride && sl.stride != stride) { g.bad = true; g.why = "dos strides en la misma fetch constant"; return; }
    sl.stride = stride; sl.lo = std::min(sl.lo, off); sl.hi = std::max(sl.hi, off + nd);
    std::string K = std::to_string(k);
    { char cb[160]; std::snprintf(cb, sizeof cb, "  // vfetch fmt=%u signo=%u entero=%u redondeo=%u exp=%d mini=%u stride=%u off=%d w1=%08X\n", fmt, (w1 >> 12) & 1, (w1 >> 13) & 1, (w1 >> 15) & 1, ((int)((w1 >> 24) & 63) ^ 32) - 32, (w1 >> 30) & 1, stride, off, w1); g.body += cb; }
    // 24CA (Xenia/XenosRecomp): el indice sale del componente elegido por los bits 30-31 de w0 (antes siempre .x). En la hierba
    // las lecturas de color y coordenadas de textura usan r1.y: con .x leian vertices al azar y la prueba de alfa la borraba.
    static const bool kSrcComp = [] { const char* e = std::getenv("OBLIVION_VFETCHCOMP"); return !(e && std::atoi(e) == 0); }();
    const std::string comp = std::string(".") + kC[kSrcComp ? (w0 >> 30) & 3 : 0];
    std::string ie = kFix ? (idxRound ? "int(floor(" + g.R(src) + comp + " + 0.5))" : "int(floor(" + g.R(src) + comp + "))") : "int(roundEven(" + g.R(src) + comp + "))";
    // 30AO: si el indice es el del vertice tal cual (r0.x sin tocar), la lectura la hace la unidad de vertices de la GPU, que ademas
    // convierte el formato (medios flotantes, bytes normalizados...): sin texelFetch palabra a palabra ni conversiones en el shader
    const bool attr = g.wantAttr && src == 0 && comp == ".x" && !(g.wm[0] & 1) && stride && stride < 512 && off >= 0 && off * 4 < 16000 && g.attrs.size() < 15;
    if (attr)
    {
        g.attrs.push_back({k, stride, off, fmt, sgn, integer});
        g.body += "  {\n    vec4 t = aV" + std::to_string(g.attrs.size()) + ";\n";
    }
    else
    {
    g.body += "  {\n    int vb = vS[" + K + "].x + " + ie + " * " + std::to_string(stride) + " + (" + std::to_string(off) + ");\n";
    g.body += "    uint en = uint(vS[" + K + "].y);\n    vec4 t = vec4(0.0, 0.0, 0.0, 1.0);\n";
    auto W = [&](int i) { return "vbw(vb + " + std::to_string(i) + ", en)"; };
    switch (fmt)
    {
        case 38: case 57: case 37: case 36:
            for (int i = 0; i < nd; i++) g.body += std::string("    t.") + kC[i] + " = uintBitsToFloat(" + W(i) + ");\n";
            break;
        case 6:
            g.body += "    { uint v = " + W(0) + ";\n";
            for (int i = 0; i < 4; i++)
            {
                std::string b = "((v >> " + std::to_string(8 * i) + "u) & 255u)", sb = "float(int(v << " + std::to_string(24 - 8 * i) + "u) >> 24)";
                std::string e = integer ? (sgn ? sb : "float(" + b + ")") : (sgn ? "max(-1.0, " + sb + " / 127.0)" : "float(" + b + ") / 255.0");
                g.body += std::string("      t.") + kC[i] + " = " + e + ";\n";
            }
            g.body += "    }\n";
            break;
        case 25: case 26:
            for (int i = 0; i < (fmt == 25 ? 2 : 4); i++)
            {
                std::string v = W(i / 2), sh = std::to_string(16 * (i & 1));
                std::string h = "((" + v + " >> " + sh + "u) & 65535u)", sh16 = "float(int(" + h + " << 16u) >> 16)";
                std::string e = integer ? (sgn ? sh16 : "float(" + h + ")") : (sgn ? "max(-1.0, " + sh16 + " / 32767.0)" : "float(" + h + ") / 65535.0");
                g.body += std::string("    t.") + kC[i] + " = " + e + ";\n";
            }
            break;
        case 31: case 32:
            for (int i = 0; i < (fmt == 31 ? 2 : 4); i++)
                g.body += std::string("    t.") + kC[i] + " = h2f((" + W(i / 2) + " >> " + std::to_string(16 * (i & 1)) + "u) & 65535u);\n";
            break;
    }
    }
    if (expAdj) { char eb[96]; std::snprintf(eb, sizeof eb, "    t *= %.9g;\n", std::ldexp(1.0, expAdj)); g.body += eb; }
    for (int q = 0; q < 4; q++)
    {
        uint32_t m = (swz >> (3 * q)) & 7;
        if (m < 4) g.body += std::string("    ") + g.R(dst) + "." + kC[q] + " = t." + kC[m] + ";\n";
        else if (m == 4) g.body += std::string("    ") + g.R(dst) + "." + kC[q] + " = 0.0;\n";
        else if (m == 5) g.body += std::string("    ") + g.R(dst) + "." + kC[q] + " = 1.0;\n";
    }
    g.body += "  }\n";
}

void EmitClause(Gen& g, const uint32_t* w, size_t n, uint32_t addr, uint32_t count, uint32_t seq)
{
    for (uint32_t j = 0; j < count; j++)
    {
        size_t ia = 3 * (addr + j);
        if (ia + 2 >= n) break;
        if ((seq >> (2 * j)) & 1)
        {
            if (g.vs) { if ((w[ia] & 31) == 0) EmitVFetch(g, w[ia], w[ia + 1], w[ia + 2]); else { g.bad = true; g.why = "fetch de textura en vertices"; } }
            else if ((w[ia] & 31) == 1) EmitFetch(g, w[ia], w[ia + 1], w[ia + 2]);
        }
        else EmitAlu(g, w[ia], w[ia + 1], w[ia + 2]);
    }
}

struct Cf { uint32_t op, addr, count, seq, ba, target; bool cond, unc, prd; };
bool DecodeCf(const uint32_t* w, size_t n, size_t i, Cf& c)
{
    size_t k = 3 * (i / 2);
    if (k + 2 >= n) return false;
    uint64_t cf = (i & 1) ? ((uint64_t)(w[k + 1] >> 16) | ((uint64_t)w[k + 2] << 16)) : ((uint64_t)w[k] | ((uint64_t)(w[k + 1] & 0xFFFF) << 32));
    c.op = (cf >> 44) & 15; c.addr = cf & 0xFFF; c.count = (cf >> 12) & 7; c.seq = (cf >> 16) & 0xFFF; c.ba = (cf >> 34) & 0xFF;
    c.cond = (cf >> 42) & 1; c.unc = (cf >> 13) & 1; c.prd = (cf >> 14) & 1; c.target = cf & 0x1FFF;
    return true;
}
std::string BoolE(uint32_t ba, const std::string& bn = "uB") { uint32_t wd = ba >> 5; return "((" + bn + "[" + std::to_string(wd >> 2) + "][" + std::to_string(wd & 3) + "] >> " + std::to_string(ba & 31) + "u) & 1u) != 0u"; }

// condicion de ejecucion de una instruccion de flujo ("" = siempre) y si termina el shader
bool CfExec(const Cf& c, std::string& cond, bool& end, const std::string& bn = "uB")
{
    cond.clear(); end = false;
    switch (c.op)
    {
        case 1: return true;
        case 2: end = true; return true;
        case 3: case 13: cond = c.cond ? "(" + BoolE(c.ba, bn) + ")" : "!(" + BoolE(c.ba, bn) + ")"; return true;
        case 4: case 14: cond = c.cond ? "(" + BoolE(c.ba, bn) + ")" : "!(" + BoolE(c.ba, bn) + ")"; end = true; return true;
        case 5: cond = c.cond ? "pred" : "!pred"; return true;
        case 6: cond = c.cond ? "pred" : "!pred"; end = true; return true;
        default: return false;
    }
}

static int JumpMax() { static const int v = [] { const char* e = std::getenv("OBLIVION_JUMPMAX"); return e ? std::atoi(e) : 10; }(); return v; }   // diagnostico
// Recorre el flujo de control del shader y genera el cuerpo (comun a pixeles y vertices).
void GenFlow(Gen& g, const uint32_t* w, size_t n)
{
    // ¿hay saltos alcanzables?
    bool hasJump = false;
    for (size_t i = 0; i < 512; i++)
    {
        Cf c; if (!DecodeCf(w, n, i, c)) break;
        if (c.op == 11) hasJump = true;
        std::string cd; bool end; if (CfExec(c, cd, end, g.bname) && end) break;
    }
    if (!hasJump)
    {
        for (size_t i = 0; i < 512; i++)
        {
            Cf c; if (!DecodeCf(w, n, i, c)) break;
            std::string cd; bool end;
            if (CfExec(c, cd, end, g.bname))
            {
                if (!cd.empty()) g.body += "  if (" + cd + ") {\n";
                EmitClause(g, w, n, c.addr, c.count, c.seq);
                if (!cd.empty()) g.body += "  }\n";
                if (end) break;
            }
        }
    }
    else
    {
        // alcanzables desde 0
        std::set<size_t> reach; std::vector<size_t> st{0};
        while (!st.empty())
        {
            size_t i = st.back(); st.pop_back();
            if (i >= 512 || reach.count(i)) continue;
            Cf c; if (!DecodeCf(w, n, i, c)) continue;
            reach.insert(i);
            std::string cd; bool end; bool ex = CfExec(c, cd, end, g.bname);
            if (ex && end) continue;
            if (c.op == 11) { st.push_back(c.target); if (c.unc) continue; }
            st.push_back(i + 1);
        }
        // 23BJ: si los saltos forman ifs y bucles bien anidados se escriben como codigo estructurado (if / do-while), con el
        // mismo limite global de 10 saltos. El bucle con switch era muy caro en la GPU integrada (el shader de iluminacion
        // principal, D8C9421D, se llevaba ~20 ms por fotograma). OBLIVION_STRUCT=0 vuelve al switch.
        static const bool kStruct = [] { const char* e = std::getenv("OBLIVION_STRUCT"); return !(e && std::atoi(e) == 0); }();
        if (kStruct && !reach.empty())
        {
            const size_t last = *reach.rbegin();
            std::string saved = g.body; bool ok = true;
            auto takeE = [&](const Cf& c) { return c.unc ? std::string("true") : (c.prd ? (c.cond ? "pred" : "!pred") : (c.cond ? "(" + BoolE(c.ba, g.bname) + ")" : "!(" + BoolE(c.ba, g.bname) + ")")); };
            std::function<void(size_t, size_t, int)> emit = [&](size_t lo, size_t hi, int depth)
            {
                size_t i = lo;
                while (ok && i < hi)
                {
                    // cabecera de bucle: el salto hacia atras mas lejano del rango que vuelve a i
                    size_t back = SIZE_MAX;
                    for (size_t j = hi; j-- > i;) { Cf cj; if (!DecodeCf(w, n, j, cj)) continue; if (reach.count(j) && cj.op == 11 && cj.target == i) { back = j; break; } }
                    if (back != SIZE_MAX && back > i)
                    {
                        Cf cj; DecodeCf(w, n, back, cj);
                        g.body += "  { bool tk; do {\n";
                        emit(i, back, depth + 1);
                        g.body += "  tk = " + takeE(cj) + " && jumps < " + std::to_string(JumpMax()) + "; if (tk) jumps++;\n  } while (tk); }\n";
                        i = back + 1; continue;
                    }
                    Cf c; if (!DecodeCf(w, n, i, c)) { ok = false; break; }
                    std::string cd; bool end; bool ex = CfExec(c, cd, end, g.bname);
                    if (ex)
                    {
                        if (!cd.empty()) g.body += "  if (" + cd + ") {\n";
                        EmitClause(g, w, n, c.addr, c.count, c.seq);
                        if (!cd.empty()) g.body += "  }\n";
                        if (end) { if (depth != 0 || i != last) ok = false; return; }
                        i++;
                    }
                    else if (c.op == 11)
                    {
                        if (c.target <= i || c.target > hi) { ok = false; return; }
                        g.body += "  { bool tk = " + takeE(c) + " && jumps < " + std::to_string(JumpMax()) + "; if (tk) jumps++;\n  if (!tk) {\n";
                        emit(i + 1, c.target, depth + 1);
                        g.body += "  } }\n";
                        i = c.target;
                    }
                    else i++;
                }
            };
            g.body += "  int jumps = 0;\n";
            emit(0, last + 1, 0);
            if (ok) return;
            g.body = saved;
        }
        g.body += "  int pc = 0; int jumps = 0;\n  for (int it = 0; it < 1024; it++) {\n    switch (pc) {\n";
        for (size_t i : reach)
        {
            Cf c; DecodeCf(w, n, i, c);
            g.body += "    case " + std::to_string(i) + ": {\n";
            std::string cd; bool end; bool ex = CfExec(c, cd, end, g.bname);
            if (ex)
            {
                if (!cd.empty()) g.body += "  if (" + cd + ") {\n";
                EmitClause(g, w, n, c.addr, c.count, c.seq);
                if (!cd.empty()) g.body += "  }\n";
                g.body += end ? "      pc = -1; break;\n" : "      pc = " + std::to_string(i + 1) + "; break;\n";
            }
            else if (c.op == 11)
            {
                std::string take = c.unc ? "true" : (c.prd ? (c.cond ? "pred" : "!pred") : (c.cond ? "(" + BoolE(c.ba, g.bname) + ")" : "!(" + BoolE(c.ba, g.bname) + ")"));
                g.body += "      if (" + take + " && jumps < " + std::to_string(JumpMax()) + ") { jumps++; pc = " + std::to_string(c.target) + "; break; }\n";
                g.body += "      pc = " + std::to_string(i + 1) + "; break;\n";
            }
            else g.body += "      pc = " + std::to_string(i + 1) + "; break;\n";
            g.body += "    }\n";
        }
        g.body += "    default: pc = -1; break;\n    }\n    if (pc < 0) break;\n  }\n";
    }
}

uint32_t g_curPsHash = 0;
// 30AN: lecturas con gradientes explicitos (lentas en Maxwell) que estan dentro de "if (pred)" pero cuya condicion sale solo de una
// constante del dibujo (igual para todos los pixeles): ahi las derivadas implicitas de texture() son validas y dan lo mismo. Se sigue el
// cuerpo linea a linea: pila de condiciones abiertas y si el ultimo valor de "pred" se calculo solo con constantes y en una zona comun a
// todos los pixeles. Ante la duda (bucles, saltos, direccionamiento relativo) se deja textureGrad. OBLIVION_GRADUNIF=0 lo quita.
void UniformGrad(std::string& body)
{
    std::vector<bool> st; bool predU = true, cU = false; std::string out; out.reserve(body.size());   // (pred empieza en false: igual para todos)
    for (size_t p = 0; p < body.size(); )
    {
        size_t e = body.find('\n', p); if (e == std::string::npos) e = body.size();
        std::string l = body.substr(p, e - p); p = e + 1;
        const bool here = std::find(st.begin(), st.end(), false) == st.end();
        if (l.find("vec4 c = ") != std::string::npos) cU = tr::SoloConstante(l);   // 30BI: sin std::regex (texto_rapido.h, incluido antes de este fichero)
        if (l.find("x = ") != std::string::npos && l.find("float x = c.w") == std::string::npos && l.find("sb = ") != std::string::npos) cU = false;
        if (here && l.find("textureGrad(") != std::string::npos) l = tr::Grad(l, "textureGrad(");
        const bool setsPred = l.find("pred = ") != std::string::npos;
        int bal = 0; bool first = true;
        for (size_t k = 0; k < l.size(); k++)
        {
            if (l[k] == '{') { bal++; const size_t a = l.find_first_not_of(" }"); const bool plain = first && a == k, onPred = first && (l.compare(a, 9, "if (pred)") == 0 || l.compare(a, 10, "if (!pred)") == 0); st.push_back(plain || (onPred && predU)); first = false; }
            else if (l[k] == '}') { if (!st.empty()) st.pop_back(); }
        }
        if (setsPred) predU = here && cU && l.find("a.w") == std::string::npos;   // (las PRED_..._PUSH vectoriales usan a y b: no)
        out += l; out += '\n';
    }
    body.swap(out);
}
// noSwz (30AN): variante para dibujos cuyas texturas no llevan modos de lectura (signo, desplazado, gamma): el orden de los canales lo
// pone la GPU al leer (descriptor de la textura en deko3d) y el shader no lleva fsw, que aunque no se ejecutara ocupaba hasta el 90 %
// del codigo y, cuando se ejecutaba, costaba mas que el resto del shader.
// 30CG: ¿es un shader de capa del suelo? (alfa de salida = reparto de capas de los vertices por el selector de las constantes 3 y 4, con r5 y r6 sin tocar antes)
inline bool EsCapa(const std::string& b)
{
    const size_t i = b.find("vec4 a = uC[3].xyzw;\n    vec4 b = r5.xyzw;\n    vec4 res = vec4(0.0);\n    res = vec4(dp4f(a, b));\n    r1.y = res.y;");
    const size_t j = b.find("vec4 a = uC[4].xyzw;\n    vec4 b = r6.xyzw;\n    vec4 res = vec4(0.0);\n    res = vec4(dp4f(a, b));\n    r1.x = res.x;");
    const size_t k = b.find("vec4 a = r1.yyyy;\n    vec4 b = r1.xxxx;\n    vec4 res = vec4(0.0);\n    res = a + b;\n    O0.w = res.w;");
    if (i == std::string::npos || j == std::string::npos || k == std::string::npos || i > j || j > k) return false;
    if (b.find("r5.x = ") < j || b.find("r5.y") < i || b.find(" r5 = ") < j || b.find(" r6 = ") < j) return false;
    for (const char* r : {"    r5.", "    r6."}) { const size_t q = b.find(r); if (q < j) return false; }
    return b.find("O0.w = ", k + 120) == std::string::npos && b.find("killed = true") == std::string::npos && b.find("gl_FragDepth") == std::string::npos;
}
std::string GenFS(const std::vector<uint32_t>& ps, bool noAlphaTest = false, bool noSwz = false, uint32_t alfa = kAlfaGen, int capa = 0)
{
    Gen g;
    { uint32_t h = 2166136261u; for (uint32_t x : ps) { h ^= x; h *= 16777619u; } g_curPsHash = h; }
    GenFlow(g, ps.data(), ps.size());
    std::string s = kGenHead;
    if (noSwz)
    {
        for (size_t p = 0; (p = g.body.find("    if (uSwz[", p)) != std::string::npos; ) g.body.erase(p, g.body.find('\n', p) + 1 - p);
        const size_t a = s.find("float xeGam(float c)"), b = s.find("vec4 fsw(int sw, vec4 o)"), e = b == std::string::npos ? b : s.find("return r; }\n", b);
        if (a != std::string::npos && e != std::string::npos) s.erase(a, e + 12 - a);
        const std::string u = "uniform int uSwz[16];"; const size_t k = s.find(u); if (k != std::string::npos) s.replace(k, u.size(), "// swz en la GPU");
    }
    {   // 23AW: OBLIVION_MULX = 1 exacta (0*x = 0 siempre, como la Xbox), 2 (por defecto) multiplicacion normal salvo NaN -> 0
        // (0*inf), 0 multiplicacion normal. Las comparaciones extra de la exacta pesan mucho en la GPU integrada.
        static const int mode = [] { const char* e = std::getenv("OBLIVION_MULX"); return e ? std::atoi(e) : 3; }();   // 29HB: 3 por defecto (antes 2)
        const std::string ex = "float mulx(float a, float b) { return (a == 0.0 || b == 0.0) ? 0.0 : a * b; }";
        size_t pos = s.find(ex);
        if (pos != std::string::npos && mode != 1)
            s.replace(pos, ex.size(), mode == 0 ? "float mulx(float a, float b) { return a * b; }" : "float mulx(float a, float b) { float r = a * b; return isnan(r) ? 0.0 : r; }");
        const std::string mx = "vec4 vmax(vec4 a, vec4 b) { return vec4(a.x>=b.x?a.x:b.x, a.y>=b.y?a.y:b.y, a.z>=b.z?a.z:b.z, a.w>=b.w?a.w:b.w); }";
        pos = s.find(mx); if (pos != std::string::npos && mode != 1) s.replace(pos, mx.size(), "vec4 vmax(vec4 a, vec4 b) { return max(a, b); }");
        const std::string mn = "vec4 vmin(vec4 a, vec4 b) { return vec4(a.x<b.x?a.x:b.x, a.y<b.y?a.y:b.y, a.z<b.z?a.z:b.z, a.w<b.w?a.w:b.w); }";
        pos = s.find(mn); if (pos != std::string::npos && mode != 1) s.replace(pos, mn.size(), "vec4 vmin(vec4 a, vec4 b) { return min(a, b); }");
        if (mode == 0 || mode == 3)
        {   // 29HB: 3 = multiplicaciones y productos escalares normales tambien en mulf4/madf4/dp*f (sin la comprobacion de NaN, ~1/3 del
            // codigo de los shaders de iluminacion de la ciudad); los rcp/rsq/log _CLAMP ya evitan casi todos los 0*inf.
            auto def = [&](const std::string& head, const std::string& body) { size_t a = s.find(head); if (a == std::string::npos) return; size_t b = s.find('\n', a); s.replace(a, b - a, head + " " + body); };
            def("float mulx(float a, float b)", "{ return a * b; }");
            def("vec4 mulx4(vec4 a, vec4 b)", "{ return a * b; }");
            def("vec4 mulf4(vec4 a, vec4 b)", "{ return a * b; }");
            def("vec4 madf4(vec4 a, vec4 b, vec4 c)", "{ return a * b + c; }");
            def("float dp4f(vec4 a, vec4 b)", "{ return dot(a, b); }");
            def("float dp3f(vec3 a, vec3 b)", "{ return dot(a, b); }");
            def("float dp2f(vec2 a, vec2 b)", "{ return dot(a, b); }");
        }
    }
    s += "void main() {\n  vec4 O0 = vec4(0.0); bool pred = false; int a0 = 0; float prevS = 0.0; bool killed = false;\n";
    for (int r : g.regs) s += "  vec4 r" + std::to_string(r) + (r < 15 ? " = vI[" + std::to_string(r) + "];\n" : " = vec4(0.0);\n");
    // 30CG: capas del suelo (terreno): la opacidad de la capa es dot(uC[3], vI[5]) + dot(uC[4], vI[6]) y en buena parte de cada trozo vale 0.
    // Con la mezcla normal (alfa, 1 - alfa) esos pixeles dejan el destino igual: se sale antes de leer las 4 texturas y hacer la luz. Se exige 0
    // en los vecinos del grupo de 2x2 (derivadas) para no estropear el nivel de detalle de las texturas en el borde.
    bool pronto = (capa & 8) != 0;   // 30CH: prueba de profundidad temprana forzada (ver el final)
    if ((capa & 3) && EsCapa(g.body))
    {
        if ((capa & 19) == 17) pronto = true;
        static const int kMide = [] { const char* e = std::getenv("OBLIVION_CAPAS"); return e ? std::atoi(e) : 2; }();   // 2 = discard (no pasa por la mezcla; no escribe profundidad, asi que no estorba a la prueba temprana), 1 = salir con alfa 0
        s += std::string("  { float op = dot(uC[3], vI[5]) + dot(uC[4], vI[6]); if (abs(op) + abs(dFdx(op)) + abs(dFdy(op)) == 0.0) { ") + ((capa & 3) == 2 ? "} else { discard;" : kMide == 2 ? "discard;" : "oC = vec4(0.0); return;") + " } }\n";
    }
    if (g.usesDbg) s += "  vec4 dbgV = vec4(0.0);\n";
    {   // 29EW: en shaders sin saltos ni bucles (sin la maquina de estados "pc"), las lecturas que no estan dentro de una condicion usan
        // texture() con las derivadas implicitas (las mismas, calculadas por la GPU) en vez de textureGrad, mas lento en Maxwell.
        // OBLIVION_TEXGRADALL=1 mantiene textureGrad en todas.
        static const bool gradAll = std::getenv("OBLIVION_TEXGRADALL") != nullptr;
        const bool flow = g.body.find("pc = ") != std::string::npos;
        if (!flow && !gradAll)
        {
            g.body = tr::Grad(g.body, "TXG(");
        }
        size_t q = 0; while ((q = g.body.find("TXG(", q)) != std::string::npos) { g.body.replace(q, 4, "textureGrad("); q += 12; }
        static const bool gradU = [] { const char* e = std::getenv("OBLIVION_GRADUNIF"); return !(e && std::atoi(e) == 0); }();
        if (!flow && !gradAll && gradU && g.body.find("textureGrad(") != std::string::npos) UniformGrad(g.body);
        if (g.usesGrad && g.body.find("textureGrad(") != std::string::npos) s += "  vec4 gX[15]; vec4 gY[15]; for (int k = 0; k < 15; k++) { gX[k] = dFdx(vI[k]); gY[k] = dFdy(vI[k]); }\n";
    }
    // 30CG: hierba: el alfa solo depende de la primera textura (brizna o hueco), pero la prueba iba al final, tras leer otras dos y hacer la luz. El
    // ~85 % de los pixeles son huecos: la misma prueba, con la misma cuenta, se adelanta a la primera lectura.
    static const bool kAlfaPronto = [] { const char* e = std::getenv("OBLIVION_ALFAPRONTO"); return !(e && std::atoi(e) == 0); }();
    if (kAlfaPronto && !(capa & 4) && !noAlphaTest && alfa != kAlfaGen)
    {
        const std::string& b = g.body; const size_t f = b.find("  }\n"), w = b.find("    r0.w = t.w;\n"), t = b.find("texture(");
        const size_t c = b.find("vec4 a = r0.wwww;\n    vec4 b = uC[3].xxxx;\n"), r = c == std::string::npos ? c : b.find("res = vec4(greaterThan(a, b));\n    r2.w = res.w;", c);
        const size_t o = r == std::string::npos ? r : b.find("vec4 a = r2.wwww;\n    vec4 b = r4.wwww;\n    vec4 res = vec4(0.0);\n    res = mulf4(a, b);\n    O0.w = res.w;", r);
        if (f != std::string::npos && w < f && t < w && o != std::string::npos && r - c < 250 && b.find("\n    r0.w = ", w + 5) > c && b.find("    r4.") > o && b.find("\n    r2.w = ", r + 45) > o && b.find("O0.w = ", o + 130) == std::string::npos)
            g.body.insert(f + 4, std::string("  if (alphaFails(mulf4(vec4(greaterThan(r0.wwww, uC[3].xxxx)), r4.wwww).w)) discard;   // ALFAPRONTO\n")
                                 + ((capa & 32) ? "  oC = vec4(0.0); return;   // HIERBA2P\n" : ""));   // 30CI: primera pasada de la hierba: solo profundidad
    }
    static const bool kSombraPronto = [] { const char* e = std::getenv("OBLIVION_SOMBRAPRONTO"); return !(e && std::atoi(e) == 0); }();
    if (kSombraPronto && (capa & 16) && !noAlphaTest && alfa != kAlfaGen && (alfa & 15u) == 12u && g.body.find("alphaFails") == std::string::npos)
    {   // 30CH: sombra sobre la hierba (522C159A): el alfa final es min(.., 0) = 0 si el pixel cae fuera del cono de la luz o si la brizna es
        // hueca ahi, pero se sabia tras 10 lecturas de textura. Se mira al empezar: fuera del cono el grupo entero de 2x2 (derivadas), con
        // margen; y el hueco nada mas leer la brizna. "alphaFails(0.0)": solo si un alfa de 0 no pasa la prueba de este dibujo.
        uint32_t h = 2166136261u; for (uint32_t x : ps) { h ^= x; h *= 16777619u; }
        const std::string lee = "    r4.y = t.w;\n  }\n"; const size_t f = h == 0x522C159Au ? g.body.find(lee) : std::string::npos;
        if (f != std::string::npos)
        {
            g.body.insert(f + lee.size(), "  if (!(r4.y > uC[3].x) && alphaFails(0.0)) discard;   // SOMBRAPRONTO\n");
            s += "  { float aw = 1.0001 * abs(vI[1].w), fu = max(-vI[1].z, max(abs(vI[1].x) - aw, abs(vI[1].y) - aw)); if (fu - abs(dFdx(fu)) - abs(dFdy(fu)) > 0.0 && alphaFails(0.0)) discard; }\n";
        }
    }
    // 30FU D: receptor de sombra (AEFEBD89): fuera del cono de la luz el alfa sale 0 (c253/c254 son literales del shader) pero se sabia
    // tras 18 lecturas. Se sale al empezar, con 1,0001 de margen y solo si el grupo de 2x2 entero esta fuera (las lecturas usan las
    // derivadas implicitas). OBLIVION_SOMBRACONO sin el bit 16 lo quita
    static const bool kConoPs = [] { const char* e = std::getenv("OBLIVION_SOMBRACONO"); return !e || (std::atoi(e) & 16) != 0; }();
    if (kConoPs && !noAlphaTest && alfa != kAlfaGen && (alfa & 15u) == 12u)
    {
        uint32_t h = 2166136261u; for (uint32_t x : ps) { h ^= x; h *= 16777619u; }
        if (h == 0xAEFEBD89u) s += "  { float aw = 1.0001 * abs(vI[1].w), fu = max(-vI[1].z, max(abs(vI[1].x) - aw, abs(vI[1].y) - aw)); if (fu - abs(dFdx(fu)) - abs(dFdy(fu)) > 0.0 && alphaFails(0.0)) discard; }   // CONOPRONTO\n";
    }
    s += g.body;
    {   // 24BO: intensidad del bloom en el tono final del HDR (shader 81DB2866: O0 = escena*exposicion + r1.xzy, r1 = bloom).
        // Con 1,0 (la formula del juego tal cual) la imagen sale con un velo claro respecto a capturas de la consola; 0,5 se
        // parece mucho mas (agua oscura, sin halo alrededor de las manos). OBLIVION_BLOOM=<factor> lo cambia (1 = original).
        static const float kBloom = [] { const char* e = std::getenv("OBLIVION_BLOOM"); return e ? (float)std::atof(e) : 0.5f; }();
        uint32_t h = 2166136261u; for (uint32_t x : ps) { h ^= x; h *= 16777619u; }
        if (h == 0x81DB2866u && kBloom != 1.0f) { char b[96]; std::snprintf(b, sizeof b, "  O0.xyz -= %.4f * r1.xzy;\n", 1.0f - kBloom); s += b; }
    }
    {   // diagnostico: OBLIVION_PSOUT="<hash>:<expresion glsl vec3>" pinta esa expresion (al final del shader) en vez del color
        static const char* po = std::getenv("OBLIVION_PSOUT");
        if (po)
        {
            uint32_t h = 2166136261u; for (uint32_t x : ps) { h ^= x; h *= 16777619u; }
            char hs[16]; std::snprintf(hs, sizeof hs, "%08X:", h);
            std::string all(po); size_t a = 0;
            while (a < all.size())
            {   // varias entradas separadas por '|'
                size_t b = all.find('|', a); if (b == std::string::npos) b = all.size();
                std::string spec = all.substr(a, b - a); a = b + 1;
                if (spec.compare(0, 9, hs) == 0) { s += "  O0 = vec4(" + spec.substr(9) + ", 1.0);\n"; std::fprintf(stderr, "[gl] PSOUT aplicado a %08X: %s\n", h, spec.c_str() + 9); }
            }
        }
    }
    {   // 24CD diagnostico: OBLIVION_PSREPLACE="<hash>:<fichero>" sustituye el resultado por un cuerpo GLSL externo (p. ej. la
        // traduccion de referencia de XenosRecomp convertida); el bloque debe dejar el color en oC0.
        static const char* pr = std::getenv("OBLIVION_PSREPLACE");
        if (pr)
        {
            uint32_t h = 2166136261u; for (uint32_t x : ps) { h ^= x; h *= 16777619u; }
            char hs[16]; std::snprintf(hs, sizeof hs, "%08X:", h);
            if (!std::strncmp(pr, hs, 9))
                if (FILE* f = std::fopen(pr + 9, "rb"))
                {
                    std::string body; char buf[4096]; size_t n; while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) body.append(buf, n); std::fclose(f);
                    static const char* dm = std::getenv("OBLIVION_PSREPLACE_DIFF");   // =<escala>: pinta |nuestro - referencia| * escala
                    s += "  {\n  vec4 oC0 = vec4(0.0);\n" + body + (dm ? "\n  { float dd = max(max(abs(O0.x - oC0.x), abs(O0.y - oC0.y)), max(abs(O0.z - oC0.z), abs(O0.w - oC0.w))); O0 = dd > " + std::string(dm) + " ? vec4(1.0, 0.0, 0.0, 1.0) : vec4(0.0, 1.0, 0.0, 1.0); } killed = false;\n  }\n" : "\n  O0 = oC0; killed = false;\n  }\n");
                    std::fprintf(stderr, "[gl] PSREPLACE aplicado a %08X (%zu bytes)\n", h, body.size());
                }
        }
    }
    if (g.usesDbg) { s += "  O0 = dbgV; killed = false;\n"; std::fprintf(stderr, "[gl] PSPEEK aplicado\n"); }
    // 29EX: sin prueba de alfa en este dibujo y sin instrucciones KILL, el shader no lleva discard: asi la GPU mantiene la prueba de
    // profundidad temprana (con un discard posible la desactiva y sombrea tambien lo que esta tapado, incluidas las pasadas de luz
    // con profundidad IGUAL que no coinciden). Como en NXOblivion.
    if (noAlphaTest && g.body.find("killed = true") == std::string::npos) s += "  oC = O0;\n}\n";
    else if (noAlphaTest && alfa != kAlfaGen) s += "  if (killed) discard;\n  oC = O0;\n}\n";
    else s += "  if (killed || alphaFails(O0.w)) discard;\n  oC = O0;\n}\n";
    // 30CH: con un discard posible la GPU deja la prueba de profundidad para el final, aunque el dibujo no escriba profundidad. Si no la escribe
    // (ni usa la plantilla), hacerla antes da el mismo resultado y ahorra sombrear lo tapado. DkAdaptGlsl pone la orden en la Switch.
    if (pronto && s.find("discard") != std::string::npos)
    {
        std::string m = "//PROFPRONTO\n";
#ifndef __SWITCH__
        static const bool dump = std::getenv("OBLIVION_SHDUMP") != nullptr; if (!dump) m = "#extension GL_ARB_shader_image_load_store : enable\nlayout(early_fragment_tests) in;\n";
#endif
        s.insert(s.find('\n') + 1, m);
    }
    if (!noAlphaTest && alfa != kAlfaGen) { const std::string q = "uint cc = uAT.x;"; const size_t i = s.find(q); if (i != std::string::npos) s.replace(i, q.size(), "const uint cc = " + std::to_string(alfa & 31u) + "u;"); }
    return s;
}

// Shaders de pixeles (.pso) del paquete del juego (data/Shaders/shaderpackage.sdp) como microcodigo de Xenos
inline std::vector<std::vector<uint32_t>> ParseShaderPackagePS(const std::vector<unsigned char>& d)
{
    std::vector<std::vector<uint32_t>> out;
        auto be = [&](size_t o) { return (uint32_t)d[o] << 24 | (uint32_t)d[o + 1] << 16 | (uint32_t)d[o + 2] << 8 | d[o + 3]; };
        for (size_t p = 12; p + 260 <= d.size(); )
        {   // entrada: nombre (256 bytes), tamano (BE), contenedor de shader de Xenos (cabecera: +4 tamano virtual, +8 microcodigo en bytes)
            const uint32_t sz = be(p + 256); const size_t c = p + 260;
            if (c + sz > d.size()) break;
            const char* nm = (const char*)&d[p]; const size_t ln = strnlen(nm, 256);
            if (ln > 4 && !strcasecmp(nm + ln - 4, ".pso") && sz >= 12 && d[c] == 0x10 && d[c + 1] == 0x2A)
            {
                const uint32_t v = be(c + 4), m = be(c + 8);
                if (v + m <= sz && m >= 12 && !(m & 3)) { std::vector<uint32_t> w(m / 4); for (uint32_t i = 0; i < m / 4; i++) w[i] = be(c + v + 4 * i); out.push_back(std::move(w)); }
            }
            p = c + sz;
        }
    return out;
}
