// 29GS: ventana de configuracion. Sale al abrir el juego en la consola, antes de cargar nada (la llama EarlyConfig en
// switch_platform.cpp): el jugador elige distancias, sombras, resolucion..., y puede guardarlo (sdmc:/oblivion/ajustes.txt) o volver a
// los valores recomendados. Los ajustes guardados mandan sobre config.txt. OBLIVION_MENU=0 la quita (los guardados se aplican igual).
// Se ejecuta antes que los constructores globales: aqui no puede haber objetos globales con constructor.
// El nucleo (opciones, dibujo) no depende de la consola.
#include "config_menu.h"
#include "config_font.h"
#include "update_core.h"
#include "version.h"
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
struct Opt { const char* key; Str title, help1, help2; int n, rec; Choice c[9]; };   // rec: de serie (los perfiles: kPerfiles)
enum { O_DIST, O_PEQ, O_SINT, O_SEXT, O_AGUA, O_RES, O_FSR, O_VSYNC, O_OUT, O_FPS, O_CONT, O_CPU, O_GPU, O_MEM, O_SHPRE, O_TAP, O_CAJA, O_AGUAV, O_RITMO, O_REFL, O_MONTES, O_AGUAT, O_LEJ, O_FUERA, O_CARAS, O_ARB, O_OLAS, O_SOMB, O_LUCT, O_REST, O_REP, O_GLIG, O_EXPC, O_DOS, O_SONH, O_ML, O_GL, O_VER, O_ACT, O_N };   // (desde O_VSYNC no cambian con el perfil)
constexpr Opt kOpt[O_N] = {
    {"distancia", {"Distancia de dibujado", "Draw distance"}, {"Hasta dónde se ven los objetos, los personajes y la hierba en el exterior.", "How far objects, characters and grass are drawn outdoors."},
     {"Más lejos = más bonito, pero menos fotogramas.", "Farther looks better but lowers the frame rate."}, 3, 0,
     {{"xbox", {"Xbox 360", "Xbox 360"}, ""},
      {"media", {"Media", "Medium"}, "fLODFadeOutMultObjects:LOD=10;fLODFadeOutMultActors:LOD=10;fGrassStartFadeDistance:Grass=3500;fGrassEndDistance:Grass=4500"},
      {"lejana", {"Lejana", "Far"}, "fLODFadeOutMultObjects:LOD=15;fLODFadeOutMultActors:LOD=15;fGrassStartFadeDistance:Grass=7000;fGrassEndDistance:Grass=8000"}}},
    {"pequenos", {"Objetos pequeños", "Small objects"}, {"Hasta dónde se ven vasos, platos, comida, botellas...", "How far cups, plates, food, bottles... are drawn."},
     {"Cerca gana fotogramas en tabernas y tiendas: los del fondo desaparecen.", "Near gains frames in taverns and shops: the farthest ones disappear."}, 4, 2,
     {{"cerca", {"Cerca", "Near"}, "fLODFadeOutMultItems:LOD=1.0"}, {"media", {"Media", "Medium"}, "fLODFadeOutMultItems:LOD=1.5"}, {"xbox", {"Xbox 360", "Xbox 360"}, ""}, {"lejos", {"Lejos", "Far"}, "fLODFadeOutMultItems:LOD=5.0"}}},
    {"sombras_int", {"Sombras en interiores", "Indoor shadows"}, {"Cuántos personajes tienen sombra a la vez en los interiores.", "How many characters cast a shadow at once indoors."},
     {"Cada sombra menos alivia el procesador y la gráfica.", "Each shadow less relieves the CPU and the GPU."}, 6, 1,   // 30DW: 6 y 8, mas que la Xbox
     {{"0", {"Ninguna", "None"}, "iActorShadowCountInt:Display=0"}, {"1", {"1 personaje", "1 character"}, "iActorShadowCountInt:Display=1"}, {"2", {"2 personajes", "2 characters"}, "iActorShadowCountInt:Display=2"}, {"xbox", {"4 (Xbox 360)", "4 (Xbox 360)"}, ""},
      {"6", {"6 personajes", "6 characters"}, "iActorShadowCountInt:Display=6"}, {"8", {"8 personajes", "8 characters"}, "iActorShadowCountInt:Display=8"}}},
    {"sombras_ext", {"Sombras en exteriores", "Outdoor shadows"}, {"Cuántos personajes tienen sombra a la vez en el exterior.", "How many characters cast a shadow at once outdoors."},
     {"Con más de 2, casi todos los cercanos tienen sombra, pero baja los fotogramas donde hay gente.", "Above 2, nearly everyone close by has a shadow, but crowded places lose frames."}, 6, 2,
     {{"0", {"Ninguna", "None"}, "iActorShadowCountExt:Display=0"}, {"1", {"1 personaje", "1 character"}, "iActorShadowCountExt:Display=1"}, {"xbox", {"2 (Xbox 360)", "2 (Xbox 360)"}, ""},
      {"4", {"4 personajes", "4 characters"}, "iActorShadowCountExt:Display=4"}, {"6", {"6 personajes", "6 characters"}, "iActorShadowCountExt:Display=6"}, {"8", {"8 personajes", "8 characters"}, "iActorShadowCountExt:Display=8"}}},
    {"agua", {"Reflejos del agua", "Water reflections"}, {"En la Xbox el agua refleja el cielo y el paisaje lejano.", "On Xbox, water reflects the sky and distant landscape."},   // 29HE
     {"Quitarlos alivia el procesador (unos 8 % en la ciudad) y la gráfica.", "Turning them off relieves the CPU (about 8 % in the city) and the GPU."}, 2, 0,
     {{"si", {"Activados (Xbox 360)", "On (Xbox 360)"}, ""}, {"no", {"Desactivados", "Off"}, "bUseWaterReflections:Water=0"}}},
    {"resolucion", {"Resolución 3D", "3D resolution"}, {"Dinámica: baja sola cuando la gráfica no llega y vuelve a subir después.", "Dynamic: drops when the GPU can't keep up and rises again later."},
     {"Los menús y textos siempre van a resolución completa.", "Menus and text are always full resolution."}, 4, 0,
     {{"din50", {"Dinámica 50-100 %", "Dynamic 50-100 %"}, ""}, {"din70", {"Dinámica 70-100 %", "Dynamic 70-100 %"}, ""}, {"100", {"Fija 100 % (Xbox 360)", "Fixed 100 % (Xbox 360)"}, ""}, {"75", {"Fija 75 %", "Fixed 75 %"}, ""}}},
    {"nitidez", {"Nitidez (FSR)", "Sharpness (FSR)"}, {"Realce de la imagen al ampliarla a la pantalla.", "Sharpening applied when scaling the image to the screen."}, {"", ""}, 4, 2,
     {{"no", {"Desactivada", "Off"}, ""}, {"suave", {"Suave", "Soft"}, ""}, {"normal", {"Normal", "Normal"}, ""}, {"fuerte", {"Fuerte", "Strong"}, ""}}},
    {"vsync", {"Sincronización vertical", "Vertical sync"}, {"Activada: cada imagen espera a la pantalla (movimiento más regular).", "On: every image waits for the screen (smoother pacing)."},
     {"Desactivada: sale la última imagen terminada, con algo menos de retardo.", "Off: always shows the newest finished image, slightly less delay."}, 2, 0,
     {{"si", {"Activada", "On"}, ""}, {"no", {"Desactivada", "Off"}, ""}}},
    // 30AW: resolucion de salida (OBLIVION_SALIDA). Fuera de los perfiles.
    {"salida", {"Resolución de pantalla", "Screen resolution"},
     {"720p es la de la Xbox 360. 1080p se ve más nítido en la tele, pero da menos fotogramas.", "720p is the Xbox 360 one. 1080p looks sharper on the TV but lowers the frame rate."},
     {"Automática: 720p en portátil y 1080p en la base; cambia sola mientras juegas.", "Automatic: 720p in handheld and 1080p when docked; it switches while you play."}, 3, 0,
     {{"720", {"720p (Xbox 360)", "720p (Xbox 360)"}, ""}, {"1080", {"1080p", "1080p"}, ""}, {"auto", {"Automática (720p / 1080p)", "Automatic (720p / 1080p)"}, ""}}},
    {"fps", {"Límite de fotogramas", "Frame rate limit"}, {"Fotogramas por segundo como máximo. La pantalla de la consola es de 60 Hz.", "Maximum frames per second. The console screen runs at 60 Hz."},
     {"30 y 20 van exactos con la pantalla; los demás pueden dar algún tironcito.", "30 and 20 match the screen exactly; the others may show slight judder."}, 9, 8,   // 30FN: de menos a mas: la derecha sube; de serie, 60
     {{"20", {"20", "20"}, ""}, {"25", {"25", "25"}, ""}, {"30", {"30 (Xbox 360)", "30 (Xbox 360)"}, ""}, {"35", {"35", "35"}, ""}, {"40", {"40", "40"}, ""}, {"45", {"45", "45"}, ""}, {"50", {"50", "50"}, ""}, {"55", {"55", "55"}, ""}, {"60", {"60 (máximo)", "60 (maximum)"}, ""}}},
    {"contador", {"Contador de fotogramas", "Frame rate counter"}, {"Muestra los fotogramas por segundo arriba a la izquierda.", "Shows the frames per second at the top left."}, {"", ""}, 2, 0,
     {{"no", {"Oculto", "Hidden"}, ""}, {"si", {"Visible", "Shown"}, ""}}},
    // 29IT: velocidad del procesador y de la grafica (switch_platform.cpp, ClockTick: OBLIVION_CPU_MHZ / OBLIVION_GPU_MHZ)
    {"procesador", {"Procesador", "CPU speed"},
     {"Velocidad del procesador mientras juegas. No se aplica si la consola ya tiene overclock.", "CPU speed while playing: the main limit. Not applied if the console is already overclocked."},
     {"Más rápido = más fotogramas, pero más calor, ruido y gasto de batería. Recomendado: Normal.", "Faster = more frames, but more heat, fan noise and battery use. Recommended: Stock."}, 5, 0,
     {{"normal", {"Normal (1020 MHz)", "Stock (1020 MHz)"}, ""}, {"1224", {"1224 MHz", "1224 MHz"}, ""}, {"1428", {"1428 MHz", "1428 MHz"}, ""},
      {"1581", {"1581 MHz", "1581 MHz"}, ""}, {"1785", {"1785 MHz (máximo)", "1785 MHz (maximum)"}, ""}}},
    {"grafica", {"Gráfica en modo portátil", "GPU in handheld mode"},
     {"Velocidad oficial de la gráfica sin la base. No se aplica si la consola ya tiene overclock.", "Official GPU speed when not docked. Not applied if the console is already overclocked."},
     {"En la base no cambia nada (ya va a 768 MHz). Más MHz = más fluidez pero más batería.", "Docked nothing changes (already 768 MHz). More MHz = smoother but more battery use."}, 3, 2,
     {{"307", {"307 MHz", "307 MHz"}, ""}, {"384", {"384 MHz", "384 MHz"}, ""}, {"460", {"460 MHz", "460 MHz"}, ""}}},
    // 29IW: memoria en portatil (OBLIVION_MEM_MHZ)
    {"memoria", {"Memoria en modo portátil", "Memory in handheld mode"},
     {"Velocidad de la memoria sin la base. 1600 MHz es la que usa la consola en la base.", "Memory speed when not docked. 1600 MHz is what the console uses docked."},
     {"No se aplica si la consola ya va más rápida (base u overclock). 1600 MHz gasta algo más de batería.", "Not applied if the console already runs faster (docked or overclock). 1600 MHz uses a bit more battery."}, 2, 1,
     {{"1331", {"1331 MHz (normal)", "1331 MHz (stock)"}, ""}, {"1600", {"1600 MHz", "1600 MHz"}, ""}}},
    // 29IB: precompilar en segundo plano los shaders de pixeles del paquete del juego (29HZ, OBLIVION_SHPRE)
    {"precarga_shaders", {"Precargar shaders", "Preload shaders"},
     {"Prepara los shaders del disco en menús y cargas, y muy poco a poco al jugar (solo la primera vez).", "Prepares the disc's shaders in menus and loading screens, and slowly while playing (first time only)."},   // 30DI
     {"Evita tirones al ver cosas nuevas. Desactivado: se preparan solo cuando hacen falta.", "Avoids stutters when new things appear. Off: they are prepared only when needed."}, 2, 0,
     {{"si", {"Activado", "On"}, ""}, {"no", {"Desactivado", "Off"}, ""}}},
    // 30DJ / 30DH: los dos ahorros del hilo del juego (OBLIVION_TAPADOS, OBLIVION_MITAD). Fuera de los perfiles
    {"saltar_tapados", {"Saltar objetos tapados", "Skip hidden objects"},
     {"No prepara lo que queda detrás de paredes y otros objetos. En las pruebas, unos 5 fps más en la ciudad.", "Skips what is behind walls and other objects. In tests, about 5 more fps in the city."},
     {"Si ves que algo aparece tarde al moverte, desactívalo.", "If something shows up late when you move, turn it off."}, 2, 0,
     {{"si", {"Activado", "On"}, ""}, {"no", {"Desactivado", "Off"}, ""}}},
    // 30GI: quitar lo que cae fuera de la vista con la caja exacta (OBLIVION_CAJA_VISTA). Fuera de los perfiles: la imagen es la misma
    {"caja_vista", {"Descartar lo que queda fuera de la vista", "Skip what is out of view"},
     {"Al girar no dibuja lo que no llega a verse en la pantalla ni lo que la antorcha no alumbra.", "While turning, skips what never reaches the screen or what the torch doesn't light."},
     {"Necesita «Saltar objetos tapados». Si algo desaparece en un borde, desactívalo.", "Needs \"Skip hidden objects\". If something vanishes at an edge, turn it off."}, 2, 0,
     {{"si", {"Activado", "On"}, ""}, {"no", {"Desactivado", "Off"}, ""}}},
    // 30GL: pintar el reflejo del agua solo cuando el agua se ve (OBLIVION_AGUA_VISTA)
    {"agua_vista", {"Reflejo del agua solo si se ve", "Water reflection only when visible"},
     {"No pinta el reflejo cuando no hay agua en pantalla. Más fps en la ciudad.", "Skips the reflection when no water is on screen. More fps in the city."},
     {"Si el agua refleja algo viejo al asomarte, desactívalo.", "If water shows a stale reflection when it comes into view, turn it off."}, 2, 0,
     {{"si", {"Activado", "On"}, ""}, {"no", {"Desactivado", "Off"}, ""}}},
    // 30GZ: recuperar el ritmo tras una imagen lenta (OBLIVION_RITMO_DEUDA). Fuera de los perfiles
    {"ritmo", {"Recuperar el ritmo", "Catch up after slow frames"},
     {"Tras una imagen lenta, las siguientes van más deprisa para no perder fluidez.", "After a slow frame, the next ones run faster to keep things smooth."},
     {"Solo a 60 fps con sincronización vertical. Si notas el mando con retraso, desactívalo.", "Only at 60 fps with vertical sync. If the controls feel delayed, turn it off."}, 2, 0,
     {{"si", {"Activado", "On"}, ""}, {"no", {"Desactivado", "Off"}, ""}}},
    // 30HB: reflejo del agua mas ligero (OBLIVION_REFLEJO_MIN y OBLIVION_REFLEJO_CAPAS)
    {"reflejo_ligero", {"Reflejo del agua simplificado", "Simplified water reflection"},
     {"El reflejo no pinta lo diminuto, la niebla ni las capas del suelo. Más fps cerca del agua.", "The reflection skips tiny things, fog and ground layers. More fps near water."},
     {"Si ves que en el agua faltan cosas o el suelo reflejado cambia, desactívalo.", "If things are missing in the water or the reflected ground looks different, turn it off."}, 2, 0,
     {{"si", {"Activado", "On"}, ""}, {"no", {"Desactivado", "Off"}, ""}}},
    // 30HD: montanas lejanas con menos triangulos (OBLIVION_MONTES y OBLIVION_MONTES_REFLEJO)
    {"montes", {"Montañas lejanas simplificadas", "Simplified distant mountains"},
     {"Las montañas del fondo y su reflejo se dibujan con menos triángulos. Más fps en campo abierto.", "Far mountains and their reflection are drawn with fewer triangles. More fps outdoors."},
     {"Si ves que el relieve lejano cambia de forma o asoma donde no debe, desactívalo.", "If distant terrain changes shape or pokes through, turn it off."}, 2, 0,
     {{"si", {"Activado", "On"}, ""}, {"no", {"Desactivado", "Off"}, ""}}},
    // 30HF: con agua a la vista y la camara casi quieta, el reflejo una imagen si y otra no (OBLIVION_AGUA_TURNO)
    {"reflejo_turno", {"Reflejo del agua por turnos", "Alternate water reflection"},
     {"Si la cámara casi no gira, el reflejo se actualiza a 30 por segundo. Más fps junto al agua.", "While the camera barely turns, the reflection updates at 30 per second. More fps near water."},
     {"Si ves que el reflejo tiembla o va por detrás, desactívalo.", "If the reflection shakes or lags behind, turn it off."}, 2, 0,
     {{"si", {"Activado", "On"}, ""}, {"no", {"Desactivado", "Off"}, ""}}},
    // 30ET: pagina de ajustes avanzados. De serie, como ya iba el juego
    {"lejanos_mitad", {"Personajes lejanos", "Distant characters"},
     {"A media velocidad, los lejanos y los que no ves se actualizan menos veces, sin andar más despacio.", "At half rate, distant and unseen characters are updated less often, without walking slower."},
     {"Desde más cerca: también a unos 13 m. Alivia más donde hay gente; pueden verse menos fluidos.", "From closer: about 13 m away too. Helps more in crowds; they may look less smooth."}, 3, 0,
     {{"mitad", {"Media velocidad", "Half rate"}, ""}, {"todos", {"Velocidad completa (Xbox 360)", "Full rate (Xbox 360)"}, ""},
      {"cerca", {"Media velocidad desde más cerca", "Half rate from closer"}, ""}}},   // 30EW
    {"fuera_vista", {"Personajes que no ves", "Characters out of view"},
     {"Los que están fuera de la pantalla y lejos de ti mueven el cuerpo menos veces.", "Those off screen and away from you update their bodies less often."},
     {"Alivia el procesador donde hay gente. Si ves movimientos raros al girarte, desactívalo.", "Relieves the CPU in crowds. If you see odd movement when turning around, turn it off."}, 2, 0,
     {{"si", {"Ahorrar", "Reduced"}, ""}, {"no", {"Completos (Xbox 360)", "Full (Xbox 360)"}, ""}}},
    {"caras", {"Gestos de las caras", "Facial animation"},
     {"Las caras lejanas o fuera de la vista rehacen sus gestos y labios menos veces.", "Faces far away or out of view redo their expressions and lips less often."},
     {"De cerca y en las conversaciones no cambia nada. De lejos podrías verlos a saltos.", "No change up close or in conversations. Far away they might look choppy."}, 2, 0,
     {{"si", {"Ahorrar", "Reduced"}, ""}, {"no", {"Completos (Xbox 360)", "Full (Xbox 360)"}, ""}}},
    {"arboles", {"Detalle de los árboles", "Tree detail"},
     {"Los árboles revisan cuánto detalle enseñar en 1 de cada 4 fotogramas.", "Trees recheck how much detail to show once every 4 frames."},
     {"El viento no cambia. Al moverte, un árbol puede cambiar de detalle un instante tarde.", "Wind is not affected. As you move, a tree may change detail a moment late."}, 2, 0,
     {{"si", {"Ahorrar", "Reduced"}, ""}, {"no", {"Completo (Xbox 360)", "Full (Xbox 360)"}, ""}}},
    {"olas", {"Olas del agua", "Water waves"},
     {"Las olas solo se calculan si hay agua a la vista o llueve (y de vez en cuando).", "Waves are only computed when water is in view or it rains (and now and then)."},
     {"Si al asomarte al agua tarda un instante en moverse, desactívalo.", "If water takes a moment to start moving when it comes into view, turn it off."}, 2, 0,
     {{"si", {"Solo a la vista", "Only in view"}, ""}, {"no", {"Siempre (Xbox 360)", "Always (Xbox 360)"}, ""}}},
    {"sombras_turno", {"Sombras por turnos", "Alternate shadows"},
     {"Redibuja la mitad de las sombras de los personajes en cada imagen.", "Redraws half of the characters' shadows on each frame."},
     {"Gana fluidez donde hay gente; al moverse rápido, su sombra puede ir un pelo por detrás.", "Smoother in crowds; fast movers' shadows may lag very slightly."}, 2, 0,
     {{"si", {"Activado", "On"}, ""}, {"no", {"Desactivado", "Off"}, ""}}},
    {"luces_turno", {"Repasar luces por turnos", "Update lights in turns"},   // 30GG
     {"La luz de las antorchas revisa a quién alumbra menos veces. Más fps con antorchas.", "Torch light rechecks what it reaches less often. More fps around torches."},
     {"Quien entra en la luz puede tardar un instante en recibirla.", "Something entering the light may take a moment to be lit."}, 2, 0,
     {{"si", {"Activado", "On"}, ""}, {"no", {"Desactivado", "Off"}, ""}}},
    {"res_estable", {"Resolución dinámica estable", "Stable dynamic resolution"},   // 30GJ
     {"La resolución deja un margen para mantener los 60 fps.", "Resolution keeps some headroom to hold 60 fps."},
     {"Imagen algo menos nítida a ratos, sin bajones.", "Slightly softer image at times, without dips."}, 2, 0,
     {{"si", {"Activado", "On"}, ""}, {"no", {"Desactivado", "Off"}, ""}}},
    {"repetir_dibujos", {"Repetir dibujos iguales", "Repeat identical draws"},   // 30EY
     {"Paredes y suelo que no cambian se repiten sin volver a prepararlos. Más fps en la ciudad.", "Unchanged walls and floors are drawn again without being prepared again. More fps in the city."},
     {"Si ves paredes o suelos raros o que parpadean, desactívalo.", "If walls or floors look odd or flicker, turn it off."}, 2, 0,
     {{"si", {"Activado", "On"}, ""}, {"no", {"Desactivado", "Off"}, ""}}},
    {"grafica_ligera", {"Comprobar menos texturas", "Lighter texture checks"},   // 30FE
     {"El hilo de la gráfica repasa texturas y mallas que no cambian solo a trozos. Más fps.", "The graphics thread only spot-checks textures and meshes that don't change. More fps."},
     {"Si ves una textura o una malla vieja o rara durante un instante, desactívalo.", "If a texture or mesh looks stale or odd for a moment, turn it off."}, 2, 0,
     {{"si", {"Activado", "On"}, ""}, {"no", {"Desactivado", "Off"}, ""}}},
    // 29HY: opcion experimental (fuera de los perfiles): el hilo ayudante de copias de vertices de la 29HS (OBLIVION_VBHILO)
    {"hilo_copias", {"Experimental: hilo de copias", "Experimental: copy thread"},
     {"Copia los vértices de los dibujos en un hilo aparte (tercer núcleo) para aliviar al hilo de la gráfica.", "Copies the vertices of each draw on a separate thread (third core) to relieve the GPU thread."},
     {"En las pruebas no ha dado más fotogramas y es nuevo: puede fallar. Si no sabes, desactivado.", "In tests it gave no extra frames and it is new: it may fail. If unsure, leave it off."}, 2, 0,
     {{"no", {"Desactivado", "Off"}, ""}, {"si", {"Activado", "On"}, ""}}},
    // 30FF: escalonado (el juego calcula el fotograma siguiente mientras pinta el actual). 30FN: activado de serie
    {"dos_nucleos", {"Dos núcleos", "Two cores"},
     {"El juego calcula el fotograma siguiente mientras pinta el actual. Más fps en ciudad.", "The game computes the next frame while drawing the current one. More fps in towns."},
     {"Es nuevo: si el juego se cierra o algo parpadea, desactívalo.", "New: if the game crashes or something flickers, turn it off."}, 2, 0,
     {{"si", {"Activado", "On"}, ""}, {"no", {"Desactivado", "Off"}, ""}}},
    // 30GA: mezclar el sonido cuando el juego espera (OBLIVION_AUDIO_HUECO). Fuera de los perfiles, activado de serie
    {"sonido_huecos", {"Sonido en los huecos", "Mix sound in idle gaps"},
     {"El sonido se mezcla mientras el juego espera, para no frenarlo. Más fps con dos núcleos.", "Sound is mixed while the game waits, so it doesn't stall it. More fps with two cores."},
     {"Si oyes cortes o chasquidos, desactívalo.", "If you hear gaps or crackling, turn it off."}, 2, 0,
     {{"si", {"Activado", "On"}, ""}, {"no", {"Desactivado", "Off"}, ""}}},
    {"idioma_menu", {"Idioma / Language", "Language / Idioma"}, {"Sólo cambia esta ventana de configuración.", "Only changes this settings window."}, {"", ""}, 2, 1,
     {{"es", {"Español", "Español"}, ""}, {"en", {"English", "English"}, ""}}},
    {"idioma_juego", {"Idioma del juego", "Game language"}, {"Textos y voces del juego.", "Game text and voices."},
     {"Para añadir otro: copia sus ficheros en oblivion/idiomas/<nombre>.", "To add another one, copy its files to oblivion/idiomas/<name>."}, 1, 0,
     {{"disco", {"El del disco", "Disc language"}, ""}}},
    {"ventana", {"Mostrar esta ventana", "Show this window"}, {"Siempre al abrir el juego, o sólo si mantienes pulsado L mientras se abre.", "Every time the game starts, or only while holding L as it starts."}, {"", ""}, 2, 0,
     {{"siempre", {"Siempre", "Always"}, ""}, {"l", {"Sólo manteniendo L", "Only holding L"}, ""}}},
    // 1.0.9: mirar en GitHub (latest.txt) si hay una version mas nueva. Solo mira y avisa; no descarga ni envia nada mas
    {"buscar_versiones", {"Avisar de versiones nuevas", "New version notice"}, {"Al abrir esta ventana mira en GitHub si hay un NoXblivion más nuevo.", "When this window opens, checks GitHub for a newer NoXblivion."},
     {"Sólo avisa. Para actualizar pulsa - (hace falta el PC).", "It only tells you. Press - to update (a PC is needed)."}, 2, 0,
     {{"si", {"Activado", "On"}, ""}, {"no", {"Desactivado", "Off"}, ""}}},
};
// 30EZ: perfiles, de mas fluido a mas bonito (derecha); tras el ultimo, "Personalizado". Mandan sobre las opciones de kEnPerfil (por id);
// el resto (avanzados, pantalla, limite, velocidades, idiomas...) queda fuera
enum { P_MAXFPS, P_MASFPS, P_RECOM, P_CALIDAD, P_MAXCALIDAD, P_XBOX, P_PERSO };   // P_PERSO = cuantos perfiles hay
constexpr int kNEnPerfil = 14;
constexpr int kEnPerfil[kNEnPerfil] = {O_DIST, O_PEQ, O_SINT, O_SEXT, O_AGUA, O_RES, O_FSR, O_LEJ, O_LUCT, O_REST, O_AGUAV, O_REFL, O_MONTES, O_AGUAT};
struct Perfil { Str nombre, help1, help2; const char* v[kNEnPerfil]; };
constexpr Perfil kPerfiles[P_PERSO + 1] = {
    {{"Máximos fps", "Maximum fps"},
     {"Lo más fluido: sin sombras de personajes ni reflejos en el agua. No toca la velocidad del procesador.", "Smoothest: no character shadows or water reflections. CPU speed is left as it is."},
     {"La gente a media distancia puede moverse un poco a saltos.", "People at middle distance may move a bit choppily."},
     {"xbox", "cerca", "0", "0", "no", "din50", "normal", "cerca", "si", "si", "si", "si", "si", "si"}},
    {{"Más fps", "More fps"},
     {"Más fluido: sin reflejos en el agua y con una sola sombra de personaje en el exterior.", "Smoother: no water reflections and only one character shadow outdoors."},
     {"Dentro no hay sombras de personajes y los objetos pequeños se ven menos lejos.", "No character shadows indoors, and small objects are drawn less far."},
     {"xbox", "cerca", "0", "1", "no", "din50", "normal", "mitad", "si", "si", "si", "si", "si", "si"}},
    {{"Recomendado", "Recommended"},
     {"El equilibrio para la Switch: como la Xbox 360, con menos sombras en interiores.", "The balance for Switch: like the Xbox 360, with fewer shadows indoors."},
     {"La resolución baja sola cuando la gráfica no llega.", "Resolution drops by itself when the GPU can't keep up."},
     {"xbox", "xbox", "1", "xbox", "si", "din50", "normal", "mitad", "si", "si", "si", "si", "si", "si"}},
    {{"Más calidad", "Better quality"},
     {"Se ve algo más lejos, con más sombras y la imagen más nítida.", "Sees a bit farther, with more shadows and a sharper image."},
     {"Baja los fotogramas, sobre todo en las ciudades.", "Lower frame rate, especially in cities."},
     {"media", "xbox", "xbox", "4", "si", "din70", "normal", "mitad", "si", "si", "si", "si", "si", "si"}},
    {{"Máxima calidad", "Maximum quality"},
     {"Todo al máximo: se ve más lejos, con más sombras y resolución completa.", "Everything maxed: farther view, more shadows and full resolution."},
     {"Baja mucho los fotogramas, sobre todo en las ciudades.", "The frame rate drops a lot, especially in cities."},
     {"lejana", "lejos", "8", "8", "si", "100", "normal", "todos", "si", "si", "si", "no", "no", "no"}},
    {{"Xbox 360 original", "Original Xbox 360"},
     {"Como en la Xbox 360: sus distancias, sombras, reflejos y resolución completa.", "Like the Xbox 360: its distances, shadows, reflections and full resolution."},
     {"Menos fluido que Recomendado.", "Less smooth than Recommended."},
     {"xbox", "xbox", "xbox", "xbox", "si", "100", "normal", "mitad", "no", "si", "no", "no", "no", "no"}},
    {{"Personalizado", "Custom"},
     {"Tus propios ajustes: no coinciden con ningún perfil.", "Your own settings: they match no profile."},
     {"Si cambias cualquier opción suelta, pasa a Personalizado.", "Changing any single option switches to Custom."},
     {}},
};
// estado (datos simples, sin constructores)
UpdInfo g_new; bool g_hayNew, g_updAsk;   // version nueva encontrada; pulsado "Actualizar"
int g_v[O_N]; int g_sel; bool g_dirty; const Str* g_msg; bool g_iniD;
char g_pk[7][40]; int g_nPk;   // idiomas del juego encontrados en la tarjeta (nombre de la carpeta)
constexpr Str kMsgRec = {"Valores recomendados puestos. Pulsa Y para guardarlos.", "Recommended values set. Press Y to save them."},
              kMsgOk = {"Guardado: se usará cada vez que abras el juego.", "Saved: it will be used every time you start the game."},
              kMsgErr = {"No se ha podido guardar en la tarjeta SD.", "Could not save to the SD card."};
