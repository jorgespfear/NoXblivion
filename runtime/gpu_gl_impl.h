// Ruta de GPU (OpenGL) del renderizador: se incluye dentro de gpu_soft.cpp (comparte Tex, Texel, Vtx...).
// Los vertices se siguen ejecutando en la CPU (con el intérprete que ya funciona); los triángulos ya recortados pasan a OpenGL,
// que rasteriza, prueba profundidad, mezcla y ejecuta el shader de píxeles. El shader de píxeles se INTERPRETA en la GPU
// (un único programa GLSL que lee el microcódigo Xenos de un búfer uniforme), con la misma lógica que el intérprete de la CPU.
// El contexto se crea sin ventana (EGL). Se activa con OBLIVION_RENDER=gl.
namespace glr
{
inline uint32_t HashV(const std::vector<uint32_t>& v) { uint32_t h = 2166136261u; for (uint32_t x : v) h = (h ^ x) * 16777619u; return h; }
#define X(ret, name, args) ret (*name) args = nullptr;
GLFN_LIST(X)
void (*glBufferStorage_)(GLenum, GLsizeiptr, const void*, GLbitfield) = nullptr;   // 23BJ: opcional (ARB_buffer_storage)
#undef X

bool g_want = false, g_tried = false, g_ok = false;
static const bool kStencil = [] { const char* e = std::getenv("OBLIVION_STENCIL"); return !(e && std::atoi(e) == 0); }();
GLuint g_prog = 0, g_vao = 0, g_vbo = 0, g_ubo = 0, g_uboCode = 0, g_fbo = 0, g_colorTex = 0, g_depthTex = 0, g_dummy[2] = {0, 0}, g_samp[16] = {};
GLint g_locN = -1, g_locSwz = -1;
const int kMaxAttr = 15;   // interpolantes que se pasan a OpenGL (la posicion ocupa el atributo 0)
uint32_t g_codeHash = 0; size_t g_codeSize = 0;
std::vector<float> g_vb;
std::vector<uint32_t> g_ib;
// anillo de constantes: cada dibujo escribe en un trozo distinto para no esperar a que la GPU termine el anterior
const size_t kUboStep = 4352, kUboRing = 4352 * 640;
long g_nVsGpu = 0;   // 22AM: dibujos con los vertices en la GPU
bool g_scissorOn = false;
// 23AX: presentacion directa en la ventana (superficie EGL sobre la ventana X11 de SDL); sin leer el fotograma por la CPU
void* g_eglDpy = nullptr; void* g_eglCfg = nullptr; void* g_eglCtx = nullptr; void* g_eglPb = nullptr; void* g_eglWin = nullptr;
void* (*p_eglCreateWindowSurface)(void*, void*, uintptr_t, const int*) = nullptr;
unsigned (*p_eglSwapBuffers)(void*, void*) = nullptr; unsigned (*p_eglSwapInterval)(void*, int) = nullptr;
unsigned (*p_eglMakeCurrent)(void*, void*, void*, void*) = nullptr; unsigned (*p_eglQuerySurface)(void*, void*, int, int*) = nullptr;
bool g_cfgWindow = false;
void* (*p_eglCreateContext)(void*, void*, void*, const int*) = nullptr; void* (*p_eglCreatePbufferSurface)(void*, void*, const int*) = nullptr;
inline void ScissorOff() { if (g_scissorOn) { glDisable(GL_SCISSOR_TEST); g_scissorOn = false; } }   // los blits y borrados no deben recortarse
// 29CS: cache del estado GL de los dibujos: no se repite una llamada si el valor no ha cambiado. OBLIVION_GLCACHE=0 la desactiva.
static const bool kGlCache = [] { const char* e = std::getenv("OBLIVION_GLCACHE"); return !(e && std::atoi(e) == 0); }();
struct GlCache { GLuint prog = ~0u, tbo = ~0u; int depthTest = -1, depthMask = -1, stencilTest = -1, blend = -1, clip = -1, vsAttr = 0; GLenum depthFunc = 0;
                 uint32_t colorMask = ~0u, blendKey = ~0u; uint64_t stencilKey = ~0ull; bool samp[16] = {}; };
GlCache g_gc;
inline void GcProg(GLuint p) { if (!kGlCache || g_gc.prog != p) { glUseProgram(p); g_gc.prog = p; } }
inline void GcCap(GLenum cap, int& cur, bool on) { if (!kGlCache || cur != (int)on) { if (on) glEnable(cap); else glDisable(cap); cur = on; } }
inline void GcColorMask(uint32_t cm) { if (!kGlCache || g_gc.colorMask != cm) { glColorMask(cm & 1, (cm >> 1) & 1, (cm >> 2) & 1, (cm >> 3) & 1); g_gc.colorMask = cm; } }
inline void GcDepthMask(bool m) { if (!kGlCache || g_gc.depthMask != (int)m) { glDepthMask(m ? GL_TRUE : GL_FALSE); g_gc.depthMask = m; } }
inline void GcClip(bool on)
{
    if (kGlCache && g_gc.clip == (int)on) return;
    if (on) { glEnable(GL_CLIP_DISTANCE0); glEnable(GL_CLIP_DISTANCE0 + 1); glEnable(GL_CLIP_DISTANCE0 + 2); }
    else { glDisable(GL_CLIP_DISTANCE0); glDisable(GL_CLIP_DISTANCE0 + 1); glDisable(GL_CLIP_DISTANCE0 + 2); }
    g_gc.clip = on;
}
std::chrono::steady_clock::time_point g_sceneT0{};
void InitVS();
size_t g_uboOff = 0;
GLuint g_ibo = 0;
std::string g_renderer;
double g_tbDxt = 0, g_tbChk = 0, g_tbTexel = 0, g_tbUp = 0; long g_tbNew = 0, g_tbNewDxt = 0; uint64_t g_tbBytes = 0;   // 29IB: desglose del coste de las texturas nuevas
long g_nDrawGL = 0; double g_msGL = 0, g_msVert = 0, g_msTex = 0, g_msRead = 0, g_msResolve = 0, g_msGeom = 0, g_msState = 0, g_msSubmit = 0, g_msFlush = 0; long g_nTris = 0; double g_sProg = 0, g_sUbo = 0, g_sTex = 0, g_sOut = 0;
bool g_dirty = false;   // hay dibujos en la GPU que aun no se han leido

// ---- Texturas ------------------------------------------------------------------------------
struct TKey
{
    uint32_t base, w, h, pitch, fmt, endian, tiled;
    bool operator<(const TKey& o) const
    {
        return std::tie(base, w, h, pitch, fmt, endian, tiled) < std::tie(o.base, o.w, o.h, o.pitch, o.fmt, o.endian, o.tiled);
    }
};
struct TEnt { GLuint id = 0; uint32_t hash = 0; uint32_t addr = 0, bytes = 0; size_t mem = 0; uint32_t lastFrame = 0xFFFFFFFFu, checked = 0, stable = 0; bool mips = false; uint32_t fastW = 0, fastH = 0; bool swzRed = false; };   // 29HC: swzRed = quedo con el swizzle (r,r,r,r) de DXT5A
// 23AW: mipmaps para las texturas leidas de memoria (la GPU leia siempre el nivel 0: lento y con parpadeo a lo lejos). OBLIVION_MIPS=0 lo quita.
const bool g_mips = [] { const char* e = std::getenv("OBLIVION_MIPS"); return !(e && std::atoi(e) == 0); }();
bool g_lastMips = false;
uint32_t g_frameNo = 0;
uint32_t g_texGen = 1;   // 29FT: sube cada vez que se crea, borra o rehace una textura o copia de resolve (invalida la cache por unidad)
const char* g_failWhy = nullptr;   // 24CM: ultimo motivo por el que un dibujo GL devolvio false
// 23BJ: anillos por fotograma (4 buferes fijos que rotan con cada fotograma, escritos sin sincronizar, como los vertices) para
// indices y constantes. Antes cada dibujo hacia glBufferData de los indices (bufer nuevo cada vez) y glBufferSubData de las
// constantes con re-creacion del bufer al llenarse: con ~800 dibujos por fotograma el driver d3d12 tardaba ~35 ms en el envio.
// OBLIVION_RINGS=0 vuelve a lo anterior.
const bool g_rings = [] { const char* e = std::getenv("OBLIVION_RINGS"); return !(e && std::atoi(e) == 0); }();
// 24BU: vallas para los anillos por fotograma: antes de reutilizar un bufer se espera a que la GPU haya terminado el fotograma
// que lo uso (sin glFlush periodicos la GPU puede ir varios fotogramas por detras y se pisaban vertices en uso: geometria
// estirada a ratos). OBLIVION_RINGFENCE=0 lo quita.
static void RingRotate(GLsync* fences, int prev, int next)
{
    static const bool on = [] { const char* e = std::getenv("OBLIVION_RINGFENCE"); return !(e && std::atoi(e) == 0); }();
    if (!on) return;
    if (fences[prev]) glDeleteSync(fences[prev]);
    fences[prev] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (fences[next])
    {
        auto tw0 = std::chrono::steady_clock::now();
        GLenum r = glClientWaitSync(fences[next], GL_SYNC_FLUSH_COMMANDS_BIT, 200000000ull);
        {   // 29EH: espera por anillo (se identifica por su tabla de vallas)
            static std::map<const void*, double> w; static std::map<const void*, long> nr; static long tot = 0;
            w[fences] += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tw0).count(); nr[fences]++;
            if (++tot % 480 == 0) { std::fprintf(stderr, "[gl] esperas de los anillos (ultimas 480 rotaciones):"); int i = 0; for (auto& e : w) std::fprintf(stderr, " anillo%d=%.0f ms/%ld", i++, e.second, nr[e.first]); std::fprintf(stderr, "\n"); w.clear(); nr.clear(); }
        }
        static long nwait = 0; if (r == 0x911B /*TIMEOUT_EXPIRED*/ || r == 0x911C /*CONDITION_SATISFIED*/) { if (++nwait % 600 == 1) std::fprintf(stderr, "[gl] anillo: la GPU iba por detras (%ld esperas)\n", nwait); }
        glDeleteSync(fences[next]); fences[next] = nullptr;
    }
}
struct FrameRing
{
    GLenum tgt = 0; GLuint b[4] = {}; size_t cap = 0, off = 0; uint32_t frame = 0xFFFFFFFFu; int cur = 0; bool ok = false;
    GLsync fence[4] = {};
    uint8_t* map[4] = {};   // 23BJ: mapeo persistente (memoria visible por la CPU: sin copia ni barreras por dibujo en d3d12)
    void Init(GLenum t, size_t c)
    {
        tgt = t; cap = c; glGenBuffers(4, b);
        static const bool persist = [] { const char* e = std::getenv("OBLIVION_PERSIST"); return !(e && std::atoi(e) == 0); }();
        for (int i = 0; i < 4; i++)
        {
            glBindBuffer(t, b[i]);
            if (persist && glBufferStorage_)
            {
                const GLbitfield fl = 0x0002 /*WRITE*/ | 0x0040 /*PERSISTENT*/ | 0x0080 /*COHERENT*/;
                glBufferStorage_(t, (GLsizeiptr)c, nullptr, fl);
                map[i] = (uint8_t*)glMapBufferRange(t, 0, (GLsizeiptr)c, fl);
            }
            else glBufferData(t, (GLsizeiptr)c, nullptr, GL_DYNAMIC_DRAW);
        }
        if (persist && glBufferStorage_) for (int i = 0; i < 4; i++) if (!map[i]) { std::fprintf(stderr, "[gl] mapeo persistente fallido\n"); }
        ok = glGetError() == GL_NO_ERROR;
        for (int i = 0; i < 4 && ok; i++) if (persist && glBufferStorage_ && !map[i]) ok = false;
    }
    // copia los datos y devuelve su desplazamiento en Buf() (o SIZE_MAX si no cabe / no se puede)
    size_t Put(const void* data, size_t n, size_t align)
    {
        if (!ok) return SIZE_MAX;
        if (frame != g_frameNo) { frame = g_frameNo; int nx = (cur + 1) & 3; RingRotate(fence, cur, nx); cur = nx; off = 0; }
        size_t o = (off + align - 1) & ~(align - 1);
        if (o + n > cap) return SIZE_MAX;
        if (map[cur]) { std::memcpy(map[cur] + o, data, n); off = o + n; return o; }
        glBindBuffer(tgt, b[cur]);
        void* p = glMapBufferRange(tgt, (GLintptr)o, (GLsizeiptr)n, GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT);
        if (!p) return SIZE_MAX;
        std::memcpy(p, data, n); glUnmapBuffer(tgt);
        off = o + n;
        return o;
    }
    // 29CR: reserva n bytes y devuelve el puntero (solo con mapeo persistente) para escribirlos directamente
    size_t Reserve(size_t n, size_t align, uint8_t** out)
    {
        if (!ok) return SIZE_MAX;
        if (frame != g_frameNo) { frame = g_frameNo; int nx = (cur + 1) & 3; RingRotate(fence, cur, nx); cur = nx; off = 0; }
        size_t o = (off + align - 1) & ~(align - 1);
        if (o + n > cap || !map[cur]) return SIZE_MAX;
        *out = map[cur] + o; off = o + n; return o;
    }
    GLuint Buf() const { return b[cur]; }
};
FrameRing g_ringIdx, g_ringVcb, g_ringPcb;
static void InitRings()
{
    static bool done = false; if (done || !g_rings) return; done = true;
    g_ringIdx.Init(GL_ELEMENT_ARRAY_BUFFER, 24u << 20);
    g_ringVcb.Init(GL_UNIFORM_BUFFER, 5888u * 3000);
    g_ringPcb.Init(GL_UNIFORM_BUFFER, 4352u * 3000);
    std::fprintf(stderr, "[gl] anillos por fotograma para indices y constantes: %s%s\n", g_ringIdx.ok && g_ringVcb.ok && g_ringPcb.ok ? "activos" : "FALLO (se usa el metodo anterior)", g_ringIdx.map[0] ? " (mapeo persistente)" : "");
}
// 29FL: cache de indices ENTRE fotogramas. Cada dibujo leia sus indices de la memoria del juego, los convertia (orden de bytes, tiras ->
// lista de triangulos), buscaba el menor y el mayor y los copiaba al anillo del fotograma: ~1 millon de triangulos por fotograma, unos
// 14 ms del hilo de la GPU, casi siempre las mismas mallas. Ahora la lista convertida se guarda una vez en un bufer propio de la GPU
// (16 bits si cabe) junto con una copia de los bytes originales; en cada dibujo se comparan los bytes (memcmp: exacto, sin riesgo de
// triangulos rotos) y, si coinciden, se dibuja desde el bufer guardado. Los que cambian a menudo (3 veces) siguen por el anillo.
// Cuando se llena, se espera a la GPU y se vacia entero. OBLIVION_IDXCACHE=0 lo quita.
struct IdxCacheE { uint32_t off, n, mn, mx, rawOff, rawN; uint8_t changes; bool dyn, u16; };
std::unordered_map<uint64_t, IdxCacheE> g_idxCache;
GLuint g_idxArena = 0; uint8_t* g_idxMap = nullptr; size_t g_idxCap = 0, g_idxOff = 0;
std::vector<uint8_t> g_idxRaw; size_t g_idxRawOff = 0;
long g_idxHit = 0, g_idxMiss = 0, g_idxReset = 0, g_idxDynN = 0, g_idxFull = 0;
struct IdxSrc { GLuint buf; size_t off; size_t n; bool u16; };
const IdxSrc* g_idxSrc = nullptr;   // si no es nulo, DrawVS dibuja con estos indices en vez de copiar el vector
bool IdxCacheOn()
{
    static int st = -1;
    if (st >= 0) return st == 1;
    st = 0;
    const char* e = std::getenv("OBLIVION_IDXCACHE"); if (e && std::atoi(e) == 0) return false;
    if (!glBufferStorage_) return false;
    g_idxCap = 32u << 20;   // 29GG: 32 (uso maximo visto: 15 MB)
    glGenBuffers(1, &g_idxArena); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_idxArena);
    const GLbitfield fl = 0x0002 | 0x0040 | 0x0080;   // WRITE | PERSISTENT | COHERENT
    glBufferStorage_(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)g_idxCap, nullptr, fl);
    g_idxMap = (uint8_t*)glMapBufferRange(GL_ELEMENT_ARRAY_BUFFER, 0, (GLsizeiptr)g_idxCap, fl);
    if (!g_idxMap) { std::fprintf(stderr, "[gl] cache de indices: sin mapeo persistente, desactivada\n"); return false; }
    g_idxRaw.resize(16u << 20);
    std::fprintf(stderr, "[gl] cache de indices entre fotogramas: %zu MB en la GPU, %zu MB de copia\n", g_idxCap >> 20, g_idxRaw.size() >> 20);
    st = 1; return true;
}
void IdxCacheReset()
{
    glFinish();   // la GPU no debe estar leyendo nada del bufer que se va a reescribir
    g_idxCache.clear(); g_idxOff = 0; g_idxRawOff = 0; g_idxReset++;
}
double g_sHash = 0, g_sLoad = 0; long g_nHash = 0;
std::map<TKey, TEnt> g_tex;
size_t g_texMem = 0;
// 29GG: suelta las texturas que llevan mas tiempo sin usarse. La cache no soltaba ninguna hasta 1500 MB (cifra del PC): en la Switch, con
// cambios de zona, llego a 790 MB y deko3d no pudo registrar otra imagen (cierre 2359-0001 al abrir el inventario). Tope: 560 MB en la
// Switch, 1400 en el PC (OBLIVION_TEXMAX=<MB>); solo las no usadas en los ultimos 120 fotogramas. Ademas, si al monticulo le quedan
// menos de 300 MB, suelta 120 MB mas.
static void EvictTextures()
{
#ifdef __SWITCH__
    static const size_t kMax = [] { const char* e = std::getenv("OBLIVION_TEXMAX"); return (size_t)(e ? std::max(32, std::atoi(e)) : 560) << 20; }();
#else
    static const size_t kMax = [] { const char* e = std::getenv("OBLIVION_TEXMAX"); return (size_t)(e ? std::max(32, std::atoi(e)) : 1400) << 20; }();
#endif
    if (g_frameNo % 20) return;
    const bool low = g_frameNo % 60 == 0 && ::SwHeapLow();
    if (g_texMem <= kMax && !low) return;
    size_t goal = kMax - kMax / 8; if (low) goal = std::min(goal, g_texMem > (120u << 20) ? g_texMem - (120u << 20) : 0);
    std::vector<std::pair<uint32_t, TKey>> v;
    for (auto& e : g_tex) if (e.second.lastFrame != 0xFFFFFFFFu && e.second.lastFrame + 120 < g_frameNo) v.push_back({e.second.lastFrame, e.first});
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first < b.first; });
    const size_t m0 = g_texMem; int n = 0;
    for (auto& x : v)
    {
        if (g_texMem <= goal) break;
        auto it = g_tex.find(x.second); if (it == g_tex.end()) continue;
        if (it->second.id) glDeleteTextures(1, &it->second.id);
        g_texMem -= std::min(g_texMem, it->second.mem); g_tex.erase(it); n++;
    }
    if (n) { g_texGen++; static int nl = 0; if (nl++ < 60) std::fprintf(stderr, "[gl] texturas soltadas: %d (%zu -> %zu MB, tope %zu%s), quedan %zu\n", n, m0 >> 20, g_texMem >> 20, kMax >> 20, low ? ", poca memoria" : "", g_tex.size()); }
} void TexEvictNow(size_t want, uint32_t age) /* 29GN: poca memoria a mitad de fotograma (carga de una zona): suelta "want" bytes de las no usadas en los ultimos "age" fotogramas (la llaman dkgl y dk_core) */ { std::vector<std::pair<uint32_t, TKey>> v; for (auto& e : g_tex) if (e.second.lastFrame != 0xFFFFFFFFu && e.second.lastFrame + age < g_frameNo) v.push_back({e.second.lastFrame, e.first}); std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first < b.first; }); const size_t m0 = g_texMem; size_t n = 0; for (auto& x : v) { if (m0 - g_texMem >= want) break; auto it = g_tex.find(x.second); if (it == g_tex.end()) continue; if (it->second.id) glDeleteTextures(1, &it->second.id); g_texMem -= std::min(g_texMem, it->second.mem); g_tex.erase(it); n++; } if (n) g_texGen++; std::fprintf(stderr, "[gl] texturas soltadas a mitad de fotograma %u: %zu (%zu -> %zu MB), quedan %zu\n", g_frameNo, n, m0 >> 20, g_texMem >> 20, g_tex.size()); } static const bool kTexEvictHook = (::g_lowMemEvict = TexEvictNow, true);

uint32_t TexBytes(const Tex& t)
{
    uint32_t fmt = t.format;
    bool dxt = fmt == 18 || fmt == 19 || fmt == 20 || fmt == 49 || fmt == 59;
    uint32_t pw = std::max(t.pitchTexels, t.w); pw = (pw + 31) & ~31u;
    uint32_t ph = (t.h + 31) & ~31u;
    if (t.packX || t.packY) { pw = std::max(pw, 128u); ph = std::max(ph, 128u); }   // el tile empaquetado ocupa 32x32 bloques
    if (dxt) return (pw / 4) * (ph / 4) * ((fmt == 18 || fmt == 59) ? 8 : 16);
    if (fmt == 38) return pw * ph * 16;
    if (fmt == 37) return pw * ph * 8;
    uint32_t bpp = (fmt == 6 || fmt == 7 || fmt == 14 || fmt == 16 || fmt == 17 || fmt == 22 || fmt == 23 || fmt == 25 || fmt == 31 || fmt == 36) ? 4 :
                   ((fmt == 26 || fmt == 29 || fmt == 32) ? 8 : ((fmt == 2 || fmt == 8 || fmt == 9) ? 1 : 2));
    return pw * ph * bpp;
}

uint32_t SparseHash(uint32_t addr, uint32_t bytes)
{
    uint32_t n = bytes / 4, h = 2166136261u;
    uint32_t step = n > 1024 ? n / 1024 : 1;
    for (uint32_t i = 0; i < n; i += step)
    {
        if (!GuestIsCommitted(addr + 4 * i)) { h = (h ^ 0x9E3779B9u) * 16777619u; continue; }
        h = (h ^ *(uint32_t*)(g_base + addr + 4 * i)) * 16777619u;
    }
    for (uint32_t i = 0; i < 64 && i < n; i++) if (GuestIsCommitted(addr + 4 * i)) h = (h ^ *(uint32_t*)(g_base + addr + 4 * i)) * 16777619u;
    return h;
}

// Hash de toda la memoria de la textura (rapido: 8 bytes por paso).
uint32_t FullHash(uint32_t addr, uint32_t bytes)
{
    uint64_t h = 0x9E3779B97F4A7C15ull;
    for (uint32_t o = 0; o + 8 <= bytes; o += 8)
    {
        if ((o & 0xFFF) == 0 && !GuestIsCommitted(addr + o)) { o += 0xFF8; continue; }
        uint64_t v; std::memcpy(&v, g_base + addr + o, 8);
        h = (h ^ v) * 0x100000001B3ull; h ^= h >> 29;
    }
    return (uint32_t)(h ^ (h >> 32));
}

void Invalidate(uint32_t addr, uint32_t bytes)
{
    for (auto it = g_tex.begin(); it != g_tex.end();)
    {
        const TEnt& e = it->second;
        if (e.addr < addr + bytes && addr < e.addr + e.bytes) { glDeleteTextures(1, &it->second.id); g_texMem -= e.mem; it = g_tex.erase(it); g_texGen++; }
        else ++it;
    }
}

bool Is16(uint32_t fmt) { return fmt == 26 || fmt == 29 || fmt == 32; }

long g_nVideoTex = 0;   // diagnostico 22AO: usos de planos de video (formato 2, 1280x720) como textura
GLuint GetTexture(const Tex& t)
{
    if (t.format == 2 && t.w == 1280) g_nVideoTex++;
    TKey k{t.base, t.w, t.h, t.pitchTexels, t.format, t.endian, (t.tiled ? 1u : 0u) | (t.packX << 8) | (t.packY << 16)};
    uint32_t addr = Phys(t.base), bytes = TexBytes(t);
    TEnt& e = g_tex[k];
    g_lastMips = e.mips;
    if (e.id && e.lastFrame == g_frameNo) return e.id;   // el contenido se comprueba una vez por fotograma
    e.lastFrame = g_frameNo;
    // las texturas que no han cambiado en 30 comprobaciones seguidas se vuelven a comprobar solo cada 4 fotogramas
    if (e.id && e.stable >= 30 && g_frameNo - e.checked < 4 && !(t.format == 2 && !t.tiled)) return e.id;   // (los planos de video se miran siempre)
    auto th0 = std::chrono::steady_clock::now();
    // 23AS: las texturas de video (8 bits, lineales: los planos Y/Cb/Cr de Bink) cambian en cada fotograma y a veces solo en una
    // zona pequena; el hash disperso (1024 muestras) no la veia y el plano se quedaba viejo (la B roja de Bethesda salia verde
    // oliva porque el plano Cr no se actualizaba). Para esas, hash de toda la memoria (~1 MB por fotograma en total).
    static const bool fullAll = std::getenv("OBLIVION_FULLHASH") != nullptr;   // diagnostico: hash completo para todas
    uint32_t hsh = (fullAll || (t.format == 2 && !t.tiled)) ? FullHash(addr, bytes) : SparseHash(addr, bytes);
    g_sHash += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - th0).count(); g_nHash++;
    e.checked = g_frameNo;
    if (e.id && e.hash == hsh) { e.stable++; return e.id; }
    e.stable = 0;
    auto tt0 = std::chrono::steady_clock::now();
    struct TT { std::chrono::steady_clock::time_point t; ~TT() { g_msTex += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); } } tt{tt0};
    if (!e.id) glGenTextures(1, &e.id);
    uint32_t w = t.w, h = t.h;
    g_tbNew++;
    using TbClk = std::chrono::steady_clock; auto tbMs = [](TbClk::time_point a) { return std::chrono::duration<double, std::milli>(TbClk::now() - a).count(); };
    {   // 29DJ: planos de video (8 bits, lineales; Bink los cambia en cada fotograma): se suben tal cual desde la memoria del juego como
        // R8 y la GPU repite el canal (r,r,r,1), como Texel. Antes pasaban pixel a pixel por Texel (95% del hilo de la GPU durante los
        // videos en la Switch). OBLIVION_VIDEOFAST=0 lo quita.
        static const bool fast = [] { const char* e = std::getenv("OBLIVION_VIDEOFAST"); return !(e && std::atoi(e) == 0); }();
        const uint32_t pitch = t.pitchTexels ? t.pitchTexels : w;
        if (fast && t.format == 2 && !t.tiled && !t.packX && !t.packY && pitch >= w && GuestIsCommitted(addr) && GuestIsCommitted(addr + pitch * (h - 1) + w - 1))
        {
            glBindTexture(GL_TEXTURE_2D, e.id);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1); glPixelStorei(GL_UNPACK_ROW_LENGTH, (GLint)pitch);
            if (e.fastW != w || e.fastH != h) { glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, (GLsizei)w, (GLsizei)h, 0, GL_RED, GL_UNSIGNED_BYTE, g_base + addr); e.fastW = w; e.fastH = h; }
            else glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)w, (GLsizei)h, GL_RED, GL_UNSIGNED_BYTE, g_base + addr);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_G, GL_RED); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, GL_RED); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GL_ONE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
            e.mips = false; g_lastMips = false; e.hash = hsh;
            g_texMem -= e.mem; e.mem = (size_t)w * h; g_texMem += e.mem;
            return e.id;
        }
        if (e.swzRed) { e.swzRed = false; glBindTexture(GL_TEXTURE_2D, e.id); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_G, GL_GREEN); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, GL_BLUE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GL_ALPHA); }   // 29HC: la textura de antes en esta direccion era DXT5A
        if (e.fastW) { e.fastW = e.fastH = 0; glBindTexture(GL_TEXTURE_2D, e.id); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_G, GL_GREEN); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, GL_BLUE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GL_ALPHA); }
    }
    bool s16 = Is16(t.format), dxt = t.format == 18 || t.format == 19 || t.format == 20 || t.format == 49 || t.format == 59;
    {   // 29HA: DXT tal cual (comprimida en la GPU: 4-8 veces menos memoria y ancho de banda que RGBA8) con los niveles de detalle del
        // juego. Cada nivel se compara con el anterior reducido: si no se parece (disposicion desconocida), se corta ahi.
        // OBLIVION_TEXBC=0 vuelve a descomprimir en la CPU; OBLIVION_MIPCHECK=1 anota el error de cada nivel.
        static const bool kBC = [] { const char* e = std::getenv("OBLIVION_TEXBC"); return !(e && std::atoi(e) == 0); }();
        static const bool kChk = std::getenv("OBLIVION_MIPCHECK") != nullptr;
        std::vector<uint8_t> l0; uint32_t lw, lh;
        auto tb0 = TbClk::now();
        const bool okL0 = kBC && dxt && !t.packX && !t.packY && DxtLevel(t, 0, l0, lw, lh);
        if (kBC && dxt) g_tbDxt += tbMs(tb0);
        if (okL0)
        {
            g_tbNewDxt++;
            std::vector<std::vector<uint8_t>> lv; lv.push_back(std::move(l0));
            // 29IC: la disposicion de los niveles solo depende de formato, tamano, mosaico y paso: una clase que ya ha cuadrado entera
            // 3 veces no se vuelve a comprobar (la comprobacion era ~4-5 ms por textura nueva: la mitad de los tirones al andar por
            // la ciudad). Si una falla no se apunta y se sigue comprobando. OBLIVION_MIPCACHE=0 lo quita.
            static const bool kMipCache = [] { const char* e = std::getenv("OBLIVION_MIPCACHE"); return !(e && std::atoi(e) == 0); }();
            static std::unordered_map<uint64_t, uint8_t> mipOk;
            const uint64_t mk = (uint64_t)t.format | (uint64_t)w << 8 | (uint64_t)h << 22 | (uint64_t)(t.tiled ? 1 : 0) << 36 | (uint64_t)t.pitchTexels << 37 | (uint64_t)std::min(t.mipMax, 15u) << 52;
            const bool skipChk = kMipCache && !kChk && mipOk[mk] >= 3;
            bool allOk = true; uint32_t pw = lw, ph = lh;
            if (t.mipAddr && t.mipMax && g_mips)
            {
                const uint32_t maxL = std::min(t.mipMax, Log2Ceil(std::max(w, h)));
                for (uint32_t L = 1; L <= maxL; L++)
                {
                    std::vector<uint8_t> b; uint32_t a_, b_;
                    auto tl = TbClk::now();
                    if (!DxtLevel(t, L, b, a_, b_)) { g_tbDxt += tbMs(tl); break; }
                    g_tbDxt += tbMs(tl); tl = TbClk::now();
                    const double err = skipChk || (std::max(w, h) >> L) < 8 ? 0.0 : MipCheckBuf(t, lv.back(), pw, ph, b, a_, b_);
                    pw = a_; ph = b_;
                    g_tbChk += tbMs(tl);
                    if (kChk) { static int nl = 0; if (nl++ < 400) std::fprintf(stderr, "[mipcheck] %08X %ux%u fmt %u nivel %u/%u: error %.1f%s\n", t.base, w, h, t.format, L, maxL, err, err > 40 ? "  <- MAL" : ""); }
                    if (err > 40) { allOk = false; static int nb = 0; if (nb++ < 20) std::fprintf(stderr, "[gl] textura %08X %ux%u: nivel %u no cuadra (error %.0f), se usan %u\n", t.base, w, h, L, err, L); break; }
                    lv.push_back(std::move(b));
                }
            }
            if (allOk && !skipChk) { uint8_t& c = mipOk[mk]; if (c < 3) c++; }
            {   static const bool lg = std::getenv("OBLIVION_BCLOG") != nullptr;   // 29HC: lista de texturas comprimidas
                if (lg) std::fprintf(stderr, "[bc] %08X %ux%u fmt %u niveles %zu tiled %d pitch %u\n", t.base, w, h, t.format, lv.size(), (int)t.tiled, (unsigned)t.pitchTexels); }
            const GLenum gf = t.format == 18 ? GL_COMPRESSED_RGBA_S3TC_DXT1_EXT : t.format == 19 ? GL_COMPRESSED_RGBA_S3TC_DXT3_EXT : t.format == 20 ? GL_COMPRESSED_RGBA_S3TC_DXT5_EXT
                            : t.format == 59 ? GL_COMPRESSED_RED_RGTC1 : GL_COMPRESSED_RG_RGTC2;
            auto tu = TbClk::now();
            glBindTexture(GL_TEXTURE_2D, e.id);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, (GLint)lv.size() - 1);
            size_t mem = 0;
            for (size_t L = 0; L < lv.size(); L++)
            {
                glCompressedTexImage2D(GL_TEXTURE_2D, (GLint)L, gf, (GLsizei)std::max(1u, w >> L), (GLsizei)std::max(1u, h >> L), 0, (GLsizei)lv[L].size(), lv[L].data());
                mem += lv[L].size();
            }
            g_tbUp += tbMs(tu); g_tbBytes += mem;
            if (t.format == 59)   // DXT5A: un canal repetido en RGBA (como DxtBlockPx)
            { glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_G, GL_RED); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, GL_RED); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GL_RED); e.swzRed = true; }
            e.mips = lv.size() > 1; g_lastMips = e.mips;
            g_texMem -= e.mem; e.mem = mem; g_texMem += e.mem;
            e.hash = hsh; e.addr = addr; e.bytes = bytes;
            { static long nbc = 0, nlv = 0; nbc++; nlv += (long)lv.size(); if (nbc % 500 == 1) std::fprintf(stderr, "[gl] texturas DXT comprimidas en la GPU: %ld (%.1f niveles de media)\n", nbc, (double)nlv / nbc); }
            return e.id;
        }
    }
    // 24BP: formatos de coma flotante (32_FLOAT, 32_32_FLOAT, 32_32_32_32_FLOAT) se suben como RGBA32F sin recortar a [0,1]
    static const bool kF16g = [] { const char* e = std::getenv("OBLIVION_TEXF16"); return !(e && std::atoi(e) == 0); }();
    static const bool kF36 = [] { const char* e = std::getenv("OBLIVION_TEXF36"); return !(e && std::atoi(e) == 0); }();
    const bool flt = t.format == 37 || t.format == 38 || (kF36 && t.format == 36) || (kF16g && (t.format == 30 || t.format == 31 || t.format == 32));   // 24CB: flotantes sin recortar   // (el 36 sigue recortado a [0,1]: subido sin recortar rompia las ondas del agua)
    std::vector<uint8_t> px((size_t)w * h * (flt ? 16 : s16 ? 8 : 4));
    auto put = [&](uint32_t x, uint32_t y, const float* v)
    {
        if (flt) { std::memcpy(px.data() + 16 * ((size_t)y * w + x), v, 16); return; }
        if (s16) { uint16_t* d = (uint16_t*)px.data() + 4 * ((size_t)y * w + x); for (int c = 0; c < 4; c++) d[c] = (uint16_t)(Sat(v[c]) * 65535.0f + 0.5f); }
        else { uint8_t* d = px.data() + 4 * ((size_t)y * w + x); for (int c = 0; c < 4; c++) d[c] = (uint8_t)(Sat(v[c]) * 255.0f + 0.5f); }
    };
    auto tbx = TbClk::now();
    if (dxt)
    {
        for (uint32_t by = 0; by < h; by += 4)
            for (uint32_t bx = 0; bx < w; bx += 4)
            {
                const float* b = DxtBlockPx(t, (int)bx, (int)by);
                static const float zero[4] = {0, 0, 0, 1};
                for (uint32_t j = 0; j < 4 && by + j < h; j++)
                    for (uint32_t i = 0; i < 4 && bx + i < w; i++) put(bx + i, by + j, b ? b + 4 * (j * 4 + i) : zero);
            }
    }
    else
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x < w; x++) { V4 v = Texel(t, (int)x, (int)y); put(x, y, v.v); }
    g_tbTexel += tbMs(tbx);
    {   // diagnostico: OBLIVION_TEXDUMP=<direccion hex>: guarda la textura decodificada (color y alfa) en texdump_<dir>_rgb/_a.ppm
        // tambien vale un tamano: OBLIVION_TEXDUMP=1024x16
        static const char* de = std::getenv("OBLIVION_TEXDUMP");
        static const bool bySize = de && std::strchr(de, 'x');
        static const uint32_t dumpBase = de && !bySize ? (uint32_t)std::strtoul(de, nullptr, 16) : 0u;
        static const uint32_t dW = bySize ? (uint32_t)std::atoi(de) : 0u, dH = bySize ? (uint32_t)std::atoi(std::strchr(de, 'x') + 1) : 0u;
        static int ndump = 0;
        bool match = bySize ? (t.w == dW && t.h == dH) : (dumpBase && ((t.base >> 12) == (dumpBase >> 12) || (Phys(t.base) >> 12) == (dumpBase >> 12)));
        static const uint32_t minFrame = [] { const char* e = std::getenv("OBLIVION_TEXDUMPFRAME"); return e ? (uint32_t)std::atoi(e) : 0u; }();
        if (g_frameNo < minFrame) match = false;
        if (match && !s16 && ndump++ < 8)
        {
            char fn[96];
            for (int pass = 0; pass < 2; pass++)
            {
                std::snprintf(fn, sizeof fn, "texdump_%08X_%s.ppm", t.base, pass ? "a" : "rgb");
                if (FILE* f = std::fopen(fn, "wb"))
                {
                    std::fprintf(f, "P6\n%u %u\n255\n", w, h);
                    for (size_t i = 0; i < (size_t)w * h; i++) { const uint8_t* q = px.data() + 4 * i; uint8_t c[3] = {pass ? q[3] : q[0], pass ? q[3] : q[1], pass ? q[3] : q[2]}; std::fwrite(c, 1, 3, f); }
                    std::fclose(f);
                }
            }
            uint32_t nz = 0, first = 0xFFFFFFFFu, last = 0;
            for (uint32_t o = 0; o < bytes; o += 4) if (GuestIsCommitted(addr + o) && *(uint32_t*)(g_base + addr + o)) { nz++; if (first == 0xFFFFFFFFu) first = o; last = o; }
            uint32_t nz2 = 0; for (uint32_t o = 0; o < 65536; o += 4) if (GuestIsCommitted(addr + bytes + o) && *(uint32_t*)(g_base + addr + bytes + o)) nz2++;
            std::fprintf(stderr, "[gl] textura %08X (%ux%u formato %u tiled %d endian %u pitch %u) guardada; %u bytes, dwords no nulos %u (primero +%X, ultimo +%X), en los 64 KB siguientes %u\n",
                         t.base, w, h, t.format, (int)t.tiled, t.endian, t.pitchTexels, bytes, nz, first, last, nz2);
        }
    }
    auto tbu = TbClk::now();
    glBindTexture(GL_TEXTURE_2D, e.id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (flt) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_FLOAT, px.data());
    else glTexImage2D(GL_TEXTURE_2D, 0, s16 ? GL_RGBA16 : GL_RGBA8, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, s16 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_BYTE, px.data());
    e.mips = g_mips && w >= 8 && h >= 8 && !(t.format == 2 && !t.tiled) && !flt;   // (los planos de video no: cambian en cada fotograma)
    if (e.mips) glGenerateMipmap(GL_TEXTURE_2D);
    else glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    g_lastMips = e.mips;
    g_tbUp += tbMs(tbu); g_tbBytes += px.size();
    g_texMem -= e.mem; e.mem = px.size() * (e.mips ? 4 : 3) / 3; g_texMem += e.mem;
    e.hash = hsh; e.addr = addr; e.bytes = bytes;
    return e.id;
}


