// Audio (22AO). El juego trae su propio XAudio (y el audio de Bink): el sistema solo tiene que
//   1) llamar al callback que registra con XAudioRegisterRenderDriverClient una vez por "fotograma de audio"
//      (256 muestras a 48 kHz = 5,33 ms), desde un hilo propio, como hacia el driver de la consola;
//   2) recibir la mezcla en XAudioSubmitRenderDriverFrame: 6 canales x 256 muestras float big-endian, por canales
//      (FL, FR, C, LFE, SL, SR), y mandarla a la tarjeta de sonido (aqui SDL2, cargado con dlopen; se mezcla a estereo).
// Sin el callback el reloj de audio del juego no avanzaba y el reproductor Bink no daba fotogramas (vídeo del menú).
// PENDIENTE: decodificar XMA (XMACreateContext: el chip de la consola), que es lo que usan la música y los efectos.
#include "kobj.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <malloc.h>   // 30GB: malloc_usable_size
#if defined(__ARM_NEON)
#include <arm_neon.h>
#elif defined(__SSE2__)
#include <emmintrin.h>
#endif
#include <mutex>
#include <thread>
#include <pthread.h>
#ifdef __SWITCH__
#include <switch.h>
#endif
#include <vector>

void WatchdogRegister(uint32_t id, PPCContext* ctx);
void InstallAltStack();
void SetHostThreadId(uint32_t id);
extern thread_local PPCContext* g_threadCtx;

void XmaPumpAll();   // definida mas abajo (XMA)
extern std::atomic<int> g_escJuegoParado; extern std::atomic<int64_t> g_escUltReparto;   // 30GA: escalon.cpp
namespace
{
constexpr uint32_t kFrameSamples = 256, kChannels = 6, kRate = 48000;
constexpr uint32_t kAudioThreadId = 0x7100;
std::atomic<uint32_t> g_cbFn{0}, g_cbArg{0};
std::atomic<bool> g_started{false};
std::atomic<uint64_t> g_frames{0}, g_submits{0};
std::atomic<uint32_t> g_peakBits{0}, g_nonSilent{0}, g_underruns{0};
std::atomic<uint32_t> g_lateFrames{0}, g_silenceFill{0};   // 29GA: fotogramas entregados tarde y silencios de relleno   // nivel maximo (bits de float) y fotogramas con sonido desde el ultimo informe

// ---- salida SDL2 (opcional) ----
struct SdlAudio
{
    bool ok = false;
    uint32_t dev = 0;
    int (*QueueAudio)(uint32_t, const void*, uint32_t) = nullptr;
    uint32_t (*GetQueuedAudioSize)(uint32_t) = nullptr;
} g_sdl;

bool OpenSdl()
{
    if (std::getenv("OBLIVION_NOAUDIO")) { std::fprintf(stderr, "[audio] salida desactivada (OBLIVION_NOAUDIO)\n"); return false; }
    void* lib = dlopen("libSDL2-2.0.so.0", RTLD_NOW); if (!lib) lib = dlopen("libSDL2.so", RTLD_NOW);
    if (!lib) { std::fprintf(stderr, "[audio] SDL2 no instalado: sin sonido (sudo apt install -y libsdl2-2.0-0)\n"); return false; }
    auto InitSubSystem = (int (*)(uint32_t))dlsym(lib, "SDL_InitSubSystem");
    auto GetError = (const char* (*)())dlsym(lib, "SDL_GetError");
    auto OpenAudioDevice = (uint32_t (*)(const char*, int, const void*, void*, int))dlsym(lib, "SDL_OpenAudioDevice");
    auto PauseAudioDevice = (void (*)(uint32_t, int))dlsym(lib, "SDL_PauseAudioDevice");
    g_sdl.QueueAudio = (int (*)(uint32_t, const void*, uint32_t))dlsym(lib, "SDL_QueueAudio");
    g_sdl.GetQueuedAudioSize = (uint32_t (*)(uint32_t))dlsym(lib, "SDL_GetQueuedAudioSize");
    if (!InitSubSystem || !OpenAudioDevice || !PauseAudioDevice || !g_sdl.QueueAudio || !g_sdl.GetQueuedAudioSize) { std::fprintf(stderr, "[audio] SDL2 incompleto\n"); return false; }
    if (InitSubSystem(0x10 /*SDL_INIT_AUDIO*/) != 0) { std::fprintf(stderr, "[audio] SDL_InitSubSystem(audio) fallo: %s\n", GetError ? GetError() : "?"); return false; }
    // SDL_AudioSpec: int freq; Uint16 format; Uint8 channels; Uint8 silence; Uint16 samples; Uint16 padding; Uint32 size; callback; userdata
    struct Spec { int freq; uint16_t format; uint8_t channels, silence; uint16_t samples, padding; uint32_t size; void* cb; void* ud; } want{}, have{};
    want.freq = kRate; want.format = 0x8120 /*AUDIO_F32LSB*/; want.channels = 2; want.samples = 512;
#ifdef __SWITCH__
    // 29GB: en la Switch, bloques de 512 muestras (~10,7 ms) al sistema de audio daban chisporroteo con la musica y los efectos
    // (la mezcla es correcta: grabada en el PC sale limpia; el registro no ve cortes en nuestra cola). 1024 (~21 ms) por defecto;
    // OBLIVION_AUDIO_MUESTRAS=<n> lo cambia.
    { const char* e = std::getenv("OBLIVION_AUDIO_MUESTRAS"); want.samples = (uint16_t)(e ? std::max(256, std::min(8192, std::atoi(e))) : 1024); }
#endif
    g_sdl.dev = OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (!g_sdl.dev) { std::fprintf(stderr, "[audio] no se pudo abrir la tarjeta de sonido: %s\n", GetError ? GetError() : "?"); return false; }
    PauseAudioDevice(g_sdl.dev, 0);
    std::fprintf(stderr, "[audio] salida SDL abierta: %d Hz, %u canales, formato %04X, bloque de %u muestras (pedido %u)\n", have.freq, have.channels, have.format, have.samples, want.samples);
    g_sdl.ok = true;
    return true;
}

void AudioThread()
{
    InstallAltStack();
    SetHostThreadId(kAudioThreadId);
    static PPCContext ctx{};
    g_threadCtx = &ctx;
    uint32_t stackSize = 0x40000, stack = GuestVirtualAlloc(stackSize, 0x10000);
    ctx.fpscr.loadFromHost();
    ctx.r1.u64 = stack + stackSize - 0x100;
    ctx.r13.u64 = CreateThreadBlock(kAudioThreadId, stack, stackSize);
    WatchdogRegister(kAudioThreadId, &ctx);
    const bool out = OpenSdl();
    const auto period = std::chrono::nanoseconds(1000000000ull * kFrameSamples / kRate);
    auto next = std::chrono::steady_clock::now();
    const uint32_t frameBytes = kFrameSamples * 2 * 4;   // estereo float
    // 29GA: fotogramas en la cola de la tarjeta (5,3 ms cada uno). En la Switch 8 (~43 ms): con 4 (~21 ms) cualquier pausa de un hilo
    // de 10-20 ms la vaciaba y se oia chisporroteo. OBLIVION_AUDIO_COLA=<n> lo cambia.
#ifdef __SWITCH__
    static const uint32_t kQueue = [] { const char* e = std::getenv("OBLIVION_AUDIO_COLA"); return e ? (uint32_t)std::max(2, std::atoi(e)) : 12u; }();   // 29GB: 12 (~64 ms) con bloques de 1024
#else
    static const uint32_t kQueue = [] { const char* e = std::getenv("OBLIVION_AUDIO_COLA"); return e ? (uint32_t)std::max(2, std::atoi(e)) : 4u; }();
#endif
    // 30GA: con el reparto de nucleos, el sonido (mas prioritario y en el nucleo del juego) mezclaba 4 fotogramas seguidos cada vez que
    // SDL pedia un bloque y congelaba la logica unos 6 ms. Ahora, por encima de kBajo, mezcla de uno en uno y solo mientras el juego esta
    // parado esperando al pintor; con kBajo o menos, ya. OBLIVION_AUDIO_HUECO=0: como antes.
    static const bool kHueco = [] { const char* e = std::getenv("OBLIVION_AUDIO_HUECO"); return !(e && std::atoi(e) == 0); }();
    static const uint32_t kBajo = [] { const char* e = std::getenv("OBLIVION_AUDIO_BAJO"); return e ? (uint32_t)std::max(1, std::atoi(e)) : 6u; }();
    uint32_t enHueco = 0, urgentes = 0, normales = 0, colaMin = ~0u;   // desde el ultimo informe
    for (;;)
    {
        if (out)
        {   // el ritmo lo marca la tarjeta de sonido
            for (;;)
            {
                const uint32_t bytes = g_sdl.GetQueuedAudioSize(g_sdl.dev);
                if (g_frames > 100) colaMin = std::min(colaMin, bytes / frameBytes);
                if (bytes > kQueue * frameBytes) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); continue; }
                const int64_t ult = kHueco ? g_escUltReparto.load(std::memory_order_relaxed) : 0;
                if (!ult || std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count() - ult > 100000000)
                { normales++; break; }   // sin reparto (menus, cargas, un nucleo)
                if (bytes <= kBajo * frameBytes) { urgentes++; break; }
                if (g_escJuegoParado.load(std::memory_order_relaxed)) { enHueco++; break; }
                std::this_thread::sleep_for(std::chrono::microseconds(500));
            }
        }
        else
        {
            next += period;
            auto now = std::chrono::steady_clock::now();
            if (next > now) std::this_thread::sleep_until(next); else if (now - next > std::chrono::milliseconds(100)) next = now;
        }
        if (out && g_sdl.GetQueuedAudioSize(g_sdl.dev) == 0 && g_frames > 100) g_underruns++;   // la tarjeta se quedo sin datos (corte audible)
        uint32_t fn = g_cbFn.load();
        if (!fn) continue;
        uint64_t before = g_submits.load();
        XmaPumpAll();   // 23AQ: reponer la salida XMA antes de que el juego mezcle
        ctx.r3.u64 = g_cbArg.load();
        ctx.lr = 0;
        (PPC_LOOKUP_FUNC(g_base, fn))(ctx, g_base);
        g_frames++;
        if (out && g_submits.load() == before)
        {   // el juego no entrego nada al volver de la llamada. 29GA: a menudo lo entrega un poco despues desde otro hilo (mezcla
            // asincrona): meter silencio siempre intercalaba huecos (chisporroteo). Solo se rellena si la tarjeta esta a punto de vaciarse.
            g_lateFrames++;
            if (g_sdl.GetQueuedAudioSize(g_sdl.dev) < frameBytes)
            {
                static const std::vector<float> zero(kFrameSamples * 2, 0.0f);
                g_sdl.QueueAudio(g_sdl.dev, zero.data(), frameBytes);
                g_silenceFill++;
            }
        }
        uint64_t f = g_frames.load();
        if (f == 1 || f % 1875 == 0)   // ~cada 10 s
        {
            uint32_t pb = g_peakBits.exchange(0); float pk; std::memcpy(&pk, &pb, 4);
            std::fprintf(stderr, "[audio] %llu fotogramas de audio, %llu entregados por el juego; ultimos 10 s: nivel maximo %.3f, %u fotogramas con sonido, %u veces sin datos en la tarjeta, %u entregados tarde, %u silencios de relleno; mezclados en hueco %u, urgentes %u, normales %u, cola minima %u\n",
                         (unsigned long long)f, (unsigned long long)g_submits.load(), pk, g_nonSilent.exchange(0), g_underruns.exchange(0), g_lateFrames.exchange(0), g_silenceFill.exchange(0),
                         enHueco, urgentes, normales, colaMin == ~0u ? 0u : colaMin);
            enHueco = urgentes = normales = 0; colaMin = ~0u;
        }
    }
}
}  // namespace

