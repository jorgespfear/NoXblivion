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
    std::vector<std::condition_variable*> waiters;   // 29FP: hilos esperando este objeto en WaitFor (protegido por g_kobjMutex)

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
// 29FP: con g_kobjMutex tomado, despierta solo a los hilos que esperan ESTE objeto (antes notify_all despertaba a todos)
void KObjWake(KObj& o);

uint32_t HandleAdd(std::shared_ptr<KObj> obj);
std::shared_ptr<KObj> HandleGet(uint32_t handle);
bool HandleClose(uint32_t handle);
// Objeto asociado a una estructura (cabecera DISPATCHER_HEADER) del invitado; se crea al primer uso.
std::shared_ptr<KObj> GuestObjectAt(uint32_t guestAddr);

uint32_t CurrentThreadId();