void QBegin(); void QEnd(uint32_t key, uint32_t tris);
// ---- Destinos de resolve que viven en la GPU ----------------------------------------------------
struct RT { GLuint tex = 0; uint32_t w = 0, h = 0, fmt = 0, info = 0, hash = 0, bytes = 0, lastFrame = 0xFFFFFFFFu, resFrame = 0xFFFFFFFFu; bool used = false, everUsed = false; bool s16 = false, f32 = false, memDirty = false; uint32_t ver = 0, cver = 0xFFFFFFFFu, cw = 0, ch = 0; GLuint crop = 0; uint64_t freeGen = 0; };
std::map<uint32_t, RT> g_rt;
bool IsF32(uint32_t fmt) { return fmt == 36; }   // k_32_FLOAT (mapas de sombras)
// 23AZ: HDR: el destino de dibujo y las copias de 16 bits por canal en coma flotante (la escena del juego es 16_16_16_16_FLOAT;
// con 16 bits normalizados todo lo que pasaba de 1,0 se recortaba y la adaptacion del ojo y el bloom salian mal:
// manchas blancas y "velo"). OBLIVION_HDR=0 vuelve a 16 bits normalizados.
const bool g_hdr = [] { const char* e = std::getenv("OBLIVION_HDR"); return !(e && std::atoi(e) == 0); }();
// 24BQ: en la Xbox, un destino 8_8_8_8 escrito por la GPU guarda el rojo de la salida donde la lectura de textura ve el
// componente z (orden de memoria ARGB): el juego lee esas texturas con el swizzle 60A (z->x). Nuestras copias en la GPU guardan
// la salida en orden RGBA, asi que hay que intercambiar rojo y azul al leerlas. OBLIVION_RTSWAP=0 lo quita.
static void RtSwapRB(uint32_t fmt)
{
    static const bool on = [] { const char* e = std::getenv("OBLIVION_RTSWAP"); return !(e && std::atoi(e) == 0); }();
    if (!on || fmt != 6) return;
    glTexParameteri(GL_TEXTURE_2D, 0x8E42 /*GL_TEXTURE_SWIZZLE_R*/, 0x1905 /*GL_BLUE*/);
    glTexParameteri(GL_TEXTURE_2D, 0x8E44 /*GL_TEXTURE_SWIZZLE_B*/, 0x1903 /*GL_RED*/);
}
static void RtTexImage(bool s16, bool f32, uint32_t w, uint32_t h)
{
    if (s16 && !f32 && g_hdr) { glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_FLOAT, nullptr); return; }
    if (f32) glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, (GLsizei)w, (GLsizei)h, 0, GL_RED, GL_FLOAT, nullptr);
    else glTexImage2D(GL_TEXTURE_2D, 0, s16 ? GL_RGBA16 : GL_RGBA8, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, s16 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_BYTE, nullptr);
}
// 23AV: destino de dibujo aparte para los mapas de sombras (formato de color 32_FLOAT del EDRAM, hasta 1024x1024)
const int kShW = 1024, kShH = 1024;
GLuint g_shFbo = 0, g_shColor = 0, g_shDepth = 0; bool g_tgtShadow = false; int g_tgtH = 720;
static bool IsShadowTarget(const uint32_t* regs) { static const bool no = [] { const char* e = std::getenv("OBLIVION_SHADOWS"); return e && std::atoi(e) == 0; }(); return !no && ((regs[0x2001] >> 16) & 15) == 14; }
static void BindTarget(const uint32_t* regs);   // clave: direccion fisica de destino
// 29EL: resolucion reducida de la escena 3D (OBLIVION_ESCALA = porcentaje, 100 = sin cambio). Cada tramo de dibujos entre dos
// resolves decide en su primer dibujo: con prueba de profundidad (escena 3D) se dibuja en la esquina de arriba a la izquierda del
// destino a escala (el viewport y el recorte se reducen; las coordenadas NDC no cambian); sin ella (posproceso, tono HDR, HUD) a
// tamano completo. El resolve de un tramo escalado amplia su rectangulo al tamano original: las texturas de resolve, las lecturas
// a la CPU y la presentacion no cambian.
float g_resS = 1.0f, g_resMin = 0.5f; bool g_resCur = false, g_resNew = true, g_resDyn = false;
inline int ResDim(int v) { return (int)std::ceil(v * g_resS); }
GLuint g_rtFbo = 0, g_rtFbo2 = 0;
void FreeRT(RT& r) { if (r.tex) glDeleteTextures(1, &r.tex); if (r.crop) glDeleteTextures(1, &r.crop); r.tex = 0; r.crop = 0; g_texGen++; }

void FlushRT(uint32_t addr, RT& r)
{
    if (!r.memDirty) return;
    // 23BI: si el juego libero (y quiza reutilizo) esa memoria fisica despues de este resolve, NO se vuelca: pisaria datos
    // nuevos del juego (cierre en el gestor de memoria del juego con un valor 0x7F7F...).
    if (PhysFreedSince(addr & 0x1FFFFFFFu, r.bytes, r.freeGen)) { r.memDirty = false; static int n = 0; if (n++ < 10) std::fprintf(stderr, "[gl] resolve en %08X descartado: memoria liberada por el juego\n", addr); return; }
    auto tf0 = std::chrono::steady_clock::now();
    struct TF { std::chrono::steady_clock::time_point t; ~TF() { g_msFlush += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); } } tf{tf0};
    std::vector<float> tmp((size_t)r.w * r.h * 4);
    glBindTexture(GL_TEXTURE_2D, r.tex);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, tmp.data());
    ResolveWriteMem(addr, r.w, r.h, r.fmt, r.info, tmp.data(), r.w);
    r.memDirty = false;
    r.hash = SparseHash(addr, r.bytes);   // la memoria cambio: el hash de referencia tambien
    Invalidate(addr, r.bytes);
}
void DropRT(uint32_t addr)
{
    auto it = g_rt.find(addr);
    if (it == g_rt.end()) return;
    FlushRT(addr, it->second);
    FreeRT(it->second);
    g_rt.erase(it);
}
void FlushAddr(uint32_t addr)
{
    auto it = g_rt.find(addr);
    if (it != g_rt.end()) FlushRT(addr, it->second);
}
// Copia el rectangulo (0,0)-(pitch,height) del destino de dibujo a una textura propia de ese resolve (sin pasar por la CPU).
// ---- 29FC: ampliacion de la escena reducida con estilo FSR 1.0 ----------------------------------------------------------------
// Dos pasadas a tamano completo en vez del blit lineal: 1) Catmull-Rom (bicubica de 9 lecturas con filtro lineal), recortada al
// rectangulo dibujado; 2) RCAS de FSR 1.0 (nitidez adaptativa al contraste, limitada para no crear halos; generalizada a HDR con
// el pico max(1, maximo local)). OBLIVION_FSR=0 vuelve al blit lineal; OBLIVION_FSR_NITIDEZ=<pasos> (0,2 por defecto; 0 = maxima).
const char* kFsrVS = R"(#version 330 core
layout(location = 0) out vec2 vUV;
void main() { vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)); vUV = p; gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }
)";
const char* kFsrUp = R"(#version 330 core
layout(std140) uniform CODE { vec4 uF[4]; };
uniform sampler2D uT0;
out vec4 oC;
layout(location = 0) in vec2 vUV;
vec4 tap(vec2 p) { p = clamp(p, vec2(0.5), uF[0].xy - 0.5); return textureLod(uT0, p * uF[0].zw, 0.0); }
void main() {
  vec2 s = vUV * uF[0].xy;   // 29FE: posicion en texeles de entrada desde la coordenada 0..1 del destino (no gl_FragCoord)
  vec2 t1 = floor(s - 0.5) + 0.5; vec2 f = s - t1;
  vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)); vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
  vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f)); vec2 w3 = f * f * (-0.5 + 0.5 * f);
  vec2 w12 = w1 + w2; vec2 t12 = t1 + w2 / w12; vec2 t0 = t1 - 1.0; vec2 t3 = t1 + 2.0;
  vec4 c = (tap(vec2(t0.x, t0.y)) * w0.x + tap(vec2(t12.x, t0.y)) * w12.x + tap(vec2(t3.x, t0.y)) * w3.x) * w0.y
         + (tap(vec2(t0.x, t12.y)) * w0.x + tap(t12) * w12.x + tap(vec2(t3.x, t12.y)) * w3.x) * w12.y
         + (tap(vec2(t0.x, t3.y)) * w0.x + tap(vec2(t12.x, t3.y)) * w12.x + tap(t3) * w3.x) * w3.y;
  oC = max(c, vec4(0.0));
}
)";
const char* kFsrRcas = R"(#version 330 core
layout(std140) uniform CODE { vec4 uF[4]; };
uniform sampler2D uT0;
out vec4 oC;
layout(location = 0) in vec2 vUV;
void main() {
  ivec2 m = textureSize(uT0, 0) - 1; ivec2 p = clamp(ivec2(vUV * vec2(m + 1)), ivec2(0), m);
  vec4 e4 = texelFetch(uT0, p, 0); vec3 e = e4.rgb;
  vec3 b = texelFetch(uT0, clamp(p + ivec2(0, -1), ivec2(0), m), 0).rgb;
  vec3 d = texelFetch(uT0, clamp(p + ivec2(-1, 0), ivec2(0), m), 0).rgb;
  vec3 f = texelFetch(uT0, clamp(p + ivec2(1, 0), ivec2(0), m), 0).rgb;
  vec3 h = texelFetch(uT0, clamp(p + ivec2(0, 1), ivec2(0), m), 0).rgb;
  vec3 mn4 = min(min(b, d), min(f, h)), mx4 = max(max(b, d), max(f, h));
  vec3 peak = max(vec3(1.0), mx4);
  vec3 hitMin = mn4 / (4.0 * mx4 + 1e-5);
  vec3 hitMax = (peak - mx4) / (4.0 * mn4 - 4.0 * peak - 1e-5);
  vec3 lobeRGB = max(-hitMin, hitMax);
  float lobe = max(-0.1875, min(max(lobeRGB.r, max(lobeRGB.g, lobeRGB.b)), 0.0)) * uF[2].x;
  oC = vec4((lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0), e4.a);
}
)";
GLuint g_fsrUp = 0, g_fsrRcas = 0, g_fsrFbo = 0, g_fsrTmp = 0, g_fsrSamp = 0, g_fsrUbo = 0; uint32_t g_fsrW = 0, g_fsrH = 0; bool g_fsrS16 = false, g_fsrF32 = false, g_fsrBad = false;
static GLuint FsrProg(const char* fs)
{
    auto sh = [](GLenum t, const char* src) { GLuint o = glCreateShader(t); glShaderSource(o, 1, &src, nullptr); glCompileShader(o); GLint ok = 0; glGetShaderiv(o, GL_COMPILE_STATUS, &ok); if (!ok) { char lg[1024]; GLsizei n = 0; glGetShaderInfoLog(o, sizeof lg, &n, lg); std::fprintf(stderr, "[fsr] shader: %s\n", lg); return 0u; } return o; };
    GLuint v = sh(GL_VERTEX_SHADER, kFsrVS), f = sh(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) return 0;
    GLuint p = glCreateProgram(); glAttachShader(p, v); glAttachShader(p, f); glLinkProgram(p);
    GLint ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok); if (!ok) { std::fprintf(stderr, "[fsr] no enlaza\n"); return 0; }
    GLuint bi = glGetUniformBlockIndex(p, "CODE"); if (bi != 0xFFFFFFFFu) glUniformBlockBinding(p, bi, 1);
    glUseProgram(p); GLint l = glGetUniformLocation(p, "uT0"); if (l >= 0) glUniform1i(l, 0);
    return p;
}
// Amplia el rectangulo (inW x inH) de la esquina del destino principal a r.tex (outW x outH). false = usar el blit.
static bool FsrUpscale(GLuint outTex, uint32_t outW, uint32_t outH, int inW, int inH, bool s16, bool f32)
{
    static const bool on = [] { const char* e = std::getenv("OBLIVION_FSR"); return !(e && std::atoi(e) == 0); }();
    static const float sharp = [] { const char* e = std::getenv("OBLIVION_FSR_NITIDEZ"); return std::exp2(-(e ? (float)std::atof(e) : 0.2f)); }();
    if (!on || g_fsrBad || outW < 256 || outH < 128) return false;
    if (!g_fsrUp)
    {
        g_fsrUp = FsrProg(kFsrUp); g_fsrRcas = FsrProg(kFsrRcas);
        if (!g_fsrUp || !g_fsrRcas) { g_fsrBad = true; std::fprintf(stderr, "[fsr] no disponible: se usa el blit lineal\n"); return false; }
        glGenFramebuffers(1, &g_fsrFbo); glGenSamplers(1, &g_fsrSamp);
        glSamplerParameteri(g_fsrSamp, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glSamplerParameteri(g_fsrSamp, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glSamplerParameteri(g_fsrSamp, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glSamplerParameteri(g_fsrSamp, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenBuffers(1, &g_fsrUbo); glBindBuffer(GL_UNIFORM_BUFFER, g_fsrUbo); glBufferData(GL_UNIFORM_BUFFER, 256, nullptr, GL_DYNAMIC_DRAW);
        std::fprintf(stderr, "[fsr] ampliacion Catmull-Rom + RCAS lista (nitidez %.2f)\n", sharp);
        g_gc.prog = ~0u;
    }
    {   // 29FG: una textura intermedia por tamano y formato, creada una vez (el juego alterna copias de 256x256 y 1024x600 en cada
        // fotograma: recrearla cada vez agotaba la memoria de la GPU al rato)
        static std::map<uint64_t, GLuint> tmps;
        const uint64_t k = ((uint64_t)outW << 32) | ((uint64_t)outH << 2) | (s16 ? 2u : 0u) | (f32 ? 1u : 0u);
        GLuint& t = tmps[k];
        if (!t) { glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); RtTexImage(s16, f32, outW, outH); std::fprintf(stderr, "[fsr] textura intermedia %ux%u (%zu en total)\n", outW, outH, tmps.size()); }
        g_fsrTmp = t;
    }
    float u[16] = {(float)inW, (float)inH, 1.0f / FBW, 1.0f / FBH, (float)outW, (float)outH, 0, 0, sharp, 0, 0, 0, 0, 0, 0, 0};
    glBindBuffer(GL_UNIFORM_BUFFER, g_fsrUbo); glBufferData(GL_UNIFORM_BUFFER, 256, nullptr, GL_STREAM_DRAW); glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof u, u);   // 29FF: memoria nueva en cada pasada
    glBindBufferRange(GL_UNIFORM_BUFFER, 1, g_fsrUbo, 0, 256);
    ScissorOff(); GcCap(GL_DEPTH_TEST, g_gc.depthTest, false); GcCap(GL_STENCIL_TEST, g_gc.stencilTest, false); GcCap(GL_BLEND, g_gc.blend, false);
    GcColorMask(15); GcClip(false);
    glActiveTexture(GL_TEXTURE0); glBindSampler(0, g_fsrSamp); g_gc.samp[0] = false;
    // 1) Catmull-Rom: destino principal (esquina) -> temporal
    glBindFramebuffer(GL_FRAMEBUFFER, g_fsrFbo); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_fsrTmp, 0);
    glViewport(0, 0, (GLsizei)outW, (GLsizei)outH);
    GcProg(g_fsrUp); glBindTexture(GL_TEXTURE_2D, g_colorTex); glDrawArrays(GL_TRIANGLES, 0, 3);
    // 2) RCAS: temporal -> textura del resolve
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, outTex, 0);
    GcProg(g_fsrRcas); glBindTexture(GL_TEXTURE_2D, g_fsrTmp); glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindBufferBase(GL_UNIFORM_BUFFER, 1, g_uboCode);   // (el bloque 1 vuelve a ser el del interprete)
    static int nl = 0; if (nl++ < 3) std::fprintf(stderr, "[fsr] %dx%d -> %ux%u\n", inW, inH, outW, outH);
    return true;
}

void ResolveRT(uint32_t dst, uint32_t pitch, uint32_t height, uint32_t fmt, uint32_t info, bool fromShadow = false)
{
    auto tr0 = std::chrono::steady_clock::now();
    bool s16 = Is16(fmt), f32 = IsF32(fmt);
    RT& r = g_rt[dst];
    if (!r.tex || r.w != pitch || r.h != height || r.s16 != s16 || r.f32 != f32)
    {
        if (r.tex) { FlushRT(dst, r); FreeRT(r); }
        glGenTextures(1, &r.tex); glBindTexture(GL_TEXTURE_2D, r.tex);
        RtTexImage(s16, f32, pitch, height);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        RtSwapRB(fmt);
        r.w = pitch; r.h = height; r.s16 = s16; r.f32 = f32;
    }
    if (!g_rtFbo) glGenFramebuffers(1, &g_rtFbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fromShadow && g_shFbo ? g_shFbo : g_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_rtFbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r.tex, 0);
    QBegin();
    ScissorOff();
    if (g_resCur && !fromShadow && FsrUpscale(r.tex, pitch, height, ResDim((int)pitch), ResDim((int)height), s16, f32)) {}   // 29FC: estilo FSR
    else if (g_resCur && !fromShadow) glBlitFramebuffer(0, 0, ResDim((int)pitch), ResDim((int)height), 0, 0, (GLint)pitch, (GLint)height, GL_COLOR_BUFFER_BIT, GL_LINEAR);   // 29EL: ampliar
    else glBlitFramebuffer(0, 0, (GLint)pitch, (GLint)height, 0, 0, (GLint)pitch, (GLint)height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    QEnd(0xB1170000u, 0);
    if (!fromShadow) g_resNew = true;   // 29EL: el siguiente tramo decide su escala
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    r.fmt = fmt; r.info = info; r.memDirty = true; r.ver++; r.freeGen = PhysFreeGen(); g_texGen++;
    r.resFrame = g_frameNo; r.used = false;   // 24CL
    uint32_t bpp = s16 ? 8 : 4;
    r.bytes = ((pitch + 31) & ~31u) * ((height + 31) & ~31u) * bpp;
    r.hash = SparseHash(dst, r.bytes); r.lastFrame = g_frameNo;
    {   // 23BO: resolves diminutos (medicion de brillo del HDR, 1x1...) se vuelcan a memoria enseguida: el juego los lee desde la
        // CPU para calcular la exposicion y el umbral del bloom del fotograma siguiente; si se quedaban en la GPU leia un valor
        // viejo y la imagen salia lavada con bloom excesivo. OBLIVION_TINYFLUSH=<texels> (por defecto 0 = no: probado, no cambia la imagen y cuesta 20 fps).
        static const uint32_t lim = [] { const char* e = std::getenv("OBLIVION_TINYFLUSH"); return e ? (uint32_t)std::atoi(e) : 0u; }();
        if (lim && pitch * height <= lim) FlushRT(dst, r);
    }
    {   // 24CL: un destino que la GPU nunca ha leido como textura es para la CPU (la miniatura de la partida guardada: el juego
        // la copia a su bufer justo despues del resolve). Se vuelca ya a memoria; antes la CPU leia ceros (miniaturas negras).
        // Se excluyen los de tamano de pantalla (el frontbuffer se presenta directamente). OBLIVION_UNUSEDFLUSH=0 lo quita.
        static const bool on = [] { const char* e = std::getenv("OBLIVION_UNUSEDFLUSH"); return !(e && std::atoi(e) == 0); }();
        if (on && !r.everUsed && !fromShadow && pitch < 1024 && height < 576)
        {
            static int nl = 0; if (nl++ < 20) std::fprintf(stderr, "[gl] resolve %08X %ux%u formato %u aun no usado en la GPU: se vuelca a memoria\n", dst, pitch, height, fmt);
            FlushRT(dst, r);
        }
    }
    g_msResolve += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tr0).count();
}
// Si hay un resolve vivo en la GPU para esta textura, devuelve su textura (o 0 para usar la memoria).
long g_nDropSize = 0, g_nDropHash = 0;
GLuint FindRT(const Tex& t)
{
    uint32_t addr = Phys(t.base);
    auto it = g_rt.find(addr);
    if (it == g_rt.end()) return 0;
    RT& r = it->second;
    const bool same = r.w == t.w && r.h == t.h;
    // el resolve se alinea a 32 texels; la textura puede ser mas pequena (cadena de reduccion del brillo): se recorta en la GPU
    const bool crop = !same && t.w <= r.w && t.h <= r.h;
    if (r.s16 != Is16(t.format) || r.f32 != IsF32(t.format) || (!same && !crop))
    {
        g_nDropSize++;
        static int nl = 0;
        if (nl++ < 25) std::fprintf(stderr, "[gl] AVISO textura leida de un resolve incompatible: resolve %ux%u fmt16=%d, textura %ux%u fmt=%u; se vuelca a memoria\n", r.w, r.h, (int)r.s16, t.w, t.h, t.format);
        DropRT(addr); return 0;
    }
    if (r.lastFrame != g_frameNo)
    {
        r.lastFrame = g_frameNo;
        if (SparseHash(addr, r.bytes) != r.hash) { g_nDropHash++; FreeRT(r); g_rt.erase(it); return 0; }   // la CPU escribio ahi
    }
    r.used = true; r.everUsed = true;   // 24CL: la GPU la lee como textura
    {   // 24CM prueba: OBLIVION_NOTINYCROP=1: las texturas diminutas (<= 4 texeles) recortadas de una copia se leen de memoria
        static const bool nc = std::getenv("OBLIVION_NOTINYCROP") != nullptr;
        if (nc && crop && t.w * t.h <= 4) { FlushRT(addr, r); return 0; }
    }
    if (!crop) return r.tex;
    if (!r.crop || r.cw != t.w || r.ch != t.h)
    {
        if (r.crop) glDeleteTextures(1, &r.crop);
        g_texGen++;
        glGenTextures(1, &r.crop); glBindTexture(GL_TEXTURE_2D, r.crop);
        RtTexImage(r.s16, r.f32, t.w, t.h);
        RtSwapRB(r.fmt);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        r.cw = t.w; r.ch = t.h; r.cver = 0xFFFFFFFFu;
    }
    if (r.cver != r.ver)
    {
        if (!g_rtFbo) glGenFramebuffers(1, &g_rtFbo);
        if (!g_rtFbo2) glGenFramebuffers(1, &g_rtFbo2);
        // 24CM: OBLIVION_CROPMODE: 0 = glBlitFramebuffer (antes); 1 = glCopyTexSubImage2D desde la copia (por defecto)
        static const int cropMode = [] { const char* e = std::getenv("OBLIVION_CROPMODE"); return e ? std::atoi(e) : 1; }();
        glBindFramebuffer(GL_READ_FRAMEBUFFER, g_rtFbo2);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r.tex, 0);
        if (cropMode == 1)
        {
            ScissorOff();
            glBindTexture(GL_TEXTURE_2D, r.crop);
            glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, (GLsizei)t.w, (GLsizei)t.h);
        }
        else
        {
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_rtFbo);
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r.crop, 0);
            QBegin();
            ScissorOff();
            glBlitFramebuffer(0, 0, (GLint)t.w, (GLint)t.h, 0, 0, (GLint)t.w, (GLint)t.h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            QEnd(0xC0000000u, 0);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
        r.cver = r.ver;
    }
    return r.crop;
}

