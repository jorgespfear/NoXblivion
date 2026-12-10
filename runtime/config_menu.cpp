// 29GS: ventana de configuracion. Sale al abrir el juego en la consola, antes de cargar nada (la llama EarlyConfig en
// switch_platform.cpp): el jugador elige distancias, sombras, resolucion..., y puede guardarlo (sdmc:/oblivion/ajustes.txt) o volver a
// los valores recomendados. Los ajustes guardados mandan sobre config.txt. OBLIVION_MENU=0 la quita (los guardados se aplican igual).
// Se ejecuta antes que los constructores globales: aqui no puede haber objetos globales con constructor.
// El nucleo (opciones, dibujo) no depende de la consola: tools/pruebas/menu_test.cpp lo prueba en el PC.
#include "config_menu.h"
#include "config_font.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>

namespace
{
constexpr int W = 1280, H = 720;
struct Str { const char* t[2]; };                                       // español, inglés
struct Choice { const char* id; Str label; const char* ini; };          // ini: "nombre=valor;..." del motor (vacio = como la Xbox)
struct Opt { const char* key; Str title, help1, help2; int n, rec, xbox, fast; Choice c[9]; };
enum { O_DIST, O_PEQ, O_SINT, O_SEXT, O_AGUA, O_RES, O_FSR, O_VSYNC, O_FPS, O_CONT, O_CPU, O_GPU, O_MEM, O_SHPRE, O_EXPC, O_ML, O_GL, O_VER, O_N };   // (desde O_VSYNC no cambian con el perfil)
constexpr Opt kOpt[O_N] = {
    {"distancia", {"Distancia de dibujado", "Draw distance"}, {"Hasta dónde se ven los objetos, los personajes y la hierba en el exterior.", "How far objects, characters and grass are drawn outdoors."},
     {"Más lejos = más bonito, pero menos fotogramas.", "Farther looks better but lowers the frame rate."}, 3, 0, 0, 0,
     {{"xbox", {"Xbox 360", "Xbox 360"}, ""},
      {"media", {"Media", "Medium"}, "fLODFadeOutMultObjects:LOD=10;fLODFadeOutMultActors:LOD=10;fGrassStartFadeDistance:Grass=3500;fGrassEndDistance:Grass=4500"},
      {"lejana", {"Lejana", "Far"}, "fLODFadeOutMultObjects:LOD=15;fLODFadeOutMultActors:LOD=15;fGrassStartFadeDistance:Grass=7000;fGrassEndDistance:Grass=8000"}}},
    {"pequenos", {"Objetos pequeños", "Small objects"}, {"Hasta dónde se ven vasos, platos, comida, botellas...", "How far cups, plates, food, bottles... are drawn."},
     {"Cerca gana fotogramas en tabernas y tiendas: los del fondo desaparecen.", "Near gains frames in taverns and shops: the farthest ones disappear."}, 4, 2, 2, 0,
     {{"cerca", {"Cerca", "Near"}, "fLODFadeOutMultItems:LOD=1.0"}, {"media", {"Media", "Medium"}, "fLODFadeOutMultItems:LOD=1.5"}, {"xbox", {"Xbox 360", "Xbox 360"}, ""}, {"lejos", {"Lejos", "Far"}, "fLODFadeOutMultItems:LOD=5.0"}}},
    {"sombras_int", {"Sombras en interiores", "Indoor shadows"}, {"Cuántos personajes tienen sombra a la vez en los interiores.", "How many characters cast a shadow at once indoors."},
     {"Cada sombra menos alivia el procesador y la gráfica.", "Each shadow less relieves the CPU and the GPU."}, 4, 1, 3, 0,
     {{"0", {"Ninguna", "None"}, "iActorShadowCountInt:Display=0"}, {"1", {"1 personaje", "1 character"}, "iActorShadowCountInt:Display=1"}, {"2", {"2 personajes", "2 characters"}, "iActorShadowCountInt:Display=2"}, {"xbox", {"4 (Xbox 360)", "4 (Xbox 360)"}, ""}}},
    {"sombras_ext", {"Sombras en exteriores", "Outdoor shadows"}, {"Cuántos personajes tienen sombra a la vez en el exterior.", "How many characters cast a shadow at once outdoors."}, {"", ""}, 3, 2, 2, 1,
     {{"0", {"Ninguna", "None"}, "iActorShadowCountExt:Display=0"}, {"1", {"1 personaje", "1 character"}, "iActorShadowCountExt:Display=1"}, {"xbox", {"2 (Xbox 360)", "2 (Xbox 360)"}, ""}}},
    {"agua", {"Reflejos del agua", "Water reflections"}, {"En la Xbox el agua refleja el cielo y el paisaje lejano.", "On Xbox, water reflects the sky and distant landscape."},   // 29HE
     {"Quitarlos alivia el procesador (unos 8 % en la ciudad) y la gráfica.", "Turning them off relieves the CPU (about 8 % in the city) and the GPU."}, 2, 0, 0, 1,
     {{"si", {"Activados (Xbox 360)", "On (Xbox 360)"}, ""}, {"no", {"Desactivados", "Off"}, "bUseWaterReflections:Water=0"}}},
    {"resolucion", {"Resolución 3D", "3D resolution"}, {"Dinámica: baja sola cuando la gráfica no llega y vuelve a subir después.", "Dynamic: drops when the GPU can't keep up and rises again later."},
     {"Los menús y textos siempre van a resolución completa.", "Menus and text are always full resolution."}, 4, 0, 2, 0,
     {{"din50", {"Dinámica 50-100 %", "Dynamic 50-100 %"}, ""}, {"din70", {"Dinámica 70-100 %", "Dynamic 70-100 %"}, ""}, {"100", {"Fija 100 % (Xbox 360)", "Fixed 100 % (Xbox 360)"}, ""}, {"75", {"Fija 75 %", "Fixed 75 %"}, ""}}},
    {"nitidez", {"Nitidez (FSR)", "Sharpness (FSR)"}, {"Realce de la imagen al ampliarla a la pantalla.", "Sharpening applied when scaling the image to the screen."}, {"", ""}, 4, 2, 2, 2,
     {{"no", {"Desactivada", "Off"}, ""}, {"suave", {"Suave", "Soft"}, ""}, {"normal", {"Normal", "Normal"}, ""}, {"fuerte", {"Fuerte", "Strong"}, ""}}},
    {"vsync", {"Sincronización vertical", "Vertical sync"}, {"Activada: cada imagen espera a la pantalla (movimiento más regular).", "On: every image waits for the screen (smoother pacing)."},
     {"Desactivada: sale la última imagen terminada, con algo menos de retardo.", "Off: always shows the newest finished image, slightly less delay."}, 2, 0, 0, 0,
     {{"si", {"Activada", "On"}, ""}, {"no", {"Desactivada", "Off"}, ""}}},
    {"fps", {"Límite de fotogramas", "Frame rate limit"}, {"Fotogramas por segundo como máximo. La pantalla de la consola es de 60 Hz.", "Maximum frames per second. The console screen runs at 60 Hz."},
     {"30 y 20 van exactos con la pantalla; los demás pueden dar algún tironcito.", "30 and 20 match the screen exactly; the others may show slight judder."}, 9, 0, 0, 0,
     {{"60", {"60 (máximo)", "60 (maximum)"}, ""}, {"55", {"55", "55"}, ""}, {"50", {"50", "50"}, ""}, {"45", {"45", "45"}, ""}, {"40", {"40", "40"}, ""}, {"35", {"35", "35"}, ""}, {"30", {"30 (Xbox 360)", "30 (Xbox 360)"}, ""}, {"25", {"25", "25"}, ""}, {"20", {"20", "20"}, ""}}},
    {"contador", {"Contador de fotogramas", "Frame rate counter"}, {"Muestra los fotogramas por segundo arriba a la izquierda.", "Shows the frames per second at the top left."}, {"", ""}, 2, 0, 0, 0,
     {{"no", {"Oculto", "Hidden"}, ""}, {"si", {"Visible", "Shown"}, ""}}},
    // 29IT: velocidad del procesador y de la grafica (switch_platform.cpp, ClockTick: OBLIVION_CPU_MHZ / OBLIVION_GPU_MHZ)
    {"procesador", {"Procesador", "CPU speed"},
     {"Velocidad del procesador mientras juegas. El juego va limitado sobre todo por el procesador.", "CPU speed while playing. The game is mostly limited by the CPU."},
     {"Más rápido = más fotogramas, pero más calor, ruido y gasto de batería. Recomendado: Normal.", "Faster = more frames, but more heat, fan noise and battery use. Recommended: Stock."}, 5, 0, 0, 0,
     {{"normal", {"Normal (1020 MHz)", "Stock (1020 MHz)"}, ""}, {"1224", {"1224 MHz", "1224 MHz"}, ""}, {"1428", {"1428 MHz", "1428 MHz"}, ""},
      {"1581", {"1581 MHz", "1581 MHz"}, ""}, {"1785", {"1785 MHz (máximo)", "1785 MHz (maximum)"}, ""}}},
    {"grafica", {"Gráfica en modo portátil", "GPU in handheld mode"},
     {"Velocidad de la gráfica sin la base. Las tres son modos oficiales de la consola.", "GPU speed when not docked. All three are official console modes."},
     {"En la base no cambia nada (ya va a 768 MHz). Más MHz = más fluidez pero más batería.", "Docked nothing changes (already 768 MHz). More MHz = smoother but more battery use."}, 3, 2, 2, 2,
     {{"307", {"307 MHz", "307 MHz"}, ""}, {"384", {"384 MHz", "384 MHz"}, ""}, {"460", {"460 MHz", "460 MHz"}, ""}}},
    // 29IW: memoria en portatil (OBLIVION_MEM_MHZ)
    {"memoria", {"Memoria en modo portátil", "Memory in handheld mode"},
     {"Velocidad de la memoria sin la base. 1600 MHz es la que usa la consola en la base.", "Memory speed when not docked. 1600 MHz is what the console uses docked."},
     {"Nunca la baja si la consola ya va más rápida (base u overclock). 1600 MHz gasta algo más de batería.", "Never lowered if the console already runs faster (docked or overclock). 1600 MHz uses a bit more battery."}, 2, 1, 1, 1,
     {{"1331", {"1331 MHz (normal)", "1331 MHz (stock)"}, ""}, {"1600", {"1600 MHz", "1600 MHz"}, ""}}},
    // 29IB: precompilar en segundo plano los shaders de pixeles del paquete del juego (29HZ, OBLIVION_SHPRE)
    {"precarga_shaders", {"Precargar shaders", "Preload shaders"},
     {"Prepara poco a poco, mientras juegas, los shaders del disco del juego (solo la primera vez).", "Prepares the game disc's shaders little by little while you play (first time only)."},
     {"Evita tirones al ver cosas nuevas. Desactivado: se preparan solo cuando hacen falta.", "Avoids stutters when new things appear. Off: they are prepared only when needed."}, 2, 0, 0, 0,
     {{"si", {"Activado", "On"}, ""}, {"no", {"Desactivado", "Off"}, ""}}},
    // 29HY: opcion experimental (fuera de los perfiles): el hilo ayudante de copias de vertices de la 29HS (OBLIVION_VBHILO)
    {"hilo_copias", {"Experimental: hilo de copias", "Experimental: copy thread"},
     {"Copia los vértices de los dibujos en un hilo aparte (tercer núcleo) para aliviar al hilo de la gráfica.", "Copies the vertices of each draw on a separate thread (third core) to relieve the GPU thread."},
     {"En las pruebas no ha dado más fotogramas y es nuevo: puede fallar. Si no sabes, desactivado.", "In tests it gave no extra frames and it is new: it may fail. If unsure, leave it off."}, 2, 0, 0, 0,
     {{"no", {"Desactivado", "Off"}, ""}, {"si", {"Activado", "On"}, ""}}},
    {"idioma_menu", {"Idioma / Language", "Language / Idioma"}, {"Sólo cambia esta ventana de configuración.", "Only changes this settings window."}, {"", ""}, 2, 1, 1, 1,
     {{"es", {"Español", "Español"}, ""}, {"en", {"English", "English"}, ""}}},
    {"idioma_juego", {"Idioma del juego", "Game language"}, {"Textos y voces del juego.", "Game text and voices."},
     {"Para añadir otro: copia sus ficheros en oblivion/idiomas/<nombre>.", "To add another one, copy its files to oblivion/idiomas/<name>."}, 1, 0, 0, 0,
     {{"disco", {"El del disco", "Disc language"}, ""}}},
    {"ventana", {"Mostrar esta ventana", "Show this window"}, {"Siempre al abrir el juego, o sólo si mantienes pulsado L mientras se abre.", "Every time the game starts, or only while holding L as it starts."}, {"", ""}, 2, 0, 0, 0,
     {{"siempre", {"Siempre", "Always"}, ""}, {"l", {"Sólo manteniendo L", "Only holding L"}, ""}}},
};
constexpr Str kPerf[4] = {{"Recomendado", "Recommended"}, {"Xbox 360 original", "Original Xbox 360"}, {"Más fotogramas", "More frames"}, {"Personalizado", "Custom"}};
// estado (datos simples, sin constructores)
int g_v[O_N]; int g_sel; bool g_dirty; const Str* g_msg; bool g_iniD;
char g_pk[7][40]; int g_nPk;   // idiomas del juego encontrados en la tarjeta (nombre de la carpeta)
constexpr Str kMsgRec = {"Valores recomendados puestos. Pulsa Y para guardarlos.", "Recommended values set. Press Y to save them."},
              kMsgOk = {"Guardado: se usará cada vez que abras el juego.", "Saved: it will be used every time you start the game."},
              kMsgErr = {"No se ha podido guardar en la tarjeta SD.", "Could not save to the SD card."};
// filas en pantalla: primero los idiomas (29GV: el de la ventana, en ingles por defecto), luego el perfil (-1) y el resto
constexpr int kRow[] = {O_ML, O_GL, -1, O_DIST, O_PEQ, O_SINT, O_SEXT, O_AGUA, O_RES, O_FSR, O_VSYNC, O_FPS, O_CPU, O_GPU, O_MEM, O_CONT, O_SHPRE, O_EXPC, O_VER};
constexpr int kRows = O_N + 1; static_assert(sizeof kRow / sizeof *kRow == kRows);
const char* L(const Str& s) { return s.t[g_v[O_ML] ? 1 : 0]; }
int OptN(int o) { return o == O_GL ? 1 + g_nPk : kOpt[o].n; }
const char* ChId(int o, int k) { return o == O_GL && k ? g_pk[k - 1] : kOpt[o].c[k].id; }
const char* ChLabel(int o, int k)
{
    if (o != O_GL || !k) return L(kOpt[o].c[k].label);
    static const char* const m[][2] = {{"ingles", "English"}, {"english", "English"}, {"frances", "Français"}, {"french", "Français"}, {"aleman", "Deutsch"}, {"german", "Deutsch"},
                                       {"italiano", "Italiano"}, {"italian", "Italiano"}, {"espanol", "Español"}, {"spanish", "Español"}};
    for (auto& e : m) if (!strcasecmp(g_pk[k - 1], e[0])) return e[1];
    return g_pk[k - 1];
}
int PerfVal(int p, int o) { return o >= O_VSYNC ? g_v[o] : p == 0 ? kOpt[o].rec : p == 1 ? kOpt[o].xbox : kOpt[o].fast; }
void SetPerf(int p) { for (int o = 0; o < O_N; o++) g_v[o] = PerfVal(p, o); }
int GetPerf() { for (int p = 0; p < 3; p++) { bool eq = true; for (int o = 0; o < O_N; o++) eq &= g_v[o] == PerfVal(p, o); if (eq) return p; } return 3; }
void Init() { if (!g_iniD) { g_iniD = true; for (int o = 0; o < O_N; o++) g_v[o] = kOpt[o].rec; } }
void Change(int row, int d)
{
    const int o = kRow[row];
    if (o < 0) { const int p = GetPerf(); SetPerf(p == 3 ? (d > 0 ? 0 : 2) : (p + d + 3) % 3); }
    else { int& v = g_v[o]; const int n = OptN(o); v = (v + d + n) % n; }
    g_dirty = true; g_msg = nullptr;
}

// ---- dibujo ----
uint32_t* P; int S;
constexpr uint32_t RGB(int r, int g, int b) { return 0xFF000000u | b << 16 | g << 8 | r; }
constexpr uint32_t kText = RGB(232, 220, 196), kGold = RGB(224, 186, 104), kDim = RGB(150, 136, 110), kSelBg = RGB(74, 55, 28), kLine = RGB(96, 76, 44), kBtn = RGB(52, 41, 26);
uint32_t Mix(uint32_t a, uint32_t b, int t) { uint32_t o = 0xFF000000u; for (int s = 0; s < 24; s += 8) { const int x = (a >> s) & 255, y = (b >> s) & 255; o |= (uint32_t)(x + (y - x) * t / 255) << s; } return o; }
void Rect(int x, int y, int w, int h, uint32_t c) { for (int j = std::max(0, y); j < std::min(H, y + h); j++) for (int i = std::max(0, x); i < std::min(W, x + w); i++) P[j * S + i] = c; }
void Frame(int x, int y, int w, int h, uint32_t c) { Rect(x, y, w, 2, c); Rect(x, y + h - 2, w, 2, c); Rect(x, y, 2, h, c); Rect(x + w - 2, y, 2, h, c); }
void Tri(int cx, int cy, int r, int dir, uint32_t c) { for (int i = 0; i < r; i++) { const int hh = (r - i) * 3 / 4; Rect(cx + dir * i - (dir < 0), cy - hh, 1, 2 * hh + 1, c); } }
const CfgGlyph* Glyph(const CfgFont& f, unsigned c) { for (int i = 0; i < f.n; i++) if (f.g[i].c == c) return &f.g[i]; return c == '?' ? nullptr : Glyph(f, '?'); }
unsigned Next(const char*& s) { const unsigned char c = (unsigned char)*s++; if (c < 0x80) return c; if ((c & 0xE0) == 0xC0 && *s) return ((c & 31) << 6) | ((unsigned char)*s++ & 63); while ((*s & 0xC0) == 0x80) s++; return '-'; }
int TextW(int fi, const char* s) { int w = 0; while (*s) if (const CfgGlyph* g = Glyph(kCfgFonts[fi], Next(s))) w += g->adv; return w; }
void Text(int fi, int x, int y, const char* s, uint32_t col)
{
    while (*s)
    {
        const CfgGlyph* g = Glyph(kCfgFonts[fi], Next(s)); if (!g) continue;
        for (int j = 0; j < g->h; j++) for (int i = 0; i < g->w; i++)
        {
            const int px = x + g->x + i, py = y + g->y + j, a = kCfgPix[g->off + j * g->w + i];
            if (a && px >= 0 && px < W && py >= 0 && py < H) P[py * S + px] = Mix(P[py * S + px], col, a);
        }
        x += g->adv;
    }
}
constexpr int kX = 110, kRW = 1060, kY0 = 90, kRH = 26, kVX = 640, kVW = 510;
struct Btn { int x, w, key; const char* letter; Str label; };
constexpr int kBY = 656, kBH = 48;
constexpr Btn kBtns[3] = {{110, 330, CFG_RESTABLECER, "X", {"Restablecer", "Reset"}}, {475, 330, CFG_GUARDAR, "Y", {"Guardar", "Save"}}, {840, 330, CFG_JUGAR, "+", {"Jugar", "Play"}}};
}  // namespace

