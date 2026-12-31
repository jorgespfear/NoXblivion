// Ruta de GPU (OpenGL) del renderizador: se incluye dentro de gpu_soft.cpp (comparte Tex, Texel, Vtx...).
// Los vertices se siguen ejecutando en la CPU (con el intérprete que ya funciona); los triángulos ya recortados pasan a OpenGL,
// que rasteriza, prueba profundidad, mezcla y ejecuta el shader de píxeles. El shader de píxeles se INTERPRETA en la GPU
// (un único programa GLSL que lee el microcódigo Xenos de un búfer uniforme), con la misma lógica que el intérprete de la CPU.
// El contexto se crea sin ventana (EGL). Se activa con OBLIVION_RENDER=gl.
namespace glr
{
inline uint32_t HashV(const std::vector<uint32_t>& v) { uint32_t h = 2166136261u; for (uint32_t x : v) h = (h ^ x) * 16777619u; return h; }
// (GpuShaderHashOf: kernel_gpu.cpp, declarada en gpu_soft.cpp fuera de los espacios de nombres)
// 29IR: la misma huella, sin recorrer el shader si es uno de los cargados (la guarda IM_LOAD). OBLIVION_HUELLASH=0 la recalcula.
inline uint32_t HashSh(const std::vector<uint32_t>& v)
{
    static const bool on = [] { const char* e = std::getenv("OBLIVION_HUELLASH"); return !(e && std::atoi(e) == 0); }();
    uint32_t h; if (on && GpuShaderHashOf(&v, &h)) return h; return HashV(v);
}
// 30GK: hilo de la GPU mas ligero (mismo resultado). OBLIVION_GL30GK=0 vuelve a lo de antes.
static inline bool Gk() { return ::g_gk30; }
inline uint32_t HashPs(const std::vector<uint32_t>& v) { return Gk() ? HashSh(v) : HashV(v); }   // 30GK: para lo que se mira en cada dibujo
// 30GK: atajo de 2^B casillas delante de una tabla hash (una lectura en vez de division y saltos). Los elementos de unordered_map no se
// mueven al crecer; tras borrar o vaciar la tabla hay que llamar a Olvida.
static bool GpuLigeroVer();
long g_atajoVer = 0, g_atajoMal = 0, g_hbVer = 0, g_hbMal = 0;   // verificador de la 30GK
template <class M, int B, class H = std::hash<typename M::key_type>> struct Atajo
{
    M& m; struct E { typename M::key_type k{}; typename M::mapped_type* v = nullptr; uint32_t ep = 0; }; E e[1u << B] = {}; uint32_t ep = 1;
    typename M::mapped_type* Busca(const typename M::key_type& k)
    {
        E* s = nullptr;
        if (Gk()) { s = &e[((uint64_t)H()(k) * 0x9E3779B97F4A7C15ull) >> (64 - B)]; if (s->ep == ep && s->k == k) { if (GpuLigeroVer()) { auto v = m.find(k); g_atajoVer++; if (v == m.end() || &v->second != s->v) g_atajoMal++; } return s->v; } }
        auto it = m.find(k); if (it == m.end()) return nullptr;
        if (s) *s = {k, &it->second, ep};
        return &it->second;
    }
    void Olvida() { ep++; }
};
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
struct GlCache { GLuint prog = ~0u, tbo = ~0u; int depthTest = -1, depthMask = -1, stencilTest = -1, blend = -1, clip = -1, vsAttr = 0, cull = -1; GLenum depthFunc = 0;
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
// 30AN: caras traseras. El juego pide en casi todos los dibujos que no se pinten los triangulos que miran al otro lado
// (PA_SU_SC_MODE_CNTL 0x2205: bit 0 quita las delanteras, bit 1 las traseras, bit 2 = 1 si delantera es la de giro horario) y hasta ahora
// se pintaban todas: el doble de triangulos que recortar, preparar y sombrear. El destino guarda la fila 0 arriba en y = 0 de OpenGL (la
// imagen va del reves), asi que el giro horario de la Xbox es el antihorario de OpenGL. OBLIVION_CARAS=0 no quita ninguna; 2 = al reves
// (solo para comprobar). m = los tres bits; 0 = sin quitar (copias, rectangulos, dibujos con los vertices en la CPU).
inline void GcCull(uint32_t m)
{
    static const int mode = [] { const char* e = std::getenv("OBLIVION_CARAS"); return e ? std::atoi(e) : 1; }();
    if (mode == 0 || !(m & 3) || ::g_abCaras.load(std::memory_order_relaxed) == 1) m = 0; else if (mode == 2) m ^= 4;
    if (g_gc.cull == (int)m) return;
    if (m) { glEnable(GL_CULL_FACE); glCullFace((m & 3) == 3 ? GL_FRONT_AND_BACK : (m & 1) ? GL_FRONT : GL_BACK); glFrontFace((m & 4) ? GL_CCW : GL_CW); }
    else { glDisable(GL_CULL_FACE); glFrontFace(GL_CCW); }
    g_gc.cull = (int)m;
}
RClk::time_point g_sceneT0{};
void InitVS();
size_t g_uboOff = 0;
GLuint g_ibo = 0;
std::string g_renderer;
double g_tbDxt = 0, g_tbChk = 0, g_tbTexel = 0, g_tbUp = 0; long g_tbNew = 0, g_tbNewDxt = 0; uint64_t g_tbBytes = 0;   // 29IB: desglose del coste de las texturas nuevas
long g_nDrawGL = 0; double g_msGL = 0, g_msVert = 0, g_msTex = 0, g_msRead = 0, g_msResolve = 0, g_msGeom = 0, g_msState = 0, g_msSubmit = 0, g_msFlush = 0; long g_nTris = 0; double g_sProg = 0, g_sUbo = 0, g_sTex = 0, g_sOut = 0;
static double g_sFind = 0, g_sSwz = 0; static long g_nMapHit = 0, g_nUnitHit = 0, g_nTexUsed = 0, g_nHudLook = 0;   // 29IR (medida): buscar textura, modos/uniform; usadas; busquedas del HUD   // (los dos ultimos: detectores 29GI)
double g_pvT[6] = {}; long g_pvCB = 0;   // 29IL (medida): constantes, zona, anillo, HudGeoCheck, resto; bytes de constantes
long g_vbaDraw = 0, g_vbaOk = 0, g_vbaNo[8] = {}, g_vbaTbo = 0, g_vbPSamp = 0, g_vbPBad = 0;   // 29IL (medida): dibujos, a la zona, rechazos (rango, pequeno, memoria, cambiante, copia encima, llena, otros), cambios de textura de vertices
bool g_dirty = false;   // hay dibujos en la GPU que aun no se han leido

// ---- Texturas ------------------------------------------------------------------------------
struct TKey
{
    uint32_t base, w, h, pitch, fmt, endian, tiled;
    bool operator<(const TKey& o) const
    {
        return std::tie(base, w, h, pitch, fmt, endian, tiled) < std::tie(o.base, o.w, o.h, o.pitch, o.fmt, o.endian, o.tiled);
    }
    bool operator==(const TKey& o) const { return base == o.base && w == o.w && h == o.h && pitch == o.pitch && fmt == o.fmt && endian == o.endian && tiled == o.tiled; }
};
struct TKeyH   // 30FE: g_tex en tabla hash
{
    size_t operator()(const TKey& k) const
    {
        uint64_t h = ((uint64_t)k.base << 32 | k.w << 16 | k.h) * 0x9E3779B97F4A7C15ull;
        h = (h ^ ((uint64_t)k.pitch << 32 | k.fmt << 24 | k.endian << 20 ^ k.tiled)) * 0xC2B2AE3D27D4EB4Full;
        return (size_t)(h ^ (h >> 29));
    }
};
struct TEnt { uint64_t freeGen = 0; GLuint id = 0; uint32_t hash = 0; uint32_t addr = 0, bytes = 0; size_t mem = 0; uint32_t lastFrame = 0xFFFFFFFFu, checked = 0, stable = 0; bool mips = false; uint32_t gen = 0, part[8] = {}, fase = 0, verFot = 0;   /* 30FE: huellas parciales y generacion de la ultima entera */ uint32_t fastW = 0, fastH = 0; bool swzRed = false; };   // 29HC: swzRed = quedo con el swizzle (r,r,r,r) de DXT5A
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
        auto tw0 = RClk::now();
        GLenum r = glClientWaitSync(fences[next], GL_SYNC_FLUSH_COMMANDS_BIT, 200000000ull);
        {   // 29EH: espera por anillo (se identifica por su tabla de vallas)
            static std::map<const void*, double> w; static std::map<const void*, long> nr; static long tot = 0;
            w[fences] += std::chrono::duration<double, std::milli>(RClk::now() - tw0).count(); nr[fences]++;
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
struct IdxCacheE { uint32_t off, n, mn, mx, rawOff, rawN; uint8_t changes; bool dyn, u16; uint32_t gen, samp, frame, since, verFot; };   // 30FE: gen..since para comparar menos
// ---- 30FE: aligerar el hilo de la GPU ----
// OBLIVION_GPULIGERO=0: texturas e indices se comprueban como antes. OBLIVION_GPULIGEROVER=1: ademas hace la comprobacion entera de cada
// salto y cuenta las veces que habria dado distinto ([gpuligero], cada 600 fotogramas).
static bool GpuLigero() { static const bool on = [] { const char* e = std::getenv("OBLIVION_GPULIGERO"); return !(e && std::atoi(e) == 0); }(); return on; }
static bool GpuLigeroVer() { static const bool on = [] { const char* e = std::getenv("OBLIVION_GPULIGEROVER"); return e && std::atoi(e) != 0; }(); return on; }
struct LigCnt { long saltos = 0, tarde = 0, vistos = 0; uint32_t maxFot = 0; };
LigCnt g_ligTex, g_ligIdx, g_ligVb;   // (30GK: g_ligVb, huella de muestra de vertices)
// Nodos de tablas que se vacian cada fotograma: se reciclan en vez de pasar por malloc (solo el hilo de la GPU)
template <class T> struct PoolNodo
{
    using value_type = T;
    PoolNodo() = default;
    template <class U> PoolNodo(const PoolNodo<U>&) {}
    static void*& Libres() { static void* l = nullptr; return l; }
    T* allocate(size_t n)
    {
        if (n == 1 && sizeof(T) >= sizeof(void*)) if (void* p = Libres()) { Libres() = *(void**)p; return (T*)p; }
        return (T*)::operator new(n * sizeof(T));
    }
    void deallocate(T* p, size_t n)
    {
        if (n == 1 && sizeof(T) >= sizeof(void*)) { *(void**)p = Libres(); Libres() = p; }
        else ::operator delete(p);
    }
    template <class U> bool operator==(const PoolNodo<U>&) const { return true; }
    template <class U> bool operator!=(const PoolNodo<U>&) const { return false; }
};
template <class V> using TablaRec = std::unordered_map<uint64_t, V, std::hash<uint64_t>, std::equal_to<uint64_t>, PoolNodo<std::pair<const uint64_t, V>>>;
std::unordered_map<uint64_t, IdxCacheE> g_idxCache;
Atajo<std::unordered_map<uint64_t, IdxCacheE>, 12> g_aIdx{g_idxCache};   // 30GK
GLuint g_idxArena = 0; uint8_t* g_idxMap = nullptr; size_t g_idxCap = 0, g_idxOff = 0;
std::vector<uint8_t> g_idxRaw; size_t g_idxRawOff = 0;
long g_idxHit = 0, g_idxMiss = 0, g_idxReset = 0, g_idxDynN = 0, g_idxFull = 0;
struct IdxSrc { GLuint buf; size_t off; size_t n; bool u16; };
const IdxSrc* g_idxSrc = nullptr;   // si no es nulo, DrawVS dibuja con estos indices en vez de copiar el vector
uint64_t g_terClave = 0; const uint8_t* g_terRaw = nullptr;   // 30GV: clave y bytes originales de esos indices (terreno_gl.h)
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
    g_idxCache.clear(); g_aIdx.Olvida(); g_idxOff = 0; g_idxRawOff = 0; g_idxReset++;
}
double g_sHash = 0, g_sLoad = 0; long g_nHash = 0;
std::unordered_map<TKey, TEnt, TKeyH> g_tex;   // 30FE: las referencias a TEnt siguen valiendo al insertar
Atajo<std::unordered_map<TKey, TEnt, TKeyH>, 11, TKeyH> g_aTex{g_tex};   // 30GK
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
    std::sort(v.begin(), v.end()); /* 30FE: por (fotograma, clave): la tabla hash no tiene orden */
    const size_t m0 = g_texMem; int n = 0;
    for (auto& x : v)
    {
        if (g_texMem <= goal) break;
        auto it = g_tex.find(x.second); if (it == g_tex.end()) continue;
        if (it->second.id) glDeleteTextures(1, &it->second.id);
        g_texMem -= std::min(g_texMem, it->second.mem); g_tex.erase(it); g_aTex.Olvida(); n++;
    }
    if (n) { g_texGen++; static int nl = 0; if (nl++ < 60) std::fprintf(stderr, "[gl] texturas soltadas: %d (%zu -> %zu MB, tope %zu%s), quedan %zu\n", n, m0 >> 20, g_texMem >> 20, kMax >> 20, low ? ", poca memoria" : "", g_tex.size()); }
} void TexEvictNow(size_t want, uint32_t age) /* 29GN: poca memoria a mitad de fotograma (carga de una zona): suelta "want" bytes de las no usadas en los ultimos "age" fotogramas (la llaman dkgl y dk_core) */ { std::vector<std::pair<uint32_t, TKey>> v; for (auto& e : g_tex) if (e.second.lastFrame != 0xFFFFFFFFu && e.second.lastFrame + age < g_frameNo) v.push_back({e.second.lastFrame, e.first}); std::sort(v.begin(), v.end()); /* 30FE: por (fotograma, clave): la tabla hash no tiene orden */ const size_t m0 = g_texMem; size_t n = 0; for (auto& x : v) { if (m0 - g_texMem >= want) break; auto it = g_tex.find(x.second); if (it == g_tex.end()) continue; if (it->second.id) glDeleteTextures(1, &it->second.id); g_texMem -= std::min(g_texMem, it->second.mem); g_tex.erase(it); g_aTex.Olvida(); n++; } if (n) g_texGen++; std::fprintf(stderr, "[gl] texturas soltadas a mitad de fotograma %u: %zu (%zu -> %zu MB), quedan %zu\n", g_frameNo, n, m0 >> 20, g_texMem >> 20, g_tex.size()); } static const bool kTexEvictHook = (::g_lowMemEvict = TexEvictNow, true);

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
    uint32_t pag = ~0u; bool hay = false;   // 30CB: una consulta por pagina y no por palabra (mismo resultado)
    for (uint32_t i = 0; i < n; i += step)
    {
        const uint32_t a = addr + 4 * i; if ((a >> 12) != pag) { pag = a >> 12; hay = GuestIsCommitted(a); }
        if (!hay) { h = (h ^ 0x9E3779B9u) * 16777619u; continue; }
        h = (h ^ *(uint32_t*)(g_base + a)) * 16777619u;
    }
    for (uint32_t i = 0; i < 64 && i < n; i++) if (GuestIsCommitted(addr + 4 * i)) h = (h ^ *(uint32_t*)(g_base + addr + 4 * i)) * 16777619u;
    return h;
}

// 30FE: SparseHash (mismo resultado) y ademas 8 huellas parciales (muestra k -> huella k % 8)
static uint32_t SparseHashP(uint32_t addr, uint32_t bytes, uint32_t (&part)[8])
{
    uint32_t n = bytes / 4, h = 2166136261u;
    uint32_t step = n > 1024 ? n / 1024 : 1;
    uint32_t pag = ~0u; bool hay = false;
    for (int f = 0; f < 8; f++) part[f] = 2166136261u;
    for (uint32_t i = 0, k = 0; i < n; i += step, k++)
    {
        const uint32_t a = addr + 4 * i; if ((a >> 12) != pag) { pag = a >> 12; hay = GuestIsCommitted(a); }
        const uint32_t w = hay ? *(uint32_t*)(g_base + a) : 0x9E3779B9u;
        h = (h ^ w) * 16777619u; part[k & 7] = (part[k & 7] ^ w) * 16777619u;
    }
    for (uint32_t i = 0; i < 64 && i < n; i++) if (GuestIsCommitted(addr + 4 * i)) { const uint32_t w = *(uint32_t*)(g_base + addr + 4 * i); h = (h ^ w) * 16777619u; part[i & 7] = (part[i & 7] ^ w) * 16777619u; }
    return h;
}
static uint32_t SparseHashFase(uint32_t addr, uint32_t bytes, uint32_t f)   // = part[f] de SparseHashP
{
    uint32_t n = bytes / 4, h = 2166136261u;
    uint32_t step = n > 1024 ? n / 1024 : 1;
    uint32_t pag = ~0u; bool hay = false;
    for (uint32_t i = f * step; i < n; i += 8 * step)
    {
        const uint32_t a = addr + 4 * i; if ((a >> 12) != pag) { pag = a >> 12; hay = GuestIsCommitted(a); }
        h = (h ^ (hay ? *(uint32_t*)(g_base + a) : 0x9E3779B9u)) * 16777619u;
    }
    for (uint32_t i = f; i < 64 && i < n; i += 8) if (GuestIsCommitted(addr + 4 * i)) h = (h ^ *(uint32_t*)(g_base + addr + 4 * i)) * 16777619u;
    return h;
}

// 30HE: interruptor comun y memoria liberada por el juego
static bool He30() { static const bool on = [] { const char* e = std::getenv("OBLIVION_30HE"); return !(e && std::atoi(e) == 0); }(); return on; }
// ¿ha liberado el juego algo de esta memoria desde la ultima vez? gen avanza si no, para no repasar las mismas liberaciones
static bool Liberada(uint32_t addr, uint32_t bytes, uint64_t& gen)
{
    const uint64_t g = PhysFreeGen(); if (g == gen) return false;
    if (PhysFreedSince(addr & 0x1FFFFFFFu, bytes, gen)) return true;
    gen = g; return false;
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
        if (e.addr < addr + bytes && addr < e.addr + e.bytes) { glDeleteTextures(1, &it->second.id); g_texMem -= e.mem; it = g_tex.erase(it); g_aTex.Olvida(); g_texGen++; }
        else ++it;
    }
}

bool Is16(uint32_t fmt) { return fmt == 26 || fmt == 29 || fmt == 32; }

struct TdTex { uint32_t w, h, fmt; long subs; double ms, dxt, chk, px, up; };   // 30GS
std::vector<TdTex> g_tdTex;
long g_nVideoTex = 0;   // diagnostico 22AO: usos de planos de video (formato 2, 1280x720) como textura
GLuint GetTexture(const Tex& t)
{
    if (t.format == 2 && t.w == 1280) g_nVideoTex++;
    TKey k{t.base, t.w, t.h, t.pitchTexels, t.format, t.endian, (t.tiled ? 1u : 0u) | (t.packX << 8) | (t.packY << 16)};
    uint32_t addr = Phys(t.base), bytes = TexBytes(t);
    TEnt* pte = g_aTex.Busca(k); TEnt& e = pte ? *pte : g_tex[k];   // 30GK
    g_lastMips = e.mips;
    if (e.id && e.lastFrame == g_frameNo) return e.id;   // el contenido se comprueba una vez por fotograma
    e.lastFrame = g_frameNo;
    // las texturas que no han cambiado en 30 comprobaciones seguidas se vuelven a comprobar solo cada 4 fotogramas
    if (e.id && e.stable >= 30 && g_frameNo - e.checked < 4 && !(t.format == 2 && !t.tiled)) return e.id;   // (los planos de video se miran siempre)
    auto th0 = RClk::now();
    // 23AS: las texturas de video (8 bits, lineales: los planos Y/Cb/Cr de Bink) cambian en cada fotograma y a veces solo en una
    // zona pequena; el hash disperso (1024 muestras) no la veia y el plano se quedaba viejo (la B roja de Bethesda salia verde
    // oliva porque el plano Cr no se actualizaba). Para esas, hash de toda la memoria (~1 MB por fotograma en total).
    static const bool fullAll = std::getenv("OBLIVION_FULLHASH") != nullptr;   // diagnostico: hash completo para todas
    const bool entera = fullAll || (t.format == 2 && !t.tiled), lig = GpuLigero() && !entera && t.h > 1;   /* las de una fila (rampas) cambian a menudo: como antes */
    // 30FE: textura estable y sin bloqueos desde la ultima comprobacion entera: solo 1/8 de las muestras, rotando
    if (lig && e.id && e.stable >= 30 && LockGenOf(addr, bytes) == e.gen && !(He30() && Liberada(addr, bytes, e.freeGen)) && SparseHashFase(addr, bytes, e.fase) == e.part[e.fase])   /* 30HE: + memoria liberada */
    {
        e.fase = (e.fase + 1) & 7; e.checked = g_frameNo; e.stable++; g_ligTex.saltos++;
        if (GpuLigeroVer() && !e.verFot && SparseHash(addr, bytes) != e.hash)
        {
            e.verFot = g_frameNo; if (g_ligTex.tarde++ < 40) std::fprintf(stderr, "[gpuligero] tex tarde: %08X %ux%u fmt %u (%u bytes), fotograma %u\n", t.base, (unsigned)t.w, (unsigned)t.h, t.format, bytes, g_frameNo);
        }
        g_sHash += std::chrono::duration<double, std::milli>(RClk::now() - th0).count(); g_nHash++;
        return e.id;
    }
    uint32_t hsh;
    if (lig) { e.gen = LockGenOf(addr, bytes); if (He30()) e.freeGen = PhysFreeGen(); hsh = SparseHashP(addr, bytes, e.part); }
    else hsh = entera ? FullHash(addr, bytes) : SparseHash(addr, bytes);
    g_sHash += std::chrono::duration<double, std::milli>(RClk::now() - th0).count(); g_nHash++;
    e.checked = g_frameNo;
    if (e.id && e.hash == hsh) { e.stable++; return e.id; }
    if (e.verFot) { const uint32_t d = g_frameNo - e.verFot; g_ligTex.vistos++; g_ligTex.maxFot = std::max(g_ligTex.maxFot, d); std::fprintf(stderr, "[gpuligero] tex vista: %08X a los %u fotogramas\n", t.base, d); e.verFot = 0; }
    e.stable = 0;
    auto tt0 = RClk::now();
    struct TT   // 30GS: ademas, lo que ha costado esta textura
    {
        RClk::time_point t; const Tex& x; double dxt, chk, px, up; long subs;
        ~TT()
        {
            const double ms = std::chrono::duration<double, std::milli>(RClk::now() - t).count(); g_msTex += ms;
            if (td::On()) { td::dentro = false; g_tdTex.push_back({x.w, x.h, x.format, td::subidas - subs, ms, g_tbDxt - dxt, g_tbChk - chk, g_tbTexel - px, g_tbUp - up}); }
        }
    } tt{tt0, t, g_tbDxt, g_tbChk, g_tbTexel, g_tbUp, td::subidas};
    td::dentro = td::On();
    if (!e.id) glGenTextures(1, &e.id);
    uint32_t w = t.w, h = t.h;
    g_tbNew++;
    using TbClk = RClk; auto tbMs = [](TbClk::time_point a) { return std::chrono::duration<double, std::milli>(TbClk::now() - a).count(); };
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
                    const double err = skipChk || (std::max(w, h) >> L) < 8 ? 0.0 : MipCheckNuevo(t, lv.back(), pw, ph, b, a_, b_);
                    td::niveles++; td::comprobados += !(skipChk || (std::max(w, h) >> L) < 8);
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
            g_tbUp += tbMs(tu); g_tbBytes += mem; td::subidas += (long)lv.size();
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
    g_tbUp += tbMs(tbu); g_tbBytes += px.size(); td::subidas++;
    g_texMem -= e.mem; e.mem = px.size() * (e.mips ? 4 : 3) / 3; g_texMem += e.mem;
    e.hash = hsh; e.addr = addr; e.bytes = bytes;
    return e.id;
}


