// Objetos de sincronización, esperas e hilos (xboxkrnl: Nt*/Ke*/Ex*/Ob*).
// Cada hilo del invitado es un hilo real del anfitrión con su propio contexto de CPU recompilado.
#include <string>
#include <set>
#include <span>
#include "kobj.h"

#include <pthread.h>
#ifdef __SWITCH__
#include <switch.h>
#endif
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <unordered_map>

std::mutex g_kobjMutex;
std::condition_variable g_kobjCv;
thread_local uint64_t t_waitTag = 0; thread_local uint32_t t_waitObj = 0;

static std::unordered_map<uint32_t, std::shared_ptr<KObj>> g_handles;
static std::unordered_map<uint32_t, std::shared_ptr<KObj>> g_guestObjs;
static std::unordered_map<KObj*, uint32_t> g_guestObjAddr;  // un solo puntero del invitado por objeto
static uint32_t g_nextHandle = 0x1000;
static std::atomic<uint32_t> g_nextThreadId{2};  // 1 = hilo principal
static thread_local uint32_t t_threadId = 1;

constexpr uint32_t STATUS_WAIT_0 = 0x00000000;

KObj::~KObj()
{
#ifdef __SWITCH__
    { void SwReadCacheDrop(int); if (fd >= 0) SwReadCacheDrop(fd); }   // 29FH
#endif
    if (fd >= 0) ::close(fd);
    if (deleteOnClose && !hostPath.empty()) ::unlink(hostPath.c_str());
}

uint32_t CurrentThreadId() { return t_threadId; }
void SetHostThreadId(uint32_t id) { t_threadId = id; }   // hilos del runtime que ejecutan codigo del juego (audio)

uint32_t HandleAdd(std::shared_ptr<KObj> obj)
{
    std::lock_guard<std::mutex> g(g_kobjMutex);
    uint32_t h = g_nextHandle;
    g_nextHandle += 4;
    g_handles[h] = std::move(obj);
    return h;
}

std::shared_ptr<KObj> HandleGet(uint32_t handle)
{
    std::lock_guard<std::mutex> g(g_kobjMutex);
    auto it = g_handles.find(handle);
    return it == g_handles.end() ? nullptr : it->second;
}

bool HandleClose(uint32_t handle)
{
    std::lock_guard<std::mutex> g(g_kobjMutex);
    return g_handles.erase(handle) != 0;
}