// filas en pantalla. Principal: primero los idiomas (29GV: el de la ventana, en ingles por defecto), luego el perfil y el resto. 30ET:
// segunda pagina, "Ajustes avanzados" (los ahorros que se pueden encender y apagar)
constexpr int kPerfil = -1, kAvanz = -2, kVolver = -3;   // filas que no son una opcion
constexpr int kRowP[] = {O_ML, O_GL, kPerfil, O_DIST, O_PEQ, O_SINT, O_SEXT, O_AGUA, O_OUT, O_RES, O_FSR, O_VSYNC, O_FPS, O_CPU, O_GPU, O_MEM, O_CONT, O_VER, O_ACT, kAvanz};
constexpr int kRowA[] = {kVolver, O_TAP, O_CAJA, O_LEJ, O_FUERA, O_CARAS, O_ARB, O_OLAS, O_SOMB, O_LUCT, O_REP, O_GLIG, O_DOS, O_SONH, O_REST, O_SHPRE, O_EXPC, O_AGUAV, O_RITMO, O_REFL, O_MONTES, O_AGUAT};
constexpr int kRowsP = sizeof kRowP / sizeof *kRowP, kRowsA = sizeof kRowA / sizeof *kRowA;
static_assert(kRowsP - 2 + kRowsA - 1 == O_N);   // cada opcion, en una pagina
int g_page;   // 0 principal, 1 avanzada
int Rows() { return g_page ? kRowsA : kRowsP; }
int RowOpt(int r) { return g_page ? kRowA[r] : kRowP[r]; }
int RowH() { return g_page ? 23 : 25; }   // 30HD, 30HF: 22 filas en la avanzada (las letras ocupan 23 px)
void Page(int p) { g_page = p; g_sel = p ? 0 : kRowsP - 1; g_msg = nullptr; }   // al volver, en la fila "Ajustes avanzados"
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
int PerfVal(int p, int o)
{
    for (int i = 0; i < kNEnPerfil; i++) if (kEnPerfil[i] == o) for (int k = 0; k < kOpt[o].n; k++) if (!std::strcmp(kOpt[o].c[k].id, kPerfiles[p].v[i])) return k;
    return g_v[o];
}
void SetPerf(int p) { for (int o : kEnPerfil) g_v[o] = PerfVal(p, o); }
int GetPerf() { for (int p = 0; p < P_PERSO; p++) { bool eq = true; for (int o : kEnPerfil) eq &= g_v[o] == PerfVal(p, o); if (eq) return p; } return P_PERSO; }
void Init() { if (!g_iniD) { g_iniD = true; for (int o = 0; o < O_N; o++) g_v[o] = kOpt[o].rec; } }
void Change(int row, int d)
{
    const int o = RowOpt(row);
    if (o == kAvanz || o == kVolver) { if (d > 0) Page(o == kAvanz); return; }   // no cambian ningun ajuste
    if (o == kPerfil) { const int p = GetPerf(); SetPerf(p == P_PERSO ? P_RECOM : (p + d + P_PERSO) % P_PERSO); }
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
constexpr int kX = 110, kRW = 1060, kY0 = 88, kVX = 640, kVW = 510;
struct Btn { int x, w, key; const char* letter; Str label; };
constexpr int kBY = 662, kBH = 46;
constexpr Btn kBtns[4] = {{110, 250, CFG_RESTABLECER, "X", {"Restablecer", "Reset"}}, {380, 250, CFG_ACTUALIZAR, "-", {"Actualizar", "Update"}}, {650, 250, CFG_GUARDAR, "Y", {"Guardar", "Save"}}, {920, 250, CFG_JUGAR, "+", {"Jugar", "Play"}}};
}  // namespace

