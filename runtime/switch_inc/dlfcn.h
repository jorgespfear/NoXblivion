// Switch: no hay librerias dinamicas. dlopen/dlsym devuelven las funciones enlazadas de forma estatica (EGL, SDL2);
// ver switch_platform.cpp. Esta carpeta solo esta en la ruta de cabeceras de la compilacion de Switch.
#pragma once
#define RTLD_LAZY 1
#define RTLD_NOW 2
#define RTLD_GLOBAL 0x100
#define RTLD_LOCAL 0
#ifdef __cplusplus
extern "C" {
#endif
void* dlopen(const char* file, int mode);
void* dlsym(void* handle, const char* name);
int dlclose(void* handle);
char* dlerror(void);
#ifdef __cplusplus
}
#endif