// DISPATCHER_HEADER: u8 Type, u8 Absolute, u8 Size, u8 Inserted, s32 SignalState, LIST_ENTRY WaitListHead
// Tipos: 0 = evento (reinicio manual), 1 = evento (automático), 2 = mutant, 5 = semáforo.
// 24BY: como Xenia (xobject.cc GetNativeObject). La XDK inicializa los eventos/semaforos del juego EN LINEA (sin llamada al
// kernel): solo vemos Set/Reset/Wait sobre una direccion. Antes el objeto se creaba la primera vez y se reutilizaba para siempre:
// si el juego reinicializaba la estructura (p. ej. el evento "trabajo terminado" de un trabajo reutilizado), seguia con el estado
// viejo y la espera no esperaba (hierba generada a medias por otro hilo -> franjas aleatorias). Ahora se guarda una firma en
// WaitListHead (+8 = firma, +12 = id): si el juego reinicializa la estructura, la firma desaparece y se crea un objeto nuevo
// desde la cabecera; ademas el estado (SignalState, +4) se sincroniza en ambos sentidos. OBLIVION_KOBJSIG=0 vuelve a lo anterior.
static const bool kObjSig = [] { const char* e = std::getenv("OBLIVION_KOBJSIG"); return !(e && std::atoi(e) == 0); }();
constexpr uint32_t kObjSignature = 0x4F424C4Eu;   // 'OBLN'
static uint32_t g_nativeIdCtr = 0;
static void SyncToGuest(KObj& o)
{
    if (!kObjSig || !o.guestAddr) return;
    if (o.type == KObj::Event) GStore32(o.guestAddr + 4, o.signaled ? 1u : 0u);
    else if (o.type == KObj::Semaphore) GStore32(o.guestAddr + 4, (uint32_t)o.count);
}
static void SyncFromGuest(KObj& o)
{
    if (!o.guestAddr) return;
    int32_t st = (int32_t)GLoad32(o.guestAddr + 4);
    if (o.type == KObj::Event) o.signaled = st != 0;
    else if (o.type == KObj::Semaphore) o.count = st;
}
std::shared_ptr<KObj> GuestObjectAt(uint32_t addr)
{
    std::lock_guard<std::mutex> g(g_kobjMutex);
    auto& slot = g_guestObjs[addr];
    if (slot && (!kObjSig || slot->stub)) return slot;
    if (slot && GLoad32(addr + 8) == kObjSignature && GLoad32(addr + 12) == slot->nativeId) { SyncFromGuest(*slot); return slot; }
    if (slot)
    {   // la estructura fue reinicializada por el juego: objeto nuevo
        static std::atomic<long> nRe{0}; long k = ++nRe;
        if (k <= 10 || k % 5000 == 0) std::fprintf(stderr, "[kobj] estructura %08X reinicializada por el juego (tipo %u, senal %d): objeto nuevo (#%ld)\n", addr, GLoad8(addr), (int)GLoad32(addr + 4), k);
    }

    auto o = std::make_shared<KObj>();
    uint8_t type = GLoad8(addr);
    int32_t state = (int32_t)GLoad32(addr + 4);
    switch (type)
    {
    case 0: o->type = KObj::Event;     o->manual = true;  o->signaled = state != 0; break;
    case 1: o->type = KObj::Event;     o->manual = false; o->signaled = state != 0; break;
    case 2: o->type = KObj::Mutant;    o->count = state; break;
    case 5: o->type = KObj::Semaphore; o->count = state; o->limit = (int32_t)GLoad32(addr + 0x10); break;
    default: o->type = KObj::Generic;  o->signaled = state != 0; break;
    }
    if (kObjSig && (o->type == KObj::Event || o->type == KObj::Semaphore || o->type == KObj::Mutant))
    {
        o->guestAddr = addr; o->nativeId = ++g_nativeIdCtr;
        GStore32(addr + 8, kObjSignature); GStore32(addr + 12, o->nativeId);
    }
    slot = o;
    return o;
}

// ---- Esperas ---------------------------------------------------------------------------------
// Debe llamarse con g_kobjMutex tomado.
static bool TryAcquire(KObj& o, uint32_t tid)
{
    switch (o.type)
    {
    case KObj::Event:
        if (!o.signaled) return false;
        if (!o.manual) { o.signaled = false; SyncToGuest(o); }
        return true;
    case KObj::Semaphore:
        if (o.count <= 0) return false;
        o.count--; SyncToGuest(o);
        return true;
    case KObj::Mutant:
        if (o.owner != 0 && o.owner != tid) return false;
        o.owner = tid;
        o.recursion++;
        return true;
    default:
        return o.signaled;  // hilos, ficheros: señalizados mientras dura el hecho que esperan
    }
}

// 29FP: avisos por objeto. Antes cada NtSetEvent/NtReleaseSemaphore hacia notify_all de una variable de condicion global: con el
// juego pasandose trabajo por un semaforo ~340 veces por segundo, se despertaban TODOS los hilos que esperaban cualquier cosa (hasta
// 12), se peleaban por g_kobjMutex y casi todos volvian a dormir (cerrojos ~2,2 % del hilo del juego). Ahora cada hilo espera en su
// propia variable de condicion, apuntada en los objetos que espera, y quien senala un objeto despierta solo a esos.
// 29HF: en el monticulo y sin liberar: con los avisos fuera del cerrojo, un aviso puede llegar justo despues de que el hilo termine
static thread_local KWaiter& t_waiter = *new KWaiter;
static const bool kAvisoFuera = [] { const char* e = std::getenv("OBLIVION_AVISOFUERA"); return !(e && std::atoi(e) == 0); }();
static const bool kEsperaPropia = [] { const char* e = std::getenv("OBLIVION_ESPERAPROPIA"); return !(e && std::atoi(e) == 0); }();
void KWaiter::Wake()
{
    if (kEsperaPropia) { std::lock_guard<std::mutex> g(m); sig = true; }
    cv.notify_one();
}
static thread_local int t_wakeDefer = 0;
static thread_local std::vector<KWaiter*> t_wakePend;
void KObjWake(KObj& o)
{
    if (kAvisoFuera && t_wakeDefer > 0) { t_wakePend.insert(t_wakePend.end(), o.waiters.begin(), o.waiters.end()); return; }
    for (auto* w : o.waiters) w->Wake();
}
KLockWake::KLockWake() : lk(g_kobjMutex) { t_wakeDefer++; }
KLockWake::~KLockWake()
{
    if (--t_wakeDefer > 0 || t_wakePend.empty()) return;   // (anidado: avisa el de fuera)
    KWaiter* ws[16]; size_t n = 0;
    for (auto* w : t_wakePend) { if (n == 16) break; if (std::find(ws, ws + n, w) == ws + n) ws[n++] = w; }
    const bool resto = t_wakePend.size() > n && n == 16;
    std::vector<KWaiter*> todos; if (resto) todos.swap(t_wakePend);
    t_wakePend.clear();
    lk.unlock();
    if (resto) { for (auto* w : todos) w->Wake(); return; }
    for (size_t i = 0; i < n; i++) ws[i]->Wake();
}