// NTSTATUS XAudioRegisterRenderDriverClient(XAUDIO_DRIVER_CALLBACK* cb {fn, arg}, uint32_t* driverHandle)
GUEST_IMPORT(XAudioRegisterRenderDriverClient)
{
    TRACE_IMPORT("XAudioRegisterRenderDriverClient");
    uint32_t cb = ctx.r3.u32;
    if (cb && GuestIsCommitted(cb))
    {
        g_cbFn = GLoad32(cb); g_cbArg = GLoad32(cb + 4);
        std::fprintf(stderr, "[audio] cliente registrado: callback=%08X arg=%08X\n", g_cbFn.load(), g_cbArg.load());
    }
    if (ctx.r4.u32) GStore32(ctx.r4.u32, 0x41550001);   // manejador del cliente
    static const bool off = std::getenv("OBLIVION_NOAUDIOCB") != nullptr;   // diagnostico: no llamar nunca al callback (como antes)
    bool expected = false;
    if (!off && g_cbFn && g_started.compare_exchange_strong(expected, true))
    {   // 29CX: con pthread y la pila de los hilos del juego (ejecuta codigo del juego; std::thread da 128 KB en la Switch)
        pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, HostStackSize(false)); pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        pthread_t th; pthread_create(&th, &at, [](void*) -> void* {
#ifdef __SWITCH__
            { void SwitchPinThread(int, const char*); SwitchPinThread(2, "sonido"); } { bool EscalonSolapa(); svcSetThreadPriority(CUR_THREAD_HANDLE, EscalonSolapa() ? 58 : 59); }   /* 30FC */
            { void SwitchProfRegister(const char*); SwitchProfRegister("sonido"); }   // 30GA    // 29DD: ejecuta codigo del juego
#endif
            AudioThread(); return nullptr; }, nullptr); pthread_attr_destroy(&at);
    }
    ctx.r3.u64 = STATUS_SUCCESS;
}
GUEST_IMPORT(XAudioUnregisterRenderDriverClient) { TRACE_IMPORT("XAudioUnregisterRenderDriverClient"); g_cbFn = 0; ctx.r3.u64 = STATUS_SUCCESS; }

