// "dkgl": las ~90 funciones de OpenGL que usa el motor de dibujo (gpu_gl_impl.h), hechas directamente con deko3d, sin Mesa.
// Con OBLIVION_RENDER=deko3d, CreateContext toma estas funciones en vez de las de EGL/Mesa: toda la logica del motor (resolves,
// recortes, volcados a memoria...) sigue igual y debajo dibuja deko3d. Ver docs/deko3d_plan.md.
// - Convenciones de OpenGL: el dispositivo se crea con origen abajo a la izquierda y profundidad -1..1 (dk_core.cpp).
// - Texturas = imagenes deko3d con su bloque de memoria; descriptores en una tabla; muestreadores por combinacion de estado.
// - Datos por dibujo (vertices, indices, constantes) en los anillos del motor (memoria visible por la CPU) o en la memoria
//   transitoria del nucleo; las vallas de OpenGL son envios del nucleo.
// - Shaders: el GLSL del motor se adapta (version 460, bindings explicitos) y se compila con uam; los binarios (DKSH) se guardan
//   en sdmc:/oblivion/cache/dksh y la siguiente vez se cargan sin compilar.
// Todo desde el hilo de la GPU.
#ifdef __SWITCH__
#include "dk_core.h"
#include "glfn.h"
#include "switch_uam.h"
#include "dk_adapt.h"
#include "texdes.h"   // 30GS
#include <switch.h>
#include <sys/stat.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include <cstring>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <pthread.h>
#include <thread>
#include <map>
#include <dirent.h>
#include <string>
#include <unordered_map>
#include <vector>