// ---- Tiempos de GPU (OBLIVION_GPUTIME=1, solo diagnostico: espera a la GPU en cada fotograma) -----
// Marca de tiempo de la GPU antes y despues de cada dibujo/blit; se agrupan por clave (hash del shader de pixeles).
const bool g_gpuTime = std::getenv("OBLIVION_GPUTIME") != nullptr;
struct GQ { GLuint a, b; uint32_t key, tris; };
std::vector<GLuint> g_qFree; std::vector<GQ> g_qList; GLuint g_qFrame = 0; size_t g_qMark = 0;
struct GAcc { double ms = 0; long n = 0, tris = 0; };
std::map<uint32_t, GAcc> g_gAcc; double g_gSpan = 0, g_gDraw = 0;
GLuint QNew() { if (g_qFree.empty()) { GLuint q[64]; glGenQueries(64, q); g_qFree.assign(q, q + 64); } GLuint q = g_qFree.back(); g_qFree.pop_back(); return q; }
void QBegin() { if (!g_gpuTime) return; g_qList.push_back({QNew(), 0, 0, 0}); glQueryCounter(g_qList.back().a, GL_TIMESTAMP); }
void QEnd(uint32_t key, uint32_t tris) { if (!g_gpuTime || g_qList.empty() || g_qList.back().b) return; GQ& q = g_qList.back(); q.b = QNew(); q.key = key; q.tris = tris; glQueryCounter(q.b, GL_TIMESTAMP); }
uint32_t PsKey(const std::vector<uint32_t>& ps) { uint32_t h = 2166136261u; for (uint32_t w : ps) h = (h ^ w) * 16777619u; return h ? h : 1; }
// Llamado al empezar cada fotograma: lee los tiempos del anterior.
void QFrame()
{
    if (!g_gpuTime) return;
    GLuint f1 = QNew(); glQueryCounter(f1, GL_TIMESTAMP);
    if (g_qFrame)
    {
        uint64_t t0 = 0, t1 = 0; glGetQueryObjectui64v(g_qFrame, GL_QUERY_RESULT, &t0); glGetQueryObjectui64v(f1, GL_QUERY_RESULT, &t1);
        g_gSpan += (t1 - t0) / 1e6;
        for (GQ& q : g_qList)
        {
            if (!q.b) { g_qFree.push_back(q.a); continue; }
            uint64_t a = 0, b = 0; glGetQueryObjectui64v(q.a, GL_QUERY_RESULT, &a); glGetQueryObjectui64v(q.b, GL_QUERY_RESULT, &b);
            double ms = (b - a) / 1e6; GAcc& g = g_gAcc[q.key]; g.ms += ms; g.n++; g.tris += q.tris; g_gDraw += ms;
            g_qFree.push_back(q.a); g_qFree.push_back(q.b);
        }
        g_qFree.push_back(g_qFrame);
    }
    g_qList.clear(); g_qFrame = f1;
}
void QReport(int frames)
{
    if (!g_gpuTime || !frames) return;
    std::vector<std::pair<double, uint32_t>> v; for (auto& e : g_gAcc) v.push_back({e.second.ms, e.first});
    std::sort(v.rbegin(), v.rend());
    std::fprintf(stderr, "[gputime] por fotograma: GPU de principio a fin %.1f ms, dentro de dibujos/blits %.1f ms (resto: subidas, esperas, huecos)\n", g_gSpan / frames, g_gDraw / frames);
    for (size_t i = 0; i < v.size() && i < 12; i++)
    {
        const GAcc& g = g_gAcc[v[i].second];
        std::fprintf(stderr, "[gputime]   %08X: %.2f ms/fotograma en %.1f llamadas, %ld triangulos\n", v[i].second, g.ms / frames, (double)g.n / frames, g.tris / frames);
    }
    g_gAcc.clear(); g_gSpan = 0; g_gDraw = 0;
}

// ---- Presentacion asincrona del frontbuffer (22AL) ------------------------------------------------
// Antes, en cada fotograma FlushRT hacia glGetTexImage: la CPU esperaba a que la GPU acabase TODO el fotograma (~45 ms).
// Ahora la lectura del fotograma N se encarga a un PBO con una "fence" y se muestra el fotograma N-1, que ya esta listo:
// la CPU prepara el siguiente fotograma mientras la GPU dibuja el actual (un fotograma de retraso en pantalla).
// La memoria del invitado NO se actualiza (r.memDirty sigue a true): si alguien la necesita, FlushRT sigue funcionando.
// 23AW: OBLIVION_PRESENTLAG=2 muestra el fotograma de hace 2 (3 PBO). Medido: sin ganancia de fps y un fotograma mas de retraso; por defecto 1.
double g_msPresWait = 0, g_msPresCopy = 0, g_msPresRead = 0, g_msPresMap = 0;
const int kPbo = 3; GLuint g_pbo[kPbo] = {}; GLsync g_pboFence[kPbo] = {}; uint32_t g_pboW[kPbo] = {}, g_pboH[kPbo] = {}; size_t g_pboBytes[kPbo] = {}; int g_pboCur = 0;
void ReadRTPixels(RT& r, uint32_t w, uint32_t h, void* dst, bool native = false)   // dst = desplazamiento en el PBO enlazado, o puntero de CPU
{
    if (!g_rtFbo2) glGenFramebuffers(1, &g_rtFbo2);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, g_rtFbo2);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r.tex, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    // 23AW: native = RGBA tal cual (el driver d3d12 convertia BGRA en la CPU y de forma sincrona: 4-7 ms por fotograma);
    // quien la pide intercambia rojo y azul al copiar
    if (native) glReadPixels(0, 0, (GLsizei)w, (GLsizei)h, GL_RGBA, GL_UNSIGNED_BYTE, dst);
    else glReadPixels(0, 0, (GLsizei)w, (GLsizei)h, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, dst);   // = ARGB de 32 bits, como la ventana
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
}
RT* FrontRT(uint32_t addr, uint32_t w, uint32_t h)
{
    auto it = g_rt.find(addr);
    if (it == g_rt.end()) return nullptr;
    RT& r = it->second;
    return (r.memDirty && !r.s16 && r.w >= w && r.h >= h) ? &r : nullptr;
}
// Lectura sincrona (solo para comprobar la ruta asincrona contra la de memoria en los primeros fotogramas).
bool ReadFront(uint32_t addr, uint32_t w, uint32_t h, std::vector<uint32_t>& out)
{
    RT* r = FrontRT(addr, w, h);
    if (!r) return false;
    out.resize((size_t)w * h);
    ReadRTPixels(*r, w, h, out.data());
    return true;
}
void PresentAsyncReset()
{
    for (int k = 0; k < kPbo; k++) if (g_pboFence[k]) { glDeleteSync(g_pboFence[k]); g_pboFence[k] = nullptr; }
}
// true: se encargo de este fotograma; en out/ow/oh deja el fotograma anterior (ow=0 si aun no hay ninguno).
bool PresentAsync(uint32_t addr, uint32_t w, uint32_t h, std::vector<uint32_t>& out, uint32_t& ow, uint32_t& oh)
{
    ow = oh = 0;
    RT* r = FrontRT(addr, w, h);
    if (!r) return false;
    auto t0 = std::chrono::steady_clock::now();
    static const int lag = [] { const char* e = std::getenv("OBLIVION_PRESENTLAG"); int v = e ? std::atoi(e) : 1; return v == 2 ? 2 : 1; }();
    const int k = g_pboCur, j = lag == 1 ? (k ^ 1) : (k + 1) % kPbo;
    const size_t bytes = (size_t)w * h * 4;
    if (!g_pbo[k]) glGenBuffers(1, &g_pbo[k]);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, g_pbo[k]);
    if (g_pboBytes[k] != bytes) { glBufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)bytes, nullptr, GL_STREAM_READ); g_pboBytes[k] = bytes; }
    auto tr0 = std::chrono::steady_clock::now();
    QBegin(); ReadRTPixels(*r, w, h, nullptr, true); QEnd(0xFB000000u, 0);
    g_msPresRead += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tr0).count();
    if (g_pboFence[k]) glDeleteSync(g_pboFence[k]);
    g_pboFence[k] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    g_pboW[k] = w; g_pboH[k] = h;
    glFlush();   // que la GPU empiece ya con este fotograma
    if (g_pboFence[j])
    {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, g_pbo[j]);
        auto tw0 = std::chrono::steady_clock::now();
        glClientWaitSync(g_pboFence[j], GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
        g_msPresWait += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tw0).count();
        glDeleteSync(g_pboFence[j]); g_pboFence[j] = nullptr;
        const size_t n = (size_t)g_pboW[j] * g_pboH[j];
        auto tm0 = std::chrono::steady_clock::now();
        const void* p = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr)(n * 4), GL_MAP_READ_BIT);
        g_msPresMap += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tm0).count();
        if (p)
        {
            auto tc0 = std::chrono::steady_clock::now();
            out.resize(n); ow = g_pboW[j]; oh = g_pboH[j];
            const uint32_t* src = (const uint32_t*)p; uint32_t* dstp = out.data();
            for (size_t i = 0; i < n; i++) { uint32_t v = src[i]; dstp[i] = (v & 0xFF00FF00u) | ((v & 0xFFu) << 16) | ((v >> 16) & 0xFFu); }   // RGBA -> ARGB
            g_msPresCopy += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tc0).count();
            glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
        }
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    g_pboCur = j;
    g_msFlush += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return true;
}

extern "C" unsigned long DisplayXWindow();   // display.cpp: ventana X11 de SDL (0 = aun no)
extern "C" int DisplayDirectState();          // 0 pendiente, 1 presentando directo, -1 no se puede (la ventana usa SDL)
extern "C" void DisplaySetDirect(int st);
void PreFeedTick();   // 29HZ (mas abajo)
void TironGl();   // 29IB (mas abajo)
bool PresentDirect(uint32_t addr, uint32_t w, uint32_t h)
{
    if (DisplayDirectState() < 0) return false;
    RT* r = FrontRT(addr, w, h);
    if (!r) return false;
    if (!g_eglWin)
    {
        unsigned long xw = DisplayXWindow();
        if (!xw) return false;   // la ventana aun no existe: camino anterior
        bool ok = g_cfgWindow && p_eglCreateWindowSurface && p_eglSwapBuffers;
        if (ok) g_eglWin = p_eglCreateWindowSurface(g_eglDpy, g_eglCfg, (uintptr_t)xw, nullptr);
        ok = ok && g_eglWin && p_eglMakeCurrent(g_eglDpy, g_eglWin, g_eglWin, g_eglCtx);
        if (!ok)
        {
            std::fprintf(stderr, "[gl] presentacion directa no disponible (config de ventana %d, superficie %p): se usa la copia por la CPU\n", (int)g_cfgWindow, g_eglWin);
            g_eglWin = nullptr; p_eglMakeCurrent(g_eglDpy, g_eglPb, g_eglPb, g_eglCtx);
            DisplaySetDirect(-1); return false;
        }
        if (p_eglSwapInterval) p_eglSwapInterval(g_eglDpy, 0);
        DisplaySetDirect(1);
        std::fprintf(stderr, "[gl] presentacion directa en la ventana activada\n");
    }
    auto t0 = std::chrono::steady_clock::now();
    int ww = 1280, wh = 720;
    if (p_eglQuerySurface) { p_eglQuerySurface(g_eglDpy, g_eglWin, 0x3057, &ww); p_eglQuerySurface(g_eglDpy, g_eglWin, 0x3056, &wh); }
    if (ww <= 0 || wh <= 0) { ww = 1280; wh = 720; }   // 29DG: el EGL de la Switch no da el tamano de la ventana
    if (!g_rtFbo2) glGenFramebuffers(1, &g_rtFbo2);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, g_rtFbo2);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->tex, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    ScissorOff();
    glColorMask(1, 1, 1, 1); g_gc.colorMask = 15;
    QBegin();
    // la fila 0 de la pantalla esta en y=0 del destino; en la ventana y=0 es abajo: se voltea
    glBlitFramebuffer(0, 0, (GLint)w, (GLint)h, 0, wh, ww, 0, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    QEnd(0xFB000000u, 0);
    p_eglSwapBuffers(g_eglDpy, g_eglWin);
    PreFeedTick(); TironGl();
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    g_msFlush += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return true;
}

// 29DG: Switch: muestra en la ventana un fotograma que esta en la memoria (ARGB8888), p. ej. los videos Bink, que el juego
// decodifica por la CPU y no estan en un destino de dibujo de la GPU (PresentDirect no los encuentra). Se sube a una textura y
// se copia a la ventana (volteado) + swap. Debe llamarse desde el hilo de la GPU (el del contexto).
bool ShowPixels(const uint32_t* argb, uint32_t w, uint32_t h)
{
    if (!g_ok || !g_eglWin || !p_eglSwapBuffers || !argb || !w || !h) return false;
    static GLuint tex = 0, fbo = 0; static uint32_t tw = 0, th = 0;
    if (!tex) { glGenTextures(1, &tex); glGenFramebuffers(1, &fbo); }
    glBindTexture(GL_TEXTURE_2D, tex);
    if (tw != w || th != h)
    {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)w, (GLsizei)h, 0, GL_BGRA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        tw = w; th = h;
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)w, (GLsizei)h, GL_BGRA, GL_UNSIGNED_BYTE, argb);   // ARGB8888 en memoria = B,G,R,A
    int ww = 1280, wh = 720;
    if (p_eglQuerySurface) { p_eglQuerySurface(g_eglDpy, g_eglWin, 0x3057, &ww); p_eglQuerySurface(g_eglDpy, g_eglWin, 0x3056, &wh); }
    if (ww <= 0 || wh <= 0) { ww = 1280; wh = 720; }   // 29DG: el EGL de la Switch no da el tamano de la ventana
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    ScissorOff();
    glColorMask(1, 1, 1, 1); g_gc.colorMask = 15;
    glBlitFramebuffer(0, 0, (GLint)w, (GLint)h, 0, wh, ww, 0, GL_COLOR_BUFFER_BIT, GL_LINEAR);   // fila 0 arriba
    p_eglSwapBuffers(g_eglDpy, g_eglWin);
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    static int n = 0; if (n++ == 0) std::fprintf(stderr, "[gl] primer fotograma mostrado desde la memoria (%ux%u) en la ventana %dx%d\n", w, h, ww, wh);
    return true;
}

// ---- 23BA: lectura del fotograma en un hilo aparte (contexto OpenGL compartido) ------------------------
// El hilo de la GPU solo copia el frontbuffer a una textura propia (blit en la GPU) y pone una "fence"; el hilo de presentacion
// espera a la GPU, lee los pixeles y los entrega a la ventana. glReadPixels bloqueaba al hilo de la GPU 3-7 ms por fotograma
// (el driver d3d12 sincroniza). Si el hilo de presentacion va atrasado, se descarta el fotograma. OBLIVION_PRESENTTHREAD=0 lo quita.
void (*g_submitFn)(const uint32_t*, uint32_t, uint32_t) = nullptr;
struct PresSlot { GLuint tex = 0; uint32_t w = 0, h = 0, tw = 0, th = 0; GLsync fence = nullptr; uint64_t seq = 0; std::atomic<int> state{0}; };   // 0 libre, 1 lista, 2 leyendo
PresSlot g_ps[3]; std::mutex g_pmu; std::condition_variable g_pcv; std::atomic<int> g_presState{0}; uint64_t g_presSeq = 0; GLuint g_presFbo = 0;
long g_presDropped = 0;
void PresentThreadMain(void* ctx2, void* surf2)
{
    if (!p_eglMakeCurrent(g_eglDpy, surf2, surf2, ctx2)) { g_presState = -1; return; }
    g_presState = 1;
    GLuint fbo = 0; glGenFramebuffers(1, &fbo);
    std::vector<uint32_t> buf, out;
    for (;;)
    {
        int k = -1;
        {
            std::unique_lock<std::mutex> lk(g_pmu);
            g_pcv.wait(lk, [] { for (auto& s : g_ps) if (s.state.load() == 1) return true; return false; });
            uint64_t best = ~0ull;
            for (int i = 0; i < 3; i++) if (g_ps[i].state.load() == 1 && g_ps[i].seq < best) { best = g_ps[i].seq; k = i; }
            g_ps[k].state = 2;
        }
        PresSlot& s = g_ps[k];
        glClientWaitSync(s.fence, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
        glDeleteSync(s.fence); s.fence = nullptr;
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s.tex, 0);
        const size_t n = (size_t)s.w * s.h;
        buf.resize(n); out.resize(n);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        glReadPixels(0, 0, (GLsizei)s.w, (GLsizei)s.h, GL_RGBA, GL_UNSIGNED_BYTE, buf.data());
        for (size_t i = 0; i < n; i++) { uint32_t v = buf[i]; out[i] = (v & 0xFF00FF00u) | ((v & 0xFFu) << 16) | ((v >> 16) & 0xFFu); }
        uint32_t w = s.w, h = s.h;
        s.state = 0;
        if (g_submitFn) g_submitFn(out.data(), w, h);
    }
}
bool PresentThreaded(uint32_t addr, uint32_t w, uint32_t h)
{
    static const bool want = [] { const char* e = std::getenv("OBLIVION_PRESENTTHREAD"); return !(e && std::atoi(e) == 0); }();
    if (!want || g_presState.load() < 0) return false;
    RT* r = FrontRT(addr, w, h);
    if (!r) return false;
    if (g_presState.load() == 0)
    {
        static bool tried = false;
        if (tried) return false;
        tried = true;
        const int at[] = {0x3098, 3, 0x30FB, 3, 0x30FD, 1, 0x3038};
        void* ctx2 = p_eglCreateContext ? p_eglCreateContext(g_eglDpy, g_eglCfg, g_eglCtx, at) : nullptr;
        void* surf2 = nullptr;
        if (ctx2 && g_eglPb && p_eglCreatePbufferSurface) { const int pa[] = {0x3057, 16, 0x3056, 16, 0x3038}; surf2 = p_eglCreatePbufferSurface(g_eglDpy, g_eglCfg, pa); }
        if (!ctx2) { g_presState = -1; std::fprintf(stderr, "[gl] hilo de presentacion: no se pudo crear el contexto compartido\n"); return false; }
        std::thread(PresentThreadMain, ctx2, surf2).detach();
        for (int i = 0; i < 200 && g_presState.load() == 0; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        std::fprintf(stderr, "[gl] hilo de presentacion: %s\n", g_presState.load() == 1 ? "activo (lectura del fotograma fuera del hilo de la GPU)" : "fallo; se usa la lectura en el hilo de la GPU");
        if (g_presState.load() != 1) { g_presState = -1; return false; }
    }
    int k = -1;
    for (int i = 0; i < 3; i++) if (g_ps[i].state.load() == 0) { k = i; break; }
    if (k < 0) { g_presDropped++; return true; }   // el hilo de presentacion va atrasado: se descarta este fotograma
    PresSlot& s = g_ps[k];
    auto t0 = std::chrono::steady_clock::now();
    if (!s.tex || s.tw != w || s.th != h)
    {
        if (!s.tex) glGenTextures(1, &s.tex);
        glBindTexture(GL_TEXTURE_2D, s.tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        s.tw = w; s.th = h;
    }
    if (!g_rtFbo2) glGenFramebuffers(1, &g_rtFbo2);
    if (!g_presFbo) glGenFramebuffers(1, &g_presFbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, g_rtFbo2);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->tex, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_presFbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s.tex, 0);
    ScissorOff();
    glColorMask(1, 1, 1, 1); g_gc.colorMask = 15;
    glBlitFramebuffer(0, 0, (GLint)w, (GLint)h, 0, 0, (GLint)w, (GLint)h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    s.fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    glFlush();
    s.w = w; s.h = h;
    {
        std::lock_guard<std::mutex> lk(g_pmu);
        s.seq = ++g_presSeq; s.state = 1;
    }
    g_pcv.notify_one();
    g_msFlush += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return true;
}

// ---- Shaders ---------------------------------------------------------------------------------
const char* kVS = R"(#version 330 core
layout(location=0) in vec4 aP;
layout(location=1) in vec4 aI[15];
out vec4 vI[15];
void main(){ for(int k=0;k<15;k++) vI[k]=aI[k]; gl_Position=aP; }
)";

const char* kFSHead = R"(#version 330 core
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
layout(std140) uniform CODE { uvec4 uCode[1024]; };
uniform int uN;
uniform int uSwz[16];
#ifdef GLR_DEBUG
uniform int uStop; uniform int uDbgReg; int cnt=0; vec4 dbgOut=vec4(-9.0); bool stopped=false;
#endif
)";

const char* kFSBody = R"(
vec4 R[64]; vec4 O0; bool pred; bool killed; int a0; float prevS;
uint W(int i){ return uCode[i>>2][i&3]; }
float mulx(float a,float b){ return (a==0.0||b==0.0)?0.0:a*b; }
float sat(float x){ return clamp(x,0.0,1.0); }

vec4 sampleTex(int ci, vec2 uv){
    vec4 o = vec4(0.0,0.0,0.0,1.0);
    switch(ci){
)";

const char* kFSMain = R"(
    }
    int sw = uSwz[ci&15];
    vec4 r;
    for(int k=0;k<4;k++){ int s=(sw>>(3*k))&7; r[k] = s<4 ? o[s] : (s==4 ? 0.0 : 1.0); }
    return r;
}

vec4 getSrc(int n, uint w0, uint w1, uint w2){
    bool temp = n==1 ? ((w2>>31)&1u)!=0u : (n==2 ? ((w2>>30)&1u)!=0u : ((w2>>29)&1u)!=0u);
    uint reg = n==1 ? (w2>>16)&0xFFu : (n==2 ? (w2>>8)&0xFFu : w2&0xFFu);
    uint swz = n==1 ? (w1>>16)&0xFFu : (n==2 ? (w1>>8)&0xFFu : w1&0xFFu);
    bool neg = n==1 ? ((w1>>26)&1u)!=0u : (n==2 ? ((w1>>25)&1u)!=0u : ((w1>>24)&1u)!=0u);
    vec4 s; bool absv=false;
    if(temp){ s=R[reg&63u]; absv=((reg>>7)&1u)!=0u; }
    else {
        int ci=int(reg);
        if(((w1>>31)&1u)!=0u) ci+=a0;
        ci&=255; s=uC[ci]; absv=((w0>>7)&1u)!=0u;
    }
    vec4 o;
    for(int i=0;i<4;i++){ float x=s[(int((swz>>uint(2*i))&3u)+i)&3]; if(absv) x=abs(x); o[i]=neg?-x:x; }
    return o;
}

void wr(bool ex, uint dest, uint mask, vec4 v, bool clamp_){
    if(ex){
        if((dest&63u)!=0u) return;
        for(int i=0;i<4;i++) if(((mask>>uint(i))&1u)!=0u) O0[i]=clamp_?sat(v[i]):v[i];
    } else {
        uint d=dest&63u;
        for(int i=0;i<4;i++) if(((mask>>uint(i))&1u)!=0u) R[d][i]=clamp_?sat(v[i]):v[i];
    }
}

void alu(uint w0, uint w1, uint w2){
    bool isPred=((w1>>28)&1u)!=0u, predCond=((w1>>27)&1u)!=0u;
    if(isPred && pred!=predCond) return;
    uint vop=(w2>>24)&31u, sop=w0>>26;
    uint vdest=w0&63u, sdest=(w0>>8)&63u, vmask=(w0>>16)&15u, smask=(w0>>20)&15u;
    bool ex=((w0>>15)&1u)!=0u, vclamp=((w0>>24)&1u)!=0u, sclamp=((w0>>25)&1u)!=0u;
    if(ex && sdest==0u && vdest!=0u && vdest<16u) sdest=vdest;
    bool needB = !(vop==8u||vop==9u||vop==10u||vop==19u||vop==29u);
    bool needC = sop!=50u || vop==11u||vop==12u||vop==13u||vop==14u||vop==17u;
    vec4 a=getSrc(1,w0,w1,w2), b=vec4(0.0), c=vec4(0.0);
    if(needB) b=getSrc(2,w0,w1,w2);
    if(needC) c=getSrc(3,w0,w1,w2);
    vec4 r=vec4(0.0); bool wrote=true;
    switch(vop){
        case 0u: r=a+b; break;
        case 1u: for(int i=0;i<4;i++) r[i]=mulx(a[i],b[i]); break;
        case 2u: for(int i=0;i<4;i++) r[i]=a[i]>=b[i]?a[i]:b[i]; break;
        case 3u: for(int i=0;i<4;i++) r[i]=a[i]<b[i]?a[i]:b[i]; break;
        case 4u: for(int i=0;i<4;i++) r[i]=a[i]==b[i]?1.0:0.0; break;
        case 5u: for(int i=0;i<4;i++) r[i]=a[i]>b[i]?1.0:0.0; break;
        case 6u: for(int i=0;i<4;i++) r[i]=a[i]>=b[i]?1.0:0.0; break;
        case 7u: for(int i=0;i<4;i++) r[i]=a[i]!=b[i]?1.0:0.0; break;
        case 8u: r=a-floor(a); break;
        case 9u: r=trunc(a); break;
        case 10u: r=floor(a); break;
        case 11u: for(int i=0;i<4;i++) r[i]=mulx(a[i],b[i])+c[i]; break;
        case 12u: for(int i=0;i<4;i++) r[i]=a[i]==0.0?b[i]:c[i]; break;
        case 13u: for(int i=0;i<4;i++) r[i]=a[i]>=0.0?b[i]:c[i]; break;
        case 14u: for(int i=0;i<4;i++) r[i]=a[i]>0.0?b[i]:c[i]; break;
        case 15u: r=vec4(mulx(a.x,b.x)+mulx(a.y,b.y)+mulx(a.z,b.z)+mulx(a.w,b.w)); break;
        case 16u: r=vec4(mulx(a.x,b.x)+mulx(a.y,b.y)+mulx(a.z,b.z)); break;
        case 17u: r=vec4(mulx(a.x,b.x)+mulx(a.y,b.y)+c.x); break;
        case 19u: r=vec4(max(max(a.x,a.y),max(a.z,a.w))); break;
        case 20u: case 21u: case 22u: case 23u: {
            bool p = vop==20u ? (a.w==0.0 && b.w==0.0) : (vop==21u ? (a.w==0.0 && b.w!=0.0) : (vop==22u ? (a.w==0.0 && b.w>0.0) : (a.w==0.0 && b.w>=0.0)));
            pred=p; r=vec4(p?0.0:a.x+1.0); break; }
        case 24u: case 25u: case 26u: case 27u:
            for(int i=0;i<4;i++){
                bool k = vop==24u ? a[i]==b[i] : (vop==25u ? a[i]>b[i] : (vop==26u ? a[i]>=b[i] : a[i]!=b[i]));
                if(k) killed=true; r[i]=k?1.0:0.0;
            }
            break;
        case 28u: r=vec4(1.0, mulx(a.y,b.y), a.z, b.w); break;
        case 29u: a0=int(max(-256.0,min(255.0,floor(a.w+0.5)))); wrote=false; break;
        default: wrote=false; break;
    }
    uint one=0u, zero=0u;
    if(EXPMASK && ex){ sdest=vdest; one=vmask&smask; zero=((w0>>14)&1u)!=0u ? (~(vmask|smask))&15u : 0u; uint vm=vmask&~smask; smask&=~vmask; vmask=vm; }
    if(wrote) wr(ex,vdest,vmask,r,vclamp);
    if(EXPMASK && sop==50u && smask!=0u) wr(ex,sdest,smask,vec4(prevS),sclamp);
    if(one!=0u) wr(ex,vdest,one,vec4(1.0),false);
    if(zero!=0u) wr(ex,vdest,zero,vec4(0.0),false);
    if(sop!=50u){
        float x=c.w, y=c.x, s=0.0, sb=0.0; bool ok=true;
        if(sop>=42u && sop<=47u){
            uint swz3=w1&0xFFu; int ci=int(w2&0xFFu);
            if(((w1>>31)&1u)!=0u) ci+=a0;
            ci&=255;
            float cx=uC[ci][int(((swz3>>6)+3u)&3u)];
            if(((w0>>7)&1u)!=0u) cx=abs(cx);
            float rb=R[int(((sop&1u)|(((w2>>29)&1u)<<1)|(swz3&0x3Cu))&63u)][int(swz3&3u)];
            if(((w1>>24)&1u)!=0u){ cx=-cx; rb=-rb; }
            x=cx; sb=rb;
        }
        switch(sop){
            case 0u: s=x+y; break;
            case 2u: s=mulx(x,y); break;
            case 5u: s=x>=y?x:y; break;
            case 6u: s=x<y?x:y; break;
            case 7u: s=x==y?1.0:0.0; break;
            case 8u: s=x>y?1.0:0.0; break;
            case 9u: s=x>=y?1.0:0.0; break;
            case 10u: s=x!=y?1.0:0.0; break;
            case 11u: s=x-floor(x); break;
            case 12u: s=trunc(x); break;
            case 13u: s=floor(x); break;
            case 14u: s=exp2(x); break;
            case 15u: case 16u: s=log2(x); break;
            case 17u: case 18u: case 19u: s=1.0/x; break;
            case 20u: case 21u: case 22u: s=1.0/sqrt(x); break;
            case 23u: case 24u: {
                float f = sop==23u ? floor(x+0.5) : floor(x);
                a0=int(max(-256.0,min(255.0,f)));
                s = x>=y?x:y; break; }
            case 25u: s=x-y; break;
            case 42u: case 43u: s=x*sb; break;
            case 44u: case 45u: s=x+sb; break;
            case 46u: case 47u: s=x-sb; break;
            case 40u: s=sqrt(x); break;
            case 48u: s=sin(x); break;
            case 49u: s=cos(x); break;
            case 1u: s=x+prevS; break;
            case 3u: case 4u: s=x*prevS; break;
            case 26u: s=x-prevS; break;
            case 27u: pred=(x==0.0); s=pred?0.0:1.0; break;
            case 28u: pred=(x!=0.0); s=pred?0.0:1.0; break;
            case 29u: pred=(x>0.0); s=pred?0.0:1.0; break;
            case 30u: pred=(x>=0.0); s=pred?0.0:1.0; break;
            case 31u: pred=(x==1.0); s=pred?0.0:((x==0.0)?1.0:x); break;
            case 32u: { float v=x-1.0; pred=(v<=0.0); s=pred?0.0:v; break; }
            case 33u: pred=false; s=3.4e38; break;
            case 34u: pred=(x==0.0); s=pred?0.0:x; break;
            default: ok=false; break;
        }
        if(ok && smask!=0u) wr(ex,sdest,smask,vec4(s),sclamp);
        prevS=s;
    }
}

void tfetch(uint w0, uint w1){
    uint dst=(w0>>12)&63u, src=(w0>>5)&63u; int ci=int((w0>>20)&31u); uint swz=w1&0xFFFu;
    vec4 t=sampleTex(ci, R[src].xy);
    for(int k=0;k<4;k++){
        uint s=(swz>>uint(3*k))&7u;
        if(s<4u) R[dst][k]=t[int(s)]; else if(s==4u) R[dst][k]=0.0; else if(s==5u) R[dst][k]=1.0;
    }
}

bool boolc(uint ba){ uint wd=ba>>5; return ((uB[wd>>2][wd&3u]>>(ba&31u))&1u)!=0u; }

void runPS(){
    int jumps=0;
    for(int i=0;i<512;i++){
        int k=3*(i/2);
        if(k+2>=uN) break;
        uint lo,hi;
        if((i&1)==0){ lo=W(k); hi=W(k+1)&0xFFFFu; }
        else { lo=(W(k+1)>>16)|(W(k+2)<<16); hi=W(k+2)>>16; }
        uint op=(hi>>12)&15u;
        int addr=int(lo&0xFFFu), count=int((lo>>12)&7u); uint seq=(lo>>16)&0xFFFu;
        uint ba=(hi>>2)&0xFFu; bool cond=((hi>>10)&1u)!=0u;
        bool run=false, end=false;
        if(op==1u) run=true;
        else if(op==2u){ run=true; end=true; }
        else if(op==3u||op==13u) run=(boolc(ba)==cond);
        else if(op==4u||op==14u){ run=(boolc(ba)==cond); end=true; }
        else if(op==5u) run=(pred==cond);
        else if(op==6u){ run=(pred==cond); end=true; }
        else if(op==11u){
            bool unc=((lo>>13)&1u)!=0u, prd=((lo>>14)&1u)!=0u;
            bool take = unc || (prd ? (pred==cond) : (boolc(ba)==cond));
            if(take && jumps<10){ jumps++; i=int(lo&0x1FFFu)-1; continue; }
        }
        if(run){
            for(int j=0;j<count;j++){
                int ia=3*(addr+j);
                if(ia+2>=uN) break;
                uint a0w=W(ia), a1w=W(ia+1), a2w=W(ia+2);
                if(((seq>>uint(2*j))&1u)!=0u){
                    if((a0w&31u)==1u) tfetch(a0w,a1w);
                } else alu(a0w,a1w,a2w);
#ifdef GLR_DEBUG
                cnt++; if(cnt==uStop){ dbgOut=vec4(R[uDbgReg]); stopped=true; break; }
#endif
            }
#ifdef GLR_DEBUG
            if(stopped) break;
#endif
        }
        if(end) break;
    }
}

void main(){
    for(int k=0;k<64;k++) R[k]=vec4(0.0);
    for(int k=0;k<15;k++) R[k]=vI[k];
    O0=vec4(0.0); pred=false; killed=false; a0=0; prevS=0.0;
    runPS();
#ifdef GLR_DEBUG
    if(uStop>0){ oC=dbgOut; return; }
#endif
    if(killed || alphaFails(O0.w)) discard;
    oC=O0;
}
)";