// timeoutPtr: puntero del invitado a LARGE_INTEGER (0 = infinito). < 0: relativo en unidades de 100 ns.
static uint32_t WaitFor(std::span<std::shared_ptr<KObj>> objs,   // 30EJ: antes un vector (pedia memoria en cada espera)
                        bool waitAll, uint32_t timeoutPtr)
{
    using clock = std::chrono::steady_clock;
    const uint32_t tid = t_threadId;
    const bool infinite = timeoutPtr == 0;
    int64_t t = infinite ? 0 : (int64_t)GLoad64(timeoutPtr);
    clock::time_point deadline = clock::now();
    if (!infinite && t < 0) deadline += std::chrono::nanoseconds((-t) * 100);

    std::unique_lock<std::mutex> lk(g_kobjMutex);
    struct Reg {   // se borra de las listas al salir (con el cerrojo aun tomado: se destruye antes que lk)
        std::span<std::shared_ptr<KObj>> objs; bool on = false;
        void Add() { if (on) return; on = true; for (auto& o : objs) o->waiters.push_back(&t_waiter); }
        ~Reg() { if (on) for (auto& o : objs) { auto& w = o->waiters; auto it = std::find(w.begin(), w.end(), &t_waiter); if (it != w.end()) w.erase(it); } }
    } reg{objs};
    for (;;)
    {
        if (waitAll)
        {
            bool all = true;
            for (auto& o : objs)
                if (!(o->type == KObj::Mutant ? (o->owner == 0 || o->owner == tid)
                      : o->type == KObj::Semaphore ? o->count > 0
                      : o->signaled)) { all = false; break; }
            if (all)
            {
                for (auto& o : objs) TryAcquire(*o, tid);
                return STATUS_WAIT_0;
            }
        }
        else
        {
            for (size_t i = 0; i < objs.size(); i++)
                if (TryAcquire(*objs[i], tid)) return STATUS_WAIT_0 + (uint32_t)i;
        }

        if (!infinite && (t >= 0 || clock::now() >= deadline))
            return STATUS_TIMEOUT;
        reg.Add();
        if (!kEsperaPropia)
        {
            if (infinite) t_waiter.cv.wait(lk);
            else          t_waiter.cv.wait_until(lk, deadline);
            continue;
        }
        KWaiter& w = t_waiter;
        { std::lock_guard<std::mutex> g(w.m); w.sig = false; }   // con g_kobjMutex tomado: un aviso posterior ya ve la marca a 0
        lk.unlock();
        {
            std::unique_lock<std::mutex> wl(w.m);
            if (infinite) w.cv.wait(wl, [&] { return w.sig; });
            else          w.cv.wait_until(wl, deadline, [&] { return w.sig; });
        }
        lk.lock();
    }
}

// 30FH (solo binario de tortura): quien usa un manejador. OBLIVION_OBJLOG=<hex> (10A8). Apunta cada (operacion, hilo, pila)
// distinto y guarda los ultimos 96 usos, que se vuelcan en un atasco (ObjLogVuelca, desde Vigilante)
#define OBJLOG(op, h, ...) do { } while (0)
#define OBJLOG_PTR(op, o) do { } while (0)
#define OBJLOG_NUEVO(op, h) do { } while (0)

