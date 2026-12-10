// Objetos del kernel (eventos, semáforos, mutex, hilos, ficheros) y tabla de manejadores.
#pragma once
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "guest.h"

struct KObj
{
    enum Type { Event, Semaphore, Mutant, Thread, File, Generic } type = Generic;

    // Sincronización (protegido por g_kobjMutex)
    bool manual = false;     // evento de reinicio manual
    bool signaled = false;
    int32_t count = 0;       // semáforo
    int32_t limit = 0x7FFFFFFF;
    uint32_t owner = 0;      // mutant: id del hilo propietario
    int32_t recursion = 0;
    uint32_t guestAddr = 0;  // 24BY: estructura del juego (DISPATCHER_HEADER) a la que se refleja el estado
    uint32_t nativeId = 0;   // 24BY: id guardado en la estructura (firma) para detectar reinicializaciones
    bool stub = false;       // creado por ObReferenceObjectByHandle (no se rehace desde la memoria)
    std::vector<struct KWaiter*> waiters;   // 29FP: hilos esperando este objeto en WaitFor (protegido por g_kobjMutex)

    // Hilo
    uint32_t threadId = 0;
    bool startSuspended = false;
    bool started = false;

    // Fichero / directorio
    int fd = -1;
    bool isDir = false;
    std::string hostPath;
    uint64_t position = 0;
    std::vector<std::string> dirEntries;  // contenido enumerado (se rellena al primer NtQueryDirectoryFile)
    size_t dirIndex = 0;
    bool dirLoaded = false;
    std::string pattern;         // filtro de NtQueryDirectoryFile (comodines * y ?)
    bool deleteOnClose = false;

    ~KObj();
};

extern std::mutex g_kobjMutex;
extern std::condition_variable g_kobjCv;
// 29IN/29IO (medida): quien espera en el hilo del juego: direccion de vuelta (en el anfitrion) de la llamada a la funcion del nucleo,
// es decir, dentro de la funcion traducida del juego que espera (addr2line sobre el .elf), y el objeto esperado. El informe [sys] de
// la Switch lo usa en vez de la vuelta de libnx (siempre condvarWaitTimeout). (El lr del invitado no vale: en la compilacion
// optimizada no se actualiza en cada llamada.)
extern thread_local uint64_t t_waitTag; extern thread_local uint32_t t_waitObj;
struct WaitTagScope { WaitTagScope(uint64_t t, uint32_t o) { t_waitTag = t; t_waitObj = o; } ~WaitTagScope() { t_waitTag = 0; t_waitObj = 0; } };
extern thread_local uint64_t t_waitOuter;   // 29IP: llamador de WaitForSingleObject del juego (debug_hooks.cpp)
#define WAIT_TAG(obj) WaitTagScope wt_(t_waitOuter ? t_waitOuter : (uint64_t)__builtin_return_address(0), (obj))
// 29FP: con g_kobjMutex tomado, despierta solo a los hilos que esperan ESTE objeto (antes notify_all despertaba a todos)
void KObjWake(KObj& o);
// 29HF: g_kobjMutex tomado; los avisos de KObjWake se dan al soltarlo (antes se despertaba al otro hilo con el cerrojo aun tomado y
// chocaba con el: el hilo del juego dormia ~45 us en ese cerrojo ~300 veces por segundo). OBLIVION_AVISOFUERA=0 vuelve a avisar dentro.
// 29HH: cada hilo espera con SU cerrojo y su variable de condicion. Antes esperaba con g_kobjMutex, y el sistema se lo entrega al hilo
// despertado antes de que llegue a correr: al soltar los 3 hilos de Havok seguidos, el hilo del juego esperaba a que arrancara cada uno
// (~3000 veces por 10 s, hasta ~60-90 us). OBLIVION_ESPERAPROPIA=0 vuelve a esperar con g_kobjMutex.
struct KWaiter { std::mutex m; std::condition_variable cv; bool sig = false; void Wake(); };
struct KLockWake { std::unique_lock<std::mutex> lk; KLockWake(); ~KLockWake(); KLockWake(const KLockWake&) = delete; };

uint32_t HandleAdd(std::shared_ptr<KObj> obj);
std::shared_ptr<KObj> HandleGet(uint32_t handle);
bool HandleClose(uint32_t handle);
// Objeto asociado a una estructura (cabecera DISPATCHER_HEADER) del invitado; se crea al primer uso.
std::shared_ptr<KObj> GuestObjectAt(uint32_t guestAddr);

uint32_t CurrentThreadId();