void QBegin(); void QEnd(uint32_t key, uint32_t tris);
// ---- Destinos de resolve que viven en la GPU ----------------------------------------------------
struct RT { GLuint tex = 0; uint32_t w = 0, h = 0, fmt = 0, info = 0, hash = 0, bytes = 0, lastFrame = 0xFFFFFFFFu, resFrame = 0xFFFFFFFFu; bool used = false, everUsed = false; bool s16 = false, f32 = false, memDirty = false, r11 = false; float k = 1.0f; uint32_t ver = 0, cver = 0xFFFFFFFFu, cw = 0, ch = 0; GLuint crop = 0; uint64_t freeGen = 0; uint32_t presN = 0, presF = 0; bool falta = false; int8_t fase = -1; uint8_t giro = 0; bool tardia = false; uint32_t hashEnt = 0; uint64_t visGen = 0; };   // 30BT: veces presentada, fotograma de la ultima, sin contenido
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
static void RtTexImage(bool s16, bool f32, uint32_t w, uint32_t h, bool r11 = false)
{
    if (r11) { glTexImage2D(GL_TEXTURE_2D, 0, 0x8C3A /*GL_R11F_G11F_B10F*/, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_FLOAT, nullptr); return; }   // 30CN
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
// 30AW: resolucion de salida (OBLIVION_SALIDA = 720 | 1080 | auto). El juego dibuja siempre a 1024x600 (asi es en la Xbox 360, que lo
// estira a 1280x720). A 1080 el destino principal y las copias (resolve) de las superficies anchas son 1,875 x 1,8 veces mas grandes:
// los 1024x600 pasan a ser 1920x1080 exactos, uno a uno con la pantalla (con una escala igual en los dos ejes no salen enteros y las
// pasadas de pantalla completa dejarian una costura). Las superficies estrechas (cadena del brillo, miniaturas de las partidas) siguen a
// su tamano. g_outK: 1 o 1,8 (vertical); g_segK: la escala del tramo de dibujos actual.
float g_outK = 1.0f, g_segK = 1.0f; uint32_t g_segPitch = 0;
constexpr float kK1080 = 1.8f;
inline float KX(float k) { return k > 1.0f ? 1.875f : 1.0f; }
inline float KY(float k) { return k; }
inline int DimW(int v, float k, float s = 1.0f) { return (int)std::ceil(v * KX(k) * s - 0.001f); }
inline int DimH(int v, float k, float s = 1.0f) { return (int)std::ceil(v * KY(k) * s - 0.001f); }
static float OutWant()
{
    static const int m = [] { const char* e = std::getenv("OBLIVION_SALIDA"); return !e ? 0 : !std::strcmp(e, "1080") ? 1 : !std::strcmp(e, "auto") ? 2 : !std::strcmp(e, "prueba") ? 3 : 0; }();
#ifdef __SWITCH__
    if (m == 2) return ::dkc::Docked() ? kK1080 : 1.0f;
#endif
    if (m == 3) return (g_frameNo / 300) & 1 ? kK1080 : 1.0f;   // (prueba) cambia cada 300 fotogramas, como poner y quitar la base
    return m == 1 ? kK1080 : 1.0f;
}
GLuint g_rtFbo = 0, g_rtFbo2 = 0;
void FreeRT(RT& r) { if (r.tex) glDeleteTextures(1, &r.tex); if (r.crop) glDeleteTextures(1, &r.crop); r.tex = 0; r.crop = 0; g_texGen++; }

// 30BT: menos trabajo fijo por fotograma en la GPU, con la misma imagen. OBLIVION_MENOSCOPIAS = suma de: 1 = los rectangulos de color y
// profundidad fijos del juego son borrados de verdad; 2 = no se borra el color si el dibujo siguiente lo tapa entero; 4 = sin el borrado de
// profundidad nuestro de cada fotograma si el juego ya borra la suya (en la Xbox no existe); 8 = la imagen final va del destino de dibujo a
// la pantalla sin pasar por la copia intermedia (nadie mas la lee); 16 = los mapas de sombras se intercambian en vez de copiarse.
// Por defecto todo (31); 0 = como antes.
static const int kMenos = [] { const char* e = std::getenv("OBLIVION_MENOSCOPIAS"); return e ? std::atoi(e) : 31; }();
static int g_scR[4] = {};   // recorte del dibujo actual
static long g_mnN[8] = {};   // borrados directos, colores ahorrados, colores aplazados que hubo que borrar, fin de fotograma, imagen final, sombras, sombras devueltas, imagen final leida tarde
static bool g_juegoBorra = false;   // el juego borro su profundidad a pantalla completa en este fotograma
static struct { bool on = false, shown = false; uint32_t dst = 0; int w = 0, h = 0; } g_pp;   // copia de la imagen final pendiente
static struct { bool on = false; int x = 0, y = 0, w = 0, h = 0; uint32_t cm = 0; float c[4] = {}; float gx = 0, gy = 0; } g_pc;   // borrado de color pendiente
static uint32_t g_shSwap = 0, g_shPitch = 0; static bool g_esBorrado = false;   // copia que se llevo la textura del destino de sombras; el dibujo actual es un borrado
static void PpHaz(bool seVaAPisar = false)
{   // hace ahora la copia pendiente (alguien la va a leer, o se va a dibujar encima sin haberla mostrado)
    if (!g_pp.on) return;
    g_pp.on = false;
    auto it = g_rt.find(g_pp.dst); if (it == g_rt.end() || !it->second.tex) return;
    if (seVaAPisar && g_pp.shown) { it->second.falta = true; return; }   // ya esta en la pantalla y nadie mas la lee
    if (!g_rtFbo) glGenFramebuffers(1, &g_rtFbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, g_fbo); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_rtFbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, it->second.tex, 0);
    ScissorOff();
    glBlitFramebuffer(0, 0, g_pp.w, g_pp.h, 0, 0, g_pp.w, g_pp.h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo); it->second.falta = false;
}
static void PpLeer(RT& r)
{   // alguien lee la copia de la imagen final por otro camino: se hace ya y deja de aplazarse
    if (g_pp.on) { auto it = g_rt.find(g_pp.dst); if (it != g_rt.end() && &it->second == &r) PpHaz(); }
    if (r.falta) { r.falta = false; if (g_mnN[7]++ < 10) std::fprintf(stderr, "[menos] AVISO: se lee la imagen final de un fotograma que ya no se copio (fotograma %u)\n", g_frameNo); }
}
static void PcHaz()
{   // borra ahora el color pendiente
    if (!g_pc.on) return;
    g_pc.on = false; g_mnN[2]++;
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    if (!g_scissorOn) { glEnable(GL_SCISSOR_TEST); g_scissorOn = true; }
    glScissor(g_pc.x, g_pc.y, g_pc.w, g_pc.h); GcColorMask(g_pc.cm);
    glClearColor(g_pc.c[0], g_pc.c[1], g_pc.c[2], g_pc.c[3]); glClear(GL_COLOR_BUFFER_BIT);
}
// 30AW: copia de r a su tamano del juego (para leerla desde la CPU). Sin ampliar, la propia textura.
GLuint NativeTex(RT& r)
{
    PpLeer(r);
    if (r.k == 1.0f) return r.tex;
    static std::map<uint64_t, GLuint> tmps; static GLuint fr = 0, fd = 0;
    GLuint& t = tmps[((uint64_t)r.w << 32) | ((uint64_t)r.h << 2) | (r.s16 ? 2u : 0u) | (r.f32 ? 1u : 0u)];
    if (!t) { glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); RtTexImage(r.s16, r.f32, r.w, r.h); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST); }
    if (!fr) { glGenFramebuffers(1, &fr); glGenFramebuffers(1, &fd); }
    ScissorOff();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fr); glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r.tex, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fd); glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
    glBlitFramebuffer(0, 0, DimW((int)r.w, r.k), DimH((int)r.h, r.k), 0, 0, (GLint)r.w, (GLint)r.h, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    return t;
}
// ---- 30HE: huella de los destinos de resolve --------------------------------------------------------------------------------
// Comprobar si la CPU ha escrito encima de un resolve costaba ~1 ms del hilo de la GPU en el rio: ~1.000 palabras sueltas al copiar (casi
// todas fallo de cache). En los destinos grandes que se copian una y otra vez (la copia anterior fue hace 1-2 fotogramas) se guarda 1/8 de las
// muestras, una fase distinta en cada copia; los demas, la huella entera, como antes. Un destino con fase que se lee en un fotograma posterior:
// si el juego ha liberado esa memoria desde la copia (PhysFreedSince, lo mismo que usa FlushRT) ya no es suya: se da por escrita. Si no, se
// compara la fase y, una sola vez, se toma la huella entera para las lecturas siguientes (el repaso a los 10 fotogramas llegaba tarde: 2 casos).
// Queda una ventana: que el juego escriba en el SIN liberarlo, entre la copia y esa primera lectura, solo en palabras de otras fases.
// Va con OBLIVION_GPULIGERO; OBLIVION_RTFASE=0 u OBLIVION_30HE=0: como antes. OBLIVION_GPULIGEROVER=1: ademas la entera tomada en la copia,
// y cuenta las veces que habria cambiado y aqui no ("tarde", tiene que ser 0) y las que se tira sin que hubiera cambiado ("de mas").
static bool RtFase()
{
    static const bool on = [] { const char* a = std::getenv("OBLIVION_RTFASE"); return !(a && std::atoi(a) == 0) && He30(); }();
    return on && GpuLigero();
}
constexpr uint32_t kRtFaseMin = 8192;   // palabras; los destinos pequenos se miran enteros (son baratos)
constexpr uint32_t kRtSeguido = 2;      // fotogramas
static long g_rtfMiradas = 0, g_rtfCambios = 0, g_rtfTarde = 0, g_rtfCopias = 0, g_rtfEnteras = 0, g_rtfLib = 0, g_rtfDeMas = 0;
static void RtHuella(uint32_t addr, RT& r, bool seguido)
{
    r.tardia = false;
    if (seguido && RtFase() && r.bytes / 4 >= kRtFaseMin)
    {
        r.giro = (r.giro + 1) & 7; r.fase = (int8_t)r.giro; r.hash = SparseHashFase(addr, r.bytes, r.giro); r.visGen = r.freeGen; g_rtfCopias++;
        if (GpuLigeroVer()) r.hashEnt = SparseHash(addr, r.bytes);
    }
    else { r.fase = -1; r.hash = SparseHash(addr, r.bytes); g_rtfEnteras += r.bytes / 4 >= kRtFaseMin; }
}
static bool RtCambio(uint32_t addr, RT& r)
{
    const bool deFase = r.fase >= 0 || r.tardia;
    bool c;
    if (r.fase < 0) c = SparseHash(addr, r.bytes) != r.hash;
    else
    {
        const bool lib = Liberada(addr, r.bytes, r.visGen); g_rtfLib += lib;
        c = lib || SparseHashFase(addr, r.bytes, (uint32_t)r.fase) != r.hash;
        if (!c) { r.fase = -1; r.hash = SparseHash(addr, r.bytes); r.tardia = true; }
    }
    if (deFase && GpuLigeroVer())
    {
        const bool e = SparseHash(addr, r.bytes) != r.hashEnt; g_rtfMiradas++; g_rtfCambios += e; g_rtfDeMas += c && !e;
        if (e && !c && g_rtfTarde++ < 40) std::fprintf(stderr, "[rtfase] TARDE: %08X %ux%u formato %u (%u bytes), copiado en el fotograma %u, mirado en el %u\n", addr, r.w, r.h, r.fmt, r.bytes, r.resFrame, g_frameNo);
        if (c && !e && g_rtfDeMas <= 20) std::fprintf(stderr, "[rtfase] de mas: %08X %ux%u formato %u, copiado en el fotograma %u, mirado en el %u\n", addr, r.w, r.h, r.fmt, r.resFrame, g_frameNo);
    }
    return c;
}
void FlushRT(uint32_t addr, RT& r)
{
    if (!r.memDirty) return;
    // 23BI: si el juego libero (y quiza reutilizo) esa memoria fisica despues de este resolve, NO se vuelca: pisaria datos
    // nuevos del juego (cierre en el gestor de memoria del juego con un valor 0x7F7F...).
    if (PhysFreedSince(addr & 0x1FFFFFFFu, r.bytes, r.freeGen)) { r.memDirty = false; static int n = 0; if (n++ < 10) std::fprintf(stderr, "[gl] resolve en %08X descartado: memoria liberada por el juego\n", addr); return; }
    auto tf0 = RClk::now();
    struct TF { RClk::time_point t; ~TF() { g_msFlush += std::chrono::duration<double, std::milli>(RClk::now() - t).count(); } } tf{tf0};
    std::vector<float> tmp((size_t)r.w * r.h * 4);
    const GLuint nt = NativeTex(r);
    glBindTexture(GL_TEXTURE_2D, nt);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, tmp.data());
    ResolveWriteMem(addr, r.w, r.h, r.fmt, r.info, tmp.data(), r.w);
    r.memDirty = false;
    RtHuella(addr, r, false);   // la memoria cambio: el hash de referencia tambien (entero, como antes)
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
// 30BT (medida): OBLIVION_RECTLOG=1: cada 600 fotogramas, todas las copias y los dibujos con los vertices en la CPU de ese fotograma
static const bool kRectLog = std::getenv("OBLIVION_RECTLOG") != nullptr;
static bool RectLogAhora() { return kRectLog && g_frameNo > 1200 && g_frameNo % 600 == 0; }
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
#ifdef __SWITCH__
#define DMTAG(v, p) do { if (::dkc::g_dmOn) { ::dkc::g_dmVs = (v); ::dkc::g_dmPs = (p); } } while (0)   // 30AM
#else
#define DMTAG(v, p) do {} while (0)
#endif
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
// 30CF: las mismas dos pasadas con menos trabajo. Ampliacion: Catmull-Rom de 5 lecturas (sin las cuatro esquinas, que pesan menos del 2 % cada
// una, y repartiendo su peso entre las demas) en vez de 9. Nitidez: la misma cuenta, leyendo los vecinos con el muestreador (sujeto al borde) en vez
// de calcular y sujetar las coordenadas a mano. OBLIVION_FSRLIGERO=0 vuelve a las de antes.
const char* kFsrUpL = R"(#version 330 core
layout(std140) uniform CODE { vec4 uF[4]; };
uniform sampler2D uT0;
out vec4 oC;
layout(location = 0) in vec2 vUV;
void main() {
  vec2 s = vUV * uF[0].xy; vec2 t1 = floor(s - 0.5) + 0.5; vec2 f = s - t1;
  vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)); vec2 w3 = f * f * (-0.5 + 0.5 * f); vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f)); vec2 w12 = 1.0 - w0 - w3;
  vec2 hi = uF[0].xy - 0.5; vec2 k = uF[0].zw;
  vec2 c = clamp(t1 + w2 / w12, vec2(0.5), hi) * k; vec2 a = max(t1 - 1.0, vec2(0.5)) * k; vec2 b = min(t1 + 2.0, hi) * k;
  float m = w12.x * w12.y, l = w0.x * w12.y, r = w3.x * w12.y, u = w12.x * w0.y, d = w12.x * w3.y;
  vec4 o = textureLod(uT0, c, 0.0) * m + textureLod(uT0, vec2(a.x, c.y), 0.0) * l + textureLod(uT0, vec2(b.x, c.y), 0.0) * r
         + textureLod(uT0, vec2(c.x, a.y), 0.0) * u + textureLod(uT0, vec2(c.x, b.y), 0.0) * d;
  oC = max(o / (m + l + r + u + d), vec4(0.0));
}
)";
const char* kFsrRcasL = R"(#version 330 core
layout(std140) uniform CODE { vec4 uF[4]; };
uniform sampler2D uT0;
out vec4 oC;
layout(location = 0) in vec2 vUV;
void main() {
  vec4 e4 = textureLod(uT0, vUV, 0.0); vec3 e = e4.rgb;
  vec3 b = textureLodOffset(uT0, vUV, 0.0, ivec2(0, -1)).rgb;
  vec3 d = textureLodOffset(uT0, vUV, 0.0, ivec2(-1, 0)).rgb;
  vec3 f = textureLodOffset(uT0, vUV, 0.0, ivec2(1, 0)).rgb;
  vec3 h = textureLodOffset(uT0, vUV, 0.0, ivec2(0, 1)).rgb;
  vec3 mn4 = min(min(b, d), min(f, h)), mx4 = max(max(b, d), max(f, h));
  vec3 peak = max(vec3(1.0), mx4);
  vec3 hitMin = mn4 / (4.0 * mx4 + 1e-5);
  vec3 hitMax = (peak - mx4) / (4.0 * mn4 - 4.0 * peak - 1e-5);
  vec3 lobeRGB = max(-hitMin, hitMax);
  float lobe = max(-0.1875, min(max(lobeRGB.r, max(lobeRGB.g, lobeRGB.b)), 0.0)) * uF[2].x;
  oC = vec4((lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0), e4.a);
}
)";
// 30CL: todo en una pasada: las cinco lecturas de la ampliacion sirven tambien de vecinos para la nitidez (la misma cuenta de RCAS, con los vecinos a
// un pixel de la imagen de entrada en vez de uno de la ampliada; por eso la fuerza es menor, uF[2].y). Se ahorran leer y escribir otra vez la imagen
// entera. Comparada en la CPU con fotos reales (work/fsr1/cmp.cpp): igual de parecida a la original que las dos pasadas.
const char* kFsrUna = R"(#version 330 core
layout(std140) uniform CODE { vec4 uF[4]; };
uniform sampler2D uT0;
out vec4 oC;
layout(location = 0) in vec2 vUV;
void main() {
  vec2 s = vUV * uF[0].xy; vec2 t1 = floor(s - 0.5) + 0.5; vec2 f = s - t1;
  vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)); vec2 w3 = f * f * (-0.5 + 0.5 * f); vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f)); vec2 w12 = 1.0 - w0 - w3;
  vec2 hi = uF[0].xy - 0.5; vec2 k = uF[0].zw;
  vec2 c = clamp(t1 + w2 / w12, vec2(0.5), hi) * k; vec2 a = max(t1 - 1.0, vec2(0.5)) * k; vec2 b = min(t1 + 2.0, hi) * k;
  float m = w12.x * w12.y, l = w0.x * w12.y, r = w3.x * w12.y, u = w12.x * w0.y, d = w12.x * w3.y;
  vec4 L = textureLod(uT0, vec2(a.x, c.y), 0.0), R = textureLod(uT0, vec2(b.x, c.y), 0.0), U = textureLod(uT0, vec2(c.x, a.y), 0.0), D = textureLod(uT0, vec2(c.x, b.y), 0.0);
  // (se usan los cuatro valores de cada lectura a proposito: con solo .rgb el compilador de la Switch estropeaba el azul)
  vec4 e = max((textureLod(uT0, c, 0.0) * m + L * l + R * r + U * u + D * d) / (m + l + r + u + d), vec4(0.0));
#ifdef VERDE
  float mn = min(min(L.g, R.g), min(U.g, D.g)), mx = max(max(L.g, R.g), max(U.g, D.g)), pk = max(1.0, mx);
  float lobe = max(-0.1875, min(max(-mn / (4.0 * mx + 1e-5), (pk - mx) / (4.0 * mn - 4.0 * pk - 1e-5)), 0.0)) * uF[2].y * 0.8;
  oC = max((lobe * (L + R + U + D) + e) / (4.0 * lobe + 1.0), vec4(0.0));
#else
  vec3 mn4 = min(min(L, R), min(U, D)).rgb, mx4 = max(max(L, R), max(U, D)).rgb;
  vec3 peak = max(vec3(1.0), mx4);
  vec3 hitMin = mn4 / (4.0 * mx4 + 1e-5);
  vec3 hitMax = (peak - mx4) / (4.0 * mn4 - 4.0 * peak - 1e-5);
  vec3 lobeRGB = max(-hitMin, hitMax);
  float lobe = max(-0.1875, min(max(lobeRGB.r, max(lobeRGB.g, lobeRGB.b)), 0.0)) * uF[2].y;
  oC = max((lobe * (L + R + U + D) + e) / (4.0 * lobe + 1.0), vec4(0.0));
#endif
}
)";
// 30CQ: la misma ampliacion en una pasada (nitidez por el verde) con ~107 instrucciones en vez de ~158 (limitada por calculo: 2 millones
// de pixeles a 1080p). Mismas cuentas reordenadas: posicion con gl_FragCoord (sin interpolar vUV), pesos de Catmull-Rom con q = f(1-f)
// (w12 = 1 + q/2, w0 = -q(1-f)/2, w3 = -qf/2), sin sujetar por la izquierda/abajo (lo hace el muestreador: lecturas en centros de texel),
// suma de pesos por w12x + w12y - w12x w12y, la nitidez metida en los pesos de las cuatro lecturas y una sola division. Sin alfa: solo si el
// destino es 11-11-10. Quitado el max(e, 0) intermedio: con lobe <= 0 y 4 lobe + 1 > 0 el resultado tras el max final es el mismo.
// uF[0] = (anchoE, altoE, 1/anchoT, 1/altoT), uF[1].zw = entrada/salida, uF[2].z = fuerza, uF[3] = (k/2, (E - 1/2) k), uF[4].xy = 2k.
const char* kFsrLig = R"(#version 330 core
layout(std140) uniform CODE { vec4 uF[5]; };
uniform sampler2D uT0;
out vec4 oC;
void main() {
  vec2 s = gl_FragCoord.xy * uF[1].zw - 0.5; vec2 fl = floor(s); vec2 f = s - fl; vec2 t = fl * uF[0].zw + uF[3].xy;
  vec2 q = f - f * f; vec2 w12 = q * 0.5 + 1.0, w0 = q * (1.0 - f), w3 = q * f, w2 = f * (q * 1.5 + (f * 0.5 + 0.5));
  vec2 c = min(t + (w2 / w12) * uF[0].zw, uF[3].zw), a = t - uF[0].zw, b = min(t + uF[4].xy, uF[3].zw);
  float m = w12.x * w12.y, sum = w12.x + w12.y - m; vec2 h = w12 * -0.5;
  float l = w0.x * h.y, r = w3.x * h.y, u = w0.y * h.x, d = w3.y * h.x;
  vec3 L = textureLod(uT0, vec2(a.x, c.y), 0.0).rgb, R = textureLod(uT0, vec2(b.x, c.y), 0.0).rgb, U = textureLod(uT0, vec2(c.x, a.y), 0.0).rgb, D = textureLod(uT0, vec2(c.x, b.y), 0.0).rgb;
  float mn = min(min(L.g, R.g), min(U.g, D.g)), mx = max(max(L.g, R.g), max(U.g, D.g)), pk = max(1.0, mx);
  float ls = clamp(max(-mn / (4.0 * mx + 1e-5), (pk - mx) / (4.0 * (mn - pk) - 1e-5)), -0.1875, 0.0) * uF[2].z * sum;
  vec3 o = textureLod(uT0, c, 0.0).rgb * m + L * (l + ls) + R * (r + ls) + U * (u + ls) + D * (d + ls);
  oC = vec4(max(o / (ls * 4.0 + sum), vec3(0.0)), 1.0);
}
)";
static const int kFsrLigero = [] { const char* e = std::getenv("OBLIVION_FSRLIGERO"); return e ? std::atoi(e) : 15; }();   // 1 = ampliacion, 2 = nitidez, 4 = las dos en una pasada, 8 = la ligera (30CQ)
GLuint g_fsrLig = 0, g_fsrUna = 0, g_fsrVerde = 0, g_fsrUp = 0, g_fsrRcas = 0, g_fsrFbo = 0, g_fsrTmp = 0, g_fsrSamp = 0, g_fsrUbo = 0; uint32_t g_fsrW = 0, g_fsrH = 0; bool g_fsrS16 = false, g_fsrF32 = false, g_fsrBad = false;
static GLuint FsrProg(const char* fs)
{
    auto sh = [](GLenum t, const char* src) {
#ifndef __SWITCH__
        std::string pc(src); pc.insert(pc.find('\n') + 1, "#extension GL_ARB_separate_shader_objects : enable\n"); src = pc.c_str();   // 30CL: en el PC no compilaba y se usaba la ampliacion lineal
#else
        // 30CL: esta linea cambia el nombre en la cache de shaders de la consola, para que se compilen otra vez con uam corregido
        // (patches/uam-textura-sin-doble.patch); los binarios viejos de la cache daban colores malos en la ampliacion en una pasada
        std::string sw(src); if (t == GL_FRAGMENT_SHADER) sw.insert(sw.find('\n') + 1, "// uam 30CL\n"); src = sw.c_str();
#endif
        GLuint o = glCreateShader(t); glShaderSource(o, 1, &src, nullptr); glCompileShader(o); GLint ok = 0; glGetShaderiv(o, GL_COMPILE_STATUS, &ok); if (!ok) { char lg[1024]; GLsizei n = 0; glGetShaderInfoLog(o, sizeof lg, &n, lg); std::fprintf(stderr, "[fsr] shader: %s\n", lg); return 0u; } return o; };
    GLuint v = sh(GL_VERTEX_SHADER, kFsrVS), f = sh(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) return 0;
    GLuint p = glCreateProgram(); glAttachShader(p, v); glAttachShader(p, f); glLinkProgram(p);
    GLint ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok); if (!ok) { std::fprintf(stderr, "[fsr] no enlaza\n"); return 0; }
    GLuint bi = glGetUniformBlockIndex(p, "CODE"); if (bi != 0xFFFFFFFFu) glUniformBlockBinding(p, bi, 1);
    glUseProgram(p); GLint l = glGetUniformLocation(p, "uT0"); if (l >= 0) glUniform1i(l, 0);
    return p;
}
// Amplia el rectangulo (inW x inH) de la esquina del destino principal a r.tex (outW x outH). false = usar el blit.
static bool FsrUpscale(GLuint outTex, uint32_t outW, uint32_t outH, int inW, int inH, bool s16, bool f32, bool sinAlfa)
{
    static const bool on = [] { const char* e = std::getenv("OBLIVION_FSR"); return !(e && std::atoi(e) == 0); }();
    static const float sharp = [] { const char* e = std::getenv("OBLIVION_FSR_NITIDEZ"); return std::exp2(-(e ? (float)std::atof(e) : 0.2f)); }();
    if (!on || g_fsrBad || outW < 256 || outH < 128) return false;
    if (!g_fsrUp)
    {
        g_fsrUp = FsrProg((kFsrLigero & 1) ? kFsrUpL : kFsrUp); g_fsrRcas = FsrProg((kFsrLigero & 2) ? kFsrRcasL : kFsrRcas);
        if (kFsrLigero & 4) { g_fsrUna = FsrProg(kFsrUna); std::string v(kFsrUna); v.insert(v.find('\n') + 1, "#define VERDE\n"); g_fsrVerde = FsrProg(v.c_str()); if (kFsrLigero & 8) g_fsrLig = FsrProg(kFsrLig); }   // 30CL, 30CQ
        if (!g_fsrUp || !g_fsrRcas) { g_fsrBad = true; std::fprintf(stderr, "[fsr] no disponible: se usa el blit lineal\n"); return false; }
        glGenFramebuffers(1, &g_fsrFbo); glGenSamplers(1, &g_fsrSamp);
        glSamplerParameteri(g_fsrSamp, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glSamplerParameteri(g_fsrSamp, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glSamplerParameteri(g_fsrSamp, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glSamplerParameteri(g_fsrSamp, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenBuffers(1, &g_fsrUbo); glBindBuffer(GL_UNIFORM_BUFFER, g_fsrUbo); glBufferData(GL_UNIFORM_BUFFER, 256, nullptr, GL_DYNAMIC_DRAW);
        std::fprintf(stderr, "[fsr] ampliacion Catmull-Rom + RCAS lista (nitidez %.2f)\n", sharp);
        g_gc.prog = ~0u;
    }
    const int abF = ::g_abFsr.load(std::memory_order_relaxed); const bool una = g_fsrUna && abF != 1; const bool lig = una && sinAlfa && g_fsrLig && abF == 0;   // 30CL: 0 = una pasada con nitidez por el verde (la normal), 1 = dos pasadas, 2 = una pasada con nitidez por canal
    if (!una)
    {   // 29FG: una textura intermedia por tamano y formato, creada una vez (el juego alterna copias de 256x256 y 1024x600 en cada
        // fotograma: recrearla cada vez agotaba la memoria de la GPU al rato)
        static std::map<uint64_t, GLuint> tmps;
        const uint64_t k = ((uint64_t)outW << 32) | ((uint64_t)outH << 2) | (s16 ? 2u : 0u) | (f32 ? 1u : 0u);
        GLuint& t = tmps[k];
        if (!t) { glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); RtTexImage(s16, f32, outW, outH); std::fprintf(stderr, "[fsr] textura intermedia %ux%u (%zu en total)\n", outW, outH, tmps.size()); }
        g_fsrTmp = t;
    }
    const float kx = 1.0f / DimW(FBW, g_outK), ky = 1.0f / DimH(FBH, g_outK), su = sharp * (0.575f + 0.46f * std::max(0.0f, std::min(0.5f, (float)inW / outW - 0.5f)));
    float u[20] = {(float)inW, (float)inH, kx, ky, (float)outW, (float)outH, (float)inW / outW, (float)inH / outH, sharp, su, su * 0.8f, 0,
                   0.5f * kx, 0.5f * ky, (inW - 0.5f) * kx, (inH - 0.5f) * ky, 2.0f * kx, 2.0f * ky, 0, 0};   // 30CQ: uF[1].zw, uF[2].z, uF[3], uF[4] para la ligera
    glBindBuffer(GL_UNIFORM_BUFFER, g_fsrUbo); glBufferData(GL_UNIFORM_BUFFER, 256, nullptr, GL_STREAM_DRAW); glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof u, u);   // 29FF: memoria nueva en cada pasada
    glBindBufferRange(GL_UNIFORM_BUFFER, 1, g_fsrUbo, 0, 256);
    ScissorOff(); GcCap(GL_DEPTH_TEST, g_gc.depthTest, false); GcCap(GL_STENCIL_TEST, g_gc.stencilTest, false); GcCap(GL_BLEND, g_gc.blend, false);
    GcColorMask(15); GcClip(false);
    glActiveTexture(GL_TEXTURE0); glBindSampler(0, g_fsrSamp); g_gc.samp[0] = false;
    // 1) Catmull-Rom: destino principal (esquina) -> temporal
    glBindFramebuffer(GL_FRAMEBUFFER, g_fsrFbo); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, una ? outTex : g_fsrTmp, 0);
    glViewport(0, 0, (GLsizei)outW, (GLsizei)outH);
    GcCull(0); DMTAG(0xF5, lig ? 7 : una ? 3 + abF : 1); GcProg(lig ? g_fsrLig : una ? abF == 2 ? g_fsrUna : g_fsrVerde : g_fsrUp); glBindTexture(GL_TEXTURE_2D, g_colorTex); glDrawArrays(GL_TRIANGLES, 0, 3);
    if (!una)
    {   // 2) RCAS: temporal -> textura del resolve
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, outTex, 0);
        DMTAG(0xF5, 2); GcProg(g_fsrRcas); glBindTexture(GL_TEXTURE_2D, g_fsrTmp); glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    {   // (diagnostico 30CL) OBLIVION_FSRDIAG=1: cada paso de la ampliacion en una pasada (media y cuatro pixeles), cada 900 fotogramas
        static const bool dg = std::getenv("OBLIVION_FSRDIAG") != nullptr; static uint32_t lf = 0; static GLuint pr[20] = {}, tx = 0;
        if (dg && outW >= 1920 && g_frameNo - lf >= 900)
        {
            lf = g_frameNo; struct Cs { const char *n, *sal, *de, *a; int src; };
            static const Cs cs[20] = {{"final", 0, 0, 0, 0}, {"e", "e", 0, 0, 0}, {"S/4", "(L + R + U + D) * 0.25", 0, 0, 0}, {"uF2", "uF[2] * 0.5", 0, 0, 0}, {"mn", "vec4(mn4, 1.0)", 0, 0, 0}, {"mx", "vec4(mx4, 1.0)", 0, 0, 0},
                {"hitMin", "vec4(hitMin, 1.0)", 0, 0, 0}, {"-hitMax", "vec4(-hitMax, 1.0)", 0, 0, 0}, {"-lobeRGB", "vec4(-lobeRGB, 1.0)", 0, 0, 0}, {"-lobe sin u", "vec4(-max(-0.1875, min(max(lobeRGB.r, max(lobeRGB.g, lobeRGB.b)), 0.0)))", 0, 0, 0},
                {"-lobe", "vec4(-lobe)", 0, 0, 0}, {"1+4lobe", "vec4(4.0 * lobe + 1.0)", 0, 0, 0}, {"final lobe fijo", "max((-0.08 * (L + R + U + D) + e) / 0.68, vec4(0.0))", 0, 0, 0}, {"final uF2.x", 0, "uF[2].y", "uF[2].x", 0},
                {"final verde", 0, 0, 0, 1}, {"verde -lobe", "vec4(-lobe)", 0, 0, 1}, {"final precise", 0, "float lobe", "precise float lobe", 0}, {"final sin max", "(lobe * (L + R + U + D) + e) / (4.0 * lobe + 1.0)", 0, 0, 0}, {"dos: ampliar", 0, 0, 0, 2}, {"dos: nitidez", 0, 0, 0, 3}};
            if (!tx) { glGenTextures(1, &tx); glBindTexture(GL_TEXTURE_2D, tx); RtTexImage(s16, f32, outW, outH); }
            std::vector<float> px((size_t)outW * outH * 4);
            std::fprintf(stderr, "[fsrdiag] f%u u = %.4f %.4f %.6f %.6f | %.1f %.1f %.1f %.1f | %.5f %.5f %.5f %.5f, s16 %d f32 %d\n", g_frameNo, u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7], u[8], u[9], u[10], u[11], s16, f32);
            for (int k = 0; k < 20; k++)
            {
                const Cs& c = cs[k];
                if (!pr[k])
                {
                    std::string q(c.src < 2 ? kFsrUna : c.src == 2 ? kFsrUpL : kFsrRcasL); if (c.src == 1) q.insert(q.find('\n') + 1, "#define VERDE\n");
                    if (c.de) { size_t z = 0; while ((z = q.find(c.de, z)) != std::string::npos) { q.replace(z, std::strlen(c.de), c.a); z += std::strlen(c.a); } }
                    if (c.sal) q.insert(q.rfind('}'), std::string("  oC = ") + c.sal + ";\n"); pr[k] = FsrProg(q.c_str());
                }
                glBindFramebuffer(GL_FRAMEBUFFER, g_fsrFbo); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, k == 19 ? outTex : tx, 0); GcProg(pr[k]); glBindTexture(GL_TEXTURE_2D, k == 19 ? tx : g_colorTex); glDrawArrays(GL_TRIANGLES, 0, 3);
                glReadPixels(0, 0, (GLsizei)outW, (GLsizei)outH, 0x1908, 0x1406, px.data());
                double m[4] = {}; for (size_t q = 0; q < px.size(); q++) if (std::isfinite(px[q])) m[q & 3] += px[q];
                const double np = px.size() / 4.0; char t[300]; int tn = 0; static const int pp[4][2] = {{600, 500}, {1200, 400}, {900, 800}, {1500, 300}};
                for (auto& w : pp) { const float* v = &px[((size_t)w[1] * outW + w[0]) * 4]; tn += std::snprintf(t + tn, sizeof t - tn, " | %.4f %.4f %.4f", v[0], v[1], v[2]); }
                std::fprintf(stderr, "[fsrdiag] f%u %-16s media %.5f %.5f %.5f %.5f%s\n", g_frameNo, c.n, m[0] / np, m[1] / np, m[2] / np, m[3] / np, t);
            }
        }
    }
    {   // (comprobacion 30CQ) OBLIVION_FSRCMP=1: cada 300 fotogramas, la ligera frente a la de la KI con la misma entrada
        static const bool cp = std::getenv("OBLIVION_FSRCMP") != nullptr; static uint32_t lf = 0; static GLuint tx = 0;
        if (cp && lig && g_frameNo - lf >= 300)
        {
            lf = g_frameNo;
            if (!tx) { glGenTextures(1, &tx); glBindTexture(GL_TEXTURE_2D, tx); RtTexImage(s16, f32, outW, outH, true); }
            std::vector<float> A((size_t)outW * outH * 4), B(A.size());
            glBindFramebuffer(GL_FRAMEBUFFER, g_fsrFbo); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, outTex, 0);
            glReadPixels(0, 0, (GLsizei)outW, (GLsizei)outH, 0x1908, 0x1406, A.data());
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tx, 0); GcProg(g_fsrVerde); glBindTexture(GL_TEXTURE_2D, g_colorTex); glDrawArrays(GL_TRIANGLES, 0, 3);
            glReadPixels(0, 0, (GLsizei)outW, (GLsizei)outH, 0x1908, 0x1406, B.data());
            double sa = 0, sd = 0; float mx = 0; size_t mi = 0, n1 = 0, n4 = 0;
            for (size_t i = 0; i < A.size(); i += 4)
            {
                float d = 0, v = 0; for (int c = 0; c < 3; c++) { d = std::max(d, std::fabs(A[i + c] - B[i + c])); v = std::max(v, std::fabs(B[i + c])); sa += B[i + c]; }
                sd += d; const float rl = d / std::max(v, 0.02f); if (rl > 0.01f) n1++; if (rl > 0.04f) n4++; if (rl > mx) { mx = rl; mi = i / 4; }
            }
            const double np = A.size() / 4.0;
            std::fprintf(stderr, "[fsrcmp] f%u ligera frente a KI: media de la imagen %.4f, diferencia media %.6f, max relativa %.4f en (%zu,%zu): %.4f %.4f %.4f / %.4f %.4f %.4f; >1%% %zu, >4%% %zu de %.0f\n",
                         g_frameNo, sa / np / 3, sd / np, mx, mi % outW, mi / outW, A[mi * 4], A[mi * 4 + 1], A[mi * 4 + 2], B[mi * 4], B[mi * 4 + 1], B[mi * 4 + 2], n1, n4, np);
        }
    }
    glBindBufferBase(GL_UNIFORM_BUFFER, 1, g_uboCode);   // (el bloque 1 vuelve a ser el del interprete)
    static int nl = 0; if (nl++ < 3) std::fprintf(stderr, "[fsr] %dx%d -> %ux%u\n", inW, inH, outW, outH);
    return true;
}