// NTSTATUS XAudioSubmitRenderDriverFrame(uint32_t driverHandle, float* samples)  (6 x 256 float big-endian, por canales)
GUEST_IMPORT(XAudioSubmitRenderDriverFrame)
{
    uint32_t p = ctx.r4.u32;
    g_submits++;
    if (g_sdl.ok && p && GuestIsCommitted(p) && GuestIsCommitted(p + kChannels * kFrameSamples * 4 - 4))
    {
        float st[kFrameSamples * 2];
        auto S = [&](uint32_t ch, uint32_t i) { uint32_t b = GLoad32(p + 4 * (ch * kFrameSamples + i)); float f; std::memcpy(&f, &b, 4); return std::isfinite(f) ? f : 0.0f; };
        const float k = 0.7071f;
        for (uint32_t i = 0; i < kFrameSamples; i++)
        {
            float c = S(2, i) * k;
            float l = S(0, i) + c + S(4, i) * k, r = S(1, i) + c + S(5, i) * k;
            st[2 * i] = std::fmax(-1.0f, std::fmin(1.0f, l)); st[2 * i + 1] = std::fmax(-1.0f, std::fmin(1.0f, r));
        }
        g_sdl.QueueAudio(g_sdl.dev, st, sizeof st);
        // diagnostico: OBLIVION_AUDIODUMP=1 graba la mezcla (float estereo 48 kHz) en audio_mezcla.f32
        static FILE* dump = std::getenv("OBLIVION_AUDIODUMP") ? std::fopen("audio_mezcla.f32", "wb") : nullptr;
        if (dump) std::fwrite(st, sizeof st, 1, dump);
    }
    if (p && GuestIsCommitted(p) && GuestIsCommitted(p + kChannels * kFrameSamples * 4 - 4))
    {   // medidor de nivel (tambien sin salida de sonido)
        float pk = 0;
        for (uint32_t i = 0; i < kChannels * kFrameSamples; i++) { uint32_t b = GLoad32(p + 4 * i); float f; std::memcpy(&f, &b, 4); if (std::isfinite(f)) pk = std::fmax(pk, std::fabs(f)); }
        if (pk > 1e-4f) g_nonSilent++;
        uint32_t pb; std::memcpy(&pb, &pk, 4);
        uint32_t cur = g_peakBits.load();
        while (pb > cur && !g_peakBits.compare_exchange_weak(cur, pb)) {}
    }
    ctx.r3.u64 = STATUS_SUCCESS;
}
GUEST_IMPORT(XAudioGetVoiceCategoryVolumeChangeMask) { if (ctx.r4.u32) GStore32(ctx.r4.u32, 0); ctx.r3.u64 = STATUS_SUCCESS; }
GUEST_IMPORT(XAudioGetVoiceCategoryVolume)
{
    float one = 1.0f; uint32_t bits; std::memcpy(&bits, &one, 4);
    if (ctx.r4.u32) GStore32(ctx.r4.u32, bits);
    ctx.r3.u64 = STATUS_SUCCESS;
}

// ---- XMA (22AP) ------------------------------------------------------------------------------------
// El chip XMA de la consola tiene un array de 320 contextos de 64 bytes en memoria fisica; su direccion esta en el registro
// 0x600 (0x7FEA1800). XMACreateContext devuelve uno libre. El juego rellena el contexto (buferes de entrada, salida...)
// y lo "lanza" escribiendo un bit en los registros de kick (0x1940..). Aqui, de momento, solo se observa (OBLIVION_XMADIAG=1).
constexpr uint32_t kXmaRegs = 0x7FEA0000, kXmaContexts = 320;
std::atomic<uint32_t> g_xmaArray{0};
std::mutex g_xmaMu;
bool g_xmaUsed[kXmaContexts] = {};
uint32_t PhysAlloc(uint32_t size, uint32_t align);