bool g_debugShader = false;
std::string BuildFS()
{
    std::string s = kFSHead;
    if (g_debugShader) s.insert(std::strlen("#version 330 core\n"), "#define GLR_DEBUG 1\n");
    {   const char* e = std::getenv("OBLIVION_EXPMASK"); const bool on = !(e && std::atoi(e) == 0);
        s.insert(std::strlen("#version 330 core\n"), on ? "#define EXPMASK true\n" : "#define EXPMASK false\n"); }
    for (int i = 0; i < 16; i++) s += "uniform sampler2D uT" + std::to_string(i) + ";\n";
    s += kFSBody;
    for (int i = 0; i < 16; i++) s += "        case " + std::to_string(i) + ": o = textureLod(uT" + std::to_string(i) + ", uv, 0.0); break;\n";
    s += "        default: break;\n";
    s += kFSMain;
    return s;
}

GLuint Compile(GLenum type, const std::string& src)
{
    GLuint s = glCreateShader(type);
    const char* p = src.c_str();
    glShaderSource(s, 1, &p, nullptr);
    glCompileShader(s);
    GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok)
    {
        char log[4096]; GLsizei n = 0; glGetShaderInfoLog(s, sizeof log, &n, log);
        std::fprintf(stderr, "[gl] error de compilacion del shader (%s):\n%s\n", type == GL_VERTEX_SHADER ? "vertices" : "pixeles", log);
        return 0;
    }
    return s;
}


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
struct Gen
{
    std::string body;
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
        if (rel) { g.a0u = true; base = g.cname + "[(" + std::to_string(reg) + "+a0)&255]"; }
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
        case 29: g.a0u = true; g.body += "    a0 = int(max(-256.0, min(255.0, floor(a.w + 0.5))));\n"; wrote = false; break;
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
                if (relc) { g.a0u = true; cx = g.cname + "[(" + std::to_string(ci) + "+a0)&255]"; } else cx = g.cname + "[" + std::to_string(ci) + "]";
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
                e = std::string("a0 = int(max(-256.0, min(255.0, ") + (sop == 23 ? "floor(x + 0.5)" : "floor(x)") + "))); s = x >= y ? x : y;";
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
    if (sl.stride && sl.stride != stride) { g.bad = true; g.why = "dos strides en la misma fetch constant"; return; }
    sl.stride = stride; sl.lo = std::min(sl.lo, off); sl.hi = std::max(sl.hi, off + nd);
    std::string K = std::to_string(k);
    { char cb[160]; std::snprintf(cb, sizeof cb, "  // vfetch fmt=%u signo=%u entero=%u redondeo=%u exp=%d mini=%u stride=%u off=%d w1=%08X\n", fmt, (w1 >> 12) & 1, (w1 >> 13) & 1, (w1 >> 15) & 1, ((int)((w1 >> 24) & 63) ^ 32) - 32, (w1 >> 30) & 1, stride, off, w1); g.body += cb; }
    // 24CA (Xenia/XenosRecomp): el indice sale del componente elegido por los bits 30-31 de w0 (antes siempre .x). En la hierba
    // las lecturas de color y coordenadas de textura usan r1.y: con .x leian vertices al azar y la prueba de alfa la borraba.
    static const bool kSrcComp = [] { const char* e = std::getenv("OBLIVION_VFETCHCOMP"); return !(e && std::atoi(e) == 0); }();
    const std::string comp = std::string(".") + kC[kSrcComp ? (w0 >> 30) & 3 : 0];
    std::string ie = kFix ? (idxRound ? "int(floor(" + g.R(src) + comp + " + 0.5))" : "int(floor(" + g.R(src) + comp + "))") : "int(roundEven(" + g.R(src) + comp + "))";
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
std::string GenFS(const std::vector<uint32_t>& ps, bool noAlphaTest = false)
{
    Gen g;
    { uint32_t h = 2166136261u; for (uint32_t x : ps) { h ^= x; h *= 16777619u; } g_curPsHash = h; }
    GenFlow(g, ps.data(), ps.size());
    std::string s = kGenHead;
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
    if (g.usesDbg) s += "  vec4 dbgV = vec4(0.0);\n";
    {   // 29EW: en shaders sin saltos ni bucles (sin la maquina de estados "pc"), las lecturas que no estan dentro de una condicion usan
        // texture() con las derivadas implicitas (las mismas, calculadas por la GPU) en vez de textureGrad, mas lento en Maxwell.
        // OBLIVION_TEXGRADALL=1 mantiene textureGrad en todas.
        static const bool gradAll = std::getenv("OBLIVION_TEXGRADALL") != nullptr;
        const bool flow = g.body.find("pc = ") != std::string::npos;
        if (!flow && !gradAll)
        {
            static const std::regex txg(R"(TXG\((uT\d+), (vI\[\d+\]\.\w+), gX\[\d+\]\.\w+, gY\[\d+\]\.\w+\))");
            g.body = std::regex_replace(g.body, txg, "texture($1, $2)");
        }
        size_t q = 0; while ((q = g.body.find("TXG(", q)) != std::string::npos) { g.body.replace(q, 4, "textureGrad("); q += 12; }
        if (g.usesGrad && g.body.find("textureGrad(") != std::string::npos) s += "  vec4 gX[15]; vec4 gY[15]; for (int k = 0; k < 15; k++) { gX[k] = dFdx(vI[k]); gY[k] = dFdy(vI[k]); }\n";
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
    else s += "  if (killed || alphaFails(O0.w)) discard;\n  oC = O0;\n}\n";
    return s;
}

// ---- 22AM: shaders de vertices en la GPU ----------------------------------------------------------------
// Constantes de vertices en el bloque VCB (enlace 2): vC = regs 0x4000.., vB = booleanas 0x4900.., vP = escala/desplazamiento
// de la ventana (PA_CL_VPORT_*), vM.x = PA_CL_VTE_CNTL, vM.y = 1 si hay que recortar contra w = 0,1 (como la CPU),
// vS[k] = (posicion en uVB del dword 0 de la fetch constant k, endian).
const char* kVSHead = R"(#version 330 core
layout(std140) uniform VCB { vec4 vC[256]; uvec4 vB[2]; vec4 vP0; vec4 vP1; uvec4 vM; ivec4 vS[96]; };
uniform usamplerBuffer uVB;
layout(location=0) in vec4 aZ;   // atributo ficticio (siempre 0): el driver d3d12 descarta los dibujos sin ningun atributo
out vec4 vI[15];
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
uint vbw(int i, uint en) { return texelFetch(uVB, i).r; }   // 29ER: los datos ya llegan en el orden de bytes del host (VbCopy)
float h2f(uint h)
{
    uint e = (h >> 10) & 31u, m = h & 1023u; float v;
    if (e == 0u) v = float(m) * exp2(-24.0);
    else v = float(m | 1024u) * exp2(float(e) - 25.0);   // 24BZ: en la Xbox el exponente 31 es un numero normal (rango ampliado, sin inf/NaN)
    return (h & 32768u) != 0u ? -v : v;
}
)";

std::string GenVS(const std::vector<uint32_t>& vs, Gen& g)
{
    g.vs = true; g.cname = "vC"; g.bname = "vB";
    GenFlow(g, vs.data(), vs.size());
    std::string s = kVSHead;
    {   // 29ER: en los shaders de vertices, multiplicaciones normales (el caso 0*inf = 0 de la Xbox casi no existe aqui y su emulacion
        // triplicaba el codigo: ~10 KB -> ~3,6 KB de media). OBLIVION_VSEXACT=1 vuelve a la emulacion exacta.
        static const bool exact = std::getenv("OBLIVION_VSEXACT") != nullptr;
        if (!exact)
        {
            auto def = [&](const std::string& head, const std::string& body) { size_t a = s.find(head); if (a == std::string::npos) return; size_t b = s.find('\n', a); s.replace(a, b - a, head + " " + body); };
            def("float mulx(float a, float b)", "{ return a * b; }");
            def("vec4 mulx4(vec4 a, vec4 b)", "{ return a * b; }");
            def("vec4 vmax(vec4 a, vec4 b)", "{ return max(a, b); }");
            def("vec4 vmin(vec4 a, vec4 b)", "{ return min(a, b); }");
            def("vec4 mulf4(vec4 a, vec4 b)", "{ return a * b; }");
            def("vec4 madf4(vec4 a, vec4 b, vec4 c)", "{ return a * b + c; }");
            def("float dp4f(vec4 a, vec4 b)", "{ return dot(a, b); }");
            def("float dp3f(vec3 a, vec3 b)", "{ return dot(a, b); }");
            def("float dp2f(vec2 a, vec2 b)", "{ return dot(a, b); }");
        }
    }
    s += "void main() {\n  vec4 oI[16]; for (int k = 0; k < 16; k++) oI[k] = vec4(0.0);\n  vec4 oP = vec4(0.0); bool pred = false; int a0 = 0; float prevS = 0.0; bool killed = false;\n";
    for (int r : g.regs) s += "  vec4 r" + std::to_string(r) + (r == 0 ? " = vec4(float(gl_VertexID), 0.0, 0.0, 0.0);\n" : " = vec4(0.0);\n");
    s += g.body;
    s += "  for (int k = 0; k < 15; k++) vI[k] = oI[k];\n  if (aZ.x > 1e30) oP.w = 0.0;\n";
    // proyeccion: misma formula que Project() de la CPU + la conversion de Draw(); con VTX_W0_FMT la W de recorte es la del shader
    // (igual para w > 0 y correcta en coordenadas homogeneas para el recorte de los vertices de detras)
    s += R"(  float x = oP.x, y = oP.y, z = oP.z, w = oP.w; uint vte = vM.x;
  bool w0 = (vte & 0x400u) != 0u;
  float invw = w0 ? (w != 0.0 ? 1.0 / w : 1.0) : (w != 0.0 ? w : 1.0);
  if ((vte & 0x100u) == 0u) { x *= invw; y *= invw; }
  if ((vte & 0x200u) == 0u) z *= invw;
  if ((vte & 0x10u) != 0u) z *= vP1.x;
  if ((vte & 0x20u) != 0u) z += vP1.y;
  if ((vte & 1u) != 0u) x *= vP0.x;
  if ((vte & 2u) != 0u) x += vP0.y;
  if ((vte & 4u) != 0u) y *= vP0.z;
  if ((vte & 8u) != 0u) y += vP0.w;
  x += vP1.z; y += vP1.z;
  float W = (w0 && w != 0.0) ? w : (invw > 1e-20 ? 1.0 / invw : 1.0);
  gl_Position = vec4((x / 1280.0 * 2.0 - 1.0) * W, (y / (vP1.w > 0.0 ? vP1.w : 720.0) * 2.0 - 1.0) * W, (z * 2.0 - 1.0) * W, W);
  gl_ClipDistance[0] = vM.y != 0u ? w - 0.1 : 1.0;
  gl_ClipDistance[1] = vM.z != 0u ? oP.z : 1.0;
  gl_ClipDistance[2] = vM.z != 0u ? oP.w - oP.z : 1.0;
}
)";
    return s;
}

// ---- Contexto (EGL sin ventana) -----------------------------------------------------------------
#ifdef __SWITCH__
// 29DS: motor deko3d. Las funciones de OpenGL del motor salen de dkgl.cpp (hechas con deko3d) en vez de EGL/Mesa.
static unsigned DkQuerySurface(void*, void*, int a, int* v) { *v = a == 0x3057 ? 1280 : 720; return 1; }
static unsigned DkSwapInterval(void*, int) { return 1; }
static unsigned DkMakeCurrent(void*, void*, void*, void*) { return 1; }
static bool CreateContextDeko()
{
    if (!::dkgl::Init()) { std::fprintf(stderr, "[gl] deko3d no arranco\n"); return false; }
#define X(ret, name, args) name = reinterpret_cast<ret (*) args>(::dkgl::GetProc(#name)); if (!name) { std::fprintf(stderr, "[gl] dkgl: falta %s\n", #name); return false; }
    GLFN_LIST(X)
#undef X
    glBufferStorage_ = reinterpret_cast<void (*)(GLenum, GLsizeiptr, const void*, GLbitfield)>(::dkgl::GetProc("glBufferStorage"));
    static int dummy; g_eglDpy = &dummy; g_eglCtx = &dummy; g_eglWin = &dummy; g_eglPb = &dummy; g_cfgWindow = true;
    p_eglSwapBuffers = ::dkgl::SwapBuffers; p_eglQuerySurface = DkQuerySurface; p_eglSwapInterval = DkSwapInterval; p_eglMakeCurrent = DkMakeCurrent;
    DisplaySetDirect(1);
    g_renderer = "deko3d (dkgl)";
    std::fprintf(stderr, "[gl] motor deko3d (dkgl): las funciones de OpenGL van directas a la GPU, sin Mesa\n");
    return true;
}
#endif
bool CreateContext()
{
#ifdef __SWITCH__
    if (::dkc::Enabled()) return CreateContextDeko();
#endif
    void* l = dlopen("libEGL.so.1", RTLD_NOW | RTLD_GLOBAL);
    if (!l) { std::fprintf(stderr, "[gl] no se encontro libEGL.so.1 (sudo apt install -y libegl1 libgl1-mesa-dri)\n"); return false; }
    typedef void* (*PGPA)(const char*);
    PGPA gpa = (PGPA)dlsym(l, "eglGetProcAddress");
    auto eglInitialize = (unsigned (*)(void*, int*, int*))dlsym(l, "eglInitialize");
    auto eglBindAPI = (unsigned (*)(unsigned))dlsym(l, "eglBindAPI");
    auto eglChooseConfig = (unsigned (*)(void*, const int*, void**, int, int*))dlsym(l, "eglChooseConfig");
    auto eglCreateContext = (void* (*)(void*, void*, void*, const int*))dlsym(l, "eglCreateContext");
    auto eglMakeCurrent = (unsigned (*)(void*, void*, void*, void*))dlsym(l, "eglMakeCurrent");
    auto eglGetDisplay = (void* (*)(void*))dlsym(l, "eglGetDisplay");
    auto eglCreatePbufferSurface = (void* (*)(void*, void*, const int*))dlsym(l, "eglCreatePbufferSurface");
    auto eglGetPlatformDisplay = (void* (*)(unsigned, void*, const intptr_t*))gpa("eglGetPlatformDisplayEXT");
    if (!gpa || !eglInitialize || !eglBindAPI || !eglChooseConfig || !eglCreateContext || !eglMakeCurrent) { std::fprintf(stderr, "[gl] libEGL incompleta\n"); return false; }
    const char* mode = std::getenv("OBLIVION_GLEGL");   // "surfaceless" o "default"
    bool okCtx = false;
#ifdef __SWITCH__
    {   // 29DA: en la Switch, como la sonda (que funciono): superficie de la ventana desde el principio, sin pbuffer.
        // Cada paso deja una linea en el registro (en la primera prueba la consola entera se colgo al empezar los graficos).
        auto eglCreateWindowSurface = (void* (*)(void*, void*, uintptr_t, const int*))dlsym(l, "eglCreateWindowSurface");
        std::fprintf(stderr, "[gl] switch: eglGetDisplay\n");
        void* dpy = eglGetDisplay(nullptr);
        int maj = 0, min = 0;
        std::fprintf(stderr, "[gl] switch: eglInitialize (pantalla %p)\n", dpy);
        if (!dpy || !eglInitialize(dpy, &maj, &min)) { std::fprintf(stderr, "[gl] switch: eglInitialize fallo\n"); return false; }
        eglBindAPI(0x30A2);   // EGL_OPENGL_API
        const int ca[] = {0x3040, 8, 0x3024, 8, 0x3023, 8, 0x3022, 8, 0x3021, 8, 0x3025, 24, 0x3026, 8, 0x3038};   // OPENGL_BIT, RGBA8, profundidad 24, stencil 8
        void* cfg = nullptr; int n = 0;
        std::fprintf(stderr, "[gl] switch: EGL %d.%d, eglChooseConfig\n", maj, min);
        if (!eglChooseConfig(dpy, ca, &cfg, 1, &n) || n < 1) { std::fprintf(stderr, "[gl] switch: sin configuracion\n"); return false; }
        std::fprintf(stderr, "[gl] switch: eglCreateWindowSurface\n");
        void* surf = eglCreateWindowSurface ? eglCreateWindowSurface(dpy, cfg, (uintptr_t)DisplayXWindow(), nullptr) : nullptr;
        if (!surf) { std::fprintf(stderr, "[gl] switch: no se pudo crear la superficie de la ventana\n"); return false; }
        const int at[] = {0x30FD, 1, 0x3098, 3, 0x30FB, 3, 0x3038};   // perfil core, GL 3.3
        std::fprintf(stderr, "[gl] switch: eglCreateContext\n");
        void* ctx = eglCreateContext(dpy, cfg, nullptr, at);
        if (!ctx) { std::fprintf(stderr, "[gl] switch: no se pudo crear el contexto\n"); return false; }
        std::fprintf(stderr, "[gl] switch: eglMakeCurrent\n");
        if (!eglMakeCurrent(dpy, surf, surf, ctx)) { std::fprintf(stderr, "[gl] switch: eglMakeCurrent fallo\n"); return false; }
        g_eglDpy = dpy; g_eglCfg = cfg; g_eglCtx = ctx; g_eglPb = surf; g_eglWin = surf; g_cfgWindow = true;
        p_eglMakeCurrent = eglMakeCurrent; p_eglCreateContext = eglCreateContext; p_eglCreatePbufferSurface = eglCreatePbufferSurface;
        p_eglCreateWindowSurface = eglCreateWindowSurface;
        p_eglSwapBuffers = (unsigned (*)(void*, void*))dlsym(l, "eglSwapBuffers");
        p_eglSwapInterval = (unsigned (*)(void*, int))dlsym(l, "eglSwapInterval");
        p_eglQuerySurface = (unsigned (*)(void*, void*, int, int*))dlsym(l, "eglQuerySurface");
        DisplaySetDirect(1);
        {   // 29DL: sin esperar a la sincronia vertical (OBLIVION_VSYNC=1 la activa): en la consola presentar con espera se llevaba
            // ~40% del hilo de la GPU (nwindowDequeueBuffer/QueueBuffer esperando un bufer libre)
            const char* vs = std::getenv("OBLIVION_VSYNC"); const int iv = vs ? std::atoi(vs) : 0;
            unsigned ok = p_eglSwapInterval ? p_eglSwapInterval(dpy, iv) : 0;
            std::fprintf(stderr, "[gl] switch: sincronia vertical %s (eglSwapInterval %d: %s)\n", iv ? "activada" : "desactivada", iv, ok ? "ok" : "fallo");
        }
        okCtx = true;
        std::fprintf(stderr, "[gl] switch: contexto listo, cargando funciones GL\n");
    }
#endif
    for (int attempt = 0; attempt < 2 && !okCtx; attempt++)
    {
        bool surfaceless = attempt == 0 ? (mode && !std::strcmp(mode, "surfaceless")) : !(mode && !std::strcmp(mode, "surfaceless"));
        void* dpy = nullptr;
        if (surfaceless) { if (eglGetPlatformDisplay) dpy = eglGetPlatformDisplay(0x31DD, nullptr, nullptr); }
        else if (eglGetDisplay) dpy = eglGetDisplay(nullptr);
        if (!dpy) continue;
        int maj, min;
        if (!eglInitialize(dpy, &maj, &min)) continue;
        eglBindAPI(0x30A2);   // EGL_OPENGL_API
        const int ca[] = {0x3033, 1, 0x3040, 8, 0x3038};   // PBUFFER_BIT, OPENGL_BIT
        const int caw[] = {0x3033, 5, 0x3040, 8, 0x3024, 8, 0x3023, 8, 0x3022, 8, 0x3038};   // + WINDOW_BIT, RGB8 (para presentar en la ventana)
        void* cfg = nullptr; int n = 0;
        g_cfgWindow = !surfaceless && eglChooseConfig(dpy, caw, &cfg, 1, &n) && n >= 1;
        if (!g_cfgWindow && (!eglChooseConfig(dpy, ca, &cfg, 1, &n) || n < 1)) continue;
        const int at[] = {0x3098, 3, 0x30FB, 3, 0x30FD, 1, 0x3038};   // GL 3.3, perfil core
        void* ctx = eglCreateContext(dpy, cfg, nullptr, at);
        if (!ctx) continue;
        void* surf = nullptr;
        if (!surfaceless && eglCreatePbufferSurface) { const int pa[] = {0x3057, 16, 0x3056, 16, 0x3038}; surf = eglCreatePbufferSurface(dpy, cfg, pa); }
        if (!eglMakeCurrent(dpy, surf, surf, ctx)) continue;
        okCtx = true;
        g_eglDpy = dpy; g_eglCfg = cfg; g_eglCtx = ctx; g_eglPb = surf;
        p_eglMakeCurrent = eglMakeCurrent;
        p_eglCreateContext = eglCreateContext; p_eglCreatePbufferSurface = eglCreatePbufferSurface;
        p_eglCreateWindowSurface = (void* (*)(void*, void*, uintptr_t, const int*))dlsym(l, "eglCreateWindowSurface");
        p_eglSwapBuffers = (unsigned (*)(void*, void*))dlsym(l, "eglSwapBuffers");
        p_eglSwapInterval = (unsigned (*)(void*, int))dlsym(l, "eglSwapInterval");
        p_eglQuerySurface = (unsigned (*)(void*, void*, int, int*))dlsym(l, "eglQuerySurface");
        std::fprintf(stderr, "[gl] contexto EGL (%s)\n", surfaceless ? "sin superficie" : "pantalla por defecto + pbuffer");
    }
    if (!okCtx) { std::fprintf(stderr, "[gl] no se pudo crear un contexto OpenGL 3.3\n"); return false; }
#define X(ret, name, args) name = reinterpret_cast<ret (*) args>(gpa(#name)); if (!name) { std::fprintf(stderr, "[gl] falta %s\n", #name); return false; }
    GLFN_LIST(X)
    glBufferStorage_ = reinterpret_cast<void (*)(GLenum, GLsizeiptr, const void*, GLbitfield)>(gpa("glBufferStorage"));
#undef X
    g_renderer = (const char*)glGetString(GL_RENDERER);
    std::fprintf(stderr, "[gl] OpenGL %s | %s\n", (const char*)glGetString(GL_VERSION), g_renderer.c_str());
    return true;
}

struct Prog { GLuint id = 0; GLint locSwz = -1, locN = -1; bool bad = false; bool swzSet = false; GLint lastSwz[16] = {};
              bool cAll = true; std::vector<std::pair<int, int>> cRanges; uint64_t cMask[4] = {~0ull, ~0ull, ~0ull, ~0ull}; };   // 29CS: constantes de pixeles usadas
std::map<uint64_t, Prog> g_progs;
GLuint g_vsObj = 0;
bool g_interp = false;   // OBLIVION_GLINTERP=1: interprete generico en vez de shaders traducidos (lento de compilar, solo para pruebas)
uint64_t Fnv64(const std::string& s) { uint64_t h = 1469598103934665603ull; for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; } return h; }

// 22AM: shader de vertices traducido (uno por microcodigo)
struct VsObj { GLuint obj = 0; bool bad = false; std::string src, why; std::vector<VSlot> slots; uint64_t key = 0; uint32_t hash = 0;
               bool cAll = true; std::vector<std::pair<int, int>> cRanges; };   // 29CR: constantes usadas (rangos [ini, fin)) o todas
std::map<uint64_t, VsObj> g_vsObjs;
// 29HZ: precompilar en segundo plano los shaders de pixeles del paquete del juego (disco1/data/Shaders/shaderpackage.sdp, 241 .pso).
// Los de pixeles que usa el juego son esos mismos tal cual (prueba en el PC: 50 de 51); los de vertices no (el D3D del juego reescribe
// sus vfetch segun la declaracion de vertices), esos solo se conocen jugando. Cada fotograma, si el hilo de los shaders tiene poco
// encargado, se genera el GLSL del siguiente (primero todos sin la variante sin descarte, luego con ella) y se le pasa a dkgl.
// Solo con deko3d (la cache DKSH de la SD). OBLIVION_SHPRE=0 lo quita.
// 29IB: tirones vistos desde el motor: fotograma de mas de 150 ms con el desglose de las texturas nuevas (descomponer y ordenar los
// bloques DXT, comprobar los niveles de detalle, decodificar pixel a pixel los demas formatos, subir) y cuanto paso el hilo de la GPU
// trabajando o esperando a que el juego le mande comandos (si espera, el lento es el hilo del juego). Hasta 300 lineas.
void TironGl()
{
    static auto last = std::chrono::steady_clock::now(); static double l[6] = {}; static long ln = 0, lnd = 0; static uint64_t lb = 0; static int nLog = 0; static uint32_t fr = 0;
    const auto now = std::chrono::steady_clock::now(); fr++;
    const double ms = std::chrono::duration<double, std::milli>(now - last).count(); last = now;
    const double c[6] = {g_tbDxt, g_tbChk, g_tbTexel, g_tbUp, g_sHash, ::GpuRingBusyMsPub()};
    double room = 0, blk = 0; long nb = 0;
#ifdef __SWITCH__
    { static double lr = 0, lk = 0; static long lnb = 0; room = ::DkBlockMs(0) - lr; blk = ::DkBlockMs(1) - lk; nb = (long)::DkBlockMs(2) - lnb; lr += room; lk += blk; lnb += nb; }
#endif
    if (ms > 150 && fr > 30 && nLog < 300)
    {
        nLog++;
        if (nb) std::fprintf(stderr, "[tiron gl] memoria de la GPU: %ld bloques nuevos, %.0f ms mirando si caben, %.0f ms creandolos%s\n", nb, room, blk,
#ifdef __SWITCH__
                             (std::string("; bloques repartidos de 16 MB: ") + std::to_string((long)::DkBlockMs(3))).c_str()
#else
                             ""
#endif
                             );
        std::fprintf(stderr, "[tiron gl] %.0f ms | texturas nuevas %ld (%ld DXT, %llu KB): bloques DXT %.0f ms, comprobar niveles %.0f ms, pixel a pixel %.0f ms, subir %.0f ms; huellas %.0f ms | hilo de la GPU trabajando %.0f ms, esperando al juego %.0f ms\n",
                     ms, g_tbNew - ln, g_tbNewDxt - lnd, (unsigned long long)((g_tbBytes - lb) >> 10), c[0] - l[0], c[1] - l[1], c[2] - l[2], c[3] - l[3], c[4] - l[4], c[5] - l[5], ms - (c[5] - l[5]));
    }
    for (int k = 0; k < 6; k++) l[k] = c[k];
    ln = g_tbNew; lnd = g_tbNewDxt; lb = g_tbBytes;
}
void PreFeedTick()
{
#ifdef __SWITCH__
    static int state = 0; static std::vector<std::vector<uint32_t>> ps; static size_t next = 0; static int pass = 0, fed = 0; static uint32_t frames = 0;
    if (state == 2) return;
    if (state == 0)
    {
        state = 2;
        if (g_interp || g_renderer.compare(0, 6, "deko3d") != 0) return;
        if (const char* e = std::getenv("OBLIVION_SHPRE"); e && std::atoi(e) == 0) return;
        const char* gd = std::getenv("OBLIVION_GAME_DIR");
        const std::string fn = std::string(gd ? gd : ".") + "/data/Shaders/shaderpackage.sdp";
        std::vector<unsigned char> d;
        if (FILE* f = std::fopen(fn.c_str(), "rb")) { std::fseek(f, 0, SEEK_END); long n = std::ftell(f); std::rewind(f); if (n > 0) { d.resize(n); if (std::fread(d.data(), 1, n, f) != (size_t)n) d.clear(); } std::fclose(f); }
        auto be = [&](size_t o) { return (uint32_t)d[o] << 24 | (uint32_t)d[o + 1] << 16 | (uint32_t)d[o + 2] << 8 | d[o + 3]; };
        for (size_t p = 12; p + 260 <= d.size(); )
        {   // entrada: nombre (256 bytes), tamano (BE), contenedor de shader de Xenos (cabecera: +4 tamano virtual, +8 microcodigo en bytes)
            const uint32_t sz = be(p + 256); const size_t c = p + 260;
            if (c + sz > d.size()) break;
            const char* nm = (const char*)&d[p]; const size_t ln = strnlen(nm, 256);
            if (ln > 4 && !strcasecmp(nm + ln - 4, ".pso") && sz >= 12 && d[c] == 0x10 && d[c + 1] == 0x2A)
            {
                const uint32_t v = be(c + 4), m = be(c + 8);
                if (v + m <= sz && m >= 12 && !(m & 3)) { std::vector<uint32_t> w(m / 4); for (uint32_t i = 0; i < m / 4; i++) w[i] = be(c + v + 4 * i); ps.push_back(std::move(w)); }
            }
            p = c + sz;
        }
        std::fprintf(stderr, "[shaders] paquete del juego: %zu shaders de pixeles para precompilar (%s)\n", ps.size(), d.empty() ? "no se pudo leer" : "en segundo plano");
        if (!ps.empty()) state = 1;
        return;
    }
    if (++frames < 600) return;   // no durante el arranque y la primera carga
    if (::dkgl::PrecompileQueued() >= 2) return;
    const uint32_t keepHash = g_curPsHash;
    for (int k = 0; k < 4 && state == 1; k++)
    {
        const std::string src = GenFS(ps[next], pass == 1);
        fed++;
        if (++next == ps.size()) { next = 0; if (++pass == 2) state = 2; }
        if (::dkgl::Precompile(GL_FRAGMENT_SHADER, src)) break;
    }
    g_curPsHash = keepHash;
    if (state == 2 || fed % 100 == 0) ::dkgl::PrecompileReport((int)ps.size() * 2, fed);
#endif
}

VsObj& GetVS(const std::vector<uint32_t>& vs)
{
    uint64_t key = ((uint64_t)HashV(vs) << 32) | (uint32_t)vs.size();
    auto it = g_vsObjs.find(key);
    if (it != g_vsObjs.end()) return it->second;
    VsObj& V = g_vsObjs[key];
    V.key = key; V.hash = HashV(vs);
    Gen g;
    V.src = GenVS(vs, g);
    {   // 29CR: que constantes lee el shader (vC[N]); con direccionamiento relativo (vC[(N+a0)&255]) se copian todas
        bool used[256] = {}; bool rel = false; size_t p = 0;
        while ((p = V.src.find("vC[", p)) != std::string::npos)
        {
            p += 3;
            if (p < V.src.size() && std::isdigit((unsigned char)V.src[p]))
            {
                int n = 0; size_t q = p; while (q < V.src.size() && std::isdigit((unsigned char)V.src[q])) n = n * 10 + (V.src[q++] - '0');
                if (q < V.src.size() && V.src[q] == ']' && n < 256) used[n] = true; else rel = true;
            }
            else rel = true;
        }
        if (!rel)
        {
            V.cAll = false;
            for (int i = 0; i < 256; )
            {
                if (!used[i]) { i++; continue; }
                int j = i; while (j < 256 && used[j]) j++;
                V.cRanges.push_back({i, j}); i = j;
            }
        }
    }
    for (auto& e : g.slots) V.slots.push_back(e.second);
    if (g.bad) { V.bad = true; V.why = g.why; }
    else if (V.slots.empty()) { V.bad = true; V.why = "no lee vertices"; }
    else
    {
        V.obj = Compile(GL_VERTEX_SHADER, V.src);
        if (!V.obj) { V.bad = true; V.why = "no compila"; if (std::getenv("OBLIVION_GLDUMP")) std::fprintf(stderr, "%s\n", V.src.c_str()); }
    }
    std::fprintf(stderr, "[gl] shader de vertices %08X (%zu dwords): %s%s\n", V.hash, vs.size(), V.bad ? "en la CPU: " : "en la GPU", V.bad ? V.why.c_str() : "");
    if (g.memexp) std::fprintf(stderr, "[gl] AVISO: el shader de vertices %08X escribe en memoria (memexport, %d escrituras a eA/eM) y eso aun no se emula\n", V.hash, g.memexp);
    if (std::getenv("OBLIVION_VSDUMP")) {
#ifdef __SWITCH__
        static const char* kDir = [] { mkdir("sdmc:/oblivion/dump", 0777); return "sdmc:/oblivion/dump/"; }();   // 29EQ: en la Switch el directorio actual no es el del juego
#else
        static const char* kDir = "";
#endif
        char fn[96]; std::snprintf(fn, sizeof fn, "%svs_%08X.glsl", kDir, V.hash); if (FILE* f = std::fopen(fn, "w")) { std::fputs(V.src.c_str(), f); std::fclose(f); }
        std::snprintf(fn, sizeof fn, "%svs_%08X.bin", kDir, V.hash); if (FILE* f = std::fopen(fn, "wb")) { for (uint32_t w : vs) { uint32_t b = __builtin_bswap32(w); std::fwrite(&b, 4, 1, f); } std::fclose(f); } }
    return V;
}