// 30BH: las seis caras del mapa de entorno. Cada 10 s el juego redibuja un cubo de 6 caras de 256x256 (8888), una por fotograma, en
// direcciones seguidas (0x40000 = el tamano de una cara). Nadie las lee como textura 2D, asi que caian en la regla 24CL (miniatura de la
// partida: volcar a memoria YA), que espera a que la GPU acabe todo lo pendiente: 6 fotogramas seguidos con ~5-8 ms de parada a 720p y
// ~25 ms a 1080p, cada 10 s. La copia se queda en la GPU y NO se vuelca (el juego no lee esa memoria: OBLIVION_CARASPROT=1 la bloquea para
// comprobarlo, solo PC). Es cara si la vecina (antes o despues) es igual, se hizo hace poco y tampoco se ha leido nunca; la miniatura no
// tiene vecina. Si el juego libero la memoria desde la copia anterior, se empieza de cero. OBLIVION_CARASMEM=1 vuelve a volcarlas.
static const bool kCaraProt = std::getenv("OBLIVION_CARASPROT") != nullptr;
static std::set<uint32_t> g_caraProt;
static void CaraProt(uint32_t dst, bool on)
{
#ifndef __SWITCH__
    if (on ? !g_caraProt.insert(dst).second : !g_caraProt.erase(dst)) return;
    for (uint32_t al : {0xA0000000u, 0xC0000000u, 0xE0000000u}) if (mprotect(g_base + (dst & 0x1FFFFFFFu) + al, 0x40000, on ? PROT_NONE : PROT_READ | PROT_WRITE)) std::fprintf(stderr, "[caraprot] mprotect FALLA en %08X\n", dst + al);
#endif
}
static long g_nCaras = 0;
static bool EsCara(uint32_t dst, uint32_t pitch, uint32_t height, uint32_t fmt)
{
    static const bool on = [] { const char* e = std::getenv("OBLIVION_CARASMEM"); return !(e && std::atoi(e) != 0); }();
    if (!on || pitch != 256 || height != 256 || fmt != 6) return false;
    auto vale = [&](uint32_t a, uint32_t hace) {
        auto it = g_rt.find(a); if (it == g_rt.end()) return false;
        const RT& q = it->second;
        return q.tex && q.w == 256 && q.h == 256 && q.fmt == 6 && !q.everUsed && g_frameNo - q.resFrame <= hace && !PhysFreedSince(a & 0x1FFFFFFFu, q.bytes, q.freeGen); };
    if (auto it = g_rt.find(dst); it != g_rt.end() && it->second.everUsed) return false;
    { int n = 0; while (n < 6 && vale(dst - 0x40000u * (n + 1), 16)) n++; if (n >= 6) return false; }   // detras de seis caras ya no hay otra
    return vale(dst - 0x40000u, 8) || (vale(dst, 3000) && vale(dst + 0x40000u, 3000));
}
static const bool kCarasLog = std::getenv("OBLIVION_CARASLOG") != nullptr; static std::map<uint32_t, uint32_t> g_caraRng;   // 30BH (medida)
void ResolveRT(uint32_t dst, uint32_t pitch, uint32_t height, uint32_t fmt, uint32_t info, bool fromShadow = false)
{
    auto tr0 = RClk::now();
    bool s16 = Is16(fmt), f32 = IsF32(fmt);
    // 30GT: OBLIVION_UNUSEDFLUSH (regla 24CL): 1 (de serie) = solo mientras el juego captura la miniatura; 2 = como antes de la 30GQ
    // (todo lo que la GPU no ha leido); 3 = como la LX18 (lo mismo menos las sombras de 128x128); 0 = nunca.
    static const int kSinUsar = [] { const char* e = std::getenv("OBLIVION_UNUSEDFLUSH"); return e ? std::atoi(e) : 1; }();
    const bool mini = g_miniCaptura.load(std::memory_order_acquire) > 0;
    const bool cara = !fromShadow && !(kSinUsar == 1 && mini) && EsCara(dst, pitch, height, fmt);   // 30BH
    if (!fromShadow) PcHaz();
    if (g_pp.on) { if (g_pp.dst == dst) g_pp.on = false; else PpHaz(true); }   // 30BT
    if (kCaraProt) CaraProt(dst, false);
    RT& r = g_rt[dst];
    const float k = fromShadow ? 1.0f : g_segK; const uint32_t tw = (uint32_t)DimW((int)pitch, k), th = (uint32_t)DimH((int)height, k);   // 30AW
    // 30CN: la escena HDR (16_16_16_16_FLOAT) que se amplia a la salida va en 11-11-10 (4 bytes por pixel en vez de 8): la mitad de memoria
    // para la ampliacion, el HDR, el brillo y el desenfoque, que la leen a la resolucion de salida. Sin alfa (esos shaders no lo leen).
    // OBLIVION_R11=0 lo quita; A/B con OBLIVION_AB_PRUEBA=r11.
    static const bool kR11 = [] { const char* e = std::getenv("OBLIVION_R11"); return !(e && std::atoi(e) == 0); }();
    const bool r11 = kR11 && fmt == 32 && g_hdr && !fromShadow && k != 1.0f && pitch >= 640 && !::g_abR11.load(std::memory_order_relaxed);
    if (!r.tex || r.w != pitch || r.h != height || r.s16 != s16 || r.f32 != f32 || r.k != k || r.r11 != r11)
    {
        if (r.tex) { FlushRT(dst, r); FreeRT(r); }
        glGenTextures(1, &r.tex); glBindTexture(GL_TEXTURE_2D, r.tex);
        RtTexImage(s16, f32, tw, th, r11);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        RtSwapRB(fmt);
        r.w = pitch; r.h = height; r.s16 = s16; r.f32 = f32; r.k = k; r.r11 = r11;
    }
    if (!g_rtFbo) glGenFramebuffers(1, &g_rtFbo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fromShadow && g_shFbo ? g_shFbo : g_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_rtFbo);
    glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r.tex, 0);
    if (RectLogAhora()) std::fprintf(stderr, "[rectlog] f%u RESOLVE -> %08X %ux%u (%ux%u) fmt %u, superficie %u, sombras %d, dibujos antes %ld\n", g_frameNo, dst, pitch, height, tw, th, fmt, g_segPitch, (int)fromShadow, (long)g_nDrawGL);
    QBegin();
    ScissorOff();
    const bool aplaza = (kMenos & 8) && !fromShadow && !g_resCur && fmt == 6 && pitch >= 1024 && r.presN >= 3 && g_frameNo - r.presF <= 2 && !r.everUsed && r.ver;
    const bool cambia = (kMenos & 16) && fromShadow && g_shFbo && g_shColor && f32 && tw == (uint32_t)kShW && th == (uint32_t)kShH;
    r.falta = false;
    if (aplaza) { g_pp.on = true; g_pp.shown = false; g_pp.dst = dst; g_pp.w = (int)tw; g_pp.h = (int)th; }   // 30BT: PresentDirect la lleva a la pantalla
    else if (cambia)
    {   // 30BT: la textura recien dibujada pasa a ser la copia, y la vieja de la copia el proximo destino (el juego lo borra antes de dibujar)
        std::swap(r.tex, g_shColor); g_shSwap = dst; g_shPitch = 1040; g_mnN[5]++;
        glBindFramebuffer(GL_FRAMEBUFFER, g_shFbo); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_shColor, 0);
    }
    else if (g_resCur && !fromShadow && FsrUpscale(r.tex, tw, th, DimW((int)pitch, g_segK, g_resS), DimH((int)height, g_segK, g_resS), s16, f32, r.r11)) {}   // 29FC: estilo FSR
    else if (g_resCur && !fromShadow) glBlitFramebuffer(0, 0, DimW((int)pitch, g_segK, g_resS), DimH((int)height, g_segK, g_resS), 0, 0, (GLint)tw, (GLint)th, GL_COLOR_BUFFER_BIT, GL_LINEAR);   // 29EL: ampliar
    else glBlitFramebuffer(0, 0, (GLint)tw, (GLint)th, 0, 0, (GLint)tw, (GLint)th, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    QEnd(0xB1170000u, 0);
    {   // 30AW (medida, OBLIVION_SALIDALOG=1): cada forma distinta de resolve y la escala con la que se hizo
        static const bool lg = std::getenv("OBLIVION_SALIDALOG") != nullptr; static std::set<std::array<int, 6>> vis;
        const std::array<int, 6> q{(int)pitch, (int)height, (int)fmt, (int)g_segPitch, (int)(k * 100), (int)fromShadow * 2 + (int)g_resCur};
        if (lg && vis.size() < 200 && vis.insert(q).second) std::fprintf(stderr, "[salida] resolve %dx%d formato %d, superficie de %d, escala %d %%, sombras/reducida %d -> %ux%u (fotograma %u)\n", q[0], q[1], q[2], q[3], q[4], q[5], tw, th, g_frameNo);
    }
    if (!fromShadow) g_resNew = true;   // 29EL: el siguiente tramo decide su escala
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    r.fmt = fmt; r.info = info; r.memDirty = true; r.ver++; r.freeGen = PhysFreeGen(); g_texGen++;
    const bool seguido = r.resFrame != 0xFFFFFFFFu && g_frameNo - r.resFrame <= kRtSeguido;   // 30HE
    r.resFrame = g_frameNo; r.used = false;   // 24CL
    uint32_t bpp = s16 ? 8 : 4;
    r.bytes = ((pitch + 31) & ~31u) * ((height + 31) & ~31u) * bpp;
    RtHuella(dst, r, seguido); r.lastFrame = g_frameNo;
    {   // 23BO: resolves diminutos (medicion de brillo del HDR, 1x1...) se vuelcan a memoria enseguida: el juego los lee desde la
        // CPU para calcular la exposicion y el umbral del bloom del fotograma siguiente; si se quedaban en la GPU leia un valor
        // viejo y la imagen salia lavada con bloom excesivo. OBLIVION_TINYFLUSH=<texels> (por defecto 0 = no: probado, no cambia la imagen y cuesta 20 fps).
        static const uint32_t lim = [] { const char* e = std::getenv("OBLIVION_TINYFLUSH"); return e ? (uint32_t)std::atoi(e) : 0u; }();
        if (lim && pitch * height <= lim) FlushRT(dst, r);
    }
    {   // 24CL: un destino que la GPU nunca ha leido como textura es para la CPU (la miniatura de la partida guardada: el juego
        // la copia a su bufer justo despues del resolve). Se vuelca ya a memoria; antes la CPU leia ceros (miniaturas negras).
        // Se excluyen los de tamano de pantalla (el frontbuffer se presenta directamente). OBLIVION_UNUSEDFLUSH=0 lo quita.
        if (cara)
        {
            r.memDirty = false;   // nunca se vuelca: si el juego reutilizara la memoria, no se pisa nada
            if (++g_nCaras <= 6 || g_nCaras % 120 == 0) std::fprintf(stderr, "[caras360] %ld caras del reflejo sin volcar a memoria (ultima %08X, fotograma %u)\n", g_nCaras, dst, g_frameNo);
            if (kCaraProt) CaraProt(dst, true);
        }
        // 30GQ: las tres pasadas de 128x128 (formato 32) de la sombra de un personaje que la estrena no son para la CPU: se quedan en la GPU
        // (volcarlas paraba a la GPU 25-38 ms cada vez).
        // 30GT: y ya, ninguno: solo la CPU lee la miniatura, y el juego lo hace dentro de sub_8211ED00 (el agua que se ve por primera vez
        // paraba 100 ms). La miniatura (256x256 formato 6) se vuelca aunque esa memoria fuera antes una textura de la GPU.
        else if (!fromShadow && pitch < 1024 && height < 576)
        {
            const bool m6 = pitch == 256 && height == 256 && fmt == 6, sombra = fmt == 32 && pitch == 128 && height == 128;
            const bool antiguo = !r.everUsed && (kSinUsar == 2 || !sombra);   // lo que volcaba la LX18
            const bool volcar = kSinUsar == 1 ? mini && !sombra && (!r.everUsed || m6) : (kSinUsar == 2 || kSinUsar == 3) && antiguo;
            if (volcar)
            {
                static int nl = 0; if (mini || nl++ < 20) std::fprintf(stderr, "[gl] resolve %08X %ux%u formato %u aun no usado en la GPU: se vuelca a memoria (fotograma %u%s)\n", dst, pitch, height, fmt, g_frameNo, mini ? ", miniatura" : "");
                FlushRT(dst, r);
                if (mini && m6) g_miniVolcados.fetch_add(1);
                if (kCarasLog && pitch == 256 && height == 256) { g_caraRng[dst] = r.bytes; static int nc = 0; if (nc++ < 60) std::fprintf(stderr, "[caralog] volcada %08X formato %u info %08X, fotograma %u\n", dst, fmt, info, g_frameNo); }
            }
        }
    }
    g_msResolve += std::chrono::duration<double, std::milli>(RClk::now() - tr0).count();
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
        if (RtCambio(addr, r)) { g_nDropHash++; FreeRT(r); g_rt.erase(it); return 0; }   // la CPU escribio ahi
    }
    PpLeer(r);   // 30BT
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
        RtTexImage(r.s16, r.f32, (uint32_t)DimW((int)t.w, r.k), (uint32_t)DimH((int)t.h, r.k));
        RtSwapRB(r.fmt);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        r.cw = t.w; r.ch = t.h; r.cver = 0xFFFFFFFFu;
    }
    if (r.cver != r.ver)
    {
        if (RectLogAhora()) std::fprintf(stderr, "[rectlog] f%u RECORTE %08X %ux%u de %ux%u\n", g_frameNo, addr, t.w, t.h, r.w, r.h);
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
            glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, (GLsizei)DimW((int)t.w, r.k), (GLsizei)DimH((int)t.h, r.k));
        }
        else
        {
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_rtFbo);
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r.crop, 0);
            QBegin();
            ScissorOff();
            { const int cw = DimW((int)t.w, r.k), ch = DimH((int)t.h, r.k); glBlitFramebuffer(0, 0, cw, ch, 0, 0, cw, ch, GL_COLOR_BUFFER_BIT, GL_NEAREST); }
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
    const GLuint nt = NativeTex(r);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, g_rtFbo2);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, nt, 0);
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
    auto t0 = RClk::now();
    static const int lag = [] { const char* e = std::getenv("OBLIVION_PRESENTLAG"); int v = e ? std::atoi(e) : 1; return v == 2 ? 2 : 1; }();
    const int k = g_pboCur, j = lag == 1 ? (k ^ 1) : (k + 1) % kPbo;
    const size_t bytes = (size_t)w * h * 4;
    if (!g_pbo[k]) glGenBuffers(1, &g_pbo[k]);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, g_pbo[k]);
    if (g_pboBytes[k] != bytes) { glBufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr)bytes, nullptr, GL_STREAM_READ); g_pboBytes[k] = bytes; }
    auto tr0 = RClk::now();
    QBegin(); ReadRTPixels(*r, w, h, nullptr, true); QEnd(0xFB000000u, 0);
    g_msPresRead += std::chrono::duration<double, std::milli>(RClk::now() - tr0).count();
    if (g_pboFence[k]) glDeleteSync(g_pboFence[k]);
    g_pboFence[k] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    g_pboW[k] = w; g_pboH[k] = h;
    glFlush();   // que la GPU empiece ya con este fotograma
    if (g_pboFence[j])
    {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, g_pbo[j]);
        auto tw0 = RClk::now();
        glClientWaitSync(g_pboFence[j], GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
        g_msPresWait += std::chrono::duration<double, std::milli>(RClk::now() - tw0).count();
        glDeleteSync(g_pboFence[j]); g_pboFence[j] = nullptr;
        const size_t n = (size_t)g_pboW[j] * g_pboH[j];
        auto tm0 = RClk::now();
        const void* p = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr)(n * 4), GL_MAP_READ_BIT);
        g_msPresMap += std::chrono::duration<double, std::milli>(RClk::now() - tm0).count();
        if (p)
        {
            auto tc0 = RClk::now();
            out.resize(n); ow = g_pboW[j]; oh = g_pboH[j];
            const uint32_t* src = (const uint32_t*)p; uint32_t* dstp = out.data();
            for (size_t i = 0; i < n; i++) { uint32_t v = src[i]; dstp[i] = (v & 0xFF00FF00u) | ((v & 0xFFu) << 16) | ((v >> 16) & 0xFFu); }   // RGBA -> ARGB
            g_msPresCopy += std::chrono::duration<double, std::milli>(RClk::now() - tc0).count();
            glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
        }
    }
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    g_pboCur = j;
    g_msFlush += std::chrono::duration<double, std::milli>(RClk::now() - t0).count();
    return true;
}

extern "C" unsigned long DisplayXWindow();   // display.cpp: ventana X11 de SDL (0 = aun no)
extern "C" int DisplayDirectState();          // 0 pendiente, 1 presentando directo, -1 no se puede (la ventana usa SDL)
extern "C" void DisplaySetDirect(int st);
void PreFeedTick();   // 29HZ (mas abajo)
static void TapRecoge();   // 30DJ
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
    auto t0 = RClk::now();
    int ww = 1280, wh = 720;
    if (p_eglQuerySurface) { p_eglQuerySurface(g_eglDpy, g_eglWin, 0x3057, &ww); p_eglQuerySurface(g_eglDpy, g_eglWin, 0x3056, &wh); }
    if (ww <= 0 || wh <= 0) { ww = 1280; wh = 720; }   // 29DG: el EGL de la Switch no da el tamano de la ventana
    if (!g_rtFbo2) glGenFramebuffers(1, &g_rtFbo2);
    if (g_pp.on && g_pp.dst == addr) 
    {   // 30BT: directa desde el destino de dibujo
        PcHaz(); glBindFramebuffer(GL_READ_FRAMEBUFFER, g_fbo); g_pp.shown = true; g_mnN[4]++;
        const int iw = DimW((int)w, r->k), ih = DimH((int)h, r->k);
        if (iw != ww || ih != wh)
        {   // 30CK: al estirar (720p: 1024x600 -> 1280x720) el suavizado del borde leia un poco de lo que hay fuera de la imagen en el destino
            // grande: linea clara de un pixel abajo y a la derecha. Se repiten fuera la ultima columna y la ultima fila.
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_fbo); ScissorOff(); glColorMask(1, 1, 1, 1); g_gc.colorMask = 15;
            glBlitFramebuffer(iw - 1, 0, iw, ih, iw, 0, iw + 1, ih, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            glBlitFramebuffer(0, ih - 1, iw + 1, ih, 0, ih, iw + 1, ih + 1, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }
    }
    else
    {
        if (r->falta) PpLeer(*r);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, g_rtFbo2);
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->tex, 0);
    }
    r->presN++; r->presF = g_frameNo;
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    ScissorOff();
    glColorMask(1, 1, 1, 1); g_gc.colorMask = 15;
    QBegin();
    // la fila 0 de la pantalla esta en y=0 del destino; en la ventana y=0 es abajo: se voltea
    glBlitFramebuffer(0, 0, DimW((int)w, r->k), DimH((int)h, r->k), 0, wh, ww, 0, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    QEnd(0xFB000000u, 0);
    p_eglSwapBuffers(g_eglDpy, g_eglWin);
    PreFeedTick(); TironGl();
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    g_msFlush += std::chrono::duration<double, std::milli>(RClk::now() - t0).count();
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
    auto t0 = RClk::now();
    w = (uint32_t)DimW((int)w, r->k); h = (uint32_t)DimH((int)h, r->k);   // 30AW: (PC) las capturas salen al tamano de verdad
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
    g_msFlush += std::chrono::duration<double, std::milli>(RClk::now() - t0).count();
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

#include "dk_adapt.h"
static void ShDump(GLenum type, const std::string& src);   // 29IJ (mas abajo)
GLuint Compile(GLenum type, const std::string& src)
{
    ShDump(type, src);   // 29IJ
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


#include "xenos_ps_gen.h"   // 29IJ: traductor de shaders de pixeles (tambien lo usa tools/shader_cache.cpp)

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

// 30AO: vertices leidos como atributos por la GPU: solo con deko3d (admite una direccion de bufer por dibujo). OBLIVION_VSATRIB=0 lo quita
static bool VsAttrOn()
{
#ifdef __SWITCH__
    static const bool on = [] { const char* e = std::getenv("OBLIVION_VSATRIB"); return !(e && std::atoi(e) == 0) && g_renderer.compare(0, 6, "deko3d") == 0; }();
#else
    static const bool on = std::getenv("OBLIVION_SHDUMP") && std::getenv("OBLIVION_VSATRIB");   // (PC: solo para mirar el GLSL que se genera)
#endif
    return on;
}
static uint32_t ModoSombra()   // 30CI: 2 = tirar triangulos enteros fuera del cono, 1 = recortar con margen (en el emulador: no es seguro que imite el otro)
{
    static const uint32_t m = [] { const char* e = std::getenv("OBLIVION_SOMBRACULL"); bool q = true;
#ifdef __SWITCH__
        q = ::SwitchEsConsola();
#endif
        return (e ? std::atoi(e) != 0 : q) ? 2u : 1u; }();
    return m;
}
const uint32_t kVsSombraHierba = 0x89C0A089u, kPsSombraHierba = 0x522C159Au;   // 30CG
std::string GenVS(const std::vector<uint32_t>& vs, Gen& g)
{
    g.vs = true; g.cname = "vC"; g.bname = "vB";
    g.wantAttr = VsAttrOn();
    GenFlow(g, vs.data(), vs.size());
    if (g.wantAttr && (g.body.find("pc = ") != std::string::npos || g.body.find("do {") != std::string::npos))
    {   // 30AO: con bucles o saltos hacia atras, r0.x podria cambiar antes de volver a pasar por la lectura: como antes
        g = Gen(); g.vs = true; g.cname = "vC"; g.bname = "vB"; GenFlow(g, vs.data(), vs.size());
    }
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
    for (size_t i = 0; i < g.attrs.size(); i++) s += "layout(location=" + std::to_string(i + 1) + ") in vec4 aV" + std::to_string(i + 1) + ";\n";   // 30AO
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
    if (HashV(vs) == kVsSombraHierba)
    {   // 30CG: sombra proyectada sobre la hierba: el shader de pixeles descarta todo lo que cae fuera del cono de la luz (u, v en 0..1 y
        // z >= 0); se recorta antes de pintar, con 128 unidades de margen para no partir ninguna brizna que toque la sombra
        s.resize(s.rfind('}'));
        // 30CI: vM.w = 2: las mismas cinco distancias, pero de "cull": la GPU tira triangulos ENTEROS (los tres vertices fuera de un mismo plano) y
        // no parte ninguno, asi que no hace falta margen (1 unidad, por el redondeo). En la Switch son las distancias 3..7 con su modo cambiado
        // (dkgl::g_planosCull); en el PC, gl_CullDistance (solo caben 8 entre las dos clases: o unas u otras).
        std::string t = R"(  if (vM.w == 2u) {
    float nw = length(vC[6].xyz), nx = length(vC[0].xyz) + nw, ny = length(vC[1].xyz) + nw;
    gl_ClipDistance[3] = oI[1].z + length(vC[3].xyz);
    gl_ClipDistance[4] = oI[1].w + oI[1].x + nx; gl_ClipDistance[5] = oI[1].w - oI[1].x + nx;
    gl_ClipDistance[6] = oI[1].w + oI[1].y + ny; gl_ClipDistance[7] = oI[1].w - oI[1].y + ny;
  } else )";
        const std::string uno = "{ gl_ClipDistance[3] = 1.0; gl_ClipDistance[4] = 1.0; gl_ClipDistance[5] = 1.0; gl_ClipDistance[6] = 1.0; gl_ClipDistance[7] = 1.0; }\n";
#ifndef __SWITCH__
        if (ModoSombra() == 2 && !std::getenv("OBLIVION_SHDUMP"))
        {
            t += uno; for (int k = 3; k < 8; k++) for (size_t q; (q = t.find("gl_ClipDistance[" + std::to_string(k) + "]")) != std::string::npos;) t.replace(q, 18, "gl_CullDistance[" + std::to_string(k - 3) + "]");
            s += t + "}\n"; s.insert(s.find('\n') + 1, "#extension GL_ARB_cull_distance : enable\n"); return s;
        }
#endif
        s += t;
        s += R"(  if (vM.w == 1u) {
    float mw = 128.0 * length(vC[6].xyz), mx = 128.0 * length(vC[0].xyz) + mw, my = 128.0 * length(vC[1].xyz) + mw;
    gl_ClipDistance[3] = oI[1].z + 128.0 * length(vC[3].xyz);
    gl_ClipDistance[4] = oI[1].w + oI[1].x + mx; gl_ClipDistance[5] = oI[1].w - oI[1].x + mx;
    gl_ClipDistance[6] = oI[1].w + oI[1].y + my; gl_ClipDistance[7] = oI[1].w - oI[1].y + my;
  } else { gl_ClipDistance[3] = 1.0; gl_ClipDistance[4] = 1.0; gl_ClipDistance[5] = 1.0; gl_ClipDistance[6] = 1.0; gl_ClipDistance[7] = 1.0; }
}
)";
    }
    if ((g_cono & 1) && ConoVS(HashV(vs)))
    {   // 30FU: receptores de sombra: como la hierba, con las filas 10..13 (objeto -> recorte de la luz). El pixel exige |x|,|y| <= |w| y
        // z >= 0, y z = k*w - a (a > 0, lo comprueba ConoMatriz) hace que z >= 0 obligue a w > 0: los planos w +/- x, w +/- y no tiran nada bueno
        s.resize(s.rfind('}'));
        std::string t = R"(  if (vM.w == 2u) {
    float nw = length(vC[13].xyz), nx = length(vC[10].xyz) + nw, ny = length(vC[11].xyz) + nw;
    gl_ClipDistance[3] = oI[1].z + length(vC[12].xyz);
    gl_ClipDistance[4] = oI[1].w + oI[1].x + nx; gl_ClipDistance[5] = oI[1].w - oI[1].x + nx;
    gl_ClipDistance[6] = oI[1].w + oI[1].y + ny; gl_ClipDistance[7] = oI[1].w - oI[1].y + ny;
  } else )";
        const std::string uno = "{ gl_ClipDistance[3] = 1.0; gl_ClipDistance[4] = 1.0; gl_ClipDistance[5] = 1.0; gl_ClipDistance[6] = 1.0; gl_ClipDistance[7] = 1.0; }\n";
#ifndef __SWITCH__
        if (ModoSombra() == 2 && !std::getenv("OBLIVION_SHDUMP"))
        {
            t += uno; for (int k = 3; k < 8; k++) for (size_t q; (q = t.find("gl_ClipDistance[" + std::to_string(k) + "]")) != std::string::npos;) t.replace(q, 18, "gl_CullDistance[" + std::to_string(k - 3) + "]");
            s += t + "}\n"; s.insert(s.find('\n') + 1, "#extension GL_ARB_cull_distance : enable\n"); return s;
        }
#endif
        s += t;
        s += R"(  if (vM.w == 1u) {
    float mw = 128.0 * length(vC[13].xyz), mx = 128.0 * length(vC[10].xyz) + mw, my = 128.0 * length(vC[11].xyz) + mw;
    gl_ClipDistance[3] = oI[1].z + 128.0 * length(vC[12].xyz);
    gl_ClipDistance[4] = oI[1].w + oI[1].x + mx; gl_ClipDistance[5] = oI[1].w - oI[1].x + mx;
    gl_ClipDistance[6] = oI[1].w + oI[1].y + my; gl_ClipDistance[7] = oI[1].w - oI[1].y + my;
  } else { gl_ClipDistance[3] = 1.0; gl_ClipDistance[4] = 1.0; gl_ClipDistance[5] = 1.0; gl_ClipDistance[6] = 1.0; gl_ClipDistance[7] = 1.0; }
}
)";
    }
    if (HashV(vs) == kVsSombraHierba) if (const char* e = std::getenv("OBLIVION_SOMBRAMARGEN")) { for (size_t q; (q = s.find("128.0 *")) != std::string::npos;) s.replace(q, 7, std::string(e) + " *"); }   // (prueba)
    return s;
}

// ---- Contexto (EGL sin ventana) -----------------------------------------------------------------
#ifdef __SWITCH__
// 29DS: motor deko3d. Las funciones de OpenGL del motor salen de dkgl.cpp (hechas con deko3d) en vez de EGL/Mesa.
static unsigned DkQuerySurface(void*, void*, int a, int* v) { *v = (int)(a == 0x3057 ? ::dkc::g_outW : ::dkc::g_outH); return 1; }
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
    {   // 29DA: en la Switch, como en la prueba (que funciono): superficie de la ventana desde el principio, sin pbuffer.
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
#ifndef __SWITCH__
    std::lock_guard<std::mutex> turno(g_xTurno);   // 30BK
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

struct Prog { bool kill = false; GLuint id = 0; GLint locSwz = -1, locN = -1; bool bad = false; bool swzSet = false; GLint lastSwz[16] = {}; uint32_t usedTex = 0; bool usedSet = false;   /* 29IR: texturas que lee (UsedTex, una vez) */
              bool cAll = true; std::vector<std::pair<int, int>> cRanges; uint64_t cMask[4] = {~0ull, ~0ull, ~0ull, ~0ull}; uint64_t cTrozos = ~0ull; };   // 29CS: constantes de pixeles usadas
std::unordered_map<uint64_t, Prog> g_progs;   // 30FE
Atajo<std::unordered_map<uint64_t, Prog>, 10> g_aProgs{g_progs};   // 30GK
GLuint g_vsObj = 0;
bool g_interp = false;   // OBLIVION_GLINTERP=1: interprete generico en vez de shaders traducidos (lento de compilar, solo para pruebas)
uint64_t Fnv64(const std::string& s) { uint64_t h = 1469598103934665603ull; for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; } return h; }

// 22AM: shader de vertices traducido (uno por microcodigo)
struct VsObj { VAttr pos{0, 0, 0, 0, false, false}; bool hayPos = false, rigido = false; uint32_t posSwz = 0;   /* 30GI */ GLuint obj = 0; bool bad = false; std::vector<VAttr> attrs;   /* 30AO */ std::string src, why; std::vector<VSlot> slots; uint64_t key = 0; uint32_t hash = 0;
               bool cAll = true; std::vector<std::pair<int, int>> cRanges; };   // 29CR: constantes usadas (rangos [ini, fin)) o todas