// ---- Decodificador XMA con FFmpeg (cargado con dlopen; sin FFmpeg no hay musica pero todo lo demas funciona) ----
// Contexto XMA (64 bytes, dwords big-endian; campos como en Xenia):
//  d0: paquetes entrada 0 (12) | bucles (8) | entrada0 valida (1) | entrada1 valida (1) | bloques de salida (5) | escritura salida (5)
//  d1: paquetes entrada 1 (12) | ... | subtramas (4) @20 | frecuencia (2) @27 | estereo @29 | salida valida @31
//  d2: desplazamiento de lectura de la entrada en bits (26) | error (5) | error_set   d4: ... | bufer actual @31
//  d5/d6: entradas 0/1 (fisicas)   d7: salida (fisica)   d8: trabajo   d9: lectura de salida en bloques de 256 bytes (5)
// La entrada son paquetes de 2 KB; la salida, PCM de 16 bits big-endian intercalado, en un anillo de bloques de 256 bytes.
extern "C" {
#if __has_include(<libavcodec/avcodec.h>)
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/avutil.h>
#define HAVE_FFMPEG_HEADERS 1
#endif
}
#ifdef HAVE_FFMPEG_HEADERS
struct Ff
{
    bool ok = false;
    decltype(&avcodec_find_decoder) find_decoder; decltype(&avcodec_alloc_context3) alloc_context3; decltype(&avcodec_open2) open2;
    decltype(&avcodec_send_packet) send_packet; decltype(&avcodec_receive_frame) receive_frame; decltype(&avcodec_free_context) free_context;
    decltype(&avcodec_flush_buffers) flush_buffers; decltype(&av_packet_alloc) packet_alloc; decltype(&av_frame_alloc) frame_alloc;
    decltype(&av_malloc) malloc_; decltype(&av_channel_layout_default) layout_default; decltype(&av_log_set_level) log_set_level;
} g_ff;
static bool LoadFfmpeg()
{
    static int tried = 0;
    if (tried) return g_ff.ok;
    tried = 1;
#ifdef __SWITCH__
    // 29FZ: en la Switch FFmpeg va enlazado dentro del ejecutable (switch-ffmpeg de devkitPro), sin dlopen
    g_ff.find_decoder = &avcodec_find_decoder; g_ff.alloc_context3 = &avcodec_alloc_context3; g_ff.open2 = &avcodec_open2;
    g_ff.send_packet = &avcodec_send_packet; g_ff.receive_frame = &avcodec_receive_frame; g_ff.free_context = &avcodec_free_context;
    g_ff.flush_buffers = &avcodec_flush_buffers; g_ff.packet_alloc = &av_packet_alloc; g_ff.frame_alloc = &av_frame_alloc;
    g_ff.malloc_ = &av_malloc; g_ff.layout_default = &av_channel_layout_default; g_ff.log_set_level = &av_log_set_level;
    g_ff.log_set_level(std::getenv("OBLIVION_XMADIAG") ? 32 /*INFO*/ : 8 /*FATAL*/);
    g_ff.ok = true;
    std::fprintf(stderr, "[xma] FFmpeg enlazado (%s): decodificador XMA listo\n", av_version_info());
    return true;
#endif
    void* c = nullptr; void* u = nullptr;
    for (const char* n : {"libavcodec.so", "libavcodec.so.62", "libavcodec.so.61", "libavcodec.so.60"}) if ((c = dlopen(n, RTLD_NOW))) break;
    for (const char* n : {"libavutil.so", "libavutil.so.60", "libavutil.so.59", "libavutil.so.58"}) if ((u = dlopen(n, RTLD_NOW))) break;
    if (!c || !u) { std::fprintf(stderr, "[xma] FFmpeg no instalado: sin musica ni efectos (sudo apt install -y libavcodec-dev libavutil-dev)\n"); return false; }
#define FF(lib, f, name) g_ff.f = (decltype(g_ff.f))dlsym(lib, name); if (!g_ff.f) { std::fprintf(stderr, "[xma] FFmpeg incompleto: falta %s\n", name); return false; }
    FF(c, find_decoder, "avcodec_find_decoder") FF(c, alloc_context3, "avcodec_alloc_context3") FF(c, open2, "avcodec_open2")
    FF(c, send_packet, "avcodec_send_packet") FF(c, receive_frame, "avcodec_receive_frame") FF(c, free_context, "avcodec_free_context")
    FF(c, flush_buffers, "avcodec_flush_buffers") FF(c, packet_alloc, "av_packet_alloc") FF(c, frame_alloc, "av_frame_alloc")
    FF(u, malloc_, "av_malloc") FF(u, layout_default, "av_channel_layout_default") FF(u, log_set_level, "av_log_set_level")
#undef FF
    g_ff.log_set_level(std::getenv("OBLIVION_XMADIAG") ? 32 /*INFO*/ : 8 /*FATAL*/);
    g_ff.ok = true;
    std::fprintf(stderr, "[xma] FFmpeg cargado: decodificador XMA listo\n");
    return true;
}
// 30GB: abrir un descodificador (avcodec_open2: tablas del MDCT; alloc_context3: 3,7 MB a cero) era el 4,7 % del hilo de sonido. Se
// reutilizan. avcodec_flush_buffers NO deja el xma2 como nuevo (no toca flushed, trim, packet_done, los bits guardados...), asi que ademas
// se restaura su estado privado a la foto tomada recien abierto. La foto guarda solo lo que no es cero. OBLIVION_XMARESERVA=0: como antes.
// El xma2 descarta las 64 primeras muestras con avctx->internal->skip_samples, que solo pone si su AVFrame interno esta vacio: en uno
// reutilizado no siempre (Switch, FFmpeg 7.1: 64 muestras de mas). Por eso con reserva el descarte se hace aqui (AV_CODEC_FLAG2_SKIP_MANUAL).
struct XmaFoto { size_t total = 0, cabeza = 0, cola = 0; std::vector<std::pair<uint32_t, uint32_t>> tramos; std::vector<uint8_t> datos; };
struct XmaGuardado { AVCodecContext* av; int ch, rate; XmaFoto foto; };
static std::vector<XmaGuardado> g_reserva;   // (todo bajo g_xmaPumpMu)
constexpr size_t kReservaMax = 8;
static std::atomic<uint64_t> g_xmaNuevas{0}, g_xmaReusadas{0};
static const bool kReserva = [] { const char* e = std::getenv("OBLIVION_XMARESERVA"); return !(e && std::atoi(e) == 0); }();
struct XmaState
{
    XmaFoto foto;
    int salto = 0;   // muestras que quedan por descartar al principio
    AVCodecContext* av = nullptr; AVPacket* pkt = nullptr; AVFrame* frm = nullptr;
    int ch = 0, rate = 0;
    uint32_t in0 = 0, in1 = 0, cur = 0, packet = 0, expectRead = 0xFFFFFFFFu;
    std::vector<uint8_t> pending;   // PCM ya decodificado (16 bits big-endian intercalado) que aun no cabe en la salida
    uint64_t packets = 0, bytesOut = 0;
    uint32_t loopBits = 0; uint64_t loopMark = 0;   // 29GJ: largo del bucle en bits de entrada (0 = aun no ha dado la vuelta); bytes al empezar la vuelta
};
XmaState g_xs[kXmaContexts];
static std::atomic<uint64_t> g_xmaLoops{0};
static AVCodecContext* XmaCrea(int ch, int rate, bool original = !kReserva)
{
    const AVCodec* codec = g_ff.find_decoder(AV_CODEC_ID_XMA2);
    if (!codec) { static int n = 0; if (n++ < 1) std::fprintf(stderr, "[xma] este FFmpeg no tiene decodificador XMA2\n"); return nullptr; }
    AVCodecContext* av = g_ff.alloc_context3(codec);
    av->sample_rate = rate;
    g_ff.layout_default(&av->ch_layout, ch);
    av->extradata = (uint8_t*)g_ff.malloc_(34 + AV_INPUT_BUFFER_PADDING_SIZE);
    std::memset(av->extradata, 0, 34 + AV_INPUT_BUFFER_PADDING_SIZE);
    av->extradata[0] = 1;   // XMA2WAVEFORMATEX: 1 flujo (num_streams, LE16), mascara de canales 0 = la de ch_layout
    av->extradata_size = 34;
    av->block_align = 2048;
    if (!original) av->flags2 |= AV_CODEC_FLAG2_SKIP_MANUAL;   // libavcodec no recorta: XmaRecoge quita las 64 primeras
    if (g_ff.open2(av, codec, nullptr) < 0) { std::fprintf(stderr, "[xma] no se pudo abrir el decodificador (%d canales, %d Hz)\n", ch, rate); g_ff.free_context(&av); return nullptr; }
    return av;
}
// 30GB: el estado privado del xma2 son 8 flujos iguales y una cola; con 1 flujo (lo nuestro) solo se toca el primero y la cola.
// Se comprueba que lo de en medio esta a cero; si no cuadra (otra version de FFmpeg), no se reutiliza.
static XmaFoto XmaRetrata(AVCodecContext* av)
{
    XmaFoto f;
    const uint8_t* p = (const uint8_t*)av->priv_data;
    const size_t n = p ? malloc_usable_size(av->priv_data) : 0;
    static bool dicho = false;
    if (n < (1u << 20) || n > (16u << 20)) { if (!dicho) { dicho = true; std::fprintf(stderr, "[xma] sin reserva: estado privado de %zu bytes\n", n); } return f; }
    const size_t cabeza = n / 8 + 512, cola = n - 16384;
    for (size_t i = cabeza; i < cola; i++) if (p[i]) { if (!dicho) { dicho = true; std::fprintf(stderr, "[xma] sin reserva: el estado privado no es el esperado (byte %zu de %zu)\n", i, n); } return f; }
    auto recoge = [&](size_t ini, size_t fin)
    {
        static const uint8_t cero[64] = {};
        for (size_t i = ini; i < fin; i += 64)
        {
            const size_t l = std::min<size_t>(64, fin - i);
            if (!std::memcmp(p + i, cero, l)) continue;
            if (!f.tramos.empty() && f.tramos.back().first + f.tramos.back().second == i) f.tramos.back().second += (uint32_t)l;
            else f.tramos.push_back({(uint32_t)i, (uint32_t)l});
            f.datos.insert(f.datos.end(), p + i, p + i + l);
        }
    };
    recoge(0, cabeza); recoge(cola, n);
    f.total = n; f.cabeza = cabeza; f.cola = cola;
    if (!dicho) { dicho = true; std::fprintf(stderr, "[xma] reserva de descodificadores: estado %zu KB, foto %zu bytes\n", n >> 10, f.datos.size()); }
    return f;
}
static void XmaRestaura(AVCodecContext* av, const XmaFoto& f)
{
    g_ff.flush_buffers(av);   // colas de muestras y estado generico de libavcodec
    uint8_t* p = (uint8_t*)av->priv_data;
    std::memset(p, 0, f.cabeza); std::memset(p + f.cola, 0, f.total - f.cola);
    size_t d = 0;
    for (auto& t : f.tramos) { std::memcpy(p + t.first, f.datos.data() + d, t.second); d += t.second; }
}
static bool XmaOpen(XmaState& S, int ch, int rate)
{
    if (S.av && kReserva && S.foto.total && S.ch == ch && S.rate == rate) { XmaRestaura(S.av, S.foto); g_xmaReusadas++; }
    else
    {
        // primero se coge de la reserva uno del formato nuevo y luego se deja el viejo. Llena, sale el que mas tiempo lleva: si no, un
        // formato que no estuviera ya dentro no entraba nunca y se abria de verdad cada vez
        XmaGuardado otro{nullptr, 0, 0, {}};
        for (size_t i = 0; kReserva && i < g_reserva.size(); i++)
            if (g_reserva[i].ch == ch && g_reserva[i].rate == rate) { otro = std::move(g_reserva[i]); g_reserva.erase(g_reserva.begin() + i); break; }
        if (S.av && kReserva && S.foto.total)
        {
            if (g_reserva.size() >= kReservaMax) { g_ff.free_context(&g_reserva.front().av); g_reserva.erase(g_reserva.begin()); }
            g_reserva.push_back({S.av, S.ch, S.rate, std::move(S.foto)}); S.av = nullptr;
        }
        if (S.av) g_ff.free_context(&S.av);
        S.foto = XmaFoto();
        if (otro.av) { S.av = otro.av; S.foto = std::move(otro.foto); XmaRestaura(S.av, S.foto); g_xmaReusadas++; }
        if (!S.av)
        {
            if (!(S.av = XmaCrea(ch, rate))) return false;
            g_xmaNuevas++;
            if (kReserva) S.foto = XmaRetrata(S.av);
        }
    }
    if (!S.pkt) S.pkt = g_ff.packet_alloc();
    if (!S.frm) S.frm = g_ff.frame_alloc();
    S.ch = ch; S.rate = rate; S.salto = kReserva ? 64 : 0;
    return true;
}
// Recoge el PCM que el decodificador tenga listo y lo anade a out (16 bits big-endian intercalado). La version de muestra en muestra
static void XmaRecogeLento(AVCodecContext* av, AVFrame* frm, int ch, std::vector<uint8_t>& out, int desde)
{
    const int n = frm->nb_samples, nc = frm->ch_layout.nb_channels;
    size_t o = out.size() - (size_t)(n - desde) * ch * 2;
    for (int i = desde; i < n; i++)
        for (int c = 0; c < ch; c++)
        {
            float f = 0;
            if (frm->format == AV_SAMPLE_FMT_FLTP) f = ((const float*)frm->extended_data[c < nc ? c : 0])[i];
            else if (frm->format == AV_SAMPLE_FMT_FLT) f = ((const float*)frm->data[0])[i * nc + (c < nc ? c : 0)];
            int v = (int)std::lrint(std::fmax(-1.0f, std::fmin(1.0f, f)) * 32767.0f);
            out[o++] = (uint8_t)(v >> 8); out[o++] = (uint8_t)v;   // big-endian
        }
}
// 30GB: lo mismo de 8 en 8 (NEON / SSE2): mismo recorte (un NaN da 32767, como con fmin/fmax), mismo redondeo (el del modo actual, como lrint)
#if defined(__ARM_NEON)
static inline int16x8_t XmaOcho(const float* s)
{
    auto uno = [](float32x4_t v) { v = vminnmq_f32(vdupq_n_f32(1.0f), v); v = vmaxnmq_f32(vdupq_n_f32(-1.0f), v); return vcvtq_s32_f32(vrndiq_f32(vmulq_n_f32(v, 32767.0f))); };
    return vreinterpretq_s16_u8(vrev16q_u8(vreinterpretq_u8_s16(vcombine_s16(vmovn_s32(uno(vld1q_f32(s))), vmovn_s32(uno(vld1q_f32(s + 4)))))));
}
#elif defined(__SSE2__)
static inline __m128i XmaOcho(const float* s)
{   // min/max devuelven el segundo si alguno es NaN: fmin(1, NaN) = 1 en libm, y fmax(-1, 1) = 1
    auto uno = [](__m128 v) { const __m128 num = _mm_cmpord_ps(v, v); v = _mm_or_ps(_mm_and_ps(num, v), _mm_andnot_ps(num, _mm_set1_ps(1.0f))); v = _mm_max_ps(_mm_min_ps(v, _mm_set1_ps(1.0f)), _mm_set1_ps(-1.0f)); return _mm_cvtps_epi32(_mm_mul_ps(v, _mm_set1_ps(32767.0f))); };
    const __m128i x = _mm_packs_epi32(uno(_mm_loadu_ps(s)), uno(_mm_loadu_ps(s + 4)));
    return _mm_or_si128(_mm_slli_epi16(x, 8), _mm_srli_epi16(x, 8));
}
#endif
static void XmaRecoge(AVCodecContext* av, AVFrame* frm, int ch, std::vector<uint8_t>& out, int& salto)
{
    while (g_ff.receive_frame(av, frm) >= 0)
    {
        const int n = frm->nb_samples, nc = frm->ch_layout.nb_channels;
        const int d0 = std::min(salto, n); salto -= d0;
        const size_t o = out.size();
        out.resize(o + (size_t)(n - d0) * ch * 2);
        int i = 0;
#if defined(__ARM_NEON) || defined(__SSE2__)
        if (kReserva && frm->format == AV_SAMPLE_FMT_FLTP && (ch == 1 || ch == 2))
        {
            uint8_t* d = out.data() + o;
            const float* a = (const float*)frm->extended_data[0] + d0;
            const float* b = (const float*)frm->extended_data[ch == 2 && nc > 1 ? 1 : 0] + d0;
            for (; i + 8 <= n - d0; i += 8, d += 16 * ch)
            {
#if defined(__ARM_NEON)
                if (ch == 1) vst1q_s16((int16_t*)d, XmaOcho(a + i));
                else { const int16x8x2_t par = {{XmaOcho(a + i), XmaOcho(b + i)}}; vst2q_s16((int16_t*)d, par); }
#else
                if (ch == 1) _mm_storeu_si128((__m128i*)d, XmaOcho(a + i));
                else
                {
                    const __m128i x = XmaOcho(a + i), y = XmaOcho(b + i);
                    _mm_storeu_si128((__m128i*)d, _mm_unpacklo_epi16(x, y)); _mm_storeu_si128((__m128i*)(d + 16), _mm_unpackhi_epi16(x, y));
                }
#endif
            }
        }
#endif
        if (d0 + i < n) XmaRecogeLento(av, frm, ch, out, d0 + i);
    }
}
static void XmaCollect(XmaState& S) { XmaRecoge(S.av, S.frm, S.ch, S.pending, S.salto); }
// Decodifica un paquete de 2 KB y anade el PCM a S.pending.
static void XmaDecodePacket(XmaState& S, const uint8_t* origen)
{
    static uint8_t buf[2048 + AV_INPUT_BUFFER_PADDING_SIZE];
    std::memcpy(buf, origen, 2048);
    std::memset(buf + 2048, 0, AV_INPUT_BUFFER_PADDING_SIZE);
    S.pkt->data = buf; S.pkt->size = 2048;
    if (g_ff.send_packet(S.av, S.pkt) < 0) { static int n = 0; if (n++ < 5) std::fprintf(stderr, "[xma] paquete rechazado\n"); }
    S.packets++;
    XmaCollect(S);
}
// 29GJ: fin de un sonido con bucle: FFmpeg retiene ~4000 muestras (y recorta el relleno del final) hasta que se le avisa del fin.
static void XmaDrain(XmaState& S)
{
    g_ff.send_packet(S.av, nullptr); XmaCollect(S);
}
// Un paso de un contexto: escribir lo pendiente en la salida y decodificar mas si hace falta.
static void XmaStep(uint32_t c)
{
    XmaState& S = g_xs[c];
    const uint32_t b = g_xmaArray + 64 * c;
    uint32_t d0 = GLoad32(b), d1 = GLoad32(b + 4), d2 = GLoad32(b + 8), d4 = GLoad32(b + 16), d5 = GLoad32(b + 20), d6 = GLoad32(b + 24), d7 = GLoad32(b + 28), d9 = GLoad32(b + 36);
    const uint32_t outBlocks = (d0 >> 22) & 0x1F;
    if (!((d1 >> 31) & 1) || !outBlocks || !d7) return;   // sin salida valida
    const int ch = ((d1 >> 29) & 1) ? 2 : 1;
    static const int rates[4] = {24000, 32000, 44100, 48000};
    const int rate = rates[(d1 >> 27) & 3];
    const uint32_t readBits = d2 & 0x3FFFFFF;
    // ¿el juego ha (re)configurado la entrada? -> reiniciar el decodificador en esa posicion
    // El juego a veces reescribe el contexto con una copia algo vieja (la posicion de lectura, un paquete por detras): eso no es
    // una reconfiguracion. Solo se reinicia si cambian los buferes o la posicion salta mas de 2 paquetes (sonido nuevo, repeticion).
    const int64_t drift = (int64_t)readBits - (int64_t)S.expectRead;
    // 29GJ: recien dada la vuelta a un bucle, una copia vieja del contexto lleva la posicion del final: tampoco es un sonido nuevo
    const bool wrapOld = S.loopBits && std::llabs(drift - (int64_t)S.loopBits) <= 2 * 2048 * 8;
    const bool jump = S.expectRead == 0xFFFFFFFFu || ((drift > 2 * 2048 * 8 || drift < -2 * 2048 * 8) && !wrapOld);
    if (!S.av || S.ch != ch || S.rate != rate || d5 != S.in0 || d6 != S.in1 || jump)
    {
        if (S.av) { static int nr = 0; if (nr++ < 12) std::fprintf(stderr, "[xma] reinicio contexto %u: leido=%X esperado=%X d0=%08X d2=%08X d4=%08X in0 %08X/%08X in1 %08X/%08X\n", c, readBits, S.expectRead, d0, d2, d4, d5, S.in0, d6, S.in1); }
        if (!XmaOpen(S, ch, rate)) return;
        if ((d0 >> 12) & 0xFF)
        {   // 29GJ (medida): sonidos con bucle
            static int nb = 0; const uint32_t d3 = GLoad32(b + 12);
            if (nb++ < 60)
            {
                std::fprintf(stderr, "[xmabucle] contexto %u: bucles %u, inicio bit %u (paq. %u +%u), fin bit %u (paq. %u +%u), d1=%08X (sub ini %u fin %u salto %u), paq %u, lectura %u, entradas %08X/%08X, validas %u, cabeceras", c, (d0 >> 12) & 0xFF,
                             d3 & 0x3FFFFFF, (d3 & 0x3FFFFFF) / 16384, (d3 & 0x3FFFFFF) % 16384, d4 & 0x3FFFFFF, (d4 & 0x3FFFFFF) / 16384, (d4 & 0x3FFFFFF) % 16384, d1, (d1 >> 12) & 3, (d1 >> 14) & 7, (d1 >> 17) & 7, d0 & 0xFFF, readBits, d5, d6, (d0 >> 20) & 3);
                const uint32_t np = d0 & 0xFFF;
                if (d5 && np) for (uint32_t q : {0u, np - 1}) { uint32_t h = GLoad32(0xA0000000u | ((d5 & 0x1FFFFFFF) + q * 2048)); std::fprintf(stderr, " p%u=%08X", q, h); }
                std::fprintf(stderr, "\n");
                if (const char* dir = std::getenv("OBLIVION_XMAVOLCAR"))
                    if (d5 && np) { char fn[256]; std::snprintf(fn, sizeof fn, "%s/b_%u_%u_%u_%u_%u_%d_%d.xma", dir, np, d3 & 0x3FFFFFF, d4 & 0x3FFFFFF, (d1 >> 14) & 7, (d1 >> 17) & 7, ch, rate); if (FILE* fo = std::fopen(fn, "wb")) { std::fwrite(g_base + (0xA0000000u | (d5 & 0x1FFFFFFF)), 2048, np, fo); std::fclose(fo); } }
            }
        }
        S.in0 = d5; S.in1 = d6; S.cur = (d4 >> 31) & 1; S.packet = readBits / (2048 * 8); S.pending.clear(); S.loopBits = 0; S.loopMark = S.bytesOut;
        static int n = 0;
        if (n++ < 30) std::fprintf(stderr, "[xma] contexto %u: %d canales, %d Hz, entrada0=%08X (%u paq.) entrada1=%08X (%u paq.) desde el paquete %u, salida %u bloques\n",
                                   c, ch, rate, d5, d0 & 0xFFF, d6, d1 & 0xFFF, S.packet, outBlocks);
    }
    const uint32_t cap = outBlocks * 256;
    uint32_t w = ((d0 >> 27) & 0x1F) * 256, r = (d9 & 0x1F) * 256;
    {   // diagnostico: OBLIVION_XMATRACE=1 estado del anillo de salida del contexto 0 (cada paso, las primeras 400 veces que cambia)
        static const bool tr = std::getenv("OBLIVION_XMATRACE") != nullptr;
        static uint32_t lw = 99, lr = 99; static int n = 0;
        static auto t0 = std::chrono::steady_clock::now();
        if (tr && c == 0 && (w != lw || r != lr) && n++ < 400)
        {
            std::fprintf(stderr, "[xmatr] %8.2f ms escritura=%u lectura=%u (bloques) usados=%u pendiente=%zu d0=%08X d9=%08X\n",
                         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), w / 256, r / 256, ((w + cap - r) % cap) / 256, S.pending.size(), d0, d9);
            lw = w; lr = r;
        }
    }
    if (w >= cap) w = 0;
    // escritura == lectura es "vacio"; cuando no cabe otra trama completa el chip desactiva "salida valida" (bit 31 de d1) y el
    // juego, al verlo, recoge los datos y lo vuelve a activar (como en Xenia). Sin ese aviso el juego recogia tarde y la voz se vaciaba.
    uint32_t used = (w + cap - r) % cap, freeB = cap - used;
    // unidad de escritura: subtrama XMA de 128 muestras (512 bytes en estereo = 2 bloques). OBLIVION_XMAUNIT=<muestras> para probar otras.
    static const uint32_t unitSamples = [] { const char* e = std::getenv("OBLIVION_XMAUNIT"); return e ? (uint32_t)std::atoi(e) : 128u; }();
    const uint32_t frameBytes = unitSamples * (uint32_t)ch * 2u;
    // decodificar hasta tener al menos lo que cabe
    bool changed = false, loopDec = false;
    while (S.pending.size() < freeB)
    {
        uint32_t valid = S.cur ? (d0 >> 21) & 1 : (d0 >> 20) & 1;
        uint32_t count = S.cur ? d1 & 0xFFF : d0 & 0xFFF;
        uint32_t ptr = S.cur ? d6 : d5;
        if (!valid || !ptr)
        {
            uint32_t ov = S.cur ? (d0 >> 20) & 1 : (d0 >> 21) & 1;
            if (!ov) break;                                   // sin entrada: esperar a que el juego la rellene
            S.cur ^= 1; S.packet = 0; changed = true; continue;
        }
        // 29GJ: bucles (d0 bits 12-19 = cuantas vueltas, 255 = siempre; d3/d4 = bit de inicio/fin). Antes se ignoraban: la lluvia, el
        // viento... se quedaban sin datos al acabar, y el juego tardaba en relanzarlos. Se vacia el decodificador y se vuelve a empezar:
        // FFmpeg recorta solo el relleno del principio y del final, que es lo que dicen las subtramas de los campos de bucle.
        static const bool kLoop = [] { const char* e = std::getenv("OBLIVION_XMABUCLE"); return !(e && std::atoi(e) == 0); }();
        const uint32_t loops = (d0 >> 12) & 0xFF, loopEndP = (d4 & 0x3FFFFFF) / 16384, loopIniP = (GLoad32(b + 12) & 0x3FFFFFF) / 16384;
        if (kLoop && loops && count && loopEndP < count && loopIniP <= loopEndP && S.packet > loopEndP && !((d0 >> (S.cur ? 20 : 21)) & 1))
        {
            static int nl = 0;
            if ((loopIniP != 0 || loopEndP != count - 1) && nl++ < 10) std::fprintf(stderr, "[xmabucle] bucle parcial (paq. %u..%u de %u): empalme sin ajustar\n", loopIniP, loopEndP, count);
            XmaDrain(S);
            const uint64_t tot = S.bytesOut + S.pending.size();
            if (tot <= S.loopMark || !XmaOpen(S, ch, rate)) { d0 &= ~(1u << (S.cur ? 21 : 20)); changed = true; break; }   // una vuelta entera sin muestras: se deja
            S.loopMark = tot; S.loopBits = (loopEndP + 1 - loopIniP) * 16384;
            S.packet = loopIniP; changed = true; g_xmaLoops++;
            if (loops != 255) { d0 = (d0 & ~(0xFFu << 12)) | ((loops - 1) << 12); loopDec = true; }
            continue;
        }
        if (S.packet >= count)
        {   // bufer consumido: se marca no valido y se pasa al otro
            d0 &= ~(1u << (S.cur ? 21 : 20));
            S.cur ^= 1; S.packet = 0; changed = true;
            continue;
        }
        XmaDecodePacket(S, g_base + (0xA0000000u | ((ptr & 0x1FFFFFFF) + S.packet * 2048)));
        S.packet++; changed = true;
    }
    // escribir en el anillo de salida (bloques enteros)
    // 23AQ: solo tramas XMA completas (512 muestras: 2048 bytes en estereo, 1024 en mono), como el chip real y Xenia. Escribiendo
    // cualquier numero de bloques de 256 bytes se partian tramas y el XAudio del juego descartaba el trozo: un clic en cada ciclo
    // (el "crackling" continuo de la musica; el audio de Bink, que no pasa por XMA, salia limpio).
    uint32_t n = std::min<uint32_t>((uint32_t)S.pending.size(), freeB);
    n -= n % frameBytes;
    if (n)
    {
        const uint32_t out = 0xA0000000u | (d7 & 0x1FFFFFFF);
        for (uint32_t k = 0; k < n;)
        {
            uint32_t chunk = std::min(n - k, cap - w);
            std::memcpy(g_base + out + w, S.pending.data() + k, chunk);
            k += chunk; w = (w + chunk) % cap;
        }
        {   // diagnostico: OBLIVION_AUDIODUMP=1 graba lo que sale del decodificador del contexto 0 (s16 big-endian) en audio_xma0.s16be
            static FILE* dx = std::getenv("OBLIVION_AUDIODUMP") ? std::fopen("audio_xma0.s16be", "wb") : nullptr;
            if (dx && c == 0) std::fwrite(S.pending.data(), n, 1, dx);
        }
        S.pending.erase(S.pending.begin(), S.pending.begin() + n);
        S.bytesOut += n; changed = true;
        if (freeB - n < frameBytes) GStore32(b + 4, GLoad32(b + 4) & 0x7FFFFFFFu);   // salida llena: "salida valida" = 0
    }
    if (changed)
    {   // se vuelve a leer d0 justo antes de escribir para no pisar lo que haya cambiado el juego entretanto
        uint32_t cur0 = GLoad32(b);
        uint32_t keepValid = d0 & (3u << 20);
        cur0 = (cur0 & ~(0x1Fu << 27)) | ((w / 256) << 27);
        cur0 &= ~((3u << 20) & ~keepValid);   // solo se borran los bits de validez de los buferes que hemos consumido
        if (loopDec) cur0 = (cur0 & ~(0xFFu << 12)) | (d0 & (0xFFu << 12));   // 29GJ
        GStore32(b, cur0);
        S.expectRead = (S.packet * 2048 * 8 + 32) & 0x3FFFFFF;
        GStore32(b + 8, (GLoad32(b + 8) & ~0x3FFFFFFu) | S.expectRead);
        GStore32(b + 16, (GLoad32(b + 16) & 0x7FFFFFFFu) | (S.cur << 31));
    }
}
#endif