// NTSTATUS KeWaitForSingleObject(void* object, reason, mode, alertable, LARGE_INTEGER* timeout)
GUEST_IMPORT(KeWaitForSingleObject)
{
    TRACE_IMPORT("KeWaitForSingleObject");
    std::vector<std::shared_ptr<KObj>> v{ GuestObjectAt(ctx.r3.u32) };
    uint32_t objAddr = ctx.r3.u32, timeoutPtr = ctx.r7.u32;
    OBJLOG_PTR("KeWait", v[0]);
    { WAIT_TAG(objAddr); ctx.r3.u64 = WaitFor(v, false, timeoutPtr); }
    static std::atomic<uint64_t> nw{0};
    uint64_t k = ++nw;
    if (k == 3000 || k == 300000)
    {
        std::fprintf(stderr, "[espera] KeWaitForSingleObject #%llu objeto=%08X tipo=%d senal=%d timeout=%08X (%lld) resultado=%08X\n",
                     (unsigned long long)k, objAddr, (int)v[0]->type, (int)v[0]->signaled, timeoutPtr,
                     timeoutPtr ? (long long)GLoad64(timeoutPtr) : 0ll, (unsigned)ctx.r3.u32);
        GuestDumpStack("KeWaitForSingleObject", ctx);
    }
}

// NTSTATUS NtWaitForSingleObjectEx(HANDLE h, mode, alertable, LARGE_INTEGER* timeout)
GUEST_IMPORT(NtWaitForSingleObjectEx)
{
    TRACE_IMPORT("NtWaitForSingleObjectEx");
    auto o = HandleGet(ctx.r3.u32);
    if (!o) { ctx.r3.u64 = STATUS_INVALID_PARAMETER; return; }
    WAIT_TAG(ctx.r3.u32);
    const uint32_t h = ctx.r3.u32, to = ctx.r6.u32; (void)h;
    OBJLOG("entra", h, to);
    ctx.r3.u64 = WaitFor(std::span<std::shared_ptr<KObj>>(&o, 1), false, to);
    OBJLOG("sale", h, to, (uint32_t)ctx.r3.u32);
}

// NTSTATUS NtWaitForMultipleObjectsEx(count, HANDLE* handles, waitType(0 = todos, 1 = cualquiera), mode, alertable, timeout)
GUEST_IMPORT(NtWaitForMultipleObjectsEx)
{
    TRACE_IMPORT("NtWaitForMultipleObjectsEx");
    uint32_t count = ctx.r3.u32, handles = ctx.r4.u32;
    std::vector<std::shared_ptr<KObj>> v;
    for (uint32_t i = 0; i < count; i++)
    {
        auto o = HandleGet(GLoad32(handles + i * 4));
        if (!o) { ctx.r3.u64 = STATUS_INVALID_PARAMETER; return; }
        v.push_back(o);
    }
    for (uint32_t i = 0; i < count; i++) OBJLOG("esperaM", GLoad32(handles + i * 4));
    WAIT_TAG(count == 0 ? 0u : GLoad32(handles));
    ctx.r3.u64 = WaitFor(v, ctx.r5.u32 == 0, ctx.r8.u32);
}

// ---- Eventos ---------------------------------------------------------------------------------
// NTSTATUS NtCreateEvent(HANDLE* h, OBJECT_ATTRIBUTES* attrs, EVENT_TYPE type(0 = manual, 1 = automático), BOOLEAN initial)
GUEST_IMPORT(NtCreateEvent)
{
    TRACE_IMPORT("NtCreateEvent");
    auto o = std::make_shared<KObj>();
    o->type = KObj::Event;
    o->manual = ctx.r5.u32 == 0;
    o->signaled = (ctx.r6.u32 & 0xFF) != 0;
    const uint32_t hn = HandleAdd(o); GStore32(ctx.r3.u32, hn);
    OBJLOG_NUEVO("crea", hn);
    ctx.r3.u64 = STATUS_SUCCESS;
}

// NTSTATUS NtSetEvent(HANDLE h, LONG* previousState)
GUEST_IMPORT(NtSetEvent)
{
    TRACE_IMPORT("NtSetEvent");
    auto o = HandleGet(ctx.r3.u32);
    if (!o) { ctx.r3.u64 = STATUS_INVALID_PARAMETER; return; }
    OBJLOG("suelta", ctx.r3.u32);
    { KLockWake g; if (ctx.r4.u32) GStore32(ctx.r4.u32, o->signaled); o->signaled = true; SyncToGuest(*o); KObjWake(*o); }
    ctx.r3.u64 = STATUS_SUCCESS;
}