std::unordered_map<uint64_t, VsObj> g_vsObjs;   // 30FE
Atajo<std::unordered_map<uint64_t, VsObj>, 10> g_aVs{g_vsObjs};   // 30GK
// 29IJ: shaders de pixeles del paquete del juego (shaderpackage.sdp) como microcodigo de Xenos
static std::vector<std::vector<uint32_t>> PackagePS(std::vector<unsigned char>* raw = nullptr)
{
    const char* gd = std::getenv("OBLIVION_GAME_DIR");
    const std::string fn = std::string(gd ? gd : ".") + "/data/Shaders/shaderpackage.sdp";
    std::vector<unsigned char> d;
    if (FILE* f = std::fopen(fn.c_str(), "rb")) { std::fseek(f, 0, SEEK_END); long n = std::ftell(f); std::rewind(f); if (n > 0) { d.resize(n); if (std::fread(d.data(), 1, n, f) != (size_t)n) d.clear(); } std::fclose(f); }
    std::vector<std::vector<uint32_t>> out = ParseShaderPackagePS(d);
    if (raw) *raw = std::move(d);
    return out;
}
// 29IJ (PC): OBLIVION_SHDUMP=<carpeta> guarda el GLSL de cada shader con el nombre que tendria su DKSH en la cache de la Switch
static void ShDump(GLenum type, const std::string& src)
{
#ifndef __SWITCH__
    static const char* dir = std::getenv("OBLIVION_SHDUMP");
    if (!dir) return;
    const std::string ad = DkAdaptGlsl(src, type == GL_VERTEX_SHADER);   // el GLSL tal como lo compila la Switch (y su clave de cache)
    uint64_t h = 1469598103934665603ull; for (unsigned char c : ad) { h ^= c; h *= 1099511628211ull; }
    char fn[512]; std::snprintf(fn, sizeof fn, "%s/%016llx.%s", dir, (unsigned long long)(h ^ (type == GL_VERTEX_SHADER ? 0x5653ull : 0x5053ull)), type == GL_VERTEX_SHADER ? "vert" : "frag");
    if (FILE* f = std::fopen(fn, "wb")) { std::fwrite(ad.data(), 1, ad.size(), f); std::fclose(f); }
    static bool dumped = false;   // la primera vez, ademas, todos los de pixeles del paquete del juego (las dos variantes)
    if (!dumped)
    {   dumped = true; const auto ps = PackagePS(); const uint32_t keepHash = g_curPsHash;
        for (int pass = 0; pass < 5; pass++) for (const auto& w : ps) ShDump(GL_FRAGMENT_SHADER, GenFS(w, pass & 1, pass < 2 || pass == 4, kAlfaPre, pass == 4 ? 25 : 17));
        g_curPsHash = keepHash; std::fprintf(stderr, "[shaders] paquete del juego: %zu shaders de pixeles guardados x2 en %s\n", ps.size(), dir); }
#else
    (void)type; (void)src;
#endif
}
// 29HZ: precompilar en segundo plano los shaders de pixeles del paquete del juego (disco1/data/Shaders/shaderpackage.sdp, 241 .pso).
// Los de pixeles que usa el juego son esos mismos tal cual (prueba en el PC: 50 de 51); los de vertices no (el D3D del juego reescribe
// sus vfetch segun la declaracion de vertices), esos solo se conocen jugando. Cada fotograma, si el hilo de los shaders tiene poco
// encargado, se genera el GLSL del siguiente (primero todos sin la variante sin descarte, luego con ella) y se le pasa a dkgl.
// Solo con deko3d (la cache DKSH de la SD). OBLIVION_SHPRE=0 lo quita.
// 30DI: mientras se juega (OBLIVION_SHPRE_DIBUJOS o mas dibujos por fotograma) solo compila el OBLIVION_SHPRE_JUEGO % del tiempo
// (5; 100 = como antes, 0 = nada); en menus y cargas, como antes. Ver ritmo_shaders.h.
// 29IB: tirones vistos desde el motor: fotograma de mas de 150 ms con el desglose de las texturas nuevas (descomponer y ordenar los
// bloques DXT, comprobar los niveles de detalle, decodificar pixel a pixel los demas formatos, subir) y cuanto paso el hilo de la GPU
// trabajando o esperando a que el juego le mande comandos (si espera, el lento es el hilo del juego). Hasta 300 lineas.
void TironGl()
{
    static auto last = RClk::now(); static double l[6] = {}; static long ln = 0, lnd = 0; static uint64_t lb = 0; static int nLog = 0; static uint32_t fr = 0;
    const auto now = RClk::now(); fr++;
    const double ms = std::chrono::duration<double, std::milli>(now - last).count(); last = now;
    const double c[6] = {g_tbDxt, g_tbChk, g_tbTexel, g_tbUp, g_sHash, ::GpuRingBusyMsPub()};
    double room = 0, blk = 0; long nb = 0;
#ifdef __SWITCH__
    { static double lr = 0, lk = 0; static long lnb = 0; room = ::DkBlockMs(0) - lr; blk = ::DkBlockMs(1) - lk; nb = (long)::DkBlockMs(2) - lnb; lr += room; lk += blk; lnb += nb; }
#endif
    static const double umbralTiron = [] { const char* e = std::getenv("OBLIVION_TIRON_MS"); return e && std::atoi(e) >= 40 ? std::atof(e) : 70.0; }();   // 30BF; 30BH: 70 (antes 150)
    if (ms > umbralTiron && fr > 30 && nLog < 300)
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
        std::vector<unsigned char> d; ps = PackagePS(&d);
        std::fprintf(stderr, "[shaders] paquete del juego: %zu shaders de pixeles para precompilar (%s)\n", ps.size(), d.empty() ? "no se pudo leer" : "en segundo plano");
        if (!ps.empty()) state = 1;
        return;
    }
    // 30DI: dibujos de este fotograma (g_nDrawGL solo crece; g_nDraws se pone a cero en cada resolve, no sirve)
    static RitmoJugando ritmo; static long dibAntes = g_nDrawGL; static int nRitmo = 0;
    static const long umbralDib = [] { const char* e = std::getenv("OBLIVION_SHPRE_DIBUJOS"); return e && *e ? std::atol(e) : 100L; }();
    static const int pct = [] { const char* e = std::getenv("OBLIVION_SHPRE_JUEGO"); return e && *e ? std::atoi(e) : 5; }();
    const long dib = g_nDrawGL - dibAntes; dibAntes = g_nDrawGL;
    if (ritmo.Paso(dib, umbralDib) && nRitmo < 40) { nRitmo++; std::fprintf(stderr, "[shaders] ritmo: %s, dibujos %ld, revisados %d de %d\n", ritmo.jugando ? "jugando" : "menu", dib, fed, (int)ps.size() * 5); }
    if (++frames < 600) return;   // no durante el arranque y la primera carga
    double msUltimo = 0, msDesdeFin = 0; ::dkgl::PrecompileRitmo(msUltimo, msDesdeFin);
    if (!RitmoPuedeEncargar(ritmo.jugando, ::dkgl::PrecompileQueued(), msUltimo, msDesdeFin, pct)) return;
    const uint32_t keepHash = g_curPsHash;
    for (int k = 0; k < 4 && state == 1; k++)
    {
        const std::string src = GenFS(ps[next], pass & 1, pass < 2 || pass == 4, kAlfaPre, pass == 4 ? 25 : 17);   // 30AN: primero las variantes sin fsw (casi todas), luego las otras
        fed++; const bool sobra = pass == 4 && src.find("//PROFPRONTO") == std::string::npos;   // 30CH: quinta pasada: los que llevan discard, con la prueba temprana
        if (++next == ps.size()) { next = 0; if (++pass == 5) state = 2; }
        if (sobra) continue;
        if (::dkgl::Precompile(GL_FRAGMENT_SHADER, src)) break;
    }
    g_curPsHash = keepHash;
    if (state == 2 || fed % 100 == 0) ::dkgl::PrecompileReport((int)ps.size() * 5, fed);
#endif
}

static bool VsZClip(uint32_t vte, const uint32_t* regs)   // 29CP (vM.z)
{
    static const bool zc = [] { const char* e = std::getenv("OBLIVION_ZCLIP"); return !(e && std::atoi(e) == 0); }();
    return zc && (vte & 0x400) && !(vte & 0x100) && !(vte & 0x200) && !(regs[0x2204] & 0x10000u);
}
// 30FV: el valor de casi todos los dibujos 3D (VTE 0x43F y los dos recortes puestos): variante con esas tres cosas fijas. Todas las
// pasadas de un objeto cumplen lo mismo, asi que usan la misma variante (29DW: profundidad igual)
static bool Vs3D(const uint32_t* regs, bool clip) { return (VsCorto() & 4) && regs[0x2206] == 0x43F && clip && VsZClip(0x43F, regs); }
VsObj& GetVS(const std::vector<uint32_t>& vs, bool d3 = false)
{
    uint64_t key = ((uint64_t)HashSh(vs) << 32) | (uint32_t)vs.size() | (d3 ? 0x80000000u : 0u);
    if (VsObj* pv = g_aVs.Busca(key)) return *pv;
    VsObj& V = g_vsObjs[key];
    V.key = key; V.hash = HashV(vs);
    Gen g;
    V.src = GenVS(vs, g);
    V.rigido = CajaRigido(V.src);   // 30GI
    if (d3)
    {
        auto pon = [&](const char* a, const char* b) { const size_t q = V.src.find(a); if (q != std::string::npos) V.src.replace(q, std::strlen(a), b); };
        pon("uint vte = vM.x;", "const uint vte = 0x43Fu;");
        pon("vM.y != 0u ? w - 0.1 : 1.0", "w - 0.1");
        pon("vM.z != 0u ? oP.z : 1.0", "oP.z");
        pon("vM.z != 0u ? oP.w - oP.z : 1.0", "oP.w - oP.z");
    }
#ifndef __SWITCH__
    if (V.hash == 0xC30D4280u) { V.src.insert(V.src.find('\n') + 1, "#extension GL_ARB_gpu_shader5 : enable\ninvariant gl_Position;\n"); for (size_t q = 0; (q = V.src.find("  vec4 oP = ", q)) != std::string::npos; q += 20) V.src.insert(q + 2, "precise "); }   // 30CI: dos programas distintos tienen que dar la misma posicion (en la Switch el de vertices se compila una sola vez)
#endif
    {   // 29CR: que constantes lee el shader (vC[N]); con direccionamiento relativo (vC[(N+a0)&255]) se copian todas
        bool used[256] = {}; bool rel = false; size_t p = 0;
        while ((p = V.src.find("vC[", p)) != std::string::npos)
        {
            p += 3;
            if (p < V.src.size() && std::isdigit((unsigned char)V.src[p]))
            {
                int n = 0; size_t q = p; while (q < V.src.size() && std::isdigit((unsigned char)V.src[q])) n = n * 10 + (V.src[q++] - '0');
                if (q < V.src.size() && V.src[q] == ']' && n < 256) used[n] = true;
                else if (!(n == 256 && p >= 8 && V.src.compare(p - 8, 5, "vec4 ") == 0)) rel = true;   // 30GX: «vec4 vC[256]» es la declaracion; contaba como acceso relativo y se copiaban siempre los 4 KB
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
    V.attrs = g.attrs; V.pos = g.pos; V.hayPos = g.hayPos; V.posSwz = g.posSwz;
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

static struct { bool noAT, noSw; uint32_t alfa; int capa; Prog* P; } g_ultVar;   // 30CI: variante del ultimo dibujo
static const Prog* g_capaAct = nullptr;   // 30CG: el dibujo actual usa la variante de capa del suelo
Prog& GetProg(const std::vector<uint32_t>& ps, VsObj* V = nullptr, bool noAT = false, bool noSw = false, uint32_t alfa = kAlfaGen, int capa = 0)
{
    uint64_t key = ((uint64_t)HashSh(ps) << 32) | (uint32_t)ps.size();
    if (V) key ^= V->key * 0x9E3779B97F4A7C15ull + 0x5851F42D4C957F2Dull;
    if (noSw) key ^= 0x5E1ECC1070000B5Dull;   // 30AN: variante sin fsw
    if (noAT) key ^= 0xA17E57D15CA2D000ull;   // 29EX: variante sin discard
    if (alfa != kAlfaGen) key ^= (noAT ? 33 : alfa + 1) * 0xC2B2AE3D27D4EB4Full;   // 30CF: prueba de alfa fija
    if (capa) key ^= (uint64_t)capa * 0x71C3A55E90D2B64Full;   // 30CG: capas del suelo
    if (Prog* pp = g_aProgs.Busca(key)) return *pp;
    Prog& P = g_progs[key];
    auto t0 = RClk::now();
    std::string src = g_interp ? BuildFS() : GenFS(ps, noAT, noSw, alfa, capa);
    P.kill = src.find("killed = true") != std::string::npos;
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
            P.cTrozos = 0; for (int i = 0; i < 256; i++) if (used[i]) P.cTrozos |= 1ull << (i >> 2);   // 30CB: en trozos de 4 constantes
            for (int i = 0; i < 256; ) { if (!used[i]) { i++; continue; } int j = i; while (j < 256 && used[j]) j++; P.cRanges.push_back({i, j}); i = j; }
        }
    }
    if (g_repActivo && P.cAll) ::RepdibMascaraPS(&P, src);   // 30EY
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
                 std::chrono::duration<double, std::milli>(RClk::now() - t0).count());
    return P;
}

// Destino principal (color y profundidad) al tamano de salida. 30AW: se rehace si cambia (automatico: al poner o quitar la base).
static void MainTargetAlloc()
{
    const GLsizei mw = DimW(FBW, g_outK), mh = DimH(FBH, g_outK);
    glBindTexture(GL_TEXTURE_2D, g_colorTex);
    glTexImage2D(GL_TEXTURE_2D, 0, g_hdr ? GL_RGBA16F : GL_RGBA16, mw, mh, 0, GL_RGBA, g_hdr ? GL_FLOAT : GL_UNSIGNED_SHORT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, g_depthTex);
    // 24CD: profundidad + stencil (el agua usa el stencil para mezclarse una sola vez por pixel). OBLIVION_STENCIL=0 lo quita.
    if (kStencil) glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH32F_STENCIL8, mw, mh, 0, GL_DEPTH_STENCIL, GL_FLOAT_32_UNSIGNED_INT_24_8_REV, nullptr);
    else glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT32F, mw, mh, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
}
// Entre fotogramas: cambia el tamano de salida. Las copias ya hechas conservan su escala (RT::k) y siguen sirviendo como texturas.
static void OutTick()
{
    const float k = OutWant();
    if (k == g_outK) return;
#ifdef __SWITCH__
    if (::dkc::Enabled() && !::dkc::SetOutput(k > 1.0f ? 1920 : 1280, k > 1.0f ? 1080 : 720)) return;
#endif
    PpHaz(true); PcHaz();   // 30BT
    g_outK = g_segK = k; g_resCur = false; g_resNew = true; if (g_resDyn) g_resS = std::max(g_resMin, 0.75f);
    g_texGen++;
    MainTargetAlloc();
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_colorTex, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, kStencil ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, g_depthTex, 0);
    ScissorOff(); glColorMask(1, 1, 1, 1); g_gc.colorMask = 15; glClearColor(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT);
    std::fprintf(stderr, "[gl] salida cambiada a %dx%d (fotograma %u)\n", k > 1.0f ? 1920 : 1280, k > 1.0f ? 1080 : 720, g_frameNo);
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
    g_outK = g_segK = OutWant(); if (g_outK != 1.0f) std::fprintf(stderr, "[gl] salida a 1920x1080 (destino de %dx%d)\n", DimW(FBW, g_outK), DimH(FBH, g_outK));
    glGenTextures(1, &g_colorTex); glGenTextures(1, &g_depthTex); MainTargetAlloc();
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
        else { int p = std::atoi(e); if (p >= 40 && p < 100) { g_resS = p / 100.0f; std::fprintf(stderr, "[gl] escena 3D al %d %% de resolucion (%dx%d)\n", p, DimW(FBW, g_segK, g_resS), DimH(FBH, g_segK, g_resS)); } }
    }
    glViewport(0, 0, DimW(FBW, g_outK), DimH(FBH, g_outK));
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

static void TexDesglose(unsigned fr)   // 30GS: al acabar cada fotograma
{
    static auto last = RClk::now(); const auto now = RClk::now();
    const double ms = std::chrono::duration<double, std::milli>(now - last).count(); last = now;
    enum { HUE, GPU, DIB, RES, VERT, SHAD, V_ANILLO, V_OTRAS, PRES, IMG, LECT, COLA, NC };
    static double l[NC] = {};
    double c[NC] = {};
    c[HUE] = g_sHash; ::GpuDesMs(c[GPU], c[DIB]); c[RES] = g_msResolve; c[VERT] = g_msVert;
#ifdef __SWITCH__
    ::DkDesMs(c + SHAD);   // shaders y esperas a la GPU (7 valores)
#endif
    double d[NC]; for (int k = 0; k < NC; k++) { d[k] = c[k] >= l[k] ? c[k] - l[k] : c[k]; l[k] = c[k]; }   // (las esperas se ponen a cero cada 120 fotogramas)
    static int nLog = 0;
    if (ms > td::Umbral() && td::subidas > 20 && nLog < 100)
    {
        nLog++;
        double tot = 0, dxt = 0, chk = 0, px = 0, up = 0;
        for (const TdTex& x : g_tdTex) { tot += x.ms; dxt += x.dxt; chk += x.chk; px += x.px; up += x.up; }
        std::fprintf(stderr, "[texdes] fot %u: %.1f ms = esperando al juego %.1f + hilo de la GPU %.1f (dibujos %.1f, resto %.1f)\n", fr, ms, ms - d[GPU], d[GPU], d[DIB], d[GPU] - d[DIB]);
        std::fprintf(stderr, "[texdes]   texturas nuevas %zu (%ld subidas): %.1f ms = sacar niveles %.1f (%ld) + comprobar %.1f (%ld, %ld con 1/8) + pixel a pixel %.1f + subir %.1f + otros %.1f; huellas %.1f\n",
                     g_tdTex.size(), td::subidas, tot, dxt, td::niveles, chk, td::comprobados, g_mipCortas, px, up, tot - dxt - chk - px - up, d[HUE]);
        std::fprintf(stderr, "[texdes]   dentro de subir: crear imagen %.1f (%ld), reservar memoria e iniciar %.1f (%ld), copiar %.1f (%ld), ordenes y barreras %.1f; aparte, descriptores %.1f (%ld)\n",
                     td::ms[td::IMAGEN], td::veces[td::IMAGEN], td::ms[td::MEMORIA], td::veces[td::MEMORIA], td::ms[td::COPIA], td::veces[td::COPIA], td::ms[td::ORDENES], td::ms[td::DESCR], td::veces[td::DESCR]);
        std::fprintf(stderr, "[texdes]   resto de los dibujos %.1f (shaders %.1f, vertices %.1f); resolves %.1f; esperas a la GPU: anillo %.1f, otras vallas %.1f, presentar %.1f, imagen %.1f, lecturas %.1f, cola %.1f\n",
                     d[DIB] - tot - d[HUE], d[SHAD], d[VERT], d[RES], d[V_ANILLO], d[V_OTRAS], d[PRES], d[IMG], d[LECT], d[COLA]);
        std::sort(g_tdTex.begin(), g_tdTex.end(), [](const TdTex& a, const TdTex& b) { return a.ms > b.ms; });
        for (size_t i = 0; i < g_tdTex.size() && i < 8; i++)
        {
            const TdTex& x = g_tdTex[i];
            std::fprintf(stderr, "[texdes]   %zu: %ux%u fmt %u, %ld niveles: %.2f ms (sacar %.2f, comprobar %.2f, pixel %.2f, subir %.2f)\n", i + 1, x.w, x.h, x.fmt, x.subs, x.ms, x.dxt, x.chk, x.px, x.up);
        }
    }
    g_tdTex.clear(); td::subidas = td::niveles = td::comprobados = 0; g_mipCortas = 0;
    for (int k = 0; k < td::N; k++) { td::ms[k] = 0; td::veces[k] = 0; }
}
void FrameStart()
{
    if (!g_ok) return;
    if (GpuLigeroVer() && g_frameNo % 600 == 599)
        std::fprintf(stderr, "[rtfase] copias con fase %ld; miradas %ld, la entera habria cambiado %ld, tarde %ld; copias grandes enteras %ld, liberadas %ld, de mas %ld\n", g_rtfCopias, g_rtfMiradas, g_rtfCambios, g_rtfTarde, g_rtfEnteras, g_rtfLib, g_rtfDeMas);
    if (GpuLigeroVer() && g_frameNo % 600 == 599)
        std::fprintf(stderr, "[gpuligero] vertices: %ld saltos de huella, %ld tarde; 30GK: atajos %ld, %ld mal; indices de hierba %ld, %ld mal\n", g_ligVb.saltos, g_ligVb.tarde, g_atajoVer, g_atajoMal, g_hbVer, g_hbMal);
    if (GpuLigeroVer() && g_frameNo % 600 == 599)
        std::fprintf(stderr, "[gpuligero] tex: %ld saltos, %ld tarde (%ld vistas, max %u fot); indices: %ld saltos, %ld tarde (%ld vistas, max %u fot)\n",
                     g_ligTex.saltos, g_ligTex.tarde, g_ligTex.vistos, g_ligTex.maxFot, g_ligIdx.saltos, g_ligIdx.tarde, g_ligIdx.vistos, g_ligIdx.maxFot);
    {   // 24CM diagnostico: OBLIVION_RTPEEK=dir,dir: cada 60 fotogramas lee de la GPU el primer texel de esas copias
        static const char* pk = std::getenv("OBLIVION_RTPEEK");
        if (pk && g_frameNo % 60 == 0)
        {
            std::string all(pk); size_t a = 0;
            if (all == "brillo")
            {   // 30DV: media real de cada copia pequena, para compararla con la que calcula el juego
                a = all.size();
                for (auto& kv : g_rt)
                {
                    RT& r = kv.second; if (r.h > 160 || r.w > 320) continue;
                    std::vector<float> t((size_t)r.w * r.h * 4); const GLuint nt = NativeTex(r); glBindTexture(GL_TEXTURE_2D, nt); glPixelStorei(GL_PACK_ALIGNMENT, 1); glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, t.data());
                    double s = 0; size_t n = 0; for (size_t i = 0; i < t.size(); i += 4) if (t[i + 3] != 0 || t[i] != 0) { s += t[i + 1]; n++; }
                    std::fprintf(stderr, "[brillo] f %u %08X %ux%u fmt %u: media %.4f de %zu, primero %.4f\n", (unsigned)g_frameNo, kv.first, r.w, r.h, r.fmt, n ? s / n : 0.0, n, t[1]);
                }
            }
            while (a < all.size())
            {
                size_t b = all.find(',', a); if (b == std::string::npos) b = all.size();
                uint32_t ad = Phys((uint32_t)std::strtoul(all.substr(a, b - a).c_str(), nullptr, 16)); a = b + 1;
                auto it = g_rt.find(ad);
                if (it == g_rt.end()) { std::fprintf(stderr, "[rtpeek] %08X: no hay copia en la GPU\n", ad); continue; }
                RT& r = it->second; std::vector<float> tmp((size_t)r.w * r.h * 4);
                const GLuint nt = NativeTex(r); glBindTexture(GL_TEXTURE_2D, nt); glPixelStorei(GL_PACK_ALIGNMENT, 1); glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, tmp.data());
                std::fprintf(stderr, "[rtpeek] %08X %ux%u fmt %u: %g %g %g %g | %g %g %g %g\n", ad, r.w, r.h, r.fmt, tmp[0], tmp[1], tmp[2], tmp[3], tmp[4], tmp[5], tmp[6], tmp[7]);
            }
        }
    }
    if (td::On()) TexDesglose(g_frameNo);   // 30GS
    g_frameNo++;
    if (g_tapModo || g_aguaModo) TapRecoge();   // 30DJ, 30GL
    EvictTextures();
    g_resNew = true;   // 29EL: cada fotograma empieza un tramo nuevo
    OutTick();   // 30AW
    {   // (prueba 29GI) OBLIVION_ESCALA_AZAR=1: escala distinta en cada fotograma, como la dinamica de la consola pero a lo bestia
        static const bool az = std::getenv("OBLIVION_ESCALA_AZAR") != nullptr;
        if (az) g_resS = 0.5f + 0.05f * (float)((g_frameNo * 2654435761u >> 16) % 11);
    }
    if (g_resDyn)
    {   // 29EN: resolucion dinamica. Cada 15 fotogramas mira cuantos envios lleva la GPU por detras (media movil) y que parte del
        // tiempo trabaja. Solo cambia entre fotogramas (las texturas no cambian). 30BA (control nuevo: ResControl):
        //  - baja un 5 % si la GPU va por detras (mas de 2 fotogramas); si sigue muy por detras tras dos bajadas, un 10 %.
        //  - sube un 5 % solo si con el tamano siguiente seguiria habiendo sitio (ocupacion prevista < 98 %) durante ~45 fotogramas.
        //  - 30GJ (OBLIVION_RES_ESTABLE): sube solo si lo previsto es <= 90 %, baja tambien con > 95,5 % sin retraso y no
        //    vuelve en ~20 s a la escala que no cupo.
        //  - 30GR (OBLIVION_RES_SALTO, parte de "estable"): atascada (mas de 2 por detras y > 95,5 % ocupada), mira cada fotograma y
        //    salta de una vez a la escala que cabe.
        //  - en cargas y menus sin escena (pocos dibujos o triangulos) no se toca: al volver a jugar sigue donde estaba.
        static int k = 0; static long d0 = 0, t0 = 0;
        static ResControl rc;
        static const bool estable = [] { const char* e = std::getenv("OBLIVION_RES_ESTABLE"); return !e || std::atoi(e) != 0; }();   // 30GJ
        static const bool salto = [] { const char* e = std::getenv("OBLIVION_RES_SALTO"); return !e || std::atoi(e) != 0; }();   // 30GR
        static const bool viejo = [] { const char* e = std::getenv("OBLIVION_DINVIEJA"); return e && std::atoi(e) != 0; }();   // el control de antes (comparar)
        rc.estable = estable; rc.salto = salto;
        {   // 30GR
            static long d1 = 0, t1 = 0;
            const double dib = (double)(g_nDrawGL - d1), tri = (double)(g_nTris - t1); d1 = g_nDrawGL; t1 = g_nTris;
            if (!viejo && !::g_abEscala.load(std::memory_order_relaxed))
            {
                const double pend = ::dkc::PendingEma(), busy = ::dkc::GpuBusyEma(), ms = ::dkc::GpuMsRecent();
                const float ns = rc.Salto(g_resS, g_resMin, pend, busy, ms, dib, tri);
                if (ns != g_resS)
                {
                    static int nl = 0; if (nl++ < 60 || nl % 50 == 0) std::fprintf(stderr, "[gl] resolucion dinamica: salto %d -> %d %% (GPU %.1f ms, %.1f fotogramas por detras, ocupada %.0f %%)\n", (int)(g_resS * 100 + 0.5f), (int)(ns * 100 + 0.5f), ms, pend, busy * 100);
                    g_resS = ns; k = 0; d0 = g_nDrawGL; t0 = g_nTris;
                }
            }
        }
        if (++k >= 15)
        {
            const double dib = (double)(g_nDrawGL - d0) / k, tri = (double)(g_nTris - t0) / k; d0 = g_nDrawGL; t0 = g_nTris; k = 0;
            const double pend = ::dkc::PendingEma(), busy = ::dkc::GpuBusyEma();   // 29GW: si la GPU esta parada (espera a la pantalla), no es el limite
            float ns = g_resS;
            if (const int fx = ::g_abEscala.load(std::memory_order_relaxed)) ns = fx / 100.0f;
            else if (!viejo) ns = rc.Paso(g_resS, g_resMin, pend, busy, dib, tri);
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
    static auto tFps = RClk::now();
    static long lvs = 0, lvt = 0;
    static double l0 = 0, l1 = 0, l2 = 0, l3 = 0, l4 = 0, l5 = 0, l6 = 0, l7 = 0; static long ln = 0, lt = 0; static double m0 = 0, m1 = 0, m2 = 0, m3 = 0, m4 = 0, m6 = 0; static long m5 = 0, m7 = 0, m8 = 0;
    QFrame();
    if (frames % 120 == 0)
    {
        QReport(frames ? 120 : 0);
        std::fprintf(stderr, "[gl] ultimos 120 fotogramas, por fotograma: vertices %.1f ms, geometria->bufer %.1f ms, estado/texturas %.1f ms, envio (glDraw) %.1f ms, textura %.1f ms, volcado del frontbuffer %.1f ms, resolves %.1f ms; %ld dibujos, %ld triangulos; %zu texturas (%zu MB); estado desglosado: programa %.1f, constantes %.1f, texturas %.1f (comprobar contenido %.1f ms en %ld texturas, leer registros %.1f), salida %.1f ms; resolves descartados por tamano %ld, por cambio de contenido %ld; %.1f fps; vertices en la GPU en %ld dibujos; planos de video usados %ld\n",
                     (g_msVert - l0) / 120, (g_msGeom - l1) / 120, (g_msState - l2) / 120, (g_msSubmit - l3) / 120, (g_msTex - l4) / 120, (g_msFlush - l5) / 120, (g_msResolve - l6) / 120, (g_nDrawGL - ln) / 120, (g_nTris - lt) / 120, g_tex.size(), g_texMem >> 20, (g_sProg - m0) / 120, (g_sUbo - m1) / 120, (g_sTex - m2) / 120, (g_sHash - m4) / 120, (g_nHash - m5) / 120, (g_sLoad - m6) / 120, (g_sOut - m3) / 120, g_nDropSize - m7, g_nDropHash - m8,
                     120.0 / std::max(1e-6, std::chrono::duration<double>(RClk::now() - tFps).count()), (g_nVsGpu - lvs) / 120, g_nVideoTex - lvt);
        { static double f0 = 0, w0 = 0; static long u0 = 0, h0 = 0, hl0 = 0, mh0 = 0;
          std::fprintf(stderr, "[estado] texturas por fotograma: %.0f usadas, %.0f por la cache (%.0f de la tabla del fotograma), %.0f busquedas del HUD; buscar %.2f ms, modos y uniform %.2f ms\n",
                       (g_nTexUsed - u0) / 120.0, (g_nUnitHit - h0) / 120.0, (g_nMapHit - mh0) / 120.0, (g_nHudLook - hl0) / 120.0, (g_sFind - f0) / 120, (g_sSwz - w0) / 120);
          f0 = g_sFind; w0 = g_sSwz; u0 = g_nTexUsed; h0 = g_nUnitHit; hl0 = g_nHudLook; mh0 = g_nMapHit; }
        { static double pw = 0, pc = 0, pr = 0, pm = 0; std::fprintf(stderr, "[gl] presentacion por fotograma: lectura %.1f ms, espera a la GPU %.1f ms, mapeo %.1f ms, copia %.1f ms\n", (g_msPresRead - pr) / 120, (g_msPresWait - pw) / 120, (g_msPresMap - pm) / 120, (g_msPresCopy - pc) / 120); pw = g_msPresWait; pc = g_msPresCopy; pr = g_msPresRead; pm = g_msPresMap; }
        lvs = g_nVsGpu; lvt = g_nVideoTex;
        if (g_idxMap) { static long h0 = 0, m0 = 0; std::fprintf(stderr, "[gl] cache de indices (120 fotogramas): %ld aciertos, %ld guardados; %zu entradas, %zu de %zu MB en la GPU; cambiantes %ld, vaciados %ld, llena %ld\n",
                             g_idxHit - h0, g_idxMiss - m0, g_idxCache.size(), g_idxOff >> 20, g_idxCap >> 20, g_idxDynN, g_idxReset, g_idxFull); h0 = g_idxHit; m0 = g_idxMiss; }
        tFps = RClk::now();
        m0 = g_sProg; m1 = g_sUbo; m2 = g_sTex; m3 = g_sOut; m4 = g_sHash; m5 = g_nHash; m6 = g_sLoad; m7 = g_nDropSize; m8 = g_nDropHash;
        {   static long a0 = 0, a1 = 0, a2[8] = {}, a3 = 0;
            std::fprintf(stderr, "[vbzona] 120 fotogramas: %ld dibujos con vertices en la GPU, %ld a la zona fija; rechazos: rango %ld, pequenos %ld, memoria %ld, cambiantes %ld, copia de bloqueo encima %ld, llena %ld, otros %ld; cambios de textura de vertices %ld (%.1f por fotograma); total cambios sin bloqueo: %ld vistos por la muestra, %ld no vistos\n",
                         g_vbaDraw - a0, g_vbaOk - a1, g_vbaNo[0] - a2[0], g_vbaNo[1] - a2[1], g_vbaNo[2] - a2[2], g_vbaNo[3] - a2[3], g_vbaNo[4] - a2[4], g_vbaNo[5] - a2[5], g_vbaNo[6] - a2[6], g_vbaTbo - a3, (g_vbaTbo - a3) / 120.0, g_vbPSamp, g_vbPBad);
            {   static double b[6] = {}; static long cb0 = 0;
                std::fprintf(stderr, "[vbzona] PrepVS por fotograma: constantes %.2f ms (%.0f KB), zona %.2f, anillo y resto %.2f; HudGeoCheck %.2f ms\n",
                             (g_pvT[0] - b[0]) / 120, (g_pvCB - cb0) / 120.0 / 1024, (g_pvT[1] - b[1]) / 120, (g_pvT[2] - b[2]) / 120, (g_pvT[3] - b[3]) / 120);
                for (int k = 0; k < 6; k++) b[k] = g_pvT[k]; cb0 = g_pvCB; }
            a0 = g_vbaDraw; a1 = g_vbaOk; for (int k = 0; k < 8; k++) a2[k] = g_vbaNo[k]; a3 = g_vbaTbo; }
        l0 = g_msVert; l1 = g_msGeom; l2 = g_msState; l3 = g_msSubmit; l4 = g_msTex; l5 = g_msFlush; l6 = g_msResolve; ln = g_nDrawGL; lt = g_nTris;
    }
    ++frames;
    {   // 22AM: momento del primer fotograma "de escena" (150 dibujos o mas), para los volcados de diagnostico
        static long lastN = 0;
        if (g_nDrawGL - lastN >= 150 && g_sceneT0.time_since_epoch().count() == 0) g_sceneT0 = RClk::now();
        lastN = g_nDrawGL;
    }
    PcHaz();
    {   // 30BT (medida)
        static uint32_t lf = 0; static long a[8] = {};
        if (g_frameNo - lf >= 600) { lf = g_frameNo; std::fprintf(stderr, "[menos] 600 fotogramas: %ld rectangulos como borrado, %ld borrados de color ahorrados (%ld hechos tarde), %ld sin borrado final, %ld imagenes directas a la pantalla (%ld leidas tarde), %ld sombras sin copia (%ld devueltas)\n",
            g_mnN[0] - a[0], g_mnN[1] - a[1], g_mnN[2] - a[2], g_mnN[3] - a[3], g_mnN[4] - a[4], g_mnN[7] - a[7], g_mnN[5] - a[5], g_mnN[6] - a[6]); for (int i = 0; i < 8; i++) a[i] = g_mnN[i]; }
    }
    const bool yaBorra = (kMenos & 4) && g_juegoBorra; g_juegoBorra = false;
    if (yaBorra) { g_mnN[3]++; return; }
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    glDepthMask(GL_TRUE); g_gc.depthMask = 1;
    ScissorOff();
    if (kStencil) { glStencilMaskSeparate(GL_FRONT_AND_BACK, 0xFF); g_gc.stencilKey = ~0ull; }
    if (kMenos) { glClearDepth(1.0); glClearStencil(0); }   // 30BT: los borrados del juego cambian estos valores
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
    if (sh && g_shSwap && (g_esBorrado || (regs[0x2000] & 0x3FFF) == g_shPitch))   // (otra superficie, p. ej. las pasadas de 128x128, no continua ese dibujo)
    {   // 30BT
        auto it = g_rt.find(g_shSwap); g_shSwap = 0;
        if (!g_esBorrado && it != g_rt.end() && it->second.tex)
        {
            if (g_mnN[6]++ < 5) std::fprintf(stderr, "[menos] sombras: se sigue dibujando sin borrar (fotograma %u)\n", g_frameNo);
            if (!g_rtFbo2) glGenFramebuffers(1, &g_rtFbo2);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, g_rtFbo2); glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, it->second.tex, 0);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, g_shFbo); ScissorOff(); glBlitFramebuffer(0, 0, kShW, kShH, 0, 0, kShW, kShH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }
    }
    if (!sh) { PpHaz(true); PcHaz(); }   // 30BT: se va a dibujar encima
    glBindFramebuffer(GL_FRAMEBUFFER, sh ? g_shFbo : g_fbo);
    if (!sh && g_resNew)
    {   // 29EL: primer dibujo del tramo. 29EM: ademas de la prueba de profundidad, perspectiva real (PA_CL_VTE_CNTL: W en formato normal
        // y X/Y sin dividir = coordenadas de recorte). Los menus (vte 0x300, coordenadas de pantalla) usan profundidad y salian borrosos.
        const uint32_t vte = regs[0x2206], dc = regs[0x2200];
        // 29EN: los "borrados" con un rectangulo (profundidad SIEMPRE + escritura) no deciden: se dibujan a tamano completo (cubren
        // tambien la parte escalada) y decide el dibujo siguiente. La escena empezaba con uno y no se escalaba nunca.
        const bool clearLike = ((dc >> 4) & 7) == 7 && (dc & 4u);
        // 30AW: solo las superficies anchas (la escena, el posproceso a pantalla completa y los menus) van a la resolucion de salida
        g_segPitch = regs[0x2000] & 0x3FFF; g_segK = g_segPitch >= 1024 ? g_outK : 1.0f;
        if (clearLike) g_resCur = false;
        else { g_resNew = false; g_resCur = g_resS < 0.999f && (dc & 2u) != 0 && (vte & 0x400u) && !(vte & 0x100u); }
    }
    // en el destino de sombras el ancho se sigue normalizando con 1280 (1024 cabe) y el alto con 1024
    if (!sh && g_resCur) glViewport(0, 0, DimW(FBW, g_segK, g_resS), DimH(FBH, g_segK, g_resS));
    else if (sh) glViewport(0, 0, FBW, kShH);
    else glViewport(0, 0, DimW(FBW, g_segK), DimH(FBH, g_segK));
    g_tgtShadow = sh; g_tgtH = sh ? kShH : FBH;
}

