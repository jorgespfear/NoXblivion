// Servicios de la interfaz de la consola (xam.xex) y seguridad/criptografía (xboxkrnl: Xe*, Xex*).
// Estado: comportamiento mínimo y seguro (un solo jugador conectado, sin red, sin almacenamiento de
// contenido todavía). Cada función indica qué hace y qué falta.
#include <unistd.h>
#include <sys/stat.h>
#include <thread>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <string>
#include <cstdio>
#include "kobj.h"

#include <cstring>
#include <dirent.h>
#include <map>
#include <vector>
#include <mutex>

constexpr uint32_t kTitleId = 0x425307D1;  // identificador de título de Oblivion (Xbox 360)

constexpr uint32_t ERROR_SUCCESS_ = 0;
constexpr uint32_t ERROR_DEVICE_NOT_CONNECTED = 0x048F;
constexpr uint32_t ERROR_NO_MORE_FILES_ = 18;
constexpr uint32_t ERROR_EMPTY_ = 0x10D2;
constexpr uint32_t ERROR_CANCELLED_ = 1223;
constexpr uint32_t ERROR_PATH_NOT_FOUND_ = 3;
constexpr uint32_t ERROR_NOT_FOUND_ = 1168;

// ---- Seguridad -------------------------------------------------------------------------------
// BOOL XexCheckExecutablePrivilege(uint32_t privilege)  -> ningún privilegio especial concedido
GUEST_IMPORT(XexCheckExecutablePrivilege) { TRACE_IMPORT("XexCheckExecutablePrivilege"); ctx.r3.u64 = 0; }

GUEST_IMPORT(XeKeysConsolePrivateKeySign)         { ctx.r3.u64 = 0; }  // falla (no hay claves de consola)
GUEST_IMPORT(XeKeysConsoleSignatureVerification)  { ctx.r3.u64 = 0; }

// SHA-1 sencilla (RFC 3174) para XeCryptSha.
struct Sha1
{
    uint32_t h[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
    uint8_t buf[64];
    uint64_t total = 0;
    size_t fill = 0;

    static uint32_t rol(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }

    void block(const uint8_t* p)
    {
        uint32_t w[80];
        for (int i = 0; i < 16; i++) w[i] = (uint32_t(p[i * 4]) << 24) | (p[i * 4 + 1] << 16) | (p[i * 4 + 2] << 8) | p[i * 4 + 3];
        for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; i++)
        {
            uint32_t f, k;
            if (i < 20)      { f = (b & c) | (~b & d);           k = 0x5A827999; }
            else if (i < 40) { f = b ^ c ^ d;                    k = 0x6ED9EBA1; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d);  k = 0x8F1BBCDC; }
            else             { f = b ^ c ^ d;                    k = 0xCA62C1D6; }
            uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }

    void update(const uint8_t* p, size_t n)
    {
        total += n;
        while (n)
        {
            size_t take = std::min(n, 64 - fill);
            std::memcpy(buf + fill, p, take);
            fill += take; p += take; n -= take;
            if (fill == 64) { block(buf); fill = 0; }
        }
    }

    void final(uint8_t out[20])
    {
        uint64_t bits = total * 8;
        uint8_t pad = 0x80;
        update(&pad, 1);
        uint8_t zero = 0;
        while (fill != 56) update(&zero, 1);
        uint8_t len[8];
        for (int i = 0; i < 8; i++) len[i] = (uint8_t)(bits >> (56 - 8 * i));
        update(len, 8);
        for (int i = 0; i < 5; i++) { out[i * 4] = h[i] >> 24; out[i * 4 + 1] = h[i] >> 16; out[i * 4 + 2] = h[i] >> 8; out[i * 4 + 3] = h[i]; }
    }
};

// void XeCryptSha(const void* in1, uint32_t len1, const void* in2, uint32_t len2,
//                 const void* in3, uint32_t len3, uint8_t* out, uint32_t outLen)
GUEST_IMPORT(XeCryptSha)
{
    TRACE_IMPORT("XeCryptSha");
    Sha1 s;
    uint32_t args[3][2] = { { ctx.r3.u32, ctx.r4.u32 }, { ctx.r5.u32, ctx.r6.u32 }, { ctx.r7.u32, ctx.r8.u32 } };
    for (auto& a : args)
        if (a[0] && a[1]) s.update((const uint8_t*)GPtr(a[0]), a[1]);
    uint8_t digest[20];
    s.final(digest);
    uint32_t out = ctx.r9.u32, outLen = ctx.r10.u32;
    if (out) std::memcpy(GPtr(out), digest, std::min<uint32_t>(outLen, 20));
}

// ---- Información del sistema y del título -------------------------------------------------------
GUEST_IMPORT(XamGetSystemVersion) { ctx.r3.u64 = 0x20000000 | 17559; }