// LONG KeSetEvent(KEVENT* e, LONG increment, BOOLEAN wait) -> estado anterior
GUEST_IMPORT(KeSetEvent)
{
    TRACE_IMPORT("KeSetEvent");
    auto o = GuestObjectAt(ctx.r3.u32);
    OBJLOG_PTR("KeSetEvent", o);
    uint32_t prev;
    { KLockWake g; prev = o->signaled; o->signaled = true; SyncToGuest(*o); KObjWake(*o); }
    ctx.r3.u64 = prev;
}

// LONG KeResetEvent(KEVENT* e) -> estado anterior
GUEST_IMPORT(KeResetEvent)
{
    TRACE_IMPORT("KeResetEvent");
    auto o = GuestObjectAt(ctx.r3.u32);
    OBJLOG_PTR("KeResetEvent", o);
    std::lock_guard<std::mutex> g(g_kobjMutex);
    ctx.r3.u64 = o->signaled;
    o->signaled = false;
    SyncToGuest(*o);
}

// ---- Semáforos y mutex ------------------------------------------------------------------------
// NTSTATUS NtCreateSemaphore(HANDLE* h, OBJECT_ATTRIBUTES* attrs, LONG initial, LONG maximum)
GUEST_IMPORT(NtCreateSemaphore)
{
    TRACE_IMPORT("NtCreateSemaphore");
    auto o = std::make_shared<KObj>();
    o->type = KObj::Semaphore;
    o->count = (int32_t)ctx.r5.u32;
    o->limit = (int32_t)ctx.r6.u32;
    const uint32_t hn = HandleAdd(o); GStore32(ctx.r3.u32, hn);
    OBJLOG_NUEVO("crea", hn);
    ctx.r3.u64 = STATUS_SUCCESS;
}

// NTSTATUS NtReleaseSemaphore(HANDLE h, LONG releaseCount, LONG* previousCount)
GUEST_IMPORT(NtReleaseSemaphore)
{
    OBJLOG("suelta", ctx.r3.u32);
    TRACE_IMPORT("NtReleaseSemaphore");
    auto o = HandleGet(ctx.r3.u32);
    if (!o) { ctx.r3.u64 = STATUS_INVALID_PARAMETER; return; }
    {
        KLockWake g;
        if (ctx.r5.u32) GStore32(ctx.r5.u32, (uint32_t)o->count);
        o->count = std::min<int64_t>((int64_t)o->count + (int32_t)ctx.r4.u32, o->limit);
        SyncToGuest(*o);
        KObjWake(*o);
    }
    ctx.r3.u64 = STATUS_SUCCESS;
}

// NTSTATUS NtCreateMutant(HANDLE* h, OBJECT_ATTRIBUTES* attrs, BOOLEAN initialOwner)
GUEST_IMPORT(NtCreateMutant)
{
    TRACE_IMPORT("NtCreateMutant");
    auto o = std::make_shared<KObj>();
    o->type = KObj::Mutant;
    if (ctx.r5.u32 & 0xFF) { o->owner = t_threadId; o->recursion = 1; }
    const uint32_t hn = HandleAdd(o); GStore32(ctx.r3.u32, hn);
    OBJLOG_NUEVO("crea", hn);
    ctx.r3.u64 = STATUS_SUCCESS;
}

// NTSTATUS NtReleaseMutant(HANDLE h, LONG* previousCount)
GUEST_IMPORT(NtReleaseMutant)
{
    OBJLOG("suelta", ctx.r3.u32);
    TRACE_IMPORT("NtReleaseMutant");
    auto o = HandleGet(ctx.r3.u32);
    if (!o) { ctx.r3.u64 = STATUS_INVALID_PARAMETER; return; }
    {
        KLockWake g;
        if (ctx.r4.u32) GStore32(ctx.r4.u32, (uint32_t)o->recursion);
        if (o->recursion > 0 && --o->recursion == 0) o->owner = 0;
        KObjWake(*o);
    }
    ctx.r3.u64 = STATUS_SUCCESS;
}