struct UnitCache { uint32_t fc[6]; uint32_t frame, gen; GLuint id; bool mips, ok; Tex t; };
static UnitCache g_uc[16];
// 29IR: la cache por unidad solo acierta si el dibujo anterior uso la misma textura en la misma unidad (en la mazmorra de la consola,
// 360 de ~3000 texturas por fotograma); el resto se buscaba entero (LoadTex + FindRT + GetTexture). Ahora tambien una tabla por
// fotograma, por las 6 palabras de la constante de textura, con las mismas condiciones (mismo fotograma, sin cambios en las texturas:
// g_texGen). OBLIVION_TEXMAPA=0 la quita.
static TablaRec<UnitCache> g_fcMap; static Atajo<TablaRec<UnitCache>, 10> g_aFc{g_fcMap}; static uint32_t g_fcMapFrame = ~0u, g_fcMapGen = 0;
static const bool kTexMapa = [] { const char* e = std::getenv("OBLIVION_TEXMAPA"); return !(e && std::atoi(e) == 0); }();
static inline uint64_t FcKey(const uint32_t* f) { uint64_t h = 1469598103934665603ull; for (int k = 0; k < 6; k++) { h ^= f[k]; h *= 1099511628211ull; } return h; }
static long g_smallBad = 0, g_unitBad = 0;
static const bool kUnitCache = [] { const char* e = std::getenv("OBLIVION_TEXUNIDAD"); return !(e && std::atoi(e) == 0); }();
// modos de lectura de Xenos que aplica el shader (2 bits por canal): "con signo" solo en formatos de 8 bits por canal (los demas ya se
// suben con su valor real). OBLIVION_TEXSIGN=0 los quita.
static inline uint32_t TexModes(uint32_t sg, uint32_t fmt)
{
    static const bool on = [] { const char* e = std::getenv("OBLIVION_TEXSIGN"); return !(e && std::atoi(e) == 0); }();
    if (!on || !sg) return 0;
    const bool b8 = fmt == 2 || fmt == 6 || fmt == 10 || (fmt >= 18 && fmt <= 20) || fmt == 49 || (fmt >= 58 && fmt <= 60);
    if (!b8) for (int k = 0; k < 4; k++) if (((sg >> (2 * k)) & 3) == 1) sg &= ~(3u << (2 * k));
    return sg;
}
// 30CB (prueba, OBLIVION_CTEVERIF=1): cuando se reutiliza el bloque de constantes ya enlazado, ¿son de verdad las mismas que hay ahora?
static const bool g_cteVerif = std::getenv("OBLIVION_CTEVERIF") != nullptr; static uint32_t g_cteEnlazadas[1024];
static void CteVerif(const std::vector<std::pair<int, int>>& rg, bool todas, const uint32_t* c)
{
    static long n = 0, mal = 0; n++; bool ok = true;
    if (todas) ok = std::memcmp(g_cteEnlazadas, c, 4096) == 0;
    else for (const auto& r : rg) if (std::memcmp(g_cteEnlazadas + 4 * r.first, c + 4 * r.first, (size_t)(r.second - r.first) * 16)) ok = false;
    if (!ok && mal++ < 20) std::fprintf(stderr, "[cteverif] DISTINTAS en el dibujo %ld\n", n);
    if (n % 50000 == 1) std::fprintf(stderr, "[cteverif] %ld reutilizaciones comprobadas, %ld malas\n", n, mal);
}
// 30FG: con RB_MODECONTROL 5 (solo profundidad) la Xbox no ejecuta el shader de pixeles: ni prueba de alfa ni cobertura.
// Sin esto, el borrado de profundidad previo a las manos heredaba la prueba de alfa y se descartaba. OBLIVION_ALFAMODO5=1: como antes
static bool SinShaderPx(const uint32_t* regs)
{
    static const bool antes = [] { const char* e = std::getenv("OBLIVION_ALFAMODO5"); return e && std::atoi(e) == 1; }();
    return !antes && (regs[0x2208] & 7) == 5;
}
static bool PrepState(const uint32_t* regs, const std::vector<uint32_t>& ps, VsObj* V = nullptr)
{
    auto t0 = RClk::now();
    struct TS { RClk::time_point t; ~TS() { g_msState += std::chrono::duration<double, std::milli>(RClk::now() - t).count(); } } ts{t0};
    // shader y constantes
    auto lp = [&]() { auto n = RClk::now(); double d = std::chrono::duration<double, std::milli>(n - t0).count(); t0 = n; return d; };
    t0 = RClk::now();
    // 29EX: prueba de alfa (o alfa a cobertura con umbral) activa en este dibujo: si no, la variante del shader sin discard
    static const bool kAT = [] { const char* e = std::getenv("OBLIVION_ALPHATEST"); return !(e && std::atoi(e) == 0); }();
    static const bool kA2C = [] { const char* e = std::getenv("OBLIVION_A2C"); return !e || std::atof(e) > 0.0; }();
    static const bool kNoDisc = [] { const char* e = std::getenv("OBLIVION_SINDISCARD"); return !(e && std::atoi(e) == 0); }();
    static const bool kAlfaFija = [] { const char* e = std::getenv("OBLIVION_ALFAFIJA"); return !(e && std::atoi(e) == 0); }();   // 30CF
    const bool sinPx = SinShaderPx(regs);   // 30FG
    const uint32_t atBits = sinPx ? 0u : regs[0x2202] & 31u;
    const bool atSiempre = kAlfaFija && (atBits & 15u) == 15u;   // comparacion "siempre pasa": como si no hubiera prueba
    const bool atOn = kAT && (((atBits & 8u) && !atSiempre) || ((atBits & 16u) && kA2C));
    // 30AN: ¿alguna textura de este dibujo lleva modos de lectura (signo/desplazado/gamma)? Si no, la variante sin fsw. En la Switch el
    // orden de canales lo pone el descriptor de la textura; en OpenGL (PC) solo si ademas todas vienen en el orden normal.
    bool noSw = false; static const bool kSwzHw = [] { const char* e = std::getenv("OBLIVION_SWZHW"); return !(e && std::atoi(e) == 0); }();
    if (kSwzHw && !g_interp)
    {
        static std::unordered_map<uint64_t, uint32_t> usedBy; static Atajo<std::unordered_map<uint64_t, uint32_t>, 9> aUsed{usedBy};
        const uint64_t ku = ((uint64_t)HashSh(ps) << 32) | (uint32_t)ps.size(); uint32_t* pu = aUsed.Busca(ku);
        if (!pu) pu = &(usedBy[ku] = UsedTex(ps));
        noSw = true;
        for (uint32_t u = *pu & 0xFFFF; u && noSw; u &= u - 1)
        {
            const uint32_t* c = regs + 0x4800 + 6 * __builtin_ctz(u);
            if (TexModes((c[0] >> 2) & 0xFF, c[1] & 0x3F)) noSw = false;
#ifdef __SWITCH__
            static const bool kDeko = g_renderer.compare(0, 6, "deko3d") == 0; if (!kDeko && ((c[3] >> 1) & 0xFFF) != 0x688) noSw = false;
#else
            if (((c[3] >> 1) & 0xFFF) != 0x688) noSw = false;
#endif
        }
    }
    static const bool kCapas = [] { const char* e = std::getenv("OBLIVION_CAPAS"); return !(e && std::atoi(e) == 0); }();   // 30CG
    int capa = ::g_abHierba.load(std::memory_order_relaxed) == 1 ? 4 : 0; bool esCapa = false;   // 4 = (prueba A/B) sin nada de la 30CG
    if (!capa && kCapas && !atOn && !sinPx && !g_interp && regs[0x2201] == 0x07060706u)   // mezcla normal: con alfa 0 el destino no cambia
    {
        static std::unordered_map<uint64_t, bool> es; static Atajo<std::unordered_map<uint64_t, bool>, 9> aEs{es};
        const uint64_t k = ((uint64_t)HashSh(ps) << 32) | (uint32_t)ps.size(); const bool* f = aEs.Busca(k);
        if (f) esCapa = *f;
        else { const uint32_t h = g_curPsHash; esCapa = es[k] = GenFS(ps, true, true, kAlfaPre, true).find("float op = ") != std::string::npos; g_curPsHash = h; }
        if (esCapa) capa = 1;
    }
    {   // 30CH: capa += 16: lo nuevo de la 30CH; += 8: el dibujo compara profundidad sin escribirla y sin plantilla (prueba temprana)
        static const bool kPronto = [] { const char* e = std::getenv("OBLIVION_PROFPRONTO"); return !(e && std::atoi(e) == 0); }();
        const bool soloLee = !g_noZ && (regs[0x2200] & 7u) == 2u; const int ab = ::g_abHierba.load(std::memory_order_relaxed);
        if (ab == 0 && !g_interp && (atOn || esCapa)) { if (esCapa ? kPronto && soloLee : true) capa |= 16; if (kPronto && soloLee && !esCapa) capa |= 8; }
    }
    if (capa == 4 && !atOn) capa = 0;
    g_ultVar = {kNoDisc && !atOn, noSw, kAlfaFija && kAT && !g_interp ? atBits : kAlfaGen, capa, nullptr};
    Prog& P = GetProg(ps, V, kNoDisc && !atOn, noSw, kAlfaFija && kAT && !g_interp ? atBits : kAlfaGen, capa); g_ultVar.P = &P; g_capaAct = esCapa ? &P : nullptr;
    if (P.bad) { g_failWhy = "PrepState#1"; return false; }
    GcProg(P.id);
    if (g_interp)
    {
        uint32_t hsh = HashSh(ps);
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
        cbuf[1032] = on && !sinPx ? (regs[0x2202] & 0x1F) : 0u; cbuf[1033] = regs[0x210E]; cbuf[1034] = a2c > 0.f ? thb : 0u; cbuf[1035] = 0;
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
    size_t ro = SIZE_MAX; bool hecho = false;
    if (g_rapido && g_rings && kGlCache)
    {   // 30CB: copia sombra (lastCb) al dia solo en los trozos que el juego ha escrito desde el dibujo anterior; si ninguno de los que lee
        // el shader ha cambiado de verdad, vale el bloque ya enlazado. Si no, UNA copia de los registros al anillo. Antes: con los shaders de
        // luces (que leen todas) se copiaban 4 KB tres veces por dibujo.
        static bool ini = false; static uint64_t viejos = 0;   // viejos: trozos cambiados desde que se escribio el bloque enlazado
        uint64_t w = ini ? g_cteEscritas[1] : ~0ull; ini = true; g_cteEscritas[1] = 0;
        for (; w; w &= w - 1)
        {
            const int k = __builtin_ctzll(w); uint64_t a[8], b[8]; std::memcpy(a, lastCb + 16 * k, 64); std::memcpy(b, creg + 16 * k, 64);
            uint64_t x = 0; for (int i = 0; i < 8; i++) x |= a[i] ^ b[i];
            if (x) { std::memcpy(lastCb + 16 * k, b, 64); viejos |= 1ull << k; }
        }
        static uint32_t lastCola[12];
        bool igual = lastCbFrame == g_frameNo && lastCbBuf == g_ringPcb.Buf() && !(viejos & P.cTrozos) && std::memcmp(lastCola, cbuf + 1024, 48) == 0;
        for (int k = 0; k < 4 && igual; k++) if (P.cMask[k] & ~lastMask[k]) igual = false;
        if (igual) { nCbSame++; hecho = true; if (g_cteVerif) CteVerif(P.cRanges, P.cAll, creg); }
        else
        {
            uint8_t* dst = nullptr; ro = g_ringPcb.Reserve(sizeof cbuf, 256, &dst);
            if (ro != SIZE_MAX)
            {
                if (part) { for (const auto& r : P.cRanges) std::memcpy(dst + 16 * r.first, creg + 4 * r.first, (size_t)(r.second - r.first) * 16); std::memcpy(lastMask, P.cMask, sizeof lastMask); }
                else { std::memcpy(dst, creg, 4096); for (auto& m : lastMask) m = ~0ull; }
                std::memcpy(dst + 4096, cbuf + 1024, 48); std::memcpy(lastCola, cbuf + 1024, 48);
                glBindBufferRange(GL_UNIFORM_BUFFER, 0, g_ringPcb.Buf(), (GLintptr)ro, sizeof cbuf);
                viejos = 0; lastCbFrame = g_frameNo; lastCbBuf = g_ringPcb.Buf(); hecho = true;
                if (g_cteVerif) std::memcpy(g_cteEnlazadas, creg, 4096);
            }
            else lastCbFrame = 0xFFFFFFFFu;   // (anillo lleno: sigue por el camino de antes, que deja lo enlazado sin marcar)
        }
    }
    const bool rapidoFallo = g_rapido && g_rings && kGlCache && !hecho;
    if (!hecho) {
    if (!part) needFull();
    bool cbSame = !rapidoFallo && kGlCache && g_rings && lastCbFrame == g_frameNo && lastCbBuf == g_ringPcb.Buf() && std::memcmp(lastCb + 1024, cbuf + 1024, 12 * 4) == 0;
    if (cbSame)
    {
        for (int k = 0; k < 4; k++) if (P.cMask[k] & ~lastMask[k]) cbSame = false;   // el rango enlazado no tiene todas las que hacen falta
        if (cbSame && !part) cbSame = std::memcmp(lastCb, cbuf, 1024 * 4) == 0;
        else if (cbSame) for (const auto& r : P.cRanges) if (std::memcmp(lastCb + 4 * r.first, creg + 4 * r.first, (size_t)(r.second - r.first) * 16) != 0) { cbSame = false; break; }
    }
    if ((nCbTot & ((1u << 17) - 1)) == 0) std::fprintf(stderr, "[gl] constantes de pixeles reutilizadas en %llu de %llu dibujos\n", (unsigned long long)nCbSame, (unsigned long long)nCbTot);
    if (cbSame) { nCbSame++; ro = SIZE_MAX - 1; }
    else if (g_rings && !rapidoFallo)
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
    }
    g_sUbo += lp();
    // texturas
    // 29IR: antes se recorria el shader entero en cada dibujo; el programa depende del shader de pixeles, asi que se guarda en el.
    static const bool kUsedCache = [] { const char* e = std::getenv("OBLIVION_USADAS"); return !(e && std::atoi(e) == 0); }();
    if (!kUsedCache || !P.usedSet) { P.usedTex = UsedTex(ps); P.usedSet = true; }
    const uint32_t used = P.usedTex;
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
        bool uhit = kUnitCache && g_uc[i].ok && g_uc[i].frame == g_frameNo && g_uc[i].gen == g_texGen && std::memcmp(g_uc[i].fc, fcw, sizeof g_uc[i].fc) == 0;
        if (!uhit && kUnitCache && kTexMapa)
        {   // 29IR: tabla por fotograma
            if (g_fcMapFrame != g_frameNo || g_fcMapGen != g_texGen) { g_fcMap.clear(); g_aFc.Olvida(); g_fcMapFrame = g_frameNo; g_fcMapGen = g_texGen; }
            UnitCache* pf = g_aFc.Busca(FcKey(fcw));
            if (pf && std::memcmp(pf->fc, fcw, sizeof pf->fc) == 0) { g_uc[i] = *pf; uhit = true; g_nMapHit++; }
        }
        bool okT;
        if (uhit) { t = g_uc[i].t; okT = true; g_nUnitHit++; }
        else
        {
        auto tl0 = RClk::now();
        okT = LoadTex(regs, i, t);
        g_sLoad += std::chrono::duration<double, std::milli>(RClk::now() - tl0).count();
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
            if (kCarasLog && !g_caraRng.empty())
            {   // 30BH (medida): quien lee como textura las imagenes 256x256 que se vuelcan a memoria
                const uint32_t pa = Phys(t.base); auto it = g_caraRng.upper_bound(pa);
                if (it != g_caraRng.begin()) { --it; if (pa < it->first + it->second) { static std::map<uint64_t, int> vis; const uint32_t hp = HashV(ps); if (vis[((uint64_t)pa << 32) | hp]++ == 0) std::fprintf(stderr, "[caralog] LEIDA %08X (volcada %08X) %ux%u formato %u dim %u ranura %d ps %08X fotograma %u\n", pa, it->first, t.w, t.h, t.format, (fcw[5] >> 9) & 3, i, hp, g_frameNo); } }
            }
            GLuint id; bool mips = false;
            auto tf0 = RClk::now();
            if (uhit && V && V->hash == 0x9B2CC948u)
            {   // 29GI: en los dibujos del HUD se busca siempre la textura y se compara con la de la cache por unidad
                g_nHudLook++;
                id = FindRT(t); if (!id) { id = GetTexture(t); mips = g_lastMips; }
                if (id != g_uc[i].id && g_unitBad++ < 40) std::fprintf(stderr, "[textura] DISTINTA fotograma %u: unidad %d, cache %u, buena %u (%08X %ux%u)\n", g_frameNo, i, g_uc[i].id, id, t.base, (unsigned)t.w, (unsigned)t.h);
                g_uc[i].id = id; g_uc[i].mips = mips;
            }
            else if (uhit) { id = g_uc[i].id; mips = g_uc[i].mips; }
            else
            {
            if (g_texMem > (size_t)1500 * 1024 * 1024) { for (auto& e : g_tex) glDeleteTextures(1, &e.second.id); g_tex.clear(); g_aTex.Olvida(); g_texMem = 0; g_texGen++; }
            id = FindRT(t);
            if (!id) { id = GetTexture(t); mips = g_lastMips; }
            if (kUnitCache) { UnitCache& uc = g_uc[i]; std::memcpy(uc.fc, fcw, sizeof uc.fc); uc.frame = g_frameNo; uc.gen = g_texGen; uc.id = id; uc.mips = mips; uc.t = t; uc.ok = true;
                              if (kTexMapa) { if (g_fcMapFrame != g_frameNo || g_fcMapGen != g_texGen) { g_fcMap.clear(); g_aFc.Olvida(); g_fcMapFrame = g_frameNo; g_fcMapGen = g_texGen; } g_fcMap[FcKey(fcw)] = uc; } }
            }
            g_sFind += std::chrono::duration<double, std::milli>(RClk::now() - tf0).count(); g_nTexUsed++;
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
                swz[i] |= (GLint)(TexModes(t.sign, t.format) << 12);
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
    auto tsw0 = RClk::now();
    {   // 29ET: cuantas texturas usadas leen con el orden normal sin modos (esas se saltan fsw en el shader)
        static long nId = 0, nAll = 0;
        for (int i = 0; i < 16; i++) if (used & (1u << i)) { nAll++; if (swz[i] == 1672) nId++; }
        if (nAll > 0 && (nAll % 200000) < 16) { static long lastAll = -1; if (nAll / 200000 != lastAll) { lastAll = nAll / 200000; std::fprintf(stderr, "[gl] lecturas de textura sin swizzle ni modos: %ld de %ld (%.0f %%)\n", nId, nAll, 100.0 * nId / nAll); } }
    }
    {   // (30AN, medida) OBLIVION_SWZLOG=1: cada 300 fotogramas, que orden y modos de textura recibe cada shader de pixeles, por unidad
        static const bool kSl = std::getenv("OBLIVION_SWZLOG") != nullptr;
        if (kSl)
        {
            static std::map<std::pair<uint32_t, std::array<int, 5>>, long> h; static uint32_t lf = 0;
            h[{(uint32_t)HashV(ps), {swz[0], swz[1], swz[2], swz[3], swz[4]}}]++;
            if (g_frameNo - lf >= 300)
            {
                lf = g_frameNo; std::vector<std::pair<long, std::pair<uint32_t, std::array<int, 5>>>> v; for (auto& e : h) v.push_back({e.second, e.first}); std::sort(v.rbegin(), v.rend());
                for (size_t i = 0; i < v.size() && i < 24; i++) { auto& k = v[i].second; std::fprintf(stderr, "[swzlog] f%u ps %08X %ld dibujos: %05X %05X %05X %05X %05X; c6=%g %g\n", g_frameNo, k.first, v[i].first, k.second[0], k.second[1], k.second[2], k.second[3], k.second[4], F(regs[0x4400 + 24]), F(regs[0x4400 + 25])); }
                h.clear();
            }
        }
    }
    if (P.locSwz >= 0 && (!kGlCache || !P.swzSet || std::memcmp(P.lastSwz, swz, sizeof swz) != 0))
    {
        glUniform1iv(P.locSwz, 16, swz); std::memcpy(P.lastSwz, swz, sizeof swz); P.swzSet = true;
    }
    g_sSwz += std::chrono::duration<double, std::milli>(RClk::now() - tsw0).count();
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
            if (const float rs = g_resCur ? g_resS : 1.0f; !g_tgtShadow && (g_resCur || g_segK != 1.0f)) { x0 = (int)std::floor(x0 * KX(g_segK) * rs); y0 = (int)std::floor(y0 * KY(g_segK) * rs); x1 = DimW(x1, g_segK, rs); y1 = DimH(y1, g_segK, rs); }   // 29EL, 30AW
            g_scR[0] = x0; g_scR[1] = y0; g_scR[2] = x1 - x0; g_scR[3] = y1 - y0;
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

// 30BT: ¿es un rectangulo entero de un solo color y una sola profundidad que se escriben siempre? (asi borra la pantalla el juego: shader
// 8A78BDFF = color del vertice tal cual). Devuelve sus esquinas en coordenadas del juego.
static bool EsBorrado(const uint32_t* regs, const std::vector<uint32_t>& ps, const std::vector<const Vtx*>& v, float* q)
{
    if (!(kMenos & 1) || v.size() != 6 || HashV(ps) != 0x8A78BDFFu || g_noZ) return false;
    const uint32_t dc = regs[0x2200], bc = regs[0x2201], mode = regs[0x2208] & 7, cm = mode == 5 ? 0u : (regs[0x2104] & 15);
    if ((dc & 2) && ((dc >> 4) & 7) != 7) return false;                               // prueba de profundidad: solo SIEMPRE
    if (dc & 1) { const uint32_t zp = (dc >> 14) & 7; if (!kStencil || (dc & 0x80) || ((dc >> 8) & 7) != 7 || zp > 2) return false; }   // stencil: siempre; igual, cero o valor
    if (cm && bc && bc != 0x00010001u) return false;                                  // mezcla
    if (!SinShaderPx(regs) && (regs[0x2202] & 0x18u)) return false;                   // prueba de alfa / cobertura (30FG: no en modo 5)
    const Vtx& a = *v[0]; float x0 = a.x, x1 = a.x, y0 = a.y, y1 = a.y;
    for (const Vtx* p : v)
    {
        if (p->z != a.z || p->i[0].v[0] != a.i[0].v[0] || p->i[0].v[1] != a.i[0].v[1] || p->i[0].v[2] != a.i[0].v[2] || p->i[0].v[3] != a.i[0].v[3] || !std::isfinite(p->x + p->y + p->z)) return false;
        x0 = std::min(x0, p->x); x1 = std::max(x1, p->x); y0 = std::min(y0, p->y); y1 = std::max(y1, p->y);
    }
    if (!(x1 > x0 && y1 > y0) || a.z < 0.0f || a.z > 1.0f) return false;
    int vis[2] = {0, 0};
    for (int i = 0; i < 6; i++)
    {
        const bool dx = v[i]->x == x1, dy = v[i]->y == y1; if ((!dx && v[i]->x != x0) || (!dy && v[i]->y != y0)) return false;
        vis[i / 3] |= 1 << ((dx ? 1 : 0) | (dy ? 2 : 0));
    }
    auto falta = [](int m) { return m == 14 ? 0 : m == 13 ? 1 : m == 11 ? 2 : m == 7 ? 3 : -1; };   // la esquina que no toca cada triangulo
    if (falta(vis[0]) < 0 || falta(vis[1]) < 0 || (falta(vis[0]) ^ falta(vis[1])) != 3) return false;
    q[0] = x0; q[1] = y0; q[2] = x1; q[3] = y1; return true;
}
#include "caja_gl.h"   // 30GI
// Con el estado del dibujo ya puesto (PrepState: destino, recorte, mascaras), borra en vez de dibujar.
static void Borra(const uint32_t* regs, const Vtx& a, const float* q)
{
    const uint32_t dc = regs[0x2200], mode = regs[0x2208] & 7, cm = mode == 5 ? 0u : (regs[0x2104] & 15), rm = regs[0x210D];
    const float rs = g_resCur ? g_resS : 1.0f;
    const float sx = g_tgtShadow ? 1.0f : (float)DimW(FBW, g_segK, rs) / FBW, sy = g_tgtShadow ? 1.0f : (float)DimH(FBH, g_segK, rs) / FBH;
    // pixeles cuyo centro cae dentro, como el rectangulo dibujado
    int x0 = std::max(0, (int)std::ceil(q[0] * sx - 0.5f)), y0 = std::max(0, (int)std::ceil(q[1] * sy - 0.5f)), x1 = (int)std::ceil(q[2] * sx - 0.5f), y1 = (int)std::ceil(q[3] * sy - 0.5f);
    x1 = std::min(x1, g_tgtShadow ? kShW : DimW(FBW, g_segK, rs)); y1 = std::min(y1, g_tgtShadow ? kShH : DimH(FBH, g_segK, rs));
    if (g_scissorOn) { x0 = std::max(x0, g_scR[0]); y0 = std::max(y0, g_scR[1]); x1 = std::min(x1, g_scR[0] + g_scR[2]); y1 = std::min(y1, g_scR[1] + g_scR[3]); }
    g_mnN[0]++;
    if (x1 <= x0 || y1 <= y0) return;
    const bool zw = (dc & 6) == 6; const uint32_t zp = (dc >> 14) & 7; const bool sw = (dc & 1) && zp != 0;
    if (zw && !g_tgtShadow && q[2] >= 1023.0f && q[3] >= 599.0f && q[0] <= 0.0f && q[1] <= 0.0f) g_juegoBorra = true;
    if (cm && !zw && !sw && !g_tgtShadow && (kMenos & 2))
    {   // solo color: se deja pendiente por si lo siguiente lo tapa entero
        g_pc.on = true; g_pc.x = x0; g_pc.y = y0; g_pc.w = x1 - x0; g_pc.h = y1 - y0; g_pc.cm = cm; g_pc.gx = q[2]; g_pc.gy = q[3]; for (int j = 0; j < 4; j++) g_pc.c[j] = a.i[0].v[j] + 0.0f; return;
    }
    if (!g_scissorOn) { glEnable(GL_SCISSOR_TEST); g_scissorOn = true; }
    glScissor(x0, y0, x1 - x0, y1 - y0);
    GLbitfield m = 0;
    if (cm) { m |= GL_COLOR_BUFFER_BIT; glClearColor(a.i[0].v[0] + 0.0f, a.i[0].v[1] + 0.0f, a.i[0].v[2] + 0.0f, a.i[0].v[3] + 0.0f); }   // (+0: el alfa del juego es -0)
    if (zw) { m |= GL_DEPTH_BUFFER_BIT; glClearDepth(a.z); }
    if (sw) { m |= GL_STENCIL_BUFFER_BIT; glClearStencil(zp == 2 ? (GLint)(rm & 255) : 0); }
    if (m) glClear(m);
}
bool Draw(const uint32_t* regs, const std::vector<uint32_t>& ps, const std::vector<const Vtx*>& v3, int ni)
{
    const float tgtH = IsShadowTarget(regs) ? (float)kShH : (float)FBH;
    if (!g_ok || ps.size() > 4096 || v3.empty()) return false;
    auto t0 = RClk::now();
    auto lap = [&]() { auto n = RClk::now(); double d = std::chrono::duration<double, std::milli>(n - t0).count(); t0 = n; return d; };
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
    float rq[4]; const bool esB = EsBorrado(regs, ps, v3, rq);   // 30BT
    g_esBorrado = esB && (regs[0x2104] & 1) && (regs[0x2208] & 7) != 5 && rq[0] <= 0.0f && rq[1] <= 0.0f && rq[2] >= (float)kShW && rq[3] >= (float)kShH;   // (mapa de sombras entero)
    const bool prep = PrepState(regs, ps); g_esBorrado = false;
    if (!prep) return false;
#ifndef __SWITCH__
    static const bool kPru = std::getenv("OBLIVION_MENOSPRUEBA") != nullptr; static long nPru = 0;
    if (esB && kPru && nPru++ % 7 < 4)
    {   // 30BT (prueba, PC): cada borrado se hace de las dos maneras (en los dos ordenes) y se compara el destino entero, pixel a pixel
        const int W = g_tgtShadow ? kShW : DimW(FBW, g_outK), H = g_tgtShadow ? kShH : DimH(FBH, g_outK); const bool sc = g_scissorOn;
        static std::vector<float> c[2], z[2]; static std::vector<uint8_t> st[2];
        auto lee = [&](int i) { c[i].resize((size_t)W * H * 4); z[i].resize((size_t)W * H); st[i].assign((size_t)W * H, 0); glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glReadPixels(0, 0, W, H, GL_RGBA, GL_FLOAT, c[i].data()); glReadPixels(0, 0, W, H, GL_DEPTH_COMPONENT, GL_FLOAT, z[i].data()); if (!g_tgtShadow) glReadPixels(0, 0, W, H, 0x1901 /*GL_STENCIL_INDEX*/, GL_UNSIGNED_BYTE, st[i].data()); };
        auto dib = [&] { if (sc) { glEnable(GL_SCISSOR_TEST); g_scissorOn = true; glScissor(g_scR[0], g_scR[1], g_scR[2], g_scR[3]); } else ScissorOff();
            SetAttribs(stride, kMaxAttr); GcClip(false); glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(nv * stride * 4), g_vb.data(), GL_STREAM_DRAW); GcCull(0); glDrawArrays(GL_TRIANGLES, 0, (GLsizei)nv); };
        auto bor = [&] { if (sc) { glEnable(GL_SCISSOR_TEST); g_scissorOn = true; } else ScissorOff(); Borra(regs, *v3[0], rq); PcHaz(); };
        const bool primero = (nPru / 7) & 1;
        if (primero) { dib(); lee(0); bor(); lee(1); } else { bor(); lee(1); dib(); lee(0); }
        long dc = 0, dz = 0, ds = 0; float mx = 0; for (size_t i = 0; i < c[0].size(); i++) if (c[0][i] != c[1][i]) { dc++; mx = std::max(mx, std::fabs(c[0][i] - c[1][i])); }
        for (size_t i = 0; i < z[0].size(); i++) { dz += z[0][i] != z[1][i]; ds += st[0][i] != st[1][i]; }
        static long tot = 0, mal = 0; tot++; mal += (dc || dz || ds);
        if (tot < 20 || dc || dz || ds || tot % 100 == 0) std::fprintf(stderr, "[menosprueba] %ld comparados, %ld distintos | %dx%d rect (%.2f,%.2f)-(%.2f,%.2f) control %08X modo %u mascara %X, %s: color %ld (max %g) profundidad %ld plantilla %ld\n",
            tot, mal, W, H, rq[0], rq[1], rq[2], rq[3], regs[0x2200], regs[0x2208] & 7, regs[0x2104] & 15, primero ? "dibujo y borrado" : "borrado y dibujo", dc, mx, dz, ds);
        GLenum e = glGetError(); static int ne = 0; if (e && ne++ < 5) std::fprintf(stderr, "[menosprueba] error GL %04X\n", e);
        g_dirty = true; g_nDrawGL++; return true;
    }
#endif
    if (esB)
    {
        QBegin(); Borra(regs, *v3[0], rq); if (g_gpuTime) QEnd(0xB0440000u, 2);
        g_dirty = true; g_nDrawGL++; g_msSubmit += lap(); g_msGL = g_msGeom + g_msState + g_msSubmit;
        return true;
    }
    SetAttribs(stride, kMaxAttr); GcClip(false);
    QBegin();
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(nv * stride * 4), g_vb.data(), GL_STREAM_DRAW);
    DMTAG(0, HashV(ps));
    if (RectLogAhora())
    {
        std::fprintf(stderr, "[rectlog] f%u CPU ps %08X superf %08X color %08X prof %08X control prof %08X mezcla %08X mascara %08X modo %08X vte %X recorte %08X %08X vertices %zu |", g_frameNo, HashV(ps), regs[0x2000], regs[0x2001], regs[0x2002], regs[0x2200], regs[0x2201], regs[0x2104], regs[0x2208], regs[0x2206], regs[0x2081], regs[0x2082], nv);
        for (size_t u = 0; u < v3.size() && u < 6; u++) std::fprintf(stderr, " (%.9g,%.9g z%.9g c %.9g %.9g %.9g %.9g)", v3[u]->x, v3[u]->y, v3[u]->z, v3[u]->i[0].v[0], v3[u]->i[0].v[1], v3[u]->i[0].v[2], v3[u]->i[0].v[3]);
        std::fprintf(stderr, "\n");
    }
    GcCull(0); glDrawArrays(GL_TRIANGLES, 0, (GLsizei)nv);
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
    auto t0 = RClk::now();
    auto lap = [&]() { auto n = RClk::now(); double d = std::chrono::duration<double, std::milli>(n - t0).count(); t0 = n; return d; };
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
    if (g_pc.on && HashV(ps) == 0x81DB2866u && nu >= 4 && !(regs[0x2200] & 3) && (regs[0x2201] == 0x00010001u || !regs[0x2201]) && (regs[0x2208] & 7) != 5 && (g_pc.cm & ~regs[0x2104] & 15) == 0 && !(regs[0x2202] & 0x18u))
    {   // 30BT: la imagen final (HDR) tapa entera la pantalla recien borrada: ese borrado sobra
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f; for (size_t u = 0; u < nu; u++) { x0 = std::min(x0, uv[u].x); x1 = std::max(x1, uv[u].x); y0 = std::min(y0, uv[u].y); y1 = std::max(y1, uv[u].y); }
        if (x0 <= 0.0f && y0 <= 0.0f && x1 >= g_pc.gx && y1 >= g_pc.gy && g_ib.size() == 6 && (regs[0x2082] & 0x7FFF) >= 1024 && ((regs[0x2082] >> 16) & 0x7FFF) >= 600 && !(regs[0x2081] & 0x7FFF7FFFu)) { g_pc.on = false; g_mnN[1]++; }
    }
    if (!PrepState(regs, ps)) { g_failWhy = "DrawIdx#2"; return false; }
    t0 = RClk::now();
    SetAttribs(stride, ni); GcClip(false);
    QBegin();
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(nu * stride * 4), g_vb.data(), GL_STREAM_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(g_ib.size() * 4), g_ib.data(), GL_STREAM_DRAW);
    DMTAG(1, HashV(ps));
    {   // (30AP, medida) OBLIVION_RECTLOG=1: cada 600 fotogramas, los dibujos con los vertices en la CPU de ese fotograma
        static const bool rl = std::getenv("OBLIVION_RECTLOG") != nullptr;
        if (rl && g_frameNo % 600 == 0 && g_frameNo > 3000)
        {
            std::fprintf(stderr, "[rectlog] f%u ps %08X destino %08X fmt %u ventana esc %g,%g desp %g,%g vte %X centro %X recorte %08X %08X off %08X mezcla %08X |", g_frameNo, HashV(ps), regs[0x2000], (regs[0x2001] >> 16) & 15, F(regs[0x210F]), F(regs[0x2111]), F(regs[0x2110]), F(regs[0x2112]), regs[0x2206], regs[0x2302], regs[0x2081], regs[0x2082], regs[0x2080], regs[0x2201]);
            for (size_t u = 0; u < nu && u < 6; u++) std::fprintf(stderr, " (%.5f,%.5f z%.3f uv %.5f,%.5f)", uv[u].x, uv[u].y, uv[u].z, uv[u].i[0].v[0], uv[u].i[0].v[1]);
            std::fprintf(stderr, "\n");
        }
    }
    GcCull(0); glDrawElements(GL_TRIANGLES, (GLsizei)g_ib.size(), GL_UNSIGNED_INT, nullptr);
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
    PcHaz();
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
TablaRec<VbCacheE> g_vbCache;   // 30FE: nodos reciclados
Atajo<TablaRec<VbCacheE>, 10> g_aVbC{g_vbCache};   // 30GK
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
struct VbPE { uint32_t off = ~0u, n = 0, hash = 0, samp = 0, gen = 0, genCopied = 0, lastCh = 0, uses = 0, sampF = ~0u; uint8_t changes = 0; bool dyn = false; };   // 29IL: + huella de muestra   // 29IK: por generacion de bloqueos
std::unordered_map<uint64_t, VbPE> g_vbPers;
Atajo<std::unordered_map<uint64_t, VbPE>, 12> g_aVbP{g_vbPers};   // 30GK
GLuint g_vbArenaBuf = 0, g_vbArenaTex = 0; uint8_t* g_vbArenaMap = nullptr; size_t g_vbArenaCap = 0, g_vbArenaOff = 0;   // (dwords)
bool g_vbUseArena = false; long g_vbPHit = 0, g_vbPNew = 0, g_vbPDyn = 0, g_vbPReset = 0, g_vbPFull = 0, g_vbPChk = 0; bool g_vbPOff = false;
uint32_t g_vbPLastReset = 0xFFFFFFFFu, g_vbPNoNewUntil = 0;
// 29IL: huella de 32 palabras repartidas por todo el bufer (cada uso de la zona fija la compara: barata). En la consola y en el PC
// hay bufferes que cambian sin pasar por un bloqueo (memoria reutilizada para otra malla al cargar celdas, sospecha); la generacion
// sola no basta.
static uint32_t VbSamp(uint32_t a, uint32_t n)
{
    const uint32_t* p = (const uint32_t*)(g_base + a); uint32_t h = 2166136261u ^ n;
    for (uint32_t i = 0; i < 32; i++) { h ^= p[(uint64_t)i * (n - 1) / 31]; h *= 16777619u; }
    return h;
}
static bool VbArenaOn()
{
    static int st = -1;
    if (st >= 0) return st == 1;
    st = 0;
    // 29FT: estaba desactivada (en la consola comparar los vertices enteros costaba mas que copiarlos y el video de entrada no se veia).
    // 29IK: otra vez encendida, por generacion de bloqueos y sin los pequenos. OBLIVION_VBPERSIST=0 la quita.
    const char* e = std::getenv("OBLIVION_VBPERSIST"); if (e && std::atoi(e) == 0) return false;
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
    std::fprintf(stderr, "[gl] vertices entre fotogramas: %zu MB en la GPU (29IK: por generacion de bloqueos)\n", (g_vbArenaCap * 4) >> 20);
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
    auto pv0 = RClk::now();
    auto pvLap = [&](int k) { auto n = RClk::now(); g_pvT[k] += std::chrono::duration<double, std::milli>(n - pv0).count(); pv0 = n; };
    static const bool kCMask = [] { const char* e = std::getenv("OBLIVION_CMASK"); return !(e && std::atoi(e) == 0); }();
    // 30CB: las constantes ya no pasan por d.c: BindVS las copia de los registros al anillo (una copia en vez de dos)
    static const bool kDc = !g_rapido || std::getenv("OBLIVION_HUDGEO");
    if (!kDc && g_rings) {}
    else if (!kCMask || V.cAll) { std::memcpy(d.c, regs + 0x4000, 1024 * 4); g_pvCB += 4096; }
    else for (const auto& r : V.cRanges) { std::memcpy(d.c + 4 * r.first, regs + 0x4000 + 4 * r.first, (size_t)(r.second - r.first) * 16); g_pvCB += (r.second - r.first) * 16; }
    std::memcpy(d.b, regs + 0x4900, 8 * 4);
    d.p0[0] = F(regs[0x210F]); d.p0[1] = F(regs[0x2110]); d.p0[2] = F(regs[0x2111]); d.p0[3] = F(regs[0x2112]);
    d.p1[0] = F(regs[0x2113]); d.p1[1] = F(regs[0x2114]); d.p1[2] = 0; d.p1[3] = 0;
    d.m[0] = regs[0x2206]; d.m[1] = clip ? 1u : 0u; d.m[2] = d.m[3] = 0;
    {   // 29CP: recorte por los planos cercano y lejano (0 <= z <= w, espacio de recorte D3D) sobre la posicion del shader, como la
        // GPU de la Xbox, salvo si el juego pide "sin recorte" (PA_CL_CLIP_CNTL bit 16). Solo con coordenadas de recorte reales.
        d.m[2] = VsZClip(regs[0x2206], regs) ? 1u : 0u;
    }
    if (!kDc && g_rings) { for (const VSlot& sl : V.slots) if (sl.k < 96) std::memset(&d.sl[4 * sl.k], 0, 16); }   // 30CB: solo las que lee el shader
    else std::memset(d.sl, 0, sizeof d.sl);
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
        g_vbFrame = g_frameNo; g_vbCur = nx; g_vbOff = 0; g_vbCache.clear(); g_aVbC.Olvida();
    }
    g_vbStage.clear(); g_vbJobs.clear(); g_vbTotal = 0; g_vbPend.clear();
    bool cachedSlot[96] = {};   // (por fetch constant: 0..95; el juego usa sobre todo las altas)
    static const bool kDirect = [] { const char* e = std::getenv("OBLIVION_VBDIRECT"); return !(e && std::atoi(e) == 0); }();
    static const bool vbDiag = std::getenv("OBLIVION_VBRACE") != nullptr;
    g_vbStaged = !kDirect || vbDiag || g_hashVb || !g_vbMap[g_vbCur];
    g_vbUseArena = false;
    pvLap(0);
    struct PvEnd { decltype(pvLap)& f; ~PvEnd() { f(2); } } pvEnd{pvLap};
    if (kVbCache && !vbDiag && !g_hashVb && !rotated && !g_vbPOff && V.slots.size() <= 16 && VbArenaOn())
    {   // 29FS/29IK: ¿pueden ir todos los bufferes de este dibujo a la zona fija (entre fotogramas)?
        // 29IK: vale mientras ningun bloqueo del juego (ni la retirada de una copia) haya tocado sus paginas: misma generacion = mismo
        // contenido (medido en el PC, OBLIVION_VBXF=1: 95-98 % de lo copiado en cada fotograma estaba igual, 0 fallos). Sin leer los
        // vertices (la 29FS los comparaba enteros: en la Switch costaba mas que copiar). Los pequenos (<= 64 palabras: HUD, rectangulos,
        // video) siguen por el anillo con su huella. Red de seguridad: 1 de cada 16 usos compara la huella guardada; si no cuadra, la zona
        // se apaga para siempre. Los que cambian a menudo (3 veces en menos de 30 fotogramas) siguen por el anillo; vuelven si se quedan
        // quietos 120 fotogramas.
        struct PS { uint64_t key; uint32_t a, n, en, gen; int64_t lo; int k; bool ins; };
        PS ps[16]; int np = 0; bool all = true; size_t need = 0; int why = 6; g_vbaDraw++;
        for (const VSlot& sl : V.slots)
        {
            uint32_t fc0 = regs[0x4800 + 2 * sl.k], fc1 = regs[0x4801 + 2 * sl.k];
            int64_t lo = (int64_t)minIdx * sl.stride + sl.lo, hi = (int64_t)maxIdx * sl.stride + sl.hi; VbRecorta(lo, hi, fc1);
            if (lo < 0 || hi <= lo || hi - lo > (8 << 20)) { all = false; why = 0; break; }
            uint32_t a = Phys(fc0 & ~3u) + (uint32_t)lo * 4, n = (uint32_t)(hi - lo);
            if (n <= 64) { all = false; why = 1; break; }
            if (!GuestIsCommitted(a) || !GuestIsCommitted(a + 4 * n - 4)) { all = false; why = 2; break; }
            const uint32_t en = fc1 & 3; const uint64_t key = ((uint64_t)a << 32) | ((uint64_t)n << 2) | en;
            const uint32_t gen = LockGenOf(a, n * 4);
            bool ins = true;
            if (VbPE* ppe = g_aVbP.Busca(key))
            {
                VbPE& pe = *ppe;
                if (pe.gen != gen)
                {
                    pe.changes = (g_frameNo - pe.lastCh < 30) ? (uint8_t)std::min(pe.changes + 1, 200) : (uint8_t)1;
                    pe.lastCh = g_frameNo; pe.gen = gen;
                    if (pe.changes >= 3) { if (!pe.dyn) g_vbPDyn++; pe.dyn = true; }
                }
                else if (pe.dyn && g_frameNo - pe.lastCh > 120) { pe.dyn = false; pe.changes = 0; pe.off = ~0u; }
                if (pe.dyn) { all = false; why = 3; break; }
                if (pe.off != ~0u && pe.genCopied == gen)
                {
                    // 30GK (con GpuLigero): sin bloqueos, la huella de muestra se mira 1 vez por fotograma y bufer
                    const bool mirada = Gk() && GpuLigero() && pe.sampF == g_frameNo;
                    if (mirada) { g_ligVb.saltos++; if (GpuLigeroVer() && VbSamp(a, n) != pe.samp) g_ligVb.tarde++; }
                    if (!mirada && VbSamp(a, n) != pe.samp) { g_vbPSamp++; pe.changes = (g_frameNo - pe.lastCh < 30) ? (uint8_t)std::min(pe.changes + 1, 200) : (uint8_t)1; pe.lastCh = g_frameNo; }   // cambio sin bloqueo visto por la muestra: se copia otra vez
                    else
                    {
                        ins = false; pe.sampF = g_frameNo;
                        if (((++pe.uses) & 15) == 0)
                        {   // red de seguridad: huella completa
                            g_vbPChk++;
                            if (VbHash(a, n) != pe.hash)
                            {
                                if (++g_vbPBad <= 10) std::fprintf(stderr, "[vbxf] AVISO fotograma %u: vb %08X (%u dwords) cambio sin bloqueo y la muestra no lo vio (%ld; tras %ld comprobaciones buenas): se deja fuera de la zona\n", g_frameNo, a, n, g_vbPBad, g_vbPChk);
                                if (g_vbPBad > 50) { std::fprintf(stderr, "[vbxf] demasiados fallos: la zona de vertices entre fotogramas se apaga\n"); g_vbPOff = true; }
                                pe.dyn = true; pe.lastCh = g_frameNo; all = false; why = 3; break;
                            }
                        }
                    }
                }
            }
            if (ins && GpuShadowOverlaps(a, n * 4)) { all = false; why = 4; break; }   // con una copia de bloqueo encima: el dibujo ve otros bytes
            if (ins) need += (n + 63) & ~63u;
            ps[np++] = {key, a, n, en, gen, lo, (int)sl.k, ins};
        }
        if (all && need)
        {
            if (g_vbArenaOff + need > g_vbArenaCap)
            {
                all = false; why = 5;
                if (g_frameNo >= g_vbPNoNewUntil && need <= g_vbArenaCap / 8)
                {
                    if (g_vbPLastReset != 0xFFFFFFFFu && g_frameNo - g_vbPLastReset < 60) { g_vbPNoNewUntil = g_frameNo + 600; g_vbPFull++; }
                    else { glFinish(); g_vbPers.clear(); g_aVbP.Olvida(); g_vbArenaOff = 0; g_vbPReset++; g_vbPLastReset = g_frameNo; }
                }
            }
            else if (g_frameNo < g_vbPNoNewUntil) { all = false; why = 5; }
        }
        if (all)
        {
            g_vbaOk++;
            for (int i = 0; i < np; i++)
            {
                PS& q = ps[i];
                VbPE* ppe = g_aVbP.Busca(q.key); VbPE& pe = ppe ? *ppe : g_vbPers[q.key];
                if (q.ins)
                {
                    VbCopy(g_vbArenaMap + g_vbArenaOff * 4, g_base + q.a, q.n, q.en);
                    if (pe.n == 0) { pe.gen = q.gen; pe.lastCh = g_frameNo - 1000; }
                    pe.off = (uint32_t)g_vbArenaOff; pe.n = q.n; pe.genCopied = q.gen; pe.hash = VbHash(q.a, q.n); pe.samp = VbSamp(q.a, q.n); pe.sampF = g_frameNo;
                    g_vbArenaOff += (q.n + 63) & ~63u; g_vbPNew++;
                }
                else g_vbPHit++;
                d.sl[4 * q.k] = (int32_t)((int64_t)pe.off - q.lo); d.sl[4 * q.k + 1] = 0;
            }
            g_vbUseArena = true; pvLap(1);
            if ((g_vbPHit + g_vbPNew) % 50000 == 1)
                std::fprintf(stderr, "[gl] vertices entre fotogramas: %ld reutilizados, %ld guardados, %zu entradas, %zu de %zu MB; cambiantes %ld, vaciados %ld, llena %ld, comprobados %ld\n",
                             g_vbPHit, g_vbPNew, g_vbPers.size(), (g_vbArenaOff * 4) >> 20, (g_vbArenaCap * 4) >> 20, g_vbPDyn, g_vbPReset, g_vbPFull, g_vbPChk);
            return true;
        }
        else
        {   g_vbaNo[why]++; pvLap(1);
            // dibujo que no va entero a la zona: anota la generacion de los que si la tienen (para contar los cambios)
            for (int i = 0; i < np; i++) { auto it = g_vbPers.find(ps[i].key); if (it == g_vbPers.end()) { VbPE& pe = g_vbPers[ps[i].key]; pe.gen = ps[i].gen; pe.lastCh = g_frameNo - 1000; pe.off = ~0u; } }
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
            VbCacheE* it = g_aVbC.Busca(key);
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
            if (!chk && it && it->gen == vbGen)
            {
                d.sl[4 * sl.k] = (int32_t)((int64_t)it->off - lo); d.sl[4 * sl.k + 1] = 0;
                if (sl.k < 96) cachedSlot[sl.k] = true;
                g_vbHits++; g_vbGenHits++;
                continue;
            }
            if (chk && kGen && it)
            {
                g_vbGenChk++;
                if (small && it->gen == vbGen && it->hash != vh) { if (g_smallBad++ < 40) std::fprintf(stderr, "[vbgen] PEQUENO fotograma %u: vb %08X (%u dwords) vs %08X cambio sin bloqueo\n", g_frameNo, a, n, V.hash); }
                else if (it->gen == vbGen && it->hash != vh)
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
                if (it)
                {
                    const bool same = it->full == fh, gs = it->gen == vbGen, hs = it->hash == vh;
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
            if (chk && it && it->hash == vh && (kGen0 ? it->gen == vbGen : true))   // 29GH: la huella es por muestras y se deja cambios: si hubo bloqueo, se copia
            {   // ya copiados en este bufer del anillo: posicion absoluta
                d.sl[4 * sl.k] = (int32_t)((int64_t)it->off - lo); d.sl[4 * sl.k + 1] = 0;
                if (sl.k < 96) cachedSlot[sl.k] = true;
                g_vbHits++;
                continue;
            }
            g_vbMiss++;
            {   // 29IK (medida, OBLIVION_VBXF=1): de lo que se copia, ¿cuanto estaba igual que en un fotograma anterior y sin ningun bloqueo
                // en medio (se podria reutilizar)? "peligro" = misma generacion de bloqueos pero contenido distinto (reutilizar seria un error).
                static const bool kXf = [] { const char* e = std::getenv("OBLIVION_VBXF"); return e && std::atoi(e) == 1; }();
                if (kXf)
                {
                    struct Xf { uint32_t gen; uint64_t fh; uint32_t f; };
                    static std::unordered_map<uint64_t, Xf> xf; static uint64_t bTot = 0, bReu = 0, bNew = 0, bGenCh = 0, nDang = 0, nTot = 0, nReu = 0; static uint32_t lr = 0;
                    static std::vector<uint8_t> tmpX; const uint8_t* q = GpuSrc(a, n * 4, tmpX);
                    uint64_t fh = 1469598103934665603ull; for (uint32_t i = 0; i < n * 4; i += 8) { uint64_t w = 0; std::memcpy(&w, q + i, std::min<uint32_t>(8, n * 4 - i)); fh = (fh ^ w) * 1099511628211ull; }
                    auto ix = xf.find(key); bTot += n * 4ull; nTot++;
                    if (ix == xf.end()) bNew += n * 4ull;
                    else if (ix->second.gen != vbGen) bGenCh += n * 4ull;
                    else { bReu += n * 4ull; nReu++; if (ix->second.fh != fh) { if (nDang++ < 20) std::fprintf(stderr, "[vbxf] PELIGRO fotograma %u: vb %08X (%u dwords) cambio sin bloqueo desde el fotograma %u\n", g_frameNo, a, n, ix->second.f); } }
                    xf[key] = {vbGen, fh, g_frameNo};
                    if (g_frameNo - lr >= 300)
                    {   lr = g_frameNo;
                        std::fprintf(stderr, "[vbxf] copiado %llu MB en %llu copias: reutilizable %llu MB (%llu copias, %.0f %%), con bloqueo en medio %llu MB, nuevo %llu MB; peligros %llu; %zu entradas\n",
                                     (unsigned long long)(bTot >> 20), (unsigned long long)nTot, (unsigned long long)(bReu >> 20), (unsigned long long)nReu, bTot ? 100.0 * bReu / bTot : 0.0, (unsigned long long)(bGenCh >> 20), (unsigned long long)(bNew >> 20), (unsigned long long)nDang, xf.size());
                        bTot = bReu = bNew = bGenCh = nTot = nReu = 0; }
                }
            }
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
static uint32_t g_maxIdx = 0;   // 30AO: mayor indice del dibujo actual
static void BindVS(VcbData& d, const VsObj* V, const uint32_t* regs)
{
    InitRings();
    static const bool kCMask = [] { const char* e = std::getenv("OBLIVION_CMASK"); return !(e && std::atoi(e) == 0); }();
    size_t ro = SIZE_MAX;
    static const bool kDc = !g_rapido || std::getenv("OBLIVION_HUDGEO");
    if (!kDc && g_rings)
    {   // 30CB: de los registros al anillo, y del resto solo lo que lee el shader
        uint8_t* dst = nullptr; ro = g_ringVcb.Reserve(sizeof d, 256, &dst);
        const uint32_t* rc = regs + 0x4000;
        if (ro != SIZE_MAX)
        {
#ifndef __SWITCH__
            static const bool kVeneno = [] { const char* e = std::getenv("OBLIVION_CMASK"); return e && std::atoi(e) == 2; }();   // 30GX (prueba): lo que no se copia, NaN
            if (kVeneno) std::memset(dst, 0xFF, 4096);
#endif
            if (!kCMask || V->cAll) { std::memcpy(dst, rc, 4096); g_pvCB += 4096; }
            else for (const auto& r : V->cRanges) { std::memcpy(dst + 16 * r.first, rc + 4 * r.first, (size_t)(r.second - r.first) * 16); g_pvCB += (r.second - r.first) * 16; }
            std::memcpy(dst + offsetof(VcbData, b), (const uint8_t*)&d + offsetof(VcbData, b), offsetof(VcbData, sl) - offsetof(VcbData, b));
            for (const VSlot& sl : V->slots) if (sl.k < 96) std::memcpy(dst + offsetof(VcbData, sl) + 16 * sl.k, &d.sl[4 * sl.k], 16);
        }
        else std::memcpy(d.c, rc, 4096);   // anillo lleno o sin mapear: por el camino de antes
    }
    else if (g_rings && kCMask && V && !V->cAll)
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
        if (!kGlCache || g_gc.tbo != tex) { glActiveTexture(GL_TEXTURE0 + 16); glBindTexture(GL_TEXTURE_BUFFER, tex); g_gc.tbo = tex; g_vbaTbo++; }
    }
#ifdef __SWITCH__
    if (V && !V->attrs.empty())
    {   // 30AO: atributos de este dibujo: un bufer por fetch constant, que empieza en el dword 0 de la constante (puede caer antes del
        // principio del bufer real: solo se leen los indices del dibujo, que estan dentro)
        ::dkgl::VAttrib a[16]; int n = 0;
        for (const VAttr& x : V->attrs) a[n++] = {x.k, x.stride * 4, (uint32_t)x.off * 4, x.fmt, x.sgn, x.integer, (int64_t)d.sl[4 * x.k] * 4};
        ::dkgl::SetVAttribs(a, n, g_vbUseArena ? g_vbArenaBuf : g_vbBufR[g_vbCur], g_maxIdx, V->hash);
    }
#endif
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
    // 29IM: apagado de serie (era el diagnostico del parpadeo del HUD, ya arreglado en la 29II, y costaba ~1,4 ms por fotograma en el
    // PC en la mazmorra de la consola: el 44 % de "geometria->bufer"). OBLIVION_HUDGEO=1 lo enciende.
    static const bool on = [] { const char* e = std::getenv("OBLIVION_HUDGEO"); return e && std::atoi(e) == 1; }();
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

// 30CG: capas del suelo: lista de indices sin los triangulos en los que la capa vale 0 en los tres vertices (no pintan nada: ver GenFS). En el
// bosque son ~3 de cada 4. Se hace una vez por trozo de terreno y capa. Valida mientras sigan siendo los mismos indices (posicion en la zona
// fija de indices) y los mismos vertices (posicion en la zona fija de vertices, que cambia si el juego los toca: PrepVS).
// 30CG: ¿se puede recortar este dibujo al cono de la luz? Solo la sombra sobre la hierba, con las constantes y la prueba de alfa esperadas
static bool RecorteSombra(const uint32_t* regs, const VsObj& V, const std::vector<uint32_t>& ps)
{
    if (V.hash != kVsSombraHierba) return false;
    static const bool on = [] { const char* e = std::getenv("OBLIVION_SOMBRACLIP"); return !(e && std::atoi(e) == 0); }();
    if (!on || ::g_abHierba.load(std::memory_order_relaxed) || HashPs(ps) != kPsSombraHierba) return false;
    const float* v = (const float*)(regs + 0x4000); const float* c = (const float*)(regs + 0x4400); float ref; std::memcpy(&ref, &regs[0x210E], 4);
    if ((regs[0x2202] & 15u) != 12u || !(ref >= 0.0f)) return false;   // alfa > ref: fuera del cono el alfa es 0
    if (c[254 * 4] != 0.5f || c[255 * 4] != 0.0f || c[255 * 4 + 1] != 1.0f) return false;
    // z >= 0 tiene que implicar w > 0: z = k*w - algo positivo
    const float *a = v + 12, *w = v + 24; const float ww = w[0] * w[0] + w[1] * w[1] + w[2] * w[2]; if (!(ww > 1e-6f)) return false;
    const float k = (a[0] * w[0] + a[1] * w[1] + a[2] * w[2]) / ww; if (!(k > 0.5f)) return false;
    for (int i = 0; i < 3; i++) if (std::fabs(a[i] - k * w[i]) > 1e-3f * k) return false;
    return true;
}
// 30CI: hierba ordenada: cada dibujo lleva hasta ~230 matas mezcladas, cercanas y lejanas. Con los indices de cada una se hace una lista nueva:
// 1) matas opacas (aun no se desvanecen: VS, distancia < vC[5].z) de cerca a lejos; 2) las que se desvanecen, en su orden; las ya invisibles
// (distancia > vC[5].z + vC[5].w: alfa 0, el shader las descarta enteras) no se mandan.
// Las opacas admiten ademas dos pasadas: ~8 briznas tapadas por punto visible y, como el shader descarta (huecos), la GPU las ilumina todas. Primero
// solo profundidad (una textura) y despues el color con profundidad IGUAL probada antes del shader: solo lo que se ve.
// OBLIVION_HIERBA2P: 0 = como siempre, 1 = solo ordenar y quitar, 2 = y dos pasadas.
struct Hierba { int modo = 0; size_t cerca = 0, lejos = 0; std::vector<uint16_t> idx; };
static bool OrdenaHierba(const uint32_t* regs, const VsObj& V, const std::vector<uint32_t>& ps, const IdxSrc* in, const std::vector<uint32_t>& el, uint32_t minIdx, uint32_t maxIdx, Hierba& h)
{
    h.modo = 0; if (V.hash != 0xC30D4280u) return false;
    static const int kM = [] { const char* e = std::getenv("OBLIVION_HIERBA2P"); if (e) return std::atoi(e);
#ifdef __SWITCH__
        return 2;
#else
        return 1;   // (PC, D3D12 de Intel: con el color apagado el controlador no escribe la profundidad de un shader que descarta y la hierba desaparece)
#endif
    }();
    const int ab = ::g_abOrden.load(std::memory_order_relaxed), modo = ab == 1 ? 1 : ab == 2 ? 0 : kM;
    if (!modo || ::g_abHierba.load(std::memory_order_relaxed) || ::g_abVar.load(std::memory_order_relaxed) || HashPs(ps) != 0x952F506Cu || maxIdx >= 65536) return false;
    if ((regs[0x2200] & 0x77u) != 0x66u || (regs[0x2202] & 15u) != 12u || regs[0x2201] != 0x07060706u || !g_ultVar.P || g_ultVar.P->kill || g_noZ) return false;   // GEQUAL escribiendo, sin plantilla
    const float* v = (const float*)(regs + 0x4000); const float per = v[7 * 4 + 1], ini = v[5 * 4 + 2], lar = v[5 * 4 + 3]; if (!(per >= 1.0f) || v[5 * 4] != 0.0f || v[5 * 4 + 1] != 0.0f || !(lar > 0.0f)) return false;
    const uint32_t a = (uint32_t)(minIdx / per), b = (uint32_t)(maxIdx / per); if (b > 235 || b < a) return false;
    static const float kMar = [] { const char* e = std::getenv("OBLIVION_HIERBAMARGEN"); return e ? (float)std::atof(e) : 150.0f; }();   // (tamano de una mata; con 100 cambian ya pixeles en la cuarta cifra)
    float di[236]; uint8_t cl[236]; uint32_t ord[236]; int nc = 0;
    for (uint32_t i = a; i <= b; i++)
    {
        const float* q = v + 4 * (16 + i); float d = 0; for (int r = 9; r <= 12; r++) { const float* m = v + 4 * r; const float c = m[0] * q[0] + m[1] * q[1] + m[2] * q[2] + m[3]; d += c * c; }
        di[i] = std::sqrt(d); cl[i] = di[i] + kMar < ini ? 0 : di[i] - kMar > ini + lar ? 2 : 1; if (!cl[i]) ord[nc++] = i;
    }
    std::sort(ord, ord + nc, [&](uint32_t x, uint32_t y) { return di[x] < di[y]; });
    static std::vector<uint16_t> src, f; static std::vector<uint16_t> t[236];
    // 30GK: una tabla por tipo de hierba (antes una sola: al alternar tipos se rehacia entera en casi cada dibujo)
    static struct { float per = 0; std::vector<uint16_t> m; } tab[8]; static int sig = 0; int tb = 0; const int ntab = Gk() ? 8 : 1;
    while (tb < ntab && tab[tb].per != per) tb++;
    if (tb == ntab) { tb = sig; sig = (sig + 1) % ntab; tab[tb].per = per; tab[tb].m.resize(65536); for (uint32_t k = 0; k < 65536; k++) tab[tb].m[k] = (uint16_t)std::min(65535.0f, k / per); }
    const uint16_t* mata = tab[tb].m.data();
    const size_t n = in ? in->n : el.size(); src.resize(n); f.clear(); h.idx.clear();
    if (!in) for (size_t k = 0; k < n; k++) src[k] = (uint16_t)el[k];
    else if (!g_idxMap) return false;
    else
    {   // 30GK: g_idxMap es memoria sin cache en la consola (leerla es lentisimo): copia propia por posicion, que no cambia hasta vaciar
        static std::unordered_map<size_t, std::vector<uint16_t>> copia; static long rI = -1;
        if (rI != g_idxReset || copia.size() > 1024) { copia.clear(); rI = g_idxReset; }
        std::vector<uint16_t>* c = Gk() ? &copia[in->off] : nullptr;
        if (c && c->size() == n)
        {
            std::memcpy(src.data(), c->data(), n * 2);
            if (GpuLigeroVer()) for (size_t k = 0; k < n; k++) { uint32_t w = 0; std::memcpy(&w, g_idxMap + in->off + k * (in->u16 ? 2 : 4), in->u16 ? 2 : 4); g_hbVer++; if ((uint16_t)w != src[k]) g_hbMal++; }
        }
        else
        {
            if (in->u16) std::memcpy(src.data(), g_idxMap + in->off, n * 2);
            else for (size_t k = 0; k < n; k++) { uint32_t w; std::memcpy(&w, g_idxMap + in->off + k * 4, 4); src[k] = (uint16_t)w; }
            if (c) *c = src;
        }
    }
    for (int k = 0; k < nc; k++) t[ord[k]].clear();
    for (size_t k = 0; k + 2 < n; k += 3)
    {
        const uint32_t m = mata[src[k]]; if (m != mata[src[k + 1]] || m != mata[src[k + 2]] || m < a || m > b) return false;
        if (cl[m] == 2) continue; auto& o = cl[m] ? f : t[m]; o.insert(o.end(), &src[k], &src[k] + 3);
    }
    for (int k = 0; k < nc; k++) h.idx.insert(h.idx.end(), t[ord[k]].begin(), t[ord[k]].end());
    h.cerca = h.idx.size(); h.idx.insert(h.idx.end(), f.begin(), f.end()); h.lejos = f.size(); h.modo = modo;
    static long nd = 0, nt = 0, nC = 0, nL = 0; static uint32_t lf = 0; nd++; nt += (long)n / 3; nC += (long)h.cerca / 3; nL += (long)h.lejos / 3;
    if (g_frameNo - lf >= 1800) { std::fprintf(stderr, "[hierba] 1800 fotogramas: %ld dibujos, %ld mil triangulos: %ld mil opacos, %ld mil se desvanecen, el resto invisibles\n", nd, nt / 1000, nC / 1000, nL / 1000); lf = g_frameNo; nd = nt = nC = nL = 0; }
    return true;
}
static bool FiltraCapa(const uint32_t* regs, const VsObj& V, const IdxSrc& in, uint32_t minIdx, uint32_t maxIdx, IdxSrc& out, bool& vacio)
{
    static const bool on = [] { const char* e = std::getenv("OBLIVION_CAPASTRI"); return !(e && std::atoi(e) == 0); }();
    if (!on || V.hash != 0x73424226u || !g_vbUseArena || !in.u16 || V.slots.size() != 1 || !g_idxMap || ::g_abHierba.load(std::memory_order_relaxed) == 1) return false;
    uint32_t m = 0; for (int i = 0; i < 8; i++) if (regs[0x4400 + 12 + i] & 0x7FFFFFFFu) m |= 1u << i;   // selector: constantes 3 y 4
    const VSlot& sl = V.slots[0]; const uint32_t fc0 = regs[0x4800 + 2 * sl.k], fc1 = regs[0x4801 + 2 * sl.k];
    int64_t lo = (int64_t)minIdx * sl.stride + sl.lo, hi = (int64_t)maxIdx * sl.stride + sl.hi; VbRecorta(lo, hi, fc1);
    const uint32_t a = Phys(fc0 & ~3u) + (uint32_t)lo * 4, n = (uint32_t)(hi - lo);
    const auto pv = g_vbPers.find(((uint64_t)a << 32) | ((uint64_t)n << 2) | (fc1 & 3)); if (pv == g_vbPers.end() || pv->second.off == ~0u || pv->second.dyn || sl.stride != 26) return false;
    struct E { uint32_t off, n; }; static std::unordered_map<uint64_t, E> c; static long rI = -1, rV = -1; static uint32_t fr = 0; static int enF = 0;
    static long dib = 0, tri = 0, triQ = 0, vac = 0, hechos = 0; static uint32_t lf = 0;
    if (rI != g_idxReset || rV != g_vbPReset) { c.clear(); rI = g_idxReset; rV = g_vbPReset; }
    if (g_frameNo - lf >= 1800) { if (dib) std::fprintf(stderr, "[capas] 1800 fotogramas: %ld dibujos de capa, %ld mil triangulos, %ld mil quitados, %ld dibujos enteros de mas; %ld listas hechas, %zu guardadas\n", dib, tri / 1000, triQ / 1000, vac, hechos, c.size()); dib = tri = triQ = vac = 0; lf = g_frameNo; }
    const uint64_t k = ((uint64_t)in.off << 34) ^ ((uint64_t)pv->second.off << 8) ^ m ^ ((uint64_t)minIdx * 0x9E3779B97F4A7C15ull);
    auto it = c.find(k);
    if (it == c.end())
    {
        if (fr != g_frameNo) { fr = g_frameNo; enF = 0; }
        const size_t o = (g_idxOff + 3) & ~(size_t)3;
        if (enF >= 12 || o + in.n * 2 > g_idxCap || GpuShadowOverlaps(a, n * 4)) return false;   // (pocas por fotograma: sin tirones; las demas, enteras de momento)
        enF++; hechos++;
        static std::vector<uint16_t> src, dst; static std::vector<uint8_t> pinta; src.resize(in.n); dst.clear(); std::memcpy(src.data(), g_idxMap + in.off, in.n * 2);
        const uint32_t* v0 = (const uint32_t*)(g_base + Phys(fc0 & ~3u)); pinta.assign(maxIdx - minIdx + 1, 0);
        for (uint32_t i = minIdx; i <= maxIdx; i++)
        {
            if (((int64_t)i + 1) * 26 > hi) { pinta[i - minIdx] = 1; continue; }   // (fuera del bufer: no se quita)
            uint32_t w = 0; for (int q = 0; q < 8; q++) if (m >> q & 1) { uint32_t x; std::memcpy(&x, v0 + (size_t)i * 26 + 18 + q, 4); w |= x & 0xFFFFFF7Fu; }   // (orden de bytes de la Xbox: el signo es el bit 7)
            pinta[i - minIdx] = w != 0;
        }
        for (size_t i = 0; i + 2 < src.size(); i += 3) if (pinta[src[i] - minIdx] | pinta[src[i + 1] - minIdx] | pinta[src[i + 2] - minIdx]) { dst.push_back(src[i]); dst.push_back(src[i + 1]); dst.push_back(src[i + 2]); }
        std::memcpy(g_idxMap + o, dst.data(), dst.size() * 2); g_idxOff = o + dst.size() * 2;
        it = c.emplace(k, E{(uint32_t)o, (uint32_t)dst.size()}).first;
    }
    dib++; tri += (long)(in.n / 3); triQ += (long)((in.n - it->second.n) / 3); vacio = !it->second.n; vac += vacio;
    out = {in.buf, it->second.off, it->second.n, true}; return true;
}

// 30CS: la sombra de un personaje sobre la hierba (89C0A089/522C159A) vuelve a pintar toda la hierba dentro del haz de la luz y, en los
// sitios medidos, no deja ningun pixel (2,5 ms en la consola). Cada dibujo lleva una consulta de pixeles que pasan (GL_SAMPLES_PASSED; en la
// Switch, DkCounter_SamplesPassed). Si en los ultimos 12 fotogramas ninguno ha pasado pixeles, solo se dibuja en uno de cada 4 (para enterarse
// de cuando vuelve a haber sombra); en cuanto alguno pasa, se dibujan todos. Precio: una sombra que entra en la hierba aparece hasta ~7
// fotogramas tarde. OBLIVION_SOMBRASALTA=0 lo quita; A/B con OBLIVION_AB_PRUEBA=salta.
// 30DJ: consultas de pixeles de los dibujos con etiqueta (objetos tapados, tapados.cpp). Se recogen en orden, sin esperar.
struct TapQ { GLuint id = 0; uint32_t tag = 0; float k = 1.0f; uint32_t agua = 0;   // 30GL: fotograma, si es una lamina de agua
};   // k: pixeles de 1024x600 (lo que dibuja el juego) por cada pixel del destino (30DM: el limite vale igual con cualquier resolucion 3D)
static TapQ g_tapQ[4096]; static uint32_t g_tapIni = 0, g_tapFin = 0;
static void TapRecoge()   // una vez por fotograma
{
    while (g_tapIni != g_tapFin)
    {
        TapQ& q = g_tapQ[g_tapIni & 4095]; GLuint av = 0, n = 0; glGetQueryObjectuiv(q.id, 0x8867, &av); if (!av) break;
        glGetQueryObjectuiv(q.id, 0x8866, &n); if (n) n = std::max<GLuint>(1, (GLuint)(n * q.k + 0.5f)); 
        if (q.agua) AguaResultado(q.agua, n);   // 30GL
        if (q.tag) { TapResultado(q.tag, n); g_tapDiag[n ? 3 : 2]++; } g_tapIni++;   // 30GI
        if (n && q.tag && !(q.tag & 0x40000000u)) g_tapHist[n <= 4 ? 0 : n <= 16 ? 1 : n <= 64 ? 2 : n <= 256 ? 3 : 4]++;   // 30DK: solo medida
    }
}
static bool TapEmpieza(uint32_t tag)
{
    if (g_tapFin - g_tapIni >= 4096) return false;
    TapQ& q = g_tapQ[g_tapFin++ & 4095]; if (!q.id) glGenQueries(1, &q.id);
    q.tag = tag; q.agua = 0; { const float e = g_resCur ? g_resS : 1.0f; q.k = g_tgtShadow ? 1.0f : 1.0f / (KX(g_segK) * KY(g_segK) * e * e); } glBeginQuery(0x8914, q.id); g_tapHecho = true; return true;
}
struct SombraQ { GLuint id = 0; uint32_t frame = 0; bool on = false; };
static SombraQ g_sq[48]; static uint32_t g_sqVista = 0; static long g_sqN[3] = {};   // dibujados, saltados, con pixeles
static int SombraSalta()   // -1 = saltar este dibujo; si no, indice de la consulta a usar (o 99 = dibujar sin consulta)
{
    static const bool on = [] { const char* e = std::getenv("OBLIVION_SOMBRASALTA"); return !(e && std::atoi(e) == 0) && !std::getenv("OBLIVION_DIBLOG"); }();
    if (!on || ::g_abSalta.load(std::memory_order_relaxed)) return 99;
    int libre = 99;
    for (int i = 0; i < 48; i++)
    {
        SombraQ& q = g_sq[i];
        if (!q.id) glGenQueries(1, &q.id);
        if (q.on)
        {
            GLuint av = 0; glGetQueryObjectuiv(q.id, 0x8867 /*GL_QUERY_RESULT_AVAILABLE*/, &av);
            if (av) { GLuint n = 0; glGetQueryObjectuiv(q.id, 0x8866 /*GL_QUERY_RESULT*/, &n); if (n) { g_sqN[2]++; if ((int32_t)(q.frame - g_sqVista) > 0) g_sqVista = q.frame; } q.on = false; }
        }
        if (!q.on && libre == 99) libre = i;
    }
    const uint32_t f = g_frameNo;
    {   static uint32_t lf = 0; if (f - lf >= 600) { lf = f; std::fprintf(stderr, "[sombrasalta] dibujados %ld, saltados %ld, con pixeles %ld\n", g_sqN[0], g_sqN[1], g_sqN[2]); } }
    // Solo cuentan bien las consultas de los fotogramas de comprobacion (uno de cada 4), que se dibujan sin la prueba de profundidad temprana
    // (PROFPRONTO): con ella la GPU de la Switch cuenta los pixeles ANTES del discard del shader y todos los dibujos parecian pintar.
    if ((f & 3) != 0) { if (f - g_sqVista > 12) { g_sqN[1]++; return -1; } g_sqN[0]++; return 99; }
    g_sqN[0]++; return libre;
}
#include "terreno_gl.h"   // 30GV
bool DrawVS(const uint32_t* regs, const std::vector<uint32_t>& vs, const std::vector<uint32_t>& ps, const std::vector<uint32_t>& el,
            uint32_t minIdx, uint32_t maxIdx, bool clip, float halfOff = 0.0f)
{
    if (regs[kTapReg] == kTapOmite) return true;   // 30HD: niebla de un objeto tapado
    const IdxSrc* isrc = g_idxSrc; g_idxSrc = nullptr;
    const uint64_t terClave = g_terClave; const uint8_t* terRaw = g_terRaw; g_terRaw = nullptr;   // 30GV
    size_t nEl = isrc ? isrc->n : el.size();
    if (!g_ok || !g_uboV || ps.size() > 4096 || nEl < 3) { g_failWhy = "DrawVS#1"; return false; }
    VsObj& V = GetVS(vs, Vs3D(regs, clip));
    if (V.bad) { g_failWhy = "DrawVS#2"; return false; }
    {   // OBLIVION_GPUVS_SKIP=hash,hash: esos shaders de vertices se quedan en la CPU (para buscar fallos)
        static const std::string skip = [] { const char* e = std::getenv("OBLIVION_GPUVS_SKIP"); return std::string(e ? e : ""); }();
        if (!skip.empty()) { char hx[16]; std::snprintf(hx, sizeof hx, "%08X", V.hash); if (skip.find(hx) != std::string::npos) { g_failWhy = "DrawVS#3"; return false; } }
    }
    auto t0 = RClk::now();
    auto lap = [&]() { auto n = RClk::now(); double dd = std::chrono::duration<double, std::milli>(n - t0).count(); t0 = n; return dd; };
    static VcbData d;
    if (!PrepVS(regs, V, minIdx, maxIdx, clip, d)) { if (!g_failWhy || std::strncmp(g_failWhy, "PrepVS", 6)) g_failWhy = "DrawVS#4"; return false; }
    { auto h0 = RClk::now(); HudGeoCheck(regs, V, ps, el, isrc, minIdx, maxIdx, d); g_pvT[3] += std::chrono::duration<double, std::milli>(RClk::now() - h0).count(); }   // 29IF
    d.p1[2] = halfOff;   // desplazamiento de medio pixel (D3D9) en pixeles
    d.p1[3] = IsShadowTarget(regs) && g_shFbo ? (float)kShH : 720.0f;   // alto del destino (23AV)
    g_msGeom += lap();
    if (!PrepState(regs, ps, &V)) { g_failWhy = "DrawVS#5"; return false; }
    if (g_repMira)
    {   // 30EY
        const Prog& P = *g_ultVar.P; uint32_t k[96]; int nk = 0; for (const VSlot& sl : V.slots) { bool ya = false; for (int i = 0; i < nk; i++) ya |= k[i] == sl.k; if (!ya && nk < 96) k[nk++] = sl.k; }
        ::RepdibVS(V.hash, HashSh(ps), V.src, ::RepdibMascara(&P, P.cMask), P.usedTex, k, nk);
    }
    t0 = RClk::now();
    const uint32_t mS = ::g_abVar.load(std::memory_order_relaxed) ? 1u : ModoSombra(); d.m[3] = RecorteSombra(regs, V, ps) ? mS : 0u;   // 30CG, 30CI
    const int sq = d.m[3] ? SombraSalta() : 99; if (sq < 0) return true;   // 30CS (solo la hierba: antes de poner vM.w de los receptores)
    // 30FU: receptores de sombra (sombracono.h)
    ConoLuz cono{}; bool esCono = false;
    if (g_cono && ConoVS(V.hash) && !::g_abHierba.load(std::memory_order_relaxed) && HashPs(ps) == kPsReceptor) esCono = ConoVale(regs, cono);
    if (g_cono && !esCono && HashPs(ps) == kPsReceptor) { static std::vector<uint32_t> vistos; if (std::find(vistos.begin(), vistos.end(), V.hash) == vistos.end()) { vistos.push_back(V.hash); const float* v = (const float*)(regs + 0x4000); const float* c = (const float*)(regs + 0x4400);
        std::fprintf(stderr, "[sombracono] receptor sin tratar: vs %08X alfa %X ref %08X c253 %g c254 %g %g filas %g %g %g %g / %g %g %g %g\n", V.hash, regs[0x2202], regs[0x210E], c[1013], c[1016], c[1017], v[48], v[49], v[50], v[51], v[52], v[53], v[54], v[55]); } }
    if (esCono && (g_cono & 1)) d.m[3] = mS;
    if (regs[kTapReg] == kConoAudit && HashPs(ps) != kPsReceptor) { static int n = 0; if (n++ < 10) std::fprintf(stderr, "[sombracono] AUDITORIA: en la pasada de los receptores hay otro sombreador: vs %08X ps %08X\n", V.hash, HashV(ps)); }
    if (sq < 48 && (g_ultVar.capa & 8) && g_ultVar.P)
    {   // 30CS: dibujo de comprobacion: el mismo shader sin la prueba temprana, para que la consulta no cuente lo que el shader descarta
        Prog& B = *g_ultVar.P; Prog& Q = GetProg(ps, &V, g_ultVar.noAT, g_ultVar.noSw, g_ultVar.alfa, g_ultVar.capa & ~8);
        if (!Q.bad) { GcProg(Q.id); if (&Q != &B && Q.locSwz >= 0 && (!Q.swzSet || std::memcmp(Q.lastSwz, B.lastSwz, sizeof Q.lastSwz))) { glUniform1iv(Q.locSwz, 16, B.lastSwz); std::memcpy(Q.lastSwz, B.lastSwz, sizeof Q.lastSwz); Q.swzSet = true; } }
    }
    g_maxIdx = maxIdx; BindVS(d, &V, regs);
    {
        static const bool check = std::getenv("OBLIVION_GPUVS_CHECK") != nullptr;
        if (check && !isrc) { GLint cur = 0; glGetIntegerv(0x8B8D /*GL_CURRENT_PROGRAM*/, &cur); CheckVS(regs, vs, V, el, clip); glUseProgram((GLuint)cur); }
    }
    const IdxSrc* entera = isrc; static const bool kDiag = std::getenv("OBLIVION_DIBLOG") != nullptr;
    IdxSrc filt; if (isrc && g_capaAct) { bool vacio = false; if (FiltraCapa(regs, V, *isrc, minIdx, maxIdx, filt, vacio)) { if (vacio && !kDiag) return true; isrc = &filt; nEl = filt.n; } }   // 30CG
    static Hierba hb; size_t hbOff = 0; const bool hbOk = OrdenaHierba(regs, V, ps, isrc, el, minIdx, maxIdx, hb) && (hb.idx.empty() || (g_rings && (hbOff = g_ringIdx.Put(hb.idx.data(), hb.idx.size() * 2, 4)) != SIZE_MAX));   // 30CI
    if (hbOk && hb.idx.empty() && !kDiag) return true;
    static TerDib ter; const bool terOn = !kDiag && isrc && isrc == entera && TerrenoCorta(regs, V, d, *isrc, terClave, terRaw, minIdx, maxIdx, ter);   // 30GV
    if (terOn) nEl = ter.total;
    size_t io; GLenum itype = GL_UNSIGNED_INT;
    if (terOn) { glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_terBuf); io = ter.off; itype = GL_UNSIGNED_SHORT; }
    else if (isrc) { glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, isrc->buf); io = isrc->off; if (isrc->u16) itype = GL_UNSIGNED_SHORT; }
    else
    {
        io = g_rings ? g_ringIdx.Put(el.data(), el.size() * 4, 4) : SIZE_MAX;
        if (io != SIZE_MAX) glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ringIdx.Buf());
        else { glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ibo); glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(el.size() * 4), el.data(), GL_STREAM_DRAW); io = 0; }
    }
    if (regs[kRegCajGeo]) CajaAprende(regs, V, minIdx, maxIdx);   // 30GI
    if (g_cajLog) g_cajDib++;
    // 30FU B: recuadro del cono en la pantalla, cruzado con el recorte que hubiera. Se quita al salir
    struct ConoTijera { bool on = false, habia = false; ~ConoTijera() { if (!on) return; if (habia) glScissor(g_scR[0], g_scR[1], g_scR[2], g_scR[3]); else ScissorOff(); } } tijera;
    if (esCono)
    {
        const bool sh = g_tgtShadow;
        const int vw = !sh && g_resCur ? DimW(FBW, g_segK, g_resS) : sh ? FBW : DimW(FBW, g_segK), vh = !sh && g_resCur ? DimH(FBH, g_segK, g_resS) : sh ? kShH : DimH(FBH, g_segK);
        g_conoN.vistos++;
        int r[4] = {0, 0, vw, vh}, hay = 0;
        if (g_cono & 2)
        {
            hay = ConoRect((const float*)(regs + 0x4000), cono, d.p0, d.p1, d.m[0], vw, vh, r);
        }
        if (hay == 1 && g_scissorOn) { r[0] = std::max(r[0], g_scR[0]); r[1] = std::max(r[1], g_scR[1]); r[2] = std::min(r[2], g_scR[0] + g_scR[2]); r[3] = std::min(r[3], g_scR[1] + g_scR[3]); if (r[2] <= r[0] || r[3] <= r[1]) hay = 2; }
        if (hay == 2)
        {
            g_conoN.vacios++;
            if (!kDiag) { if ((g_cono & 8) && regs[kTapReg]) { TapResultado(regs[kTapReg], 0); g_tapHecho = true; } return true; }   // (sin consulta, tapados lo da por visible)
            r[0] = r[1] = r[2] = r[3] = 0; hay = 1;
        }
        if (hay == 1)
        {
            g_conoN.conRect++; g_conoN.area += (double)(r[2] - r[0]) * (r[3] - r[1]) / ((double)vw * vh);
            tijera.on = true; tijera.habia = g_scissorOn;
            if (!g_scissorOn) { glEnable(GL_SCISSOR_TEST); g_scissorOn = true; }
            glScissor(r[0], r[1], r[2] - r[0], r[3] - r[1]);
        }
    }
    GcClip(true);
#ifdef __SWITCH__
    ::dkgl::g_planosCull = d.m[3] == 2;
#else
    const bool clipS = d.m[3] != 0; if (clipS && mS == 1) for (int k = 3; k < 8; k++) glEnable(GL_CLIP_DISTANCE0 + k);   // (deko3d tiene activas siempre las 8)
#endif
    QBegin();
#ifndef __SWITCH__
    GpuCopyDrain();   // 29HS: en OpenGL el controlador puede leer el bufer en cuanto se pide el dibujo
#else
    if (!::dkc::Enabled()) GpuCopyDrain();
#endif
#ifdef __SWITCH__
    if (::dkc::g_dmOn) { ::dkc::g_dmVs = V.hash; ::dkc::g_dmPs = HashV(ps); const int ac = ::g_abCaras.load(std::memory_order_relaxed); ::dkc::g_dmEscala = ac == 1 ? 75 : ac == 2 ? 50 : (int)(g_resS * 100 + 0.5f); }   // 30AM
#endif
    GcCull(regs[0x2205] & 7);
    const bool sinPix = ::g_abCaras.load(std::memory_order_relaxed) == 2;   // (30AN, medida OBLIVION_AB_PRUEBA=caras: solo los vertices)
    if (sinPix) glEnable(GL_RASTERIZER_DISCARD);
    struct SinPix { bool on; ~SinPix() { if (on) glDisable(GL_RASTERIZER_DISCARD); } } sinPixFin{sinPix};
    {   // (30AN, medida) valores de PA_SU_SC_MODE_CNTL vistos: dibujos y triangulos, cada 1800 fotogramas
        static std::map<uint32_t, std::pair<long, long>> m; static uint32_t lf = 0; auto& e = m[regs[0x2205] & 7]; e.first++; e.second += (long)(nEl / 3);
        if (g_frameNo - lf >= 1800) { lf = g_frameNo; for (auto& k : m) std::fprintf(stderr, "[caras] modo %u: %ld dibujos, %ld mil triangulos\n", k.first, k.second.first, k.second.second / 1000); m.clear(); }
    }
#ifndef __SWITCH__
    // 30CF (medida, solo PC): OBLIVION_DIBLOG=<fotograma>: estado de cada dibujo de ese fotograma, pixeles calculados y pixeles que pasan
    static const uint32_t kDibLog = [] { const char* e = std::getenv("OBLIVION_DIBLOG"); return e ? (uint32_t)std::atoi(e) : 0u; }();
    static uint32_t dFr = 0; static int dVisto = 0;   // (OBLIVION_DIBLOG=1: en el fotograma siguiente a cada "foto" del mando de pruebas)
    if (kDibLog == 1) { const int d = g_fotoN.load(); if (d != dVisto) { dVisto = d; dFr = g_frameNo + 2; std::fprintf(stderr, "[diblog] === foto %d\n", d); } }
    const bool dlog = kDibLog && g_frameNo == (kDibLog == 1 ? dFr : kDibLog); GLuint dq[2] = {0, 0};
    if (kDibLog && g_frameNo >= kDibLog && g_frameNo < kDibLog + 60 && (regs[0x2202] & 8u))
    {   // ALFAFIJA: el mismo dibujo con la prueba de alfa general y con la fija, sin escribir nada: ¿pasan los mismos pixeles?
        bool noSw = true; for (uint32_t u = UsedTex(ps) & 0xFFFF; u && noSw; u &= u - 1) { const uint32_t* c = regs + 0x4800 + 6 * __builtin_ctz(u); if (TexModes((c[0] >> 2) & 0xFF, c[1] & 0x3F) || ((c[3] >> 1) & 0xFFF) != 0x688) noSw = false; }
        if (noSw)
        {
            GLint cur = 0; glGetIntegerv(0x8B8D, &cur); GLint dm = 0; glGetIntegerv(0x0B72, &dm); GLint cm[4]; glGetIntegerv(0x0C23, cm);
            Prog* pp[2] = {&GetProg(ps, &V, false, true, kAlfaGen), &GetProg(ps, &V, false, true, regs[0x2202] & 31u)}; uint64_t n[2] = {0, 0};
            glDepthMask(GL_FALSE); glColorMask(0, 0, 0, 0);
            for (int k = 0; k < 2; k++) { GLuint q; glGenQueries(1, &q); glUseProgram(pp[k]->id); glBeginQuery(GL_SAMPLES_PASSED, q); glDrawElements(GL_TRIANGLES, (GLsizei)nEl, itype, (const void*)(uintptr_t)io); glEndQuery(GL_SAMPLES_PASSED); glGetQueryObjectui64v(q, GL_QUERY_RESULT, &n[k]); }
            glDepthMask(dm != 0); glColorMask(cm[0] != 0, cm[1] != 0, cm[2] != 0, cm[3] != 0); glUseProgram((GLuint)cur); g_gc.prog = (GLuint)cur;
            static long nd = 0, nm = 0, np = 0; nd++; np += (long)n[0]; if (n[0] != n[1] && nm++ < 20) std::fprintf(stderr, "[alfafija] DISTINTO vs %08X ps %08X: %llu / %llu\n", V.hash, HashV(ps), (unsigned long long)n[0], (unsigned long long)n[1]);
            if (nd % 500 == 0) std::fprintf(stderr, "[alfafija] %ld dibujos comparados, %ld distintos, %ld pixeles\n", nd, nm, np);
        }
    }
    if (dlog && (regs[0x2202] & 8u) && regs[0x2201] == 0x07060706u)
    {   // ALFAPRONTO: el mismo dibujo con el shader general y con el de ahora, sin mezcla ni profundidad: ¿mismos colores? (ensucia ese fotograma)
        GLint cur = 0, vp[4], dm = 0; glGetIntegerv(0x8B8D, &cur); glGetIntegerv(0x0BA2, vp); glGetIntegerv(0x0B72, &dm); GLint tab[16] = {}; { const GLint l = glGetUniformLocation((GLuint)cur, "uSwz"); for (int i = 0; i < 16; i++) tab[i] = 1672; (void)l; }
        static std::vector<float> A, B; A.resize((size_t)vp[2] * vp[3] * 4); B.resize(A.size()); Prog* pp[2] = {&GetProg(ps, &V, false, true, kAlfaGen), &GetProg(ps, &V, false, true, regs[0x2202] & 31u)}; uint64_t n[2];
        glDisable(GL_BLEND); glDepthMask(GL_FALSE);
        for (int k = 0; k < 2; k++) { GLuint q; glGenQueries(1, &q); glUseProgram(pp[k]->id); glBeginQuery(GL_SAMPLES_PASSED, q); glDrawElements(GL_TRIANGLES, (GLsizei)nEl, itype, (const void*)(uintptr_t)io); glEndQuery(GL_SAMPLES_PASSED); glGetQueryObjectui64v(q, GL_QUERY_RESULT, &n[k]); glReadPixels(vp[0], vp[1], vp[2], vp[3], 0x1908, 0x1406, (k ? B : A).data()); }
        glEnable(GL_BLEND); glDepthMask(dm != 0); glUseProgram((GLuint)cur); g_gc.prog = (GLuint)cur; size_t dif = 0; float mx = 0; for (size_t i = 0; i < A.size(); i++) if (A[i] != B[i]) { dif++; mx = std::max(mx, std::fabs(A[i] - B[i])); }
        std::fprintf(stderr, "[alfapronto] ps %08X pasan %llu / %llu, valores distintos %zu, diferencia maxima %.5f\n", HashV(ps), (unsigned long long)n[0], (unsigned long long)n[1], dif, mx);
    }
    if (dlog && !clipS && (regs[0x2202] & 8u) && (regs[0x2200] & 7u) == 2u)
    {   // PROFPRONTO: el mismo dibujo con el shader sin la prueba temprana y con el de ahora, sin mezcla: ¿mismos pixeles y colores? (ensucia)
        bool noSw = true; for (uint32_t u = UsedTex(ps) & 0xFFFF; u && noSw; u &= u - 1) { const uint32_t* c = regs + 0x4800 + 6 * __builtin_ctz(u); if (TexModes((c[0] >> 2) & 0xFF, c[1] & 0x3F) || ((c[3] >> 1) & 0xFFF) != 0x688) noSw = false; }
        if (noSw)
        {
            GLint cur = 0, vp[4]; glGetIntegerv(0x8B8D, &cur); glGetIntegerv(0x0BA2, vp); static std::vector<float> A, B; A.resize((size_t)vp[2] * vp[3] * 4); B.resize(A.size()); const bool mz = g_gc.blend == 1; glDisable(GL_BLEND);
            const GLuint pp[2] = {GetProg(ps, &V, false, true, regs[0x2202] & 31u).id, (GLuint)cur}; uint64_t n[2], c[2];
            for (int k = 0; k < 2; k++) { glUseProgram(pp[k]); GLuint q[2]; glGenQueries(2, q); glBeginQuery(GL_SAMPLES_PASSED, q[0]); glBeginQuery(0x82F4, q[1]); glDrawElements(GL_TRIANGLES, (GLsizei)nEl, itype, (const void*)(uintptr_t)io); glEndQuery(GL_SAMPLES_PASSED); glEndQuery(0x82F4);
                glGetQueryObjectui64v(q[0], GL_QUERY_RESULT, &n[k]); glGetQueryObjectui64v(q[1], GL_QUERY_RESULT, &c[k]); glReadPixels(vp[0], vp[1], vp[2], vp[3], 0x1908, 0x1406, (k ? B : A).data()); }
            if (mz) glEnable(GL_BLEND); glUseProgram((GLuint)cur); size_t dif = 0; for (size_t i = 0; i < A.size(); i++) dif += std::memcmp(&A[i], &B[i], 4) != 0;
            static long nd = 0, tn = 0, tm = 0; nd++; tn += (long)n[0]; tm += n[0] != n[1] || dif;   // (con la prueba temprana, "pasan" cuenta antes del discard segun el controlador: mandan los colores)
            std::fprintf(stderr, "[profpronto] vs %08X ps %08X distinto %d calculados %llu -> %llu, pasan %llu / %llu, valores distintos %zu; total %ld dibujos, %ld pixeles, %ld distintos\n", V.hash, HashV(ps), (int)(pp[0] != pp[1]), (unsigned long long)c[0], (unsigned long long)c[1], (unsigned long long)n[0], (unsigned long long)n[1], dif, nd, tn, tm);
        }
    }
    if (dlog && clipS && V.hash == kVsSombraHierba)
    {   // SOMBRACLIP: el mismo dibujo entero y recortado, sin mezcla: ¿mismos pixeles y colores? (ensucia ese fotograma)
        // se repite moviendo la luz por encima de la hierba (rejilla de 7 x 7 x 4, cada 350-400 unidades), para que el cono toque de verdad
        GLint vp[4]; glGetIntegerv(0x0BA2, vp); static std::vector<float> A, B; A.resize((size_t)vp[2] * vp[3] * 4); B.resize(A.size()); glDisable(GL_BLEND);
        static std::vector<uint32_t> R2; R2.assign(regs, regs + 0x5000); { const float g = 1e9f; std::memcpy(&R2[0x4400 + 253 * 4 + 1], &g, 4); }   // todo el cono en sombra: pasan los pixeles de la hierba que caen dentro
        PrepState(R2.data(), ps, &V); glDisable(GL_BLEND); GLint pNue = 0; glGetIntegerv(0x8B8D, &pNue); const GLuint pVie = GetProg(ps, &V, false, true, regs[0x2202] & 31u).id;   // 30CH: tambien el shader de antes contra el de ahora
        for (int mv = 0; mv < 197; mv++) {
        uint64_t n[2], c[2]; const int m1 = mv - 1; const float dx = mv ? (m1 % 7 - 3) * 350.0f : 0.0f, dy = mv ? (m1 / 7 % 7 - 3) * 350.0f : 0.0f, dz = mv ? (m1 / 49) * 400.0f : 0.0f;
        for (int r : {0, 1, 3, 6}) { float v[4]; std::memcpy(v, regs + 0x4000 + 4 * r, 16); v[3] -= v[0] * dx + v[1] * dy + v[2] * dz; std::memcpy(&R2[0x4000 + 4 * r], v, 16); }
        static const bool sinZ = std::getenv("OBLIVION_SOMBRASINZ") != nullptr; if (sinZ) glDisable(GL_DEPTH_TEST);
        if (!RecorteSombra(R2.data(), V, ps)) { std::fprintf(stderr, "[sombraclip] no se recorta\n"); continue; }
        for (int k = 0; k < 2; k++) { glUseProgram(k ? (GLuint)pNue : pVie); d.m[3] = k ? mS : 0u; BindVS(d, &V, R2.data()); GLuint q[2]; glGenQueries(2, q); glBeginQuery(GL_SAMPLES_PASSED, q[0]); glBeginQuery(0x82F4, q[1]); glDrawElements(GL_TRIANGLES, (GLsizei)nEl, itype, (const void*)(uintptr_t)io); glEndQuery(GL_SAMPLES_PASSED); glEndQuery(0x82F4);
            glGetQueryObjectui64v(q[0], GL_QUERY_RESULT, &n[k]); glGetQueryObjectui64v(q[1], GL_QUERY_RESULT, &c[k]); glReadPixels(vp[0], vp[1], vp[2], vp[3], 0x1908, 0x1406, (k ? B : A).data()); }
        size_t dif = 0; for (size_t i = 0; i < A.size(); i++) if (A[i] != B[i]) { dif++; if (dif < 13) std::fprintf(stderr, "[sombraclip] pixel %zu,%zu canal %zu: %.6f / %.6f\n", i / 4 % vp[2], i / 4 / vp[2], i & 3, A[i], B[i]); } static long tn = 0, tm = 0, nd = 0; nd++; tn += (long)n[0]; tm += n[0] != n[1] || dif;
        std::fprintf(stderr, "[sombraclip] calculados %llu -> %llu, pasan %llu / %llu, valores distintos %zu; total %ld dibujos, %ld pixeles, %ld dibujos distintos\n", (unsigned long long)c[0], (unsigned long long)c[1], (unsigned long long)n[0], (unsigned long long)n[1], dif, nd, tn, tm); }
        glUseProgram((GLuint)pNue); glEnable(GL_BLEND); glEnable(GL_DEPTH_TEST); PrepState(regs, ps, &V); d.m[3] = mS; BindVS(d, &V, regs);
    }
    if (dlog && g_capaAct && entera && isrc == &filt)
    {   // el filtro de triangulos: con la lista entera y con la filtrada, ¿pasan los mismos pixeles con opacidad?
        uint64_t n[2]; glColorMask(0, 0, 0, 0);
        for (int k = 0; k < 2; k++) { GLuint q; glGenQueries(1, &q); glBeginQuery(GL_SAMPLES_PASSED, q); glDrawElements(GL_TRIANGLES, (GLsizei)(k ? filt.n : entera->n), itype, (const void*)(uintptr_t)(k ? filt.off : entera->off)); glEndQuery(GL_SAMPLES_PASSED); glGetQueryObjectui64v(q, GL_QUERY_RESULT, &n[k]); }
        const uint32_t cm = regs[0x2104] & 15; glColorMask(cm & 1, (cm >> 1) & 1, (cm >> 2) & 1, (cm >> 3) & 1);
        static long nd = 0, mal = 0, px = 0, ti = 0, tf = 0; nd++; mal += n[0] != n[1]; px += (long)n[0]; ti += (long)entera->n / 3; tf += (long)filt.n / 3;
        std::fprintf(stderr, "[capastri] dibujo %ld: %llu pixeles con la lista entera, %llu con la filtrada; total %ld distintos, %ld pixeles, triangulos %ld -> %ld\n", nd, (unsigned long long)n[0], (unsigned long long)n[1], mal, px, ti, tf);
    }
    if (dlog && g_capaAct)
    {   // CAPAS: se pintan SOLO los pixeles que se saltarian, con el shader entero: ¿cambia algo el destino?
        GLint cur = 0, vp[4]; glGetIntegerv(0x8B8D, &cur); glGetIntegerv(0x0BA2, vp);
        std::vector<float> A((size_t)vp[2] * vp[3] * 4), B(A.size()); while (glGetError()) {}
        Prog& Q = GetProg(ps, &V, true, false, kAlfaGen, 2); const Prog& P0 = *g_capaAct;
        glReadPixels(vp[0], vp[1], vp[2], vp[3], 0x1908, 0x1406, A.data()); const GLenum e1 = glGetError();
        glUseProgram(Q.id); if (Q.locSwz >= 0) glUniform1iv(Q.locSwz, 16, P0.lastSwz); GLuint q; glGenQueries(1, &q); glBeginQuery(GL_SAMPLES_PASSED, q);
        glDrawElements(GL_TRIANGLES, (GLsizei)nEl, itype, (const void*)(uintptr_t)io); glEndQuery(GL_SAMPLES_PASSED); uint64_t n = 0; glGetQueryObjectui64v(q, GL_QUERY_RESULT, &n);
        glReadPixels(vp[0], vp[1], vp[2], vp[3], 0x1908, 0x1406, B.data()); glUseProgram((GLuint)cur); g_gc.prog = (GLuint)cur;
        size_t dif = 0, nn = 0; for (size_t i = 0; i < A.size(); i++) { dif += std::memcmp(&A[i], &B[i], 4) != 0; nn += A[i] != 0.0f; }
        static long td = 0, tp = 0, tc = 0; td++; tp += (long)n; tc += (long)dif; std::fprintf(stderr, "[capas] dibujo %ld: %llu pixeles transparentes pintados, %zu valores distintos (de %zu, %zu no nulos, err %X); total %ld pixeles, %ld distintos\n", td, (unsigned long long)n, dif, A.size(), nn, e1, tp, tc);
    }
    if (dlog) { glGenQueries(2, dq); glBeginQuery(GL_SAMPLES_PASSED, dq[0]); glBeginQuery(0x82F4, dq[1]); }
#endif
    if (hbOk)
    {   // 30CI
        const GLuint ibV = isrc ? isrc->buf : io != SIZE_MAX && g_rings ? g_ringIdx.Buf() : g_ibo; (void)ibV; glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ringIdx.Buf());
        Prog& B = *g_ultVar.P; const bool dos = hb.modo == 2 && hb.cerca; Prog& Z = dos ? GetProg(ps, &V, g_ultVar.noAT, g_ultVar.noSw, g_ultVar.alfa, g_ultVar.capa | 32) : B; Prog& C = dos ? GetProg(ps, &V, g_ultVar.noAT, g_ultVar.noSw, g_ultVar.alfa, g_ultVar.capa | 8) : B;
        auto pon = [&](Prog& Q) { GcProg(Q.id); if (&Q != &B && Q.locSwz >= 0 && (!Q.swzSet || std::memcmp(Q.lastSwz, B.lastSwz, sizeof Q.lastSwz))) { glUniform1iv(Q.locSwz, 16, B.lastSwz); std::memcpy(Q.lastSwz, B.lastSwz, sizeof Q.lastSwz); Q.swzSet = true; } };
        auto pinta = [&](size_t o, size_t n) { if (n) glDrawElements(GL_TRIANGLES, (GLsizei)n, GL_UNSIGNED_SHORT, (const void*)(uintptr_t)(hbOff + o * 2)); };
        auto todo = [&] {
            if (dos)
            {
                
#ifdef __SWITCH__
                pon(Z); GcColorMask(0);
#else
                pon(B);   // (para comprobarlo en el PC: la primera pasada con el dibujo normal; si alguna mata no fuese opaca se mezclaria dos veces y se veria)
#endif
                pinta(0, hb.cerca);
                pon(C); GcColorMask(regs[0x2104] & 15); glDepthFunc(GL_EQUAL); g_gc.depthFunc = GL_EQUAL; GcDepthMask(false); pinta(0, hb.cerca);
                pon(B); glDepthFunc(GL_GEQUAL); g_gc.depthFunc = GL_GEQUAL; GcDepthMask(true); pinta(hb.cerca, hb.lejos);
            }
            else pinta(0, hb.cerca + hb.lejos);
        };
#ifndef __SWITCH__
        if (dlog)
        {   // ¿pinta lo mismo? El dibujo entero como siempre y ordenado, cada uno desde la misma profundidad (copiada) y el mismo color
            glEndQuery(GL_SAMPLES_PASSED); glEndQuery(0x82F4);   // (las de "diblog": no se pueden anidar)
            GLint vp[4], fb = 0; glGetIntegerv(0x0BA2, vp); glGetIntegerv(0x8CA6, &fb); const size_t np = (size_t)vp[2] * vp[3]; static std::vector<float> A[3]; static std::vector<float> D[3]; GLuint q[2]; glGenQueries(2, q); uint64_t c[2] = {0, 0};
            static GLuint cf = 0, cr = 0; static int cw = 0, ch = 0;
            if (cw != vp[2] || ch != vp[3])
            {
                if (!cf) { glGenFramebuffers(1, &cf); glGenTextures(1, &cr); } cw = vp[2]; ch = vp[3]; GLint at = 0; glActiveTexture(0x84C0); glGetIntegerv(0x8069, &at); glBindTexture(GL_TEXTURE_2D, cr);
                if (kStencil) glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH32F_STENCIL8, cw, ch, 0, GL_DEPTH_STENCIL, GL_FLOAT_32_UNSIGNED_INT_24_8_REV, nullptr); else glTexImage2D(GL_TEXTURE_2D, 0, 0x8CAC, cw, ch, 0, 0x1902, 0x1406, nullptr);
                glBindTexture(GL_TEXTURE_2D, (GLuint)at); glBindFramebuffer(0x8D40, cf); glFramebufferTexture2D(0x8D40, kStencil ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, cr, 0); glBindFramebuffer(0x8D40, (GLuint)fb);
            }
            auto copia = [&](GLuint de, GLuint a, bool ida) { glBindFramebuffer(0x8CA8, de); glBindFramebuffer(0x8CA9, a); if (ida) glBlitFramebuffer(vp[0], vp[1], vp[0] + cw, vp[1] + ch, 0, 0, cw, ch, 0x100, 0x2600); else glBlitFramebuffer(0, 0, cw, ch, vp[0], vp[1], vp[0] + cw, vp[1] + ch, 0x100, 0x2600); glBindFramebuffer(0x8D40, (GLuint)fb); };
            ScissorOff(); glClearColor(0.25f, 0.25f, 0.25f, 1); copia((GLuint)fb, cf, true);
            for (int k = 0; k < 3; k++)
            {   // 0 = como siempre, 1 = ordenado, 2 = fondo sin dibujar
                copia(cf, (GLuint)fb, false); glColorMask(1, 1, 1, 1); glClear(0x4000); g_gc.colorMask = ~0u; pon(B); GcColorMask(regs[0x2104] & 15);
                if (k < 2) { glBeginQuery(0x82F4, q[k]); if (!k) { glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibV); glDrawElements(GL_TRIANGLES, (GLsizei)nEl, itype, (const void*)(uintptr_t)io); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ringIdx.Buf()); } else todo(); glEndQuery(0x82F4); glGetQueryObjectui64v(q[k], GL_QUERY_RESULT, &c[k]); }
                A[k].resize(np * 4); D[k].resize(np); glReadPixels(vp[0], vp[1], vp[2], vp[3], 0x1908, 0x1406, A[k].data()); glReadPixels(vp[0], vp[1], vp[2], vp[3], 0x1902, 0x1406, D[k].data());
            }
            copia(cf, (GLuint)fb, false); size_t px = 0, dc = 0, dz = 0, vis = 0; float mx = 0; for (size_t i = 0; i < np; i++) { px += D[0][i] != D[2][i]; dz += D[0][i] != D[1][i]; float m = 0; for (int j = 0; j < 3; j++) m = std::max(m, std::fabs(A[0][i * 4 + j] - A[1][i * 4 + j])); dc += m != 0; vis += m > 1.0f / 64; mx = std::max(mx, m); }
            std::fprintf(stderr, "[hierba2p] modo %d tri %zu -> %zu + %zu; calculados %llu -> %llu; cubiertos %zu, color distinto %zu (se nota %zu, maxima %.4f), profundidad distinta %zu\n", hb.modo, nEl / 3, hb.cerca / 3, hb.lejos / 3, (unsigned long long)c[0], (unsigned long long)c[1], px, dc, vis, mx, dz);
            pon(B); glBeginQuery(GL_SAMPLES_PASSED, dq[0]); glBeginQuery(0x82F4, dq[1]);
        }