bool CfgLoad(const char* path)
{
    Init();
    FILE* f = std::fopen(path, "r"); if (!f) return false;
    char l[128];
    while (std::fgets(l, sizeof l, f))
    {
        char* e = std::strchr(l, '='); if (!e || l[0] == '#') continue;
        *e++ = 0; e[std::strcspn(e, "\r\n ")] = 0;
        for (int o = 0; o < O_N; o++) if (!std::strcmp(l, kOpt[o].key)) for (int k = 0; k < OptN(o); k++) if (!std::strcmp(e, ChId(o, k))) g_v[o] = k;
    }
    std::fclose(f); g_dirty = false;
    if (GetPerf() == 3) { const int a = g_v[O_AGUA]; g_v[O_AGUA] = kOpt[O_AGUA].fast; if (GetPerf() != 2) g_v[O_AGUA] = a; }   // 29HE: ajustes de antes de la opcion del agua con el perfil "Mas fotogramas"
    return true;
}
bool CfgSave(const char* path)
{
    FILE* f = std::fopen(path, "w"); if (!f) return false;
    bool ok = std::fprintf(f, "# Ajustes de la ventana de configuracion (borra este fichero para volver a los recomendados)\n") > 0;
    for (int o = 0; o < O_N; o++) ok &= std::fprintf(f, "%s=%s\n", kOpt[o].key, ChId(o, g_v[o])) > 0;
    return std::fclose(f) == 0 && ok;
}
void CfgAddLang(const char* name) { if (g_nPk < 7 && std::strlen(name) < sizeof g_pk[0]) std::strcpy(g_pk[g_nPk++], name); }
bool CfgShowAlways() { Init(); return g_v[O_VER] == 0; }
void CfgApply()
{
    Init();
    char ini[1024]; ini[0] = 0;
    for (int o = 0; o < O_N; o++) if (const char* s = o == O_GL ? nullptr : kOpt[o].c[g_v[o]].ini; s && *s) { if (*ini) std::strcat(ini, ";"); std::strcat(ini, s); }
    setenv("OBLIVION_INI_MENU", ini, 1);
    const char* r = kOpt[O_RES].c[g_v[O_RES]].id;
    if (!std::strncmp(r, "din", 3)) { setenv("OBLIVION_ESCALA", "din", 1); setenv("OBLIVION_ESCALA_MIN", r + 3, 1); } else setenv("OBLIVION_ESCALA", r, 1);
    setenv("OBLIVION_DKVSYNC", g_v[O_VSYNC] ? "0" : "1", 1); setenv("OBLIVION_CONTADOR", g_v[O_CONT] ? "1" : "0", 1); setenv("OBLIVION_FPS", kOpt[O_FPS].c[g_v[O_FPS]].id, 1);
    char d[96]; std::snprintf(d, sizeof d, "sdmc:/oblivion/idiomas/%s", g_v[O_GL] ? g_pk[g_v[O_GL] - 1] : ""); setenv("OBLIVION_IDIOMA_DIR", g_v[O_GL] ? d : "", 1);
    static const char* const nit[4] = {"0.2", "0.8", "0.2", "0"};
    setenv("OBLIVION_VBHILO", g_v[O_EXPC] ? "1" : "0", 1);   // 29HY
    setenv("OBLIVION_SHPRE", g_v[O_SHPRE] ? "0" : "1", 1);   // 29IB
    setenv("OBLIVION_CPU_MHZ", g_v[O_CPU] ? kOpt[O_CPU].c[g_v[O_CPU]].id : "0", 1); setenv("OBLIVION_GPU_MHZ", kOpt[O_GPU].c[g_v[O_GPU]].id, 1);   // 29IT
    setenv("OBLIVION_MEM_MHZ", g_v[O_MEM] ? "1600" : "0", 1);   // 29IW
    setenv("OBLIVION_FSR", g_v[O_FSR] ? "1" : "0", 1); setenv("OBLIVION_FSR_NITIDEZ", nit[g_v[O_FSR]], 1);
}
void CfgText(char* out, int n)
{
    Init(); int k = std::snprintf(out, n, "[menu] perfil %s:", kPerf[GetPerf()].t[0]);
    for (int o = 0; o < O_N && k < n; o++) k += std::snprintf(out + k, n - k, " %s=%s", kOpt[o].key, ChId(o, g_v[o]));
    if (k < n) std::snprintf(out + k, n - k, "%s\n", g_dirty ? " (sin guardar)" : "");
}
bool CfgKey(int key, const char* path)
{
    Init();
    if (key & CFG_ARRIBA) g_sel = (g_sel + kRows - 1) % kRows;
    if (key & CFG_ABAJO) g_sel = (g_sel + 1) % kRows;
    if (key & CFG_IZQ) Change(g_sel, -1);
    if (key & CFG_DER) Change(g_sel, 1);
    if (key & CFG_RESTABLECER) { for (int o = 0; o < O_N; o++) if (o != O_ML && o != O_GL) g_v[o] = kOpt[o].rec; g_dirty = true; g_msg = &kMsgRec; }
    if (key & CFG_GUARDAR) { if (CfgSave(path)) { g_dirty = false; g_msg = &kMsgOk; } else g_msg = &kMsgErr; }
    return (key & CFG_JUGAR) != 0;
}
bool CfgTouch(int x, int y, const char* path)
{
    if (y >= kBY && y < kBY + kBH) for (const Btn& b : kBtns) if (x >= b.x && x < b.x + b.w) return CfgKey(b.key, path);
    if (x >= kX && x < kX + kRW && y >= kY0 && y < kY0 + kRows * kRH) { g_sel = (y - kY0) / kRH; if (x >= kVX) Change(g_sel, x < kVX + kVW / 2 ? -1 : 1); }
    return false;
}
void CfgDraw(uint32_t* px, int stride)
{
    Init(); P = px; S = stride;
    for (int y = 0; y < H; y++) { const uint32_t c = Mix(RGB(30, 23, 14), RGB(12, 9, 6), y * 255 / H); for (int x = 0; x < W; x++) P[y * S + x] = c; }
    Text(2, kX, 20, L({"Configuración", "Settings"}), kGold);
    const char* st = g_dirty ? L({"Cambios sin guardar", "Unsaved changes"}) : "";
    Text(0, kX + kRW - TextW(0, st), 40, st, kGold);
    Rect(kX, 84, kRW, 2, kLine);
    for (int r = 0; r < kRows; r++)
    {
        const int y = kY0 + r * kRH; const bool sel = r == g_sel; const int o = kRow[r];
        if (sel) { Rect(kX, y, kRW, kRH - 3, kSelBg); Frame(kX, y, kRW, kRH - 3, kGold); }
        Text(sel ? 1 : 0, kX + 22, y, o >= 0 ? L(kOpt[o].title) : L({"Perfil", "Profile"}), sel ? kGold : kText);
        const char* v = o >= 0 ? ChLabel(o, g_v[o]) : L(kPerf[GetPerf()]);
        Text(1, kVX + (kVW - TextW(1, v)) / 2, y, v, sel ? kGold : kText);
        Tri(kVX + 22, y + (kRH - 3) / 2, 14, -1, sel ? kGold : kLine); Tri(kVX + kVW - 22, y + (kRH - 3) / 2, 14, 1, sel ? kGold : kLine);
    }
    const int hy = kY0 + kRows * kRH + 6;
    const int so = kRow[g_sel];
    const char* h1 = so >= 0 ? L(kOpt[so].help1) : L({"Recomendado para la Switch, como la Xbox 360, o lo que da más fotogramas.", "Recommended for Switch, like the Xbox 360, or whatever gives more frames."});
    const char* h2 = g_msg ? L(*g_msg) : so >= 0 ? L(kOpt[so].help2) : L({"Si cambias cualquier opción suelta, pasa a Personalizado.", "Changing any single option switches to Custom."});
    Rect(kX, hy - 4, kRW, 2, kLine);
    Text(0, kX, hy + 6, h1, kDim); Text(g_msg ? 1 : 0, kX, hy + 36, h2, g_msg ? kGold : kDim);
    for (const Btn& b : kBtns)
    {
        const bool main = b.key == CFG_JUGAR;
        Rect(b.x, kBY, b.w, kBH, main ? kSelBg : kBtn); Frame(b.x, kBY, b.w, kBH, main ? kGold : kLine);
        const int w = TextW(1, b.letter) + 14 + TextW(0, L(b.label)), x = b.x + (b.w - w) / 2;
        Text(1, x, kBY + 11, b.letter, kGold); Text(0, x + TextW(1, b.letter) + 14, kBY + 11, L(b.label), kText);
    }
}