// NTSTATUS XamGetExecutionId(XEX_EXECUTION_ID** out)  -> apunta a la copia de la cabecera del XEX
GUEST_IMPORT(XamGetExecutionId)
{
    TRACE_IMPORT("XamGetExecutionId");
    uint32_t id = XexOptHeader(0x40006);
    if (!id) { ctx.r3.u64 = ERROR_NOT_FOUND_; return; }
    GStore32(ctx.r3.u32, id);
    ctx.r3.u64 = STATUS_SUCCESS;
}

GUEST_IMPORT(XNetLogonGetTitleID) { ctx.r3.u64 = kTitleId; }

extern std::atomic<uint32_t> g_padButtons, g_padPacket;
extern std::atomic<int> g_padAxis[4], g_padTrig[2];

// ---- Entrada (mando) ---------------------------------------------------------------------------
// Un mando conectado en el puerto 0, sin pulsaciones. La lectura real del mando de la Switch
// (Joy-Con / Pro Controller) se enlazará aquí.
// DWORD XamInputGetCapabilities(DWORD user, DWORD flags, XINPUT_CAPABILITIES* caps)
GUEST_IMPORT(XamInputGetCapabilities)
{
    TRACE_IMPORT("XamInputGetCapabilities");
    uint32_t user = ctx.r3.u32, caps = ctx.r5.u32;
    if (user != 0 && user != 0xFF) { ctx.r3.u64 = ERROR_DEVICE_NOT_CONNECTED; return; }
    std::memset(GPtr(caps), 0, 20);
    GStore8(caps + 0, 1);       // Type: gamepad
    GStore8(caps + 1, 1);       // SubType: gamepad estándar
    GStore16(caps + 4, 0xF3FF); // todos los botones
    GStore8(caps + 6, 0xFF);    // gatillo izquierdo
    GStore8(caps + 7, 0xFF);    // gatillo derecho
    ctx.r3.u64 = ERROR_SUCCESS_;
}

// 29FP: lector del fichero de ordenes del mando en su propio hilo: cada 100 ms mira si hay una linea, la guarda y vacia el fichero
static std::mutex g_pfMu; static std::string g_pfLine; static std::atomic<bool> g_pfHave{false};
static bool PadFileTake(const char* padFile, char* out, size_t n)
{
    static std::once_flag once;
    std::call_once(once, [padFile] {
        std::thread([padFile] {
            for (;;)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                if (g_pfHave.load(std::memory_order_acquire)) continue;   // la anterior aun no se ha usado
                FILE* f = std::fopen(padFile, "r"); if (!f) continue;
                char line[64] = {0}; bool got = std::fgets(line, sizeof line, f) != nullptr; std::fclose(f);
                if (!got || !line[0]) continue;
                if (FILE* w = std::fopen(padFile, "w")) std::fclose(w);   // vaciar
                { std::lock_guard<std::mutex> lk(g_pfMu); g_pfLine = line; }
                g_pfHave.store(true, std::memory_order_release);
            }
        }).detach();
    });
    if (!g_pfHave.load(std::memory_order_acquire)) return false;
    { std::lock_guard<std::mutex> lk(g_pfMu); std::snprintf(out, n, "%s", g_pfLine.c_str()); }
    g_pfHave.store(false, std::memory_order_release);
    return true;
}
// DWORD XamInputGetState(DWORD user, DWORD flags, XINPUT_STATE* state)