#endif
        todo();
    }
    else
    {
        // (comprobacion 30CS) OBLIVION_SQTODO=1: cada 300 fotogramas, una consulta de pixeles en cada dibujo de un fotograma; 20 despues se suman
        static const bool sqTodo = std::getenv("OBLIVION_SQTODO") != nullptr; static GLuint tq[2048]; static int tn = 0; static uint32_t tf = 0;
        const bool tq1 = sqTodo && sq == 99 && g_frameNo % 300 == 0 && tn < 2048;
        if (sqTodo && tn && g_frameNo - tf >= 20)
        {   uint64_t tot = 0; int nz = 0; GLuint mx = 0; for (int i = 0; i < tn; i++) { GLuint n = 0; glGetQueryObjectuiv(tq[i], 0x8866, &n); tot += n; nz += n != 0; mx = std::max(mx, n); }
            std::fprintf(stderr, "[sqtodo] f%u: %d dibujos, %d con pixeles, %llu pixeles en total, maximo %u\n", tf, tn, nz, (unsigned long long)tot, mx); tn = 0; }
        if (tq1) { if (!tq[tn]) glGenQueries(1, &tq[tn]); if (!tn) tf = g_frameNo; glBeginQuery(0x8914, tq[tn]); }
        if (sq < 48) { glBeginQuery(0x8914 /*GL_SAMPLES_PASSED*/, g_sq[sq].id); g_sq[sq].frame = g_frameNo; }   // 30CS
        constexpr uint32_t cajCls = 0;
        const bool tap = (regs[kTapReg] || cajCls || g_aguaDib) && sq == 99 && !tq1 && TapEmpieza(regs[kTapReg]);   // 30DJ, 30GL
        if (tap) { g_tapQ[(g_tapFin - 1) & 4095].agua = g_aguaDib; g_aguaHecho = g_aguaDib != 0; g_tapHecho = regs[kTapReg] != 0; }
        const bool muda = sq == 99 && (regs[kTapReg] & 0xE0000000u) == (0x80000000u | kTapMuda); const uint32_t cmA = g_gc.colorMask; const bool dmA = g_gc.depthMask != 0;   // 30DM
        if (muda) { GcColorMask(0); GcDepthMask(false); }
        if (terOn) TerrenoPinta(ter);   // 30GV
        else glDrawElements(GL_TRIANGLES, (GLsizei)nEl, itype, (const void*)(uintptr_t)io);
        if (sq < 48) { glEndQuery(0x8914); g_sq[sq].on = true; }
        if (tap) glEndQuery(0x8914);
        if (muda) { GcColorMask(cmA); GcDepthMask(dmA); }
        if (tq1) { glEndQuery(0x8914); tn++; }
#ifndef __SWITCH__
        if (terOn && TerModo() == 2 && sq == 99 && !tq1) TerrenoAudita(ter, V.hash);   // 30GV
#endif
    }