bool CfgLoad(const char* path)
{
    Init();
    FILE* f = std::fopen(path, "r"); if (!f) return false;
    char l[128]; bool hayAgua = false, hayLuct = false, hayAguav = false, hayRefl = false, hayMont = false, hayTurno = false;
    while (std::fgets(l, sizeof l, f))
    {
        char* e = std::strchr(l, '='); if (!e || l[0] == '#') continue;
        *e++ = 0; e[std::strcspn(e, "\r\n ")] = 0;
        hayAgua |= !std::strcmp(l, kOpt[O_AGUA].key);
        hayLuct |= !std::strcmp(l, kOpt[O_LUCT].key);
        hayAguav |= !std::strcmp(l, kOpt[O_AGUAV].key);
        hayRefl |= !std::strcmp(l, kOpt[O_REFL].key);
        hayMont |= !std::strcmp(l, kOpt[O_MONTES].key);
        hayTurno |= !std::strcmp(l, kOpt[O_AGUAT].key);
        for (int o = 0; o < O_N; o++) if (!std::strcmp(l, kOpt[o].key)) for (int k = 0; k < OptN(o); k++) if (!std::strcmp(e, ChId(o, k))) g_v[o] = k;
    }
    std::fclose(f); g_dirty = false;
    if (!hayAgua && GetPerf() == P_PERSO) { const int a = g_v[O_AGUA]; g_v[O_AGUA] = PerfVal(P_MASFPS, O_AGUA); if (GetPerf() != P_MASFPS) g_v[O_AGUA] = a; }   // 29HE: ajustes de antes de la opcion del agua con el perfil "Mas fotogramas"
    // 30GG, 30GL, 30HB, 30HD, 30HF: ajustes de antes de "luces_turno", "agua_vista", "reflejo_ligero", "montes" o "reflejo_turno": el perfil que coincide en lo demas pone las que falten
    if (!hayLuct || !hayAguav || !hayRefl || !hayMont || !hayTurno) for (int p = 0; p < P_PERSO; p++)
    {
        const struct { bool falta; int o; } f[] = {{!hayLuct, O_LUCT}, {!hayAguav, O_AGUAV}, {!hayRefl, O_REFL}, {!hayMont, O_MONTES}, {!hayTurno, O_AGUAT}};
        bool eq = true;
        for (int o : kEnPerfil) { bool falta = false; for (auto& x : f) falta |= x.falta && x.o == o; eq &= falta || g_v[o] == PerfVal(p, o); }
        if (eq) { for (auto& x : f) if (x.falta) g_v[x.o] = PerfVal(p, x.o); break; }
    }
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
    setenv("OBLIVION_SALIDA", kOpt[O_OUT].c[g_v[O_OUT]].id, 1);   // 30AW
    setenv("OBLIVION_DKVSYNC", g_v[O_VSYNC] ? "0" : "1", 1); setenv("OBLIVION_CONTADOR", g_v[O_CONT] ? "1" : "0", 1); setenv("OBLIVION_FPS", kOpt[O_FPS].c[g_v[O_FPS]].id, 1);
    char d[96]; std::snprintf(d, sizeof d, "sdmc:/oblivion/idiomas/%s", g_v[O_GL] ? g_pk[g_v[O_GL] - 1] : ""); setenv("OBLIVION_IDIOMA_DIR", g_v[O_GL] ? d : "", 1);
    static const char* const nit[4] = {"0.2", "0.8", "0.2", "0"};
    setenv("OBLIVION_VBHILO", g_v[O_EXPC] ? "1" : "0", 1);   // 29HY
    setenv("OBLIVION_SHPRE", g_v[O_SHPRE] ? "0" : "1", 1);   // 29IB
    // activado no pisa lo que diga config.txt (p. ej. otra distancia u OBLIVION_TAPADOS=3); desactivado manda
    if (g_v[O_TAP]) setenv("OBLIVION_TAPADOS", "0", 1);
    if (g_v[O_CAJA]) setenv("OBLIVION_CAJA_VISTA", "0", 1);   // 30GI: activado no pisa config.txt
    if (g_v[O_LEJ]) setenv("OBLIVION_MITAD", g_v[O_LEJ] == 2 ? "900" : "0", 1);   // 30EW: 2 = desde mas cerca
    if (g_v[O_FUERA]) setenv("OBLIVION_FUERA", "0", 1);   // (tambien apaga OBLIVION_FUERAMOV, que depende de el)
    if (g_v[O_CARAS]) setenv("OBLIVION_CARASMENOS", "0", 1);
    if (g_v[O_ARB]) setenv("OBLIVION_ARBOLES", "0", 1);
    if (g_v[O_OLAS]) setenv("OBLIVION_AGUA", "0", 1);
    if (g_v[O_AGUAV]) setenv("OBLIVION_AGUA_VISTA", "0", 1);   // 30GL: activado no pisa config.txt
    if (g_v[O_RITMO]) setenv("OBLIVION_RITMO_DEUDA", "0", 1);   // 30GZ: activado no pisa config.txt
    if (g_v[O_REFL]) { setenv("OBLIVION_REFLEJO_MIN", "0", 1); setenv("OBLIVION_REFLEJO_CAPAS", "1", 1); setenv("OBLIVION_REFLEJO_NIEBLA", "1", 1); }   // 30HB, 30HD: activado no pisa config.txt
    if (g_v[O_AGUAT]) setenv("OBLIVION_AGUA_TURNO", "0", 1);   // 30HF: activado no pisa config.txt
    if (g_v[O_MONTES]) { setenv("OBLIVION_MONTES", "0", 1); setenv("OBLIVION_MONTES_REFLEJO", "0", 1); }   // 30HD: igual
    if (g_v[O_SOMB]) setenv("OBLIVION_SOMBRASTURNO", "0", 1);   // 30EU
    if (g_v[O_LUCT]) setenv("OBLIVION_LUCES_TURNO", "0", 1);   // 30GG
    if (g_v[O_REST]) setenv("OBLIVION_RES_ESTABLE", "0", 1);   // 30GJ
    setenv("OBLIVION_REPDIB", g_v[O_REP] ? "0" : "1", g_v[O_REP] ? 1 : 0);   // 30EY: como los demas, activado no pisa config.txt
    setenv("OBLIVION_GPULIGERO", g_v[O_GLIG] ? "0" : "1", g_v[O_GLIG] ? 1 : 0);   // 30FE
    if (g_v[O_DOS]) setenv("OBLIVION_ESCALON", "0", 1);   // 30FN: como los demas, activado (de serie) no pisa config.txt y desactivado manda
    else { setenv("OBLIVION_ESCALON", "2", 0); setenv("OBLIVION_ESCALON_RETARDO", "30", 0); }
    if (g_v[O_SONH]) setenv("OBLIVION_AUDIO_HUECO", "0", 1);   // 30GA: activado (de serie) no pisa config.txt
    setenv("OBLIVION_CPU_MHZ", g_v[O_CPU] ? kOpt[O_CPU].c[g_v[O_CPU]].id : "0", 1); setenv("OBLIVION_GPU_MHZ", kOpt[O_GPU].c[g_v[O_GPU]].id, 1);   // 29IT
    setenv("OBLIVION_MEM_MHZ", g_v[O_MEM] ? "1600" : "0", 1);   // 29IW
    setenv("OBLIVION_FSR", g_v[O_FSR] ? "1" : "0", 1); setenv("OBLIVION_FSR_NITIDEZ", nit[g_v[O_FSR]], 1);
}
void CfgText(char* out, int n)
{
    Init(); int k = std::snprintf(out, n, "[menu] perfil %s:", kPerfiles[GetPerf()].nombre.t[0]);
    for (int o = 0; o < O_N && k < n; o++) k += std::snprintf(out + k, n - k, " %s=%s", kOpt[o].key, ChId(o, g_v[o]));
    if (k < n) std::snprintf(out + k, n - k, "%s\n", g_dirty ? " (sin guardar)" : "");
}
bool CfgKey(int key, const char* path)
{
    Init();
    if (key & CFG_ARRIBA) g_sel = (g_sel + Rows() - 1) % Rows();
    if (key & CFG_ABAJO) g_sel = (g_sel + 1) % Rows();
    if (key & CFG_IZQ) Change(g_sel, -1);
    if (key & CFG_DER) Change(g_sel, 1);
    if (key & CFG_ATRAS && g_page) Page(0);
    if (key & CFG_RESTABLECER) { for (int o = 0; o < O_N; o++) if (o != O_ML && o != O_GL && o != O_ACT) g_v[o] = kOpt[o].rec; g_dirty = true; g_msg = &kMsgRec; }
    if (key & CFG_GUARDAR) { if (CfgSave(path)) { g_dirty = false; g_msg = &kMsgOk; } else g_msg = &kMsgErr; }
    if (key & CFG_ACTUALIZAR) g_updAsk = true;
    return (key & CFG_JUGAR) != 0;
}
bool CfgTouch(int x, int y, const char* path)
{
    if (y >= kBY && y < kBY + kBH) for (const Btn& b : kBtns) if (x >= b.x && x < b.x + b.w) return CfgKey(b.key, path);
    if (x >= kX && x < kX + kRW && y >= kY0 + 2 && y < kY0 + 2 + Rows() * RowH())
    {
        g_sel = (y - kY0 - 2) / RowH();
        const int o = RowOpt(g_sel);
        if (o == kAvanz || o == kVolver) Change(g_sel, 1);   // se abren tocando en cualquier sitio de la fila
        else if (x >= kVX) Change(g_sel, x < kVX + kVW / 2 ? -1 : 1);
    }
    return false;
}
int CfgPage() { return g_page; }
void CfgDraw(uint32_t* px, int stride)
{
    Init(); P = px; S = stride;
    for (int y = 0; y < H; y++) { const uint32_t c = Mix(RGB(30, 23, 14), RGB(12, 9, 6), y * 255 / H); for (int x = 0; x < W; x++) P[y * S + x] = c; }
    const char* tit = L(g_page ? Str{"Ajustes avanzados", "Advanced settings"} : Str{"Configuración", "Settings"});
    Text(2, kX, 20, tit, kGold);
    char st[64]; std::snprintf(st, sizeof st, "NoXblivion %s", NOX_VERSION); uint32_t sc = kDim;
    if (g_hayNew) { std::snprintf(st, sizeof st, L({"Versión nueva: %s (pulsa -)", "New version: %s (press -)"}), g_new.ver); sc = kGold; }
    Text(g_hayNew ? 1 : 0, kX + kRW - TextW(g_hayNew ? 1 : 0, st), 40, st, sc);
    if (g_dirty) Text(0, kX + TextW(2, tit) + 40, 40, L({"Cambios sin guardar", "Unsaved changes"}), kGold);
    Rect(kX, 82, kRW, 2, kLine);
    for (int r = 0; r < Rows(); r++)
    {
        const int y = kY0 + r * RowH(); const bool sel = r == g_sel; const int o = RowOpt(r);
        if (sel) { Rect(kX, y + 1, kRW, RowH() + 2, kSelBg); Frame(kX, y + 1, kRW, RowH() + 2, kGold); }   // las letras van de y+3 a y+26: no tapa las filas vecinas
        const char* t = o >= 0 ? L(kOpt[o].title) : L(o == kPerfil ? Str{"Perfil", "Profile"} : o == kAvanz ? Str{"Ajustes avanzados", "Advanced settings"} : Str{"Volver", "Back"});
        Text(sel ? 1 : 0, kX + 22, y, t, sel ? kGold : kText);
        const char* v = o >= 0 ? ChLabel(o, g_v[o]) : o == kPerfil ? L(kPerfiles[GetPerf()].nombre) : o == kAvanz ? L({"Abrir", "Open"}) : "";
        Text(1, kVX + (kVW - TextW(1, v)) / 2, y, v, sel ? kGold : kText);
        if (o != kAvanz) Tri(kVX + 22, y + 13, 14, -1, sel ? kGold : kLine);
        if (o != kVolver) Tri(kVX + kVW - 22, y + 13, 14, 1, sel ? kGold : kLine);
    }
    const int hy = kY0 + Rows() * RowH() + 7;
    const int so = RowOpt(g_sel);
    const char* h1 = so >= 0 ? L(kOpt[so].help1) : L(so == kPerfil ? kPerfiles[GetPerf()].help1
        : so == kAvanz ? Str{"Ahorros de trabajo para el procesador y otras opciones de rendimiento.", "CPU work savings and other performance options."}
        : Str{"Vuelve a la página principal (también con B).", "Back to the main page (B also works)."});
    const char* h2 = g_msg ? L(*g_msg) : so >= 0 ? L(kOpt[so].help2) : L(so == kPerfil ? kPerfiles[GetPerf()].help2
        : so == kAvanz ? Str{"Con los valores de serie va bien. Pulsa A para abrir.", "The defaults work well. Press A to open."}
        : Str{"Si algo se ve mal, prueba a apagar estas opciones de una en una.", "If something looks wrong, try turning these off one at a time."});
    Rect(kX, hy - 4, kRW, 2, kLine);
    Text(0, kX, hy + 2, h1, kDim); Text(g_msg ? 1 : 0, kX, hy + 30, h2, g_msg ? kGold : kDim);
    for (const Btn& b : kBtns)
    {
        const bool main = b.key == CFG_JUGAR;
        Rect(b.x, kBY, b.w, kBH, main ? kSelBg : kBtn); Frame(b.x, kBY, b.w, kBH, main ? kGold : kLine);
        const int w = TextW(1, b.letter) + 14 + TextW(0, L(b.label)), x = b.x + (b.w - w) / 2;
        Text(1, x, kBY + 11, b.letter, kGold); Text(0, x + TextW(1, b.letter) + 14, kBY + 11, L(b.label), kText);
    }
}

