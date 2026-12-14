// 30BI: las pocas sustituciones de texto de los shaders, sin std::regex (en la Switch la adaptacion de cada shader nuevo costaba decenas
// de ms en el hilo de la GPU y se notaba como un tiron al aparecer algo). Dan exactamente el mismo texto.
#pragma once
#include <cstring>
#include <string>
namespace tr
{
inline bool Dig(char c) { return c >= '0' && c <= '9'; }
inline bool Pal(char c) { return Dig(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
// cada funcion avanza p si casa y devuelve true; si no casa, p queda sin definir (quien llama reintenta desde otro sitio)
inline bool Lit(const std::string& s, size_t& p, const char* t) { const size_t n = std::strlen(t); if (s.compare(p, n, t) != 0) return false; p += n; return true; }
inline bool Digs(const std::string& s, size_t& p) { const size_t a = p; while (p < s.size() && Dig(s[p])) p++; return p > a; }
inline bool Pals(const std::string& s, size_t& p) { const size_t a = p; while (p < s.size() && Pal(s[p])) p++; return p > a; }
inline bool Ind(const std::string& s, size_t& p, const char* nom) { return Lit(s, p, nom) && Digs(s, p) && Lit(s, p, "].") && Pals(s, p); }   // nom = "vI["
// <pre>(uTn), (vI[n].xy), gX[n].xy, gY[n].xy)  ->  texture(\1, \2)
inline std::string Grad(const std::string& s, const char* pre)
{
    std::string o; size_t last = 0, q = 0; const size_t np = std::strlen(pre);
    while ((q = s.find(pre, q)) != std::string::npos)
    {
        size_t p = q + np; const size_t a = p;
        if (Lit(s, p, "uT") && Digs(s, p))
        {
            const size_t ae = p;
            if (Lit(s, p, ", "))
            {
                const size_t b = p;
                if (Ind(s, p, "vI["))
                {
                    const size_t be = p;
                    if (Lit(s, p, ", ") && Ind(s, p, "gX[") && Lit(s, p, ", ") && Ind(s, p, "gY[") && Lit(s, p, ")"))
                    {
                        o.append(s, last, q - last); o += "texture("; o.append(s, a, ae - a); o += ", "; o.append(s, b, be - b); o += ")";
                        last = q = p; continue;
                    }
                }
            }
        }
        q++;
    }
    if (!last) return s;
    o.append(s, last, std::string::npos); return o;
}
// ^\s*vec4 c = -?\(?(abs\()?uC\[\d+\]\.\w+\)*;$
inline bool SoloConstante(const std::string& l)
{
    size_t p = 0; while (p < l.size() && (l[p] == ' ' || (l[p] >= 9 && l[p] <= 13))) p++;
    if (!Lit(l, p, "vec4 c = ")) return false;
    if (p < l.size() && l[p] == '-') p++;
    if (p < l.size() && l[p] == '(') p++;
    if (l.compare(p, 4, "abs(") == 0) p += 4;
    if (!Ind(l, p, "uC[")) return false;
    while (p < l.size() && l[p] == ')') p++;
    return p + 1 == l.size() && l[p] == ';';
}
// interpolantes que escribe el shader de vertices: oI\[(\d+)\]\.\w+ =(espacio)
inline void Salidas(const std::string& s, bool w[16])
{
    size_t q = 0;
    while ((q = s.find("oI[", q)) != std::string::npos)
    {
        size_t p = q + 3; const size_t a = p; q++;
        if (!Digs(s, p) || p - a > 4) continue;
        const int k = std::stoi(s.substr(a, p - a));
        if (Lit(s, p, "].") && Pals(s, p) && Lit(s, p, " = ") && k < 15) w[k] = true;
    }
}
// uniform sampler2D uT(\d+);  ->  layout(binding = \1) uniform sampler2D uT\1;
inline std::string Muestras(const std::string& s)
{
    static const char* pre = "uniform sampler2D uT"; std::string o; size_t last = 0, q = 0;
    while ((q = s.find(pre, q)) != std::string::npos)
    {
        size_t p = q + std::strlen(pre); const size_t a = p;
        if (Digs(s, p) && p < s.size() && s[p] == ';') { o.append(s, last, q - last); o += "layout(binding = "; o.append(s, a, p - a); o += ") "; last = q; q = p; }
        else q++;
    }
    if (o.empty()) return s;
    o.append(s, last, std::string::npos); return o;
}
}
