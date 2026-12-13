// 1.0.9: aviso de version nueva y pantalla "Actualizar" de la ventana de configuracion (nucleo en update_core.cpp, dibujo en
// config_menu.cpp). Se usa antes de los constructores globales: solo datos simples aqui.
//  - Aviso: un hilo pide https://raw.githubusercontent.com/.../latest.txt (TLS del sistema, comprobando el certificado) y apunta la
//    version. Solo lectura; si algo falla, no pasa nada. Se quita en la ventana ("Avisar de versiones nuevas").
//  - Actualizar: la consola escucha en kUpdPort solo con esa pantalla abierta y recibe el .nro de un PC que conozca su codigo.
#ifdef __SWITCH__
#include "switch_update.h"
#include "config_menu.h"
#include "update_core.h"
#include "version.h"
#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <malloc.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
extern "C" { extern int __system_argc; extern char** __system_argv; }

namespace
{
Mutex g_netMx; int g_netN;                // red compartida (aviso, pantalla de actualizar, registro por red)
Thread g_thChk, g_thSrv;
std::atomic<int> g_chk{0};                // 0 sin empezar, 1 en marcha, 2 hay version nueva, 3 al dia, 4 no se ha podido mirar
UpdInfo g_info; char g_chkMsg[160];
UpdStatus g_st; std::atomic<bool> g_stop{false}; int g_lfd = -1; char g_code[12], g_dest[256], g_ip[24];
constexpr const char* kCode = "sdmc:/oblivion/codigo_actualizar.txt";
constexpr const char* kHost = "raw.githubusercontent.com";
constexpr const char* kFile = "/jorgespfear/NoXblivion/main/latest.txt";

bool Connected(char ip[24])
{
    if (ip) ip[0] = 0;
    if (R_FAILED(nifmInitialize(NifmServiceType_User))) return false;
    NifmInternetConnectionStatus s = NifmInternetConnectionStatus_ConnectingUnknown1; u32 a = 0;
    const bool up = R_SUCCEEDED(nifmGetInternetConnectionStatus(nullptr, nullptr, &s)) && s == NifmInternetConnectionStatus_Connected;
    if (R_SUCCEEDED(nifmGetCurrentIpAddress(&a)) && a && ip) std::snprintf(ip, 24, "%u.%u.%u.%u", a & 255, (a >> 8) & 255, (a >> 16) & 255, a >> 24);
    nifmExit();
    return ip ? ip[0] != 0 : up;          // para actualizar basta la red local
}
int g_err;                                // errno del ultimo intento de conexion (registro)
int Dial(const char* host)
{
    addrinfo h, *r = nullptr; std::memset(&h, 0, sizeof h); h.ai_family = AF_INET; h.ai_socktype = SOCK_STREAM;
    if (const int g = getaddrinfo(host, "443", &h, &r); g || !r) { g_err = 1000 + g; return -1; }
    const int s = socket(AF_INET, SOCK_STREAM, 0); bool ok = false;
    if (s >= 0)
    {
        const int fl = fcntl(s, F_GETFL, 0); fcntl(s, F_SETFL, fl | O_NONBLOCK);
        ok = connect(s, r->ai_addr, r->ai_addrlen) == 0; if (!ok) g_err = errno;
        if (!ok && errno == EINPROGRESS)
        {
            pollfd p = {s, POLLOUT, 0}; int e = 1; socklen_t l = sizeof e;
            // segunda via (EISCONN): no todos los sistemas/emuladores contestan bien a SO_ERROR
            if (poll(&p, 1, 5000) > 0) ok = (getsockopt(s, SOL_SOCKET, SO_ERROR, &e, &l) == 0 && e == 0) || connect(s, r->ai_addr, r->ai_addrlen) == 0 || errno == EISCONN;
            if (!ok) g_err = errno ? errno : e;
        }
        fcntl(s, F_SETFL, fl);
        timeval tv = {8, 0}; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    }
    freeaddrinfo(r);
    if (!ok && s >= 0) close(s);
    return ok ? s : -1;
}
// Pide el fichero y deja cabeceras + cuerpo en buf. nullptr = bien; si no, en que paso fallo (rc = resultado del sistema)
const char* Get(char* buf, u32 cap, Result& rc)
{
    const int s = Dial(kHost); if (s < 0) return "conexion";
    const char* e = nullptr; SslContext cx; SslConnection cn; int back = -1; bool given = false; u32 n = 0;
    if (R_FAILED(rc = sslInitialize(1))) { close(s); return "ssl"; }
    if (R_FAILED(rc = sslCreateContext(&cx, SslVersion_TlsV12))) { sslExit(); close(s); return "contexto"; }
    if (R_FAILED(rc = sslContextCreateConnection(&cx, &cn))) { sslContextClose(&cx); sslExit(); close(s); return "conexion ssl"; }
    // (con la funcion de libnx para sockets: el numero de socket del sistema no es el de newlib; con sslConnectionSetSocketDescriptor
    //  directo la consola contestaba 2123-0116)
    errno = 0; back = socketSslConnectionSetSocketDescriptor(&cn, s); given = back >= 0 || errno == ENOENT;
    if (!given) { e = "socket"; rc = socketGetLastResult(); g_err = errno; }
    else if (R_FAILED(rc = sslConnectionSetHostName(&cn, kHost, std::strlen(kHost)))) e = "nombre";
    else if (R_FAILED(rc = sslConnectionSetVerifyOption(&cn, SslVerifyOption_PeerCa | SslVerifyOption_HostName))) e = "verificacion";
    else if (R_FAILED(rc = sslConnectionDoHandshake(&cn, nullptr, nullptr, nullptr, 0))) e = "saludo tls";
    else
    {
        char q[256]; const int ql = std::snprintf(q, sizeof q, "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: NoXblivion\r\nAccept: text/plain\r\nConnection: close\r\n\r\n", kFile, kHost); u32 w = 0;
        if (R_FAILED(rc = sslConnectionWrite(&cn, q, (u32)ql, &w)) || w != (u32)ql) e = "peticion";
        while (!e && n < cap - 1) { u32 k = 0; if (R_FAILED(rc = sslConnectionRead(&cn, buf + n, cap - 1 - n, &k)) || !k) break; n += k; }
        if (!n && !e) e = "respuesta";
    }
    buf[n] = 0;
    sslConnectionClose(&cn); if (back >= 0) close(back); else if (!given) close(s);
    sslContextClose(&cx); sslExit();
    return e;
}
void CheckThread(void*)
{
    static char buf[4096]; Result rc = 0; const char* e = nullptr; const u64 t0 = armGetSystemTick();
    if (!Connected(nullptr)) e = "sin internet";
    else if (!NetOpen()) e = "red";
    else { e = Get(buf, sizeof buf, rc); NetClose(); }
    if (!e && (std::strncmp(buf, "HTTP/1.1 200", 12) || !UpdParse(buf, g_info))) e = "contenido";
    const bool nw = !e && UpdNewer(g_info.ver, NOX_VERSION);
    if (e) std::snprintf(g_chkMsg, sizeof g_chkMsg, "[actualizar] no se ha podido mirar si hay version nueva: %s (rc %X, red %d, respuesta %.12s)\n", e, rc, g_err, std::strncmp(buf, "HTTP/", 5) ? "-" : buf);
    else std::snprintf(g_chkMsg, sizeof g_chkMsg, "[actualizar] publicada %s, esta es la %s (%.1f s)\n", g_info.ver, NOX_VERSION, armTicksToNs(armGetSystemTick() - t0) / 1e9);
    g_chk = e ? 4 : nw ? 2 : 3;
}
void ServeThread(void*) { UpdServe(g_lfd, g_code, g_dest, NOX_VERSION, randomGet, g_st, g_stop); }
void LoadCode()
{
    if (FILE* f = fopen(kCode, "r")) { if (!fgets(g_code, sizeof g_code, f)) g_code[0] = 0; fclose(f); g_code[strcspn(g_code, "\r\n ")] = 0; }
    if (UpdCodeOk(g_code)) return;
    u8 r[8]; randomGet(r, sizeof r); UpdMakeCode(r, g_code);
    if (FILE* f = fopen(kCode, "w")) { fprintf(f, "%s\n", g_code); fclose(f); }
}
}  // namespace

