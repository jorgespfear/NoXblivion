// 29GS: ventana de configuracion al abrir el juego (ver config_menu.cpp)
#pragma once
#include <cstdint>
enum { CFG_ARRIBA = 1, CFG_ABAJO = 2, CFG_IZQ = 4, CFG_DER = 8, CFG_JUGAR = 16, CFG_GUARDAR = 32, CFG_RESTABLECER = 64, CFG_ACTUALIZAR = 128, CFG_ATRAS = 256 };   // 30ET: B, vuelve de la pagina de ajustes avanzados
bool CfgLoad(const char* path);          // lee los ajustes guardados (false: no hay; quedan los recomendados)
bool CfgSave(const char* path);
void CfgAddLang(const char* folder);      // un idioma del juego disponible (antes de CfgLoad)
bool CfgShowAlways();                    // false: solo manteniendo L al abrir
void CfgApply();                         // pasa los ajustes a las variables OBLIVION_*
bool CfgKey(int key, const char* path);  // una tecla; true = jugar
bool CfgTouch(int x, int y, const char* path);
int CfgPage();                           // 30ET: 0 principal, 1 ajustes avanzados
void CfgDraw(uint32_t* px, int stride);  // 1280x720, RGBA8888; stride en pixeles
void CfgText(char* out, int n);          // resumen para el registro
// actualizaciones (1.0.9)
struct UpdInfo;
bool CfgWantCheck();                     // el jugador deja buscar versiones nuevas en Internet
bool CfgUpdateAsked();                   // se ha pulsado "Actualizar" (se lee una vez)
void CfgSetNew(const UpdInfo* i);        // version mas nueva encontrada (nullptr: ninguna)
void CfgDrawUpdate(uint32_t* px, int stride, const char* ip, const char* code, int state, int pct, const char* ver);   // pantalla "Actualizar"