void LogSync(const char*);   // switch_platform.cpp
void SwitchPinThread(int role, const char* name);   // switch_platform.cpp (29HZ: hilo de los shaders)
void SwitchIoTotals(uint64_t out[3]);               // switch_platform.cpp (29IA: lecturas de ficheros, todos los hilos)
bool SwitchEsConsola();   // switch_platform.cpp (30BT)
extern "C" int DkTestMode();   // display_switch.cpp
bool SwHeapTight();                                 // switch_platform.cpp (29GN)
extern void (*g_lowMemEvict)(size_t, uint32_t);     // gpu_soft.cpp (29GN)
namespace dkgl
{
bool g_planosCull = false;   // 30CI: las distancias 3..7 del dibujo siguiente tiran triangulos enteros en vez de recortar
static int g_dbgN = 0;
static const bool g_dbgOn = std::getenv("OBLIVION_DKTRAZA") != nullptr;
// 29EC: Dbg es una macro: apagado no cuesta ni la llamada ni la evaluacion de sus argumentos
#define Dbg(...) do { if (g_dbgOn) DbgImpl(__VA_ARGS__); } while (0)
static void DbgImpl(const char* fmt, ...)
{
    if (g_dbgN > 4000) return;
    g_dbgN++;
    char b[256]; va_list ap; va_start(ap, fmt); int n = vsnprintf(b, sizeof b - 2, fmt, ap); va_end(ap);
    if (n < 0) return; if (n > 250) n = 250; b[n] = '\n'; b[n + 1] = 0;
    ::LogSync(b);
}
namespace
{
// ---------------------------------------------------------------------------------------------------------------------------------
// Objetos
struct Buf { dk::MemBlock blk; uint32_t size = 0; uint8_t* cpu = nullptr; DkGpuAddr gpu = 0; bool persistent = false;
             uint64_t useSub = ~0ull; std::vector<std::pair<uint32_t, uint32_t>> used; };   // tramos que lee la GPU en el envio useSub
struct Tex
{
    dkc::ImgMem mem; dk::Image img; bool has = false;   // 29IE: mem (antes un bloque propio por textura)
    uint32_t w = 0, h = 0, levels = 1; DkImageFormat fmt = DkImageFormat_RGBA8_Unorm; GLenum ifmt = 0;
    DkImageSwizzle swz[4] = {DkImageSwizzle_Red, DkImageSwizzle_Green, DkImageSwizzle_Blue, DkImageSwizzle_Alpha};
    int maxLevel = 1000; int desc = -1; bool descDirty = true; std::vector<std::pair<uint16_t, int>> alt;   // 30AN: descriptores con otro orden de canales
    bool isBuf = false; GLuint tboBuf = 0;
};
struct Smp { int idx = -1; /* 30CB: descriptor ya buscado */ GLint minF = 0x2702 /*GL_NEAREST_MIPMAP_LINEAR*/, magF = GL_LINEAR, wrapS = GL_REPEAT, wrapT = GL_REPEAT; };
struct Fbo { GLuint color = 0, depth = 0; };
struct Shd { GLenum type = 0; std::string src, log; bool ok = false, pend = false, bad = false; dk::Shader sh{}; uint32_t io = 0; };   // 29HZ: pend = compilandose en segundo plano
struct Prg { std::vector<GLuint> sh; GLuint vs = 0, fs = 0; bool ok = false; GLint swz[16] = {}; uint32_t swzVer = 1; bool hw = false, ioVisto = false; GLuint fs2 = 0; };   // fs2: variante del de pixeles para esta pareja (30AO)   // 30AN: hw = el shader no lleva fsw: el orden de canales va en los descriptores

// 30CB: tabla con un atajo de 256 casillas por delante: cada dibujo hacia ~45 busquedas en las tablas (17 texturas, 16 muestreadores,
// buferes, programas). Los elementos no se mueven de sitio al crecer la tabla; al borrar uno hay que llamar a Suelta.
template <class T> struct Tabla : std::unordered_map<GLuint, T>
{
    T* p[256] = {}; GLuint id[256] = {};
    T* Busca(GLuint k)
    {
        if (!k) return nullptr;
        const uint32_t h = k & 255; if (id[h] == k && p[h]) return p[h];
        auto it = this->find(k); if (it == this->end()) return nullptr;
        id[h] = k; p[h] = &it->second; return p[h];
    }
    void Suelta(GLuint k) { p[k & 255] = nullptr; }
};
Tabla<Buf> g_buf; Tabla<Tex> g_tex; Tabla<Smp> g_smp;
std::unordered_map<GLuint, Fbo> g_fbo; std::unordered_map<GLuint, Shd> g_shd; Tabla<Prg> g_prg;
GLuint g_nextId = 1;
GLuint NewId() { return g_nextId++; }

// ---------------------------------------------------------------------------------------------------------------------------------
// Estado
GLuint g_bArray = 0, g_bElement = 0, g_bUniform = 0, g_bTexBuf = 0, g_bPack = 0, g_bOther = 0;
struct UboBind { GLuint buf = 0; GLintptr off = 0; GLsizeiptr size = 0; } g_ubo[4];
bool g_uboDirty[4] = {true, true, true, true};
int g_unit = 0; GLuint g_unitTex[32] = {}, g_unitSmp[32] = {};
bool g_texDirty = true;
GLuint g_drawFbo = 0, g_readFbo = 0; bool g_fbDirty = true;
GLuint g_prog = 0; bool g_progDirty = true; uint32_t g_swzBound = 0; GLuint g_swzProg = 0;
uint64_t g_vaSub = ~0ull;   // 30AO
bool g_cull = false, g_frontCw = false; DkFace g_cullFace = DkFace_Back;   // 30AN: caras traseras
uint16_t g_texSwz[16] = {0x688, 0x688, 0x688, 0x688, 0x688, 0x688, 0x688, 0x688, 0x688, 0x688, 0x688, 0x688, 0x688, 0x688, 0x688, 0x688};   // 30AN: orden de canales puesto en cada unidad
struct Attr { bool on = false; GLuint buf = 0; uint32_t off = 0, stride = 0; } g_attr[16];
bool g_attrDirty = true;
bool g_depthTest = false, g_stencilTest = false, g_blend = false, g_scissor = false, g_depthClamp = false, g_rastDiscard = false;
GLenum g_depthFunc = GL_LESS; bool g_depthMask = true;
struct StencilFace { GLenum func = GL_ALWAYS; GLint ref = 0; GLuint mask = 0xFF; GLenum sfail = GL_KEEP, zfail = GL_KEEP, zpass = GL_KEEP; GLuint wmask = 0xFF; } g_st[2];
uint32_t g_colorMask = 15;
GLenum g_bSrc = GL_ONE, g_bDst = GL_ZERO, g_bSrcA = GL_ONE, g_bDstA = GL_ZERO, g_bEq = GL_FUNC_ADD, g_bEqA = GL_FUNC_ADD;
GLint g_vp[4] = {0, 0, 1280, 720}, g_sc[4] = {0, 0, 1280, 720};
bool g_stateDirty = true, g_vpDirty = true;
float g_clearC[4] = {0, 0, 0, 0}; double g_clearD = 1.0; GLint g_clearS = 0;
GLint g_unpackRow = 0, g_unpackAlign = 4;
uint64_t g_boundSetsSub = ~0ull;   // envio en el que se enlazaron las tablas de descriptores

// ---------------------------------------------------------------------------------------------------------------------------------
// Tablas de descriptores (imagenes y muestreadores)
constexpr uint32_t kImgDesc = 8192, kSmpDesc = 512;
dk::MemBlock g_descMem; uint8_t* g_descCpu = nullptr; DkGpuAddr g_descGpu = 0;
std::vector<int> g_imgFree; std::deque<std::pair<uint64_t, int>> g_imgFreeLater;
std::unordered_map<uint32_t, int> g_smpIdx; int g_smpN = 0;
bool g_inited = false;

dk::MemBlock g_codeMem; uint32_t g_codeUsed = 0;
constexpr uint32_t kCodeSize = 48u << 20;

// barrera completa: espera a TODO lo anterior (dibujos y copias) e invalida las caches de imagenes, L2 y descriptores
bool g_drawnSinceBarrier = true, g_needBarrier = false, g_descNew = false;
// 29EJ: sin invalidar la L2: los motores de la GPU (3D, 2D, copia) comparten la L2 y ven lo que escriben los otros; solo lo que escribe
// la CPU necesita invalidarla, y eso se hace una vez al empezar cada envio (dkc::Submit). Antes cada barrera la vaciaba entera
// (~900 dibujos, cambios de destino, subidas y copias): la GPU pasaba ~75 ms por fotograma fuera de los dibujos.
// 29GO: cada barrera mete entradas en la cola de envio de la GPU (2048 como mucho; el nucleo rechaza el envio con 2046 o mas:
// cierre 2359-0001 en Queue::flush al cargar un local, con cientos de texturas y una barrera por nivel de mipmap). Se envia antes.
static uint64_t g_barSub = ~0ull; static uint32_t g_barN = 0;
// 29HC: barreras perezosas (OBLIVION_DKBARRERAS=0 vuelve a antes): tras un blit/copia solo se marca g_needBarrier (la pone el siguiente
// dibujo, subida o cambio de destino), y un cambio de destino sin nada dibujado ni pendiente desde la ultima barrera no pone otra.
static bool g_blitPending = false;   // un blit/copia sin barrera detras todavia
static const bool g_barLazy = [] { const char* e = std::getenv("OBLIVION_DKBARRERAS"); return !(e && std::atoi(e) == 0); }();
void LimitSub()
{
    if (g_barSub != dkc::SubNo() || g_barN < 200) return;
    static long n = 0; if (n++ % 50 == 0) std::fprintf(stderr, "[dkgl] envio partido por barreras (%u): %ld veces\n", g_barN, n);
    dkc::Submit();
}
void Barrier(int k) { dkc::g_nBarreras++; dkc::g_nBarK[k & 7]++; if (g_barSub != dkc::SubNo()) { g_barSub = dkc::SubNo(); g_barN = 0; } g_barN++; dkc::Cmd().barrier(DkBarrier_Full, DkInvalidateFlags_Image | (g_descNew ? DkInvalidateFlags_Descriptors : 0)); g_drawnSinceBarrier = false; g_needBarrier = false; g_descNew = false; g_blitPending = false; }
bool InitTables()
{
    if (g_inited) return true;
    g_descMem = dkc::MakeBlock(kImgDesc * sizeof(DkImageDescriptor) + kSmpDesc * sizeof(DkSamplerDescriptor), DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    g_codeMem = dkc::MakeBlock(kCodeSize, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code);
    if (!g_descMem || !g_codeMem) { std::fprintf(stderr, "[dkgl] sin memoria para descriptores/codigo\n"); return false; }
    g_descCpu = (uint8_t*)g_descMem.getCpuAddr(); g_descGpu = g_descMem.getGpuAddr();
    for (int i = kImgDesc - 1; i >= 1; i--) g_imgFree.push_back(i);   // (0 queda libre: textura "ninguna")
    g_inited = true;
    return true;
}
int AllocImgDesc()
{
    while (!g_imgFreeLater.empty() && dkc::SubDone(g_imgFreeLater.front().first)) { g_imgFree.push_back(g_imgFreeLater.front().second); g_imgFreeLater.pop_front(); }
    if (g_imgFree.empty()) { std::fprintf(stderr, "[dkgl] tabla de descriptores llena\n"); return 0; }
    int i = g_imgFree.back(); g_imgFree.pop_back(); return i;
}
void FreeImgDesc(int i) { if (i > 0) g_imgFreeLater.push_back({dkc::SubNo(), i}); }

// descriptor de la vista actual de una textura (uno nuevo cada vez que cambia: el anterior puede estar aun en uso por la GPU)
int TexDesc(Tex& t, uint32_t sw = 0x688)
{
    if (!t.has) return 0;
    if (t.descDirty || t.desc <= 0)
    {
        const td::T td_(td::DESCR);   // 30GS
        for (auto& a : t.alt) FreeImgDesc(a.second);
        t.alt.clear();
        FreeImgDesc(t.desc);
        t.desc = AllocImgDesc();
        dk::ImageView v{t.img};
        if (!t.isBuf)
        {
            v.setSwizzle(t.swz[0], t.swz[1], t.swz[2], t.swz[3]);
            uint32_t n = std::min<uint32_t>(t.levels, (uint32_t)std::max(0, t.maxLevel) + 1);
            v.setMipLevels(0, n);
        }
        dk::ImageDescriptor d; d.initialize(v);
        std::memcpy(g_descCpu + t.desc * sizeof(DkImageDescriptor), &d, sizeof d);
        g_descNew = true;   // la GPU guarda descriptores en cache (por lineas): hay que invalidarla antes de dibujar
        t.descDirty = false;
        g_texDirty = true;
    }
    if (sw != 0x688 && !t.isBuf)
    {   // 30AN: la misma textura con el orden de canales que pide la constante de textura de la Xbox (3 bits por canal: 0-3, 4 = 0, 5 = 1)
        for (auto& a : t.alt) if (a.first == sw) return a.second;
        DkImageSwizzle z[4];
        for (int k = 0; k < 4; k++) { const uint32_t m = (sw >> (3 * k)) & 7; z[k] = m < 4 ? t.swz[m] : m == 4 ? DkImageSwizzle_Zero : DkImageSwizzle_One; }
        const int i = AllocImgDesc(); if (i <= 0) return t.desc;
        dk::ImageView v{t.img}; v.setSwizzle(z[0], z[1], z[2], z[3]);
        v.setMipLevels(0, std::min<uint32_t>(t.levels, (uint32_t)std::max(0, t.maxLevel) + 1));
        dk::ImageDescriptor d; d.initialize(v);
        std::memcpy(g_descCpu + i * sizeof(DkImageDescriptor), &d, sizeof d);
        g_descNew = true; t.alt.push_back({(uint16_t)sw, i});
        return i;
    }
    return t.desc;
}
DkFilter Flt(GLint f) { return (f == GL_NEAREST || f == GL_NEAREST_MIPMAP_NEAREST || f == 0x2702 /*NEAREST_MIPMAP_LINEAR*/) ? DkFilter_Nearest : DkFilter_Linear; }
DkMipFilter MipFlt(GLint f) { return (f == GL_NEAREST || f == GL_LINEAR) ? DkMipFilter_None : ((f == GL_NEAREST_MIPMAP_NEAREST || f == 0x2701 /*LINEAR_MIPMAP_NEAREST*/) ? DkMipFilter_Nearest : DkMipFilter_Linear); }
DkWrapMode Wrap(GLint w) { return w == GL_REPEAT ? DkWrapMode_Repeat : (w == GL_MIRRORED_REPEAT ? DkWrapMode_MirroredRepeat : (w == GL_CLAMP_TO_BORDER ? DkWrapMode_ClampToBorder : DkWrapMode_ClampToEdge)); }
int SmpDesc(const Smp& s)
{
    uint32_t key = (uint32_t)(s.minF & 0xFFFF) * 31u ^ ((uint32_t)s.magF << 16) ^ ((uint32_t)s.wrapS * 7u) ^ ((uint32_t)s.wrapT * 131u);
    auto it = g_smpIdx.find(key);
    if (it != g_smpIdx.end()) return it->second;
    if (g_smpN >= (int)kSmpDesc) return 0;
    int i = g_smpN++;
    dk::Sampler sm; sm.setFilter(Flt(s.minF), Flt(s.magF), MipFlt(s.minF)).setWrapMode(Wrap(s.wrapS), Wrap(s.wrapT), DkWrapMode_ClampToEdge);
    dk::SamplerDescriptor d; d.initialize(sm);
    std::memcpy(g_descCpu + kImgDesc * sizeof(DkImageDescriptor) + i * sizeof(DkSamplerDescriptor), &d, sizeof d);
    g_descNew = true;
    g_smpIdx[key] = i;
    return i;
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Imagenes
DkImageFormat MapFmt(GLenum ifmt, GLenum fmt, GLenum type)
{
    switch (ifmt)
    {
        case GL_RGBA8: return DkImageFormat_RGBA8_Unorm;
        case GL_RGBA16: return DkImageFormat_RGBA16_Unorm;
        case GL_RGBA16F: return DkImageFormat_RGBA16_Float;
        case 0x8C3A /*GL_R11F_G11F_B10F*/: return DkImageFormat_RG11B10_Float;   // 30CN
        case GL_RGBA32F: return DkImageFormat_RGBA32_Float;
        case GL_R32F: return DkImageFormat_R32_Float;
        case GL_R8: return DkImageFormat_R8_Unorm;
        case GL_DEPTH32F_STENCIL8: return DkImageFormat_ZF32_X24S8;
        case GL_DEPTH_COMPONENT32F: return DkImageFormat_ZF32;
        case GL_R32UI: return DkImageFormat_R32_Uint;
        default: break;
    }
    (void)fmt; (void)type;
    std::fprintf(stderr, "[dkgl] formato interno %X sin soporte: RGBA8\n", ifmt);
    return DkImageFormat_RGBA8_Unorm;
}
uint32_t Bpp(DkImageFormat f)
{
    switch (f)
    {
        case DkImageFormat_R8_Unorm: return 1;
        case DkImageFormat_RGBA16_Unorm: case DkImageFormat_RGBA16_Float: case DkImageFormat_ZF32_X24S8: return 8;
        case DkImageFormat_RGBA32_Float: return 16;
        default: return 4;
    }
}
bool IsDepth(DkImageFormat f) { return f == DkImageFormat_ZF32_X24S8 || f == DkImageFormat_ZF32; }
// 29HA: formatos comprimidos (bloques de 4x4)
bool IsBC(DkImageFormat f) { return f == DkImageFormat_RGBA_BC1 || f == DkImageFormat_RGBA_BC2 || f == DkImageFormat_RGBA_BC3 || f == DkImageFormat_R_BC4_Unorm || f == DkImageFormat_RG_BC5_Unorm; }
DkImageFormat MapBC(GLenum ifmt)
{
    switch (ifmt)
    {
        case GL_COMPRESSED_RGBA_S3TC_DXT1_EXT: return DkImageFormat_RGBA_BC1;
        case GL_COMPRESSED_RGBA_S3TC_DXT3_EXT: return DkImageFormat_RGBA_BC2;
        case GL_COMPRESSED_RGBA_S3TC_DXT5_EXT: return DkImageFormat_RGBA_BC3;
        case GL_COMPRESSED_RED_RGTC1: return DkImageFormat_R_BC4_Unorm;
        case GL_COMPRESSED_RG_RGTC2: return DkImageFormat_RG_BC5_Unorm;
        default: return DkImageFormat_None;
    }
}
void MakeImage(Tex& t, uint32_t w, uint32_t h, uint32_t levels, DkImageFormat f)
{
    dkc::FreeLater(t.mem);
    uint32_t flags = DkImageFlags_Usage2DEngine | DkImageFlags_UsageRender;
    if (IsDepth(f)) flags = DkImageFlags_UsageRender;   // (sin compresion por hardware: Eden se cerraba al crearla)
    if (IsBC(f)) flags = 0;   // 29HA: comprimida: solo se lee
    {   // 30BT: compresion por hardware (sin perdida) de los destinos grandes: la GPU mueve menos memoria. Medido en la consola (1080p, velocidad
        // de serie, plaza de la ciudad): 52 -> 45 ms por fotograma. OBLIVION_DKCOMP = suma de 1 color, 2 profundidad; 0 la quita. Por defecto
        // solo en la consola de verdad: el emulador Eden se cerraba al crear la profundidad comprimida.
        static const int kComp = [] { const char* e = std::getenv("OBLIVION_DKCOMP"); return e ? std::atoi(e) : ::SwitchEsConsola() ? 3 : 0; }();
        if (kComp && levels == 1 && w >= 1024 && h >= 600 && ((IsDepth(f) && (kComp & 2)) || (f == DkImageFormat_RGBA16_Float && (kComp & 1))))
        { flags |= DkImageFlags_HwCompression; static int nl = 0; if (nl++ < 12) std::fprintf(stderr, "[dkgl] destino %ux%u con compresion (formato %d)\n", w, h, (int)f); }
    }
    dk::ImageLayout l;
    {
        const td::T td_(td::IMAGEN);   // 30GS
        dk::ImageLayoutMaker mk{dkc::Dev()}; mk.setFormat(f).setDimensions(w, h).setMipLevels(levels);
        static const bool kTile = [] { const char* e = std::getenv("OBLIVION_DKTESELA"); return !(e && std::atoi(e) == 0); }();
        if (IsBC(f) && kTile)
        {   // 29HC: deko3d elige la altura de tesela con 1,5 veces la imagen redondeando arriba: una BC de 32 texels (8 filas de bloques)
            // quedaba con teselas de 2 GOB (16 filas) y la copia y el muestreo no coincidian (barra de carga rota; la relectura salia
            // igual porque usa la misma copia). Aqui la tesela nunca es mas alta que la imagen. OBLIVION_DKTESELA=0 lo quita.
            const uint32_t gobs = std::max(1u, ((h + 3) / 4) / 8);
            const DkTileSize ts = gobs >= 16 ? DkTileSize_SixteenGobs : gobs >= 8 ? DkTileSize_EightGobs : gobs >= 4 ? DkTileSize_FourGobs : gobs >= 2 ? DkTileSize_TwoGobs : DkTileSize_OneGob;
            mk.setFlags(flags | DkImageFlags_CustomTileSize).setTileSize(ts);
        }
        else mk.setFlags(flags);
        mk.initialize(l);
    }
    const td::T tm_(td::MEMORIA);   // 30GS (hasta el final: reservar e iniciar la imagen)
    {   // 29GN: al cargar una zona se crean ~200 MB de texturas en un solo "fotograma": cada 32 MB se mira si queda memoria
        static size_t made = 0; made += (size_t)l.getSize();
        if (made >= (32u << 20)) { made = 0; if (::SwHeapTight() && ::g_lowMemEvict) { ::g_lowMemEvict(96u << 20, 20); dkc::WaitSub(dkc::Submit()); } }
    }
    t.mem = dkc::AllocImg((uint32_t)l.getSize(), l.getAlignment());
    if (!t.mem) { std::fprintf(stderr, "[dkgl] sin memoria para una imagen %ux%u\n", w, h); t.has = false; return; }
    t.img.initialize(l, t.mem.blk, t.mem.off);
    t.has = true; t.w = w; t.h = h; t.levels = levels; t.fmt = f; t.descDirty = true; t.isBuf = false;
    g_fbDirty = true;   // 29DW: si estaba enlazada como destino de dibujo, el enlace apuntaba a la memoria vieja (ya liberada: fallo de la GPU)
}
// sube filas (con conversion de BGRA->RGBA si hace falta) por franjas que caben en la memoria transitoria
long g_texUpN = 0; uint64_t g_texUpB = 0;   // 29IA: subidas de texturas (para [tiron])
void Upload(Tex& t, uint32_t level, uint32_t x, uint32_t y, uint32_t w, uint32_t h, GLenum fmt, GLenum type, const void* data)
{
    if (!data || !t.has) return;
    const uint32_t srcBpp = (fmt == GL_RED ? 1 : 4) * (type == GL_FLOAT ? 4 : type == GL_UNSIGNED_SHORT ? 2 : 1);
    const uint32_t rowLen = g_unpackRow > 0 ? (uint32_t)g_unpackRow : w;
    uint32_t srcPitch = rowLen * srcBpp; if (g_unpackAlign > 1) srcPitch = (srcPitch + g_unpackAlign - 1) / g_unpackAlign * g_unpackAlign;
    const uint32_t dstRow = w * srcBpp;
    g_texUpN++; g_texUpB += (uint64_t)dstRow * h;   // 29IA
    const bool swapRB = fmt == GL_BGRA;
    dk::ImageView v{t.img}; v.setMipLevels(level, 1);
    { const td::T to_(td::ORDENES); dkc::g_nSubidas++; if (g_drawnSinceBarrier || g_blitPending) { dkc::g_nBarDibujo++; Barrier(1); } }   // los dibujos anteriores pueden estar leyendo la imagen todavia
    g_needBarrier = true;                 // y el siguiente dibujo debe esperar a la copia
    dk::CmdBuf cmd = dkc::Cmd();
    for (uint32_t r0 = 0; r0 < h;)
    {
        uint32_t rows = std::max<uint32_t>(1, std::min<uint32_t>(h - r0, ((1u << 20) - 512) / std::max<uint32_t>(dstRow, 1)));
        const td::T tc_(td::COPIA);   // 30GS
        uint8_t* cpu; DkGpuAddr gpu;
        if (!dkc::Transient(rows * dstRow, 256, cpu, gpu)) { std::fprintf(stderr, "[dkgl] fila de textura demasiado grande (%u bytes)\n", dstRow); return; }
        for (uint32_t r = 0; r < rows; r++)
        {
            const uint8_t* s = (const uint8_t*)data + (size_t)(r0 + r) * srcPitch;
            uint8_t* d = cpu + (size_t)r * dstRow;
            if (!swapRB) std::memcpy(d, s, dstRow);
            else for (uint32_t i = 0; i < w; i++) { d[4 * i] = s[4 * i + 2]; d[4 * i + 1] = s[4 * i + 1]; d[4 * i + 2] = s[4 * i]; d[4 * i + 3] = s[4 * i + 3]; }
        }
        cmd.copyBufferToImage({gpu, dstRow, rows}, v, {x, y + r0, 0, w, rows, 1}, 0);
        r0 += rows;
    }
}
Tex* BoundTex() { return g_tex.Busca(g_unitTex[g_unit]); }
Buf* BoundBuf(GLenum target)
{
    GLuint id = target == GL_ARRAY_BUFFER ? g_bArray : target == GL_ELEMENT_ARRAY_BUFFER ? g_bElement : target == GL_UNIFORM_BUFFER ? g_bUniform
              : target == GL_TEXTURE_BUFFER ? g_bTexBuf : target == GL_PIXEL_PACK_BUFFER ? g_bPack : g_bOther;
    return g_buf.Busca(id);
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Shaders: adaptacion del GLSL del motor a uam y cache de binarios
std::string Adapt(const std::string& in, GLenum type) { return DkAdaptGlsl(in, type == GL_VERTEX_SHADER); }   // 29IJ: en dk_adapt.h (el PC tambien la usa)
uint64_t Fnv(const std::string& s) { uint64_t h = 1469598103934665603ull; for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; } return h; }
struct DkshHeader { uint32_t magic, header_sz, control_sz, code_sz, programs_off, num_programs; };
// 30CM: binarios de la cache compilados con uam sin patches/uam-textura-sin-doble.patch: una instruccion emitida a la vez (espera 0 +
// "yield") con la lectura de textura siguiente da resultados malos en la Switch (30CL). Cuenta esos pares en el codigo de cada programa
// (cabecera de 0x50 bytes en entrypoint; grupos de 32 bytes: palabra de control con 3 x 21 bits + 3 instrucciones). Opcodes 0xC0-0xDF =
// familia de texturas (TEX, TEXS, TLD, TLDS, TLD4...); si alguno no lo fuera, solo se compilaria otra vez sin necesidad.
int DobleTex(const std::vector<unsigned char>& b)
{
    if (b.size() < sizeof(DkshHeader)) return 0;
    DkshHeader h; std::memcpy(&h, b.data(), sizeof h);
    if ((size_t)h.control_sz + h.code_sz > b.size() || h.num_programs > 8) return 0;
    int hits = 0;
    for (uint32_t p = 0; p < h.num_programs; p++)
    {
        const size_t ph = h.programs_off + (size_t)p * 64; if (ph + 8 > b.size()) break;
        uint32_t ep; std::memcpy(&ep, b.data() + ph + 4, 4);
        uint32_t prevC = 0; bool hay = false;
        for (size_t g = (size_t)h.control_sz + ep + 0x50; g + 32 <= (size_t)h.control_sz + h.code_sz; g += 32)
        {
            uint64_t w[4]; std::memcpy(w, b.data() + g, 32);
            for (int k = 0; k < 3; k++)
            {
                const uint32_t c = (uint32_t)(w[0] >> (21 * k)) & 0x1FFFFF; const uint32_t op = (uint32_t)(w[k + 1] >> 56);
                if (hay && (prevC & 0x1F) == 0x10 && op >= 0xC0 && op <= 0xDF) hits++;
                prevC = c; hay = true;
            }
        }
    }
    return hits;
}
uint32_t g_ioMask = 0;   // 30AO: del ultimo LoadDksh: interpolantes que saca (vertices) o lee (pixeles) de verdad el codigo, segun la cabecera SPH
bool LoadDksh(const std::vector<unsigned char>& b, dk::Shader& out)
{
    if (b.size() < sizeof(DkshHeader)) return false;
    DkshHeader h; std::memcpy(&h, b.data(), sizeof h);
    if (h.control_sz + h.code_sz > b.size()) return false;
    uint32_t off = (g_codeUsed + DK_SHADER_CODE_ALIGNMENT - 1) & ~(DK_SHADER_CODE_ALIGNMENT - 1);
    if (off + h.code_sz > kCodeSize) { std::fprintf(stderr, "[dkgl] memoria de shaders llena\n"); return false; }
    std::memcpy((uint8_t*)g_codeMem.getCpuAddr() + off, b.data() + h.control_sz, h.code_sz);
    g_codeUsed = off + h.code_sz;
    dk::ShaderMaker{g_codeMem, off}.setControl(b.data()).setProgramId(0).initialize(out);
    g_ioMask = 0;
    if (h.code_sz >= 0x80)
    {   const uint8_t* sp = b.data() + h.control_sz + 0x30; const int ty = sp[0] & 31;   // 1 = vertices, 2 = pixeles
        for (int k = 0; k < 15; k++) if (ty == 2 ? sp[0x18 + k] != 0 : ((sp[0x36 + k / 2] >> (4 * (k & 1))) & 15) != 0) g_ioMask |= 1u << k; }
    return out.isValid();
}
long g_nCompiled = 0, g_nCached = 0; double g_msCompile = 0;
// 29HZ: compilacion de shaders en segundo plano. Antes cada shader nuevo se compilaba con uam en el hilo de la GPU y paraba el fotograma
// (de media ~0,5 s, alguno 4 s; en la ciudad la primera vez ~28 s de paradas en total). Ahora, si no esta en la cache de la SD, se le da
// por compilado al motor (si no, mandaria sus dibujos a la CPU), se encarga al hilo "shaders" (nucleo 2, prioridad minima) y los dibujos
// que lo usan se saltan hasta que llega (el objeto tarda un momento en salir). uam no admite varios hilos: solo lo usa ese hilo.
// El mismo hilo precompila, cuando no tiene encargos, los shaders de pixeles del paquete del juego (Precompile, desde gpu_gl_impl.h).
// OBLIVION_SHASYNC=0 vuelve a compilar en el hilo de la GPU.
struct ShJob { std::string src, fn; int stage; bool pre; };
struct ShDone { std::string fn; std::vector<unsigned char> bin; double ms; bool ok, pre; };
std::mutex g_sjMu; std::condition_variable g_sjCv; std::deque<ShJob> g_sjQ, g_sjPre; std::deque<ShDone> g_sjDone;
std::atomic<int> g_sjNDone{0}; std::atomic<int> g_sjPreLeft{0}; std::mutex g_uamMu; long g_shBadN = 0;
std::unordered_map<std::string, std::vector<GLuint>> g_sjWait;   // (solo el hilo de la GPU) fichero -> shaders que lo esperan
long g_shSkip = 0, g_shAsync = 0, g_shPreDone = 0, g_shPreHave = 0, g_shPreFail = 0; double g_msAsync = 0, g_msLoad = 0; int g_shPendN = 0;
std::atomic<long long> g_sjPreUs{0}, g_sjPreFin{0};   // 30DI: lo que tardo la ultima precompilacion real y cuando termino (us)
long long ShAhoraUs() { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
bool ShPrePrueba() { static const bool v = [] { const char* e = std::getenv("OBLIVION_SHPRE_PRUEBA"); return e && std::atoi(e) != 0; }(); return v; }   // 30DI: como recien estrenada: compila aunque ya este, sin guardar
bool ShAsync() { static const bool v = [] { const char* e = std::getenv("OBLIVION_SHASYNC"); return !(e && std::atoi(e) == 0); }(); return v; }
bool ReadFile(const char* fn, std::vector<unsigned char>& bin)
{
    bin.clear();
    FILE* f = std::fopen(fn, "rb"); if (!f) return false;
    std::fseek(f, 0, SEEK_END); long n = std::ftell(f); std::rewind(f); bin.resize(n > 0 ? n : 0);
    if (n <= 0 || std::fread(bin.data(), 1, n, f) != (size_t)n) bin.clear();
    std::fclose(f); return !bin.empty();
}
// 30BI: todos los shaders ya compilados, en memoria (~13 MB). Leer cada uno de la SD costaba 8 ms en el hilo de la GPU, justo al aparecer algo
// nuevo en pantalla (4-7 a la vez = un tiron). Un hilo los carga al arrancar: primero el paquete (dksh/todos.pack, una sola lectura) y luego
// los ficheros sueltos que falten; si habia bastantes sueltos, rehace el paquete. Los .dksh siguen siendo la copia buena: el paquete se puede
// borrar cuando se quiera. Mientras carga (o si falla) todo va como antes. OBLIVION_SHPACK=0 lo quita.
const char* kDkshDir = "sdmc:/oblivion/cache/dksh/"; const char* kPack = "sdmc:/oblivion/cache/dksh/todos.pack";
std::mutex g_memMu; std::unordered_map<uint64_t, std::vector<unsigned char>> g_memSh; std::atomic<bool> g_memLista{false};
uint32_t Suma32(const unsigned char* p, size_t n) { uint32_t h = 2166136261u; for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u; return h; }
bool ClaveFn(const char* fn, uint64_t& k)
{   // .../<16 cifras hex>.dksh
    const char* b = std::strrchr(fn, '/'); b = b ? b + 1 : fn; if (std::strlen(b) != 21 || std::strcmp(b + 16, ".dksh")) return false;
    char t[17]; std::memcpy(t, b, 16); t[16] = 0; char* e = nullptr; k = std::strtoull(t, &e, 16); return e == t + 16;
}
bool MemTiene(const std::string& fn) { uint64_t k; if (!ClaveFn(fn.c_str(), k)) return false; std::lock_guard<std::mutex> l(g_memMu); return g_memSh.count(k) != 0; }
void MemPon(const std::string& fn, const std::vector<unsigned char>& b) { uint64_t k; if (b.empty() || !ClaveFn(fn.c_str(), k)) return; std::lock_guard<std::mutex> l(g_memMu); g_memSh[k] = b; }
bool LeeSh(const std::string& fn, std::vector<unsigned char>& bin)
{
    uint64_t k;
    if (ClaveFn(fn.c_str(), k)) { std::lock_guard<std::mutex> l(g_memMu); auto it = g_memSh.find(k); if (it != g_memSh.end()) { bin = it->second; return true; } }
    return ReadFile(fn.c_str(), bin);
}
struct PackCab { char m[4]; uint32_t n; }; struct PackE { uint64_t k; uint32_t tam, suma; };
void* MemThread(void*)
{
    ::SwitchPinThread(2, "dksh"); svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3E);
    const auto t0 = std::chrono::steady_clock::now(); long nPack = 0, nSuel = 0, mal = 0, nViejo = 0; size_t tot = 0;
    {
        std::vector<unsigned char> b; PackCab c;
        if (ReadFile(kPack, b) && b.size() >= sizeof c && (std::memcpy(&c, b.data(), sizeof c), !std::memcmp(c.m, "DKP1", 4)) && c.n < 100000)
        {
            size_t p = sizeof c;
            for (uint32_t i = 0; i < c.n; i++)
            {
                PackE e; if (b.size() - p < sizeof e) { mal++; break; }
                std::memcpy(&e, b.data() + p, sizeof e); p += sizeof e;
                if (b.size() - p < e.tam) { mal++; break; }
                if (e.tam && Suma32(b.data() + p, e.tam) == e.suma)
                {
                    std::vector<unsigned char> v(b.begin() + p, b.begin() + p + e.tam);
                    if (DobleTex(v)) { nViejo++; mal++; }   // 30CM: compilado con el fallo de uam: fuera (se compila otra vez al usarlo y el paquete se rehace)
                    else { tot += e.tam; nPack++; std::lock_guard<std::mutex> l(g_memMu); g_memSh.emplace(e.k, std::move(v)); }
                }
                else mal++;
                p += e.tam;
            }
        }
    }
    const double msP = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::vector<std::string> fs;
    if (DIR* d = opendir(kDkshDir)) { while (dirent* e = readdir(d)) { uint64_t k; if (ClaveFn(e->d_name, k)) fs.push_back(std::string(kDkshDir) + e->d_name); } closedir(d); }
    for (auto& fn : fs)
    {
        if (MemTiene(fn)) continue;
        std::vector<unsigned char> b; if (ReadFile(fn.c_str(), b)) { if (DobleTex(b)) nViejo++; else { nSuel++; tot += b.size(); MemPon(fn, b); } }
        svcSleepThread(2000000);   // sin acaparar la SD mientras arranca el juego
    }
    g_memLista = true;
    if (nViejo) std::fprintf(stderr, "[shaders] %ld con el fallo de uam de 30CL: se compilaran otra vez al usarlos\n", nViejo);
    std::fprintf(stderr, "[shaders] en memoria: %ld del paquete (%.0f ms), %ld sueltos, %.1f MB, %ld estropeados; %.1f s en total\n", nPack, msP, nSuel, tot / 1e6, mal,
                 std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    if (nSuel > 20 || mal)
    {   // se escribe en un fichero aparte y se cambia el nombre al final: si se corta la luz, queda el de antes o ninguno
        std::vector<unsigned char> o; PackCab c{{'D', 'K', 'P', '1'}, 0};
        { std::lock_guard<std::mutex> l(g_memMu); c.n = (uint32_t)g_memSh.size(); o.reserve(tot + tot / 8 + c.n * sizeof(PackE) + 64);
          o.insert(o.end(), (unsigned char*)&c, (unsigned char*)&c + sizeof c);
          for (auto& [k, v] : g_memSh) { PackE e{k, (uint32_t)v.size(), Suma32(v.data(), v.size())}; o.insert(o.end(), (unsigned char*)&e, (unsigned char*)&e + sizeof e); o.insert(o.end(), v.begin(), v.end()); } }
        const std::string tmp = std::string(kPack) + ".tmp"; bool ok = false;
        if (FILE* f = std::fopen(tmp.c_str(), "wb"))
        {
            ok = true; for (size_t p = 0; ok && p < o.size(); p += 1u << 18) { const size_t n = std::min<size_t>(1u << 18, o.size() - p); ok = std::fwrite(o.data() + p, 1, n, f) == n; svcSleepThread(5000000); }
            if (std::fclose(f)) ok = false;
        }
        if (ok) { std::remove(kPack); ok = std::rename(tmp.c_str(), kPack) == 0; } else std::remove(tmp.c_str());
        std::fprintf(stderr, "[shaders] paquete %s: %u shaders, %.1f MB\n", ok ? "guardado" : "NO guardado", c.n, o.size() / 1e6);
    }
    return nullptr;
}
// (prueba) OBLIVION_SHPACKTEST=1: carga en primer plano y compara cada shader de la memoria con su fichero. No necesita deko3d (Eden).
void MemPrueba()
{
    MemThread(nullptr); long n = 0, mal = 0, falta = 0;
    if (DIR* d = opendir(kDkshDir))
    {
        while (dirent* e = readdir(d)) { uint64_t k; if (!ClaveFn(e->d_name, k)) continue; const std::string fn = std::string(kDkshDir) + e->d_name; std::vector<unsigned char> a, b;
            n++; if (!MemTiene(fn)) falta++; if (!LeeSh(fn, a) || !ReadFile(fn.c_str(), b) || a != b) mal++; }
        closedir(d);
    }
    std::fprintf(stderr, "[shaders] PRUEBA: %ld ficheros, %ld no estan en memoria, %ld distintos\n", n, falta, mal);
}
void MemStart()
{
    if (const char* e = std::getenv("OBLIVION_SHPACK"); e && std::atoi(e) == 0) return;
    pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 256u << 10); pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_t th; pthread_create(&th, &at, MemThread, nullptr);
}
void* ShThread(void*)
{
    ::SwitchPinThread(2, "shaders");
    svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3F);   // la mas baja: solo usa el nucleo cuando nadie mas lo quiere (sonido, fisica...)
    for (;;)
    {
        ShJob j;
        {
            std::unique_lock<std::mutex> lk(g_sjMu);
            g_sjCv.wait(lk, [] { return !g_sjQ.empty() || !g_sjPre.empty(); });
            if (!g_sjQ.empty()) { j = std::move(g_sjQ.front()); g_sjQ.pop_front(); }
            else { j = std::move(g_sjPre.front()); g_sjPre.pop_front(); }
        }
        ShDone d; d.fn = j.fn; d.pre = j.pre; d.ms = 0;
        struct stat st;
        std::vector<unsigned char> vj;   // 30CM: un fichero viejo con el fallo de uam no cuenta como hecho: se compila otra vez
        const bool prueba = j.pre && ShPrePrueba();   // 30DI
        if (j.pre && !prueba && (MemTiene(j.fn) || (stat(j.fn.c_str(), &st) == 0 && ReadFile(j.fn.c_str(), vj) && !DobleTex(vj)))) d.ok = true;   // ya estaba (lo pidio el juego entretanto)
        else if (!j.pre && LeeSh(j.fn, d.bin) && !DobleTex(d.bin)) d.ok = true;
        else
        {
            auto t0 = std::chrono::steady_clock::now();
            { std::lock_guard<std::mutex> lu(g_uamMu); d.ok = UamCompile(j.stage, j.src.c_str(), d.bin); }
            d.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            if (j.pre) { g_sjPreUs = (long long)(d.ms * 1000); g_sjPreFin = ShAhoraUs(); }   // 30DI: antes de bajar g_sjPreLeft
            if (d.ok && !prueba) { MemPon(j.fn, d.bin); if (FILE* f = std::fopen(j.fn.c_str(), "wb")) { std::fwrite(d.bin.data(), 1, d.bin.size(), f); std::fclose(f); } }
            else if (!j.pre) { if (FILE* f = std::fopen(j.stage ? "sdmc:/oblivion/cache/fallo_ps.glsl" : "sdmc:/oblivion/cache/fallo_vs.glsl", "w")) { std::fputs(j.src.c_str(), f); std::fclose(f); } }
        }
        if (j.pre) { d.bin.clear(); g_sjPreLeft--; }
        std::lock_guard<std::mutex> lk(g_sjMu); g_sjDone.push_back(std::move(d)); g_sjNDone++;
    }
    return nullptr;
}
void ShStart()
{
    static bool started = false; if (started) return; started = true;
    pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 4u << 20 /* como el hilo de la GPU, donde corria uam */); pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    pthread_t th; pthread_create(&th, &at, ShThread, nullptr);
    std::fprintf(stderr, "[shaders] compilacion en segundo plano activa (OBLIVION_SHASYNC=0 la quita)\n");
}
void ShEnqueue(ShJob&& j)
{
    ShStart();
    { std::lock_guard<std::mutex> lk(g_sjMu); (j.pre ? g_sjPre : g_sjQ).push_back(std::move(j)); }
    g_sjCv.notify_one();
}
std::string ShFile(const std::string& src, GLenum type)
{
    char fn[96]; std::snprintf(fn, sizeof fn, "sdmc:/oblivion/cache/dksh/%016llx.dksh", (unsigned long long)(Fnv(src) ^ (type == GL_VERTEX_SHADER ? 0x5653ull : 0x5053ull)));
    return fn;
}
// (hilo de la GPU) recoge lo que ha terminado el hilo de los shaders
void ShPoll()
{
    if (!g_sjNDone.load(std::memory_order_relaxed)) return;
    std::deque<ShDone> done;
    { std::lock_guard<std::mutex> lk(g_sjMu); done.swap(g_sjDone); g_sjNDone = 0; }
    for (ShDone& d : done)
    {
        if (d.pre) { if (!d.ok) g_shPreFail++; else if (d.ms > 0) g_shPreDone++; else g_shPreHave++; continue; }
        auto it = g_sjWait.find(d.fn); if (it == g_sjWait.end()) continue;
        if (d.ms > 0) { g_nCompiled++; g_shAsync++; g_msAsync += d.ms; g_msCompile += d.ms; } else g_nCached++;
        for (GLuint id : it->second)
        {
            auto s = g_shd.find(id); if (s == g_shd.end() || !s->second.pend) continue;
            s->second.pend = false; g_shPendN--;
            if (!d.ok || !LoadDksh(d.bin, s->second.sh)) { s->second.bad = true; g_shBadN++; std::fprintf(stderr, "[dkgl] FALLO compilando un shader de %s en segundo plano; sus dibujos no se haran\n", s->second.type == GL_VERTEX_SHADER ? "vertices" : "pixeles"); }
            s->second.io = g_ioMask;
        }
        if (d.ms > 0 && (g_shAsync % 10) == 1) std::fprintf(stderr, "[shaders] %ld compilados en segundo plano (%.0f ms de media), %ld de la cache, %ld esperando, %ld dibujos saltados\n", g_shAsync, g_msAsync / g_shAsync, g_nCached, (long)g_shPendN, g_shSkip);
        g_sjWait.erase(it);
    }
    g_progDirty = true;
}
bool CompileShd(Shd& s, GLuint id = 0)
{
    if (!InitTables()) return false;
    const std::string src = Adapt(s.src, s.type);
    Dbg("dkgl: compilar shader %s (%zu bytes)", s.type == GL_VERTEX_SHADER ? "VS" : "PS", src.size());
    const std::string fn = ShFile(src, s.type);
    if (s.pend) g_shPendN--;
    if (s.bad) g_shBadN--;
    s.pend = s.bad = false;
    std::vector<unsigned char> bin;
    {
        auto t0 = std::chrono::steady_clock::now();
        const bool got = LeeSh(fn, bin);
        g_msLoad += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        static int nMal = 0;
        if (got && DobleTex(bin)) { if (++nMal <= 20 || nMal % 50 == 0) std::fprintf(stderr, "[dkgl] shader de la cache con el fallo de uam de 30CL (%d en total): se compila otra vez\n", nMal); }
        else if (got && LoadDksh(bin, s.sh)) { s.io = g_ioMask; g_nCached++; return true; }
    }
    if (id && ShAsync())
    {
        s.pend = true; g_shPendN++;
        auto w = g_sjWait.find(fn);
        if (w != g_sjWait.end()) w->second.push_back(id);
        else { g_sjWait[fn].push_back(id); ShEnqueue({src, fn, s.type == GL_VERTEX_SHADER ? 0 : 4, false}); }
        return true;
    }
    auto t0 = std::chrono::steady_clock::now();
    Dbg("dkgl: uam empieza");
    bool okc;
    { std::lock_guard<std::mutex> lu(g_uamMu); okc = UamCompile(s.type == GL_VERTEX_SHADER ? 0 : 4, src.c_str(), bin); }   // (por si el hilo de los shaders existe)
    Dbg("dkgl: uam termina %d (%zu bytes)", (int)okc, bin.size());
    if (!okc)
    {
        s.log = "uam no pudo compilar el shader";
        std::fprintf(stderr, "[dkgl] FALLO compilando un shader de %s; guardado en sdmc:/oblivion/cache/fallo_%s.glsl\n", s.type == GL_VERTEX_SHADER ? "vertices" : "pixeles", s.type == GL_VERTEX_SHADER ? "vs" : "ps");
        if (FILE* f = std::fopen(s.type == GL_VERTEX_SHADER ? "sdmc:/oblivion/cache/fallo_vs.glsl" : "sdmc:/oblivion/cache/fallo_ps.glsl", "w")) { std::fputs(src.c_str(), f); std::fclose(f); }
        return false;
    }
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    g_nCompiled++; g_msCompile += ms;
    MemPon(fn, bin);
    if (FILE* f = std::fopen(fn.c_str(), "wb")) { std::fwrite(bin.data(), 1, bin.size(), f); std::fclose(f); }
    if ((g_nCompiled % 10) == 1) std::fprintf(stderr, "[dkgl] shaders: %ld compilados (%.0f ms de media), %ld de la cache\n", g_nCompiled, g_msCompile / g_nCompiled, g_nCached);
    const bool okl = LoadDksh(bin, s.sh); s.io = g_ioMask; return okl;
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Aplicar el estado antes de dibujar / borrar
uint32_t g_fbW = 1280, g_fbH = 720;
dk::Image* FboColor(GLuint fb, uint32_t& w, uint32_t& h)
{
    if (fb == 0) { dk::Image* img; dkc::AcquireFb(img); w = dkc::g_outW; h = dkc::g_outH; return img; }
    auto it = g_fbo.find(fb); if (it == g_fbo.end()) return nullptr;
    auto t = g_tex.find(it->second.color); if (t == g_tex.end() || !t->second.has) return nullptr;
    w = t->second.w; h = t->second.h; return &t->second.img;
}
bool g_fbHasColor = true;
bool ApplyFb()
{
    if (!g_fbDirty) return true;
    dk::CmdBuf cmd = dkc::Cmd();
    if (!g_barLazy || g_drawnSinceBarrier || g_needBarrier) Barrier(2);
    uint32_t w = 0, h = 0;
    dk::Image* col = FboColor(g_drawFbo, w, h);
    dk::Image* dep = nullptr; uint32_t dw = 0, dh = 0;
    if (g_drawFbo) { auto it = g_fbo.find(g_drawFbo); if (it != g_fbo.end()) { auto t = g_tex.find(it->second.depth); if (t != g_tex.end() && t->second.has) { dep = &t->second.img; dw = t->second.w; dh = t->second.h; } } }
    if (col)
    {
        dk::ImageView cv{*col}; const DkImageView* cvs[1] = {&cv};
        if (dep) { dk::ImageView dv{*dep}; cmd.bindRenderTargets({1u, cvs}, &dv); }
        else cmd.bindRenderTargets({1u, cvs});
        g_fbW = w; g_fbH = h; g_fbHasColor = true;
        dkc::PassMark(w, h, true, dep != nullptr);
    }
    else if (dep)
    {   // solo profundidad (sombras)
        dk::ImageView dv{*dep}; cmd.bindRenderTargets({0u, (const DkImageView* const*)nullptr}, &dv);
        g_fbHasColor = false;
        dkc::PassMark(dw, dh, false, true);
    }
    else return false;   // sin destino valido (textura borrada): no se dibuja (el enlace anterior podria ser memoria liberada)
    g_fbDirty = false; g_vpDirty = true;
    return true;
}
DkCompareOp Cmp(GLenum f) { return (DkCompareOp)(DkCompareOp_Never + (f - GL_NEVER)); }
DkStencilOp SOp(GLenum o)
{
    switch (o) { case GL_ZERO: return DkStencilOp_Zero; case GL_REPLACE: return DkStencilOp_Replace; case GL_INCR: return DkStencilOp_Incr; case GL_DECR: return DkStencilOp_Decr;
                 case GL_INVERT: return DkStencilOp_Invert; case GL_INCR_WRAP: return DkStencilOp_IncrWrap; case GL_DECR_WRAP: return DkStencilOp_DecrWrap; default: return DkStencilOp_Keep; }
}
DkBlendFactor BFac(GLenum f)
{
    switch (f)
    {
        case GL_ZERO: return DkBlendFactor_Zero; case GL_ONE: return DkBlendFactor_One;
        case GL_SRC_COLOR: return DkBlendFactor_SrcColor; case GL_ONE_MINUS_SRC_COLOR: return DkBlendFactor_InvSrcColor;
        case GL_SRC_ALPHA: return DkBlendFactor_SrcAlpha; case GL_ONE_MINUS_SRC_ALPHA: return DkBlendFactor_InvSrcAlpha;
        case GL_DST_ALPHA: return DkBlendFactor_DstAlpha; case GL_ONE_MINUS_DST_ALPHA: return DkBlendFactor_InvDstAlpha;
        case GL_DST_COLOR: return DkBlendFactor_DstColor; case GL_ONE_MINUS_DST_COLOR: return DkBlendFactor_InvDstColor;
        case GL_SRC_ALPHA_SATURATE: return DkBlendFactor_SrcAlphaSaturate;
        case GL_CONSTANT_COLOR: return DkBlendFactor_ConstColor; case GL_ONE_MINUS_CONSTANT_COLOR: return DkBlendFactor_InvConstColor;
        case GL_CONSTANT_ALPHA: return DkBlendFactor_ConstAlpha; case GL_ONE_MINUS_CONSTANT_ALPHA: return DkBlendFactor_InvConstAlpha;
        default: return DkBlendFactor_One;
    }
}
DkBlendOp BOp(GLenum e) { return e == GL_FUNC_SUBTRACT ? DkBlendOp_Sub : e == GL_FUNC_REVERSE_SUBTRACT ? DkBlendOp_RevSub : e == GL_MIN ? DkBlendOp_Min : e == GL_MAX ? DkBlendOp_Max : DkBlendOp_Add; }
void ApplyVpSc()
{
    if (!g_vpDirty) return;
    dk::CmdBuf cmd = dkc::Cmd();
    cmd.setViewports(0, {DkViewport{(float)g_vp[0], (float)g_vp[1], (float)g_vp[2], (float)g_vp[3], 0.0f, 1.0f}});
    if (g_scissor) cmd.setScissors(0, {DkScissor{(uint32_t)std::max(0, g_sc[0]), (uint32_t)std::max(0, g_sc[1]), (uint32_t)std::max(0, g_sc[2]), (uint32_t)std::max(0, g_sc[3])}});
    else cmd.setScissors(0, {DkScissor{0, 0, 16384, 16384}});
    g_vpDirty = false;
}
void ApplyState()
{
    if (!g_stateDirty) return;
    dk::CmdBuf cmd = dkc::Cmd();
    dk::RasterizerState rs; rs.setCullMode(g_cull ? g_cullFace : DkFace_None).setDepthClampEnable(g_depthClamp).setRasterizerEnable(!g_rastDiscard).setFrontFace(g_frontCw ? DkFrontFace_CW : DkFrontFace_CCW);
    cmd.bindRasterizerState(rs);
    dk::ColorState cs; cs.setBlendEnable(0, g_blend);
    cmd.bindColorState(cs);
    dk::ColorWriteState cw; cw.setMask(0, g_colorMask & 15);
    cmd.bindColorWriteState(cw);
    dk::BlendState bs; bs.setColorBlendOp(BOp(g_bEq)).setSrcColorBlendFactor(BFac(g_bSrc)).setDstColorBlendFactor(BFac(g_bDst))
                         .setAlphaBlendOp(BOp(g_bEqA)).setSrcAlphaBlendFactor(BFac(g_bSrcA)).setDstAlphaBlendFactor(BFac(g_bDstA));
    cmd.bindBlendStates(0, {bs});
    dk::DepthStencilState ds;
    ds.setDepthTestEnable(g_depthTest).setDepthWriteEnable(g_depthTest && g_depthMask).setDepthCompareOp(Cmp(g_depthFunc)).setStencilTestEnable(g_stencilTest)
      .setStencilFrontFailOp(SOp(g_st[0].sfail)).setStencilFrontDepthFailOp(SOp(g_st[0].zfail)).setStencilFrontPassOp(SOp(g_st[0].zpass)).setStencilFrontCompareOp(Cmp(g_st[0].func))
      .setStencilBackFailOp(SOp(g_st[1].sfail)).setStencilBackDepthFailOp(SOp(g_st[1].zfail)).setStencilBackPassOp(SOp(g_st[1].zpass)).setStencilBackCompareOp(Cmp(g_st[1].func));
    cmd.bindDepthStencilState(ds);
    cmd.setStencil(DkFace_Front, (uint8_t)g_st[0].wmask, (uint8_t)g_st[0].ref, (uint8_t)g_st[0].mask);
    cmd.setStencil(DkFace_Back, (uint8_t)g_st[1].wmask, (uint8_t)g_st[1].ref, (uint8_t)g_st[1].mask);
    g_stateDirty = false;
}
DkGpuAddr BufAddr(GLuint id) { const Buf* b = g_buf.Busca(id); return b ? b->gpu : 0; }
uint32_t BufSize(GLuint id) { const Buf* b = g_buf.Busca(id); return b ? b->size : 0; }
// 29EA: modo de prueba 1 (foto con L3+R3): cada dibujo se envia y se espera a que la GPU lo termine
void SerialAfterDraw() { if (DkTestMode() & 1) dkc::WaitSub(dkc::SubNo()); }
DkGpuAddr g_attrAddr[16] = {}; uint32_t g_attrSize[16] = {};
void CheckAttrAddrs()
{
    if (g_attrDirty) return;
    for (int a = 0; a < 16; a++)
    {
        if (!g_attr[a].on) continue;
        const Buf* pb = g_buf.Busca(g_attr[a].buf);
        DkGpuAddr ad = pb ? pb->gpu : 0; uint32_t sz = pb ? pb->size : 0;
        if (ad != g_attrAddr[a] || sz != g_attrSize[a]) { g_attrDirty = true; return; }
    }
}
// 30AO: vertices de la Xbox leidos por la unidad de vertices de la GPU (dibujos de DrawVS; un solo uso: se pone antes de cada dibujo).
// El formato se dice como en Xenos; los canales salen en el mismo orden que con las conversiones del shader (el dword ya viene en el
// orden de bytes del host). Los que faltan valen 0, 0, 0, 1, como alli.
DkVtxAttribState g_vaS[16]; DkVtxBufferState g_vaB[16]; DkGpuAddr g_vaAddr[16]; uint32_t g_vaSize[16]; int g_vaNb = 0; uint32_t g_vaKey = 0, g_vaBound = 0; bool g_vaPend = false;
void ApplyVAttribs(dk::CmdBuf cmd)
{
    if (g_vaBound != g_vaKey || g_vaSub != dkc::SubNo())
    {
        cmd.bindVtxAttribState({16u, g_vaS}); cmd.bindVtxBufferState({(uint32_t)g_vaNb, g_vaB});
        g_vaBound = g_vaKey; g_vaSub = dkc::SubNo();
    }
    for (int b = 0; b < g_vaNb; b++) cmd.bindVtxBuffer(b, g_vaAddr[b], g_vaSize[b]);
    g_vaPend = false;
}
bool ApplyDraw()
{
    struct Fin { ~Fin() { g_vaPend = false; } } fin;   // (si el dibujo se salta, los atributos no deben pasar al siguiente)
    if (!InitTables()) return false;
    dk::CmdBuf cmd = dkc::Cmd();
    if (g_boundSetsSub != dkc::SubNo())
    {   // al principio de cada envio: tablas de descriptores e invalidar la cache L2 (la CPU escribe sin pasar por ella)
        cmd.barrier(DkBarrier_None, DkInvalidateFlags_L2Cache | DkInvalidateFlags_Image | DkInvalidateFlags_Shader | DkInvalidateFlags_Descriptors);
        cmd.bindImageDescriptorSet(g_descGpu, kImgDesc);
        cmd.bindSamplerDescriptorSet(g_descGpu + kImgDesc * sizeof(DkImageDescriptor), kSmpDesc);
        g_boundSetsSub = dkc::SubNo();
        g_texDirty = g_progDirty = g_attrDirty = g_stateDirty = g_vpDirty = g_fbDirty = true;
        for (auto& d : g_uboDirty) d = true;
        g_swzBound = 0;
    }
    if (!ApplyFb()) return false;
    ApplyVpSc(); ApplyState();
    Prg* pp = g_prg.Busca(g_prog);
    if (!pp || !pp->ok) return false;
    Prg& P = *pp;
    if (g_shPendN || g_sjNDone.load(std::memory_order_relaxed))
    {   // 29HZ: algun shader aun se esta compilando en segundo plano: este dibujo se salta
        ShPoll();
        const Shd& a = g_shd[P.vs]; const Shd& b = g_shd[P.fs];
        if (a.pend || b.pend) { g_shSkip++; return false; }
    }
    if (g_shBadN && (g_shd[P.vs].bad || g_shd[P.fs].bad)) return false;
    if (g_progDirty)
    {
        if (!P.ioVisto)
        {   // 30AO: ¿lee el de pixeles algo que el de vertices no saca? (no deberia pasar nunca; se apunta para saberlo)
            P.ioVisto = true; const uint32_t vo = g_shd[P.vs].io, pi = g_shd[P.fs].io; static int n = 0, mal = 0; n++;
            if (pi & ~vo)
            {   // valian 0 (el de vertices sacaba siempre los 15). Son casi todos lecturas aparentes: registros que el shader de la Xbox
                // solo usa dentro de una condicion. Variante del shader de pixeles para esta pareja con esos datos a 0 fijo: mismo
                // resultado que antes y sin interpolarlos. Se compila en segundo plano; mientras, se usa el general.
                mal++; std::string src = g_shd[P.fs].src;
                for (int k = 0; k < 15; k++) if (((pi & ~vo) >> k) & 1) { const std::string v = "vI[" + std::to_string(k) + "]"; size_t q = 0; while ((q = src.find(v, q)) != std::string::npos) { src.replace(q, v.size(), "vec4(0.0)"); q += 9; } }
                const uint64_t sk = Fnv(src); static std::unordered_map<uint64_t, GLuint> hechos; GLuint& id = hechos[sk];
                if (!id) { id = NewId(); Shd& ns = g_shd[id]; ns.type = GL_FRAGMENT_SHADER; ns.src = std::move(src); ns.ok = CompileShd(ns, id); }
                if (g_shd[id].ok) P.fs2 = id;
            }
            if (n % 50 == 0) std::fprintf(stderr, "[interpolantes] %d parejas revisadas, %d con variante propia del shader de pixeles\n", n, mal);
        }
        if (P.fs2) { const Shd& f2 = g_shd[P.fs2]; if (f2.bad) P.fs2 = 0; else if (!f2.pend) { P.fs = P.fs2; P.fs2 = 0; } }
        const DkShader* sh[2] = {&g_shd[P.vs].sh, &g_shd[P.fs].sh};
        cmd.bindShaders(DkStageFlag_GraphicsMask, {sh[0], sh[1]});
        g_progDirty = false;
    }
    if (g_swzProg != g_prog || g_swzBound != P.swzVer)
    {   // la tabla de swizzle de las texturas (uSwz[16]) va en el bloque uniforme 3, int con paso de 16 bytes (std140)
        for (int i = 0; i < 16; i++) { const uint16_t w = P.hw ? (uint16_t)(P.swz[i] & 0xFFF) : 0x688; if (g_texSwz[i] != w) { g_texSwz[i] = w; g_texDirty = true; } }   // 30AN
        uint8_t* cpu; DkGpuAddr gpu;
        if (!P.hw && dkc::Transient(256, DK_UNIFORM_BUF_ALIGNMENT, cpu, gpu))
        {
            std::memset(cpu, 0, 256);
            for (int i = 0; i < 16; i++) std::memcpy(cpu + 16 * i, &P.swz[i], 4);
            cmd.bindUniformBuffer(DkStage_Fragment, 3, gpu, 256);
        }
        g_swzProg = g_prog; g_swzBound = P.swzVer;
    }
    for (int i = 0; i < 3; i++)
    {
        if (!g_uboDirty[i]) continue;
        DkGpuAddr a = BufAddr(g_ubo[i].buf);
        if (a)
        {
            uint32_t sz = (uint32_t)(g_ubo[i].size ? g_ubo[i].size : BufSize(g_ubo[i].buf) - g_ubo[i].off);
            sz = std::min<uint32_t>((sz + 255) & ~255u, 0x10000);
            cmd.bindUniformBuffer(DkStage_Vertex, i, a + g_ubo[i].off, sz);
            cmd.bindUniformBuffer(DkStage_Fragment, i, a + g_ubo[i].off, sz);
            Buf& ub = *g_buf.Busca(g_ubo[i].buf);   // (existe: tiene direccion)
            if (ub.useSub != dkc::SubNo()) { ub.useSub = dkc::SubNo(); ub.used.clear(); }
            ub.used.push_back({(uint32_t)g_ubo[i].off, (uint32_t)g_ubo[i].off + sz});
        }
        g_uboDirty[i] = false;
    }
    if (g_texDirty)
    {
        DkResHandle hs[16]; static Smp sinSmp;
        for (int u = 0; u < 16; u++)
        {
            Tex* t = g_tex.Busca(g_unitTex[u]);
            const int img = !t ? 0 : (g_texSwz[u] == 0x688 && t->has && !t->descDirty && t->desc > 0) ? t->desc : TexDesc(*t, g_texSwz[u]);
            Smp* s = g_smp.Busca(g_unitSmp[u]); if (!s) s = &sinSmp;
            if (s->idx < 0) s->idx = SmpDesc(*s);
            const int smp = s->idx;
            hs[u] = dkMakeTextureHandle(img, smp);
        }
        cmd.bindTextures(DkStage_Fragment, 0, {16, hs});
        if (Tex* tb = g_tex.Busca(g_unitTex[16])) { if (sinSmp.idx < 0) sinSmp.idx = SmpDesc(sinSmp); DkResHandle h = dkMakeTextureHandle(TexDesc(*tb), sinSmp.idx); cmd.bindTextures(DkStage_Vertex, 16, {1, &h}); }
        g_texDirty = false;
    }
    if (g_vaPend) { ApplyVAttribs(cmd); g_attrDirty = true; }   // (el siguiente dibujo sin atributos propios vuelve a poner los suyos)
    else if (g_attrDirty)
    {
        g_vaBound = 0;
        DkVtxAttribState as[16]; DkVtxBufferState bs[16]; int nb = 0; GLuint bufs[16]; uint32_t strides[16];
        int nattr = 0;
        for (int a = 0; a < 16; a++)
        {
            as[a] = DkVtxAttribState{};
            if (!g_attr[a].on) { as[a].isFixed = 1; as[a].size = DkVtxAttribSize_4x32; as[a].type = DkVtxAttribType_Float; continue; }
            int bi = -1; for (int k = 0; k < nb; k++) if (bufs[k] == g_attr[a].buf && strides[k] == g_attr[a].stride) bi = k;
            if (bi < 0) { bi = nb++; bufs[bi] = g_attr[a].buf; strides[bi] = g_attr[a].stride; }
            as[a].bufferId = bi; as[a].offset = g_attr[a].off; as[a].size = DkVtxAttribSize_4x32; as[a].type = DkVtxAttribType_Float;
            nattr = a + 1;
        }
        if (nattr == 0) nattr = 1;
        for (int k = 0; k < nb; k++) bs[k] = DkVtxBufferState{strides[k], 0};
        cmd.bindVtxAttribState({16u, as});
        if (nb) cmd.bindVtxBufferState({(uint32_t)nb, bs});
        for (int k = 0; k < nb; k++) cmd.bindVtxBuffer(k, BufAddr(bufs[k]), BufSize(bufs[k]));
        for (int a = 0; a < 16; a++) { g_attrAddr[a] = g_attr[a].on ? BufAddr(g_attr[a].buf) : 0; g_attrSize[a] = g_attr[a].on ? BufSize(g_attr[a].buf) : 0; }
        g_attrDirty = false;
    }
    if (g_needBarrier) Barrier(3);
    else if (g_descNew) { cmd.barrier(DkBarrier_None, DkInvalidateFlags_Descriptors); g_descNew = false; }
    g_drawnSinceBarrier = true;
    return true;
}
}  // namespace

// =================================================================================================================================
// Funciones de OpenGL
const unsigned char* GetString(GLenum n) { Dbg("dkgl: GetString"); return (const unsigned char*)(n == GL_RENDERER ? "deko3d (dkgl)" : n == GL_VERSION ? "4.3 dkgl" : ""); }
GLenum GetError() { Dbg("dkgl: GetError"); return GL_NO_ERROR; }
void GetIntegerv(GLenum p, GLint* v)
{
    Dbg("dkgl: GetIntegerv");
    switch (p)
    {
        case GL_MAX_TEXTURE_BUFFER_SIZE: *v = 1 << 27; break;
        case GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT: *v = 256; break;
        case GL_NUM_PROGRAM_BINARY_FORMATS: *v = 0; break;
        case 0x8B8D /*GL_CURRENT_PROGRAM*/: *v = (GLint)g_prog; break;
        default: *v = 32; break;
    }
}
// ---- shaders y programas ----
GLuint CreateShader(GLenum t) { Dbg("dkgl: CreateShader"); GLuint id = NewId(); g_shd[id].type = t; return id; }
void ShaderSource(GLuint s, GLsizei n, const GLchar* const* str, const GLint* len)
{
    Dbg("dkgl: ShaderSource");
    std::string& d = g_shd[s].src; d.clear();
    for (GLsizei i = 0; i < n; i++) d += len && len[i] >= 0 ? std::string(str[i], len[i]) : std::string(str[i]);
}
void CompileShader(GLuint s) { Dbg("dkgl: CompileShader"); Shd& sh = g_shd[s]; ShPoll(); sh.ok = CompileShd(sh, s); }
void GetShaderiv(GLuint s, GLenum p, GLint* v) { Dbg("dkgl: GetShaderiv"); Shd& sh = g_shd[s]; *v = p == GL_COMPILE_STATUS ? (sh.ok ? 1 : 0) : p == GL_INFO_LOG_LENGTH ? (GLint)sh.log.size() + 1 : 0; }
void GetShaderInfoLog(GLuint s, GLsizei n, GLsizei* len, GLchar* out) { Dbg("dkgl: GetShaderInfoLog"); std::string& l = g_shd[s].log; GLsizei k = std::min<GLsizei>(n - 1, (GLsizei)l.size()); if (k > 0) std::memcpy(out, l.data(), k); if (n > 0) out[std::max(0, k)] = 0; if (len) *len = std::max(0, k); }
GLuint CreateProgram() { Dbg("dkgl: CreateProgram"); GLuint id = NewId(); g_prg[id]; return id; }
void AttachShader(GLuint p, GLuint s) { Dbg("dkgl: AttachShader"); g_prg[p].sh.push_back(s); }
void LinkProgram(GLuint p)
{
    Dbg("dkgl: LinkProgram");
    Prg& P = g_prg[p]; P.vs = P.fs = 0;
    for (GLuint s : P.sh) { auto it = g_shd.find(s); if (it == g_shd.end()) continue; if (it->second.type == GL_VERTEX_SHADER) P.vs = s; else P.fs = s; }
    P.hw = P.fs && g_shd[P.fs].src.find("// swz en la GPU") != std::string::npos;
    P.ok = P.vs && P.fs && g_shd[P.vs].ok && g_shd[P.fs].ok;
}
void GetProgramiv(GLuint p, GLenum q, GLint* v) { Dbg("dkgl: GetProgramiv"); *v = q == GL_LINK_STATUS ? (g_prg[p].ok ? 1 : 0) : q == GL_INFO_LOG_LENGTH ? 1 : 0; }
void GetProgramInfoLog(GLuint, GLsizei n, GLsizei* len, GLchar* out) { Dbg("dkgl: GetProgramInfoLog"); if (n > 0) out[0] = 0; if (len) *len = 0; }
void UseProgram(GLuint p) { Dbg("dkgl: UseProgram"); if (p != g_prog) { g_prog = p; g_progDirty = true; } }
GLint GetUniformLocation(GLuint, const GLchar* name)
{
    Dbg("dkgl: GetUniformLocation");
    if (!std::strcmp(name, "uSwz")) return 1;
    if (!std::strcmp(name, "uVB")) return 200;
    if (name[0] == 'u' && name[1] == 'T' && name[2] >= '0' && name[2] <= '9') return 100 + std::atoi(name + 2);
    return -1;
}
GLuint GetUniformBlockIndex(GLuint, const GLchar* n) { Dbg("dkgl: GetUniformBlockIndex"); return !std::strcmp(n, "PCB") ? 0 : !std::strcmp(n, "CODE") ? 1 : !std::strcmp(n, "VCB") ? 2 : 0xFFFFFFFFu; }
void UniformBlockBinding(GLuint, GLuint, GLuint) { Dbg("dkgl: UniformBlockBinding");}
void Uniform1i(GLint, GLint) {}   // (las unidades de textura van fijas en los bindings del shader)
void Uniform1iv(GLint loc, GLsizei n, const GLint* v)
{
    Dbg("dkgl: Uniform1iv");
    if (loc != 1) return;
    Prg& P = g_prg[g_prog];
    if (std::memcmp(P.swz, v, sizeof(GLint) * std::min(n, 16)) == 0) return;
    std::memcpy(P.swz, v, sizeof(GLint) * std::min(n, 16)); P.swzVer++;
}
void ProgramParameteri(GLuint, GLenum, GLint) { Dbg("dkgl: ProgramParameteri");}
void GetProgramBinary(GLuint, GLsizei, GLsizei* len, GLenum*, void*) { Dbg("dkgl: GetProgramBinary"); if (len) *len = 0; }
void ProgramBinary(GLuint, GLenum, const void*, GLsizei) { Dbg("dkgl: ProgramBinary");}
// ---- buferes ----
void GenBuffers(GLsizei n, GLuint* ids) { Dbg("dkgl: GenBuffers"); for (GLsizei i = 0; i < n; i++) { ids[i] = NewId(); g_buf[ids[i]]; } }
void BindBuffer(GLenum t, GLuint id)
{
    Dbg("dkgl: BindBuffer");
    switch (t)
    {
        case GL_ARRAY_BUFFER: g_bArray = id; break;
        case GL_ELEMENT_ARRAY_BUFFER: g_bElement = id; break;
        case GL_UNIFORM_BUFFER: g_bUniform = id; break;
        case GL_TEXTURE_BUFFER: g_bTexBuf = id; break;
        case GL_PIXEL_PACK_BUFFER: g_bPack = id; break;
        default: g_bOther = id; break;
    }
}
void BufferData(GLenum t, GLsizeiptr size, const void* data, GLenum usage)
{
    Dbg("dkgl: BufferData");
    Buf* b = BoundBuf(t); if (!b || size <= 0) return;
    // datos que cambian en cada dibujo (vertices e indices de la ruta de la CPU, GL_STREAM_DRAW): memoria transitoria (vale hasta que la
    // GPU termine). 29FD: solo con GL_STREAM_DRAW; un bufer creado una vez y actualizado despues con glBufferSubData (GL_DYNAMIC_DRAW,
    // p. ej. los parametros de la ampliacion) necesita memoria propia: la transitoria se reciclaba y se leia/escribia basura.
    uint8_t* cpu; DkGpuAddr gpu;
    if (usage == GL_STREAM_DRAW && (uint32_t)size <= (1u << 20) - 256 && dkc::Transient((uint32_t)size, 256, cpu, gpu))
    {
        if (b->persistent || b->blk) { dkc::DestroyLater(b->blk); b->blk = dk::MemBlock{}; b->persistent = false; }
        b->cpu = cpu; b->gpu = gpu; b->size = (uint32_t)size;
    }
    else
    {
        dkc::DestroyLater(b->blk);
        b->blk = dkc::MakeBlock((uint32_t)size, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
        b->cpu = (uint8_t*)b->blk.getCpuAddr(); b->gpu = b->blk.getGpuAddr(); b->size = (uint32_t)size;
    }
    if (data) std::memcpy(b->cpu, data, size);
    b->used.clear(); b->useSub = ~0ull;
    g_attrDirty = true; for (auto& d : g_uboDirty) d = true;
}
void BufferStorage(GLenum t, GLsizeiptr size, const void* data, GLbitfield)
{
    Dbg("dkgl: BufferStorage");
    Buf* b = BoundBuf(t); if (!b || size <= 0) return;
    dkc::DestroyLater(b->blk);
    b->blk = dkc::MakeBlock((uint32_t)size, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
    b->cpu = (uint8_t*)b->blk.getCpuAddr(); b->gpu = b->blk.getGpuAddr(); b->size = (uint32_t)size; b->persistent = true;
    if (data) std::memcpy(b->cpu, data, size);
}
// En OpenGL cada dibujo ve el contenido que tenia el bufer al pedirlo. Aqui la CPU escribe directamente en la memoria que leera la GPU:
// si el tramo ya lo usa un dibujo del envio en curso, el bufer se copia a memoria nueva antes de escribir (como hace el driver).
void BufferSubData(GLenum t, GLintptr off, GLsizeiptr size, const void* data)
{
    Dbg("dkgl: BufferSubData");
    Buf* b = BoundBuf(t); if (!b || !b->cpu || !data || size <= 0) return;
    if (!b->persistent && b->useSub == dkc::SubNo())
    {
        bool hit = false;
        for (auto& r : b->used) if ((uint32_t)off < r.second && (uint32_t)(off + size) > r.first) { hit = true; break; }
        if (hit)
        {
            uint8_t* cpu; DkGpuAddr gpu; const uint8_t* old = b->cpu;
            // 29FF: si el bufer era transitorio (GL_STREAM_DRAW) la copia tambien lo es (vale para este envio, como el original); si era
            // persistente, la copia necesita su propio bloque: con memoria transitoria se reciclaba al terminar el envio (basura, cierres)
            if (!b->blk && b->size <= (1u << 20) - 256 && dkc::Transient(b->size, 256, cpu, gpu))
            {
                std::memcpy(cpu, old, b->size);
            }
            else
            {
                dk::MemBlock nb = dkc::MakeBlock(b->size, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached);
                if (!nb) return;
                cpu = (uint8_t*)nb.getCpuAddr(); gpu = nb.getGpuAddr(); std::memcpy(cpu, old, b->size);
                if (b->blk) dkc::DestroyLater(b->blk);
                b->blk = nb;
            }
            b->cpu = cpu; b->gpu = gpu; b->used.clear(); b->useSub = ~0ull;
            for (auto& d : g_uboDirty) d = true;
            g_attrDirty = true;
        }
    }
    std::memcpy(b->cpu + off, data, size);
}
void* MapBufferRange(GLenum t, GLintptr off, GLsizeiptr, GLbitfield) { Dbg("dkgl: MapBufferRange"); Buf* b = BoundBuf(t); return b && b->cpu ? b->cpu + off : nullptr; }
GLboolean UnmapBuffer(GLenum) { Dbg("dkgl: UnmapBuffer"); return GL_TRUE; }
void BindBufferBase(GLenum t, GLuint idx, GLuint id) { Dbg("dkgl: BindBufferBase"); BindBuffer(t, id); if (t == GL_UNIFORM_BUFFER && idx < 4) { g_ubo[idx] = {id, 0, 0}; g_uboDirty[idx] = true; } }
void BindBufferRange(GLenum t, GLuint idx, GLuint id, GLintptr off, GLsizeiptr size)
{
    Dbg("dkgl: BindBufferRange");
    BindBuffer(t, id);
    if (t == GL_UNIFORM_BUFFER && idx < 4 && (g_ubo[idx].buf != id || g_ubo[idx].off != off || g_ubo[idx].size != size)) { g_ubo[idx] = {id, off, size}; g_uboDirty[idx] = true; }
}
// ---- atributos ----
void GenVertexArrays(GLsizei n, GLuint* ids) { Dbg("dkgl: GenVertexArrays"); for (GLsizei i = 0; i < n; i++) ids[i] = NewId(); }
void BindVertexArray(GLuint) { Dbg("dkgl: BindVertexArray");}
void EnableVertexAttribArray(GLuint a) { Dbg("dkgl: EnableVertexAttribArray"); if (a < 16 && !g_attr[a].on) { g_attr[a].on = true; g_attrDirty = true; } }
void DisableVertexAttribArray(GLuint a) { Dbg("dkgl: DisableVertexAttribArray"); if (a < 16 && g_attr[a].on) { g_attr[a].on = false; g_attrDirty = true; } }
void VertexAttribPointer(GLuint a, GLint, GLenum, GLboolean, GLsizei stride, const void* ptr)
{
    Dbg("dkgl: VertexAttribPointer");
    if (a >= 16) return;
    Attr n{g_attr[a].on, g_bArray, (uint32_t)(uintptr_t)ptr, (uint32_t)(stride ? stride : 16)};   // (paso 0 en OpenGL = datos seguidos: 4 floats)
    if (n.buf != g_attr[a].buf || n.off != g_attr[a].off || n.stride != g_attr[a].stride) { g_attr[a] = n; g_attrDirty = true; }
}
void VertexAttrib4f(GLuint, GLfloat, GLfloat, GLfloat, GLfloat) { Dbg("dkgl: VertexAttrib4f");}
// ---- dibujo ----
void DrawElements(GLenum mode, GLsizei count, GLenum type, const void* off)
{
    Dbg("dkgl: DrawElements");
    Dbg("dkgl: DrawElements %d", (int)count);
    if (mode != GL_TRIANGLES || (type != GL_UNSIGNED_INT && type != GL_UNSIGNED_SHORT) || count <= 0) return;   // 29FL: 16 bits (cache de indices)
    CheckAttrAddrs();   // 29EC: solo si cambio la direccion de algun bufer (la ruta de la CPU usa memoria nueva en cada dibujo)
    if (!ApplyDraw()) return;
    DkGpuAddr ib = BufAddr(g_bElement);
    if (!ib) return;
    dk::CmdBuf cmd = dkc::Cmd();
    cmd.bindIdxBuffer(type == GL_UNSIGNED_SHORT ? DkIdxFormat_Uint16 : DkIdxFormat_Uint32, ib + (uintptr_t)off);
    // 30CI: SET_USER_CLIP_OP (registro 0x1940 del motor 3D, 4 bits por distancia: 0 = recortar, 1 = tirar el triangulo si los 3 vertices quedan fuera).
    // deko3d no lo expone; se manda a mano alrededor del dibujo (subcanal 0, orden "increasing" de 1 palabra).
    static const uint32_t kCull[2] = {(1u << 29) | (1u << 16) | (0x1940u >> 2), 0x11111000u}, kClip[2] = {kCull[0], 0u};
    if (g_planosCull) cmd.replayCmds(dk::detail::ArrayProxy<uint32_t const>(2, kCull));
    cmd.drawIndexed(DkPrimitive_Triangles, (uint32_t)count, 1, 0, 0, 0);
    if (g_planosCull) cmd.replayCmds(dk::detail::ArrayProxy<uint32_t const>(2, kClip));
    if (dkc::g_dmOn) dkc::DrawMark(0, (uint32_t)count);
    SerialAfterDraw();
}
// 30GV: varios tramos de la misma lista de indices con un solo cambio de estado (terreno lejano por cuadros)
void DrawRangos(unsigned type, const void* off, const int* first, const int* count, int n)
{
    Dbg("dkgl: DrawRangos %d", n);
    if (type != GL_UNSIGNED_SHORT || n <= 0) return;
    CheckAttrAddrs();
    if (!ApplyDraw()) return;
    DkGpuAddr ib = BufAddr(g_bElement);
    if (!ib) return;
    dk::CmdBuf cmd = dkc::Cmd();
    cmd.bindIdxBuffer(DkIdxFormat_Uint16, ib + (uintptr_t)off);
    static const uint32_t kCull[2] = {(1u << 29) | (1u << 16) | (0x1940u >> 2), 0x11111000u}, kClip[2] = {kCull[0], 0u};
    if (g_planosCull) cmd.replayCmds(dk::detail::ArrayProxy<uint32_t const>(2, kCull));
    uint32_t tot = 0;
    for (int i = 0; i < n; i++) { cmd.drawIndexed(DkPrimitive_Triangles, (uint32_t)count[i], 1, (uint32_t)first[i], 0, 0); tot += (uint32_t)count[i]; }
    if (g_planosCull) cmd.replayCmds(dk::detail::ArrayProxy<uint32_t const>(2, kClip));
    if (dkc::g_dmOn) dkc::DrawMark(0, tot);
    SerialAfterDraw();
}
void DrawArrays(GLenum mode, GLint first, GLsizei count)
{
    Dbg("dkgl: DrawArrays");
    if (mode != GL_TRIANGLES || count <= 0) return;
    CheckAttrAddrs();
    if (!ApplyDraw()) return;
    dkc::Cmd().draw(DkPrimitive_Triangles, (uint32_t)count, 1, (uint32_t)first, 0);
    if (dkc::g_dmOn) dkc::DrawMark(0, (uint32_t)count);
    SerialAfterDraw();
}
// ---- texturas ----
void GenTextures(GLsizei n, GLuint* ids) { Dbg("dkgl: GenTextures"); for (GLsizei i = 0; i < n; i++) { ids[i] = NewId(); g_tex[ids[i]]; } }
void DeleteTextures(GLsizei n, const GLuint* ids)
{
    Dbg("dkgl: DeleteTextures");
    for (GLsizei i = 0; i < n; i++)
    {
        auto it = g_tex.find(ids[i]); if (it == g_tex.end()) continue;
        dkc::FreeLater(it->second.mem);
        FreeImgDesc(it->second.desc); for (auto& a : it->second.alt) FreeImgDesc(a.second);
        for (auto& u : g_unitTex) if (u == ids[i]) { u = 0; g_texDirty = true; }
        g_tex.Suelta(ids[i]); g_tex.erase(it);
        g_fbDirty = true;
    }
}
void ActiveTexture(GLenum u) { Dbg("dkgl: ActiveTexture"); g_unit = (int)(u - GL_TEXTURE0) & 31; }
void BindTexture(GLenum, GLuint id) { Dbg("dkgl: BindTexture"); if (g_unitTex[g_unit] != id) { g_unitTex[g_unit] = id; g_texDirty = true; } }
void TexImage2D(GLenum, GLint level, GLint ifmt, GLsizei w, GLsizei h, GLint, GLenum fmt, GLenum type, const void* data)
{
    Dbg("dkgl: TexImage2D");
    Dbg("dkgl: TexImage2D %dx%d fmt %X datos %d", (int)w, (int)h, (unsigned)ifmt, data ? 1 : 0);
    Tex* t = BoundTex(); if (!t || w <= 0 || h <= 0) return;
    DkImageFormat f = MapFmt((GLenum)ifmt, fmt, type);
    if (level == 0 && (!t->has || t->w != (uint32_t)w || t->h != (uint32_t)h || t->fmt != f || t->isBuf)) { MakeImage(*t, w, h, t->levels > 1 && t->w == (uint32_t)w && t->h == (uint32_t)h ? t->levels : 1, f); g_texDirty = true; }
    t->ifmt = (GLenum)ifmt;
    if (data) Upload(*t, level, 0, 0, w, h, fmt, type, data);
}
// 29HA: textura comprimida: los bloques van tal cual (filas de bloques seguidas). El numero de niveles sale de GL_TEXTURE_MAX_LEVEL,
// que se pone antes del nivel 0.
namespace { dk::MemBlock g_rbMem; uint32_t g_rbSize = 0; }   // (lectura a la CPU: ReadImage y OBLIVION_BCVERIF)
void CompressedTexImage2D(GLenum, GLint level, GLenum ifmt, GLsizei w, GLsizei h, GLint, GLsizei size, const void* data)
{
    Dbg("dkgl: CompressedTexImage2D");
    Tex* t = BoundTex(); if (!t || w <= 0 || h <= 0 || !data) return;
    const DkImageFormat f = MapBC(ifmt); if (f == DkImageFormat_None) return;
    if (level == 0)
    {
        uint32_t full = 1; while (((uint32_t)w >> full) || ((uint32_t)h >> full)) full++;
        const uint32_t levels = std::min<uint32_t>(full, (uint32_t)std::max(0, std::min(t->maxLevel, 15)) + 1);
        if (!t->has || t->w != (uint32_t)w || t->h != (uint32_t)h || t->fmt != f || t->levels != levels || t->isBuf) { MakeImage(*t, w, h, levels, f); g_texDirty = true; }
        t->ifmt = ifmt;
    }
    if (!t->has || (uint32_t)level >= t->levels) return;
    const uint32_t bpb = (f == DkImageFormat_RGBA_BC1 || f == DkImageFormat_R_BC4_Unorm) ? 8 : 16, bw = ((uint32_t)w + 3) / 4, bh = ((uint32_t)h + 3) / 4, row = bw * bpb;
    if ((size_t)size < (size_t)row * bh) return;
    g_texUpN++; g_texUpB += (uint64_t)row * bh;   // 29IA
    dk::ImageView v{t->img}; v.setMipLevels(level, 1);
    { const td::T to_(td::ORDENES); dkc::g_nSubidas++; if (g_drawnSinceBarrier || g_blitPending) { dkc::g_nBarDibujo++; Barrier(1); } }
    g_needBarrier = true;
    dk::CmdBuf cmd = dkc::Cmd();
    for (uint32_t r0 = 0; r0 < bh;)
    {
        const uint32_t rows = std::max<uint32_t>(1, std::min<uint32_t>(bh - r0, ((1u << 20) - 512) / row));
        const td::T tc_(td::COPIA);   // 30GS
        uint8_t* cpu; DkGpuAddr gpu;
        if (!dkc::Transient(rows * row, 256, cpu, gpu)) { std::fprintf(stderr, "[dkgl] fila de bloques demasiado grande (%u bytes)\n", row); return; }
        std::memcpy(cpu, (const uint8_t*)data + (size_t)r0 * row, (size_t)rows * row);
        const uint32_t y = r0 * 4, hh = std::min<uint32_t>((uint32_t)h - y, rows * 4);
        cmd.copyBufferToImage({gpu, 0, 0}, v, {0, y, 0, (uint32_t)w, hh, 1}, 0);
        r0 += rows;
    }
    t->descDirty = true; g_texDirty = true;
    static const bool verif = std::getenv("OBLIVION_BCVERIF") != nullptr;   // 29HC: relee lo subido y lo compara (diagnostico, lento)
    if (verif)
    {
        static int nlog = 0;
        const uint32_t need = row * bh;
        if (need > g_rbSize) { dkc::DestroyLater(g_rbMem); g_rbSize = (need + 0xFFFFF) & ~0xFFFFFu; g_rbMem = dkc::MakeBlock(g_rbSize, DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached); if (!g_rbMem) { g_rbSize = 0; return; } }
        Barrier(7);
        dkc::Cmd().copyImageToBuffer(v, {0, 0, 0, (uint32_t)w, (uint32_t)h, 1}, {g_rbMem.getGpuAddr(), row, bh}, 0);
        dkc::WaitSub(dkc::Submit());
        g_rbMem.flushCpuCache(0, need);
        const uint8_t* rb = (const uint8_t*)g_rbMem.getCpuAddr(); const uint8_t* src = (const uint8_t*)data;
        size_t bad = 0, first = SIZE_MAX; for (size_t i = 0; i < need; i++) if (rb[i] != src[i]) { bad++; if (first == SIZE_MAX) first = i; }
        static long nok = 0, nbad = 0; (bad ? nbad : nok)++;
        if ((bad && nlog < 200) || (nok + nbad) % 200 == 1)
        {   nlog++;
            std::fprintf(stderr, "[bcverif] %dx%d fmt %d nivel %d de %u (img %ux%u): %s (%zu de %u bytes distintos, primero en %zu; fila %zu bloque %zu) | bien %ld mal %ld\n", (int)w, (int)h, (int)f, (int)level, t->levels, t->w, t->h,
                         bad ? "DISTINTO" : "igual", bad, need, first == SIZE_MAX ? 0 : first, first == SIZE_MAX ? 0 : first / row, first == SIZE_MAX ? 0 : (first % row) / bpb, nok, nbad); }
    }
}
void TexSubImage2D(GLenum, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, const void* data) { Dbg("dkgl: TexSubImage2D"); Tex* t = BoundTex(); if (t) Upload(*t, level, x, y, w, h, fmt, type, data); }
DkImageSwizzle SwzFromGL(GLint v) { Dbg("dkgl: SwzFromGL"); return v == GL_RED ? DkImageSwizzle_Red : v == GL_GREEN ? DkImageSwizzle_Green : v == GL_BLUE ? DkImageSwizzle_Blue : v == GL_ALPHA ? DkImageSwizzle_Alpha : v == GL_ZERO ? DkImageSwizzle_Zero : DkImageSwizzle_One; }
void TexParameteri(GLenum, GLenum p, GLint v)
{
    Dbg("dkgl: TexParameteri");
    Tex* t = BoundTex(); if (!t) return;
    if (p >= GL_TEXTURE_SWIZZLE_R && p <= GL_TEXTURE_SWIZZLE_A) { DkImageSwizzle s = SwzFromGL(v); if (t->swz[p - GL_TEXTURE_SWIZZLE_R] != s) { t->swz[p - GL_TEXTURE_SWIZZLE_R] = s; t->descDirty = true; g_texDirty = true; } }
    else if (p == GL_TEXTURE_MAX_LEVEL) { if (t->maxLevel != v) { t->maxLevel = v; t->descDirty = true; g_texDirty = true; } }
    // (filtros y repeticion: los da el muestreador de cada unidad)
}
void TexParameterfv(GLenum, GLenum, const GLfloat*) { Dbg("dkgl: TexParameterfv");}
void GenerateMipmap(GLenum)
{
    Dbg("dkgl: GenerateMipmap");
    Tex* t = BoundTex(); if (!t || !t->has || t->isBuf || IsBC(t->fmt)) return;
    LimitSub();
    uint32_t want = 1; while ((t->w >> want) && (t->h >> want)) want++;
    if (t->levels < want)
    {   // se recrea con todos los niveles copiando el nivel 0
        Tex old = *t; dkc::ImgMem oldMem = t->mem; t->mem = dkc::ImgMem{}; t->has = false;
        MakeImage(*t, old.w, old.h, want, old.fmt);
        if (!t->has) return;
        dk::ImageView sv{old.img}, dv{t->img}; dv.setMipLevels(0, 1); sv.setMipLevels(0, 1);
        Barrier(4);
        dkc::Cmd().copyImage(sv, {0, 0, 0, old.w, old.h, 1}, dv, {0, 0, 0, old.w, old.h, 1}, 0);
        dkc::FreeLater(oldMem);
    }
    dk::CmdBuf cmd = dkc::Cmd();
    for (uint32_t l = 1; l < t->levels; l++)
    {
        Barrier(4);
        dk::ImageView sv{t->img}, dv{t->img}; sv.setMipLevels(l - 1, 1); dv.setMipLevels(l, 1);
        uint32_t sw = std::max(1u, t->w >> (l - 1)), sh = std::max(1u, t->h >> (l - 1)), dw = std::max(1u, t->w >> l), dh = std::max(1u, t->h >> l);
        cmd.blitImage(sv, {0, 0, 0, sw, sh, 1}, dv, {0, 0, 0, dw, dh, 1}, DkBlitFlag_FilterLinear, 0);
    }
    t->descDirty = true; g_texDirty = true;
}
void TexBuffer(GLenum, GLenum, GLuint buf)
{
    Dbg("dkgl: TexBuffer");
    Tex* t = BoundTex(); auto b = g_buf.find(buf); if (!t || b == g_buf.end() || !b->second.blk) return;
    dk::ImageLayout l;
    dk::ImageLayoutMaker{dkc::Dev()}.setType(DkImageType_Buffer).setFormat(DkImageFormat_R32_Uint).setDimensions(b->second.size / 4).initialize(l);
    dkc::FreeLater(t->mem);   // 29IE: la imagen que tuviera antes (antes se quedaba sin liberar)
    t->img.initialize(l, b->second.blk, 0);
    t->has = true; t->isBuf = true; t->tboBuf = buf; t->w = b->second.size / 4; t->h = 1; t->descDirty = true; g_texDirty = true;
}
void GenSamplers(GLsizei n, GLuint* ids) { Dbg("dkgl: GenSamplers"); for (GLsizei i = 0; i < n; i++) { ids[i] = NewId(); g_smp[ids[i]]; } }
void BindSampler(GLuint u, GLuint s) { Dbg("dkgl: BindSampler"); if (u < 32 && g_unitSmp[u] != s) { g_unitSmp[u] = s; g_texDirty = true; } }
void SamplerParameteri(GLuint s, GLenum p, GLint v)
{
    Dbg("dkgl: SamplerParameteri");
    Smp* q = g_smp.Busca(s); Smp& m = q ? *q : g_smp[s];
    GLint* f = p == GL_TEXTURE_MIN_FILTER ? &m.minF : p == GL_TEXTURE_MAG_FILTER ? &m.magF : p == GL_TEXTURE_WRAP_S ? &m.wrapS : p == GL_TEXTURE_WRAP_T ? &m.wrapT : nullptr;
    if (!f || *f == v) return;   // 30CB
    *f = v; m.idx = -1; g_texDirty = true;
}
void PixelStorei(GLenum p, GLint v) { Dbg("dkgl: PixelStorei"); if (p == GL_UNPACK_ROW_LENGTH) g_unpackRow = v; else if (p == GL_UNPACK_ALIGNMENT) g_unpackAlign = v; }
// ---- destinos de dibujo ----
void GenFramebuffers(GLsizei n, GLuint* ids) { Dbg("dkgl: GenFramebuffers"); for (GLsizei i = 0; i < n; i++) { ids[i] = NewId(); g_fbo[ids[i]]; } }
void BindFramebuffer(GLenum t, GLuint id)
{
    Dbg("dkgl: BindFramebuffer");
    if (t == GL_FRAMEBUFFER || t == GL_DRAW_FRAMEBUFFER) { if (g_drawFbo != id) { g_drawFbo = id; g_fbDirty = true; } }
    if (t == GL_FRAMEBUFFER || t == GL_READ_FRAMEBUFFER) g_readFbo = id;
}
void FramebufferTexture2D(GLenum t, GLenum att, GLenum, GLuint tex, GLint)
{
    Dbg("dkgl: FramebufferTexture2D");
    GLuint fb = t == GL_READ_FRAMEBUFFER ? g_readFbo : g_drawFbo;
    Fbo& f = g_fbo[fb];
    if (att == GL_COLOR_ATTACHMENT0) f.color = tex; else f.depth = tex;
    if (fb == g_drawFbo) g_fbDirty = true;
}
GLenum CheckFramebufferStatus(GLenum) { Dbg("dkgl: CheckFramebufferStatus"); return GL_FRAMEBUFFER_COMPLETE; }
void Viewport(GLint x, GLint y, GLsizei w, GLsizei h) { Dbg("dkgl: Viewport"); if (g_vp[0] != x || g_vp[1] != y || g_vp[2] != w || g_vp[3] != h) { g_vp[0] = x; g_vp[1] = y; g_vp[2] = w; g_vp[3] = h; g_vpDirty = true; } }
void Scissor(GLint x, GLint y, GLsizei w, GLsizei h) { Dbg("dkgl: Scissor"); g_sc[0] = x; g_sc[1] = y; g_sc[2] = w; g_sc[3] = h; g_vpDirty = true; }
void ClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) { Dbg("dkgl: ClearColor"); g_clearC[0] = r; g_clearC[1] = g; g_clearC[2] = b; g_clearC[3] = a; }
void ClearDepth(GLdouble d) { Dbg("dkgl: ClearDepth"); g_clearD = d; }
void ClearStencil(GLint s) { Dbg("dkgl: ClearStencil"); g_clearS = s; }
void Clear(GLbitfield mask)
{
    Dbg("dkgl: Clear");
    Dbg("dkgl: Clear %X fbo %u", (unsigned)mask, g_drawFbo);
    if (!ApplyFb()) return;
    ApplyVpSc();
    dk::CmdBuf cmd = dkc::Cmd();
    if ((mask & GL_COLOR_BUFFER_BIT) && g_fbHasColor) cmd.clearColor(0, g_colorMask & 15, g_clearC[0], g_clearC[1], g_clearC[2], g_clearC[3]);
    if (mask & (GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT))
        cmd.clearDepthStencil((mask & GL_DEPTH_BUFFER_BIT) && g_depthMask, (float)g_clearD, (mask & GL_STENCIL_BUFFER_BIT) ? (uint8_t)g_st[0].wmask : 0, (uint8_t)g_clearS);
    if (dkc::g_dmOn) dkc::DrawMark(2, 0);
    g_drawnSinceBarrier = true;   // 29HC: un borrado escribe como un dibujo (lo necesitan las barreras perezosas)
}
// ---- estado ----
void SetCap(GLenum c, bool on)
{
    Dbg("dkgl: SetCap");
    switch (c)
    {
        case GL_DEPTH_TEST: g_depthTest = on; break;
        case GL_STENCIL_TEST: g_stencilTest = on; break;
        case GL_BLEND: g_blend = on; break;
        case GL_SCISSOR_TEST: g_scissor = on; g_vpDirty = true; return;
        case GL_DEPTH_CLAMP: g_depthClamp = on; break;
        case GL_RASTERIZER_DISCARD: g_rastDiscard = on; break;
        case GL_CULL_FACE: g_cull = on; break;   // 30AN
        default: return;   // (planos de recorte: deko3d los toma del shader)
    }
    g_stateDirty = true;
}
void Enable(GLenum c) { Dbg("dkgl: Enable"); SetCap(c, true); }
void Disable(GLenum c) { Dbg("dkgl: Disable"); SetCap(c, false); }
void DepthFunc(GLenum f) { Dbg("dkgl: DepthFunc"); if (g_depthFunc != f) { g_depthFunc = f; g_stateDirty = true; } }
void DepthMask(GLboolean m) { Dbg("dkgl: DepthMask"); if (g_depthMask != (bool)m) { g_depthMask = m; g_stateDirty = true; } }
void StencilFuncSeparate(GLenum face, GLenum func, GLint ref, GLuint mask)
{
    Dbg("dkgl: StencilFuncSeparate");
    for (int i = 0; i < 2; i++) if (face == GL_FRONT_AND_BACK || (i == 0 && face == GL_FRONT) || (i == 1 && face == GL_BACK)) { g_st[i].func = func; g_st[i].ref = ref; g_st[i].mask = mask; }
    g_stateDirty = true;
}
void StencilOpSeparate(GLenum face, GLenum sf, GLenum zf, GLenum zp)
{
    Dbg("dkgl: StencilOpSeparate");
    for (int i = 0; i < 2; i++) if (face == GL_FRONT_AND_BACK || (i == 0 && face == GL_FRONT) || (i == 1 && face == GL_BACK)) { g_st[i].sfail = sf; g_st[i].zfail = zf; g_st[i].zpass = zp; }
    g_stateDirty = true;
}
void StencilMaskSeparate(GLenum face, GLuint m)
{
    Dbg("dkgl: StencilMaskSeparate");
    for (int i = 0; i < 2; i++) if (face == GL_FRONT_AND_BACK || (i == 0 && face == GL_FRONT) || (i == 1 && face == GL_BACK)) g_st[i].wmask = m;
    g_stateDirty = true;
}
void CullFace(GLenum f) { DkFace d = f == GL_FRONT ? DkFace_Front : f == GL_BACK ? DkFace_Back : DkFace_FrontAndBack; if (d != g_cullFace) { g_cullFace = d; g_stateDirty = true; } }
void FrontFace(GLenum f) { const bool c = f == GL_CW; if (c != g_frontCw) { g_frontCw = c; g_stateDirty = true; } Dbg("dkgl: FrontFace");}
void ColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) { Dbg("dkgl: ColorMask"); uint32_t m = (r ? 1 : 0) | (g ? 2 : 0) | (b ? 4 : 0) | (a ? 8 : 0); if (m != g_colorMask) { g_colorMask = m; g_stateDirty = true; } }
void BlendFuncSeparate(GLenum s, GLenum d, GLenum sa, GLenum da) { Dbg("dkgl: BlendFuncSeparate"); g_bSrc = s; g_bDst = d; g_bSrcA = sa; g_bDstA = da; g_stateDirty = true; }
void BlendEquationSeparate(GLenum e, GLenum ea) { Dbg("dkgl: BlendEquationSeparate"); g_bEq = e; g_bEqA = ea; g_stateDirty = true; }
// ---- copias y lecturas ----
void BlitFramebuffer(GLint sx0, GLint sy0, GLint sx1, GLint sy1, GLint dx0, GLint dy0, GLint dx1, GLint dy1, GLbitfield mask, GLenum filter)
{
    Dbg("dkgl: BlitFramebuffer");
    if (!(mask & GL_COLOR_BUFFER_BIT)) return;
    Dbg("dkgl: Blit %u -> %u", g_readFbo, g_drawFbo);
    if (g_drawFbo == 0) dkc::SubmitBeforeAcquire();
    uint32_t sw, sh, dw, dh;
    dk::Image* src = FboColor(g_readFbo, sw, sh); dk::Image* dst = FboColor(g_drawFbo, dw, dh);
    if (!src || !dst) return;
    // (con DkDeviceFlags_OriginLowerLeft todas las imagenes, la pantalla incluida, van como en OpenGL: fila 0 abajo; el swapchain
    //  ya pide a la Switch que la voltee al mostrarla. Antes se volteaba aqui tambien y todo salia del reves.)
    uint32_t flags = filter == GL_LINEAR ? DkBlitFlag_FilterLinear : DkBlitFlag_FilterNearest;
    if ((sx1 < sx0) != (dx1 < dx0)) flags |= DkBlitFlag_FlipX;
    if ((sy1 < sy0) != (dy1 < dy0)) flags |= DkBlitFlag_FlipY;
    DkImageRect sr{(uint32_t)std::min(sx0, sx1), (uint32_t)std::min(sy0, sy1), 0, (uint32_t)std::abs(sx1 - sx0), (uint32_t)std::abs(sy1 - sy0), 1};
    DkImageRect dr{(uint32_t)std::min(dx0, dx1), (uint32_t)std::min(dy0, dy1), 0, (uint32_t)std::abs(dx1 - dx0), (uint32_t)std::abs(dy1 - dy0), 1};
    Barrier(5);
    dk::ImageView sv{*src}, dv{*dst}; sv.setMipLevels(0, 1); dv.setMipLevels(0, 1);
    dkc::Cmd().blitImage(sv, sr, dv, dr, flags, 0);
    if (dkc::g_dmOn) dkc::DrawMark(1, 0);
    if (g_barLazy) g_needBarrier = g_blitPending = true; else Barrier(5);
}
void CopyTexSubImage2D(GLenum, GLint level, GLint xo, GLint yo, GLint x, GLint y, GLsizei w, GLsizei h)
{
    Dbg("dkgl: CopyTexSubImage2D");
    uint32_t sw, sh; dk::Image* src = FboColor(g_readFbo, sw, sh); Tex* t = BoundTex();
    if (!src || !t || !t->has) return;
    Barrier(6);
    dk::ImageView sv{*src}, dv{t->img}; sv.setMipLevels(0, 1); dv.setMipLevels(level, 1);
    dkc::Cmd().blitImage(sv, {(uint32_t)x, (uint32_t)y, 0, (uint32_t)w, (uint32_t)h, 1}, dv, {(uint32_t)xo, (uint32_t)yo, 0, (uint32_t)w, (uint32_t)h, 1}, DkBlitFlag_FilterNearest, 0);
    if (dkc::g_dmOn) dkc::DrawMark(1, 0);
    if (g_barLazy) g_needBarrier = g_blitPending = true; else Barrier(6);
}
namespace
{
float H2F(uint16_t h) { Dbg("dkgl: H2F"); uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023; float v = e == 0 ? std::ldexp((float)m, -24) : e == 31 ? (m ? NAN : INFINITY) : std::ldexp((float)(m | 1024), (int)e - 25); return s ? -v : v; }
// copia la imagen a memoria visible por la CPU, espera a la GPU y convierte a float RGBA o a bytes RGBA
bool ReadImage(dk::Image& img, DkImageFormat f, uint32_t x, uint32_t y, uint32_t w, uint32_t h, GLenum fmt, GLenum type, void* out)
{
    struct T_ { std::chrono::steady_clock::time_point t = std::chrono::steady_clock::now(); ~T_() { dkc::g_msRead += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); } } tRead_;
    Dbg("dkgl: ReadImage");
    Dbg("dkgl: leer imagen %ux%u", w, h);
    const uint32_t bpp = Bpp(f), row = w * bpp, need = row * h;
    if (need > g_rbSize) { dkc::DestroyLater(g_rbMem); g_rbSize = (need + 0xFFFFF) & ~0xFFFFFu; g_rbMem = dkc::MakeBlock(g_rbSize, DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached); if (!g_rbMem) { g_rbSize = 0; return false; } }
    Barrier(7);
    dk::ImageView v{img}; v.setMipLevels(0, 1);
    dkc::Cmd().copyImageToBuffer(v, {x, y, 0, w, h, 1}, {g_rbMem.getGpuAddr(), row, h}, 0);
    dkc::WaitSub(dkc::Submit());
    g_rbMem.flushCpuCache(0, need);   // (memoria con cache de CPU: se invalida antes de leer)
    const uint8_t* s = (const uint8_t*)g_rbMem.getCpuAddr();
    const size_t n = (size_t)w * h;
    if (type == GL_FLOAT && fmt == GL_RGBA)
    {
        float* o = (float*)out;
        for (size_t i = 0; i < n; i++, o += 4)
            switch (f)
            {
                case DkImageFormat_RGBA8_Unorm: for (int c = 0; c < 4; c++) o[c] = s[4 * i + c] / 255.0f; break;
                case DkImageFormat_RGBA16_Unorm: for (int c = 0; c < 4; c++) { uint16_t q; std::memcpy(&q, s + 8 * i + 2 * c, 2); o[c] = q / 65535.0f; } break;
                case DkImageFormat_RGBA16_Float: for (int c = 0; c < 4; c++) { uint16_t q; std::memcpy(&q, s + 8 * i + 2 * c, 2); o[c] = H2F(q); } break;
                case DkImageFormat_RGBA32_Float: std::memcpy(o, s + 16 * i, 16); break;
                case DkImageFormat_R32_Float: std::memcpy(o, s + 4 * i, 4); o[1] = o[2] = 0; o[3] = 1; break;
                case DkImageFormat_R8_Unorm: o[0] = o[1] = o[2] = s[i] / 255.0f; o[3] = 1; break;
                case DkImageFormat_RG11B10_Float:
                {   // 30CN: 11 + 11 + 10 bits sin signo (5 de exponente, 6/6/5 de mantisa)
                    uint32_t q; std::memcpy(&q, s + 4 * i, 4);
                    auto uf = [](uint32_t v, int mb) { const uint32_t e = v >> mb, m = v & ((1u << mb) - 1); if (e == 0) return std::ldexp((float)m, -14 - mb); if (e == 31) return m ? 0.0f : 65504.0f; return std::ldexp((float)(m | (1u << mb)), (int)e - 15 - mb); };
                    o[0] = uf(q & 0x7FF, 6); o[1] = uf((q >> 11) & 0x7FF, 6); o[2] = uf(q >> 22, 5); o[3] = 1; break;
                }
                default: o[0] = o[1] = o[2] = 0; o[3] = 1; break;
            }
    }
    else
    {   // bytes RGBA (u ordenados BGRA si se pide)
        uint8_t* o = (uint8_t*)out;
        for (size_t i = 0; i < n; i++, o += 4)
        {
            uint8_t r = 0, g = 0, b = 0, a = 255;
            if (f == DkImageFormat_RGBA8_Unorm) { r = s[4 * i]; g = s[4 * i + 1]; b = s[4 * i + 2]; a = s[4 * i + 3]; }
            else if (f == DkImageFormat_RGBA16_Float) { uint16_t q[4]; std::memcpy(q, s + 8 * i, 8); auto cv = [&](uint16_t v) { float x = H2F(v); return (uint8_t)(std::min(1.0f, std::max(0.0f, x)) * 255.0f + 0.5f); }; r = cv(q[0]); g = cv(q[1]); b = cv(q[2]); a = cv(q[3]); }
            else if (f == DkImageFormat_RGBA16_Unorm) { uint16_t q[4]; std::memcpy(q, s + 8 * i, 8); r = q[0] >> 8; g = q[1] >> 8; b = q[2] >> 8; a = q[3] >> 8; }
            if (fmt == GL_BGRA) { o[0] = b; o[1] = g; o[2] = r; o[3] = a; } else { o[0] = r; o[1] = g; o[2] = b; o[3] = a; }
        }
    }
    return true;
}
}  // namespace
void GetTexImage(GLenum, GLint, GLenum fmt, GLenum type, void* out) { Dbg("dkgl: GetTexImage"); Tex* t = BoundTex(); if (t && t->has && !t->isBuf) ReadImage(t->img, t->fmt, 0, 0, t->w, t->h, fmt, type, out); }
void ReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, void* out)
{
    Dbg("dkgl: ReadPixels");
    if (g_bPack) { std::fprintf(stderr, "[dkgl] glReadPixels a un bufer (PBO) sin soporte\n"); return; }
    if (g_readFbo == 0) return;
    auto f = g_fbo.find(g_readFbo); if (f == g_fbo.end()) return;
    auto t = g_tex.find(f->second.color); if (t == g_tex.end() || !t->second.has) return;
    ReadImage(t->second.img, t->second.fmt, x, y, w, h, fmt, type, out);
}
void Finish() { Dbg("dkgl: Finish"); dkc::WaitSub(dkc::Submit()); }
void Flush() { Dbg("dkgl: Flush"); dkc::Submit(); }
// ---- vallas ----
GLsync FenceSync(GLenum, GLbitfield) { Dbg("dkgl: FenceSync"); return (GLsync)(uintptr_t)(dkc::SubNo() + 1); }
GLenum ClientWaitSync(GLsync s, GLbitfield, uint64_t timeout)
{
    Dbg("dkgl: ClientWaitSync");
    uint64_t n = (uint64_t)(uintptr_t)s - 1;
    if (dkc::SubDone(n)) return 0x911A /*GL_ALREADY_SIGNALED*/;
    auto t0 = std::chrono::steady_clock::now();
    bool ok = dkc::WaitSub(n, timeout == 0 ? 0 : (int64_t)std::min<uint64_t>(timeout, INT64_MAX));
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    (timeout == 200000000ull ? dkc::g_msFenceRing : dkc::g_msFenceOther) += ms;   // (los anillos del motor esperan con 200 ms)
    {   // 29EK: edad de la valla cuando se espera de verdad (envios desde que se creo) y envios aun pendientes
        static int nl = 0;
        if (ms > 2.0 && nl < 40) { nl++; std::fprintf(stderr, "[dkgl] espera de %.1f ms: valla del envio %llu, ahora %llu (edad %llu envios)\n", ms, (unsigned long long)n, (unsigned long long)dkc::SubNo(), (unsigned long long)(dkc::SubNo() - n)); }
    }
    if (!ok) return GL_TIMEOUT_EXPIRED;
    return 0x911C /*GL_CONDITION_SATISFIED*/;
}
void DeleteSync(GLsync) { Dbg("dkgl: DeleteSync");}
// ---- consultas y realimentacion de transformacion (diagnostico: sin efecto) ----
void GenQueries(GLsizei n, GLuint* ids) { Dbg("dkgl: GenQueries"); for (GLsizei i = 0; i < n; i++) ids[i] = NewId(); }
// 29EI: marcas de tiempo de la GPU (GL_TIMESTAMP) con DkCounter_Timestamp: cada consulta escribe 16 bytes {valor, tiempo en ns}
// en un bloque visible por la CPU. Asi funciona OBLIVION_GPUTIME (tiempo de GPU por shader) tambien con deko3d.
namespace
{
constexpr uint32_t kQSlots = 65536;
dk::MemBlock g_qMem; uint32_t g_qNext = 0;
struct QSlot { uint32_t slot; uint64_t sub; bool muestras = false; };
GLuint g_qActiva = 0;   // 30CS: consulta de pixeles (GL_SAMPLES_PASSED) abierta
std::unordered_map<GLuint, QSlot> g_q;
}
void QueryCounter(GLuint id, GLenum)
{
    Dbg("dkgl: QueryCounter");
    if (!g_qMem) { g_qMem = dkc::MakeBlock(kQSlots * 16, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached); if (!g_qMem) return; std::memset(g_qMem.getCpuAddr(), 0, kQSlots * 16); }
    uint32_t sl = g_qNext++ % kQSlots;
    g_q[id] = {sl, dkc::SubNo()};
    dkc::Cmd().reportCounter(DkCounter_Timestamp, g_qMem.getGpuAddr() + (DkGpuAddr)sl * 16);
}
void GetQueryObjectui64v(GLuint id, GLenum, uint64_t* v)
{
    Dbg("dkgl: GetQueryObjectui64v");
    *v = 0;
    auto it = g_q.find(id); if (it == g_q.end() || !g_qMem) return;
    if (!dkc::SubDone(it->second.sub)) dkc::WaitSub(it->second.sub);
    const volatile uint64_t* m = (const volatile uint64_t*)((uint8_t*)g_qMem.getCpuAddr() + (size_t)it->second.slot * 16);
    if (it->second.muestras) { *v = m[2] - m[0]; return; }   // 30CS: pixeles que pasaron = contador al final - al principio
    *v = m[1] * 625 / 384;   // 29EL: a ns (como NVN)
}
void GetQueryObjectuiv(GLuint id, GLenum p, GLuint* v)
{
    Dbg("dkgl: GetQueryObjectuiv");
    auto it = g_q.find(id);
    if (p == 0x8866 /*GL_QUERY_RESULT*/ && it != g_q.end() && it->second.muestras) { uint64_t r = 0; GetQueryObjectui64v(id, p, &r); *v = (GLuint)std::min<uint64_t>(r, 0xFFFFFFFFu); return; }
    *v = (p == 0x8867 /*GL_QUERY_RESULT_AVAILABLE*/) ? (it == g_q.end() || dkc::SubDone(it->second.sub) ? 1u : 0u) : 0u;
}
// 30CS: GL_SAMPLES_PASSED con DkCounter_SamplesPassed (contador que no se pone a cero): una marca al empezar y otra al terminar, en dos
// huecos seguidos de 16 bytes {valor, tiempo}. Solo una abierta a la vez (como en OpenGL para cada tipo).
void BeginQuery(GLenum t, GLuint id)
{
    Dbg("dkgl: BeginQuery");
    if (t != 0x8914 /*GL_SAMPLES_PASSED*/) return;
    if (!g_qMem) { g_qMem = dkc::MakeBlock(kQSlots * 16, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached); if (!g_qMem) return; std::memset(g_qMem.getCpuAddr(), 0, kQSlots * 16); }
    g_qNext = (g_qNext + 1) & ~1u; const uint32_t sl = g_qNext % kQSlots; g_qNext += 2;
    g_q[id] = {sl, dkc::SubNo(), true}; g_qActiva = id;
    dkc::Cmd().reportCounter(DkCounter_SamplesPassed, g_qMem.getGpuAddr() + (DkGpuAddr)sl * 16);
}
void EndQuery(GLenum t)
{
    Dbg("dkgl: EndQuery");
    if (t != 0x8914 || !g_qActiva || !g_qMem) return;
    auto it = g_q.find(g_qActiva); g_qActiva = 0; if (it == g_q.end()) return;
    dkc::Cmd().reportCounter(DkCounter_SamplesPassed, g_qMem.getGpuAddr() + (DkGpuAddr)(it->second.slot + 1) * 16);
    it->second.sub = dkc::SubNo();
}
void TransformFeedbackVaryings(GLuint, GLsizei, const GLchar* const*, GLenum) { Dbg("dkgl: TransformFeedbackVaryings");}
void BeginTransformFeedback(GLenum) { Dbg("dkgl: BeginTransformFeedback");}
void EndTransformFeedback() { Dbg("dkgl: EndTransformFeedback");}