bool NetOpen()
{
    mutexLock(&g_netMx);
    const bool ok = g_netN || R_SUCCEEDED(socketInitializeDefault()); if (ok) g_netN++;
    mutexUnlock(&g_netMx); return ok;
}
void NetClose() { mutexLock(&g_netMx); if (g_netN && --g_netN == 0) socketExit(); mutexUnlock(&g_netMx); }

void UpdCheckStart()
{
    if (g_chk.load()) return;
    g_chk = 1;
    if (R_FAILED(threadCreate(&g_thChk, CheckThread, nullptr, nullptr, 0x20000, 0x30, -2)) || R_FAILED(threadStart(&g_thChk))) g_chk = 4;
}
const UpdInfo* UpdCheckNew() { return g_chk.load() == 2 ? &g_info : nullptr; }
const char* UpdCheckMsg() { return g_chk.load() >= 2 ? g_chkMsg : ""; }

// Pantalla "Actualizar": hasta que el jugador vuelve. true = version nueva puesta (hay que cerrar).
bool UpdScreen(Framebuffer* fb, PadState* pad, char* msg, int cap)
{
    const char* me = __system_argc > 0 && __system_argv && __system_argv[0] ? __system_argv[0] : ""; const size_t n = std::strlen(me);
    const bool sd = !std::strncmp(me, "sdmc:/", 6) && n > 10 && n < 200 && !strcasecmp(me + n - 4, ".nro") && access(me, F_OK) == 0;
    std::snprintf(g_dest, sizeof g_dest, "%s", sd ? me : "sdmc:/switch/oblivion.nro");
    LoadCode();
    g_st.pct = -1; g_st.ver[0] = 0; g_st.state = UP_ESPERA; g_stop = false; g_lfd = -1; bool run = false;
    const bool lan = Connected(g_ip); const bool net = lan && NetOpen();
    if (net) g_lfd = UpdListen(kUpdPort);
    if (g_lfd >= 0) run = R_SUCCEEDED(threadCreate(&g_thSrv, ServeThread, nullptr, nullptr, 0x20000, 0x2D, -2)) && R_SUCCEEDED(threadStart(&g_thSrv));
    if (!run) g_st.state = UP_SINRED;
    appletSetMediaPlaybackState(true);    // que no se apague la pantalla mientras el PC prepara la version
    u64 prev = ~0ull; bool out = false, touched = true; int fr = 0;
    while (!out && appletMainLoop())
    {
        padUpdate(pad); const u64 k = padGetButtons(pad), dn = k & ~prev; prev = k;
        const int st = g_st.state.load();
        // en pleno guardado en la tarjeta no se sale por un toque suelto: hay que pulsar B
        if (dn & HidNpadButton_B) out = true;
        if (st == UP_LISTO && (dn & (HidNpadButton_A | HidNpadButton_Plus))) out = true;
        HidTouchScreenState ts = {};
        if (hidGetTouchScreenStates(&ts, 1)) { if (ts.count && !touched && st != UP_RECIBE && ts.touches[0].x >= 920 && ts.touches[0].y >= 650) out = true; touched = ts.count > 0; }
        bool foto = false;
        if (++fr % 12 == 0) { char o[32]; CfgOrder(o, sizeof o); out |= !strcmp(o, "b"); foto = !strcmp(o, "foto"); }
        u32 sr = 0; u32* px = (u32*)framebufferBegin(fb, &sr);
        CfgSetNew(UpdCheckNew());
        CfgDrawUpdate(px, sr / 4, run ? g_ip : "", g_code, st, g_st.pct.load(), g_st.ver);
        if (foto) CfgPhoto(px, sr / 4);
        framebufferEnd(fb);
    }
    appletSetMediaPlaybackState(false);
    g_stop = true;
    if (run) { threadWaitForExit(&g_thSrv); threadClose(&g_thSrv); }
    if (g_lfd >= 0) close(g_lfd);
    if (net) NetClose();
    const bool ok = g_st.state.load() == UP_LISTO;
    std::snprintf(msg, cap, "[actualizar] pantalla cerrada: estado %d, %s %s\n", g_st.state.load(), ok ? "puesta la version" : "sin cambios", ok ? g_st.ver : "");
    return ok;
}
#endif