// ---- Manejadores y referencias ---------------------------------------------------------------
GUEST_IMPORT(NtClose)
{
    OBJLOG("cierra", ctx.r3.u32);
    TRACE_IMPORT("NtClose");
    // 23BG: los pseudo-manejadores (-1 proceso actual, -2 hilo actual) se "cierran" sin error. Al guardar partida el juego
    // cierra -1; el error quedaba como "ultimo error" (GetLastError) y el juego daba el guardado por fallido.
    if (ctx.r3.u32 == 0xFFFFFFFFu || ctx.r3.u32 == 0xFFFFFFFEu) { ctx.r3.u64 = STATUS_SUCCESS; return; }
    ctx.r3.u64 = HandleClose(ctx.r3.u32) ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

// NTSTATUS NtDuplicateObject(HANDLE source, HANDLE* target, DWORD options)
GUEST_IMPORT(NtDuplicateObject)
{
    OBJLOG("duplica", ctx.r3.u32);
    TRACE_IMPORT("NtDuplicateObject");
    auto o = HandleGet(ctx.r3.u32);
    if (!o) { ctx.r3.u64 = STATUS_INVALID_PARAMETER; return; }
    if (ctx.r4.u32) GStore32(ctx.r4.u32, HandleAdd(o));
    if (ctx.r5.u32 & 1) HandleClose(ctx.r3.u32);  // DUPLICATE_CLOSE_SOURCE
    ctx.r3.u64 = STATUS_SUCCESS;
}

// NTSTATUS ObReferenceObjectByHandle(HANDLE h, void* objectType, void** object)
// Se entrega un puntero del invitado con cabecera DISPATCHER_HEADER ligado al mismo objeto.
GUEST_IMPORT(ObReferenceObjectByHandle)
{
    OBJLOG("referencia", ctx.r3.u32);
    TRACE_IMPORT("ObReferenceObjectByHandle");
    auto o = HandleGet(ctx.r3.u32);
    if (!o) { ctx.r3.u64 = STATUS_INVALID_PARAMETER; return; }
    uint32_t addr;
    {
        std::lock_guard<std::mutex> g(g_kobjMutex);
        auto it = g_guestObjAddr.find(o.get());
        if (it != g_guestObjAddr.end()) addr = it->second;
        else
        {
            addr = KernelAlloc(0x40);
            static int nuevos = 0;
            if (++nuevos <= 20 || nuevos % 1000 == 0)
                std::fprintf(stderr, "[ob] objeto nuevo #%d handle=%08X tipo=%d obj=%p -> guest %08X\n", nuevos, ctx.r3.u32, (int)o->type, (void*)o.get(), addr);
            uint8_t type = o->type == KObj::Event ? (o->manual ? 0 : 1) : o->type == KObj::Mutant ? 2 : o->type == KObj::Semaphore ? 5 : 6;
            GStore8(addr, type);
            o->stub = true;
            g_guestObjs[addr] = o;
            g_guestObjAddr[o.get()] = addr;
        }
    }
    if (ctx.r5.u32) GStore32(ctx.r5.u32, addr);
    ctx.r3.u64 = STATUS_SUCCESS;
    static std::atomic<uint64_t> nr{0};
    uint64_t k = ++nr;
    if (k == 3000 || k == 300000) GuestDumpStack("ObReferenceObjectByHandle", ctx);
}

GUEST_IMPORT(ObDereferenceObject) { TRACE_IMPORT("ObDereferenceObject"); }

// ---- Hilos -----------------------------------------------------------------------------------
struct GuestThreadStart
{
    std::shared_ptr<KObj> obj;
    uint32_t entry, arg, xapi, stackBase, stackSize, id;
};

extern thread_local PPCContext* g_threadCtx;
void WatchdogRegister(uint32_t id, PPCContext* ctx);
void WatchdogUnregister(uint32_t id);

void InstallAltStack();
void GuestFpMode();
static thread_local std::shared_ptr<KObj> t_threadObj;   // objeto del hilo actual (para ExTerminateThread)
// Fin de un hilo del juego (al volver de su funcion o con ExTerminateThread): el vigilante deja de mirarlo y
// el objeto del hilo queda senalado (quien espere al hilo se despierta).
static void GuestThreadFinish(uint32_t id, const std::shared_ptr<KObj>& obj)
{
    WatchdogUnregister(id);
    {
        KLockWake g;
        obj->signaled = true;
        KObjWake(*obj);
    }
}
static void* GuestThreadMain(void* p)
{
    InstallAltStack();
    GuestFpMode();
#ifdef __SWITCH__
    {   // libnx crea los hilos en un solo nucleo: se reparten entre los 3 del juego (nucleo preferido rotando, puede ir a cualquiera)
        // 29FJ: nucleos 1 y 2 (el 0 queda para el hilo principal del juego); OBLIVION_NUCLEOS=libre vuelve a los 3
        void SwitchPinThread(int, const char*);
        char nm[24]; std::snprintf(nm, sizeof nm, "h%u-%X", static_cast<GuestThreadStart*>(p)->id, static_cast<GuestThreadStart*>(p)->entry);
        SwitchPinThread(2, nm);
        // 29DD: prioridad 59: el nucleo de Horizon solo reparte turnos (cada 10 ms) entre hilos de prioridad 59; con la de serie (44)
        // un hilo del juego que espera dando vueltas no deja correr a los demas de su nucleo y todo se queda parado.
        svcSetThreadPriority(CUR_THREAD_HANDLE, 59);
        // 29IP: los 3 hilos de trabajo del juego (8268EBA8, Havok/tareas) hacen trabajos que el hilo del juego reparte y luego espera
        // (sub_8268E828: medido en el PC con OBLIVION_ESPERAS=1; en la consola, 0,3-0,65 s de cada 10). Estaban en los nucleos 1 (hilo de
        // la GPU al 80-95 %) y 2, asi que corrian casi de uno en uno, y el nucleo 0 se quedaba parado mientras el juego esperaba.
        // Ahora pueden ir a los nucleos 0 y 2 con prioridad 60 (menos que el resto, 59): en el 0 solo corren cuando el hilo del juego
        // duerme (y este les quita el nucleo en cuanto despierta). 29IQ: la prioridad 60 no se puede (rc E001) y no dio mas fps:
        // desactivado de serie; OBLIVION_AYUDANTES=1 lo prueba.
        {
            void SwitchWorkerCores(); 
            if (static_cast<GuestThreadStart*>(p)->entry == 0x8268EBA8u) SwitchWorkerCores();
        }
    }
#endif
    std::unique_ptr<GuestThreadStart> s(static_cast<GuestThreadStart*>(p));
    t_threadId = s->id;

    // Los hilos creados "suspendidos" esperan a NtResumeThread.
    {
        std::unique_lock<std::mutex> lk(g_kobjMutex);
        g_kobjCv.wait(lk, [&] { return !s->obj->startSuspended; });
    }

    PPCContext ctx{};
    g_threadCtx = &ctx;
    t_threadObj = s->obj;
    WatchdogRegister(s->id, &ctx);
    ctx.fpscr.loadFromHost();
    ctx.r1.u64 = s->stackBase + s->stackSize - 0x100;
    ctx.r13.u64 = CreateThreadBlock(s->id, s->stackBase, s->stackSize);

    uint32_t target = s->xapi ? s->xapi : s->entry;
    if (s->xapi) { ctx.r3.u64 = s->entry; ctx.r4.u64 = s->arg; }
    else         { ctx.r3.u64 = s->arg; }
    ctx.lr = 0;
    (PPC_LOOKUP_FUNC(g_base, target))(ctx, g_base);
    GuestThreadFinish(s->id, s->obj);
#ifdef __SWITCH__
    { void SwitchThreadForget(); SwitchThreadForget(); }
#endif
    t_threadObj.reset();
    return nullptr;
}

// NTSTATUS ExCreateThread(HANDLE* h, uint32_t stackSize, uint32_t* threadId, void* xapiStartup,
//                         void* startAddress, void* startContext, uint32_t creationFlags)
GUEST_IMPORT(ExCreateThread)
{
    TRACE_IMPORT("ExCreateThread");
    // 23BJ: pila minima de 1 MB (antes 64 KB). Con las ratas un hilo de fisicas (Havok, sub_8273E210 recursivo) se salia de su
    // pila de 64 KB y el juego se cerraba de golpe. OBLIVION_MINSTACK=<KB> cambia el minimo.
    static const uint32_t kMinStack = [] { const char* e = std::getenv("OBLIVION_MINSTACK"); return e ? (uint32_t)std::atoi(e) * 1024u : 0x100000u; }();
    uint32_t pedido = ctx.r4.u32;
    uint32_t stackSize = pedido ? pedido : 0x10000;
    stackSize = (std::max(stackSize, std::max(kMinStack, 0x10000u)) + 0xFFF) & ~0xFFFu;
    std::fprintf(stderr, "[hilo] ExCreateThread entrada=%08X pila pedida=%u KB, asignada=%u KB\n", ctx.r7.u32, pedido / 1024, stackSize / 1024);
    uint32_t stackBase = GuestVirtualAlloc(stackSize, 0x10000);
    if (!stackBase) { ctx.r3.u64 = STATUS_NO_MEMORY; return; }

    auto obj = std::make_shared<KObj>();
    obj->type = KObj::Thread;
    obj->manual = true;
    obj->threadId = g_nextThreadId.fetch_add(1);
    obj->startSuspended = (ctx.r9.u32 & 1) != 0;

    auto* s = new GuestThreadStart{ obj, ctx.r7.u32, ctx.r8.u32, ctx.r6.u32, stackBase, stackSize, obj->threadId };
    if (ctx.r5.u32) GStore32(ctx.r5.u32, obj->threadId);
    if (ctx.r3.u32) GStore32(ctx.r3.u32, HandleAdd(obj));

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, HostStackSize(false));  // el código recompilado usa mucha pila de anfitrión
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t th;
    int rc = pthread_create(&th, &attr, GuestThreadMain, s);
    pthread_attr_destroy(&attr);
    if (rc != 0) { delete s; ctx.r3.u64 = STATUS_NO_MEMORY; return; }
    ctx.r3.u64 = STATUS_SUCCESS;
}