GUEST_IMPORT(XamInputGetState)
{
    uint32_t user = ctx.r3.u32, state = ctx.r5.u32;
    if (user != 0 && user != 0xFF) { ctx.r3.u64 = ERROR_DEVICE_NOT_CONNECTED; return; }
    std::memset(GPtr(state), 0, 16);
    uint32_t buttons = g_padButtons.load();
    // OBLIVION_AUTOSTART=1: pulsa Start 0,6 s cada 5 s (pruebas sin ventana ni teclado)
    static const bool autoStart = std::getenv("OBLIVION_AUTOSTART") != nullptr;
    if (autoStart)
    {
        static const auto t0 = std::chrono::steady_clock::now();
        double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (std::fmod(t, 5.0) < 0.6) buttons |= 0x0010;
    }
    // OBLIVION_AUTOPAD="seg:botones_hex,...": pulsa esos botones 0,4 s en cada instante (p. ej. "8:10,14:1000" = Start a los 8 s, A a los 14 s).
    // Si la lista termina en "+", repite el ultimo boton cada 4 s. Sirve para recorrer los menus sin teclado.
    static const char* autoPad = std::getenv("OBLIVION_AUTOPAD");
    if (autoPad && *autoPad)
    {
        static const auto t0 = std::chrono::steady_clock::now();
        double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        double lastT = -1; uint32_t lastM = 0;
        for (const char* p = autoPad; *p;)
        {
            char* e; double ts = std::strtod(p, &e);
            if (e == p || *e != ':') { if (*p == '+' && lastT >= 0 && t > lastT && std::fmod(t - lastT, 4.0) < 0.4) buttons |= lastM; break; }
            uint32_t m = (uint32_t)std::strtoul(e + 1, &e, 16);
            if (t >= ts && t < ts + 0.4) buttons |= m;
            lastT = ts; lastM = m;
            p = (*e == ',') ? e + 1 : e;
        }
    }
    static int padStickAx = -1, padStickVal = 0; static bool padRT = false;
    // 23AT: OBLIVION_PADFILE=<fichero>: cada 100 ms se lee; una linea con "a", "b", "start", "back", "arriba", "abajo", "izq", "der"
    // pulsa ese boton 0,3 s; "foto" guarda la pantalla (captura_orden_N.ppm). El fichero se vacia al leerlo. Sirve para manejar el
    // juego paso a paso desde fuera (pruebas), sin depender de tiempos.
    {
        static const char* padFile = std::getenv("OBLIVION_PADFILE");
        static auto lastPoll = std::chrono::steady_clock::now(), pressUntil = lastPoll;
        static uint32_t pressMask = 0;
        static int stickAx = -1, stickVal = 0; static auto stickUntil = lastPoll, rtUntil = lastPoll;
        auto now = std::chrono::steady_clock::now();
        // 29FP: el fichero lo lee otro hilo cada 100 ms (PadFileTake). Abrirlo, leerlo y cerrarlo desde aqui eran ~6 peticiones al
        // sistema de ficheros por vuelta en el HILO DEL JUEGO (~2,5 % de su tiempo en la Switch, donde OBLIVION_PADFILE va de serie).
        char line[64] = {0};
        const bool got = padFile && PadFileTake(padFile, line, sizeof line);
        (void)lastPoll;
        {
            {
                if (got && line[0])
                {
                    std::string c(line); while (!c.empty() && (c.back() == '\n' || c.back() == '\r' || c.back() == ' ')) c.pop_back();
                    static const struct { const char* n; uint32_t m; } map[] = {{"a", 0x1000}, {"b", 0x2000}, {"x", 0x4000}, {"y", 0x8000}, {"start", 0x10}, {"back", 0x20},
                                                                                 {"arriba", 1}, {"abajo", 2}, {"izq", 4}, {"der", 8}, {"ls", 0x40}, {"rs", 0x80}, {"lb", 0x100}, {"rb", 0x200}};
                    int durMs = 600; { size_t sp = c.find(' '); if (sp != std::string::npos) { durMs = std::atoi(c.c_str() + sp + 1); c.resize(sp); if (durMs <= 0) durMs = 600; } }
                    uint32_t m = 0; for (auto& e : map) if (c == e.n) m = e.m;
                    // sticks: stick_* = izquierdo (moverse), mirar_* = derecho (girar), 0,6 s
                    static const struct { const char* n; int ax, v; } sticks[] = {{"stick_arriba", 1, 32767}, {"stick_abajo", 1, -32767}, {"stick_izq", 0, -32767}, {"stick_der", 0, 32767},
                                                                                {"mirar_arriba", 3, 32767}, {"mirar_abajo", 3, -32767}, {"mirar_izq", 2, -32767}, {"mirar_der", 2, 32767}};
                    for (auto& st : sticks) if (c == st.n) { stickAx = st.ax; stickVal = st.v; stickUntil = now + std::chrono::milliseconds(durMs); std::fprintf(stderr, "[orden] %s\n", c.c_str()); }
                    if (c == "rt") { rtUntil = now + std::chrono::milliseconds(300); std::fprintf(stderr, "[orden] rt\n"); }   // 29GV: golpear
                    if (m) { pressMask = m; pressUntil = now + std::chrono::milliseconds(300); std::fprintf(stderr, "[orden] pulsar %s\n", c.c_str()); }
                    else if (c == "foto") { extern std::atomic<int> g_dumpRequest; g_dumpRequest++; extern std::atomic<int> g_fotoN; g_fotoN++; std::fprintf(stderr, "[orden] foto\n"); }
                    else if (c == "captura") { void GpuRequestCapture(uint32_t); GpuRequestCapture(3); std::fprintf(stderr, "[orden] captura del fotograma de dentro de 3\n"); }
                }
            }
        }
        if (now < pressUntil) buttons |= pressMask;
        padRT = now < rtUntil;
        padStickAx = now < stickUntil ? stickAx : -1; padStickVal = stickVal;
    }
    static uint32_t extra = 0, lastB = 0;
    if ((buttons | (padRT ? 0x10000u : 0)) != lastB) { extra++; lastB = buttons | (padRT ? 0x10000u : 0); }
    uint32_t pkt = g_padPacket.load() + extra;
    GStore32(state, pkt);
    GStore16(state + 4, (uint16_t)buttons);
    GStore8(state + 6, (uint8_t)g_padTrig[0].load());
    GStore8(state + 7, padRT ? 255 : (uint8_t)g_padTrig[1].load());
    for (int i = 0; i < 4; i++) GStore16(state + 8 + 2 * i, (uint16_t)(int16_t)(i == padStickAx ? padStickVal : g_padAxis[i].load()));
    if (padStickAx >= 0) { static uint32_t k = 0; GStore32(state, pkt + (++k)); }   // que el juego vea el estado como nuevo
    ctx.r3.u64 = ERROR_SUCCESS_;
}

