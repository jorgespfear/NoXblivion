// Ventana de depuración (solo PC): muestra el fotograma que el juego entrega con VdSwap.
// SDL2 se carga en tiempo de ejecución con dlopen (no hace falta instalar cabeceras ni enlazar):
// si no está instalado o no hay pantalla (WSLg), el juego sigue sin ventana.
//   sudo apt install -y libsdl2-2.0-0
// Para la Switch esto se sustituye por la presentación nativa (NVN/Vulkan + vi).
#ifndef __SWITCH__   // en la Switch: display_switch.cpp
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <pthread.h>
#include <thread>
#include <vector>

// Estado del mando (lo escribe el teclado de la ventana de depuración, lo lee XamInputGetState).
std::atomic<uint32_t> g_padButtons{0};
std::atomic<int> g_padAxis[4] = {};          // LX, LY, RX, RY (-32767..32767)
std::atomic<int> g_padTrig[2] = {};          // LT, RT (0..255)
std::atomic<uint32_t> g_padPacket{0};

#include <mutex>
std::mutex g_xTurno;   // 30BK (PC): turno para conectarse a la pantalla (ventana SDL y EGL)
namespace
{
std::mutex g_mu;
std::vector<uint32_t> g_pixels;      // ARGB8888
uint32_t g_w = 0, g_h = 0;
std::atomic<uint32_t> g_frames{0};
std::atomic<bool> g_started{false};
}  // namespace
std::atomic<int> g_fotoN{0};   // fotos pedidas en total (kernel_xam.cpp)
std::atomic<int> g_dumpRequest{0};   // fotos pedidas por OBLIVION_PADFILE
// 23AX: presentacion directa: el hilo de la GPU dibuja en la ventana con su propio contexto EGL
namespace { std::atomic<unsigned long> g_xwin{0}; std::atomic<int> g_direct{0}; }
extern "C" unsigned long DisplayXWindow() { return g_xwin.load(); }
extern "C" int DisplayDirectState() { return g_direct.load(); }
extern "C" void DisplaySetDirect(int st) { g_direct = st; }
void DisplayCountFrame() { g_frames++; }
// 23AZ: curva de gamma que el juego carga en la pantalla (identidad hasta que la cargue). OBLIVION_GAMMA=0 la ignora.
namespace { uint8_t g_lut[3][256]; std::atomic<bool> g_lutOn{false}; struct LutInit { LutInit() { for (int c = 0; c < 3; c++) for (int i = 0; i < 256; i++) g_lut[c][i] = (uint8_t)i; } } g_lutInit; }
void DisplaySetGamma(uint32_t idx, uint32_t r10, uint32_t g10, uint32_t b10)
{
    static const bool off = [] { const char* e = std::getenv("OBLIVION_GAMMA"); return e && std::atoi(e) == 0; }();
    if (off || idx > 255) return;
    auto to8 = [](uint32_t v) { return (uint8_t)((v * 255 + 511) / 1023); };
    g_lut[0][idx] = to8(r10); g_lut[1][idx] = to8(g10); g_lut[2][idx] = to8(b10);
    g_lutOn = true;
}
static inline uint32_t ApplyLut(uint32_t q)   // ARGB
{
    return (q & 0xFF000000u) | ((uint32_t)g_lut[0][(q >> 16) & 255] << 16) | ((uint32_t)g_lut[1][(q >> 8) & 255] << 8) | g_lut[2][q & 255];
}
namespace
{

bool g_keyLook = false, g_mouseLook = false; std::chrono::steady_clock::time_point g_mouseLast;
void* DisplayThread(void*)
{
    void* lib = dlopen("libSDL2-2.0.so.0", RTLD_NOW);
    if (!lib) lib = dlopen("libSDL2.so", RTLD_NOW);
    if (!lib) { std::fprintf(stderr, "[display] SDL2 no instalado: sin ventana (sudo apt install -y libsdl2-2.0-0)\n"); return nullptr; }
#define SYM(ret, name, args) auto name = reinterpret_cast<ret(*) args>(dlsym(lib, #name)); if (!name) { std::fprintf(stderr, "[display] falta %s\n", #name); return nullptr; }
    SYM(int, SDL_Init, (uint32_t))
    SYM(const char*, SDL_GetError, ())
    SYM(void*, SDL_CreateWindow, (const char*, int, int, int, int, uint32_t))
    SYM(void*, SDL_CreateRenderer, (void*, int, uint32_t))
    SYM(void*, SDL_CreateTexture, (void*, uint32_t, int, int, int))
    SYM(int, SDL_UpdateTexture, (void*, const void*, const void*, int))
    SYM(int, SDL_RenderClear, (void*))
    SYM(int, SDL_RenderCopy, (void*, void*, const void*, const void*))
    SYM(void, SDL_RenderPresent, (void*))
    SYM(int, SDL_PollEvent, (void*))
    SYM(void, SDL_SetWindowTitle, (void*, const char*))
    SYM(int, SDL_GetWindowWMInfo, (void*, void*))
    SYM(void, SDL_GetVersion, (void*))
#undef SYM
    g_xTurno.lock();   // 30BK: libXau (XauFileName) no admite dos conexiones a la pantalla a la vez
    if (SDL_Init(0x20) != 0) { std::fprintf(stderr, "[display] SDL_Init fallo: %s\n", SDL_GetError()); g_xTurno.unlock(); return nullptr; }
    void* win = SDL_CreateWindow("Oblivion (port) - depuracion", 0x1FFF0000, 0x1FFF0000, 1280, 720, 4);
    if (!win) { std::fprintf(stderr, "[display] no se pudo crear la ventana: %s\n", SDL_GetError()); g_xTurno.unlock(); return nullptr; }
    {   // 23AX: identificador X11 de la ventana para que el hilo de la GPU presente directamente (solo con OBLIVION_DIRECT=1: en WSLg no gana nada, ver README 23AX)
        const char* de = std::getenv("OBLIVION_DIRECT");
        bool want = (de && std::atoi(de) == 1) && std::getenv("OBLIVION_RENDER") && !std::strcmp(std::getenv("OBLIVION_RENDER"), "gl");
        alignas(8) uint8_t wm[256] = {};
        SDL_GetVersion(wm);   // SDL_SysWMinfo: version (3 bytes), subsystem (int en +4), union en +8 (x11: Display* +8, Window +16)
        if (want && SDL_GetWindowWMInfo(win, wm) && *reinterpret_cast<int*>(wm + 4) == 2 /*SDL_SYSWM_X11*/)
        {
            g_xwin = *reinterpret_cast<unsigned long*>(wm + 16);
            std::fprintf(stderr, "[display] ventana X11 0x%lx: presentacion directa desde la GPU\n", g_xwin.load());
        }
        else
        {
            g_direct = -1;
            if (want) std::fprintf(stderr, "[display] sin ventana X11 (subsistema %d): copia por la CPU\n", *reinterpret_cast<int*>(wm + 4));
        }
    }
    void* rd = nullptr; void* tex = nullptr;
    auto makeRenderer = [&]() -> bool {
        rd = SDL_CreateRenderer(win, -1, 0);
        if (!rd) { std::fprintf(stderr, "[display] no se pudo crear el render: %s\n", SDL_GetError()); return false; }
        tex = SDL_CreateTexture(rd, 0x16362004 /*ARGB8888*/, 1 /*streaming*/, 1280, 720);
        if (!tex) { std::fprintf(stderr, "[display] no se pudo crear la textura: %s\n", SDL_GetError()); return false; }
        return true; };
    const bool rdOk = g_direct.load() >= 0 || makeRenderer(); g_xTurno.unlock();
    if (!rdOk) return nullptr;
    std::fprintf(stderr, "[display] ventana abierta\n");

    alignas(16) uint8_t ev[128];
    std::vector<uint32_t> img(1280 * 720, 0xFF000000u);
    auto t0 = std::chrono::steady_clock::now(); uint32_t lastN = 0;
    for (;;)
    {
        {   // 23AX: el raton mueve el stick derecho mientras se mueve; se suelta a los 60 ms sin movimiento
            auto nowm = std::chrono::steady_clock::now();
            if (g_mouseLook && !g_keyLook && nowm - g_mouseLast > std::chrono::milliseconds(60)) { g_padAxis[2] = 0; g_padAxis[3] = 0; g_mouseLook = false; g_padPacket++; }
        }
        while (SDL_PollEvent(ev))
        {
            uint32_t type = *reinterpret_cast<uint32_t*>(ev);
            if (type == 0x400 && !g_keyLook)   // SDL_MOUSEMOTION: xrel en +28, yrel en +32
            {
                int xr = *reinterpret_cast<int32_t*>(ev + 28), yr = *reinterpret_cast<int32_t*>(ev + 32);
                auto cl = [](int v) { return v > 32767 ? 32767 : (v < -32767 ? -32767 : v); };
                g_padAxis[2] = cl(xr * 2500); g_padAxis[3] = cl(-yr * 2500);
                g_mouseLook = true; g_mouseLast = std::chrono::steady_clock::now(); g_padPacket++;
                continue;
            }
            if (type == 0x100) { std::fprintf(stderr, "[display] ventana cerrada: saliendo\n"); std::_Exit(0); }
            if (type == 0x300 || type == 0x301)
            {
                bool down = type == 0x300;
                int sc = *reinterpret_cast<int32_t*>(ev + 16);
                static bool held[512];
                if (sc < 0 || sc >= 512 || held[sc] == down) continue;   // ignora el autorrepetido
                held[sc] = down;
                // XINPUT_GAMEPAD_*: arriba 1, abajo 2, izq 4, der 8, start 0x10, back 0x20, LB 0x100, RB 0x200, A 0x1000, B 0x2000, X 0x4000, Y 0x8000
                uint32_t bit = 0;
                switch (sc)
                {
                    case 82: bit = 0x0001; break; case 81: bit = 0x0002; break; case 80: bit = 0x0004; break; case 79: bit = 0x0008; break;  // flechas
                    case 40: bit = 0x0010; break;             // Intro = Start
                    case 43: case 41: bit = 0x0020; break;    // Tab / Esc = Back
                    case 20: bit = 0x0100; break;             // Q = LB
                    case 8: bit = 0x0200; break;              // E = RB
                    case 44: case 13: bit = 0x1000; break;    // Espacio / J = A
                    case 14: bit = 0x2000; break;             // K = B
                    case 15: bit = 0x4000; break;             // L = X
                    case 12: bit = 0x8000; break;             // I = Y
                    default: break;
                }
                if (bit) { if (down) g_padButtons |= bit; else g_padButtons &= ~bit; }
                {   // 23BN: registro de teclas del juego (solo esta ventana): "[teclas] t=12.34 pulsa a". OBLIVION_INPUTLOG=0 lo quita.
                    static const bool on = [] { const char* e = std::getenv("OBLIVION_INPUTLOG"); return !(e && std::atoi(e) == 0); }();
                    static const auto t0 = std::chrono::steady_clock::now();
                    static bool prevHeld[512] = {};
                    if (on && sc >= 0 && sc < 512 && prevHeld[sc] != down)
                    {
                        prevHeld[sc] = down;
                        const char* nm = nullptr;
                        switch (bit) { case 0x0001: nm = "arriba"; break; case 0x0002: nm = "abajo"; break; case 0x0004: nm = "izq"; break; case 0x0008: nm = "der"; break;
                                       case 0x0010: nm = "start"; break; case 0x0020: nm = "back"; break; case 0x0100: nm = "lb"; break; case 0x0200: nm = "rb"; break;
                                       case 0x1000: nm = "a"; break; case 0x2000: nm = "b"; break; case 0x4000: nm = "x"; break; case 0x8000: nm = "y"; break; }
                        if (!nm) switch (sc) { case 26: nm = "stick_arriba"; break; case 22: nm = "stick_abajo"; break; case 4: nm = "stick_izq"; break; case 7: nm = "stick_der"; break;
                                               case 11: nm = "mirar_der"; break; case 9: nm = "mirar_izq"; break; case 23: nm = "mirar_arriba"; break; case 10: nm = "mirar_abajo"; break; }
                        double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                        if (nm) std::fprintf(stderr, "[teclas] t=%.2f %s %s\n", t, down ? "pulsa" : "suelta", nm);
                        else std::fprintf(stderr, "[teclas] t=%.2f %s tecla %d\n", t, down ? "pulsa" : "suelta", sc);
                    }
                }
                auto axis = [&](int i, int plus, int minus) { g_padAxis[i] = (held[plus] ? 32767 : 0) - (held[minus] ? 32767 : 0); };
                axis(0, 7, 4);    // D / A -> stick izquierdo X
                axis(1, 26, 22);  // W / S -> stick izquierdo Y (arriba = positivo)
                axis(2, 11, 9);   // H / F -> stick derecho X (girar la vista)
                axis(3, 23, 10);  // T / G -> stick derecho Y (mirar arriba / abajo)
                g_keyLook = held[11] || held[9] || held[23] || held[10];
                g_padTrig[0] = held[29] ? 255 : 0;   // Z = LT
                g_padTrig[1] = held[27] ? 255 : 0;   // X = RT
                g_padPacket++;
            }
        }
        if (g_direct.load() >= 0)
        {   // presenta el hilo de la GPU (o aun no ha decidido): aqui solo eventos y titulo
            auto now = std::chrono::steady_clock::now();
            if (now - t0 >= std::chrono::seconds(1))
            {
                uint32_t n = g_frames.load(); char t[96];
                std::snprintf(t, sizeof t, "Oblivion (port) - %u fps del juego, %u fotogramas", n - lastN, n);
                SDL_SetWindowTitle(win, t); lastN = n; t0 = now;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
            continue;
        }
        if (!rd && !makeRenderer()) return nullptr;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_w && g_h)
                for (uint32_t y = 0; y < 720; y++)
                    for (uint32_t x = 0; x < 1280; x++)
                        img[y * 1280 + x] = (x < g_w && y < g_h) ? (g_lutOn ? ApplyLut(g_pixels[y * g_w + x]) : g_pixels[y * g_w + x]) | 0xFF000000u : 0xFF000000u;
        }
        SDL_UpdateTexture(tex, nullptr, img.data(), 1280 * 4);
        SDL_RenderClear(rd);
        {   // 23AY: solo la parte con imagen (el juego dibuja 1024x600), escalada a toda la ventana
            int src[4] = {0, 0, (int)(g_w ? std::min<uint32_t>(g_w, 1280) : 1280), (int)(g_h ? std::min<uint32_t>(g_h, 720) : 720)};
            SDL_RenderCopy(rd, tex, src, nullptr);
        }
        SDL_RenderPresent(rd);
        auto now = std::chrono::steady_clock::now();
        if (now - t0 >= std::chrono::seconds(1))
        {
            uint32_t n = g_frames.load(); char t[96];
            std::snprintf(t, sizeof t, "Oblivion (port) - %u fps del juego, %u fotogramas", n - lastN, n);
            SDL_SetWindowTitle(win, t); lastN = n; t0 = now;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
}
}  // namespace

void DisplayStart()
{
    bool e = false;
    if (std::getenv("OBLIVION_NOWINDOW") || !g_started.compare_exchange_strong(e, true)) return;
    pthread_attr_t a; pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_t th; pthread_create(&th, &a, DisplayThread, nullptr);
}

// Entrega un fotograma ARGB8888 de w*h píxeles (copia).
double GlSceneSeconds();
void DisplaySubmit(const uint32_t* argb, uint32_t w, uint32_t h)
{
    if (!argb || !w || !h || w > 4096 || h > 4096) return;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_w != w || g_h != h) { g_w = w; g_h = h; g_pixels.assign((size_t)w * h, 0); }
    std::memcpy(g_pixels.data(), argb, (size_t)w * h * 4);
    g_frames++;
    if (int r = g_dumpRequest.exchange(0))
    {   // "foto" pedida por OBLIVION_PADFILE
        static int nf = 0; char fn[64]; std::snprintf(fn, sizeof fn, "captura_orden_%d.ppm", ++nf);
        if (FILE* f = std::fopen(fn, "wb"))
        {
            std::fprintf(f, "P6\n%u %u\n255\n", w, h);
            for (size_t i = 0; i < (size_t)w * h; i++) { uint32_t q = g_lutOn ? ApplyLut(argb[i]) : argb[i]; uint8_t px[3] = {(uint8_t)(q >> 16), (uint8_t)(q >> 8), (uint8_t)q}; std::fwrite(px, 1, 3, f); }
            std::fclose(f);
            std::fprintf(stderr, "[orden] foto guardada en %s\n", fn);
        }
        (void)r;
    }
    // 22AM: OBLIVION_DUMPPRESENT=<s>: guarda lo que recibe la ventana a los s, s+10 y s+20 segundos de empezar la escena 3D
    // con "t<s>" los segundos se cuentan desde el primer fotograma (no desde la escena 3D)
    static const char* dumpEnv = std::getenv("OBLIVION_DUMPPRESENT");
    static const bool byTime = dumpEnv && dumpEnv[0] == 't';
    static const long dumpAt = dumpEnv ? std::atol(dumpEnv + (byTime ? 1 : 0)) : -1L;
    static const auto tFirst = std::chrono::steady_clock::now();
    static long nextDump = dumpAt;
    double ts = byTime ? std::chrono::duration<double>(std::chrono::steady_clock::now() - tFirst).count() : GlSceneSeconds();   // segundos desde el primer fotograma con 150 dibujos o mas (-1 si aun no)
    long t = ts < 0 ? -1 : (long)ts;
    static const long dumpStep = [] { const char* e = std::getenv("OBLIVION_DUMPSTEP"); return e ? std::atol(e) : 10L; }();
    static const long dumpCount = [] { const char* e = std::getenv("OBLIVION_DUMPCOUNT"); return e ? std::atol(e) : 3L; }();
    if (dumpAt >= 0 && t >= nextDump && nextDump <= dumpAt + (dumpCount - 1) * dumpStep)
    {
        char fn[64]; std::snprintf(fn, sizeof fn, "captura_present_%ld.ppm", nextDump);
        nextDump += dumpStep;
        if (FILE* f = std::fopen(fn, "wb"))
        {
            std::fprintf(f, "P6\n%u %u\n255\n", w, h);
            for (size_t i = 0; i < (size_t)w * h; i++) { uint32_t q = argb[i]; uint8_t px[3] = {(uint8_t)(q >> 16), (uint8_t)(q >> 8), (uint8_t)q}; std::fwrite(px, 1, 3, f); }
            std::fclose(f);
            std::fprintf(stderr, "[display] fotograma guardado en %s\n", fn);
        }
    }
}
#endif