#ifndef __SWITCH__
    if (clipS) for (int k = 3; k < 8; k++) glDisable(GL_CLIP_DISTANCE0 + k);
    if (dlog)
    {
        glEndQuery(GL_SAMPLES_PASSED); glEndQuery(0x82F4); uint64_t r[2] = {0, 0}; glGetQueryObjectui64v(dq[0], GL_QUERY_RESULT, &r[0]); glGetQueryObjectui64v(dq[1], GL_QUERY_RESULT, &r[1]); while (glGetError()) {}
        static int nd = 0; Tex t; const bool ok = (UsedTex(ps) & 1) && LoadTex(regs, 0, t); if (ok) GetTexture(t); const uint32_t* fc = regs + 0x4800; float ref; std::memcpy(&ref, &regs[0x210E], 4);
        std::fprintf(stderr, "[diblog] %d vs %08X ps %08X tri %zu calc %llu pasan %llu prof %08X mezcla %08X alfa %08X ref %.3f mask %X modo %08X destino %08X tex0 %08X %ux%u f%u mips %d/%u fc3 %08X fc4 %08X\n", nd++, V.hash, HashV(ps), nEl / 3, (unsigned long long)r[1], (unsigned long long)r[0],
                     regs[0x2200], regs[0x2201], regs[0x2202], ref, regs[0x2104] & 15, regs[0x2205], regs[0x2001], ok ? t.base : 0u, ok ? t.w : 0u, ok ? t.h : 0u, ok ? (unsigned)t.format : 0u, ok ? (int)g_lastMips : -1, ok ? (unsigned)t.mipMax : 0u, fc[3], fc[4]);
    }