GUEST_IMPORT(XamInputSetState)       { ctx.r3.u64 = ERROR_SUCCESS_; }  // vibración: se ignora
GUEST_IMPORT(XamInputGetKeystrokeEx) { ctx.r3.u64 = ERROR_EMPTY_; }    // sin teclas pendientes

// ---- Usuario y perfil --------------------------------------------------------------------------
// uint32_t XamUserGetSigninState(DWORD user)  -> 1 = sesión local iniciada en el usuario 0
GUEST_IMPORT(XamUserGetSigninState) { ctx.r3.u64 = ctx.r3.u32 == 0 ? 1 : 0; }

// NTSTATUS XamUserGetXUID(DWORD user, DWORD type, uint64_t* xuid)
GUEST_IMPORT(XamUserGetXUID)
{
    TRACE_IMPORT("XamUserGetXUID");
    if (ctx.r5.u32) GStore64(ctx.r5.u32, 0xE000000000000001ull);
    ctx.r3.u64 = ctx.r3.u32 == 0 ? ERROR_SUCCESS_ : ERROR_NOT_FOUND_;
}

// Los ajustes de perfil se devuelven vacíos (el juego usará valores por defecto).
GUEST_IMPORT(XamUserReadProfileSettings)  { TRACE_IMPORT("XamUserReadProfileSettings"); ctx.r3.u64 = ERROR_NOT_FOUND_; }
static void CompleteOverlapped(uint32_t ov, uint32_t result, uint32_t length);
// 23BH: XamUserWriteProfileSettings(user r3, n r4, settings r5, XOVERLAPPED* r6): se completa el overlapped
GUEST_IMPORT(XamUserWriteProfileSettings) { uint32_t ov = ctx.r6.u32; if (ov && GuestIsCommitted(ov)) { CompleteOverlapped(ov, ERROR_SUCCESS_, 0); ctx.r3.u64 = 997; } else ctx.r3.u64 = ERROR_SUCCESS_; }

// ---- Notificaciones --------------------------------------------------------------------------
// HANDLE XamNotifyCreateListener(uint64_t mask)
GUEST_IMPORT(XamNotifyCreateListener)
{
    TRACE_IMPORT("XamNotifyCreateListener");
    auto o = std::make_shared<KObj>();
    o->type = KObj::Generic;
    ctx.r3.u64 = HandleAdd(o);
}

GUEST_IMPORT(XNotifyGetNext)     { ctx.r3.u64 = 0; }  // sin notificaciones pendientes
GUEST_IMPORT(XNotifyPositionUI)  { ctx.r3.u64 = 0; }

// ---- Interfaz de usuario del sistema (no hay panel de la consola) -----------------------------------
GUEST_IMPORT(XamShowSigninUI)              { ctx.r3.u64 = ERROR_CANCELLED_; }
// 23AU: termina una operacion asincrona de XAM: XOVERLAPPED { InternalLow(resultado) +0, InternalHigh(longitud) +4,
// InternalContext +8, hEvent +0xC, pCompletionRoutine +0x10, dwCompletionContext +0x14, dwExtendedError +0x18 }.
static void CompleteOverlapped(uint32_t ov, uint32_t result, uint32_t length)
{
    if (!ov) return;
    GStore32(ov + 0x04, length);
    GStore32(ov + 0x18, result);
    GStore32(ov + 0x00, result);
    if (uint32_t ev = GLoad32(ov + 0x0C))
        if (auto o = HandleGet(ev)) { KLockWake g; o->signaled = true; KObjWake(*o); }
}
// DWORD XamShowKeyboardUI(user, flags, wchar* defaultText, wchar* title, wchar* description, wchar* result, DWORD cchResult, XOVERLAPPED*)
// 23AU: no hay teclado en pantalla: se "escribe" el nombre de OBLIVION_NAME (por defecto "Viajero") y se acepta al instante.
GUEST_IMPORT(XamShowKeyboardUI)
{
    TRACE_IMPORT("XamShowKeyboardUI");
    uint32_t res = ctx.r8.u32, cch = ctx.r9.u32, ov = ctx.r10.u32;
    const char* e = std::getenv("OBLIVION_NAME");
    std::string name = e && *e ? e : "Viajero";
    uint32_t n = 0;
    if (res && cch)
    {
        for (; n < name.size() && n + 1 < cch; n++) GStore16(res + 2 * n, (uint8_t)name[n]);   // ASCII -> UTF-16 big-endian
        GStore16(res + 2 * n, 0);
    }
    std::fprintf(stderr, "[xam] teclado en pantalla: se escribe \"%s\"\n", name.c_str());
    if (ov) { CompleteOverlapped(ov, ERROR_SUCCESS_, n); ctx.r3.u64 = 997; /*ERROR_IO_PENDING*/ }
    else ctx.r3.u64 = ERROR_SUCCESS_;
}
GUEST_IMPORT(XamShowMessageBoxUIEx)        { ctx.r3.u64 = ERROR_CANCELLED_; }
// Dispositivo de almacenamiento virtual unico (id 1) = carpeta "hdd/contenido" del anfitrion.
// XamShowDeviceSelectorUI(user, contentType, contentFlags, u64 totalRequested, DWORD* deviceId, XOVERLAPPED*)
// 23BC: el puntero al id va en r7 y el overlapped en r8 (r6 es el tamano de 64 bits). Antes se escribia en r6: al guardar
// partida el juego pasaba el tamano (0x949D3) y el port fallaba al escribir ahi.
GUEST_IMPORT(XamShowDeviceSelectorUI)
{
    TRACE_IMPORT("XamShowDeviceSelectorUI");
    uint32_t idPtr = ctx.r7.u32, ov = ctx.r8.u32;
    if (idPtr && GuestIsCommitted(idPtr)) GStore32(idPtr, 1);
    std::fprintf(stderr, "[xam] XamShowDeviceSelectorUI: usuario %u tipo %08X tamano %llu -> dispositivo 1 (id en %08X, overlapped %08X)\n",
                 ctx.r3.u32, ctx.r4.u32, (unsigned long long)ctx.r6.u64, idPtr, ov);
    if (ov && GuestIsCommitted(ov)) { CompleteOverlapped(ov, 0, 0); ctx.r3.u64 = 997; }   // ERROR_IO_PENDING
    else ctx.r3.u64 = ERROR_SUCCESS_;
}
GUEST_IMPORT(XamShowAchievementsUI)        { ctx.r3.u64 = ERROR_CANCELLED_; }
GUEST_IMPORT(XamShowMarketplaceUI)         { ctx.r3.u64 = ERROR_CANCELLED_; }
GUEST_IMPORT(XamShowDirtyDiscErrorUI)
{
    std::fprintf(stderr, "\n[XamShowDirtyDiscErrorUI] el juego no encuentra datos del disco\n");
    std::fflush(stderr); std::fflush(stdout); _exit(4);
}

