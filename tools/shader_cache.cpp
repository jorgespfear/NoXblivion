// NoXblivion: prepara en el PC el GLSL de los shaders de pixeles del juego tal como los compila la Switch.
//
//   shader_cache <data/Shaders/shaderpackage.sdp> <carpeta de salida>
//
// Lee los shaders de pixeles (.pso) del paquete del disco, los traduce con el mismo traductor que el juego (runtime/xenos_ps_gen.h),
// en sus cuatro variantes (con y sin descarte por alfa, con y sin los modos de lectura de textura), los adapta a uam como la consola (runtime/dk_adapt.h) y guarda cada uno como
// <clave>.frag, donde <clave> es el nombre de su fichero en la cache de la consola (sdmc:/oblivion/cache/dksh/<clave>.dksh):
// FNV-1a de 64 bits del GLSL adaptado, XOR 0x5053. Despues el instalador compila cada uno con uam (-s frag -o <clave>.dksh).
// No guarda nada del juego fuera de esa carpeta y no hace falta la consola.
#include <algorithm>
#include "../runtime/texto_rapido.h"
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <strings.h>
#include <vector>

namespace glr {
const bool g_mips = true;   // como en el juego (gpu_gl_impl.h) sin OBLIVION_MIPS=0: mipmaps encendidos
#include "../runtime/xenos_ps_gen.h"
}
#include "../runtime/dk_adapt.h"

int main(int argc, char** argv)
{
    if (argc != 3) { std::fprintf(stderr, "uso: %s <shaderpackage.sdp> <carpeta de salida>\n", argv[0]); return 2; }
    std::vector<unsigned char> d;
    if (FILE* f = std::fopen(argv[1], "rb"))
    {
        std::fseek(f, 0, SEEK_END); const long n = std::ftell(f); std::rewind(f);
        if (n > 0) { d.resize(n); if (std::fread(d.data(), 1, n, f) != (size_t)n) d.clear(); }
        std::fclose(f);
    }
    if (d.empty()) { std::fprintf(stderr, "no se pudo leer %s\n", argv[1]); return 1; }
    const auto ps = glr::ParseShaderPackagePS(d);
    if (ps.empty()) { std::fprintf(stderr, "%s no tiene shaders de pixeles\n", argv[1]); return 1; }
    std::set<uint64_t> seen; int written = 0;
    for (int pass = 0; pass < 4; pass++)
        for (const auto& w : ps)
        {
            const std::string src = DkAdaptGlsl(glr::GenFS(w, pass & 1, pass < 2), false);
            uint64_t h = 1469598103934665603ull; for (unsigned char c : src) { h ^= c; h *= 1099511628211ull; }
            h ^= 0x5053ull;
            if (!seen.insert(h).second) continue;
            char fn[1024]; std::snprintf(fn, sizeof fn, "%s/%016llx.frag", argv[2], (unsigned long long)h);
            FILE* f = std::fopen(fn, "wb");
            if (!f) { std::fprintf(stderr, "no se pudo escribir %s\n", fn); return 1; }
            std::fwrite(src.data(), 1, src.size(), f); std::fclose(f); written++;
        }
    std::printf("%zu shaders de pixeles en el paquete, %d distintos guardados\n", ps.size(), written);
    return 0;
}
