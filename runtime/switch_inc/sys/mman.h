// Switch: mmap minimo (solo para XenonUtils/memory_mapped_file: ficheros de solo lectura, se leen enteros a memoria).
// La memoria del juego NO usa esto (ver guest.cpp, memoria compartida de Horizon).
#pragma once
#include <sys/types.h>
#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define MAP_SHARED 1
#define MAP_PRIVATE 2
#define MAP_ANONYMOUS 0x20
#define MAP_FAILED ((void*)-1)
#ifdef __cplusplus
extern "C" {
#endif
void* mmap(void* addr, size_t len, int prot, int flags, int fd, off_t off);
int munmap(void* addr, size_t len);
#ifdef __cplusplus
}
#endif
