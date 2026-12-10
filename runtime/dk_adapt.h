// 29IJ: adaptacion del GLSL del motor a uam/deko3d (antes dentro de dkgl.cpp). Compartida con el PC: la cache de shaders de la Switch
// (sdmc:/oblivion/cache/dksh/<FNV-1a 64 del GLSL adaptado ^ 0x5653 vertices | 0x5053 pixeles>.dksh) se puede preparar alli igual.
#pragma once
#include <regex>
#include <string>

inline std::string DkAdaptGlsl(const std::string& in, bool vertex)
{
    std::string s = in;
    auto rep = [&](const std::string& a, const std::string& b) { size_t p = 0; while ((p = s.find(a, p)) != std::string::npos) { s.replace(p, a.size(), b); p += b.size(); } };
    rep("#version 330 core", "#version 460");
    rep("layout(std140) uniform PCB", "layout(std140, binding = 0) uniform PCB");
    rep("layout(std140) uniform CODE", "layout(std140, binding = 1) uniform CODE");
    rep("layout(std140) uniform VCB", "layout(std140, binding = 2) uniform VCB");
    rep("uniform int uSwz[16];", "layout(std140, binding = 3) uniform SWZB { int uSwz[16]; };");
    rep("uniform int uN;", "const int uN = 0;");
    rep("uniform usamplerBuffer uVB;", "layout(binding = 16) uniform usamplerBuffer uVB;");
    if (vertex) rep("\nout vec4 vI[15];", "\nlayout(location = 0) out vec4 vI[15];\ninvariant gl_Position;");   // 29DW: misma profundidad exacta en todas las pasadas de luz (si no, triangulos sin luz)
    else rep("\nin vec4 vI[15];", "\nlayout(location = 0) in vec4 vI[15];");
    if (vertex)
    {   // 29EB: deko3d activa siempre las 8 distancias de recorte y el hardware las saca de 4 en 4: si el shader escribe 0..2, la 3 va en el
        // mismo grupo sin valor (basura) y recortaba triangulos al azar (rocas con agujeros, agua a trozos, manos con manchas).
        // Se escribe tambien la 3 (y, si escribiera alguna de 4..6, todas hasta la 7).
        size_t p = s.find("gl_ClipDistance[2]");
        if (p != std::string::npos) { size_t e = s.find(';', p); if (e != std::string::npos) s.insert(e + 1, "\n  gl_ClipDistance[3] = 1.0;"); }
        for (int k = 4; k < 7; k++)
            if (s.find("gl_ClipDistance[" + std::to_string(k) + "]") != std::string::npos && s.find("gl_ClipDistance[7]") == std::string::npos)
            { size_t q = s.rfind('}'); if (q != std::string::npos) s.insert(q, "  for (int k_ = " + std::to_string(k + 1) + "; k_ < 8; k_++) gl_ClipDistance[k_] = 1.0;\n"); break; }
    }
    static const std::regex smp(R"(uniform sampler2D uT(\d+);)");
    s = std::regex_replace(s, smp, "layout(binding = $1) uniform sampler2D uT$1;");
    return s;
}
