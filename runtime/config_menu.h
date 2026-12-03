// 29GS: ventana de configuracion al abrir el juego (ver config_menu.cpp)
#pragma once
#include <cstdint>
enum { CFG_ARRIBA = 1, CFG_ABAJO = 2, CFG_IZQ = 4, CFG_DER = 8, CFG_JUGAR = 16, CFG_GUARDAR = 32, CFG_RESTABLECER = 64 };
bool CfgLoad(const char* path);          // lee los ajustes guardados (false: no hay; quedan los recomendados)
bool CfgSave(const char* path);
void CfgAddLang(const char* folder);      // un idioma del juego disponible (antes de CfgLoad)
bool CfgShowAlways();                    // false: solo manteniendo L al abrir
void CfgApply();                         // pasa los ajustes a las variables OBLIVION_*
bool CfgKey(int key, const char* path);  // una tecla; true = jugar
bool CfgTouch(int x, int y, const char* path);
void CfgDraw(uint32_t* px, int stride);  // 1280x720, RGBA8888; stride en pixeles
void CfgText(char* out, int n);          // resumen para el registro