Prog& GetProg(const std::vector<uint32_t>& ps, VsObj* V = nullptr, bool noAT = false)
{
    uint64_t key = ((uint64_t)HashV(ps) << 32) | (uint32_t)ps.size();
    if (V) key ^= V->key * 0x9E3779B97F4A7C15ull + 0x5851F42D4C957F2Dull;
    if (noAT) key ^= 0xA17E57D15CA2D000ull;   // 29EX: variante sin discard
    auto it = g_progs.find(key);
    if (it != g_progs.end()) return it->second;
    Prog& P = g_progs[key];
    auto t0 = std::chrono::steady_clock::now();
    std::string src = g_interp ? BuildFS() : GenFS(ps, noAT);
    {   // 29CS: constantes uC[N] que lee el shader de pixeles (con direccionamiento relativo: todas)
        bool used[256] = {}; bool rel = false; size_t p = 0;
        while ((p = src.find("uC[", p)) != std::string::npos)
        {
            p += 3;
            if (p < src.size() && std::isdigit((unsigned char)src[p]))
            {
                int n = 0; size_t q = p; while (q < src.size() && std::isdigit((unsigned char)src[q])) n = n * 10 + (src[q++] - '0');
                if (q < src.size() && src[q] == ']' && n < 256) used[n] = true; else if (n != 256) rel = true;
            }
            else rel = true;
        }
        if (!rel)
        {
            P.cAll = false; for (auto& m : P.cMask) m = 0;
            for (int i = 0; i < 256; i++) if (used[i]) P.cMask[i >> 6] |= 1ull << (i & 63);
            for (int i = 0; i < 256; ) { if (!used[i]) { i++; continue; } int j = i; while (j < 256 && used[j]) j++; P.cRanges.push_back({i, j}); i = j; }
        }
    }
    if (std::getenv("OBLIVION_PSDUMP"))
    {   // diagnostico: guarda el GLSL de cada shader de pixeles como ps_<hash de la captura>.glsl
        uint32_t h = 2166136261u; for (uint32_t x : ps) { h ^= x; h *= 16777619u; }
#ifdef __SWITCH__
        static const char* kDir = [] { mkdir("sdmc:/oblivion/dump", 0777); return "sdmc:/oblivion/dump/"; }();   // 29ES
#else
        static const char* kDir = "";
#endif
        char nm[96]; std::snprintf(nm, sizeof nm, "%sps_%08X.glsl", kDir, h);
        if (FILE* f = std::fopen(nm, "w")) { std::fputs(src.c_str(), f); std::fclose(f); }
        std::snprintf(nm, sizeof nm, "%sps_%08X.bin", kDir, h); if (FILE* f = std::fopen(nm, "wb")) { for (uint32_t w : ps) { uint32_t b = __builtin_bswap32(w); std::fwrite(&b, 4, 1, f); } std::fclose(f); }
    }
    uint64_t sh = Fnv64(src) ^ Fnv64(g_renderer) * 31 ^ (V ? Fnv64(V->src) * 131 : 0);
    char fn[160]; std::snprintf(fn, sizeof fn, "oblivion_glcache/%016llx.bin", (unsigned long long)sh);
    GLuint prog = glCreateProgram();
    bool linked = false, fromCache = false;
    GLint nfmt = 0; glGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS, &nfmt);
    if (nfmt > 0)
        if (FILE* f = std::fopen(fn, "rb"))
        {
            uint32_t fmt = 0, len = 0;
            if (std::fread(&fmt, 4, 1, f) == 1 && std::fread(&len, 4, 1, f) == 1 && len > 0 && len < (64u << 20))
            {
                std::vector<uint8_t> buf(len);
                if (std::fread(buf.data(), 1, len, f) == len)
                {
                    glProgramBinary(prog, fmt, buf.data(), (GLsizei)len);
                    GLint ok = 0; glGetProgramiv(prog, GL_LINK_STATUS, &ok);
                    linked = fromCache = ok != 0;
                }
            }
            std::fclose(f);
        }
    if (!linked)
    {
        GLuint fs = Compile(GL_FRAGMENT_SHADER, src);
        if (!fs) { P.bad = true; std::fprintf(stderr, "[gl] shader de pixeles %08X (%zu dwords) no compila; se usa la CPU para sus dibujos\n", (unsigned)HashV(ps), ps.size()); if (std::getenv("OBLIVION_GLDUMP")) std::fprintf(stderr, "%s\n", src.c_str()); return P; }
        glAttachShader(prog, V ? V->obj : g_vsObj); glAttachShader(prog, fs);
        if (nfmt > 0) glProgramParameteri(prog, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, 1);
        glLinkProgram(prog);
        GLint ok = 0; glGetProgramiv(prog, GL_LINK_STATUS, &ok);
        if (!ok) { char log[4096]; GLsizei nn = 0; glGetProgramInfoLog(prog, sizeof log, &nn, log); std::fprintf(stderr, "[gl] error al enlazar el shader %08X: %s\n", (unsigned)HashV(ps), log); P.bad = true; return P; }
        if (nfmt > 0)
        {
            GLint len = 0; glGetProgramiv(prog, GL_PROGRAM_BINARY_LENGTH, &len);
            if (len > 0)
            {
                std::vector<uint8_t> buf(len); GLsizei got = 0; GLenum fmt = 0;
                glGetProgramBinary(prog, len, &got, &fmt, buf.data());
                if (got > 0)
                {
                    if (system("mkdir -p oblivion_glcache")) {}
                    if (FILE* f = std::fopen(fn, "wb")) { uint32_t u = (uint32_t)fmt, l = (uint32_t)got; std::fwrite(&u, 4, 1, f); std::fwrite(&l, 4, 1, f); std::fwrite(buf.data(), 1, got, f); std::fclose(f); }
                }
            }
        }
    }
    P.id = prog;
    glUseProgram(prog); g_gc.prog = prog;
    for (int i = 0; i < 16; i++) { std::string nm = "uT" + std::to_string(i); GLint l = glGetUniformLocation(prog, nm.c_str()); if (l >= 0) glUniform1i(l, i); }
    P.locSwz = glGetUniformLocation(prog, "uSwz");
    P.locN = glGetUniformLocation(prog, "uN");
    GLuint bi = glGetUniformBlockIndex(prog, "PCB"); if (bi != 0xFFFFFFFFu) glUniformBlockBinding(prog, bi, 0);
    bi = glGetUniformBlockIndex(prog, "CODE"); if (bi != 0xFFFFFFFFu) glUniformBlockBinding(prog, bi, 1);
    bi = glGetUniformBlockIndex(prog, "VCB"); if (bi != 0xFFFFFFFFu) glUniformBlockBinding(prog, bi, 2);
    { GLint l = glGetUniformLocation(prog, "uVB"); if (l >= 0) glUniform1i(l, 16); }
    std::fprintf(stderr, "[gl] shader de pixeles %08X (%zu dwords) %s en %.0f ms\n", (unsigned)HashV(ps), ps.size(), fromCache ? "cargado de la cache" : "compilado",
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    return P;
}

bool Init()
{
    if (g_tried) return g_ok;
    g_tried = true;
    if (!CreateContext()) return false;
#ifdef __SWITCH__
#define GLTRAZA(x) std::fprintf(stderr, "[gl] inicio: %s\n", x)
#else
#define GLTRAZA(x) ((void)0)
#endif
    g_interp = std::getenv("OBLIVION_GLINTERP") != nullptr;
    GLTRAZA("shader de vertices basico");
    g_vsObj = Compile(GL_VERTEX_SHADER, kVS);
    if (!g_vsObj) return false;
    GLTRAZA("anillos de vertices (InitVS)");
    InitVS();
    GLTRAZA("buferes de constantes");
    glGenBuffers(1, &g_ubo); glBindBuffer(GL_UNIFORM_BUFFER, g_ubo); glBufferData(GL_UNIFORM_BUFFER, kUboRing, nullptr, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, g_ubo);
    glGenBuffers(1, &g_uboCode); glBindBuffer(GL_UNIFORM_BUFFER, g_uboCode); glBufferData(GL_UNIFORM_BUFFER, 16384, nullptr, GL_DYNAMIC_DRAW);
    glBindBufferBase(GL_UNIFORM_BUFFER, 1, g_uboCode);
    glGenSamplers(16, g_samp);
    glGenVertexArrays(1, &g_vao); glBindVertexArray(g_vao);
    glGenBuffers(1, &g_vbo); glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    glGenBuffers(1, &g_ibo);
    const GLsizei stride = (4 + 4 * kMaxAttr) * 4;
    for (int a = 0; a < 1 + kMaxAttr; a++) { glEnableVertexAttribArray(a); glVertexAttribPointer(a, 4, GL_FLOAT, GL_FALSE, stride, (const void*)(uintptr_t)(16 * a)); }
    GLTRAZA("destino de dibujo");
    // destino de dibujo: color 16 bits por canal (como las texturas) y profundidad flotante
    glGenTextures(1, &g_colorTex); glBindTexture(GL_TEXTURE_2D, g_colorTex);
    glTexImage2D(GL_TEXTURE_2D, 0, g_hdr ? GL_RGBA16F : GL_RGBA16, FBW, FBH, 0, GL_RGBA, g_hdr ? GL_FLOAT : GL_UNSIGNED_SHORT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenTextures(1, &g_depthTex); glBindTexture(GL_TEXTURE_2D, g_depthTex);
    // 24CD: profundidad + stencil (el agua usa el stencil para mezclarse una sola vez por pixel). OBLIVION_STENCIL=0 lo quita.
    if (kStencil) glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH32F_STENCIL8, FBW, FBH, 0, GL_DEPTH_STENCIL, GL_FLOAT_32_UNSIGNED_INT_24_8_REV, nullptr);
    else glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, FBW, FBH, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &g_fbo); glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_colorTex, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, kStencil ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, g_depthTex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { std::fprintf(stderr, "[gl] framebuffer incompleto\n"); return false; }
    GLTRAZA("primer borrado");
    if (const char* e = std::getenv("OBLIVION_ESCALA"))
    {   // 29EN: "din" = dinamica entre OBLIVION_ESCALA_MIN (50 por defecto) y 100 (solo con deko3d, que mide el retraso de la GPU)
        if (!std::strcmp(e, "din") && ::dkc::Enabled())
        {
            const char* m = std::getenv("OBLIVION_ESCALA_MIN"); int mp = m ? std::atoi(m) : 50; mp = std::max(40, std::min(95, mp));
            g_resMin = mp / 100.0f; g_resS = 0.75f; g_resDyn = true;
            std::fprintf(stderr, "[gl] escena 3D con resolucion dinamica entre el %d y el 100 %%\n", mp);
        }
        else { int p = std::atoi(e); if (p >= 40 && p < 100) { g_resS = p / 100.0f; std::fprintf(stderr, "[gl] escena 3D al %d %% de resolucion (%dx%d)\n", p, ResDim(FBW), ResDim(FBH)); } }
    }
    glViewport(0, 0, FBW, FBH);
    glClearColor(0, 0, 0, 0); glClearDepth(1.0);
    glDepthMask(GL_TRUE); glColorMask(1, 1, 1, 1); g_gc.depthMask = 1; g_gc.colorMask = 15;
    glClearStencil(0); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | (kStencil ? GL_STENCIL_BUFFER_BIT : 0u));
    glEnable(GL_DEPTH_CLAMP); glDisable(GL_CULL_FACE); glDisable(GL_SCISSOR_TEST);
    // texturas de relleno (negro, alfa 1) para las unidades sin textura
    uint8_t black[4] = {0, 0, 0, 255};
    glGenTextures(1, &g_dummy[0]); glBindTexture(GL_TEXTURE_2D, g_dummy[0]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, black);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    if (glGetError() != GL_NO_ERROR) std::fprintf(stderr, "[gl] AVISO: error de OpenGL durante la inicializacion\n");
    g_ok = true;
    std::fprintf(stderr, "[gl] listo: dibujo por GPU activado\n");
    return true;
}

GLenum BF(uint32_t f)
{
    switch (f)
    {
        case 0: return GL_ZERO; case 1: return GL_ONE;
        case 4: return GL_SRC_COLOR; case 5: return GL_ONE_MINUS_SRC_COLOR;
        case 6: return GL_SRC_ALPHA; case 7: return GL_ONE_MINUS_SRC_ALPHA;
        case 8: return GL_DST_COLOR; case 9: return GL_ONE_MINUS_DST_COLOR;
        case 10: return GL_DST_ALPHA; case 11: return GL_ONE_MINUS_DST_ALPHA;
        case 12: return GL_CONSTANT_COLOR; case 13: return GL_ONE_MINUS_CONSTANT_COLOR;
        case 14: return GL_CONSTANT_ALPHA; case 15: return GL_ONE_MINUS_CONSTANT_ALPHA;
        case 16: return GL_SRC_ALPHA_SATURATE;
        default: return GL_ONE;
    }
}
GLenum BE(uint32_t f) { switch (f) { case 1: return GL_FUNC_SUBTRACT; case 2: return GL_MIN; case 3: return GL_MAX; case 4: return GL_FUNC_REVERSE_SUBTRACT; default: return GL_FUNC_ADD; } }

// mascara de las texturas que lee un shader de pixeles (recorre todas las instrucciones de fetch)
uint32_t UsedTex(const std::vector<uint32_t>& sh)
{
    uint32_t m = 0; size_t n = sh.size(); const uint32_t* w = sh.data();
    for (size_t i = 0; i < 512; i++)
    {
        size_t k = 3 * (i / 2);
        if (k + 2 >= n) break;
        uint64_t cf = (i & 1) ? ((uint64_t)(w[k + 1] >> 16) | ((uint64_t)w[k + 2] << 16)) : ((uint64_t)w[k] | ((uint64_t)(w[k + 1] & 0xFFFF) << 32));
        uint32_t addr = cf & 0xFFF, count = (cf >> 12) & 7, seq = (cf >> 16) & 0xFFF;
        for (uint32_t j = 0; j < count; j++)
        {
            size_t ia = 3 * (addr + j);
            if (ia + 2 >= n) break;
            if (((seq >> (2 * j)) & 1) && (w[ia] & 31) == 1) m |= 1u << ((w[ia] >> 20) & 15);
        }
    }
    return m;
}

void FrameStart()
{
    if (!g_ok) return;
    {   // 24CM diagnostico: OBLIVION_RTPEEK=dir,dir: cada 60 fotogramas lee de la GPU el primer texel de esas copias
        static const char* pk = std::getenv("OBLIVION_RTPEEK");
        if (pk && g_frameNo % 60 == 0)
        {
            std::string all(pk); size_t a = 0;
            while (a < all.size())
            {
                size_t b = all.find(',', a); if (b == std::string::npos) b = all.size();
                uint32_t ad = Phys((uint32_t)std::strtoul(all.substr(a, b - a).c_str(), nullptr, 16)); a = b + 1;
                auto it = g_rt.find(ad);
                if (it == g_rt.end()) { std::fprintf(stderr, "[rtpeek] %08X: no hay copia en la GPU\n", ad); continue; }
                RT& r = it->second; std::vector<float> tmp((size_t)r.w * r.h * 4);
                glBindTexture(GL_TEXTURE_2D, r.tex); glPixelStorei(GL_PACK_ALIGNMENT, 1); glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, tmp.data());
                std::fprintf(stderr, "[rtpeek] %08X %ux%u fmt %u: %g %g %g %g | %g %g %g %g\n", ad, r.w, r.h, r.fmt, tmp[0], tmp[1], tmp[2], tmp[3], tmp[4], tmp[5], tmp[6], tmp[7]);
            }
        }
    }
    g_frameNo++;
    EvictTextures();
    g_resNew = true;   // 29EL: cada fotograma empieza un tramo nuevo
    {   // (prueba 29GI) OBLIVION_ESCALA_AZAR=1: escala distinta en cada fotograma, como la dinamica de la consola pero a lo bestia
        static const bool az = std::getenv("OBLIVION_ESCALA_AZAR") != nullptr;
        if (az) g_resS = 0.5f + 0.05f * (float)((g_frameNo * 2654435761u >> 16) % 11);
    }
    if (g_resDyn)
    {   // 29EN: resolucion dinamica. Cada 15 fotogramas mira cuantos envios lleva la GPU por detras (media movil): con ~2 o mas el
        // limite es la GPU -> baja un 5 %; con ~1 sobra GPU -> sube un 5 %. Solo cambia entre fotogramas (las texturas no cambian).
        static int k = 0;
        if (++k >= 15)
        {
            k = 0;
            const double pend = ::dkc::PendingEma(), busy = ::dkc::GpuBusyEma();   // 29GW: si la GPU esta parada (espera a la pantalla), no es el limite
            float ns = g_resS;
            if (const int fx = ::g_abEscala.load(std::memory_order_relaxed)) ns = fx / 100.0f;
            else if (pend > 1.8 && (busy < 0 || busy > 0.85) && g_resS > g_resMin + 0.001f) ns = std::max(g_resMin, g_resS - 0.05f);
            else if (pend < 1.25 && busy < 0.92 && g_resS < 0.999f) ns = std::min(1.0f, g_resS + 0.05f);
            if (ns != g_resS)
            {
                g_resS = ns;
                static int nl = 0; if (nl++ < 60 || nl % 50 == 0) std::fprintf(stderr, "[gl] resolucion dinamica: %d %% (GPU %.1f fotogramas por detras, ocupada %.0f %%)\n", (int)(g_resS * 100 + 0.5f), pend, busy * 100);
            }
        }
    }
    static int frames = 0;
    static auto tFps = std::chrono::steady_clock::now();
    static long lvs = 0, lvt = 0;
    static double l0 = 0, l1 = 0, l2 = 0, l3 = 0, l4 = 0, l5 = 0, l6 = 0, l7 = 0; static long ln = 0, lt = 0; static double m0 = 0, m1 = 0, m2 = 0, m3 = 0, m4 = 0, m6 = 0; static long m5 = 0, m7 = 0, m8 = 0;
    QFrame();
    if (frames % 120 == 0)
    {
        QReport(frames ? 120 : 0);
        std::fprintf(stderr, "[gl] ultimos 120 fotogramas, por fotograma: vertices %.1f ms, geometria->bufer %.1f ms, estado/texturas %.1f ms, envio (glDraw) %.1f ms, textura %.1f ms, volcado del frontbuffer %.1f ms, resolves %.1f ms; %ld dibujos, %ld triangulos; %zu texturas (%zu MB); estado desglosado: programa %.1f, constantes %.1f, texturas %.1f (comprobar contenido %.1f ms en %ld texturas, leer registros %.1f), salida %.1f ms; resolves descartados por tamano %ld, por cambio de contenido %ld; %.1f fps; vertices en la GPU en %ld dibujos; planos de video usados %ld\n",
                     (g_msVert - l0) / 120, (g_msGeom - l1) / 120, (g_msState - l2) / 120, (g_msSubmit - l3) / 120, (g_msTex - l4) / 120, (g_msFlush - l5) / 120, (g_msResolve - l6) / 120, (g_nDrawGL - ln) / 120, (g_nTris - lt) / 120, g_tex.size(), g_texMem >> 20, (g_sProg - m0) / 120, (g_sUbo - m1) / 120, (g_sTex - m2) / 120, (g_sHash - m4) / 120, (g_nHash - m5) / 120, (g_sLoad - m6) / 120, (g_sOut - m3) / 120, g_nDropSize - m7, g_nDropHash - m8,
                     120.0 / std::max(1e-6, std::chrono::duration<double>(std::chrono::steady_clock::now() - tFps).count()), (g_nVsGpu - lvs) / 120, g_nVideoTex - lvt);
        { static double pw = 0, pc = 0, pr = 0, pm = 0; std::fprintf(stderr, "[gl] presentacion por fotograma: lectura %.1f ms, espera a la GPU %.1f ms, mapeo %.1f ms, copia %.1f ms\n", (g_msPresRead - pr) / 120, (g_msPresWait - pw) / 120, (g_msPresMap - pm) / 120, (g_msPresCopy - pc) / 120); pw = g_msPresWait; pc = g_msPresCopy; pr = g_msPresRead; pm = g_msPresMap; }
        lvs = g_nVsGpu; lvt = g_nVideoTex;
        if (g_idxMap) { static long h0 = 0, m0 = 0; std::fprintf(stderr, "[gl] cache de indices (120 fotogramas): %ld aciertos, %ld guardados; %zu entradas, %zu de %zu MB en la GPU; cambiantes %ld, vaciados %ld, llena %ld\n",
                             g_idxHit - h0, g_idxMiss - m0, g_idxCache.size(), g_idxOff >> 20, g_idxCap >> 20, g_idxDynN, g_idxReset, g_idxFull); h0 = g_idxHit; m0 = g_idxMiss; }
        tFps = std::chrono::steady_clock::now();
        m0 = g_sProg; m1 = g_sUbo; m2 = g_sTex; m3 = g_sOut; m4 = g_sHash; m5 = g_nHash; m6 = g_sLoad; m7 = g_nDropSize; m8 = g_nDropHash;
        l0 = g_msVert; l1 = g_msGeom; l2 = g_msState; l3 = g_msSubmit; l4 = g_msTex; l5 = g_msFlush; l6 = g_msResolve; ln = g_nDrawGL; lt = g_nTris;
    }
    ++frames;
    {   // 22AM: momento del primer fotograma "de escena" (150 dibujos o mas), para los volcados de diagnostico
        static long lastN = 0;
        if (g_nDrawGL - lastN >= 150 && g_sceneT0.time_since_epoch().count() == 0) g_sceneT0 = std::chrono::steady_clock::now();
        lastN = g_nDrawGL;
    }
    glDepthMask(GL_TRUE); g_gc.depthMask = 1;
    ScissorOff();
    if (kStencil) { glStencilMaskSeparate(GL_FRONT_AND_BACK, 0xFF); g_gc.stencilKey = ~0ull; }
    glClear(GL_DEPTH_BUFFER_BIT | (kStencil ? GL_STENCIL_BUFFER_BIT : 0u));
}

// Dibuja los triangulos (3 vertices por triangulo, ya proyectados a pantalla) con el shader de pixeles ps.
// Programa, constantes, texturas y estado de salida de un dibujo. Devuelve false si el shader no se pudo traducir.
static void BindTarget(const uint32_t* regs)
{
    bool sh = IsShadowTarget(regs);
    if (sh && !g_shFbo)
    {
        glGenTextures(1, &g_shColor); glBindTexture(GL_TEXTURE_2D, g_shColor);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, kShW, kShH, 0, GL_RED, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glGenTextures(1, &g_shDepth); glBindTexture(GL_TEXTURE_2D, g_shDepth);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, kShW, kShH, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glGenFramebuffers(1, &g_shFbo); glBindFramebuffer(GL_FRAMEBUFFER, g_shFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_shColor, 0);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, g_shDepth, 0);
        GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        std::fprintf(stderr, "[gl] destino de dibujo para mapas de sombras %dx%d float: %s\n", kShW, kShH, st == GL_FRAMEBUFFER_COMPLETE ? "listo" : "INCOMPLETO");
        if (st != GL_FRAMEBUFFER_COMPLETE) g_shFbo = 0;
    }
    if (sh && !g_shFbo) sh = false;
    glBindFramebuffer(GL_FRAMEBUFFER, sh ? g_shFbo : g_fbo);
    if (!sh && g_resNew)
    {   // 29EL: primer dibujo del tramo. 29EM: ademas de la prueba de profundidad, perspectiva real (PA_CL_VTE_CNTL: W en formato normal
        // y X/Y sin dividir = coordenadas de recorte). Los menus (vte 0x300, coordenadas de pantalla) usan profundidad y salian borrosos.
        const uint32_t vte = regs[0x2206], dc = regs[0x2200];
        // 29EN: los "borrados" con un rectangulo (profundidad SIEMPRE + escritura) no deciden: se dibujan a tamano completo (cubren
        // tambien la parte escalada) y decide el dibujo siguiente. La escena empezaba con uno y no se escalaba nunca.
        const bool clearLike = ((dc >> 4) & 7) == 7 && (dc & 4u);
        if (clearLike) g_resCur = false;
        else { g_resNew = false; g_resCur = g_resS < 0.999f && (dc & 2u) != 0 && (vte & 0x400u) && !(vte & 0x100u); }
    }
    // en el destino de sombras el ancho se sigue normalizando con 1280 (1024 cabe) y el alto con 1024
    if (!sh && g_resCur) glViewport(0, 0, ResDim(FBW), ResDim(FBH));
    else glViewport(0, 0, FBW, sh ? kShH : FBH);
    g_tgtShadow = sh; g_tgtH = sh ? kShH : FBH;
}