// ---- Contenido y guardado (XamContent*) ---------------------------------------------------------
// PENDIENTE: enlazar con un directorio del anfitrión (partidas guardadas, DLC). Por ahora se
// informa de que no hay dispositivo de almacenamiento, que el juego tolera.
void RegisterGuestLink(const std::string& link, const std::string& target);
std::string HostDataDir();

static std::string ReadGuestCStr(uint32_t p, size_t max)
{
    std::string s;
    if (!p) return s;
    for (size_t i = 0; i < max; i++) { char c = *(char*)GPtr(p + (uint32_t)i); if (!c) break; s += c; }
    return s;
}
static void MkdirP(const std::string& path)
{
    for (size_t i = 1; i <= path.size(); i++)
        if (i == path.size() || path[i] == '/') ::mkdir(path.substr(0, i).c_str(), 0755);
}

// uint32_t XamContentGetDeviceState(deviceId, overlapped)  -> dispositivo 1 conectado
GUEST_IMPORT(XamContentGetDeviceState)       { TRACE_IMPORT("XamContentGetDeviceState"); ctx.r3.u64 = ctx.r3.u32 == 1 ? ERROR_SUCCESS_ : ERROR_DEVICE_NOT_CONNECTED; }
// uint32_t XamContentGetDeviceData(deviceId, XDEVICE_DATA*)
GUEST_IMPORT(XamContentGetDeviceData)
{
    TRACE_IMPORT("XamContentGetDeviceData");
    uint32_t id = ctx.r3.u32, p = ctx.r4.u32;
    if (id != 1 || !p) { ctx.r3.u64 = ERROR_DEVICE_NOT_CONNECTED; return; }
    // XDEVICE_DATA { u32 DeviceID; u32 DeviceType; u64 TotalBytes; u64 FreeBytes; wchar_t Name[28]; }
    GStore32(p, 1); GStore32(p + 4, 1);
    GStore32(p + 8, 0); GStore32(p + 12, 0x7FFFFFFF);       // 2 GB
    GStore32(p + 16, 0); GStore32(p + 20, 0x70000000);
    const char* n = "Disco duro"; for (int i = 0; i < 28; i++) { uint16_t c = i < 10 ? (uint8_t)n[i] : 0; GStore16(p + 24 + 2 * i, c); }
    ctx.r3.u64 = ERROR_SUCCESS_;
}
// XamContentCreate(user, rootName, XCONTENT_DATA*, flags, DWORD* disposition, DWORD* licenseMask, overlapped)
// XCONTENT_DATA { u32 DeviceID; u32 ContentType; wchar DisplayName[128]; char FileName[42]; }
// flags: 1 CREATE_NEW, 2 CREATE_ALWAYS, 3 OPEN_EXISTING, 4 OPEN_ALWAYS, 5 TRUNCATE_EXISTING
static uint32_t ContentCreate(uint32_t root, uint32_t data, uint32_t flags, uint32_t dispPtr, uint32_t licPtr)
{
    uint32_t type = GLoad32(data + 4);
    std::string file = ReadGuestCStr(data + 8 + 256, 42), name = ReadGuestCStr(root, 32);
    if (file.empty()) file = "contenido";
    for (auto& c : file) if (c == '/' || c == '\\' || c == ':') c = '_';
    char tb[16]; std::snprintf(tb, sizeof tb, "%08X", type);
    std::string rel = std::string("contenido/") + tb + "/" + file;
    std::string host = HostDataDir() + "/" + rel;
    struct stat st; bool exists = ::stat(host.c_str(), &st) == 0;
    uint32_t mode = flags & 0xF;
    if ((mode == 3 || mode == 5) && !exists) return ERROR_PATH_NOT_FOUND_;
    if (mode == 1 && exists) return 80;     // ERROR_FILE_EXISTS
    MkdirP(host);
    if (!name.empty()) RegisterGuestLink(name + ":", "\\Device\\Harddisk0\\Partition1\\" + [&] { std::string r = rel; for (auto& c : r) if (c == '/') c = '\\'; return r; }());
    if (!exists || mode == 1 || mode == 2 || mode == 5) {   // 23BG: solo al CREAR o SOBRESCRIBIR (al abrir una existente el juego devuelve el nombre que le dio el enumerador y se machacaba el bueno)
    // 23BC: nombre visible (DisplayName, UTF-16 big-endian en data+8), para el enumerador. 23BE: en contenido/<tipo>/.nombres/,
        // FUERA de la carpeta de la partida: el juego lista los ficheros de dentro y un fichero extra le hacia fallar al guardar
        MkdirP(HostDataDir() + "/contenido/" + tb + "/.nombres"); if (FILE* f = std::fopen((HostDataDir() + "/contenido/" + tb + "/.nombres/" + file).c_str(), "wb")) { for (int i = 0; i < 128; i++) { uint16_t c = *(uint16_t*)(g_base + data + 8 + 2 * i); std::fwrite(&c, 2, 1, f); if (!c) break; } std::fclose(f); }   // bytes tal cual (big-endian)
    }
    if (dispPtr) GStore32(dispPtr, exists ? 2 : 1);
    if (licPtr) GStore32(licPtr, 0xFFFFFFFF);
    std::fprintf(stderr, "[guardado] '%s:' -> %s (%s)\n", name.c_str(), host.c_str(), exists ? "existente" : "nuevo");
    return ERROR_SUCCESS_;
}
// 23BC: las operaciones de contenido aceptan un XOVERLAPPED (asincronas): hay que completarlo y devolver ERROR_IO_PENDING;
// antes se devolvia exito sin completarlo y el juego, que espera ese final, daba el guardado por fallido.
static uint32_t FinishContentOp(uint32_t ov, uint32_t result, uint32_t len = 0)
{
    if (ov && GuestIsCommitted(ov)) { CompleteOverlapped(ov, result, len); return 997; }
    return result;
}
// XamContentCreate(user r3, root r4, XCONTENT_DATA* r5, flags r6, disposition* r7, license* r8, XOVERLAPPED* r9)
GUEST_IMPORT(XamContentCreate)               { TRACE_IMPORT("XamContentCreate"); ctx.r3.u64 = FinishContentOp(ctx.r9.u32, ContentCreate(ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32)); }
// XamContentClose(root r3, XOVERLAPPED* r4)
GUEST_IMPORT(XamContentClose)
{
    TRACE_IMPORT("XamContentClose");
    std::fprintf(stderr, "[guardado] cerrar '%s:'\n", ReadGuestCStr(ctx.r3.u32, 32).c_str());
    ctx.r3.u64 = FinishContentOp(ctx.r4.u32, ERROR_SUCCESS_);
}
// Partidas existentes de un tipo de contenido (carpetas en contenido/<tipo>/)
struct ContentItem { std::string file; std::vector<uint16_t> name; };
static std::vector<ContentItem> ListContent(uint32_t type)
{
    std::vector<ContentItem> out;
    char tb[16]; std::snprintf(tb, sizeof tb, "%08X", type);
    std::string dir = HostDataDir() + "/contenido/" + tb;
    if (DIR* d = opendir(dir.c_str()))
    {
        while (dirent* e = readdir(d))
        {
            if (e->d_name[0] == '.') continue;
            ContentItem it; it.file = e->d_name;
            if (FILE* f = std::fopen((dir + "/.nombres/" + it.file).c_str(), "rb")) { uint16_t c; while (std::fread(&c, 2, 1, f) == 1 && c) it.name.push_back(c); std::fclose(f); }
            if (it.name.empty())
            {   // 23BG: sin nombre guardado. El menu de guardar del juego busca la PENULTIMA coma del nombre y lee lo que va detras
                // (sin coma, leia la direccion 2 y se cerraba): se inventa uno con coma.
                std::string nm = it.file + ", Nivel 1, 0:00";   // formato del juego: "Nombre, Nivel N, h:mm" (2 comas, espacio en el campo del medio, ':' al final)
                for (char c : nm) it.name.push_back(__builtin_bswap16((uint16_t)(uint8_t)c));   // (nombre en big-endian)
            }
            out.push_back(it);
        }
        closedir(d);
    }
    return out;
}
struct ContentEnum { uint32_t type, device, pos = 0; std::vector<ContentItem> items; };
static std::mutex g_enumMu; static std::map<uint32_t, ContentEnum> g_enums; static uint32_t g_enumNext = 0xE1000000;
// XamContentCreateEnumerator(user r3, device r4, type r5, flags r6, cItem r7, DWORD* pcbBuffer r8, HANDLE* phEnum r9)
GUEST_IMPORT(XamContentCreateEnumerator)
{
    TRACE_IMPORT("XamContentCreateEnumerator");
    uint32_t device = ctx.r4.u32, type = ctx.r5.u32, cItem = ctx.r7.u32 ? ctx.r7.u32 : 1;
    if (device && device != 1) { ctx.r3.u64 = ERROR_DEVICE_NOT_CONNECTED; return; }
    ContentEnum en; en.type = type; en.device = 1; en.items = ListContent(type);
    uint32_t h;
    { std::lock_guard<std::mutex> lk(g_enumMu); h = g_enumNext++; g_enums[h] = en; }
    if (ctx.r8.u32) GStore32(ctx.r8.u32, cItem * 0x134);   // sizeof(XCONTENT_DATA) = 308
    if (ctx.r9.u32) GStore32(ctx.r9.u32, h);
    std::fprintf(stderr, "[guardado] enumerador de contenido tipo %08X: %zu partidas\n", type, en.items.size());
    ctx.r3.u64 = ERROR_SUCCESS_;
}
// XamEnumerate(hEnum r3, flags r4, buffer r5, cbBuffer r6, DWORD* pcItemsReturned r7, XOVERLAPPED* r8)
GUEST_IMPORT(XamEnumerate)
{
    TRACE_IMPORT("XamEnumerate");
    uint32_t h = ctx.r3.u32, buf = ctx.r5.u32, cb = ctx.r6.u32, pcnt = ctx.r7.u32, ov = ctx.r8.u32;
    uint32_t n = 0;
    {
        std::lock_guard<std::mutex> lk(g_enumMu);
        auto it = g_enums.find(h);
        if (it != g_enums.end())
        {
            ContentEnum& en = it->second;
            while (en.pos < en.items.size() && (n + 1) * 0x134 <= cb)
            {
                const ContentItem& ci = en.items[en.pos++];
                uint32_t d = buf + n * 0x134;
                for (uint32_t k = 0; k < 0x134; k += 4) GStore32(d + k, 0);
                GStore32(d, en.device); GStore32(d + 4, en.type);
                for (size_t k = 0; k < ci.name.size() && k < 127; k++) *(uint16_t*)(g_base + d + 8 + 2 * k) = ci.name[k];   // ya en big-endian
                for (size_t k = 0; k < ci.file.size() && k < 41; k++) GStore8(d + 8 + 256 + (uint32_t)k, (uint8_t)ci.file[k]);
                n++;
            }
        }
    }
    if (pcnt) GStore32(pcnt, n);
    uint32_t res = n ? ERROR_SUCCESS_ : ERROR_NO_MORE_FILES_;
    ctx.r3.u64 = FinishContentOp(ov, res, n);
}
// XamContentDelete(user r3, XCONTENT_DATA* r4, XOVERLAPPED* r5)
GUEST_IMPORT(XamContentDelete)
{
    TRACE_IMPORT("XamContentDelete");
    uint32_t data = ctx.r4.u32, type = GLoad32(data + 4);
    std::string file = ReadGuestCStr(data + 8 + 256, 42);
    for (auto& c : file) if (c == '/' || c == '\\' || c == ':') c = '_';
    char tb[16]; std::snprintf(tb, sizeof tb, "%08X", type);
    std::string host = HostDataDir() + "/contenido/" + tb + "/" + file;
    uint32_t res = ERROR_PATH_NOT_FOUND_;
    if (!file.empty())
        if (DIR* d = opendir(host.c_str()))
        {
            while (dirent* e = readdir(d)) if (e->d_name[0] != '.') ::unlink((host + "/" + e->d_name).c_str());
            ::unlink((HostDataDir() + "/contenido/" + tb + "/.nombres/" + file).c_str());
            closedir(d);
            res = ::rmdir(host.c_str()) == 0 ? ERROR_SUCCESS_ : ERROR_PATH_NOT_FOUND_;
        }
    std::fprintf(stderr, "[guardado] borrar '%s' -> %s\n", host.c_str(), res == ERROR_SUCCESS_ ? "borrada" : "no encontrada");
    ctx.r3.u64 = FinishContentOp(ctx.r5.u32, res);
}