bool CfgWantCheck() { Init(); return g_v[O_ACT] == 0; }
bool CfgUpdateAsked() { const bool r = g_updAsk; g_updAsk = false; return r; }
void CfgSetNew(const UpdInfo* i) { g_hayNew = i != nullptr; if (i) g_new = *i; }
// Texto en varias lineas de ancho w; devuelve la y siguiente
static int Wrap(int fi, int x, int y, int w, const char* s, uint32_t col)
{
    char l[256]; int n = 0, cut = 0; l[0] = 0;
    for (const char* p = s;; p++)
    {
        if (*p == ' ' || !*p)
        {
            l[n] = 0;
            if (cut && TextW(fi, l) > w) { l[cut] = 0; Text(fi, x, y, l, col); y += 30; n = (int)std::strlen(l + cut + 1); std::memmove(l, l + cut + 1, n + 1); }
            cut = n;
        }
        if (!*p) break;
        if (n < (int)sizeof l - 2) l[n++] = *p;
    }
    l[n] = 0; Text(fi, x, y, l, col); return y + 30;
}
void CfgDrawUpdate(uint32_t* px, int stride, const char* ip, const char* code, int state, int pct, const char* ver)
{
    Init(); P = px; S = stride;
    for (int y = 0; y < H; y++) { const uint32_t c = Mix(RGB(30, 23, 14), RGB(12, 9, 6), y * 255 / H); for (int x = 0; x < W; x++) P[y * S + x] = c; }
    Text(2, kX, 20, L({"Actualizar", "Update"}), kGold); Rect(kX, 82, kRW, 2, kLine);
    char b[128]; int y = 98;
    std::snprintf(b, sizeof b, L({"Tienes NoXblivion %s.", "You have NoXblivion %s."}), NOX_VERSION); Text(0, kX, y, b, kText);
    if (g_hayNew)
    {
        std::snprintf(b, sizeof b, L({"Hay una versión nueva: %s", "There is a new version: %s"}), g_new.ver); Text(1, kX, y + 30, b, kGold);
        Wrap(0, kX, y + 60, kRW, g_new.txt[g_v[O_ML] ? 1 : 0], kDim);
    }
    y = 236;
    const Str pas[3] = {{"1. En el PC, abre NoXblivion-Updater.bat (Linux: update.sh).", "1. On the PC, open NoXblivion-Updater.bat (Linux: update.sh)."},
                        {"2. Cuando lo pida, escribe allí estos datos (el código sólo la primera vez):", "2. When asked, type this there (the code only the first time):"},
                        {"3. El PC prepara la versión nueva con tu juego y la envía aquí. Puede tardar varios minutos.", "3. The PC builds the new version from your game and sends it here. It can take several minutes."}};
    Text(0, kX, y, L(pas[0]), kText); Text(0, kX, y + 34, L(pas[1]), kText);
    Rect(kX, y + 72, kRW, 76, kBtn); Frame(kX, y + 72, kRW, 76, kLine);
    const bool red = state != UP_SINRED && ip && *ip;
    if (red)
    {
        char cd[12]; std::snprintf(cd, sizeof cd, "%.4s-%s", code, code + 4);
        Text(0, kX + 30, y + 96, L({"Dirección IP", "IP address"}), kDim); Text(2, kX + 170, y + 80, ip, kGold);
        Text(0, kX + 640, y + 96, L({"Código", "Code"}), kDim); Text(2, kX + 740, y + 80, cd, kGold);
    }
    else Text(1, kX + 30, y + 96, L({"La consola no está conectada a la red.", "The console is not connected to the network."}), kGold);
    Text(0, kX, y + 162, L(pas[2]), kText);
    Text(0, kX, y + 194, L({"Tus partidas y ajustes no se tocan. La versión de ahora queda guardada como oblivion.nro.anterior.", "Your saves and settings are not touched. The current version is kept as oblivion.nro.anterior."}), kDim);
    static constexpr Str e[] = {{"Esperando al PC...", "Waiting for the PC..."}, {"PC conectado.", "PC connected."}, {"El PC está descargando la versión nueva...", "The PC is downloading the new version..."},
        {"El PC está preparando la versión nueva...", "The PC is building the new version..."}, {"Recibiendo NoXblivion %s...", "Receiving NoXblivion %s..."}, {"¡Listo! Ya tienes NoXblivion %s. Cierra y vuelve a abrirlo.", "Done! You now have NoXblivion %s. Close it and open it again."},
        {"Ya tienes la versión más nueva.", "You already have the newest version."}, {"El PC no ha podido preparar la versión nueva. Mira el mensaje en el PC.", "The PC could not build the new version. See the message on the PC."},
        {"El código escrito en el PC no es el de esta pantalla.", "The code typed on the PC does not match this screen."}, {"Se ha cortado la conexión. No ha cambiado nada; esperando al PC...", "The connection was lost. Nothing has changed; waiting for the PC..."},
        {"No se ha podido guardar en la tarjeta SD (¿está llena?). No ha cambiado nada.", "Could not save to the SD card (is it full?). Nothing has changed."}, {"El fichero ha llegado mal. No ha cambiado nada; esperando al PC...", "The file arrived damaged. Nothing has changed; waiting for the PC..."},
        {"Conecta la consola a la red y vuelve a entrar aquí.", "Connect the console to the network and come back here."}};
    char t[160]; std::snprintf(t, sizeof t, L(e[state >= 0 && state <= UP_SINRED ? state : 0]), ver);
    y = 478; Rect(kX, y, kRW, 2, kLine); Text(1, kX, y + 16, t, state == UP_LISTO ? kGold : kText);
    if (pct >= 0 && (state == UP_GENERA || state == UP_DESCARGA || state == UP_RECIBE))
    {
        Rect(kX, y + 56, kRW, 22, kBtn); Rect(kX, y + 56, kRW * std::min(pct, 100) / 100, 22, kGold); Frame(kX, y + 56, kRW, 22, kLine);
        std::snprintf(b, sizeof b, "%d %%", pct); Text(0, kX, y + 84, b, kDim);
    }
    const Btn back = {920, 250, 0, "B", state == UP_LISTO ? Str{"Cerrar", "Close"} : Str{"Volver", "Back"}};
    Rect(back.x, kBY, back.w, kBH, kSelBg); Frame(back.x, kBY, back.w, kBH, kGold);
    const int w = TextW(1, back.letter) + 14 + TextW(0, L(back.label)), x = back.x + (back.w - w) / 2;
    Text(1, x, kBY + 11, back.letter, kGold); Text(0, x + TextW(1, back.letter) + 14, kBY + 11, L(back.label), kText);
}

