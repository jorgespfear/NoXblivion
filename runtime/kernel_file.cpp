#include <cctype>
// Ficheros y directorios (xboxkrnl: Nt*File, Ob*SymbolicLink).
//
// El juego usa rutas de dispositivo de la consola (\Device\Cdrom0\..., game:\..., etc.). Se
// traducen a dos carpetas del anfitrión:
//   OBLIVION_GAME_DIR  contenido del disco (Oblivion.esm, *.bsa, ...)      [por defecto ./game]
//   OBLIVION_DATA_DIR  disco duro de la consola (partidas, caché)          [por defecto ./hdd]
// La búsqueda no distingue mayúsculas de minúsculas (la consola tampoco).
#include <atomic>
#include "kobj.h"

#include <dirent.h>
#include <unordered_map>
#include <mutex>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <map>

static std::mutex g_pathMutex;
static std::map<std::string, std::string> g_links;  // enlace simbólico (minúsculas) -> destino

static std::string Lower(std::string s)
{
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

static std::string GameDir() { const char* d = std::getenv("OBLIVION_GAME_DIR"); return d ? d : "./game"; }
static std::string DataDir() { const char* d = std::getenv("OBLIVION_DATA_DIR"); return d ? d : "./hdd"; }

// Lee un ANSI_STRING { u16 Length, u16 MaximumLength, u32 Buffer } del invitado.
static std::string ReadAnsiString(uint32_t p)
{
    if (!p) return {};
    uint16_t len = GLoad16(p);
    uint32_t buf = GLoad32(p + 4);
    return buf ? std::string(GPtr(buf), len) : std::string();
}

// 29FI: cache de carpetas del disco del juego (solo lectura): cada carpeta se lee una vez (nombre en minusculas -> nombre real) y las
// busquedas siguientes no tocan la SD. Antes cada apertura hacia un stat por componente y, si no coincidia exacto o el fichero no
// existia (el juego comprueba muchos sueltos), leia la carpeta entera: ~5 % del hilo del juego en peticiones al sistema de ficheros.
// Las carpetas de datos/partidas (DataDir) no se guardan en cache: cambian.
static std::mutex g_dirCacheMu;
static std::unordered_map<std::string, std::unordered_map<std::string, std::string>> g_dirCache;
static bool InGameDir(const std::string& dir) { static const std::string g = GameDir(); return dir.compare(0, g.size(), g) == 0; }
static const std::unordered_map<std::string, std::string>* DirListing(const std::string& dir)
{
    auto it = g_dirCache.find(dir);
    if (it != g_dirCache.end()) return &it->second;
    auto& m = g_dirCache[dir];
    if (DIR* d = ::opendir(dir.c_str()))
    {
        while (dirent* e = ::readdir(d)) m.emplace(Lower(e->d_name), e->d_name);
        ::closedir(d);
    }
    return &m;
}
// Busca `name` dentro de `dir` ignorando mayúsculas. Devuelve el nombre real o cadena vacía.
static std::string FindCaseInsensitive(const std::string& dir, const std::string& name)
{
    if (InGameDir(dir))
    {
        std::lock_guard<std::mutex> lk(g_dirCacheMu);
        const auto* m = DirListing(dir);
        auto f = m->find(Lower(name));
        return f == m->end() ? std::string() : f->second;
    }
    std::string exact = dir + "/" + name;
    struct stat st;
    if (::stat(exact.c_str(), &st) == 0) return name;
    DIR* d = ::opendir(dir.c_str());
    if (!d) return {};
    std::string lname = Lower(name), found;
    while (dirent* e = ::readdir(d))
        if (Lower(e->d_name) == lname) { found = e->d_name; break; }
    ::closedir(d);
    return found;
}

// Vídeos Bink (.bik): se muestran por defecto desde 23AR (audio 23AO + arreglo del monticulo 23AR).
// OBLIVION_VIDEOS=0 los oculta todos (el juego los salta); OBLIVION_VIDEOS=intro oculta solo los de OBLIVION_HIDEVIDEOS.
static bool HideVideo(const std::string& name)
{
    if (!(name.size() > 4 && Lower(name.substr(name.size() - 4)) == ".bik")) return false;
    const char* v = std::getenv("OBLIVION_VIDEOS");
    if (!v) return false;
    if (!std::strcmp(v, "0")) return true;
    if (std::strcmp(v, "intro") != 0) return false;
    const char* h = std::getenv("OBLIVION_HIDEVIDEOS");
    std::string hide = Lower(h ? h : "map loop");
    size_t sl = name.find_last_of("\\/");
    std::string base = Lower(name.substr(sl == std::string::npos ? 0 : sl + 1));
    base = base.substr(0, base.size() - 4);   // sin ".bik"
    return !base.empty() && hide.find(base) != std::string::npos;
}

// 29GU: idioma del juego. OBLIVION_IDIOMA_DIR = carpeta con ficheros de otro disco (Oblivion.esm, final_master_xml.dat, voces .bsa,
// videos...): sustituyen a los del disco. Vale la misma ruta que en el disco (data/Oblivion.esm) o el fichero suelto en la carpeta (por
// nombre, en cualquier carpeta del disco).
static std::string LangOverride(const std::string& cur)
{
    static const std::map<std::string, std::string> files = [] {
        std::map<std::string, std::string> m;
        const char* e = std::getenv("OBLIVION_IDIOMA_DIR");
        if (!e || !*e) return m;
        std::vector<std::pair<std::string, std::string>> st{{e, ""}};
        while (!st.empty())
        {
            auto [dir, rel] = st.back(); st.pop_back();
            if (DIR* d = ::opendir(dir.c_str()))
            {
                while (dirent* f = ::readdir(d))
                {
                    if (f->d_name[0] == '.') continue;
                    const std::string full = dir + "/" + f->d_name, r = rel + Lower(f->d_name);
                    struct stat s;
                    if (::stat(full.c_str(), &s)) continue;
                    if (S_ISDIR(s.st_mode)) { if (st.size() < 64) st.push_back({full, r + "/"}); } else m[r] = full;
                }
                ::closedir(d);
            }
        }
        std::fprintf(stderr, "[idioma] %s: %zu ficheros sustituyen a los del disco\n", e, m.size());
        return m; }();
    if (files.empty()) return {};
    const size_t g = GameDir().size() + 1;
    if (cur.size() <= g) return {};
    const std::string rel = Lower(cur.substr(g));
    auto it = files.find(rel);
    if (it == files.end()) if (size_t sl = rel.rfind('/'); sl != std::string::npos) it = files.find(rel.substr(sl + 1));
    return it == files.end() ? std::string() : it->second;
}

// Traduce una ruta del invitado a una ruta del anfitrión. `exists` indica si el destino existe.
static std::string ResolveGuestPath(std::string p, std::string baseDir, bool* exists)
{
    for (auto& c : p) if (c == '/') c = '\\';

    // Enlaces simbólicos (p. ej. "\??\game:" -> "\Device\Cdrom0"), con límite de profundidad.
    {
        std::lock_guard<std::mutex> g(g_pathMutex);
        for (int depth = 0; depth < 8; depth++)
        {
            std::string lp = Lower(p), best, target;
            for (auto& [link, dest] : g_links)
                if (lp.compare(0, link.size(), link) == 0 && link.size() > best.size() &&
                    (lp.size() == link.size() || lp[link.size()] == '\\' || link.back() == ':'))
                    { best = link; target = dest; }
            if (best.empty()) break;
            p = target + p.substr(best.size());
        }
    }

    std::string lp = Lower(p);
    std::string root, rest;
    auto strip = [&](const char* prefix, const std::string& r) {
        size_t n = std::strlen(prefix);
        if (lp.compare(0, n, prefix) == 0) { root = r; rest = p.substr(n); return true; }
        return false;
    };

    if (!baseDir.empty())                                  { root = baseDir; rest = p; }
    else if (strip("\\??\\game:", GameDir()) || strip("game:", GameDir()) ||
             strip("\\??\\d:", GameDir())    || strip("d:", GameDir()) ||
             strip("\\device\\cdrom0", GameDir()) ||
             strip("\\device\\harddisk0\\partition1", DataDir()) ||
             strip("\\device\\harddisk0\\partition0", DataDir()) ||
             strip("\\??\\", DataDir())) {}
    else if (!p.empty() && p[0] == '\\')                   { root = DataDir(); rest = p; }
    else                                                   { root = GameDir(); rest = p; }

    // Recorre componente a componente.
    std::string cur = root;
    size_t i = 0;
    bool ok = true;
    while (i < rest.size())
    {
        while (i < rest.size() && rest[i] == '\\') i++;
        size_t j = rest.find('\\', i);
        std::string comp = rest.substr(i, j == std::string::npos ? std::string::npos : j - i);
        i = j == std::string::npos ? rest.size() : j;
        if (comp.empty() || comp == ".") continue;
        std::string real = ok ? FindCaseInsensitive(cur, comp) : std::string();
        if (real.empty()) { ok = false; real = comp; }
        cur += "/" + real;
    }
    if (ok && InGameDir(cur))
        if (std::string lo = LangOverride(cur); !lo.empty()) { if (exists) *exists = true; return lo; }
    if (exists) *exists = ok && (InGameDir(cur) && !rest.empty() ? true : ::access(cur.c_str(), F_OK) == 0);   // 29FI: en el disco, encontrado en la cache = existe
    if (exists && *exists && HideVideo(cur)) *exists = false;   // sin reproductor de vídeo: se ocultan los .bik
    return cur;
}

// OBJECT_ATTRIBUTES { u32 RootDirectory; u32 ObjectName (ANSI_STRING*); u32 Attributes }
static std::string PathFromAttributes(uint32_t attrs, bool* exists)
{
    uint32_t root = GLoad32(attrs);
    std::string name = ReadAnsiString(GLoad32(attrs + 4));
    std::string base;
    if (root)
        if (auto dir = HandleGet(root)) base = dir->hostPath;
    std::string host = ResolveGuestPath(name, base, exists);
    if (g_trace) std::fprintf(stderr, "[file] '%s' -> %s (%s)\n", name.c_str(), host.c_str(), exists && *exists ? "existe" : "no existe");
    {   // 23BA diagnostico: accesos a voces / labios / sonidos (los primeros 60)
        static int nv = 0;
        std::string low = name; for (auto& ch : low) ch = (char)std::tolower((unsigned char)ch);
        if (nv < 60 && (low.find(".lip") != std::string::npos || low.find("voice") != std::string::npos || low.find("sound") != std::string::npos))
        { nv++; std::fprintf(stderr, "[file-voz] '%s' -> %s (%s)\n", name.c_str(), host.c_str(), exists && *exists ? "existe" : "no existe"); }
    }
    return host;
}

static uint64_t ToFileTime(time_t t) { return (uint64_t)t * 10000000ull + 116444736000000000ull; }

// ---- Enlaces simbólicos ----------------------------------------------------------------------------
// NTSTATUS ObCreateSymbolicLink(ANSI_STRING* link, ANSI_STRING* target)
// Registra "raiz:" -> ruta del invitado (la usa XamContentCreate para montar "save:" en una carpeta del anfitrion).
void RegisterGuestLink(const std::string& link, const std::string& target)
{
    std::lock_guard<std::mutex> g(g_pathMutex);
    g_links[Lower(link)] = target;
}
std::string HostDataDir() { return DataDir(); }

GUEST_IMPORT(ObCreateSymbolicLink)
{
    TRACE_IMPORT("ObCreateSymbolicLink");
    std::string link = Lower(ReadAnsiString(ctx.r3.u32)), target = ReadAnsiString(ctx.r4.u32);
    if (g_trace) std::fprintf(stderr, "[file] enlace '%s' -> '%s'\n", link.c_str(), target.c_str());
    std::lock_guard<std::mutex> g(g_pathMutex);
    g_links[link] = target;
    ctx.r3.u64 = STATUS_SUCCESS;
}

GUEST_IMPORT(ObDeleteSymbolicLink)
{
    TRACE_IMPORT("ObDeleteSymbolicLink");
    std::lock_guard<std::mutex> g(g_pathMutex);
    g_links.erase(Lower(ReadAnsiString(ctx.r3.u32)));
    ctx.r3.u64 = STATUS_SUCCESS;
}

// ---- Abrir / crear ---------------------------------------------------------------------------------
enum { FILE_SUPERSEDE, FILE_OPEN, FILE_CREATE, FILE_OPEN_IF, FILE_OVERWRITE, FILE_OVERWRITE_IF };
constexpr uint32_t FILE_DIRECTORY_FILE = 0x1;

static uint32_t OpenFile(uint32_t pHandle, uint32_t access, uint32_t attrs, uint32_t iosb,
                         uint32_t disposition, uint32_t options)
{
    bool exists = false;
    std::string host = PathFromAttributes(attrs, &exists);
    bool wantWrite = (access & (0x40000000 /*GENERIC_WRITE*/ | 0x2 /*FILE_WRITE_DATA*/ | 0x4 /*FILE_APPEND_DATA*/ | 0x10000000)) != 0;
    uint32_t info = 1;  // FILE_OPENED

    struct stat st;
    bool isDir = exists && ::stat(host.c_str(), &st) == 0 && S_ISDIR(st.st_mode);

    if (!exists)
    {
        if (disposition == FILE_OPEN || disposition == FILE_OVERWRITE)
        {
            GStoreIoStatus(iosb, STATUS_OBJECT_NAME_NOT_FOUND, 0);
            return STATUS_OBJECT_NAME_NOT_FOUND;
        }
        // Crear (el directorio padre debe existir)
        if (options & FILE_DIRECTORY_FILE)
        {
            if (::mkdir(host.c_str(), 0755) != 0) { GStoreIoStatus(iosb, STATUS_OBJECT_PATH_NOT_FOUND, 0); return STATUS_OBJECT_PATH_NOT_FOUND; }
            isDir = true;
        }
        info = 2;  // FILE_CREATED
    }
    else if (disposition == FILE_CREATE)
    {
        GStoreIoStatus(iosb, 0xC0000035 /*STATUS_OBJECT_NAME_COLLISION*/, 0);
        return 0xC0000035;
    }

    auto o = std::make_shared<KObj>();
    o->type = KObj::File;
    o->hostPath = host;
    o->isDir = isDir;
    o->signaled = true;
    if (!isDir)
    {
        int flags = wantWrite ? O_RDWR : O_RDONLY;
        if (!exists || disposition == FILE_SUPERSEDE || disposition == FILE_OVERWRITE || disposition == FILE_OVERWRITE_IF) flags |= O_CREAT;
        if (exists && (disposition == FILE_SUPERSEDE || disposition == FILE_OVERWRITE || disposition == FILE_OVERWRITE_IF)) flags |= O_TRUNC;
        o->fd = ::open(host.c_str(), flags, 0644);
        if (o->fd < 0 && wantWrite && exists) o->fd = ::open(host.c_str(), O_RDONLY);  // solo lectura como último recurso
#ifdef __SWITCH__
        { void SwReadCacheEnable(int); if (o->fd >= 0 && !wantWrite && !(flags & (O_CREAT | O_TRUNC))) SwReadCacheEnable(o->fd); }   // 29FH
#endif
        if (o->fd < 0)
        {
            GStoreIoStatus(iosb, STATUS_ACCESS_DENIED, 0);
            return STATUS_ACCESS_DENIED;
        }
    }
    GStore32(pHandle, HandleAdd(o));
    GStoreIoStatus(iosb, STATUS_SUCCESS, info);
    return STATUS_SUCCESS;
}

// NTSTATUS NtOpenFile(HANDLE* h, ACCESS_MASK access, OBJECT_ATTRIBUTES* attrs, IO_STATUS_BLOCK* iosb, ULONG share, ULONG options)
GUEST_IMPORT(NtOpenFile)
{
    TRACE_IMPORT("NtOpenFile");
    ctx.r3.u64 = OpenFile(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, FILE_OPEN, ctx.r8.u32);
}

// NTSTATUS NtCreateFile(HANDLE* h, access, attrs, iosb, LARGE_INTEGER* alloc, fileAttrs, share, disposition, createOptions)
// El noveno parámetro va en la pila (r1 + 0x54).
GUEST_IMPORT(NtCreateFile)
{
    TRACE_IMPORT("NtCreateFile");
    uint32_t options = GLoad32(ctx.r1.u32 + 0x54);
    ctx.r3.u64 = OpenFile(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r10.u32, options);
}

// ---- Leer / escribir ---------------------------------------------------------------------------------
// NTSTATUS NtReadFile(HANDLE h, HANDLE event, void* apc, void* apcCtx, IO_STATUS_BLOCK* iosb,
//                     void* buffer, uint32_t length, LARGE_INTEGER* byteOffset)
GUEST_IMPORT(NtReadFile)
{
    auto f = HandleGet(ctx.r3.u32);
    uint32_t iosb = ctx.r7.u32, buffer = ctx.r8.u32, length = ctx.r9.u32, pOffset = ctx.r10.u32;
    if (!f || f->fd < 0) { ctx.r3.u64 = STATUS_INVALID_PARAMETER; return; }
    uint64_t off = pOffset ? GLoad64(pOffset) : f->position;
    if (pOffset && (int64_t)off < 0) off = f->position;  // -1 = posición actual
    { void WTrapPrepWrite(void*, uint32_t); WTrapPrepWrite(GPtr(buffer), length); }
    ssize_t n = ::pread(f->fd, GPtr(buffer), length, (off_t)off);
    {   // 24CG diagnostico: OBLIVION_PREADLOG=<texto> anota las lecturas de archivos cuya ruta lo contiene, con el contador de la trampa
        static const char* pl = std::getenv("OBLIVION_PREADLOG");
        if (pl && f->hostPath.find(pl) != std::string::npos) { uint32_t WTrapSeq(); std::fprintf(stderr, "[pread] seq=%u off=%llu len=%u dest=%08X\n", WTrapSeq(), (unsigned long long)off, length, buffer); }
    }
    if (g_trace)
    {
        const char* nm = f->hostPath.c_str();
        const char* slash = std::strrchr(nm, '/');
        std::fprintf(stderr, "[read] %s pos=%llX len=%X -> %zd (evento=%X)\n", slash ? slash + 1 : nm,
                     (unsigned long long)off, length, n, ctx.r4.u32);
    }
    if (n < 0) { GStoreIoStatus(iosb, STATUS_UNSUCCESSFUL, 0); ctx.r3.u64 = STATUS_UNSUCCESSFUL; return; }
    f->position = off + n;
    if (n == 0 && length != 0) { GStoreIoStatus(iosb, STATUS_END_OF_FILE, 0); ctx.r3.u64 = STATUS_END_OF_FILE; return; }
    GStoreIoStatus(iosb, STATUS_SUCCESS, (uint32_t)n);
    ctx.r3.u64 = STATUS_SUCCESS;
}

// NTSTATUS NtWriteFile(... mismos parámetros que NtReadFile)
GUEST_IMPORT(NtWriteFile)
{
    auto f = HandleGet(ctx.r3.u32);
    uint32_t iosb = ctx.r7.u32, buffer = ctx.r8.u32, length = ctx.r9.u32, pOffset = ctx.r10.u32;
    if (!f || f->fd < 0) { ctx.r3.u64 = STATUS_INVALID_PARAMETER; return; }
    uint64_t off = pOffset ? GLoad64(pOffset) : f->position;
    if (pOffset && (int64_t)off < 0) off = f->position;
    ssize_t n = ::pwrite(f->fd, GPtr(buffer), length, (off_t)off);
    if (n < 0) { GStoreIoStatus(iosb, STATUS_ACCESS_DENIED, 0); ctx.r3.u64 = STATUS_ACCESS_DENIED; return; }
    f->position = off + n;
    GStoreIoStatus(iosb, STATUS_SUCCESS, (uint32_t)n);
    ctx.r3.u64 = STATUS_SUCCESS;
}

GUEST_IMPORT(NtFlushBuffersFile)
{
    auto f = HandleGet(ctx.r3.u32);
    if (f && f->fd >= 0) ::fsync(f->fd);
    GStoreIoStatus(ctx.r4.u32, STATUS_SUCCESS, 0);
    ctx.r3.u64 = STATUS_SUCCESS;
}

// ---- Información de fichero -----------------------------------------------------------------------------
// FILE_INFORMATION_CLASS usadas: 4 Basic, 5 Standard, 10 Rename, 13 Disposition, 14 Position,
// 19 Allocation, 20 EndOfFile, 34 NetworkOpen.
static void FillNetworkOpenInfo(uint32_t p, const struct stat& st)
{
    GStore64(p + 0x00, ToFileTime(st.st_ctime));
    GStore64(p + 0x08, ToFileTime(st.st_atime));
    GStore64(p + 0x10, ToFileTime(st.st_mtime));
    GStore64(p + 0x18, ToFileTime(st.st_ctime));
    GStore64(p + 0x20, (uint64_t)st.st_size);
    GStore64(p + 0x28, (uint64_t)st.st_size);
    GStore32(p + 0x30, S_ISDIR(st.st_mode) ? 0x10 : 0x80);  // FILE_ATTRIBUTE_DIRECTORY / NORMAL
}

// NTSTATUS NtQueryFullAttributesFile(OBJECT_ATTRIBUTES* attrs, FILE_NETWORK_OPEN_INFORMATION* info)
GUEST_IMPORT(NtQueryFullAttributesFile)
{
    TRACE_IMPORT("NtQueryFullAttributesFile");
    bool exists = false;
    std::string host = PathFromAttributes(ctx.r3.u32, &exists);
    struct stat st;
    if (!exists || ::stat(host.c_str(), &st) != 0) { ctx.r3.u64 = STATUS_OBJECT_NAME_NOT_FOUND; return; }
    FillNetworkOpenInfo(ctx.r4.u32, st);
    ctx.r3.u64 = STATUS_SUCCESS;
}

// NTSTATUS NtQueryInformationFile(HANDLE h, IO_STATUS_BLOCK* iosb, void* info, uint32_t length, uint32_t class)
GUEST_IMPORT(NtQueryInformationFile)
{
    TRACE_IMPORT("NtQueryInformationFile");
    { static int n = 0; if (std::getenv("OBLIVION_FILEDIAG") && n++ < 60) std::fprintf(stderr, "[filediag] NtQueryInformationFile clase=%u longitud=%u info=%08X lr=%08X\n", ctx.r7.u32, ctx.r6.u32, ctx.r5.u32, (uint32_t)ctx.lr); }
    auto f = HandleGet(ctx.r3.u32);
    uint32_t iosb = ctx.r4.u32, info = ctx.r5.u32, cls = ctx.r7.u32;
    if (!f) { ctx.r3.u64 = STATUS_INVALID_PARAMETER; return; }
    struct stat st{};
    if (f->fd >= 0) ::fstat(f->fd, &st); else ::stat(f->hostPath.c_str(), &st);
    uint32_t written = 0;
    switch (cls)
    {
    case 4:   // FileBasicInformation
        GStore64(info + 0x00, ToFileTime(st.st_ctime)); GStore64(info + 0x08, ToFileTime(st.st_atime));
        GStore64(info + 0x10, ToFileTime(st.st_mtime)); GStore64(info + 0x18, ToFileTime(st.st_ctime));
        GStore32(info + 0x20, S_ISDIR(st.st_mode) ? 0x10 : 0x80);
        written = 0x28; break;
    case 5:   // FileStandardInformation
        GStore64(info + 0x00, (uint64_t)st.st_size); GStore64(info + 0x08, (uint64_t)st.st_size);
        GStore32(info + 0x10, 1); GStore8(info + 0x14, 0); GStore8(info + 0x15, S_ISDIR(st.st_mode) ? 1 : 0);
        written = 0x18; break;
    case 14:  // FilePositionInformation
        GStore64(info, f->position); written = 8; break;
    case 34:  // FileNetworkOpenInformation
        FillNetworkOpenInfo(info, st); written = 0x38; break;
    default:
        { static int nu = 0; if (nu++ < 20) std::fprintf(stderr, "[file] NtQueryInformationFile: clase %u sin implementar\n", cls); }
        GStoreIoStatus(iosb, STATUS_NOT_IMPLEMENTED, 0); ctx.r3.u64 = STATUS_NOT_IMPLEMENTED; return;
    }
    if (f->hostPath.find("/contenido/") != std::string::npos)
        std::fprintf(stderr, "[file] NtQueryInformationFile clase %u en %s -> tam %lld, devuelve %08X %08X %08X %08X\n", cls, f->hostPath.c_str(), (long long)st.st_size, GLoad32(info), GLoad32(info + 4), GLoad32(info + 8), GLoad32(info + 12));
    GStoreIoStatus(iosb, STATUS_SUCCESS, written);
    ctx.r3.u64 = STATUS_SUCCESS;
}

// NTSTATUS NtSetInformationFile(HANDLE h, IO_STATUS_BLOCK* iosb, void* info, uint32_t length, uint32_t class)
GUEST_IMPORT(NtSetInformationFile)
{
    TRACE_IMPORT("NtSetInformationFile");
    auto f = HandleGet(ctx.r3.u32);
    uint32_t iosb = ctx.r4.u32, info = ctx.r5.u32, cls = ctx.r7.u32;
    if (!f) { ctx.r3.u64 = STATUS_INVALID_PARAMETER; return; }
    uint32_t status = STATUS_SUCCESS;
    switch (cls)
    {
    case 4:  case 19: break;                                   // atributos / reserva: se ignoran
    case 14: f->position = GLoad64(info); break;               // FilePositionInformation
    case 20: if (f->fd >= 0) status = ::ftruncate(f->fd, (off_t)GLoad64(info)) == 0 ? STATUS_SUCCESS : STATUS_ACCESS_DENIED; break;
    case 13: f->deleteOnClose = GLoad8(info) != 0; break;      // FileDispositionInformation
    case 10:
    {   // 23BG: FileRenameInformation { u8 ReplaceIfExists; u32 RootDirectory (+4); OBJECT_STRING FileName (+8: u16 len, u16 max, char* buf) }
        // El guardado de partida escribe un temporal y lo renombra; antes devolvia "no implementado" y el juego decia
        // "proceso de guardado erroneo".
        bool replace = GLoad8(info) != 0;
        uint32_t root = GLoad32(info + 4), len = GLoad16(info + 8), buf = GLoad32(info + 12);
        std::string name; for (uint32_t i = 0; i < len && buf; i++) name += (char)GLoad8(buf + i);
        std::string baseDir;
        if (root) { if (auto d = HandleGet(root)) baseDir = d->hostPath; }
        else { size_t sl = f->hostPath.rfind('/'); if (sl != std::string::npos) baseDir = f->hostPath.substr(0, sl); }
        bool ex = false;
        std::string dst = (name.find(':') != std::string::npos || name.rfind("\\", 0) == 0) ? ResolveGuestPath(name, "", &ex) : ResolveGuestPath(name, baseDir, &ex);
        struct stat stt{};
        if (!replace && ::stat(dst.c_str(), &stt) == 0) status = 0xC0000035;   // STATUS_OBJECT_NAME_COLLISION
        else if (::rename(f->hostPath.c_str(), dst.c_str()) == 0) { std::fprintf(stderr, "[file] renombrar %s -> %s\n", f->hostPath.c_str(), dst.c_str()); f->hostPath = dst; }
        else { std::fprintf(stderr, "[file] renombrar %s -> %s FALLO (%s)\n", f->hostPath.c_str(), dst.c_str(), std::strerror(errno)); status = STATUS_ACCESS_DENIED; }
        break;
    }
    default:
        { static int nu = 0; if (nu++ < 20) std::fprintf(stderr, "[file] NtSetInformationFile: clase %u sin implementar\n", cls); }
        status = STATUS_NOT_IMPLEMENTED; break;
    }
    if (f->hostPath.find("/contenido/") != std::string::npos)
        std::fprintf(stderr, "[file] NtSetInformationFile clase %u en %s (dato %08X %08X) -> %08X\n", cls, f->hostPath.c_str(), GLoad32(info), GLoad32(info + 4), status);
    GStoreIoStatus(iosb, status, 0);
    ctx.r3.u64 = status;
}

// NTSTATUS NtQueryVolumeInformationFile(HANDLE h, IO_STATUS_BLOCK* iosb, void* info, uint32_t length, uint32_t class)
GUEST_IMPORT(NtQueryVolumeInformationFile)
{
    TRACE_IMPORT("NtQueryVolumeInformationFile");
    uint32_t iosb = ctx.r4.u32, info = ctx.r5.u32, cls = ctx.r7.u32, written = 0;
    switch (cls)
    {
    case 3:   // FileFsSizeInformation: espacio libre ficticio y holgado (64 GB, unidades de 4 KB)
        GStore64(info + 0x00, 0x1000000); GStore64(info + 0x08, 0x1000000);
        GStore32(info + 0x10, 8); GStore32(info + 0x14, 512); written = 0x18; break;
    case 4:   // FileFsDeviceInformation: tipo disco, propiedades por defecto
        GStore32(info + 0, 7); GStore32(info + 4, 0); written = 8; break;
    case 5:   // FileFsAttributeInformation
        GStore32(info + 0, 0x3); GStore32(info + 4, 255); GStore32(info + 8, 0); written = 12; break;
    default:
        if (g_trace) std::fprintf(stderr, "[file] NtQueryVolumeInformationFile: clase %u sin implementar\n", cls);
        GStoreIoStatus(iosb, STATUS_NOT_IMPLEMENTED, 0); ctx.r3.u64 = STATUS_NOT_IMPLEMENTED; return;
    }
    GStoreIoStatus(iosb, STATUS_SUCCESS, written);
    ctx.r3.u64 = STATUS_SUCCESS;
}

// NTSTATUS NtDeviceIoControlFile(...)  -> sin controladores de dispositivo
GUEST_IMPORT(NtDeviceIoControlFile)
{
    TRACE_IMPORT("NtDeviceIoControlFile");
    ctx.r3.u64 = STATUS_INVALID_DEVICE_REQUEST;
}

// ---- Enumeración de directorios ---------------------------------------------------------------------------
static bool GlobMatch(const char* pat, const char* s)
{
    while (*pat)
    {
        if (*pat == '*')
        {
            while (*pat == '*') pat++;
            if (!*pat) return true;
            for (; *s; s++) if (GlobMatch(pat, s)) return true;
            return false;
        }
        if (!*s || (*pat != '?' && std::tolower((unsigned char)*pat) != std::tolower((unsigned char)*s))) return false;
        pat++; s++;
    }
    return !*s;
}

// NTSTATUS NtQueryDirectoryFile(HANDLE h, event, apc, apcCtx, IO_STATUS_BLOCK* iosb, void* info, uint32_t length,
//                               ANSI_STRING* fileName, BOOLEAN restart)
// En Xbox 360 NO hay parámetro de clase de información: siempre es FILE_DIRECTORY_INFORMATION (nombre ANSI
// en +0x40). El nombre (patrón) va en r10 y el último parámetro (reinicio) en la pila, en r1 + 0x54.
// Se devuelve una entrada por llamada.
GUEST_IMPORT(NtQueryDirectoryFile)
{
    TRACE_IMPORT("NtQueryDirectoryFile");
    auto f = HandleGet(ctx.r3.u32);
    uint32_t iosb = ctx.r7.u32, info = ctx.r8.u32, length = ctx.r9.u32, cls = 1;
    uint32_t pName = ctx.r10.u32;
    bool restart = (GLoad32(ctx.r1.u32 + 0x54) & 0xFF) != 0;
    if (!f || !f->isDir) { ctx.r3.u64 = STATUS_INVALID_PARAMETER; return; }

    if (pName) f->pattern = ReadAnsiString(pName);
    if (g_trace) std::fprintf(stderr, "[dir] %s patron='%s' reinicio=%d\n", f->hostPath.c_str(), f->pattern.c_str(), (int)restart);
    if (!f->dirLoaded || restart)
    {
        f->dirEntries.clear();
        if (DIR* d = ::opendir(f->hostPath.c_str()))
        {
            while (dirent* e = ::readdir(d))
                if (std::strcmp(e->d_name, ".") && std::strcmp(e->d_name, "..") && !std::strchr(e->d_name, ':') && !HideVideo(e->d_name))  // ignora los ":Zone.Identifier" de Windows
                    f->dirEntries.push_back(e->d_name);
            ::closedir(d);
        }
        std::sort(f->dirEntries.begin(), f->dirEntries.end());
        f->dirIndex = 0;
        f->dirLoaded = true;
    }

    while (f->dirIndex < f->dirEntries.size())
    {
        const std::string& name = f->dirEntries[f->dirIndex++];
        if (!f->pattern.empty() && !GlobMatch(f->pattern.c_str(), name.c_str())) continue;

        struct stat st{};
        ::stat((f->hostPath + "/" + name).c_str(), &st);
        // FILE_DIRECTORY_INFORMATION (1) y FILE_BOTH_DIRECTORY_INFORMATION (3), con nombres ANSI.
        uint32_t nameOff = cls == 3 ? 0x46 : 0x40;
        if (cls != 1 && cls != 3) { ctx.r3.u64 = STATUS_NOT_IMPLEMENTED; GStoreIoStatus(iosb, STATUS_NOT_IMPLEMENTED, 0); return; }
        if (nameOff + name.size() > length) { ctx.r3.u64 = 0x80000005; /*STATUS_BUFFER_OVERFLOW*/ GStoreIoStatus(iosb, 0x80000005, 0); return; }
        std::memset(GPtr(info), 0, nameOff);
        GStore32(info + 0x00, 0);  // NextEntryOffset
        GStore64(info + 0x08, ToFileTime(st.st_ctime)); GStore64(info + 0x10, ToFileTime(st.st_atime));
        GStore64(info + 0x18, ToFileTime(st.st_mtime)); GStore64(info + 0x20, ToFileTime(st.st_ctime));
        GStore64(info + 0x28, (uint64_t)st.st_size);    GStore64(info + 0x30, (uint64_t)st.st_size);
        GStore32(info + 0x38, S_ISDIR(st.st_mode) ? 0x10 : 0x80);
        GStore32(info + 0x3C, (uint32_t)name.size());
        std::memcpy(GPtr(info + nameOff), name.data(), name.size());
        GStoreIoStatus(iosb, STATUS_SUCCESS, nameOff + (uint32_t)name.size());
        ctx.r3.u64 = STATUS_SUCCESS;
        return;
    }
    GStoreIoStatus(iosb, STATUS_NO_MORE_FILES, 0);
    ctx.r3.u64 = f->dirLoaded && f->dirIndex == 0 && f->dirEntries.empty() ? STATUS_NO_SUCH_FILE : STATUS_NO_MORE_FILES;
}
