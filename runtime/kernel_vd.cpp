// GPU de la Xbox 360 (xboxkrnl: Vd*) y audio (XAudio*, XMA*): solo la inicialización.
// IMPORTANTE: esto NO dibuja nada. Oblivion enlaza Direct3D dentro de su ejecutable y escribe
// órdenes (paquetes PM4) en el búfer circular que se configura aquí. Convertir esas órdenes y los
// shaders a la API gráfica de la Switch es el trabajo gráfico pendiente (ver README).
#include "kobj.h"

#include <cstring>

void GpuSetRing(uint32_t physBase, uint32_t sizeLog2);
void GpuSetWriteback(uint32_t physPtr);
void GpuSetCallback(uint32_t cb, uint32_t ctxArg);
void GpuWriteSwapPacket(uint32_t buffer, uint32_t frontBuffer);

static uint32_t g_gfxCallback = 0, g_gfxCallbackContext = 0;
static uint32_t g_ringBase = 0, g_ringSizeLog2 = 0;
static uint32_t g_systemCmdBuffer = 0;

// Resolución interna de partida (la consola emite 1280x720).
constexpr uint32_t kDisplayWidth = 1280, kDisplayHeight = 720;

GUEST_IMPORT(VdInitializeEngines)       { TRACE_IMPORT("VdInitializeEngines"); ctx.r3.u64 = 1; }
GUEST_IMPORT(VdShutdownEngines)         { TRACE_IMPORT("VdShutdownEngines"); }
GUEST_IMPORT(VdInitializeEDRAM)         { TRACE_IMPORT("VdInitializeEDRAM"); }
GUEST_IMPORT(VdRetrainEDRAM)            { TRACE_IMPORT("VdRetrainEDRAM"); ctx.r3.u64 = 0; }
GUEST_IMPORT(VdRetrainEDRAMWorker)      { TRACE_IMPORT("VdRetrainEDRAMWorker"); ctx.r3.u64 = 0; }
GUEST_IMPORT(VdIsHSIOTrainingSucceeded) { ctx.r3.u64 = 1; }
GUEST_IMPORT(VdEnableDisableClockGating){ TRACE_IMPORT("VdEnableDisableClockGating"); }
GUEST_IMPORT(VdCallGraphicsNotificationRoutines) { TRACE_IMPORT("VdCallGraphicsNotificationRoutines"); }
GUEST_IMPORT(VdGetGraphicsAsicID)       { ctx.r3.u64 = 0x00000002; }  // revisión del chip gráfico (valor típico de consola retail)

// void VdSetGraphicsInterruptCallback(void* callback, void* context)
// La GPU de la consola avisa por interrupción (fin de fotograma, etc.); se guarda para emitirla luego.
GUEST_IMPORT(VdSetGraphicsInterruptCallback)
{
    TRACE_IMPORT("VdSetGraphicsInterruptCallback");
    g_gfxCallback = ctx.r3.u32;
    g_gfxCallbackContext = ctx.r4.u32;
    GpuSetCallback(g_gfxCallback, g_gfxCallbackContext);
}

// void VdInitializeRingBuffer(void* base, uint32_t sizeLog2)
GUEST_IMPORT(VdInitializeRingBuffer)
{
    TRACE_IMPORT("VdInitializeRingBuffer");
    g_ringBase = ctx.r3.u32;
    g_ringSizeLog2 = ctx.r4.u32;
    GpuSetRing(g_ringBase, g_ringSizeLog2);
}

GUEST_IMPORT(VdEnableRingBufferRPtrWriteBack) { TRACE_IMPORT("VdEnableRingBufferRPtrWriteBack"); GpuSetWriteback(ctx.r3.u32); }

// void VdSetSystemCommandBufferGpuIdentifierAddress(void* addr)
GUEST_IMPORT(VdSetSystemCommandBufferGpuIdentifierAddress)
{
    TRACE_IMPORT("VdSetSystemCommandBufferGpuIdentifierAddress");
}

// void VdGetSystemCommandBuffer(void** buffer, uint32_t* identifier)
GUEST_IMPORT(VdGetSystemCommandBuffer)
{
    TRACE_IMPORT("VdGetSystemCommandBuffer");
    if (!g_systemCmdBuffer) g_systemCmdBuffer = KernelAlloc(0x400, 0x20);
    if (ctx.r3.u32) GStore32(ctx.r3.u32, g_systemCmdBuffer);
    if (ctx.r4.u32) GStore32(ctx.r4.u32, 0xBEEF0000);
}

GUEST_IMPORT(VdInitializeScalerCommandBuffer) { TRACE_IMPORT("VdInitializeScalerCommandBuffer"); ctx.r3.u64 = 0; }

// uint32_t VdQueryVideoFlags()
GUEST_IMPORT(VdQueryVideoFlags) { ctx.r3.u64 = 0x00000007; }  // 16:9, alta definición

// void VdQueryVideoMode(VIDEO_DISPLAY_MODE* mode)
// VIDEO_DISPLAY_MODE: u32 width, height, isInterlaced, isWidescreen, isHiDef, float refreshRate, u32 videoStandard, ...
GUEST_IMPORT(VdQueryVideoMode)
{
    TRACE_IMPORT("VdQueryVideoMode");
    uint32_t m = ctx.r3.u32;
    std::memset(GPtr(m), 0, 0x30);
    GStore32(m + 0x00, kDisplayWidth);
    GStore32(m + 0x04, kDisplayHeight);
    GStore32(m + 0x08, 0);
    GStore32(m + 0x0C, 1);
    GStore32(m + 0x10, 1);
    float refresh = 60.0f; uint32_t bits; std::memcpy(&bits, &refresh, 4);
    GStore32(m + 0x14, bits);
    GStore32(m + 0x18, 1);  // estándar de vídeo
}

// void VdGetCurrentDisplayInformation(DISPLAY_INFORMATION* info)
GUEST_IMPORT(VdGetCurrentDisplayInformation)
{
    TRACE_IMPORT("VdGetCurrentDisplayInformation");
    uint32_t i = ctx.r3.u32;
    std::memset(GPtr(i), 0, 0x58);
    GStore32(i + 0x00, kDisplayWidth);
    GStore32(i + 0x04, kDisplayHeight);
}

// void VdGetCurrentDisplayGamma(uint32_t* type, float* power)
GUEST_IMPORT(VdGetCurrentDisplayGamma)
{
    TRACE_IMPORT("VdGetCurrentDisplayGamma");
    if (ctx.r3.u32) GStore32(ctx.r3.u32, 2);  // curva gamma de la consola
    float g = 2.2222f; uint32_t bits; std::memcpy(&bits, &g, 4);
    if (ctx.r4.u32) GStore32(ctx.r4.u32, bits);
}

GUEST_IMPORT(VdSetDisplayMode)   { TRACE_IMPORT("VdSetDisplayMode"); ctx.r3.u64 = 0; }
GUEST_IMPORT(VdPersistDisplay)   { TRACE_IMPORT("VdPersistDisplay"); ctx.r3.u64 = 0; }

void TurnoFot();   // 30EU: sombras_turno.cpp
void LuzTurnoFot();   // 30GG: luces_turno.cpp
// void VdSwap(...) : presenta un fotograma. PENDIENTE: aquí se entregará la imagen a la pantalla.
void TapFot();   // 30DJ
GUEST_IMPORT(VdSwap) { TRACE_IMPORT("VdSwap"); TapFot(); TurnoFot();   /* 30EU */ LuzTurnoFot();   /* 30GG */ GpuWriteSwapPacket(ctx.r3.u32, ctx.r4.u32); }

// (el audio esta en kernel_audio.cpp)
