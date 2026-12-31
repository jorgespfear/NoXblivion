// 30GV: el terreno lejano (vs B27E8EA9, trozos de ~40 mil triangulos) solo manda los cuadros que caen en la vista de ese dibujo.
// Sombreador: posicion = c0..c3 * (x, y, z, 1) del vertice; dentro del rectangulo cargado (c12) a veces baja z en c255.z (la caja
// se alarga para cubrirlo). Se hace una copia propia de los indices reordenada por cuadros (N x N en xy), poco a poco (presupuesto
// por fotograma), y en cada dibujo se prueban las cajas contra los planos x, y, w del recorte: imagen identica.
// OBLIVION_TERRENOCUADROS=0 como antes, 1 (de serie), 2 (PC) auditoria: lo descartado se dibuja sin escribir nada contando
// pixeles (tiene que dar 0) y se compara la lista reordenada con la original. _N cuadros por lado (8), _US presupuesto, _ROMPE encoge
// las cajas para comprobar que la auditoria detecta fallos; _CADUCA=n tira todas las copias cada n fotogramas y _RANURAS=n deja
// menos huecos (para forzar la reutilizacion).
// 30HD: MONTES. La copia ademas agrupa los vertices de cada cuadro de G unidades en uno solo (OBLIVION_MONTES, 1024, en la
// principal; OBLIVION_MONTES_REFLEJO, 4096, en el reflejo; 0 = no). Se elige el vertice del cuadro mas cercano a los planos de
// sus triangulos (cuadrica), que es el que menos cambia crestas y silueta; los del borde del trozo no se mueven (sin rendijas
// entre trozos). La malla es siempre la misma para cada vista: no depende de la camara.
// El hueco de una copia caducada no se reutiliza hasta que pasan 4 fotogramas Y se ha cumplido una valla puesta al soltarlo.
struct TerCel { uint32_t first = 0, n = 0; float mn[3], mx[3]; };
struct TerId { uint32_t idxOff, vbOff, nDw; long idxRes, vbRes; bool operator==(const TerId& o) const { return idxOff == o.idxOff && vbOff == o.vbOff && nDw == o.nDw && idxRes == o.idxRes && vbRes == o.vbRes; } };
struct TerE { TerId id; int ranura = -1; uint32_t usado = 0, total = 0; std::vector<TerCel> c; };
typedef std::pair<uint64_t, uint32_t> TerClave;   // (clave de la cache de indices, direccion de los vertices)
struct TerDib { int n = 0, nFuera = 0; int first[256], count[256], firstF[256], countF[256]; uint32_t total = 0; size_t off = 0; };
static int TerModo()
{
    static const int m = [] { const char* e = std::getenv("OBLIVION_TERRENOCUADROS"); int v = e ? std::atoi(e) : 1;
#ifdef __SWITCH__
        if (v > 1) v = 1;
#endif
        return v; }();
    return m;
}
static int TerEnv(const char* n, int def) { const char* e = std::getenv(n); return e ? std::atoi(e) : def; }
constexpr uint32_t kTerMinTri = 4000, kTerMaxTri = 65536, kTerRanuras = 32, kTerRanura = kTerMaxTri * 3 * 2;   // 12 MB
static std::map<TerClave, TerE> g_ter;
static std::map<TerClave, std::pair<TerId, int>> g_terFallo;   // intentos fallidos con la misma identidad: a los 2, no apta
static float TerMontes(bool reflejo)   // 30HD: lado del cuadro de agrupar; 0 = malla original
{
    static const float g[2] = {[] { const int v = TerEnv("OBLIVION_MONTES", 1024); return v <= 0 ? 0.0f : (float)std::max(v, 256); }(),
                               [] { const int v = TerEnv("OBLIVION_MONTES_REFLEJO", 4096); return v <= 0 ? 0.0f : (float)std::max(v, 256); }()};
    return g[reflejo ? 1 : 0];
}
static int TerN() { static const int n = std::min(16, std::max(1, TerEnv("OBLIVION_TERRENOCUADROS_N", 8))); return n; }
static GLuint g_terBuf = 0; static uint8_t* g_terMap = nullptr; static int g_terEstado = -1;
static struct TerHueco { bool ocupado; GLsync valla; uint32_t desde; } g_terH[kTerRanuras];   // desde: fotograma a partir del cual mirar la valla
static struct TerObra
{
    bool on = false; TerClave k; TerId id{}; uint32_t visto = 0, a = 0, nv = 0, mn = 0, n = 0; int fase = 0; size_t i = 0;
    float g = 0; int gx = 0; std::vector<uint32_t> cual; std::vector<double> q, err; std::vector<uint16_t> rep; size_t w = 0;   // 30HD
    int ranura = -1; const uint8_t* raw = nullptr; std::vector<uint16_t> tri, sal; std::vector<float> pos; std::vector<uint16_t> cel; std::vector<TerCel> c; std::vector<uint32_t> pon; float bmn[3], bmx[3];
} g_terO;
static struct { long dib, triAntes, triDesp, tramos, sinListo, hechas, fuera0, desalojos; double msPrep, msPrepMax, msPaso, msCorta; int fasePaso; long fallos, noApta, audDib, audTri; uint64_t audPx; long listaMal; } g_terN;
static double g_terGastado = 0; static uint32_t g_terFot = ~0u;
// El hueco que ya se ha dibujado: la valla cubre todo lo mandado hasta ahora; los 4 fotogramas, que ya se haya enviado
static void TerSuelta(int r)
{
    TerHueco& h = g_terH[r];
    if (h.valla) glDeleteSync(h.valla);
    h.valla = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0); h.desde = g_frameNo + 4; h.ocupado = false;
}
static bool TerLibre(int r)
{
    TerHueco& h = g_terH[r];
    if (h.ocupado) return false;
    if (!h.valla) return true;
    if (g_frameNo < h.desde) return false;
    const GLenum e = glClientWaitSync(h.valla, 0, 0);   // (sin vaciar: en 4 fotogramas ya se ha enviado)
    if (e != 0x911A /*ALREADY_SIGNALED*/ && e != 0x911C /*CONDITION_SATISFIED*/) return false;
    glDeleteSync(h.valla); h.valla = nullptr; return true;
}
static void TerDejaObra()
{
    if (g_terO.on && g_terO.ranura >= 0) g_terH[g_terO.ranura].ocupado = false;   // aun no la habia leido la GPU
    g_terO.on = false; g_terO.ranura = -1;
}
static bool TerBufer()
{
    if (g_terEstado >= 0) return g_terEstado == 1;
    g_terEstado = 0;
    if (!glBufferStorage_) return false;
    glGenBuffers(1, &g_terBuf); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_terBuf);
    const GLbitfield fl = 0x0002 | 0x0040 | 0x0080;
    glBufferStorage_(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(kTerRanuras * kTerRanura), nullptr, fl);
    g_terMap = (uint8_t*)glMapBufferRange(GL_ELEMENT_ARRAY_BUFFER, 0, (GLsizeiptr)(kTerRanuras * kTerRanura), fl);
    if (!g_terMap) { std::fprintf(stderr, "[terreno] sin mapeo persistente: desactivado\n"); return false; }
    std::fprintf(stderr, "[terreno] 30GV: cuadros %d x %d, %u MB de indices, modo %d\n", TerN(), TerN(), kTerRanuras * kTerRanura >> 20, TerModo());
    g_terEstado = 1; return true;
}
// Indice i de los bytes originales, igual que readIdx (gpu_soft.cpp)
static inline uint32_t TerIndice(const uint8_t* raw, uint32_t i, bool idx32, uint32_t endian)
{
    uint32_t v; std::memcpy(&v, raw + (idx32 ? 4 * (size_t)i : 4 * (size_t)(i / 2)), 4);
    switch (endian & 3) { case 1: v = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu); break; case 2: v = __builtin_bswap32(v); break; case 3: v = (v << 16) | (v >> 16); break; }
    return idx32 ? v : (i & 1) ? v >> 16 : v & 0xFFFF;
}
#ifndef __SWITCH__
// (auditoria) los mismos triangulos que la lista que dibuja la GPU, sin contar los degenerados
static void TerCompara(const TerObra& o, const IdxSrc& s)
{
    auto junta = [](std::vector<uint64_t>& v, const uint32_t a, const uint32_t b, const uint32_t c) {
        if (a == b || b == c || a == c) return;   // (giro conservado: se rota para que el menor vaya primero)
        const uint32_t x = a < b && a < c ? a : b < c ? b : c, y = x == a ? b : x == b ? c : a, z = x == a ? c : x == b ? a : b;
        v.push_back(((uint64_t)x << 40) | ((uint64_t)y << 20) | z); };
    std::vector<uint64_t> p, q;
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s.buf);
    const uint8_t* m = (const uint8_t*)g_idxMap + s.off;
    for (size_t i = 0; i + 2 < s.n; i += 3) { uint32_t t[3]; for (int k = 0; k < 3; k++) t[k] = s.u16 ? ((const uint16_t*)m)[i + k] : ((const uint32_t*)m)[i + k]; junta(p, t[0], t[1], t[2]); }
    for (size_t i = 0; i + 2 < o.sal.size(); i += 3) junta(q, o.sal[i], o.sal[i + 1], o.sal[i + 2]);
    std::sort(p.begin(), p.end()); std::sort(q.begin(), q.end());
    const bool mal = s.buf != g_idxArena || p != q;
    g_terN.listaMal += mal;
    std::fprintf(stderr, "[terreno] AUDITORIA lista: %zu triangulos originales, %zu reordenados: %s\n", p.size(), q.size(), mal ? "DISTINTA" : "iguales");
}
#endif
// 30HD: cuadro de cada vertice (0 = del borde, no se mueve)
static void TerAgrupaPrepara(TerObra& o)
{
    o.gx = std::min(512, (int)((o.bmx[0] - o.bmn[0]) / o.g) + 1); const int gy = std::min(512, (int)((o.bmx[1] - o.bmn[1]) / o.g) + 1);
    o.cual.assign(o.nv, 0); o.q.assign((size_t)o.gx * gy * 10, 0.0); o.err.assign((size_t)o.gx * gy, 1e300); o.rep.assign((size_t)o.gx * gy, 0);
}
static void TerCuadrosPrepara(TerObra& o)
{
    const int N = TerN();
    o.cel.resize(o.tri.size() / 3); o.c.assign((size_t)N * N, TerCel{}); for (TerCel& c : o.c) for (int k = 0; k < 3; k++) { c.mn[k] = 1e30f; c.mx[k] = -1e30f; }
}
// Un paso corto de la copia en curso: 1 sigue (o hecha), 0 falla, 2 sin hueco todavia
static int TerPaso(const IdxSrc& isrc)
{
    TerObra& o = g_terO;
    const uint32_t prim = (uint32_t)(o.k.first >> 3) & 15, nidx = (uint32_t)(o.k.first >> 7) & 0x1FFFFFF, endian = (uint32_t)o.k.first & 3; const bool idx32 = o.k.first & 4;
    const int N = TerN();
    switch (o.fase)
    {
    case 0:
    {   // lista de triangulos en 16 bits, sin degenerados
        const uint32_t nt = prim == 4 ? nidx / 3 : nidx - 2;
        const size_t fin = std::min<size_t>(nt, o.i + 512);
        for (size_t t = o.i; t < fin; t++)
        {
            uint32_t a, b, c;
            if (prim == 4) { a = TerIndice(o.raw, 3 * t, idx32, endian); b = TerIndice(o.raw, 3 * t + 1, idx32, endian); c = TerIndice(o.raw, 3 * t + 2, idx32, endian); }
            else { const uint32_t q = t & 1; a = TerIndice(o.raw, t, idx32, endian); b = TerIndice(o.raw, t + 1 + q, idx32, endian); c = TerIndice(o.raw, t + 2 - q, idx32, endian); }
            if (a == b || b == c || a == c) continue;
            if (a < o.mn || b < o.mn || c < o.mn || a - o.mn >= o.nv || b - o.mn >= o.nv || c - o.mn >= o.nv) return 0;
            o.tri.push_back((uint16_t)a); o.tri.push_back((uint16_t)b); o.tri.push_back((uint16_t)c);
        }
        o.i = fin; if (fin == nt) { o.fase = 1; o.i = 0; o.pos.resize((size_t)o.nv * 3); for (int k = 0; k < 3; k++) { o.bmn[k] = 1e30f; o.bmx[k] = -1e30f; } }
        return 1;
    }
    case 1:
    {   // posiciones (de la memoria del juego; al acabar se comprueba la huella contra la copia de la zona fija)
        const size_t fin = std::min<size_t>(o.nv, o.i + 256);
        for (size_t v = o.i; v < fin; v++) for (int k = 0; k < 3; k++)
        {
            uint32_t w; std::memcpy(&w, g_base + o.a + v * 48 + 4 * k, 4); w = __builtin_bswap32(w); float f; std::memcpy(&f, &w, 4);
            if (!(f > -1e9f && f < 1e9f)) return 0;
            o.pos[3 * v + k] = f; o.bmn[k] = std::min(o.bmn[k], f); o.bmx[k] = std::max(o.bmx[k], f);
        }
        o.i = fin; if (fin == o.nv) { o.fase = o.g > 0 ? 10 : 2; o.i = 0; if (o.g > 0) TerAgrupaPrepara(o); else TerCuadrosPrepara(o); }
        return 1;
    }
    case 10:
    {   // 30HD: cuadro de cada vertice interior
        const size_t fin = std::min<size_t>(o.nv, o.i + 1024); const int gy = (int)(o.err.size() / o.gx);
        for (size_t v = o.i; v < fin; v++)
        {
            const float* p = &o.pos[3 * v];
            if (p[0] - o.bmn[0] < 16 || o.bmx[0] - p[0] < 16 || p[1] - o.bmn[1] < 16 || o.bmx[1] - p[1] < 16) continue;
            o.cual[v] = 1 + std::min(gy - 1, (int)((p[1] - o.bmn[1]) / o.g)) * o.gx + std::min(o.gx - 1, (int)((p[0] - o.bmn[0]) / o.g));
        }
        o.i = fin; if (fin == o.nv) { o.fase = 11; o.i = 0; }
        return 1;
    }
    case 11:
    {   // 30HD: cuadrica de cada cuadro = suma de los planos (por area) de los triangulos de sus vertices
        const size_t nt = o.tri.size() / 3, fin = std::min<size_t>(nt, o.i + 384);
        for (size_t t = o.i; t < fin; t++)
        {
            const uint32_t v[3] = {o.tri[3 * t] - o.mn, o.tri[3 * t + 1] - o.mn, o.tri[3 * t + 2] - o.mn};
            const float* A = &o.pos[3 * v[0]]; const float* B = &o.pos[3 * v[1]]; const float* C = &o.pos[3 * v[2]];
            double u[3], w[3]; for (int k = 0; k < 3; k++) { u[k] = (double)B[k] - A[k]; w[k] = (double)C[k] - A[k]; }
            double n[3] = {u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};
            const double l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]); if (!(l > 0)) continue;
            for (double& x : n) x /= l;
            const double d = -(n[0] * A[0] + n[1] * A[1] + n[2] * A[2]);
            const double q[10] = {n[0] * n[0], n[0] * n[1], n[0] * n[2], n[0] * d, n[1] * n[1], n[1] * n[2], n[1] * d, n[2] * n[2], n[2] * d, d * d};
            for (int j = 0; j < 3; j++) if (const uint32_t c = o.cual[v[j]]) { double* Q = &o.q[(size_t)(c - 1) * 10]; for (int k = 0; k < 10; k++) Q[k] += l * q[k]; }
        }
        o.i = fin; if (fin == nt) { o.fase = 12; o.i = 0; }
        return 1;
    }
    case 12:
    {   // 30HD: el vertice de cada cuadro con menos error
        const size_t fin = std::min<size_t>(o.nv, o.i + 1024);
        for (size_t v = o.i; v < fin; v++) if (const uint32_t c = o.cual[v])
        {
            const double* Q = &o.q[(size_t)(c - 1) * 10]; const double x = o.pos[3 * v], y = o.pos[3 * v + 1], z = o.pos[3 * v + 2];
            const double e = Q[0] * x * x + 2 * Q[1] * x * y + 2 * Q[2] * x * z + 2 * Q[3] * x + Q[4] * y * y + 2 * Q[5] * y * z + 2 * Q[6] * y + Q[7] * z * z + 2 * Q[8] * z + Q[9];
            if (e < o.err[c - 1]) { o.err[c - 1] = e; o.rep[c - 1] = (uint16_t)v; }
        }
        o.i = fin; if (fin == o.nv) { o.fase = 13; o.i = 0; o.w = 0; }
        return 1;
    }
    case 13:
    {   // 30HD: triangulos con los vertices elegidos, sin los que se quedan sin superficie (mismo orden)
        const size_t nt = o.tri.size() / 3, fin = std::min<size_t>(nt, o.i + 1024);
        for (size_t t = o.i; t < fin; t++)
        {
            uint16_t v[3]; for (int j = 0; j < 3; j++) { const uint32_t x = o.tri[3 * t + j] - o.mn, c = o.cual[x]; v[j] = (uint16_t)((c ? o.rep[c - 1] : x) + o.mn); }
            if (v[0] == v[1] || v[1] == v[2] || v[0] == v[2]) continue;
            std::memcpy(&o.tri[o.w], v, 6); o.w += 3;
        }
        o.i = fin;
        if (fin == nt)
        {
            static int na = 0; if (na++ < 24) std::fprintf(stderr, "[montes] cuadro %.0f: %zu -> %zu triangulos\n", o.g, nt, o.w / 3);
            if (!o.w) return 0;
            o.tri.resize(o.w); o.fase = 2; o.i = 0; TerCuadrosPrepara(o);
        }
        return 1;
    }
    case 2:
    {   // cuadro de cada triangulo (por el centro) y caja de cada cuadro (con todos sus vertices)
        const size_t nt = o.tri.size() / 3, fin = std::min<size_t>(nt, o.i + 512);
        const float ex = std::max(o.bmx[0] - o.bmn[0], 1e-3f), ey = std::max(o.bmx[1] - o.bmn[1], 1e-3f);
        for (size_t t = o.i; t < fin; t++)
        {
            const float* p[3]; for (int k = 0; k < 3; k++) p[k] = &o.pos[3 * (size_t)(o.tri[3 * t + k] - o.mn)];
            const int cx = std::min(N - 1, (int)(((p[0][0] + p[1][0] + p[2][0]) / 3 - o.bmn[0]) / ex * N)), cy = std::min(N - 1, (int)(((p[0][1] + p[1][1] + p[2][1]) / 3 - o.bmn[1]) / ey * N));
            const uint16_t q = (uint16_t)(std::max(cy, 0) * N + std::max(cx, 0)); o.cel[t] = q; TerCel& c = o.c[q]; c.n += 3;
            for (int v = 0; v < 3; v++) for (int k = 0; k < 3; k++) { c.mn[k] = std::min(c.mn[k], p[v][k]); c.mx[k] = std::max(c.mx[k], p[v][k]); }
        }
        o.i = fin;
        if (fin == nt) { o.fase = 3; o.i = 0; o.pon.resize(o.c.size()); uint32_t s = 0; for (size_t q = 0; q < o.c.size(); q++) { o.c[q].first = s; o.pon[q] = s; s += o.c[q].n; } o.sal.resize(o.tri.size()); }
        return 1;
    }
    case 3:
    {   // indices agrupados por cuadro, en el orden original dentro de cada uno
        const size_t nt = o.tri.size() / 3, fin = std::min<size_t>(nt, o.i + 1024);
        for (size_t t = o.i; t < fin; t++) { uint32_t& d = o.pon[o.cel[t]]; std::memcpy(&o.sal[d], &o.tri[3 * t], 6); d += 3; }
        o.i = fin; if (fin == nt) { o.fase = 4; o.i = 0; }
        return 1;
    }
    case 4:
    {   // buscar hueco y subir la lista a trozos de 8 KB
        static const int nr = std::min((int)kTerRanuras, std::max(2, TerEnv("OBLIVION_TERRENOCUADROS_RANURAS", kTerRanuras)));
        if (o.ranura < 0)
        {
            for (int k = 0; k < nr && o.ranura < 0; k++) if (TerLibre(k)) o.ranura = k;
            if (o.ranura < 0)
            {   // lleno: se suelta la que lleva mas sin dibujarse (se podra usar cuando su valla se cumpla)
                bool pendiente = false; for (int k = 0; k < nr; k++) pendiente |= !g_terH[k].ocupado;
                if (!pendiente)
                {
                    auto v = g_ter.end(); for (auto e = g_ter.begin(); e != g_ter.end(); ++e) if (e->second.usado + 4 < g_frameNo && (v == g_ter.end() || e->second.usado < v->second.usado)) v = e;
                    if (v != g_ter.end()) { TerSuelta(v->second.ranura); g_ter.erase(v); g_terN.desalojos++; }
                }
                return 2;
            }
            g_terH[o.ranura].ocupado = true;
        }
        const size_t bytes = o.sal.size() * 2, fin = std::min<size_t>(bytes, o.i + 8192);
        std::memcpy(g_terMap + (size_t)o.ranura * kTerRanura + o.i, (const uint8_t*)o.sal.data() + o.i, fin - o.i);
        o.i = fin; if (fin == bytes) o.fase = 5;
        return 1;
    }
    default:
    {
        const auto it = g_vbPers.find(((uint64_t)o.a << 32) | ((uint64_t)o.id.nDw << 2) | 2u);
        if (it == g_vbPers.end() || it->second.off == ~0u || VbHash(o.a, o.id.nDw) != it->second.hash) return 0;   // los vertices han cambiado
#ifndef __SWITCH__
        if (TerModo() == 2 && !(o.g > 0)) TerCompara(o, isrc);   // 30HD: agrupada no es la misma lista
#endif
        TerE& e = g_ter[o.k]; e.id = o.id; e.ranura = o.ranura; e.usado = g_frameNo; e.total = (uint32_t)o.sal.size(); e.c = o.c;
        o.on = false; o.ranura = -1; g_terN.hechas++; g_terFallo.erase(o.k);
        return 1;
    }
    }
}
static void TerInforme()
{
    static uint32_t lf = 0; const uint32_t cada = TerModo() == 2 ? 120 : 600;
    if (g_frameNo - lf < cada) return;
    const double fot = g_frameNo - lf; lf = g_frameNo;
    std::fprintf(stderr, "[terreno] %.0f fotogramas: %.1f dibujos/fot, %.1f -> %.1f mil triangulos/fot, %.1f tramos por dibujo, %.2f dibujos/fot vacios; sin copia lista %ld, copias %ld, desalojos %ld, en memoria %zu; preparar %.3f ms/fot (max %.3f; paso max %.3f en fase %d), fallos %ld, no aptas %ld, probar cajas %.1f us/dibujo\n",
                 fot, g_terN.dib / fot, g_terN.triAntes / fot / 1000, g_terN.triDesp / fot / 1000, g_terN.dib ? (double)g_terN.tramos / g_terN.dib : 0.0, g_terN.fuera0 / fot, g_terN.sinListo, g_terN.hechas, g_terN.desalojos, g_ter.size(),
                 g_terN.msPrep / fot, g_terN.msPrepMax, g_terN.msPaso, g_terN.fasePaso, g_terN.fallos, g_terN.noApta, g_terN.dib ? g_terN.msCorta * 1000 / g_terN.dib : 0.0);
    if (TerModo() == 2) std::fprintf(stderr, "[terreno] AUDITORIA: %ld dibujos con descartes, %.0f mil triangulos descartados probados, %llu PIXELES PERDIDOS, %ld listas distintas (acumulado)\n", g_terN.audDib, g_terN.audTri / 1000.0, (unsigned long long)g_terN.audPx, g_terN.listaMal);
    g_terN.dib = g_terN.triAntes = g_terN.triDesp = g_terN.tramos = g_terN.sinListo = g_terN.hechas = g_terN.fuera0 = g_terN.desalojos = g_terN.fallos = g_terN.noApta = 0; g_terN.msPrep = g_terN.msPrepMax = g_terN.msPaso = g_terN.msCorta = 0;
}
// Decide los tramos visibles de este dibujo. false: dibujar como siempre.
static bool TerrenoCorta(const uint32_t* regs, const VsObj& V, const VcbData& d, const IdxSrc& isrc, uint64_t clave, const uint8_t* raw, uint32_t minIdx, uint32_t maxIdx, TerDib& s)
{
    if (!TerModo() || V.hash != 0xB27E8EA9u || isrc.n < kTerMinTri * 3 || !raw) return false;
    TerInforme();
    if (!g_vbUseArena || !TerBufer() || V.slots.size() != 1 || V.slots[0].k != 95 || V.slots[0].stride != 12 || V.slots[0].lo != 0) return false;
    if ((regs[0x2200] & 6) != 6 || (regs[0x2201] & 0x1FFF1FFF) != 0x00010001u) return false;   // solo opaco con profundidad: el orden no cuenta
    const uint32_t vte = d.m[0], fc0 = regs[0x4800 + 2 * 95], fc1 = regs[0x4801 + 2 * 95];
    if ((vte & 0x700u) != 0x400u || (fc1 & 3) != 2 || maxIdx < minIdx || maxIdx >= 65536) return false;
    int64_t lo = (int64_t)minIdx * 12, hi = (int64_t)maxIdx * 12 + V.slots[0].hi; VbRecorta(lo, hi, fc1);
    if (lo != (int64_t)minIdx * 12 || hi <= lo) return false;
    const uint32_t a = Phys(fc0 & ~3u) + (uint32_t)lo * 4, nDw = (uint32_t)(hi - lo);
    const uint32_t nv = (nDw + 11) / 12;
    if (nv < maxIdx - minIdx + 1) return false;
    const TerId id{(uint32_t)isrc.off, (uint32_t)(d.sl[4 * 95] + lo), nDw, g_idxReset, g_vbPReset};
    // 30HD: el reflejo (superficie de 256x256) lleva su cuadro; si es distinto del principal, su copia aparte (a es multiplo de 4)
    const bool reflejo = regs[0x2000] == 0x04000140u;
    const TerClave k{clave, a | (reflejo && TerMontes(true) != TerMontes(false) ? 1u : 0u)};
    if (g_terFot != g_frameNo) { g_terN.msPrep += g_terGastado; g_terN.msPrepMax = std::max(g_terN.msPrepMax, g_terGastado); g_terGastado = 0; g_terFot = g_frameNo; }
    auto it = g_ter.find(k);
    static const int caduca = TerEnv("OBLIVION_TERRENOCUADROS_CADUCA", 0);
    if (caduca > 0)
    {   // (prueba) todas las copias caducan cada tanto
        static uint32_t lc = 0;
        if (g_frameNo - lc >= (uint32_t)caduca) { lc = g_frameNo; for (auto& x : g_ter) TerSuelta(x.second.ranura); g_ter.clear(); it = g_ter.end(); }
    }
    if (it != g_ter.end() && !(it->second.id == id)) { TerSuelta(it->second.ranura); g_ter.erase(it); it = g_ter.end(); }
    if (it == g_ter.end())
    {   // no hay copia: se va haciendo (una cada vez, con presupuesto por fotograma) y mientras se dibuja como siempre
        TerObra& o = g_terO;
        if (o.on && (g_frameNo - o.visto > 4 || (o.k == k && !(o.id == id)))) TerDejaObra();   // si deja de dibujarse, pasa a otra
        const auto f = g_terFallo.find(k);
        const bool noApta = f != g_terFallo.end() && f->second.first == id && f->second.second >= 2;
        g_terN.noApta += noApta;
        if (!o.on && !noApta)
        {
            const uint32_t prim = (uint32_t)(clave >> 3) & 15, nidx = (uint32_t)(clave >> 7) & 0x1FFFFFF;
            const uint32_t nt = prim == 4 ? nidx / 3 : nidx - 2;
            if ((prim == 4 || prim == 6) && nidx >= 3 && nt <= kTerMaxTri && ((clave & 4) || !(nidx & 1) || (clave & 3) < 2) && GuestIsCommitted(a) && GuestIsCommitted(a + 4 * nDw - 4))
            { o.on = true; o.g = TerMontes(reflejo); o.k = k; o.id = id; o.a = a; o.nv = maxIdx - minIdx + 1; o.mn = minIdx; o.fase = 0; o.i = 0; o.ranura = -1; o.tri.clear(); o.tri.reserve((size_t)nt * 3); }
            else { static int nr = 0; if (nr++ < 8) std::fprintf(stderr, "[terreno] sin copia posible: prim %u, %u indices, endian %u\n", prim, nidx, (unsigned)(clave & 7)); }
        }
        if (o.on && o.k == k)
        {
            o.visto = g_frameNo; o.raw = raw;
            static const double tope = TerEnv("OBLIVION_TERRENOCUADROS_US", 250) / 1000.0;
            while (o.on && g_terGastado < tope)
            {
                const int fase = o.fase; const auto t0 = RClk::now();
                const int r = TerPaso(isrc);
                const double ms = std::chrono::duration<double, std::milli>(RClk::now() - t0).count();
                g_terGastado += ms; if (ms > g_terN.msPaso) { g_terN.msPaso = ms; g_terN.fasePaso = fase; }
                if (r == 2) break;
                if (r == 0)
                {
                    auto& x = g_terFallo[k]; if (x.first == o.id) x.second++; else x = {o.id, 1};
                    g_terN.fallos++; TerDejaObra();
                    static int na = 0; if (na++ < 8) std::fprintf(stderr, "[terreno] copia fallida en la fase %d (vertices %u, intento %d)\n", fase, o.a, x.second);
                }
            }
            it = g_ter.find(k);
        }
        if (it == g_ter.end()) { g_terN.sinListo++; return false; }
    }
    const auto t0 = RClk::now();
    TerE& e = it->second; e.usado = g_frameNo;
    // planos del recorte en coordenadas del objeto: la pantalla es gl = c.xy * escala + w * despl (lo que hace el sombreador)
    const float* c = (const float*)(regs + 0x4000);
    const float H = d.p1[3] > 0 ? d.p1[3] : 720.0f;
    const float sx = (vte & 1) ? d.p0[0] : 1.0f, ox = ((vte & 2) ? d.p0[1] : 0.0f) + d.p1[2], sy = (vte & 4) ? d.p0[2] : 1.0f, oy = ((vte & 8) ? d.p0[3] : 0.0f) + d.p1[2];
    float P[5][4];
    for (int k4 = 0; k4 < 4; k4++)
    {
        const float w = c[12 + k4], X = c[k4] * sx / 640.0f + w * (ox / 640.0f - 1.0f), Y = c[4 + k4] * sy / (H / 2) + w * (oy / (H / 2) - 1.0f);
        P[0][k4] = w - X; P[1][k4] = w + X; P[2][k4] = w - Y; P[3][k4] = w + Y; P[4][k4] = w;   // dentro: >= 0
    }
    const float baja = c[4 * 255 + 2];
    static const float rompe = [] { const char* e2 = std::getenv("OBLIVION_TERRENOCUADROS_ROMPE"); return e2 ? (float)std::atof(e2) : 1.0f; }();
    if (!(baja > -1e5f && baja < 1e5f)) return false;
    s.n = s.nFuera = 0; s.total = 0; s.off = (size_t)e.ranura * kTerRanura;
    const uint32_t hueco = 3 * 256;   // tramos separados por menos de 256 triangulos se juntan
    for (const TerCel& q : e.c)
    {
        if (!q.n) continue;
        float m[3], h[3];
        for (int i = 0; i < 3; i++) { float mn = q.mn[i], mx = q.mx[i]; if (i == 2) { mn -= std::max(baja, 0.0f); mx += std::max(-baja, 0.0f); } m[i] = 0.5f * (mn + mx); h[i] = (0.5f * (mx - mn) + 1.0f) * rompe; }
        bool fuera = false;
        for (int p = 0; p < 5 && !fuera; p++)
        {
            const float* L = P[p];
            float max = L[3], mag = std::fabs(L[3]);
            for (int i = 0; i < 3; i++) { max += L[i] * m[i] + std::fabs(L[i]) * h[i]; mag += std::fabs(L[i]) * (std::fabs(m[i]) + h[i]); }
            fuera = max < -1e-5f * mag;
        }
        if (fuera) { s.firstF[s.nFuera] = (int)q.first; s.countF[s.nFuera] = (int)q.n; s.nFuera++; continue; }
        if (s.n && q.first - (uint32_t)(s.first[s.n - 1] + s.count[s.n - 1]) <= hueco) s.count[s.n - 1] = (int)(q.first + q.n - s.first[s.n - 1]);
        else { s.first[s.n] = (int)q.first; s.count[s.n] = (int)q.n; s.n++; }
    }
    for (int i = 0; i < s.n; i++) s.total += (uint32_t)s.count[i];
    g_terN.dib++; g_terN.triAntes += (long)(isrc.n / 3); g_terN.triDesp += s.total / 3; g_terN.tramos += s.n; g_terN.fuera0 += !s.n;
    g_terN.msCorta += std::chrono::duration<double, std::milli>(RClk::now() - t0).count();
    return true;
}
static void TerrenoPinta(const TerDib& s)
{
    if (!s.n) return;
#ifdef __SWITCH__
    if (::dkc::Enabled()) { ::dkgl::DrawRangos(GL_UNSIGNED_SHORT, (const void*)(uintptr_t)s.off, s.first, s.count, s.n); return; }
#endif
    for (int i = 0; i < s.n; i++) glDrawElements(GL_TRIANGLES, s.count[i], GL_UNSIGNED_SHORT, (const void*)(uintptr_t)(s.off + 2 * (size_t)s.first[i]));
}
#ifndef __SWITCH__
// (auditoria) lo descartado, sin escribir nada y sin prueba de profundidad ni plantilla: no puede salir ni un pixel
static void TerrenoAudita(const TerDib& s, uint32_t vs)
{
    if (!s.nFuera) return;
    GLint zf = 0, st = 0; glGetIntegerv(0x0B74 /*GL_DEPTH_FUNC*/, &zf); glGetIntegerv(0x0B90 /*GL_STENCIL_TEST*/, &st);
    const uint32_t cm = g_gc.colorMask; const bool dm = g_gc.depthMask != 0;
    GcColorMask(0); GcDepthMask(false); glDepthFunc(GL_ALWAYS); if (st) glDisable(GL_STENCIL_TEST);
    static GLuint q = 0; if (!q) glGenQueries(1, &q);
    glBeginQuery(GL_SAMPLES_PASSED, q);
    for (int i = 0; i < s.nFuera; i++) { glDrawElements(GL_TRIANGLES, s.countF[i], GL_UNSIGNED_SHORT, (const void*)(uintptr_t)(s.off + 2 * (size_t)s.firstF[i])); g_terN.audTri += s.countF[i] / 3; }
    glEndQuery(GL_SAMPLES_PASSED);
    uint64_t n = 0; glGetQueryObjectui64v(q, GL_QUERY_RESULT, &n);
    GcColorMask(cm); GcDepthMask(dm); glDepthFunc((GLenum)zf); if (st) glEnable(GL_STENCIL_TEST);
    g_terN.audDib++; g_terN.audPx += n;
    static int av = 0; if (n && av++ < 20) std::fprintf(stderr, "[terreno] AUDITORIA FALLO: fotograma %u vs %08X: %llu pixeles en lo descartado (%d cuadros fuera)\n", g_frameNo, vs, (unsigned long long)n, s.nFuera);
}
#endif
