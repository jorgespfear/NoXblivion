// Compilador de shaders de deko3d (uam, de devkitPro: frontal GLSL de Mesa + nv50_ir de nouveau) dentro del programa de Switch.
// La libreria se construye con tools/build_uam_switch.sh (fuente oficial + patches/uam-dksh-memoria.patch). uam NO es seguro con
// varios hilos a la vez: se llama siempre desde el mismo hilo (o con un cerrojo).
#pragma once
#include <string>
#include <vector>
// stage: 0 = vertices, 4 = pixeles (como pipeline_stage de uam). Devuelve true y el binario DKSH en `out`.
bool UamCompile(int stage, const char* glsl, std::vector<unsigned char>& out);
