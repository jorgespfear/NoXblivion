// 1.0.9: aviso de version nueva y pantalla "Actualizar" (switch_update.cpp)
#pragma once
#ifdef __SWITCH__
#include <switch.h>
struct UpdInfo;
bool NetOpen();                      // red con cuenta de usos (socketInitialize no se puede llamar dos veces)
void NetClose();
void UpdCheckStart();                // mira en un hilo si hay version nueva
const UpdInfo* UpdCheckNew();        // la version nueva, o nullptr
const char* UpdCheckMsg();           // linea para el registro
bool UpdScreen(Framebuffer* fb, PadState* pad, char* msg, int cap);
void CfgOrder(char* o, int cap);      // config_menu.cpp: orden del PC (pruebas) y foto de la pantalla
void CfgPhoto(const u32* px, int stride);
#endif