// ---- Tareas del sistema y mensajes ------------------------------------------------------------------
// PENDIENTE: XamTaskSchedule debería ejecutar la función en un hilo. Se registra para ver si se usa.
GUEST_IMPORT(XamTaskSchedule)     { TRACE_IMPORT("XamTaskSchedule"); ctx.r3.u64 = ERROR_CANCELLED_; }
GUEST_IMPORT(XamTaskShouldExit)   { ctx.r3.u64 = 0; }
GUEST_IMPORT(XamTaskCloseHandle)  { ctx.r3.u64 = 0; }
GUEST_IMPORT(XMsgStartIORequest) { TRACE_IMPORT("XMsgStartIORequest"); uint32_t ov = ctx.r5.u32; if (ov && GuestIsCommitted(ov)) { CompleteOverlapped(ov, ERROR_SUCCESS_, 0); ctx.r3.u64 = 997; } else ctx.r3.u64 = ERROR_SUCCESS_; }   // 23BH: (app, msg, XOVERLAPPED* r5, buf, size)
GUEST_IMPORT(XMsgStartIORequestEx) { TRACE_IMPORT("XMsgStartIORequestEx"); uint32_t ov = ctx.r5.u32; if (ov && GuestIsCommitted(ov)) { CompleteOverlapped(ov, ERROR_SUCCESS_, 0); ctx.r3.u64 = 997; } else ctx.r3.u64 = ERROR_SUCCESS_; }   // 23BH: (app, msg, XOVERLAPPED* r5, buf, size)

