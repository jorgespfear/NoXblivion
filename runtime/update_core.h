// Actualizacion por la red local: lo que no depende de la consola (se prueba en el PC con tools/pruebas/update_test.cpp).
// La consola escucha SOLO mientras esta abierta la pantalla "Actualizar" y solo acepta un fichero de un PC que conozca su codigo.
// Protocolo (lineas de texto, puerto kUpdPort):
//   consola -> PC   NOXU1 <nonceC> <version>
//   PC -> consola   AUTH <nonceP> <hmac("pc" nonceC nonceP)>
//   consola -> PC   OK <hmac("consola" nonceC nonceP)>   |   NO
//   PC -> consola   MSG <tanto por ciento> <DOWNLOAD|BUILD|UPTODATE|ERROR>     (las veces que haga falta)
//   PC -> consola   FILE <bytes> <version> <sha256> <hmac("file" nonceC bytes version sha256)>  y despues los bytes
//   consola -> PC   DONE   |   FAIL <motivo>
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
constexpr int kUpdPort = 28770;
struct Sha256 { uint32_t h[8]; uint64_t n; uint8_t b[64]; void Init(); void Add(const void* p, size_t len); void End(uint8_t out[32]); };
void HmacSha256(const char* key, const char* msg, char hex[65]);
bool UpdNewer(const char* a, const char* b);                 // a es mas nueva que b ("1.0.10" > "1.0.9")
bool UpdVersionOk(const char* v);                            // solo cifras y puntos
struct UpdInfo { char ver[16]; char txt[2][200]; };          // txt: resumen en castellano / ingles
bool UpdParse(const char* text, UpdInfo& out);               // latest.txt (con o sin cabeceras HTTP delante)
void UpdMakeCode(const uint8_t rnd[8], char code[9]);        // 8 letras/cifras sin las que se confunden
bool UpdCodeOk(const char* code);
enum { UP_ESPERA, UP_CONECTADO, UP_DESCARGA, UP_GENERA, UP_RECIBE, UP_LISTO, UP_ALDIA, UP_E_PC, UP_E_CODIGO, UP_E_CORTE, UP_E_SD, UP_E_DATOS, UP_SINRED };
struct UpdStatus { std::atomic<int> state, pct; char ver[16]; };
int UpdListen(int port);                                     // -1 si no se puede
// Atiende conexiones hasta recibir una version (UP_LISTO) o hasta stop. rnd: 16 bytes al azar por conexion.
void UpdServe(int lfd, const char* code, const char* dest, const char* localVer, void (*rnd)(void*, size_t), UpdStatus& st, const std::atomic<bool>& stop);