struct UnitCache { uint32_t fc[6]; uint32_t frame, gen; GLuint id; bool mips, ok; Tex t; };
static UnitCache g_uc[16];
static long g_nUnitHit = 0, g_smallBad = 0, g_unitBad = 0;   // (los dos ultimos: detectores 29GI)
static const bool kUnitCache = [] { const char* e = std::getenv("OBLIVION_TEXUNIDAD"); return !(e && std::atoi(e) == 0); }();
static bool PrepState(const uint32_t* regs, const std::vector<uint32_t>& ps, VsObj* V = nullptr)
{
    auto t0 = std::chrono::steady_clock::now();
    struct TS { std::chrono::steady_clock::time_point t; ~TS() { g_msState += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); } } ts{t0};
    // shader y constantes
    auto lp = [&]() { auto n = std::chrono::steady_clock::now(); double d = std::chrono::duration<double, std::milli>(n - t0).count(); t0 = n; return d; };
    t0 = std::chrono::steady_clock::now();
    // 29EX: prueba de alfa (o alfa a cobertura con umbral) activa en este dibujo: si no, la variante del shader sin discard
    static const bool kAT = [] { const char* e = std::getenv("OBLIVION_ALPHATEST"); return !(e && std::atoi(e) == 0); }();
    static const bool kA2C = [] { const char* e = std::getenv("OBLIVION_A2C"); return !e || std::atof(e) > 0.0; }();
    static const bool kNoDisc = [] { const char* e = std::getenv("OBLIVION_SINDISCARD"); return !(e && std::atoi(e) == 0); }();
    const bool atOn = kAT && ((regs[0x2202] & 8u) || ((regs[0x2202] & 16u) && kA2C));
    Prog& P = GetProg(ps, V, kNoDisc && !atOn);
    if (P.bad) { g_failWhy = "PrepState#1"; return false; }
    GcProg(P.id);
    if (g_interp)
    {
        uint32_t hsh = HashV(ps);
        glBindBuffer(GL_UNIFORM_BUFFER, g_uboCode);
        if (hsh != g_codeHash || ps.size() != g_codeSize)
        {
            std::vector<uint32_t> tmp(4096, 0); std::memcpy(tmp.data(), ps.data(), ps.size() * 4);
            glBufferSubData(GL_UNIFORM_BUFFER, 0, 16384, tmp.data());
            g_codeHash = hsh; g_codeSize = ps.size();
        }
        if (P.locN >= 0) glUniform1i(P.locN, (GLint)ps.size());
    }
    g_sProg += lp();
    // 29FT: las 1024 constantes (4 KB) solo se copian enteras si el shader las usa todas (o hace falta el bloque entero); si no, se
    // comparan y copian solo los rangos que lee, directamente desde los registros (antes 2 copias de 4 KB por dibujo)
    uint32_t cbuf[1024 + 12];
    const uint32_t* creg = regs + 0x4400;
    bool cfull = false;
    auto needFull = [&]() { if (!cfull) { std::memcpy(cbuf, creg, 1024 * 4); cfull = true; } };
    std::memcpy(cbuf + 1024, regs + 0x4900, 8 * 4);
    {   // 23BJ: prueba de alfa / alfa a cobertura (sin MSAA se aproxima con un umbral). OBLIVION_ALPHATEST=0 la desactiva;
        // OBLIVION_A2C=<umbral> cambia el umbral del alfa a cobertura (0 = no recortar).
        static const bool on = [] { const char* e = std::getenv("OBLIVION_ALPHATEST"); return !(e && std::atoi(e) == 0); }();
        static const float a2c = [] { const char* e = std::getenv("OBLIVION_A2C"); return e ? (float)std::atof(e) : 0.5f; }();
        float th = a2c; uint32_t thb; std::memcpy(&thb, &th, 4);
        cbuf[1032] = on ? (regs[0x2202] & 0x1F) : 0u; cbuf[1033] = regs[0x210E]; cbuf[1034] = a2c > 0.f ? thb : 0u; cbuf[1035] = 0;
        static uint64_t nAT = 0, nA2C = 0, nTot = 0;
        nTot++; if (cbuf[1032] & 8) nAT++; if (cbuf[1032] & 16) nA2C++;
        if ((nTot & ((1u << 18) - 1)) == 0) std::fprintf(stderr, "[gl] prueba de alfa: %llu de %llu dibujos, alfa a cobertura %llu\n", (unsigned long long)nAT, (unsigned long long)nTot, (unsigned long long)nA2C);
    }
    InitRings();
    // 29CS: constantes de pixeles iguales a las del dibujo anterior (mismo fotograma y bufer del anillo): se reutiliza el rango ya enlazado
    // Solo se escriben las constantes que lee el shader (OBLIVION_CMASK=0: todas), como en los de vertices.
    static const bool kCMaskP = [] { const char* e = std::getenv("OBLIVION_CMASK"); return !(e && std::atoi(e) == 0); }();
    static uint32_t lastCb[1024 + 12]; static uint64_t lastMask[4]; static uint32_t lastCbFrame = 0xFFFFFFFFu; static GLuint lastCbBuf = 0; static uint64_t nCbSame = 0, nCbTot = 0;
    nCbTot++;
    const bool part = kCMaskP && !P.cAll;
    if (!part) needFull();
    bool cbSame = kGlCache && g_rings && lastCbFrame == g_frameNo && lastCbBuf == g_ringPcb.Buf() && std::memcmp(lastCb + 1024, cbuf + 1024, 12 * 4) == 0;
    if (cbSame)
    {
        for (int k = 0; k < 4; k++) if (P.cMask[k] & ~lastMask[k]) cbSame = false;   // el rango enlazado no tiene todas las que hacen falta
        if (cbSame && !part) cbSame = std::memcmp(lastCb, cbuf, 1024 * 4) == 0;
        else if (cbSame) for (const auto& r : P.cRanges) if (std::memcmp(lastCb + 4 * r.first, creg + 4 * r.first, (size_t)(r.second - r.first) * 16) != 0) { cbSame = false; break; }
    }
    if ((nCbTot & ((1u << 17) - 1)) == 0) std::fprintf(stderr, "[gl] constantes de pixeles reutilizadas en %llu de %llu dibujos\n", (unsigned long long)nCbSame, (unsigned long long)nCbTot);
    size_t ro = SIZE_MAX;
    if (cbSame) { nCbSame++; ro = SIZE_MAX - 1; }
    else if (g_rings)
    {
        if (part)
        {
            uint8_t* dst = nullptr; ro = g_ringPcb.Reserve(sizeof cbuf, 256, &dst);
            if (ro != SIZE_MAX)
            {
                for (const auto& r : P.cRanges) std::memcpy(dst + 16 * r.first, creg + 4 * r.first, (size_t)(r.second - r.first) * 16);
                std::memcpy(dst + 1024 * 4, cbuf + 1024, 12 * 4);
                std::memcpy(lastMask, P.cMask, sizeof lastMask);
            }
        }
        if (ro == SIZE_MAX) { needFull(); ro = g_ringPcb.Put(cbuf, sizeof cbuf, 256); for (auto& m : lastMask) m = ~0ull; }
        if (ro != SIZE_MAX)
        {
            glBindBufferRange(GL_UNIFORM_BUFFER, 0, g_ringPcb.Buf(), (GLintptr)ro, sizeof cbuf);
            if (cfull) std::memcpy(lastCb, cbuf, sizeof cbuf);
            else { for (const auto& r : P.cRanges) std::memcpy(lastCb + 4 * r.first, creg + 4 * r.first, (size_t)(r.second - r.first) * 16); std::memcpy(lastCb + 1024, cbuf + 1024, 12 * 4); }
            lastCbFrame = g_frameNo; lastCbBuf = g_ringPcb.Buf();
        }
    }
    if (ro != SIZE_MAX) {}   // ya enlazado (nuevo o reutilizado)
    else
    {
        needFull();
        glBindBuffer(GL_UNIFORM_BUFFER, g_ubo);
        if (g_uboOff + kUboStep > kUboRing) { glBufferData(GL_UNIFORM_BUFFER, kUboRing, nullptr, GL_DYNAMIC_DRAW); g_uboOff = 0; }
        glBufferSubData(GL_UNIFORM_BUFFER, (GLintptr)g_uboOff, sizeof cbuf, cbuf);
        glBindBufferRange(GL_UNIFORM_BUFFER, 0, g_ubo, (GLintptr)g_uboOff, sizeof cbuf);
        g_uboOff += kUboStep; lastCbFrame = 0xFFFFFFFFu;
    }
    g_sUbo += lp();
    // texturas
    uint32_t used = UsedTex(ps);
    GLint swz[16];
    static uint32_t sampKey[16] = {};
    for (int i = 0; i < 16; i++) swz[i] = 0x688;
    for (int i = 0; i < 16; i++)
    {
        if (!((used >> i) & 1)) continue;
        glActiveTexture(GL_TEXTURE0 + i);
        Tex t;
        uint32_t key;
        // 29FT: misma constante de textura que el ultimo dibujo en esta unidad, en este fotograma y sin cambios en las texturas desde
        // entonces (g_texGen): se reutiliza lo ya resuelto (sin LoadTex, FindRT ni GetTexture). OBLIVION_TEXUNIDAD=0 lo quita.
        const uint32_t* fcw = regs + 0x4800 + 6 * i;
        const bool uhit = kUnitCache && g_uc[i].ok && g_uc[i].frame == g_frameNo && g_uc[i].gen == g_texGen && std::memcmp(g_uc[i].fc, fcw, sizeof g_uc[i].fc) == 0;
        bool okT;
        if (uhit) { t = g_uc[i].t; okT = true; g_nUnitHit++; }
        else
        {
        auto tl0 = std::chrono::steady_clock::now();
        okT = LoadTex(regs, i, t);
        g_sLoad += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tl0).count();
        }
        {   // 24CM diagnostico: OBLIVION_TEXBINDLOG=<hash ps>: cada 120 fotogramas, como se resuelve cada textura de ese shader
            static const char* tb = std::getenv("OBLIVION_TEXBINDLOG");
            static const uint32_t want = tb ? (uint32_t)std::strtoul(tb, nullptr, 16) : 0u;
            static uint32_t lastF = 0xFFFFFFFFu;
            if (tb && g_frameNo % 120 == 0 && HashV(ps) == want)
            {
                if (lastF != g_frameNo || i == 0) lastF = g_frameNo;
                auto it = g_rt.find(Phys(t.base));
                std::fprintf(stderr, "[texbind] fotograma %u ranura %d ok=%d base=%08X %ux%u fmt=%u endian=%u copiaGPU=%s%s\n", g_frameNo, i, (int)okT, t.base, t.w, t.h, t.format, t.endian,
                             it == g_rt.end() ? "no" : "si", it != g_rt.end() ? (" (" + std::to_string(it->second.w) + "x" + std::to_string(it->second.h) + " fmt " + std::to_string(it->second.fmt) + (it->second.memDirty ? " solo GPU" : " tambien en memoria") + ")").c_str() : "");
            }
        }
        if (okT && t.w && t.h && t.w <= 4096 && t.h <= 4096)
        {
            GLuint id; bool mips = false;
            if (uhit && V && V->hash == 0x9B2CC948u)
            {   // 29GI: en los dibujos del HUD se busca siempre la textura y se compara con la de la cache por unidad
                id = FindRT(t); if (!id) { id = GetTexture(t); mips = g_lastMips; }
                if (id != g_uc[i].id && g_unitBad++ < 40) std::fprintf(stderr, "[textura] DISTINTA fotograma %u: unidad %d, cache %u, buena %u (%08X %ux%u)\n", g_frameNo, i, g_uc[i].id, id, t.base, (unsigned)t.w, (unsigned)t.h);
                g_uc[i].id = id; g_uc[i].mips = mips;
            }
            else if (uhit) { id = g_uc[i].id; mips = g_uc[i].mips; }
            else
            {
            if (g_texMem > (size_t)1500 * 1024 * 1024) { for (auto& e : g_tex) glDeleteTextures(1, &e.second.id); g_tex.clear(); g_texMem = 0; g_texGen++; }
            id = FindRT(t);
            if (!id) { id = GetTexture(t); mips = g_lastMips; }
            if (kUnitCache) { UnitCache& uc = g_uc[i]; std::memcpy(uc.fc, fcw, sizeof uc.fc); uc.frame = g_frameNo; uc.gen = g_texGen; uc.id = id; uc.mips = mips; uc.t = t; uc.ok = true; }
            }
            glBindTexture(GL_TEXTURE_2D, id);
            // el estado de muestreo va en un "sampler" por unidad (varias unidades pueden compartir la misma textura)
            key = 0x80000000u | (t.magFilter == 0 ? 0 : 1) | ((t.clampX > 1 ? 2 : t.clampX) << 1) | ((t.clampY > 1 ? 2 : t.clampY) << 3) | (mips ? 0x20 : 0);
            if (key != sampKey[i])
            {
                glSamplerParameteri(g_samp[i], GL_TEXTURE_MIN_FILTER, mips ? (t.magFilter == 0 ? GL_NEAREST_MIPMAP_NEAREST : GL_LINEAR_MIPMAP_LINEAR) : (t.magFilter == 0 ? GL_NEAREST : GL_LINEAR));
                glSamplerParameteri(g_samp[i], GL_TEXTURE_MAG_FILTER, t.magFilter == 0 ? GL_NEAREST : GL_LINEAR);
                auto wrap = [](uint32_t m) -> GLint { return m == 0 ? GL_REPEAT : (m == 1 ? GL_MIRRORED_REPEAT : GL_CLAMP_TO_EDGE); };
                glSamplerParameteri(g_samp[i], GL_TEXTURE_WRAP_S, wrap(t.clampX));
                glSamplerParameteri(g_samp[i], GL_TEXTURE_WRAP_T, wrap(t.clampY));
                sampKey[i] = key;
            }
            if (!kGlCache || !g_gc.samp[i]) { glBindSampler(i, g_samp[i]); g_gc.samp[i] = true; }
            swz[i] = (GLint)t.swz;
            {   // 23BN: modos de lectura de Xenos (signo / desplazado / gamma) en los bits 12-19 del uniform de swizzle.
                // "Con signo" solo en formatos de 8 bits por canal (los demas ya se suben con su valor real).
                // OBLIVION_TEXSIGN=0 lo desactiva.
                static const bool on = [] { const char* e = std::getenv("OBLIVION_TEXSIGN"); return !(e && std::atoi(e) == 0); }();
                uint32_t sg = t.sign;
                bool b8 = t.format == 2 || t.format == 6 || t.format == 10 || (t.format >= 18 && t.format <= 20) || t.format == 49 || (t.format >= 58 && t.format <= 60);
                if (!b8) for (int k = 0; k < 4; k++) if (((sg >> (2 * k)) & 3) == 1) sg &= ~(3u << (2 * k));
                if (on) swz[i] |= (GLint)(sg << 12);
                static uint64_t nG = 0, nS = 0, nB = 0, nT = 0;
                nT++; for (int k = 0; k < 4; k++) { uint32_t m = (t.sign >> (2 * k)) & 3; if (m == 3) nG++; else if (m == 1) nS++; else if (m == 2) nB++; }
                if ((nT & ((1u << 16) - 1)) == 0) std::fprintf(stderr, "[gl] modos de lectura de texturas (componentes): gamma %llu, con signo %llu, desplazado %llu, de %llu texturas\n", (unsigned long long)nG, (unsigned long long)nS, (unsigned long long)nB, (unsigned long long)nT);
            }
        }
        else
        {
            glBindTexture(GL_TEXTURE_2D, g_dummy[0]);
            if (sampKey[i] != 1)
            {
                glSamplerParameteri(g_samp[i], GL_TEXTURE_MIN_FILTER, GL_NEAREST); glSamplerParameteri(g_samp[i], GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                sampKey[i] = 1;
            }
            if (!kGlCache || !g_gc.samp[i]) { glBindSampler(i, g_samp[i]); g_gc.samp[i] = true; }
        }
    }
    {   // 29ET: cuantas texturas usadas leen con el orden normal sin modos (esas se saltan fsw en el shader)
        static long nId = 0, nAll = 0;
        for (int i = 0; i < 16; i++) if (used & (1u << i)) { nAll++; if (swz[i] == 1672) nId++; }
        if (nAll > 0 && (nAll % 200000) < 16) { static long lastAll = -1; if (nAll / 200000 != lastAll) { lastAll = nAll / 200000; std::fprintf(stderr, "[gl] lecturas de textura sin swizzle ni modos: %ld de %ld (%.0f %%)\n", nId, nAll, 100.0 * nId / nAll); } }
    }
    if (P.locSwz >= 0 && (!kGlCache || !P.swzSet || std::memcmp(P.lastSwz, swz, sizeof swz) != 0))
    {
        glUniform1iv(P.locSwz, 16, swz); std::memcpy(P.lastSwz, swz, sizeof swz); P.swzSet = true;
    }
    g_sTex += lp();
    // estado de salida
    BindTarget(regs);
    {   // 23AU: recorte (scissor) = ventana (PA_SC_WINDOW_SCISSOR_TL/BR + desplazamiento de ventana, salvo bit 31) interseccion
        // pantalla (PA_SC_SCREEN_SCISSOR_TL/BR). Antes no se aplicaba: la brujula del HUD (una tira de 2048 texels que el juego
        // recorta al marco) ocupaba todo el ancho de la pantalla.
        uint32_t tl = regs[0x2081], br = regs[0x2082], wo = regs[0x2080], stl = regs[0x200E], sbr = regs[0x200F];
        int x0 = (int)(tl & 0x7FFF), y0 = (int)((tl >> 16) & 0x7FFF), x1 = (int)(br & 0x7FFF), y1 = (int)((br >> 16) & 0x7FFF);
        if (!(tl & 0x80000000u))
        {
            int ox = (int)(int16_t)(uint16_t)((wo & 0x7FFF) << 1) >> 1, oy = (int)(int16_t)(uint16_t)(((wo >> 16) & 0x7FFF) << 1) >> 1;
            x0 += ox; x1 += ox; y0 += oy; y1 += oy;
        }
        x0 = std::max(x0, (int)(stl & 0x7FFF)); y0 = std::max(y0, (int)((stl >> 16) & 0x7FFF));
        if (sbr) { x1 = std::min(x1, (int)(sbr & 0x7FFF)); y1 = std::min(y1, (int)((sbr >> 16) & 0x7FFF)); }
        x0 = std::max(0, x0); y0 = std::max(0, y0); x1 = std::min(FBW, x1); y1 = std::min(g_tgtH, y1);
        static const bool off = std::getenv("OBLIVION_NOSCISSOR") != nullptr;
        // sin recorte efectivo si cubre todo lo que se dibuja (1024x600 o mas) o si los registros estan a cero
        bool full = off || (x0 <= 0 && y0 <= 0 && x1 >= 1024 && y1 >= 600) || br == 0 || x1 <= x0 || y1 <= y0;
        if (br != 0 && (x1 <= x0 || y1 <= y0))
        {   // 29GI (medida): recorte vacio, que aqui se trata como "sin recorte"
            static int ne = 0; if (ne++ < 40) std::fprintf(stderr, "[recorte] VACIO fotograma %u: (%d,%d)-(%d,%d) tl=%08X br=%08X off=%08X pantalla=%08X/%08X alto destino %d\n", g_frameNo, x0, y0, x1, y1, tl, br, wo, stl, sbr, (int)g_tgtH);
        }
        {   // 29GI (medida, OBLIVION_HUDLOG=1): recortes distintos en dibujos sin prueba de profundidad
            static const bool hl = std::getenv("OBLIVION_HUDLOG") != nullptr;
            if (hl && !full && tl)
            {
                static std::map<std::array<uint32_t, 2>, long> m; static uint32_t lf = 0; m[{tl, br}]++;
                if (g_frameNo - lf >= 300) { lf = g_frameNo; for (auto& e : m) std::fprintf(stderr, "[hudlog] recorte tl=%08X br=%08X: %ld dibujos, escala %d, vs %08X ps %08X, control prof %08X vte %08X\n", e.first[0], e.first[1], e.second, (int)g_resCur, V ? V->hash : 0u, HashV(ps), regs[0x2200], regs[0x2206]); m.clear(); }
            }
        }
        {   // 29GI (medida): parpadeo del HUD visto en la consola con la 29GH. Se aprenden las texturas anchas (>= 512) que se dibujan con
            // recorte desde (x>0, y>0) con la pareja de la brujula, y se avisa si alguna se dibuja sin recorte; y si cambia el numero de
            // dibujos recortados por fotograma.
            static std::set<uint32_t> tx; static long nc = 0, nsc = 0; static int av = 0, avn = 0; static uint32_t lf = 0, fr = 0; static int cnt = 0, last = -1;
            const uint32_t tb = regs[0x4801] & 0xFFFFF000u, tw = (regs[0x4802] & 0x1FFF) + 1, th = ((regs[0x4802] >> 13) & 0x1FFF) + 1;
            if (fr != g_frameNo)
            {
                if (last >= 0 && cnt != last && avn++ < 80) std::fprintf(stderr, "[brujula] fotograma %u: %d dibujos recortados (antes %d)\n", fr, cnt, last);
                if (fr) last = cnt;
                cnt = 0; fr = g_frameNo;
            }
            const bool pair = V && V->hash == 0x9B2CC948u && HashV(ps) == 0xD27F6369u;
            if (pair && !full && (tl & 0x7FFF) && ((tl >> 16) & 0x7FFF)) { if (tw >= 1024 && ((tl >> 16) & 0x7FFF) >= 450 && tx.insert(tb).second) std::fprintf(stderr, "[brujula] tira: textura %08X %ux%u, recorte tl=%08X br=%08X\n", tb, tw, th, tl, br); nc++; cnt++; nsc += g_resCur; }
            else if (!tx.empty() && (full || !(tl & 0x7FFF)) && tx.count(tb) && av++ < 80)
                std::fprintf(stderr, "[brujula] SIN RECORTE fotograma %u: vs %08X ps %08X tl=%08X br=%08X pantalla=%08X/%08X textura %08X %ux%u escala %d (%d %%)\n", g_frameNo, V ? V->hash : 0u, HashV(ps), tl, br, stl, sbr, tb, tw, th, (int)g_resCur, (int)(g_resS * 100));
            if (pair && g_frameNo - lf >= 300) { lf = g_frameNo; std::fprintf(stderr, "[brujula] fotograma %u: %ld dibujos recortados, %ld a escala reducida, texturas anchas %zu, avisos %d, cambios de numero %d; vertices pequenos que cambiaron sin bloqueo %ld, texturas por unidad distintas %ld\n", g_frameNo, nc, nsc, tx.size(), av, avn, g_smallBad, g_unitBad); }
        }
        static const int tiny = [] { const char* e = std::getenv("OBLIVION_TINY"); return e ? std::atoi(e) : 0; }();   // experimento: recorta todo a NxN
        if (tiny > 0) { full = false; x0 = 0; y0 = 0; x1 = tiny; y1 = tiny; }
        if (full) ScissorOff();
        else
        {
            if (!g_scissorOn) { glEnable(GL_SCISSOR_TEST); g_scissorOn = true; }
            if (g_resCur && !g_tgtShadow) { x0 = (int)std::floor(x0 * g_resS); y0 = (int)std::floor(y0 * g_resS); x1 = ResDim(x1); y1 = ResDim(y1); }   // 29EL
            glScissor(x0, y0, x1 - x0, y1 - y0);   // el destino guarda la fila 0 de la pantalla en y=0 de GL
            static int n = 0; if (n++ < 10) std::fprintf(stderr, "[gl] recorte (%d,%d)-(%d,%d) tl=%08X br=%08X off=%08X screen=%08X/%08X\n", x0, y0, x1, y1, tl, br, wo, stl, sbr);
        }
    }
    uint32_t mode = regs[0x2208] & 7;
    uint32_t cm = mode == 5 ? 0u : (regs[0x2104] & 15);
    GcColorMask(cm);
    {   // 29CO: recorte por los planos cercano/lejano como la GPU de la Xbox: solo se desactiva (GL_DEPTH_CLAMP) si el juego pide
        // "sin recorte" (PA_CL_CLIP_CNTL 0x2204 bit 16). Antes la sujecion de profundidad estaba siempre activa y la geometria
        // por delante del plano cercano no se recortaba: el reflejo del agua usa una proyeccion oblicua (plano cercano = superficie
        // del agua) y el lecho del rio tapaba la imagen de reflejo al alejarse de la orilla. OBLIVION_ZCLIP=0 vuelve a lo anterior.
        static const bool zc = [] { const char* e = std::getenv("OBLIVION_ZCLIP"); return !(e && std::atoi(e) == 0); }();
        static int curClamp = 1;
        const int wantClamp = 1; (void)zc;   // 29CP: el recorte cercano/lejano se hace en el shader de vertices (gl_ClipDistance[1..2])
        if (wantClamp != curClamp) { if (wantClamp) glEnable(GL_DEPTH_CLAMP); else glDisable(GL_DEPTH_CLAMP); curClamp = wantClamp; }
    }
    uint32_t dctl = regs[0x2200];
    bool zen = !g_noZ && (dctl & 2), zwr = zen && (dctl & 4);
    if (zen)
    {
        static const GLenum fn[8] = {GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS};
        GcCap(GL_DEPTH_TEST, g_gc.depthTest, true);
        const GLenum f = fn[(dctl >> 4) & 7]; if (!kGlCache || g_gc.depthFunc != f) { glDepthFunc(f); g_gc.depthFunc = f; }
        GcDepthMask(zwr);
    }
    else { GcCap(GL_DEPTH_TEST, g_gc.depthTest, false); GcDepthMask(false); }
    if (kStencil && (dctl & 1))
    {   // 24CD: stencil de Xenos (RB_DEPTHCONTROL bits 8-31, RB_STENCILREFMASK 0x210D / _BF 0x210C: ref, mascara, mascara de escritura)
        static const GLenum sf[8] = {GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL, GL_ALWAYS};
        static const GLenum so[8] = {GL_KEEP, GL_ZERO, GL_REPLACE, GL_INCR, GL_DECR, GL_INVERT, GL_INCR_WRAP, GL_DECR_WRAP};
        GcCap(GL_STENCIL_TEST, g_gc.stencilTest, true);
        const bool bf = (dctl >> 7) & 1;
        const uint32_t rm = regs[0x210D], rb = regs[0x210C];
        const uint64_t sk = ((uint64_t)(dctl & 0xFFFFFF80u) << 32) ^ ((uint64_t)rm << 24) ^ (bf ? (uint64_t)rb * 0x9E3779B97F4A7C15ull : 0ull);
        if (!kGlCache || sk != g_gc.stencilKey) { g_gc.stencilKey = sk;
        const GLenum fr = bf ? GL_FRONT : GL_FRONT_AND_BACK;
        glStencilFuncSeparate(fr, sf[(dctl >> 8) & 7], (GLint)(rm & 255), (rm >> 8) & 255);
        glStencilOpSeparate(fr, so[(dctl >> 11) & 7], so[(dctl >> 17) & 7], so[(dctl >> 14) & 7]);
        glStencilMaskSeparate(fr, (rm >> 16) & 255);
        if (bf)
        {
            glStencilFuncSeparate(GL_BACK, sf[(dctl >> 20) & 7], (GLint)(rb & 255), (rb >> 8) & 255);
            glStencilOpSeparate(GL_BACK, so[(dctl >> 23) & 7], so[(dctl >> 29) & 7], so[(dctl >> 26) & 7]);
            glStencilMaskSeparate(GL_BACK, (rb >> 16) & 255);
        }
        }
        {   static uint64_t seen[64]; static int ns = 0; uint64_t key = ((uint64_t)dctl << 32) | rm; bool f = false; for (int i = 0; i < ns; i++) f |= seen[i] == key;
            if (!f && ns < 64) { seen[ns++] = key; std::fprintf(stderr, "[gl] stencil nuevo: control=%08X ref/mascara=%08X bf=%08X\n", dctl, rm, rb); } }
    }
    else if (kStencil) GcCap(GL_STENCIL_TEST, g_gc.stencilTest, false);
    uint32_t bc = regs[0x2201]; if (!bc) bc = 0x00010001;
    uint32_t cs = bc & 31, cf = (bc >> 5) & 7, cd = (bc >> 8) & 31, as = (bc >> 16) & 31, af = (bc >> 21) & 7, ad = (bc >> 24) & 31;
    bool opaque = cs == 1 && cd == 0 && cf == 0 && as == 1 && ad == 0 && af == 0;
    GcCap(GL_BLEND, g_gc.blend, !opaque);
    if (!opaque && (!kGlCache || g_gc.blendKey != bc)) { glBlendFuncSeparate(BF(cs), BF(cd), BF(as), BF(ad)); glBlendEquationSeparate(BE(cf), BE(af)); g_gc.blendKey = bc; }
    g_sOut += lp();
    return true;
}

static void SetAttribs(int stride4, int nAttr)
{
    g_gc.vsAttr = 0;
    glBindVertexArray(g_vao);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    for (int a = 0; a < 1 + kMaxAttr; a++)
    {
        if (a <= nAttr) { glEnableVertexAttribArray(a); glVertexAttribPointer(a, 4, GL_FLOAT, GL_FALSE, stride4 * 4, (const void*)(uintptr_t)(16 * a)); }
        else { glDisableVertexAttribArray(a); glVertexAttrib4f(a, 0, 0, 0, 0); }
    }
}

bool Draw(const uint32_t* regs, const std::vector<uint32_t>& ps, const std::vector<const Vtx*>& v3, int ni)
{
    const float tgtH = IsShadowTarget(regs) ? (float)kShH : (float)FBH;
    if (!g_ok || ps.size() > 4096 || v3.empty()) return false;
    auto t0 = std::chrono::steady_clock::now();
    auto lap = [&]() { auto n = std::chrono::steady_clock::now(); double d = std::chrono::duration<double, std::milli>(n - t0).count(); t0 = n; return d; };
    // geometria
    const int stride = 4 + 4 * kMaxAttr;
    g_vb.resize(v3.size() * stride);
    size_t nv = 0;
    for (size_t t = 0; t + 2 < v3.size(); t += 3)
    {
        float* o = &g_vb[nv * stride];
        bool bad = false;
        for (int j = 0; j < 3; j++)
        {
            const Vtx& v = *v3[t + j];
            float w = v.invw > 1e-20f ? 1.0f / v.invw : 1.0f;
            float nx = v.x / FBW * 2.0f - 1.0f, ny = v.y / tgtH * 2.0f - 1.0f, nz = v.z * 2.0f - 1.0f;
            float* d = o + j * stride;
            d[0] = nx * w; d[1] = ny * w; d[2] = nz * w; d[3] = w;
            if (!std::isfinite(d[0] + d[1] + d[2] + d[3])) bad = true;
            for (int k = 0; k < kMaxAttr; k++) for (int c = 0; c < 4; c++) d[4 + 4 * k + c] = k < ni ? v.i[k].v[c] : 0.0f;
        }
        if (!bad) nv += 3;
    }
    g_msGeom += lap(); g_nTris += nv / 3;
    if (!nv) return true;
    if (!PrepState(regs, ps)) return false;
    SetAttribs(stride, kMaxAttr); GcClip(false);
    QBegin();
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(nv * stride * 4), g_vb.data(), GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)nv);
    if (g_gpuTime) QEnd(PsKey(ps), (uint32_t)(nv / 3));
    g_dirty = true; g_nDrawGL++;
    {   // 22AL: el driver acumula los comandos hasta que alguien espera; enviarlos cada pocos dibujos deja a la GPU trabajar en paralelo
        static const int every = [] { const char* e = std::getenv("OBLIVION_FLUSHEVERY"); return e ? std::atoi(e) : (g_ringIdx.map[0] ? 0 : 48); }();   // 23BJ: con anillos persistentes, 0 (sin glFlush) es lo mejor: 24 -> 30 fps; sin ellos 48
        static int since = 0;
        if (every > 0 && ++since >= every) { glFlush(); since = 0; }
    }
    g_msSubmit += lap();
    g_msGL = g_msGeom + g_msState + g_msSubmit;
    return true;
}

// Dibujo indexado: vertices unicos (solo los 'ni' interpolantes usados) + lista de indices de triangulos.
bool DrawIdx(const uint32_t* regs, const std::vector<uint32_t>& ps, const Vtx* uv, size_t nu, const std::vector<uint32_t>& el, int ni)
{
    const float tgtH = IsShadowTarget(regs) ? (float)kShH : (float)FBH;
    if (!g_ok || ps.size() > 4096 || !nu || el.size() < 3) { g_failWhy = "DrawIdx#1"; return false; }
    auto t0 = std::chrono::steady_clock::now();
    auto lap = [&]() { auto n = std::chrono::steady_clock::now(); double d = std::chrono::duration<double, std::milli>(n - t0).count(); t0 = n; return d; };
    const int stride = 4 + 4 * ni;
    g_vb.resize(nu * stride);
    std::vector<uint8_t> bad(nu, 0);
    for (size_t u = 0; u < nu; u++)
    {
        const Vtx& v = uv[u];
        float* d = &g_vb[u * stride];
        float w = v.invw > 1e-20f ? 1.0f / v.invw : 1.0f;
        float nx = v.x / FBW * 2.0f - 1.0f, ny = v.y / tgtH * 2.0f - 1.0f, nz = v.z * 2.0f - 1.0f;
        d[0] = nx * w; d[1] = ny * w; d[2] = nz * w; d[3] = w;
        if (!std::isfinite(d[0] + d[1] + d[2] + d[3])) bad[u] = 1;
        for (int k = 0; k < ni; k++) for (int c = 0; c < 4; c++) d[4 + 4 * k + c] = v.i[k].v[c];
    }
    g_ib.clear(); g_ib.reserve(el.size());
    for (size_t t = 0; t + 2 < el.size(); t += 3)
        if (!bad[el[t]] && !bad[el[t + 1]] && !bad[el[t + 2]]) { g_ib.push_back(el[t]); g_ib.push_back(el[t + 1]); g_ib.push_back(el[t + 2]); }
    g_msGeom += lap(); g_nTris += g_ib.size() / 3;
    if (g_ib.empty()) return true;
    if (!PrepState(regs, ps)) { g_failWhy = "DrawIdx#2"; return false; }
    t0 = std::chrono::steady_clock::now();
    SetAttribs(stride, ni); GcClip(false);
    QBegin();
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(nu * stride * 4), g_vb.data(), GL_STREAM_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(g_ib.size() * 4), g_ib.data(), GL_STREAM_DRAW);
    glDrawElements(GL_TRIANGLES, (GLsizei)g_ib.size(), GL_UNSIGNED_INT, nullptr);
    if (g_gpuTime) QEnd(PsKey(ps), (uint32_t)(g_ib.size() / 3));
    g_dirty = true; g_nDrawGL++;
    {   // 22AL: el driver acumula los comandos hasta que alguien espera; enviarlos cada pocos dibujos deja a la GPU trabajar en paralelo
        static const int every = [] { const char* e = std::getenv("OBLIVION_FLUSHEVERY"); return e ? std::atoi(e) : (g_ringIdx.map[0] ? 0 : 48); }();   // 23BJ: con anillos persistentes, 0 (sin glFlush) es lo mejor: 24 -> 30 fps; sin ellos 48
        static int since = 0;
        if (every > 0 && ++since >= every) { glFlush(); since = 0; }
    }
    g_msSubmit += lap();
    return true;
}

// 22AM diagnostico: guarda el destino de dibujo principal (lo que hay ahora mismo en g_colorTex) en un .ppm
void DumpColor(const char* fn)
{
    std::vector<uint16_t> px((size_t)FBW * FBH * 4);
    glBindTexture(GL_TEXTURE_2D, g_colorTex);
    glPixelStorei(GL_PACK_ALIGNMENT, 2);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_SHORT, px.data());
    if (FILE* f = std::fopen(fn, "wb"))
    {
        std::fprintf(f, "P6\n%d %d\n255\n", FBW, FBH);
        for (size_t i = 0; i < (size_t)FBW * FBH; i++) { uint8_t c[3] = {(uint8_t)(px[4 * i] >> 8), (uint8_t)(px[4 * i + 1] >> 8), (uint8_t)(px[4 * i + 2] >> 8)}; std::fwrite(c, 1, 3, f); }
        std::fclose(f);
    }
}