// ---- Lanzador -----------------------------------------------------------------------------------
GUEST_IMPORT(XamLoaderGetLaunchDataSize) { if (ctx.r3.u32) GStore32(ctx.r3.u32, 0); ctx.r3.u64 = ERROR_NOT_FOUND_; }
GUEST_IMPORT(XamLoaderGetLaunchData)     { ctx.r3.u64 = ERROR_NOT_FOUND_; }
GUEST_IMPORT(XamLoaderSetLaunchData)     { TRACE_IMPORT("XamLoaderSetLaunchData"); ctx.r3.u64 = ERROR_SUCCESS_; }
#ifdef __SWITCH__
[[noreturn]] void SwitchExitNow(const char*);   // switch_platform.cpp (29HW)
#endif
GUEST_IMPORT(XamLoaderLaunchTitle)
{
    std::fprintf(stderr, "\n[XamLoaderLaunchTitle] el juego pide lanzar otro título\n");
#ifdef __SWITCH__
    SwitchExitNow("XamLoaderLaunchTitle (salir desde el menu del juego)");   // 29HX: sin volver al cargador con hilos vivos
#else
    std::fflush(stderr); std::fflush(stdout); _exit(0);
#endif
}

// ---- Dispositivos de almacenamiento (Stfs) y varios -------------------------------------------------
GUEST_IMPORT(StfsCreateDevice)              { TRACE_IMPORT("StfsCreateDevice"); ctx.r3.u64 = STATUS_SUCCESS; }
GUEST_IMPORT(StfsControlDevice)             { TRACE_IMPORT("StfsControlDevice"); ctx.r3.u64 = STATUS_SUCCESS; }
GUEST_IMPORT(FscSetCacheElementCount)       { ctx.r3.u64 = STATUS_SUCCESS; }
GUEST_IMPORT(IoDismountVolumeByFileHandle)  { ctx.r3.u64 = STATUS_SUCCESS; }
GUEST_IMPORT(KiApcNormalRoutineNop)         { }