// ---- tabla de funciones (por nombre, como eglGetProcAddress) ----
void* GetProc(const char* name)
{
#define F(n) if (!std::strcmp(name, "gl" #n)) return (void*)&n;
    F(GetString) F(GetError) F(CreateShader) F(ShaderSource) F(CompileShader) F(GetShaderiv) F(GetShaderInfoLog) F(CreateProgram) F(AttachShader)
    F(LinkProgram) F(GetProgramiv) F(GetProgramInfoLog) F(UseProgram) F(GetUniformLocation) F(GetUniformBlockIndex) F(UniformBlockBinding) F(Uniform1i)
    F(Uniform1iv) F(GenBuffers) F(BindBuffer) F(BufferData) F(BufferSubData) F(BindBufferBase) F(BindBufferRange) F(GenVertexArrays) F(BindVertexArray)
    F(EnableVertexAttribArray) F(VertexAttribPointer) F(DrawArrays) F(DrawElements) F(DisableVertexAttribArray) F(VertexAttrib4f) F(GenTextures)
    F(DeleteTextures) F(BindTexture) F(TexImage2D) F(CompressedTexImage2D) F(TexParameteri) F(GenerateMipmap) F(TexParameterfv) F(ActiveTexture) F(GenSamplers) F(BindSampler)
    F(SamplerParameteri) F(GenFramebuffers) F(BindFramebuffer) F(FramebufferTexture2D) F(CheckFramebufferStatus) F(Viewport) F(Clear) F(ClearColor)
    F(ClearDepth) F(Enable) F(Disable) F(DepthFunc) F(DepthMask) F(StencilFuncSeparate) F(StencilOpSeparate) F(StencilMaskSeparate) F(ClearStencil)
    F(CopyTexSubImage2D) F(FrontFace) F(CullFace) F(ColorMask) F(BlendFuncSeparate) F(BlendEquationSeparate) F(ReadPixels) F(Finish) F(PixelStorei) F(TexSubImage2D)
    F(BlitFramebuffer) F(GetTexImage) F(GetIntegerv) F(ProgramParameteri) F(GetProgramBinary) F(ProgramBinary) F(MapBufferRange) F(UnmapBuffer)
    F(FenceSync) F(ClientWaitSync) F(DeleteSync) F(Flush) F(GenQueries) F(QueryCounter) F(GetQueryObjectui64v) F(TexBuffer) F(TransformFeedbackVaryings)
    F(BeginTransformFeedback) F(EndTransformFeedback) F(BeginQuery) F(EndQuery) F(GetQueryObjectuiv) F(Scissor) F(BufferStorage)
#undef F
    return nullptr;
}
// presentacion (el motor llama a eglSwapBuffers tras copiar el fotograma a la pantalla)
void MarkFbDirty() { g_fbDirty = true; }
// 29HZ: precompilar un shader (de pixeles del paquete del juego) cuando el hilo de los shaders no tenga encargos. Devuelve false si ya
// estaba en la cache. Cola de como mucho unos pocos: quien llama lo hace poco a poco (uno por fotograma).
bool Precompile(GLenum type, const std::string& glsl)
{
    if (!ShAsync() || !InitTables()) return false;
    const std::string src = Adapt(glsl, type), fn = ShFile(src, type);
    struct stat st; if (!ShPrePrueba() && (MemTiene(fn) || (!g_memLista.load() && stat(fn.c_str(), &st) == 0))) { g_shPreHave++; return false; }   // 30DI: prueba
    g_sjPreLeft++; ShEnqueue({src, fn, type == GL_VERTEX_SHADER ? 0 : 4, true});
    return true;
}
struct VAttrib { uint32_t k, stride, off, fmt; bool sgn, integer; int64_t base; };
void SetVAttribs(const VAttrib* a, int n, GLuint buf, uint32_t maxIdx, uint32_t key)
{
    const Buf* pb = g_buf.Busca(buf); if (!pb) return;
    uint32_t ks[16]; int nb = 0;
    for (int i = 0; i < 16; i++) { g_vaS[i] = DkVtxAttribState{}; g_vaS[i].isFixed = 1; g_vaS[i].size = DkVtxAttribSize_4x32; g_vaS[i].type = DkVtxAttribType_Float; }
    for (int i = 0; i < n && i < 15; i++)
    {
        const VAttrib& x = a[i];
        int b = -1; for (int j = 0; j < nb; j++) if (ks[j] == x.k) b = j;
        if (b < 0)
        {
            b = nb++; ks[b] = x.k; g_vaB[b] = DkVtxBufferState{x.stride, 0};
            g_vaAddr[b] = pb->gpu + x.base; g_vaSize[b] = (maxIdx + 2) * x.stride + 64;
        }
        DkVtxAttribState s{}; s.bufferId = (uint32_t)b; s.offset = x.off;
        const DkVtxAttribType nt = x.integer ? (x.sgn ? DkVtxAttribType_Sscaled : DkVtxAttribType_Uscaled) : (x.sgn ? DkVtxAttribType_Snorm : DkVtxAttribType_Unorm);
        switch (x.fmt)
        {
            case 38: s.size = DkVtxAttribSize_4x32; s.type = DkVtxAttribType_Float; break;
            case 57: s.size = DkVtxAttribSize_3x32; s.type = DkVtxAttribType_Float; break;
            case 37: s.size = DkVtxAttribSize_2x32; s.type = DkVtxAttribType_Float; break;
            case 36: s.size = DkVtxAttribSize_1x32; s.type = DkVtxAttribType_Float; break;
            case 31: s.size = DkVtxAttribSize_2x16; s.type = DkVtxAttribType_Float; break;
            case 32: s.size = DkVtxAttribSize_4x16; s.type = DkVtxAttribType_Float; break;
            case 6:  s.size = DkVtxAttribSize_4x8;  s.type = nt; break;
            case 25: s.size = DkVtxAttribSize_2x16; s.type = nt; break;
            default: s.size = DkVtxAttribSize_4x16; s.type = nt; break;   // 26
        }
        g_vaS[i + 1] = s;
    }
    g_vaNb = nb; g_vaKey = key ? key : 1; g_vaPend = true;
}
int PrecompileQueued() { return g_sjPreLeft.load(); }
void PrecompileRitmo(double& msUltimo, double& msDesdeFin) { msUltimo = g_sjPreUs.load() / 1000.0; msDesdeFin = (ShAhoraUs() - g_sjPreFin.load()) / 1000.0; }   // 30DI
void PrecompileReport(int total, int fed)
{
    std::fprintf(stderr, "[shaders] precompilacion del paquete: %d de %d revisados; %ld compilados, %ld ya estaban, %ld fallos\n", fed, total, g_shPreDone, g_shPreHave, g_shPreFail);
}
void DesMs(double* v)   // 30GS: shaders leidos o compilados aqui y esperas a la GPU
{
    v[0] = g_msLoad + g_msCompile - g_msAsync; v[1] = dkc::g_msFenceRing; v[2] = dkc::g_msFenceOther; v[3] = dkc::g_msPres; v[4] = dkc::g_msAcq; v[5] = dkc::g_msRead; v[6] = dkc::g_msCola;
}
// 29HZ: tirones. Un fotograma de mas de 150 ms se apunta con lo que hicieron los shaders en el (hasta 300 lineas).
unsigned SwapBuffers(void*, void*)
{
    dkc::Present(); g_fbDirty = true;
    ShPoll();
    static auto last = std::chrono::steady_clock::now(); static long lC = 0, lK = 0, lS = 0, lT = 0; static uint64_t lTB = 0, lIo[3] = {}; static double lMs = 0, lLoad = 0; static int nLog = 0; static uint32_t frame = 0;
    uint64_t io[3]; ::SwitchIoTotals(io);
    const auto now = std::chrono::steady_clock::now(); frame++;
    const double ms = std::chrono::duration<double, std::milli>(now - last).count(); last = now;
    const long syncC = g_nCompiled - g_shAsync;
    static const double umbral = [] { const char* e = std::getenv("OBLIVION_TIRON_MS"); return e && std::atoi(e) >= 40 ? std::atof(e) : 70.0; }();   // 30BF; 30BH: 70 (antes 150)
    if (ms > umbral && frame > 30 && nLog < 300)
    {
        nLog++;
        std::fprintf(stderr, "[tiron] fotograma %u: %.0f ms | shaders: %ld compilados aqui (%.0f ms), %ld leidos de la cache (%.0f ms), %ld dibujos saltados, %d esperando | texturas subidas: %ld (%llu KB) | lecturas de la SD: %llu (%llu KB, %.0f ms)\n",
                     frame, ms, syncC - lC, (g_msCompile - g_msAsync) - lMs, g_nCached - lK, g_msLoad - lLoad, g_shSkip - lS, g_shPendN, g_texUpN - lT, (unsigned long long)((g_texUpB - lTB) >> 10),
                     (unsigned long long)(io[0] - lIo[0]), (unsigned long long)((io[1] - lIo[1]) >> 10), (io[2] - lIo[2]) / 1000.0);
    }
    lC = syncC; lMs = g_msCompile - g_msAsync; lK = g_nCached; lLoad = g_msLoad; lS = g_shSkip; lT = g_texUpN; lTB = g_texUpB; for (int k = 0; k < 3; k++) lIo[k] = io[k];
    return 1;
}
void ShPackPrueba() { MemPrueba(); }
bool Init()
{
    if (!dkc::Init()) return false;
    mkdir("sdmc:/oblivion/cache", 0777); mkdir("sdmc:/oblivion/cache/dksh", 0777);
    MemStart();   // 30BI
    return InitTables();
}
}  // namespace dkgl
void DkDesMs(double* v) { dkgl::DesMs(v); }   // 30GS (para [texdes], gpu_gl_impl.h)
#endif