// ---- 22AM: dibujo con los vertices calculados en la GPU ------------------------------------------------
// el: indices del juego ya convertidos a lista de triangulos (gl_VertexID = indice = r0.x del shader de vertices).
struct VcbData { float c[1024]; uint32_t b[8]; float p0[4], p1[4]; uint32_t m[4]; int32_t sl[96 * 4]; };
static_assert(sizeof(VcbData) == 5712, "VCB std140");
const size_t kVcbStep = 5888, kVcbRing = kVcbStep * 640;
GLuint g_uboV = 0, g_zeroVB = 0; size_t g_uboVOff = 0, g_zeroN = 0; GLint g_maxTbo = 0;
// Bufer de vertices crudos: 4 buferes fijos (uno por fotograma, rotando) que NUNCA se reasignan. Con glBufferData en cada
// dibujo el driver d3d12 seguia usando la vista vieja del texture buffer (memoria ya liberada) y perdia el dispositivo.
const int kVbRing = 4; const size_t kVbDwords = 8u << 20;   // 32 MB cada uno
GLuint g_vbBufR[kVbRing] = {}, g_vbTexR[kVbRing] = {}; int g_vbCur = 0; size_t g_vbOff = 0; uint32_t g_vbFrame = 0xFFFFFFFFu;
std::vector<uint32_t> g_vbStage;
// 29CR: copia directa de vertices (memoria del juego -> anillo mapeado) sin el bufer intermedio ni su relleno de ceros
struct VbJob { uint32_t a, st, n, en; };
// 29ER: los vertices se copian al anillo ya en el orden de bytes del host (antes lo deshacia el shader en cada lectura: un tercio
// de su codigo). en: 0 tal cual, 1 8in16, 2 8in32, 3 16in32. Bucles sencillos que el compilador convierte en REV de NEON.
std::vector<VbJob> g_vbJobs; size_t g_vbTotal = 0; bool g_vbStaged = true;
// 29EE: cache por bufer del anillo de los vertices ya copiados (direccion+tamano -> posicion), con una huella dispersa de los datos para
// notar si el juego los reescribio. Cada objeto se dibuja en varias pasadas de luz: antes se copiaba 3-4 veces y el anillo de 32 MB se
// llenaba (el resto del fotograma iba por la CPU, ~120 ms por malla grande). OBLIVION_VBCACHE=0 lo quita.
struct VbCacheE { uint32_t off, hash; uint32_t gen = 0; uint64_t full = 0; };
std::unordered_map<uint64_t, VbCacheE> g_vbCache;
struct VbPend { uint64_t key; uint32_t st, hash; uint32_t gen = 0; uint64_t full = 0; };
std::vector<VbPend> g_vbPend;
long g_vbHits = 0, g_vbMiss = 0, g_vbRot = 0, g_vbGenHits = 0, g_vbGenChk = 0;
static uint32_t VbHash(uint32_t a, uint32_t n)
{
    static std::vector<uint8_t> shTmp;   // 29FX: con las copias de los bloqueos encima
    const uint32_t* p = (const uint32_t*)GpuSrc(a, n * 4, shTmp);
    const uint32_t step = n > 1024 ? n / 512 : 1;   // 29EU: ~512 muestras (antes 2048: ~5 % del hilo de la GPU)
    uint32_t h = 2166136261u ^ n;
    for (uint32_t i = 0; i < n; i += step) { h ^= p[i]; h *= 16777619u; }
    h ^= p[n - 1]; h *= 16777619u;
    return h;
}
// 29FS: vertices ENTRE fotogramas. El anillo de vertices se vacia en cada fotograma, asi que cada malla se volvia a copiar (con la
// vuelta de bytes) una vez por fotograma aunque no cambiara: ~240 copias por fotograma, VbCopy + memcpy + huella ~14 % del hilo de la
// GPU. Ahora, si TODOS los bufferes de vertices de un dibujo se pueden guardar, se copian una vez a una zona fija de 64 MB (su propia
// textura de bufer) con una copia de los bytes originales; la primera vez que se usan en cada fotograma se comparan enteros (memcmp:
// exacto) y dentro del fotograma basta la huella dispersa, como antes. Los que cambian 3 veces siguen por el anillo. Si la zona se
// llena se espera a la GPU y se vacia (dos veces en menos de 60 fotogramas: 600 sin entradas nuevas). OBLIVION_VBPERSIST=0 lo quita.
struct VbPE { uint32_t off, n, rawOff, hash, frameVal; uint8_t changes; bool dyn; };
std::unordered_map<uint64_t, VbPE> g_vbPers;
GLuint g_vbArenaBuf = 0, g_vbArenaTex = 0; uint8_t* g_vbArenaMap = nullptr; size_t g_vbArenaCap = 0, g_vbArenaOff = 0;   // (dwords)
std::vector<uint32_t> g_vbRaw; size_t g_vbRawOff = 0;   // (dwords)
bool g_vbUseArena = false; long g_vbPHit = 0, g_vbPNew = 0, g_vbPDyn = 0, g_vbPReset = 0, g_vbPFull = 0;
uint32_t g_vbPLastReset = 0xFFFFFFFFu, g_vbPNoNewUntil = 0;
static bool VbArenaOn()
{
    static int st = -1;
    if (st >= 0) return st == 1;
    st = 0;
    const char* e = std::getenv("OBLIVION_VBPERSIST"); if (!(e && std::atoi(e) == 1)) return false;   // 29FT: desactivado de serie (en la consola cuesta mas de lo que ahorra y el video de entrada no se veia)
    if (!glBufferStorage_) return false;
    g_vbArenaCap = 16u << 20;   // 64 MB
    glGenBuffers(1, &g_vbArenaBuf); glGenTextures(1, &g_vbArenaTex);
    glBindBuffer(GL_TEXTURE_BUFFER, g_vbArenaBuf);
    const GLbitfield fl = 0x0002 | 0x0040 | 0x0080;
    glBufferStorage_(GL_TEXTURE_BUFFER, (GLsizeiptr)(g_vbArenaCap * 4), nullptr, fl);
    g_vbArenaMap = (uint8_t*)glMapBufferRange(GL_TEXTURE_BUFFER, 0, (GLsizeiptr)(g_vbArenaCap * 4), fl);
    if (!g_vbArenaMap) { std::fprintf(stderr, "[gl] vertices entre fotogramas: sin mapeo persistente, desactivado\n"); return false; }
    glActiveTexture(GL_TEXTURE0 + 16); glBindTexture(GL_TEXTURE_BUFFER, g_vbArenaTex); glTexBuffer(GL_TEXTURE_BUFFER, GL_R32UI, g_vbArenaBuf);
    glActiveTexture(GL_TEXTURE0);
    g_gc.tbo = 0;   // la unidad 16 ha cambiado: que el siguiente dibujo vuelva a enlazar la suya
    g_vbRaw.resize(g_vbArenaCap);
    std::fprintf(stderr, "[gl] vertices entre fotogramas: %zu MB en la GPU, %zu MB de copia\n", (g_vbArenaCap * 4) >> 20, (g_vbRaw.size() * 4) >> 20);
    st = 1; return true;
}
uint8_t* g_vbMap[kVbRing] = {};   // 23BJ: mapeo persistente del anillo de vertices
bool g_hashVb = false; uint32_t g_lastVbHash = 0, g_lastVbAddr = 0, g_lastVbDw = 0;
void InitVS()
{
    glGenBuffers(1, &g_uboV); glBindBuffer(GL_UNIFORM_BUFFER, g_uboV); glBufferData(GL_UNIFORM_BUFFER, kVcbRing, nullptr, GL_DYNAMIC_DRAW);
    glGenBuffers(kVbRing, g_vbBufR); glGenTextures(kVbRing, g_vbTexR);
    glActiveTexture(GL_TEXTURE0 + 16);
    for (int i = 0; i < kVbRing; i++)
    {
        glBindBuffer(GL_TEXTURE_BUFFER, g_vbBufR[i]);
        static const bool persist = [] { const char* e = std::getenv("OBLIVION_PERSIST"); return !(e && std::atoi(e) == 0); }();
        if (persist && glBufferStorage_)
        {
            const GLbitfield fl = 0x0002 | 0x0040 | 0x0080;   // WRITE | PERSISTENT | COHERENT
            glBufferStorage_(GL_TEXTURE_BUFFER, (GLsizeiptr)(kVbDwords * 4), nullptr, fl);
            g_vbMap[i] = (uint8_t*)glMapBufferRange(GL_TEXTURE_BUFFER, 0, (GLsizeiptr)(kVbDwords * 4), fl);
            if (!g_vbMap[i]) std::fprintf(stderr, "[gl] mapeo persistente de vertices fallido\n");
        }
        else glBufferData(GL_TEXTURE_BUFFER, (GLsizeiptr)(kVbDwords * 4), nullptr, GL_DYNAMIC_DRAW);
        glBindTexture(GL_TEXTURE_BUFFER, g_vbTexR[i]); glTexBuffer(GL_TEXTURE_BUFFER, GL_R32UI, g_vbBufR[i]);
    }
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_MAX_TEXTURE_BUFFER_SIZE, &g_maxTbo);
    GLint al = 0; glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &al);
    GLint comb = 0, vtu = 0, ftu = 0; glGetIntegerv(0x8B4D, &comb); glGetIntegerv(0x8B4C, &vtu); glGetIntegerv(0x8872, &ftu);
    std::fprintf(stderr, "[gl] vertices en la GPU: texture buffer de hasta %d dwords, alineacion de UBO %d, unidades de textura: total %d, vertices %d, pixeles %d\n", g_maxTbo, al, comb, vtu, ftu);
}
// Prepara constantes y bufer de vertices; false si este dibujo debe ir por la CPU.
// 29GH: geometria repetida (hierba, hojas...): el sombreador CALCULA el indice (p. ej. indice mod 4) y lee un bufer de 4 vertices con
// indices 0..911. Copiando un vertice por indice se leia hasta 780 KB de memoria AJENA, que cambia sin bloqueos (era el aviso [vbgen]).
// La constante de lectura declara el tamano (dwords): si el rango se sale, se copia el bufer entero y nada mas. OBLIVION_VBRECORTE=0.
static inline void VbRecorta(int64_t& lo, int64_t& hi, uint32_t fc1)
{
    static const bool on = [] { const char* e = std::getenv("OBLIVION_VBRECORTE"); return !(e && std::atoi(e) == 0); }();
    const int64_t decl = (fc1 >> 2) & 0xFFFFFF;
    if (on && decl && hi > decl) { lo = 0; hi = decl; }
}
static bool PrepVS(const uint32_t* regs, VsObj& V, uint32_t minIdx, uint32_t maxIdx, bool clip, VcbData& d)
{
    static const bool kCMask = [] { const char* e = std::getenv("OBLIVION_CMASK"); return !(e && std::atoi(e) == 0); }();
    if (!kCMask || V.cAll) std::memcpy(d.c, regs + 0x4000, 1024 * 4);
    else for (const auto& r : V.cRanges) std::memcpy(d.c + 4 * r.first, regs + 0x4000 + 4 * r.first, (size_t)(r.second - r.first) * 16);
    std::memcpy(d.b, regs + 0x4900, 8 * 4);
    d.p0[0] = F(regs[0x210F]); d.p0[1] = F(regs[0x2110]); d.p0[2] = F(regs[0x2111]); d.p0[3] = F(regs[0x2112]);
    d.p1[0] = F(regs[0x2113]); d.p1[1] = F(regs[0x2114]); d.p1[2] = 0; d.p1[3] = 0;
    d.m[0] = regs[0x2206]; d.m[1] = clip ? 1u : 0u; d.m[2] = d.m[3] = 0;
    {   // 29CP: recorte por los planos cercano y lejano (0 <= z <= w, espacio de recorte D3D) sobre la posicion del shader, como la
        // GPU de la Xbox, salvo si el juego pide "sin recorte" (PA_CL_CLIP_CNTL bit 16). Solo con coordenadas de recorte reales.
        static const bool zc = [] { const char* e = std::getenv("OBLIVION_ZCLIP"); return !(e && std::atoi(e) == 0); }();
        const uint32_t vte = regs[0x2206];
        const bool realClip = (vte & 0x400) && !(vte & 0x100) && !(vte & 0x200);
        d.m[2] = (zc && realClip && !(regs[0x2204] & 0x10000u)) ? 1u : 0u;
    }
    std::memset(d.sl, 0, sizeof d.sl);
    if (maxIdx >= g_zeroN)
    {   // bufer de ceros para el atributo ficticio: un vec4 por indice posible
        if (maxIdx >= (1u << 22)) { g_failWhy = "PrepVS:indice"; return false; }
        g_zeroN = std::max<size_t>((size_t)maxIdx + 1, std::max<size_t>(g_zeroN * 2, 65536));
        std::vector<float> z(g_zeroN * 4, 0.0f);
        if (!g_zeroVB) glGenBuffers(1, &g_zeroVB);
        glBindBuffer(GL_ARRAY_BUFFER, g_zeroVB);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(z.size() * 4), z.data(), GL_STATIC_DRAW);
    }
    static const bool kVbCache = [] { const char* e = std::getenv("OBLIVION_VBCACHE"); return !(e && std::atoi(e) == 0); }();
    // posicion en el anillo: un bufer por fotograma (y otro si se llena antes de acabar el fotograma)
    bool rotated = false;
retry:
    if (g_vbFrame != g_frameNo || rotated)
    {
        static GLsync vbF[kVbRing] = {}; int nx = (g_vbCur + 1) % kVbRing; RingRotate(vbF, g_vbCur, nx);
        g_vbFrame = g_frameNo; g_vbCur = nx; g_vbOff = 0; g_vbCache.clear();
    }
    g_vbStage.clear(); g_vbJobs.clear(); g_vbTotal = 0; g_vbPend.clear();
    bool cachedSlot[96] = {};   // (por fetch constant: 0..95; el juego usa sobre todo las altas)
    static const bool kDirect = [] { const char* e = std::getenv("OBLIVION_VBDIRECT"); return !(e && std::atoi(e) == 0); }();
    static const bool vbDiag = std::getenv("OBLIVION_VBRACE") != nullptr;
    g_vbStaged = !kDirect || vbDiag || g_hashVb || !g_vbMap[g_vbCur];
    g_vbUseArena = false;
    if (kVbCache && !vbDiag && !g_hashVb && !rotated && V.slots.size() <= 16 && g_shN.load() == 0 && VbArenaOn())
    {   // 29FS: ¿pueden ir todos los bufferes de este dibujo a la zona fija?
        struct PS { uint64_t key; uint32_t a, n, en, vh; int64_t lo; int k; bool ins; };
        PS ps[16]; int np = 0; bool all = true; size_t need = 0, needRaw = 0;
        for (const VSlot& sl : V.slots)
        {
            uint32_t fc0 = regs[0x4800 + 2 * sl.k], fc1 = regs[0x4801 + 2 * sl.k];
            int64_t lo = (int64_t)minIdx * sl.stride + sl.lo, hi = (int64_t)maxIdx * sl.stride + sl.hi; VbRecorta(lo, hi, fc1);
            if (lo < 0 || hi <= lo || hi - lo > (8 << 20)) { all = false; break; }
            uint32_t a = Phys(fc0 & ~3u) + (uint32_t)lo * 4, n = (uint32_t)(hi - lo);
            if (!GuestIsCommitted(a) || !GuestIsCommitted(a + 4 * n - 4)) { all = false; break; }
            const uint32_t en = fc1 & 3; const uint64_t key = ((uint64_t)a << 32) | ((uint64_t)n << 2) | en;
            const uint32_t vh = VbHash(a, n);
            bool ins = true;
            auto it = g_vbPers.find(key);
            if (it != g_vbPers.end())
            {
                VbPE& pe = it->second;
                if (pe.dyn) { all = false; break; }
                bool ok = pe.hash == vh && (pe.frameVal == g_frameNo || std::memcmp(g_base + a, g_vbRaw.data() + pe.rawOff, (size_t)n * 4) == 0);
                if (ok) { pe.frameVal = g_frameNo; ins = false; }
                else if (++pe.changes >= 3) { pe.dyn = true; g_vbPDyn++; all = false; break; }
            }
            if (ins) { need += (n + 63) & ~63u; needRaw += n; }
            ps[np++] = {key, a, n, en, vh, lo, (int)sl.k, ins};
        }
        if (all && need)
        {
            const bool fits = g_vbArenaOff + need <= g_vbArenaCap && g_vbRawOff + needRaw <= g_vbRaw.size();
            if (!fits)
            {
                all = false;
                if (g_frameNo >= g_vbPNoNewUntil && need <= g_vbArenaCap / 8)
                {
                    if (g_vbPLastReset != 0xFFFFFFFFu && g_frameNo - g_vbPLastReset < 60) { g_vbPNoNewUntil = g_frameNo + 600; g_vbPFull++; }
                    else { glFinish(); g_vbPers.clear(); g_vbArenaOff = 0; g_vbRawOff = 0; g_vbPReset++; g_vbPLastReset = g_frameNo; }
                }
            }
            else if (g_frameNo < g_vbPNoNewUntil) all = false;
        }
        if (all)
        {
            for (int i = 0; i < np; i++)
            {
                PS& q = ps[i];
                if (q.ins)
                {
                    VbCopy(g_vbArenaMap + g_vbArenaOff * 4, g_base + q.a, q.n, q.en);
                    std::memcpy(g_vbRaw.data() + g_vbRawOff, g_base + q.a, (size_t)q.n * 4);
                    VbPE& pe = g_vbPers[q.key];
                    pe.off = (uint32_t)g_vbArenaOff; pe.n = q.n; pe.rawOff = (uint32_t)g_vbRawOff; pe.hash = q.vh; pe.frameVal = g_frameNo; pe.dyn = false;
                    g_vbArenaOff += (q.n + 63) & ~63u; g_vbRawOff += q.n; g_vbPNew++;
                }
                else g_vbPHit++;
                const VbPE& pe = g_vbPers[q.key];
                d.sl[4 * q.k] = (int32_t)((int64_t)pe.off - q.lo); d.sl[4 * q.k + 1] = 0;
            }
            g_vbUseArena = true;
            if ((g_vbPHit + g_vbPNew) % 50000 == 1)
                std::fprintf(stderr, "[gl] vertices entre fotogramas: %ld reutilizados, %ld guardados, %zu entradas, %zu de %zu MB; cambiantes %ld, vaciados %ld, llena %ld\n",
                             g_vbPHit, g_vbPNew, g_vbPers.size(), (g_vbArenaOff * 4) >> 20, (g_vbArenaCap * 4) >> 20, g_vbPDyn, g_vbPReset, g_vbPFull);
            return true;
        }
    }
    for (const VSlot& sl : V.slots)
    {
        uint32_t fc0 = regs[0x4800 + 2 * sl.k], fc1 = regs[0x4801 + 2 * sl.k];
        int64_t lo = (int64_t)minIdx * sl.stride + sl.lo, hi = (int64_t)maxIdx * sl.stride + sl.hi; VbRecorta(lo, hi, fc1);   // dwords desde el inicio del bufer
        if (lo < 0 || hi <= lo || hi - lo > (8 << 20)) { g_failWhy = "PrepVS:rango"; return false; }
        uint32_t a = Phys(fc0 & ~3u) + (uint32_t)lo * 4, n = (uint32_t)(hi - lo);
        if (!GuestIsCommitted(a) || !GuestIsCommitted(a + 4 * n - 4)) { g_failWhy = "PrepVS:memoria"; return false; }
        {   // (medida 29GH, OBLIVION_VBCOMPARA=1) ¿se sale el rango del tamano declarado en la constante de lectura (fc1, dwords)?
            static const bool kM = [] { const char* e = std::getenv("OBLIVION_VBCOMPARA"); return e && std::atoi(e) == 1; }();
            if (kM)
            {
                const uint32_t decl = (fc1 >> 2) & 0xFFFFFF, end = (uint32_t)hi; static uint64_t c[4] = {}, dw[2] = {}; static int ns = 0; static uint32_t lf2 = 0;
                c[decl == 0 ? 0 : end > decl ? 2 : 1]++; dw[0] += n; if (decl && end > decl) dw[1] += std::min(n, end - decl);
                if (decl && end > decl && end > decl + 64 && ns++ < 12) std::fprintf(stderr, "[vbrango] fuera: vb %08X declarado %u dwords, se lee hasta %u; paso %u, indices %u..%u, desplazamiento %d..%d\n", Phys(fc0 & ~3u), decl, end, sl.stride, (unsigned)minIdx, (unsigned)maxIdx, (int)sl.lo, (int)sl.hi);
                if (decl && end > decl)
                {
                    static std::map<uint32_t, std::array<uint64_t, 3>> by; auto& b = by[V.hash]; b[0]++; b[1] += end - decl; b[2] = std::max<uint64_t>(b[2], (uint64_t)decl); if (end <= decl + 64) { static int nsm = 0; if (nsm++ < 25) std::fprintf(stderr, "[vbrango] POCO fuera: vs %08X slot %u declarado %u, hasta %u, paso %u, indices %u..%u\n", V.hash, sl.k, decl, end, sl.stride, (unsigned)minIdx, (unsigned)maxIdx); }
                    if (b[0] == 1) { char fn[64]; std::snprintf(fn, sizeof fn, "vs_fuera_%08X.txt", V.hash); if (FILE* fo = std::fopen(fn, "w")) { std::fprintf(fo, "// slot %u decl %u stride %u idx %u..%u\n%s", sl.k, decl, sl.stride, (unsigned)minIdx, (unsigned)maxIdx, V.src.c_str()); std::fclose(fo); } }
                    static uint32_t lf3 = 0; if (g_frameNo - lf3 >= 600) { lf3 = g_frameNo; for (auto& e : by) std::fprintf(stderr, "[vbrango] vs %08X: %llu lecturas fuera, %llu dwords de mas, declarado max %llu\n", e.first, (unsigned long long)e.second[0], (unsigned long long)e.second[1], (unsigned long long)e.second[2]); }
                }
                if (g_frameNo - lf2 >= 300) { lf2 = g_frameNo; std::fprintf(stderr, "[vbrango] sin tamano %llu, dentro %llu, fuera %llu; dwords leidos %llu, de ellos fuera %llu\n", (unsigned long long)c[0], (unsigned long long)c[1], (unsigned long long)c[2], (unsigned long long)dw[0], (unsigned long long)dw[1]); }
            }
        }
        const uint32_t en = fc1 & 3;
        uint32_t vh = 0, vbGen = 0; uint64_t vbFull = 0; const uint64_t key = ((uint64_t)a << 32) | ((uint64_t)n << 2) | en;   // (el orden de bytes forma parte de la copia)
        if (kVbCache && !vbDiag && !g_hashVb)
        {
            auto it = g_vbCache.find(key);
            // 29GD: sin huella en cada dibujo: si ningun bloqueo del juego (ni la retirada de una copia) ha tocado sus paginas desde que se
            // copio EN ESTE FOTOGRAMA, es el mismo contenido (comprobado en el PC con OBLIVION_VBCOMPARA=1: 0 fallos en 2,8 millones).
            // Red de seguridad: 1 de cada 16 (rota con el fotograma) sigue comprobando la huella; si alguna vez no cuadra se anota y se
            // vuelve a la huella para siempre. OBLIVION_VBGEN=0 lo quita.
            static const bool kGen0 = [] { const char* e = std::getenv("OBLIVION_VBGEN"); return !(e && std::atoi(e) == 0); }();
            static bool kGen = [] { const char* e = std::getenv("OBLIVION_VBGEN"); const char* c = std::getenv("OBLIVION_VBCOMPARA"); return !(e && std::atoi(e) == 0) && !(c && std::atoi(c) == 1); }();
            vbGen = LockGenOf(a, n * 4);
            const bool small = n <= 64;   // 29GI: los bufers pequenos (HUD, rectangulos) siempre se comprueban
            const bool chk = !kGen || small || (((a >> 6) + n + g_frameNo) & 15) == 0;
            if (chk) vh = VbHash(a, n);
            if (!chk && it != g_vbCache.end() && it->second.gen == vbGen)
            {
                d.sl[4 * sl.k] = (int32_t)((int64_t)it->second.off - lo); d.sl[4 * sl.k + 1] = 0;
                if (sl.k < 96) cachedSlot[sl.k] = true;
                g_vbHits++; g_vbGenHits++;
                continue;
            }
            if (chk && kGen && it != g_vbCache.end())
            {
                g_vbGenChk++;
                if (small && it->second.gen == vbGen && it->second.hash != vh) { if (g_smallBad++ < 40) std::fprintf(stderr, "[vbgen] PEQUENO fotograma %u: vb %08X (%u dwords) vs %08X cambio sin bloqueo\n", g_frameNo, a, n, V.hash); }
                else if (it->second.gen == vbGen && it->second.hash != vh)
                {
                    kGen = false;
                    std::fprintf(stderr, "[vbgen] AVISO fotograma %u: vb %08X (%u dwords) cambio sin bloqueo: se vuelve a la huella en todos (tras %ld comprobaciones buenas)\n", g_frameNo, a, n, g_vbGenChk);
                }
            }
            // (OBLIVION_VBCOMPARA=1): ¿la generacion de los bloqueos predice bien si el contenido ha cambiado? Verdad = huella de TODOS
            // los bytes. "PELIGRO" = cambio sin ningun bloqueo en medio (saltarse la huella dibujaria datos viejos).
            static const bool kCmp = [] { const char* e = std::getenv("OBLIVION_VBCOMPARA"); return e && std::atoi(e) == 1; }();
            if (kCmp)
            {
                static std::vector<uint8_t> tmpC; const uint64_t* q = (const uint64_t*)GpuSrc(a, n * 4, tmpC);
                uint64_t fh = 1469598103934665603ull; for (uint32_t i = 0; i < n / 2; i++) { uint64_t w; std::memcpy(&w, q + i, 8); fh = (fh ^ w) * 1099511628211ull; } if (n & 1) { uint32_t w; std::memcpy(&w, (const uint8_t*)q + (n - 1) * 4, 4); fh = (fh ^ w) * 1099511628211ull; }
                vbFull = fh;   // (29GH: la generacion vale la leida ANTES de la huella, como en el uso normal)
                static std::unordered_map<uint64_t, std::vector<uint8_t>> s_cmpCopy; static uint32_t s_cmpF = 0; if (s_cmpF != g_frameNo) { s_cmpF = g_frameNo; s_cmpCopy.clear(); }
                static long nc[8] = {}; static int nd = 0;
                if (it != g_vbCache.end())
                {
                    const bool same = it->second.full == fh, gs = it->second.gen == vbGen, hs = it->second.hash == vh;
                    nc[(same ? 1 : 0) | (gs ? 2 : 0) | (hs ? 4 : 0)]++;
                    if (!same && gs && nd++ < 40)
                    {
                        std::fprintf(stderr, "[vbcompara] PELIGRO fotograma %u: vb %08X (%u dwords) cambio sin bloqueo (huella muestreada %s)\n", g_frameNo, a, n, hs ? "NO lo ve" : "lo ve");
                        // 29GH: que bytes cambian y (con OBLIVION_WTRAP=1) quien ha escrito esa pagina
                        auto ic = s_cmpCopy.find(key);
                        if (ic != s_cmpCopy.end() && ic->second.size() == n * 4)
                        {
                            const uint8_t* q2 = GpuSrc(a, n * 4, tmpC); uint32_t f0 = n * 4, f1 = 0, nb = 0;
                            for (uint32_t i = 0; i < n * 4; i++) if (q2[i] != ic->second[i]) { if (f0 == n * 4) f0 = i; f1 = i; nb++; }
                            uint32_t z0 = 0; for (uint32_t i = 0; i < n * 4; i++) z0 += ic->second[i] == 0;
                            std::fprintf(stderr, "[vbcompara]   bytes distintos %u de %u (del %u al %u; antes %u eran cero), copias vigentes encima %d\n", nb, n * 4, f0, f1, z0, (int)GpuShadowOverlaps(a, n * 4));
                            if (nb) { ::WTrapReport((a + f0) & 0x1FFFF000u); if (((a + f1) ^ (a + f0)) >> 12) ::WTrapReport((a + f1) & 0x1FFFF000u); }
                        }
                    }
                }
                static uint32_t lf = 0; if (g_frameNo - lf >= 600) { lf = g_frameNo; std::fprintf(stderr, "[vbcompara] igual y generacion igual %ld; igual pero bloqueado %ld; CAMBIA sin bloqueo %ld (la huella no lo ve: %ld); cambia con bloqueo %ld (la huella no lo ve: %ld)\n",
                    nc[3] + nc[7], nc[1] + nc[5], nc[2] + nc[6], nc[6], nc[0] + nc[4], nc[4]); }
                if (std::getenv("OBLIVION_WTRAP")) { const uint8_t* q3 = GpuSrc(a, n * 4, tmpC); s_cmpCopy[key].assign(q3, q3 + n * 4); }
            }
            if (chk && it != g_vbCache.end() && it->second.hash == vh && (kGen0 ? it->second.gen == vbGen : true))   // 29GH: la huella es por muestras y se deja cambios: si hubo bloqueo, se copia
            {   // ya copiados en este bufer del anillo: posicion absoluta
                d.sl[4 * sl.k] = (int32_t)((int64_t)it->second.off - lo); d.sl[4 * sl.k + 1] = 0;
                if (sl.k < 96) cachedSlot[sl.k] = true;
                g_vbHits++;
                continue;
            }
            g_vbMiss++;
        }
        size_t st = g_vbTotal;
        if (kVbCache && !vbDiag && !g_hashVb) g_vbPend.push_back({key, (uint32_t)st, vh, vbGen, vbFull});
        if (g_vbStaged) { static std::vector<uint8_t> shTmp; g_vbStage.resize(st + n); VbCopy(&g_vbStage[st], GpuSrc(a, n * 4, shTmp), n, en); }
        else g_vbJobs.push_back({a, (uint32_t)st, n, en});
        g_vbTotal = st + n;
        d.sl[4 * sl.k] = (int32_t)((int64_t)st - lo); d.sl[4 * sl.k + 1] = 0;   // (ya en orden del host)
    }
    {   // 24BX diagnostico: OBLIVION_VBRACE=<hash del shader de vertices>: tras copiar sus vertices, otro hilo vuelve a leer la
        // memoria del juego a los 0,3 / 2 / 10 ms; si cambia, alguien la estaba escribiendo MIENTRAS se dibujaba (carrera).
        static const uint32_t raceVs = [] { const char* e = std::getenv("OBLIVION_VBRACE"); return e ? (uint32_t)std::strtoul(e, nullptr, 16) : 0u; }();
        if (raceVs && V.hash == raceVs && !V.slots.empty())
        {
            const VSlot& sl = V.slots[0];
            uint32_t fc0 = regs[0x4800 + 2 * sl.k];
            int64_t lo = (int64_t)minIdx * sl.stride + sl.lo, hi = (int64_t)maxIdx * sl.stride + sl.hi;
            uint32_t a = Phys(fc0 & ~3u) + (uint32_t)lo * 4, n = (uint32_t)(hi - lo);
            auto hashMem = [](uint32_t a, uint32_t n) { uint32_t h = 2166136261u; for (uint32_t i = 0; i < n; i++) { h ^= *(uint32_t*)(g_base + a + 4 * i); h *= 16777619u; } return h; };
            uint32_t h0 = 2166136261u; for (uint32_t i = 0; i < n && i < g_vbStage.size(); i++) { h0 ^= g_vbStage[i]; h0 *= 16777619u; }
            uint32_t fr = g_frameNo;
            {   // ¿datos disparatados en los vertices? (medios flotantes: exponente maximo = inf/NaN, o modulo > 4096)
                long bad = 0, tot = 0;
                for (uint32_t i = 0; i < n && i < g_vbStage.size(); i++)
                {
                    uint32_t w = __builtin_bswap32(g_vbStage[i]);
                    for (int hh = 0; hh < 2; hh++)
                    {
                        uint32_t hv = (w >> (16 * hh)) & 0xFFFF, ex = (hv >> 10) & 31;
                        tot++; if (ex == 31 || ex >= 27) bad++;
                    }
                }
                static std::atomic<long> nDraw{0};
                if (bad || (nDraw++ % 400) == 0) std::fprintf(stderr, "[vbdata] fotograma %u vb %08X: %ld de %ld medios flotantes disparatados (min %u max %u)\n", fr, a, bad, tot, minIdx, maxIdx);
            }
            static std::atomic<int> live{0};
            if (live < 8)
            {
                live++;
                std::thread([=]() {
                    static std::atomic<long> nChk{0}, nChg{0}; static std::atomic<int> nDump{0};
                    const int delays[3] = {300, 2000, 10000};
                    int changedAt = -1;
                    for (int k = 0; k < 3; k++)
                    {
                        std::this_thread::sleep_for(std::chrono::microseconds(k == 0 ? delays[0] : delays[k] - delays[k - 1]));
                        if (hashMem(a, n) != h0) { changedAt = delays[k]; if (nDump++ < 6) ::DumpGuestThreadsPub("[vbrace] escribiendo:"); break; }
                    }
                    nChk++; if (changedAt >= 0) nChg++;
                    if (changedAt >= 0 || nChk % 200 == 0)
                        std::fprintf(stderr, "[vbrace] fotograma %u vb %08X (%u dwords): %s (cambiados %ld de %ld)\n", fr, a, n,
                                     changedAt >= 0 ? (changedAt <= 2000 ? "CAMBIA ENSEGUIDA" : "cambia a los 10 ms") : "estable", nChg.load(), nChk.load());
                    live--;
                }).detach();
            }
        }
    }
    if (g_hashVb)
    {   // 23BA diagnostico (capturas): hash de TODOS los vertices usados y direccion del primer bufer
        uint32_t h = 2166136261u; for (uint32_t x : g_vbStage) { h ^= x; h *= 16777619u; }
        g_lastVbHash = h; g_lastVbAddr = V.slots.empty() ? 0 : (regs[0x4800 + 2 * V.slots[0].k] & ~3u); g_lastVbDw = (uint32_t)g_vbStage.size();
    }
    if (g_vbTotal > kVbDwords) { g_failWhy = "PrepVS:enorme"; return false; }
    if (g_vbOff + g_vbTotal > kVbDwords)
    {   // 29EE: este bufer del anillo esta lleno: se pasa al siguiente (esperando a la GPU si aun lo usa) en vez de dibujar en la CPU
        if (!rotated && g_vbOff > 0) { rotated = true; g_vbRot++; goto retry; }
        g_failWhy = "PrepVS:anillo lleno"; return false;
    }
    for (const VSlot& sl : V.slots) if (!(sl.k < 96 && cachedSlot[sl.k])) d.sl[4 * sl.k] += (int32_t)g_vbOff;
    if ((g_vbHits + g_vbMiss) % 20000 == 1) std::fprintf(stderr, "[gl] cache de vertices: %ld reutilizados (%ld sin huella, %ld comprobados), %ld copiados, %ld cambios de bufer a mitad de fotograma\n", g_vbHits, g_vbGenHits, g_vbGenChk, g_vbMiss, g_vbRot);
    return true;
}
static void BindVS(const VcbData& d, const VsObj* V = nullptr)
{
    InitRings();
    static const bool kCMask = [] { const char* e = std::getenv("OBLIVION_CMASK"); return !(e && std::atoi(e) == 0); }();
    size_t ro = SIZE_MAX;
    if (g_rings && kCMask && V && !V->cAll)
    {   // 29CR: solo las constantes que lee el shader y el resto de campos (el resto del bloque se queda sin escribir: no se lee)
        uint8_t* dst = nullptr; ro = g_ringVcb.Reserve(sizeof d, 256, &dst);
        if (ro != SIZE_MAX)
        {
            for (const auto& r : V->cRanges) std::memcpy(dst + 16 * r.first, d.c + 4 * r.first, (size_t)(r.second - r.first) * 16);
            std::memcpy(dst + offsetof(VcbData, b), (const uint8_t*)&d + offsetof(VcbData, b), sizeof d - offsetof(VcbData, b));
        }
    }
    if (ro == SIZE_MAX) ro = g_rings ? g_ringVcb.Put(&d, sizeof d, 256) : SIZE_MAX;
    if (ro != SIZE_MAX) glBindBufferRange(GL_UNIFORM_BUFFER, 2, g_ringVcb.Buf(), (GLintptr)ro, sizeof d);
    else
    {
        glBindBuffer(GL_UNIFORM_BUFFER, g_uboV);
        if (g_uboVOff + kVcbStep > kVcbRing) { glBufferData(GL_UNIFORM_BUFFER, kVcbRing, nullptr, GL_DYNAMIC_DRAW); g_uboVOff = 0; }
        glBufferSubData(GL_UNIFORM_BUFFER, (GLintptr)g_uboVOff, sizeof d, &d);
        glBindBufferRange(GL_UNIFORM_BUFFER, 2, g_uboV, (GLintptr)g_uboVOff, sizeof d);
        g_uboVOff += kVcbStep;
    }
    if (!g_vbStaged && g_vbMap[g_vbCur]) { static std::vector<uint8_t> shTmp; for (const VbJob& j : g_vbJobs) CpVb(g_vbMap[g_vbCur] + (g_vbOff + j.st) * 4, j.a, j.n, j.en, shTmp); }   // 29HS: por el hilo ayudante
    else if (g_vbMap[g_vbCur]) std::memcpy(g_vbMap[g_vbCur] + g_vbOff * 4, g_vbStage.data(), g_vbStage.size() * 4);
    else
    {
    glBindBuffer(GL_TEXTURE_BUFFER, g_vbBufR[g_vbCur]);
    {   // sin sincronizar: esta zona del anillo no la usa ninguna GPU (cada fotograma escribe en su propio bufer, 4 en rotacion)
        static const bool sub = std::getenv("OBLIVION_GPUVS_SUBDATA") != nullptr;
        void* p = sub ? nullptr : glMapBufferRange(GL_TEXTURE_BUFFER, (GLintptr)(g_vbOff * 4), (GLsizeiptr)(g_vbStage.size() * 4), GL_MAP_WRITE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_INVALIDATE_RANGE_BIT);
        if (p) { std::memcpy(p, g_vbStage.data(), g_vbStage.size() * 4); glUnmapBuffer(GL_TEXTURE_BUFFER); }
        else glBufferSubData(GL_TEXTURE_BUFFER, (GLintptr)(g_vbOff * 4), (GLsizeiptr)(g_vbStage.size() * 4), g_vbStage.data());
    }
    }
    for (const VbPend& pd : g_vbPend) g_vbCache[pd.key] = {(uint32_t)(g_vbOff + pd.st), pd.hash, pd.gen, pd.full};   // (solo tras copiarlos)
    g_vbOff += (g_vbTotal + 63) & ~(size_t)63;
    {   // 29FS: textura de los vertices: la zona fija si todo el dibujo esta alli, si no la del anillo
        const GLuint tex = g_vbUseArena ? g_vbArenaTex : g_vbTexR[g_vbCur];
        if (!kGlCache || g_gc.tbo != tex) { glActiveTexture(GL_TEXTURE0 + 16); glBindTexture(GL_TEXTURE_BUFFER, tex); g_gc.tbo = tex; }
    }
    if (kGlCache && g_gc.vsAttr) return;   // 29CS: el VAO ya tiene la disposicion de los dibujos con vertices en la GPU
    glBindVertexArray(g_vao);
    // todo sale de uVB, pero el driver d3d12 descarta los dibujos sin atributos: atributo 0 = bufer de ceros (16 bytes por indice)
    glBindBuffer(GL_ARRAY_BUFFER, g_zeroVB);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 16, nullptr);
    for (int a = 1; a < 1 + kMaxAttr; a++) glDisableVertexAttribArray(a);
    g_gc.vsAttr = 1;
}
// 22AM: verificacion (OBLIVION_GPUVS_CHECK=1): ejecuta el shader de vertices traducido con transform feedback sobre los primeros
// indices del dibujo y lo compara con el interprete de la CPU (posicion final de recorte + 4 primeras interpolantes).
static void CheckVS(const uint32_t* regs, const std::vector<uint32_t>& vs, VsObj& V, const std::vector<uint32_t>& el, bool clip)
{
    GpuCopyDrain();   // 29HS
    static std::map<uint64_t, GLuint> tfProg; static GLuint tfBuf = 0; static std::map<uint64_t, int> nChecksV;
    int& nChecks = nChecksV[V.key];
    static const int maxChecks = [] { const char* e = std::getenv("OBLIVION_GPUVS_CHECKN"); return e ? std::atoi(e) : 3; }();
    if (nChecks >= maxChecks) return;   // dibujos comprobados por shader
    GLuint& tp = tfProg[V.key];
    if (!tp)
    {
        tp = glCreateProgram();
        glAttachShader(tp, V.obj);
        const char* names[5] = {"gl_Position", "vI[0]", "vI[1]", "vI[2]", "vI[3]"};
        glTransformFeedbackVaryings(tp, 5, names, GL_INTERLEAVED_ATTRIBS);
        glLinkProgram(tp);
        GLint ok = 0; glGetProgramiv(tp, GL_LINK_STATUS, &ok);
        if (!ok) { char log[2048]; GLsizei nn = 0; glGetProgramInfoLog(tp, sizeof log, &nn, log); std::fprintf(stderr, "[gpuvs-check] no enlaza: %s\n", log); return; }
        glUseProgram(tp);
        GLuint bi = glGetUniformBlockIndex(tp, "VCB"); if (bi != 0xFFFFFFFFu) glUniformBlockBinding(tp, bi, 2);
        GLint l = glGetUniformLocation(tp, "uVB"); if (l >= 0) glUniform1i(l, 16);
    }
    nChecks++;
    std::vector<uint32_t> pts;
    {   // 24BU: 48 indices repartidos por todo el dibujo (antes los 48 primeros)
        static const size_t kPts = [] { const char* e = std::getenv("OBLIVION_GPUVS_CHECKPTS"); return e ? (size_t)std::atoi(e) : (size_t)48; }();
        size_t stepI = el.size() > kPts ? el.size() / kPts : 1;
        for (size_t q = 0; q < el.size() && pts.size() < kPts; q += stepI) { uint32_t v = el[q]; if (std::find(pts.begin(), pts.end(), v) == pts.end()) pts.push_back(v); }
    }
    if (!tfBuf) glGenBuffers(1, &tfBuf);
    glUseProgram(tp);
    glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, tfBuf);
    glBufferData(GL_TRANSFORM_FEEDBACK_BUFFER, (GLsizeiptr)(pts.size() * 80), nullptr, GL_STREAM_READ);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, tfBuf);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(pts.size() * 4), pts.data(), GL_STREAM_DRAW);
    glEnable(GL_RASTERIZER_DISCARD);
    glBeginTransformFeedback(GL_POINTS);
    glDrawElements(GL_POINTS, (GLsizei)pts.size(), GL_UNSIGNED_INT, nullptr);
    glEndTransformFeedback();
    glDisable(GL_RASTERIZER_DISCARD);
    std::vector<float> got(pts.size() * 20, 0.0f);
    if (const void* p = glMapBufferRange(GL_TRANSFORM_FEEDBACK_BUFFER, 0, (GLsizeiptr)(pts.size() * 80), GL_MAP_READ_BIT)) { std::memcpy(got.data(), p, got.size() * 4); glUnmapBuffer(GL_TRANSFORM_FEEDBACK_BUFFER); }
    GLenum err = glGetError();
    // referencia: el interprete de la CPU y la misma proyeccion
    uint32_t vte = regs[0x2206];
    float xs = F(regs[0x210F]), xo = F(regs[0x2110]), ys = F(regs[0x2111]), yo = F(regs[0x2112]), zs = F(regs[0x2113]), zo = F(regs[0x2114]);
    double maxP = 0, maxI = 0; int bad = 0;
    static Exec Ev; std::memset((void*)&Ev, 0, sizeof Ev);
    for (size_t u = 0; u < pts.size(); u++)
    {
        InitExec(Ev, regs, true);
        Ev.r[0].v[0] = (float)pts[u];
        RunShader(Ev, vs);
        const V4& o = Ev.out[62];
        float x = o.v[0], y = o.v[1], z = o.v[2], w = o.v[3];
        bool w0 = vte & 0x400; float invw = w0 ? (w != 0 ? 1 / w : 1) : (w != 0 ? w : 1);
        if (!(vte & 0x100)) { x *= invw; y *= invw; } if (!(vte & 0x200)) z *= invw;
        if (vte & 0x10) z *= zs; if (vte & 0x20) z += zo; if (vte & 1) x *= xs; if (vte & 2) x += xo; if (vte & 4) y *= ys; if (vte & 8) y += yo;
        float W = (w0 && w != 0) ? w : (invw > 1e-20f ? 1 / invw : 1);
        float ref[20] = {(x / 1280.0f * 2 - 1) * W, (y / 720.0f * 2 - 1) * W, (z * 2 - 1) * W, W};
        for (int k = 0; k < 4; k++) for (int c = 0; c < 4; c++) ref[4 + 4 * k + c] = Ev.out[k].v[c];
        double dp = 0, di = 0;
        for (int c = 0; c < 4; c++) dp = std::max(dp, (double)std::fabs(ref[c] - got[20 * u + c]) / std::max(1.0, (double)std::fabs(ref[c])));
        for (int c = 4; c < 20; c++) di = std::max(di, (double)std::fabs(ref[c] - got[20 * u + c]) / std::max(1.0, (double)std::fabs(ref[c])));
        maxP = std::max(maxP, dp); maxI = std::max(maxI, di);
        if (u < 2 && !std::getenv("OBLIVION_GPUVS_CHECKN")) std::fprintf(stderr, "[gpuvs-check]   vs %08X muestra indice %u: GPU pos=(%g %g %g %g) i0=(%g %g %g %g)\n", V.hash, pts[u], got[20 * u], got[20 * u + 1], got[20 * u + 2], got[20 * u + 3], got[20 * u + 4], got[20 * u + 5], got[20 * u + 6], got[20 * u + 7]);
        {   // 24BU: vertices disparados en la GPU (fuera de pantalla x10) pero no en la CPU
            float gw = got[20 * u + 3], cw = ref[3];
            bool gOut = gw != 0 && (std::fabs(got[20 * u] / gw) > 10 || std::fabs(got[20 * u + 1] / gw) > 10);
            bool cOut = cw != 0 && (std::fabs(ref[0] / cw) > 10 || std::fabs(ref[1] / cw) > 10);
            static int nOut = 0;
            if (gOut != cOut && nOut++ < 12) std::fprintf(stderr, "[gpuvs-out] vs %08X indice %u: CPU pos=(%g %g %g %g) GPU pos=(%g %g %g %g)\n", V.hash, pts[u], ref[0], ref[1], ref[2], ref[3], got[20 * u], got[20 * u + 1], got[20 * u + 2], got[20 * u + 3]);
        }
        if ((dp > 1e-3 || di > 1e-3) && bad++ < 2)
            std::fprintf(stderr, "[gpuvs-check]   vs %08X indice %u: CPU pos=(%g %g %g %g) i0=(%g %g %g %g) | GPU pos=(%g %g %g %g) i0=(%g %g %g %g)\n", V.hash, pts[u],
                         ref[0], ref[1], ref[2], ref[3], ref[4], ref[5], ref[6], ref[7], got[20 * u], got[20 * u + 1], got[20 * u + 2], got[20 * u + 3], got[20 * u + 4], got[20 * u + 5], got[20 * u + 6], got[20 * u + 7]);
    }
    static const bool onlyBad = std::getenv("OBLIVION_GPUVS_CHECKN") != nullptr;
    if (!onlyBad || bad)
        std::fprintf(stderr, "[gpuvs-check] vs %08X: %zu vertices, error relativo max posicion %.2e, interpolantes %.2e, %d distintos%s (glError %04X, clip=%d, indices %u..%u)\n",
                     V.hash, pts.size(), maxP, maxI, bad, bad ? "  <-- DIFERENTE" : "", err, (int)clip, pts.empty() ? 0 : *std::min_element(pts.begin(), pts.end()), pts.empty() ? 0 : *std::max_element(pts.begin(), pts.end()));
}