// ---- Red (sin conexión) -------------------------------------------------------------------------------
// Todas las operaciones de sockets fallan de forma controlada: el juego no usa red en un solo jugador.
GUEST_IMPORT(NetDll_WSAStartup)   { ctx.r3.u64 = 0; }
GUEST_IMPORT(NetDll_XNetStartup)  { ctx.r3.u64 = 0; }
GUEST_IMPORT(NetDll_socket)       { ctx.r3.u64 = 0xFFFFFFFF; }
GUEST_IMPORT(NetDll_closesocket)  { ctx.r3.u64 = 0; }
GUEST_IMPORT(NetDll_setsockopt)   { ctx.r3.u64 = 0; }
GUEST_IMPORT(NetDll_bind)         { ctx.r3.u64 = 0xFFFFFFFF; }
GUEST_IMPORT(NetDll_connect)      { ctx.r3.u64 = 0xFFFFFFFF; }
GUEST_IMPORT(NetDll_listen)       { ctx.r3.u64 = 0xFFFFFFFF; }
GUEST_IMPORT(NetDll_accept)       { ctx.r3.u64 = 0xFFFFFFFF; }
GUEST_IMPORT(NetDll_select)       { ctx.r3.u64 = 0; }
GUEST_IMPORT(NetDll_recv)         { ctx.r3.u64 = 0xFFFFFFFF; }
GUEST_IMPORT(NetDll_send)         { ctx.r3.u64 = 0xFFFFFFFF; }
GUEST_IMPORT(NetDll___WSAFDIsSet) { ctx.r3.u64 = 0; }
GUEST_IMPORT(NetDll_inet_addr)    { ctx.r3.u64 = 0xFFFFFFFF; }  // INADDR_NONE