// void ExTerminateThread(NTSTATUS status)
GUEST_IMPORT(ExTerminateThread)
{
    TRACE_IMPORT("ExTerminateThread");
    // 22AL: antes se salia sin quitar el hilo del vigilante (que luego leia su pila ya liberada: fallo con -O2)
    if (t_threadObj) { GuestThreadFinish(t_threadId, t_threadObj); t_threadObj.reset(); }
    pthread_exit(nullptr);
}

// NTSTATUS NtResumeThread(HANDLE h, ULONG* previousSuspendCount)
GUEST_IMPORT(NtResumeThread)
{
    TRACE_IMPORT("NtResumeThread");
    auto o = HandleGet(ctx.r3.u32);
    if (!o) { ctx.r3.u64 = STATUS_INVALID_PARAMETER; return; }
    {
        std::lock_guard<std::mutex> g(g_kobjMutex);
        if (ctx.r4.u32) GStore32(ctx.r4.u32, o->startSuspended ? 1 : 0);
        o->startSuspended = false;
    }
    g_kobjCv.notify_all();
    ctx.r3.u64 = STATUS_SUCCESS;
}

// De momento no se detiene un hilo en marcha; se informa de que no estaba suspendido.
GUEST_IMPORT(NtSuspendThread)
{
    TRACE_IMPORT("NtSuspendThread");
    if (ctx.r4.u32) GStore32(ctx.r4.u32, 0);
    ctx.r3.u64 = STATUS_SUCCESS;
}

GUEST_IMPORT(KeSetAffinityThread)     { ctx.r3.u64 = 1; }  // afinidad anterior
GUEST_IMPORT(KeSetBasePriorityThread) { ctx.r3.u64 = 0; }  // prioridad anterior
GUEST_IMPORT(ExRegisterTitleTerminateNotification) { TRACE_IMPORT("ExRegisterTitleTerminateNotification"); }

#ifdef __SWITCH__
[[noreturn]] void SwitchExitNow(const char*);   // switch_platform.cpp (29HW)
#endif
GUEST_IMPORT(HalReturnToFirmware)
{
    std::fprintf(stderr, "\n[HalReturnToFirmware] el juego pidió salir al sistema\n");
#ifdef __SWITCH__
    SwitchExitNow("HalReturnToFirmware");   // 29HW: sin volver al cargador con hilos vivos
#else
    std::fflush(stderr); std::fflush(stdout); _exit(0);
#endif
}

GUEST_IMPORT(XamLoaderTerminateTitle)
{
    std::fprintf(stderr, "\n[XamLoaderTerminateTitle] el juego se cierra\n");
    std::fflush(stderr); std::fflush(stdout); _exit(0);
}