// 29IF: parpadeo del HUD (video del usuario): durante UN fotograma un icono sale con su textura buena pero con la posicion/tamano
// de otra cosa (fondo de la brujula estirado, punos aplastados en una raya). Para cada dibujo pequeno
// (cuadrados sueltos; clave: textura, shaders y orden entre los iguales del fotograma) se guarda lo que la CPU le pasa a la GPU: vertices, constantes
// que lee el shader, ventana e indices. Si en tres fotogramas seguidos sale A, B, A, se avisa con lo que cambio: si salta, el dato
// ya llega mal desde el juego o la emulacion; si el parpadeo se ve y esto no salta, se estropea al leerlo la GPU. OBLIVION_HUDGEO=0 lo quita.
static void HudGeoCheck(const uint32_t* regs, const VsObj& V, const std::vector<uint32_t>& ps, const std::vector<uint32_t>& el, const IdxSrc* isrc,
                        uint32_t minIdx, uint32_t maxIdx, const VcbData& d)
{
    static const bool on = [] { const char* e = std::getenv("OBLIVION_HUDGEO"); return !(e && std::atoi(e) == 0); }();
    {   static const int dbgF = [] { const char* e = std::getenv("OBLIVION_HUDGEO_DBG"); return e ? std::atoi(e) : 0; }();
        if (dbgF && g_frameNo == (uint32_t)dbgF) std::fprintf(stderr, "[hudgeo-dbg] vs %08X ps %08X prof %08X idx %u..%u slots %zu tex %08X el %zu isrc %d\n", V.hash, HashV(ps), regs[0x2200], minIdx, maxIdx, V.slots.size(), regs[0x4801] & 0xFFFFF000u, el.size(), isrc ? 1 : 0); }
    // (los del HUD tienen la prueba de profundidad puesta: se reconocen por ser cuadrados sueltos: 4 vertices, hasta 12 indices)
    if (!on || maxIdx < minIdx || maxIdx - minIdx > 31 || V.slots.empty() || (isrc ? isrc->n : el.size()) > 48) return;   // 29IH: hasta 8 cuadrados
    struct Snap { uint32_t f = ~0u; uint64_t h = 0; std::vector<uint32_t> vb, cc, ci; uint64_t ih = 0; uint32_t a0 = 0, n0 = 0, decl = 0, gen = 0; bool sh = false; std::string cps; };   // 29IG: a0..sh = de donde se leyo; 29IH: cps = copias encima
    struct Hist { Snap s[3]; };
    static std::unordered_map<uint64_t, Hist> hist; static std::unordered_map<uint64_t, uint32_t> ord; static uint32_t of = ~0u, lclean = 0, lsum = 0;
    static long nLog = 0, nPat = 0, nDraw = 0;
    if (of != g_frameNo) { of = g_frameNo; ord.clear(); }
    const uint32_t tb = regs[0x4801] & 0xFFFFF000u, ph = HashV(ps);
    const uint64_t base = ((uint64_t)tb << 32) ^ ((uint64_t)V.hash * 0x9E3779B97F4A7C15ull) ^ ph;
    const uint64_t key = base + (uint64_t)(ord[base]++) * 0x100000001B3ull;
    Snap cur; cur.f = g_frameNo;
    static std::vector<uint8_t> tmp;
    for (const VSlot& sl : V.slots)
    {
        const uint32_t fc0 = regs[0x4800 + 2 * sl.k];
        const int64_t lo = (int64_t)minIdx * sl.stride + sl.lo, hi = (int64_t)maxIdx * sl.stride + sl.hi;
        if (hi <= lo || hi - lo > 256) return;
        const uint32_t a = Phys(fc0 & ~3u) + (uint32_t)lo * 4, n = (uint32_t)(hi - lo);
        if (cur.vb.empty())
        {   cur.a0 = a; cur.n0 = n; cur.decl = (regs[0x4801 + 2 * sl.k] >> 2) & 0xFFFFFF; cur.gen = LockGenOf(a, n * 4); cur.sh = GpuShadowOverlaps(a, n * 4);
#ifndef __SWITCH__
            if (cur.sh)
            {   // 29IH: las copias de bloqueo que tapan esta zona (orden de creacion): valla, donde mira y su valor, y las primeras palabras
                std::lock_guard<std::mutex> lk(g_shMu); char b[160];
                for (size_t i = 0; i < g_sh.size(); i++)
                {   const LockShadow& c = g_sh[i]; if (!(c.a < a + n * 4 && a < c.a + c.n)) continue;
                    const uint32_t dn = !c.donePtr ? g_dec640.load() : GuestIsCommitted(c.donePtr) ? __builtin_bswap32(*(const uint32_t*)(g_base + c.donePtr)) : 0;
                    uint32_t w10 = 0; if (a + 40 + 4 <= c.a + c.n && a + 40 >= c.a) std::memcpy(&w10, c.data.data() + (a + 40 - c.a), 4);
                    std::snprintf(b, sizeof b, " [#%zu %08X+%u valla %u hecho %u p10 %08X]", i, c.a, c.n, c.fence, dn, __builtin_bswap32(w10)); cur.cps += b; }
            }
#endif
        }
        const uint8_t* q = GpuSrc(a, n * 4, tmp); if (!q) return;
        const size_t o = cur.vb.size(); cur.vb.resize(o + n); std::memcpy(&cur.vb[o], q, (size_t)n * 4);
    }
    auto addC = [&](uint32_t reg, const float* v) { for (int i = 0; i < 4; i++) { uint32_t w; std::memcpy(&w, v + i, 4); cur.cc.push_back(w); cur.ci.push_back(reg); } };
    if (V.cAll) for (uint32_t r = 0; r < 64; r++) addC(r, d.c + 4 * r);
    else for (const auto& r : V.cRanges) for (int k = r.first; k < r.second; k++) addC((uint32_t)k, d.c + 4 * k);
    addC(9000, d.p0); addC(9001, d.p1);
    {   uint64_t h = 1469598103934665603ull;
        if (isrc) { h = (h ^ isrc->buf) * 1099511628211ull; h = (h ^ isrc->off) * 1099511628211ull; h = (h ^ isrc->n) * 1099511628211ull; }
        else for (uint32_t x : el) h = (h ^ x) * 1099511628211ull;
        cur.ih = h; }
    {   uint64_t h = cur.ih ^ minIdx ^ ((uint64_t)maxIdx << 20);
        for (uint32_t x : cur.vb) h = (h ^ x) * 1099511628211ull;
        for (uint32_t x : cur.cc) h = (h ^ x) * 1099511628211ull;
        cur.h = h; }
    Hist& H = hist[key];
    if (H.s[0].f == g_frameNo) return;
    H.s[2] = std::move(H.s[1]); H.s[1] = std::move(H.s[0]); H.s[0] = std::move(cur);
    nDraw++;
    const Snap &A = H.s[2], &B = H.s[1], &C = H.s[0];
    // 29IH: A, B, A exacto no pilla los que cambian poco a poco (barras de salud/fatiga al correr: en el video del usuario una barra
    // salio de lado a lado un fotograma y no salto). Ahora tambien: B lejos de A y de C mientras A y C estan cerca. Distancia por
    // palabra: si las dos son flotantes normales (o cero), la diferencia; si no (enteros pequenos, NaN...), cualquier cambio cuenta 1e6.
    // Solo cuentan las palabras que en A y en C son "posiciones normales" (cero o flotante normal de modulo < 1e5): los colores
    // empaquetados (4 bytes leidos como flotante = numeros enormes) y demas se ignoran (en el PC cada fundido saltaba).
    auto posLike = [](uint32_t w) { const uint32_t e = (w >> 23) & 0xFF; if ((w & 0x7FFFFFFFu) == 0) return true; if (e == 0 || e == 0xFF) return false; float f; std::memcpy(&f, &w, 4); return std::fabs(f) < 1e5f; };
    auto dist = [&](const Snap& X, const Snap& Y) -> double
    {
        if (X.vb.size() != Y.vb.size() || X.cc.size() != Y.cc.size() || X.vb.size() != A.vb.size() || X.cc.size() != A.cc.size() || C.vb.size() != A.vb.size() || C.cc.size() != A.cc.size()) return -1;
        double m = 0;
        auto one = [&](uint32_t x, uint32_t y, uint32_t ra, uint32_t rc)
        {
            if (x == y || !posLike(ra) || !posLike(rc)) return;
            if (!posLike(x) || !posLike(y)) { m = std::max(m, 1e6); return; }
            float fx, fy; std::memcpy(&fx, &x, 4); std::memcpy(&fy, &y, 4);
            m = std::max(m, (double)std::fabs(fx - fy));
        };
        for (size_t i = 0; i < X.vb.size(); i++) one(__builtin_bswap32(X.vb[i]), __builtin_bswap32(Y.vb[i]), __builtin_bswap32(A.vb[i]), __builtin_bswap32(C.vb[i]));   // (vertices: memoria del juego)
        // (las constantes no: en el PC los objetos 3D pequenos cambian de orden entre fotogramas y saltaban; los fallos del HUD vistos
        //  estaban en los vertices. Los cambios A, B, A exactos de constantes se siguen avisando)
        return m;
    };
    const bool seq = A.f != ~0u && B.f == A.f + 1 && C.f == B.f + 1 && B.h != A.h;
    bool spike = false; double dAB = 0, dAC = 0, dCB = 0;
    if (seq && C.h != A.h && A.ih == B.ih && B.ih == C.ih)
    {   dAB = dist(A, B); dAC = dist(A, C); dCB = dist(C, B);
        spike = dAB >= 0 && dCB >= 0 && dAC >= 0 && dAB > 8 * dAC + 16 && dCB > 8 * dAC + 16; }
    if (seq && (C.h == A.h || spike))
    {
        if (spike && nLog < 60) std::fprintf(stderr, "[hudgeo] (salto: B se aleja %.4g de A y %.4g de C; A y C distan %.4g)\n", dAB, dCB, dAC);
        nPat++;
        if (nLog++ < 60)
        {
            auto fl = [](uint32_t w, bool be) { uint32_t x = be ? __builtin_bswap32(w) : w; float f; std::memcpy(&f, &x, 4); return f; };
            std::string vd, cd;
            if (A.vb.size() != B.vb.size()) vd = "tamano distinto";
            else { int nd = 0; for (size_t i = 0; i < A.vb.size(); i++) if (A.vb[i] != B.vb[i]) { if (nd++ < 6) { char b[96]; std::snprintf(b, sizeof b, " [%zu] %g->%g", i, fl(A.vb[i], true), fl(B.vb[i], true)); vd += b; } } if (!nd) vd = "iguales"; else vd = std::to_string(nd) + " distintos:" + vd; }
            if (A.cc.size() != B.cc.size()) cd = "tamano distinto";
            else { int nd = 0; for (size_t i = 0; i < A.cc.size(); i++) if (A.cc[i] != B.cc[i]) { if (nd++ < 8) { char b[96]; std::snprintf(b, sizeof b, " c%u.%c %g->%g", A.ci[i], "xyzw"[i & 3], fl(A.cc[i], false), fl(B.cc[i], false)); cd += b; } } if (!nd) cd = "iguales"; else cd = std::to_string(nd) + " distintas:" + cd; }
            std::fprintf(stderr, "[hudgeo] UN FOTOGRAMA DISTINTO (fotograma %u): textura %08X %ux%u vs %08X ps %08X orden %u | vertices: %s | constantes: %s | indices %s\n",
                         B.f, tb, (regs[0x4802] & 0x1FFF) + 1, ((regs[0x4802] >> 13) & 0x1FFF) + 1, V.hash, ph, (unsigned)(ord[base] - 1), vd.c_str(), cd.c_str(), A.ih == B.ih ? "iguales" : "DISTINTOS");
            // 29IG: de donde salieron: direccion, tamano declarado del bufer, generacion de bloqueos de sus paginas (sube si el juego
            // bloqueo esa memoria o se retiro una copia) y si habia una copia de bloqueo vigente encima; y todos los datos
            std::fprintf(stderr, "[hudgeo]   bufer: A %08X+%u (declarado %u) bloqueos %u copia %d | B %08X+%u (declarado %u) bloqueos %u copia %d | C %08X bloqueos %u copia %d | copias vigentes %zu, avisos de fin de fotograma %u\n",
                         A.a0, A.n0, A.decl, A.gen, (int)A.sh, B.a0, B.n0, B.decl, B.gen, (int)B.sh, C.a0, C.gen, (int)C.sh, g_sh.size(), g_dec640.load());
            std::fprintf(stderr, "[hudgeo]   copias A:%s\n[hudgeo]   copias B:%s\n[hudgeo]   copias C:%s\n", A.cps.c_str(), B.cps.c_str(), C.cps.c_str());
            for (int w = 0; w < 2; w++)
            {
                const Snap& X = w ? B : A; std::string line; char b[16];
                for (size_t i = 0; i < X.vb.size() && i < 40; i++) { std::snprintf(b, sizeof b, " %08X", __builtin_bswap32(X.vb[i])); line += b; }
                std::fprintf(stderr, "[hudgeo]   %s:%s\n", w ? "B" : "A", line.c_str());
            }
        }
    }
    if (g_frameNo - lsum >= 1800) { lsum = g_frameNo; std::fprintf(stderr, "[hudgeo] %ld dibujos del HUD vigilados, %ld cambios de un solo fotograma, %zu claves\n", nDraw, nPat, hist.size()); }
    if (g_frameNo - lclean >= 600) { lclean = g_frameNo; for (auto it = hist.begin(); it != hist.end();) { if (g_frameNo - it->second.s[0].f > 300) it = hist.erase(it); else ++it; } }
}

bool DrawVS(const uint32_t* regs, const std::vector<uint32_t>& vs, const std::vector<uint32_t>& ps, const std::vector<uint32_t>& el,
            uint32_t minIdx, uint32_t maxIdx, bool clip, float halfOff = 0.0f)
{
    const IdxSrc* isrc = g_idxSrc; g_idxSrc = nullptr;
    const size_t nEl = isrc ? isrc->n : el.size();
    if (!g_ok || !g_uboV || ps.size() > 4096 || nEl < 3) { g_failWhy = "DrawVS#1"; return false; }
    VsObj& V = GetVS(vs);
    if (V.bad) { g_failWhy = "DrawVS#2"; return false; }
    {   // OBLIVION_GPUVS_SKIP=hash,hash: esos shaders de vertices se quedan en la CPU (para buscar fallos)
        static const std::string skip = [] { const char* e = std::getenv("OBLIVION_GPUVS_SKIP"); return std::string(e ? e : ""); }();
        if (!skip.empty()) { char hx[16]; std::snprintf(hx, sizeof hx, "%08X", V.hash); if (skip.find(hx) != std::string::npos) { g_failWhy = "DrawVS#3"; return false; } }
    }
    auto t0 = std::chrono::steady_clock::now();
    auto lap = [&]() { auto n = std::chrono::steady_clock::now(); double dd = std::chrono::duration<double, std::milli>(n - t0).count(); t0 = n; return dd; };
    static VcbData d;
    if (!PrepVS(regs, V, minIdx, maxIdx, clip, d)) { if (!g_failWhy || std::strncmp(g_failWhy, "PrepVS", 6)) g_failWhy = "DrawVS#4"; return false; }
    HudGeoCheck(regs, V, ps, el, isrc, minIdx, maxIdx, d);   // 29IF
    d.p1[2] = halfOff;   // desplazamiento de medio pixel (D3D9) en pixeles
    d.p1[3] = IsShadowTarget(regs) && g_shFbo ? (float)kShH : 720.0f;   // alto del destino (23AV)
    g_msGeom += lap();
    if (!PrepState(regs, ps, &V)) { g_failWhy = "DrawVS#5"; return false; }
    t0 = std::chrono::steady_clock::now();
    BindVS(d, &V);
    {
        static const bool check = std::getenv("OBLIVION_GPUVS_CHECK") != nullptr;
        if (check && !isrc) { GLint cur = 0; glGetIntegerv(0x8B8D /*GL_CURRENT_PROGRAM*/, &cur); CheckVS(regs, vs, V, el, clip); glUseProgram((GLuint)cur); }
    }
    size_t io; GLenum itype = GL_UNSIGNED_INT;
    if (isrc) { glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, isrc->buf); io = isrc->off; if (isrc->u16) itype = GL_UNSIGNED_SHORT; }
    else
    {
        io = g_rings ? g_ringIdx.Put(el.data(), el.size() * 4, 4) : SIZE_MAX;
        if (io != SIZE_MAX) glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ringIdx.Buf());
        else { glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ibo); glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(el.size() * 4), el.data(), GL_STREAM_DRAW); io = 0; }
    }
    GcClip(true);
    QBegin();
#ifndef __SWITCH__
    GpuCopyDrain();   // 29HS: en OpenGL el controlador puede leer el bufer en cuanto se pide el dibujo
#else
    if (!::dkc::Enabled()) GpuCopyDrain();
#endif
    glDrawElements(GL_TRIANGLES, (GLsizei)nEl, itype, (const void*)(uintptr_t)io);
    if (g_gpuTime) { static const bool porVs = [] { const char* e = std::getenv("OBLIVION_GPUTIME"); return e && !std::strcmp(e, "vs"); }(); QEnd(porVs ? V.hash : PsKey(ps), (uint32_t)(nEl / 3)); }   // 29HB: OBLIVION_GPUTIME=vs agrupa por shader de vertices
    if (!kGlCache) GcClip(false);   // 29CS: se deja activo; los dibujos de la CPU lo apagan
    {
        static int nerr = 0;
        GLenum e = glGetError();
        if (e && nerr++ < 10) std::fprintf(stderr, "[gl] ERROR %04X en un dibujo con vertices en la GPU (vs %08X, %zu indices, %zu dwords de vertices)\n", e, V.hash, nEl, g_vbStage.size());
    }
    g_dirty = true; g_nDrawGL++; g_nVsGpu++; g_nTris += nEl / 3;
    {
        static const int every = [] { const char* e = std::getenv("OBLIVION_FLUSHEVERY"); return e ? std::atoi(e) : (g_ringIdx.map[0] ? 0 : 48); }();
        static int since = 0;
        if (every > 0 && ++since >= every) { glFlush(); since = 0; }
    }
    g_msSubmit += lap();
    return true;
}

// Copia el rectangulo (0,0)-(w,h) del destino de dibujo a g_fb (para resolves y capturas).
void Readback(uint32_t w, uint32_t h)
{
    if (!g_ok || g_fb.empty()) return;
    auto tr0 = std::chrono::steady_clock::now();
    struct TR { std::chrono::steady_clock::time_point t; ~TR() { g_msRead += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); } } tr{tr0};
    w = std::min<uint32_t>(w, FBW); h = std::min<uint32_t>(h, FBH);
    static std::vector<float> tmp;
    tmp.resize((size_t)w * h * 4);
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, (GLsizei)w, (GLsizei)h, GL_RGBA, GL_FLOAT, tmp.data());
    for (uint32_t y = 0; y < h; y++) std::memcpy(&g_fb[4 * (size_t)y * FBW], &tmp[(size_t)y * w * 4], (size_t)w * 16);
}
}  // namespace glr