// Rellena todos los contextos (lo llaman el hilo de sondeo cada 2 ms y el hilo de audio justo antes de cada mezcla: el juego
// espera que lo que acaba de consumir ya este repuesto cuando mezcla, como con el chip real).
std::mutex g_xmaPumpMu;
void XmaPumpAll()
{
#ifdef HAVE_FFMPEG_HEADERS
    if (!g_ff.ok || !g_xmaArray) return;
    std::lock_guard<std::mutex> pg(g_xmaPumpMu);
    bool used[kXmaContexts];
    { std::lock_guard<std::mutex> g(g_xmaMu); std::memcpy(used, g_xmaUsed, sizeof used); }
    for (uint32_t c = 0; c < kXmaContexts; c++) if (used[c]) XmaStep(c);
#endif
}

static void XmaThread()
{
#ifdef __SWITCH__
    { void SwitchPinThread(int, const char*); SwitchPinThread(2, "xma"); }   // 29FZ: fuera del nucleo del juego
#endif
#ifdef HAVE_FFMPEG_HEADERS
    if (!LoadFfmpeg()) return;
    auto lastReport = std::chrono::steady_clock::now();
    for (;;)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        XmaPumpAll();
        if (std::chrono::steady_clock::now() - lastReport > std::chrono::seconds(10))
        {
            lastReport = std::chrono::steady_clock::now();
            uint64_t p = 0, o = 0; int act = 0;
            for (auto& S : g_xs) { p += S.packets; o += S.bytesOut; if (S.av) act++; }
            static uint64_t an = 0, ar = 0; const uint64_t nu = g_xmaNuevas.load(), re = g_xmaReusadas.load();
            std::fprintf(stderr, "[xma] %d contextos activos, %llu paquetes decodificados, %llu KB de PCM entregados, %llu vueltas de bucle; en 10 s: %llu aperturas de verdad, %llu reutilizados\n", act, (unsigned long long)p, (unsigned long long)(o >> 10), (unsigned long long)g_xmaLoops.load(), (unsigned long long)(nu - an), (unsigned long long)(re - ar));
            an = nu; ar = re;
        }
    }