#ifdef __SWITCH__
#include <switch.h>
#include <dirent.h>
#include <string>
namespace { constexpr const char* kPath = "sdmc:/oblivion/ajustes.txt"; constexpr const char* kOrd = "sdmc:/oblivion/orden.txt"; }
// Devuelve lineas para el registro (aun no esta abierto).
std::string SwitchConfigMenu()
{
    if (DIR* d = opendir("sdmc:/oblivion/idiomas"))
    {   // 29GU: cada carpeta es un idioma del juego (ficheros de otro disco del jugador)
        while (dirent* e = readdir(d)) if (e->d_type == DT_DIR && e->d_name[0] != '.') CfgAddLang(e->d_name);
        closedir(d);
    }
    const bool had = CfgLoad(kPath);
    const char* em = std::getenv("OBLIVION_MENU"); const bool off = em && !std::atoi(em);
    char t[512]; std::string out;
    if (off) { if (had) { CfgApply(); CfgText(t, sizeof t); out = t; } return out; }
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad; padInitializeDefault(&pad); padUpdate(&pad);
    if (!CfgShowAlways())
    {   // un instante para que el sistema entregue el estado del mando
        bool l = false; for (int i = 0; i < 30 && !l; i++) { padUpdate(&pad); l = padGetButtons(&pad) & HidNpadButton_L; svcSleepThread(16000000ull); }
        if (!l) { CfgApply(); CfgText(t, sizeof t); return t; }
    }
    Framebuffer fb;
    if (R_FAILED(framebufferCreate(&fb, nwindowGetDefault(), 1280, 720, PIXEL_FORMAT_RGBA_8888, 2))) { CfgApply(); return "[menu] sin pantalla (framebufferCreate)\n"; }
    framebufferMakeLinear(&fb);
    hidInitializeTouchScreen();
    { if (FILE* f = fopen(kOrd, "w")) fclose(f); }
    bool play = false, touched = true; int rep = 0, lastDir = 0, fr = 0; u64 prevK = ~0ull;
    while (!play && appletMainLoop())
    {
        padUpdate(&pad);
        const u64 k = padGetButtons(&pad), dn = k & ~prevK; prevK = k;
        int key = 0;
        const HidAnalogStickState ls = padGetStickPos(&pad, 0);
        int dir = 0;
        if ((k & HidNpadButton_Up) || ls.y > 16000) dir = CFG_ARRIBA; else if ((k & HidNpadButton_Down) || ls.y < -16000) dir = CFG_ABAJO;
        else if ((k & HidNpadButton_Left) || ls.x < -16000) dir = CFG_IZQ; else if ((k & HidNpadButton_Right) || ls.x > 16000) dir = CFG_DER;
        if (dir != lastDir) { lastDir = dir; rep = 0; key |= dir; } else if (dir && ++rep > 24 && rep % 7 == 0) key |= dir;
        if (dn & HidNpadButton_A) key |= CFG_DER;
        if (dn & HidNpadButton_X) key |= CFG_RESTABLECER;
        if (dn & HidNpadButton_Y) key |= CFG_GUARDAR;
        if (dn & HidNpadButton_Plus) key |= CFG_JUGAR;
        play = CfgKey(key, kPath);
        HidTouchScreenState ts = {};
        if (hidGetTouchScreenStates(&ts, 1)) { if (ts.count && !touched) play |= CfgTouch(ts.touches[0].x, ts.touches[0].y, kPath); touched = ts.count > 0; }
        bool foto = false;
        if (++fr % 12 == 0)
        {   // ordenes desde el PC (pruebas): mismo fichero que en el juego
            char o[32] = {0}; if (FILE* f = fopen(kOrd, "r")) { if (!fgets(o, sizeof o, f)) o[0] = 0; fclose(f); }
            o[strcspn(o, "\r\n ")] = 0;
            if (o[0])
            {
                if (FILE* f = fopen(kOrd, "w")) fclose(f);
                static const struct { const char* n; int k; } m[] = {{"arriba", CFG_ARRIBA}, {"abajo", CFG_ABAJO}, {"izq", CFG_IZQ}, {"der", CFG_DER}, {"a", CFG_DER}, {"x", CFG_RESTABLECER}, {"y", CFG_GUARDAR}, {"start", CFG_JUGAR}};
                for (auto& e : m) if (!strcmp(o, e.n)) play |= CfgKey(e.k, kPath);
                foto = !strcmp(o, "foto");
            }
        }
        u32 st = 0; u32* px = (u32*)framebufferBegin(&fb, &st);
        CfgDraw(px, st / 4);
        if (foto) if (FILE* f = fopen("sdmc:/oblivion/captura_menu.ppm", "wb"))
        { fprintf(f, "P6\n1280 720\n255\n"); static u8 row[3840]; for (int y = 0; y < 720; y++) { for (int x = 0; x < 1280; x++) { const u32 q = px[y * (st / 4) + x]; row[3 * x] = q; row[3 * x + 1] = q >> 8; row[3 * x + 2] = q >> 16; } fwrite(row, 1, 3840, f); } fclose(f); }
        framebufferEnd(&fb);
    }
    // que el boton de jugar no llegue al juego
    for (int i = 0; i < 120; i++) { padUpdate(&pad); if (!padGetButtons(&pad)) break; svcSleepThread(16000000ull); }
    framebufferClose(&fb);
    if (!play) { [[noreturn]] void SwitchExitNow(const char*); SwitchExitNow("cerrado desde el menu HOME en la ventana de configuracion"); }   // 29HW
    CfgApply(); CfgText(t, sizeof t); out = t;
    return out;
}
#endif