#ifdef __SWITCH__
#include <switch.h>
#include "switch_update.h"
#include <dirent.h>
#include <string>
namespace { constexpr const char* kPath = "sdmc:/oblivion/ajustes.txt"; constexpr const char* kOrd = "sdmc:/oblivion/orden.txt"; }
// ordenes desde el PC (pruebas): lee y vacia sdmc:/oblivion/orden.txt
void CfgOrder(char* o, int cap)
{
    o[0] = 0; if (FILE* f = fopen(kOrd, "r")) { if (!fgets(o, cap, f)) o[0] = 0; fclose(f); }
    o[strcspn(o, "\r\n ")] = 0;
    if (o[0]) if (FILE* f = fopen(kOrd, "w")) fclose(f);
}
void CfgPhoto(const u32* px, int stride)
{
    if (FILE* f = fopen("sdmc:/oblivion/captura_menu.ppm", "wb"))
        { fprintf(f, "P6\n1280 720\n255\n"); static u8 row[3840]; for (int y = 0; y < 720; y++) { for (int x = 0; x < 1280; x++) { const u32 q = px[y * (stride) + x]; row[3 * x] = q; row[3 * x + 1] = q >> 8; row[3 * x + 2] = q >> 16; } fwrite(row, 1, 3840, f); } fclose(f); }
}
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
    char t[1024]; std::string out;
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
    bool updated = false; std::string updLog;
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
        if (dn & HidNpadButton_B) key |= CFG_ATRAS;   // 30ET
        if (dn & HidNpadButton_X) key |= CFG_RESTABLECER;
        if (dn & HidNpadButton_Y) key |= CFG_GUARDAR;
        if (dn & HidNpadButton_Plus) key |= CFG_JUGAR;
        if (dn & HidNpadButton_Minus) key |= CFG_ACTUALIZAR;
        if (CfgWantCheck()) UpdCheckStart();   // (solo una vez)
        CfgSetNew(UpdCheckNew());
        const int pag = CfgPage();
        play = CfgKey(key, kPath);
        HidTouchScreenState ts = {};
        if (hidGetTouchScreenStates(&ts, 1)) { if (ts.count && !touched) play |= CfgTouch(ts.touches[0].x, ts.touches[0].y, kPath); touched = ts.count > 0; }
        bool foto = false;
        if (++fr % 12 == 0)
        {   // ordenes desde el PC (pruebas): mismo fichero que en el juego
            char o[32]; CfgOrder(o, sizeof o);
            if (o[0])
            {
                static const struct { const char* n; int k; } m[] = {{"arriba", CFG_ARRIBA}, {"abajo", CFG_ABAJO}, {"izq", CFG_IZQ}, {"der", CFG_DER}, {"a", CFG_DER}, {"x", CFG_RESTABLECER}, {"y", CFG_GUARDAR}, {"start", CFG_JUGAR}, {"back", CFG_ACTUALIZAR}, {"b", CFG_ATRAS}};
                for (auto& e : m) if (!strcmp(o, e.n)) play |= CfgKey(e.k, kPath);
                foto = !strcmp(o, "foto");
            }
        }
        if (CfgPage() != pag) rep = -(1 << 30);   // 30ET: si se ha cambiado de pagina, la direccion mantenida no se repite (entraria y saldria)
        if (CfgUpdateAsked() && !play)
        {
            char m[160]; updated = UpdScreen(&fb, &pad, m, sizeof m); updLog += m; prevK = ~0ull; touched = true;
            if (updated) break;
            continue;
        }
        u32 st = 0; u32* px = (u32*)framebufferBegin(&fb, &st);
        CfgDraw(px, st / 4);
        if (foto) CfgPhoto(px, st / 4);
        framebufferEnd(&fb);
    }
    // que el boton de jugar no llegue al juego
    for (int i = 0; i < 120; i++) { padUpdate(&pad); if (!padGetButtons(&pad)) break; svcSleepThread(16000000ull); }
    framebufferClose(&fb);
    if (updated) { [[noreturn]] void SwitchExitNow(const char*); SwitchExitNow("version nueva puesta: hay que volver a abrir"); }
    if (!play) { [[noreturn]] void SwitchExitNow(const char*); SwitchExitNow("cerrado desde el menu HOME en la ventana de configuracion"); }   // 29HW
    CfgApply(); CfgText(t, sizeof t); out = t; out += updLog; out += UpdCheckMsg();
    return out;
}
#endif