#else
    std::fprintf(stderr, "[xma] compilado sin las cabeceras de FFmpeg: sin musica ni efectos\n");
#endif
}

static void XmaInit()
{
    if (g_xmaArray) return;
    uint32_t a = PhysAlloc(kXmaContexts * 64, 0x1000);
    std::memset(GPtr(a), 0, kXmaContexts * 64);
    g_xmaArray = a;
    *(uint32_t*)(g_base + kXmaRegs + 0x600 * 4) = a & 0x1FFFFFFF;   // ContextArrayAddress (fisica); los registros del chip son little-endian (el juego los lee con lwbrx)
    std::thread(XmaThread).detach();
    std::fprintf(stderr, "[xma] array de contextos en %08X\n", a);
    if (std::getenv("OBLIVION_XMADIAG"))
        std::thread([] {
            std::vector<uint32_t> prev(0x10000 / 4, 0);
            for (int it = 0; it < 120; it++)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                int shown = 0;
                for (uint32_t i = 0; i < 0x10000 / 4; i++)
                {
                    uint32_t v = GLoad32(kXmaRegs + 4 * i);
                    if (v != prev[i] && shown++ < 16) std::fprintf(stderr, "[xma] reg %04X = %08X (antes %08X)\n", i, v, prev[i]);
                    prev[i] = v;
                }
                std::lock_guard<std::mutex> g(g_xmaMu);
                for (uint32_t c = 0; c < kXmaContexts; c++)
                {
                    if (!g_xmaUsed[c]) continue;
                    uint32_t b = g_xmaArray + 64 * c;
                    std::fprintf(stderr, "[xma] t=%.1fs contexto %u:", it * 0.5, c);
                    for (int k = 0; k < 16; k++) std::fprintf(stderr, " %08X", GLoad32(b + 4 * k));
                    std::fprintf(stderr, "\n");
                }
            }
        }).detach();
}