#endif
    if (g_gpuTime) { static const bool porVs = [] { const char* e = std::getenv("OBLIVION_GPUTIME"); return e && !std::strcmp(e, "vs"); }(); QEnd(porVs ? V.hash : PsKey(ps), (uint32_t)(nEl / 3)); }   // 29HB: OBLIVION_GPUTIME=vs agrupa por shader de vertices
    if (!kGlCache) GcClip(false);   // 29CS: se deja activo; los dibujos de la CPU lo apagan
    {
        static int nerr = 0;
        GLenum e = glGetError();
        if (e && nerr++ < 10) std::fprintf(stderr, "[gl] ERROR %04X en un dibujo con vertices en la GPU (vs %08X, %zu indices, %zu dwords de vertices)\n", e, V.hash, nEl, g_vbStage.size());
    }
    g_dirty = true; g_nDrawGL += !(terOn && !ter.n); g_nVsGpu++; g_nTris += nEl / 3;   // 30GV: un terreno sin cuadros a la vista no cuenta como dibujo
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
    auto tr0 = RClk::now();
    struct TR { RClk::time_point t; ~TR() { g_msRead += std::chrono::duration<double, std::milli>(RClk::now() - t).count(); } } tr{tr0};
    w = std::min<uint32_t>(w, FBW); h = std::min<uint32_t>(h, FBH);
    static std::vector<float> tmp;
    tmp.resize((size_t)w * h * 4);
    PcHaz();   // 30BT
    glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, (GLsizei)w, (GLsizei)h, GL_RGBA, GL_FLOAT, tmp.data());
    for (uint32_t y = 0; y < h; y++) std::memcpy(&g_fb[4 * (size_t)y * FBW], &tmp[(size_t)y * w * 4], (size_t)w * 16);
}
}  // namespace glr