// NTSTATUS XMACreateContext(void** context)
GUEST_IMPORT(XMACreateContext)
{
    TRACE_IMPORT("XMACreateContext");
    std::lock_guard<std::mutex> g(g_xmaMu);
    XmaInit();
    for (uint32_t c = 0; c < kXmaContexts; c++)
        if (!g_xmaUsed[c])
        {
            g_xmaUsed[c] = true;
            uint32_t a = g_xmaArray + 64 * c;
            std::memset(GPtr(a), 0, 64);
            if (ctx.r3.u32) GStore32(ctx.r3.u32, a);
            static int n = 0; if (n++ < 40) std::fprintf(stderr, "[xma] contexto %u creado en %08X\n", c, a);
            ctx.r3.u64 = STATUS_SUCCESS;
            return;
        }
    ctx.r3.u64 = 0xC0000017;   // STATUS_NO_MEMORY
}
// void XMAReleaseContext(void* context)
GUEST_IMPORT(XMAReleaseContext)
{
    TRACE_IMPORT("XMAReleaseContext");
    std::lock_guard<std::mutex> g(g_xmaMu);
    uint32_t a = ctx.r3.u32;
    if (g_xmaArray && a >= g_xmaArray && a < g_xmaArray + 64 * kXmaContexts) g_xmaUsed[(a - g_xmaArray) / 64] = false;
}
