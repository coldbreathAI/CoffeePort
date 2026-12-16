CoffeePort Launcher 1.3.0   /   Switch 2
Perfiles avanzados con CoffeePort 0.4.23 para Windows
English below

INSTALACIÓN
Copia la carpeta switch del ZIP a la raíz de la microSD.
CoffeePort se instala en switch/CoffeePort/CoffeePort.nro. El launcher
incluye una carpeta games vacía y la vuelve a crear si falta.

Para añadir juegos usa el ZIP completo que genera CoffeePort 0.4.23 para PC.
Combina su carpeta switch con la de la microSD. Si copias el port a mano,
mantén su carpeta completa y el nombre que le dio el programa.

  switch/CoffeePort/games/Título del juego/
      Título del juego.nro
      game/code/
      game/content/

El launcher detecta los ports al abrirse. Pulsa R3 para actualizar la lista.
Obtiene el nombre y la miniatura del ejecutable. Funciona sin conexión.
Un archivo de Wii U sin convertir, un ZIP o un NRO sin sus datos no bastan.
No combines dos ediciones distintas que tengan el mismo nombre de carpeta.
El nombre del NRO puede variar. Si hay varias versiones, conserva solo la
que corresponda a esa instalación. Los ports antiguos aparecen en la
biblioteca con el aviso «Necesita actualización». Si ves «Revisar carpeta»,
comprueba el nombre de carpeta que muestra el launcher. En ambos casos
queda bloqueado el inicio para evitar usar las partidas de otra copia.
El launcher no cambia el nombre de ninguna carpeta.

ACTUALIZAR UN PORT ANTERIOR
Los ejecutables de versiones anteriores utilizaban otra ruta. Para
conservar las partidas, guarda una copia de la carpeta completa del port.
Genera su actualización en CoffeePort 0.4.23 para PC. Mueve la carpeta
anterior entera a switch/CoffeePort/games/. Cámbiale el nombre para que
coincida con el de la carpeta del ZIP nuevo. Después aplica la actualización.
Conserva game, save, logs y las cachés. Arranca el nuevo ejecutable y guarda
el ejecutable antiguo con la copia de respaldo, fuera de la biblioteca.
El launcher nunca mueve tus juegos ni borra tus partidas.

Abre CoffeePort desde homebrew. Con el botón menos cambias el idioma.
Arriba y abajo eligen juego. A inicia el juego y X abre el editor del perfil.
Con L y R eliges qué perfil editar antes de pulsar X. Cada juego lee el perfil
de portátil o base según el modo físico de la consola al iniciar. Si cambias de
modo durante la partida, el otro perfil se aplicará en el siguiente arranque.

ZL y ZR cambian de pestaña. Dentro del editor, la cruceta arriba y abajo
selecciona la opción, e izquierda y derecha cambian su valor. A guarda todo
el perfil y B cancela. Para restaurar los valores iniciales, pulsa X, Y y A.
Con el botón más sales del launcher. El arranque directo depende de que
homebrew permita NextLoad. Si no está disponible, abre el juego desde
homebrew. El motor seguirá leyendo los ajustes guardados.

INICIO
- Precarga máxima. Desde Inicio > Carga, pulsa X, derecha desde Equilibrada
  y A para guardar. El juego prepara shaders conocidos y carga tantos datos
  como permite el presupuesto de RAM. Reserva espacio para la partida.
  El resto se lee desde la SD. El arranque puede tardar más.
- Equilibrada conserva la preparación habitual de shaders conocidos y archivos.
- Rápida omite la preparación opcional y conserva la primera comprobación.
- Solo archivos prioriza archivos según el historial de uso. No hace
  la fase adicional de shaders.
- Solo shaders prepara los conocidos sin precargar archivos del juego.
- Verificar archivos repite la verificación del inventario y los hashes
  al arrancar. Para volver al comportamiento habitual elige Equilibrada.
- Modo seguro usa escala nativa, ajustes gráficos del motor, copias síncronas
  de vértices y sin precarga opcional. Conserva los valores del perfil para
  cuando vuelvas a elegir otro modo.
- El límite de RAM es un máximo. El motor comprueba el margen disponible
  y puede asignar menos. La precarga tiene lugar en el propio juego.

IMAGEN Y RENDIMIENTO
- Escala de resolución interna dinámica del 75 al 100 % o fija del 50 al
  150 % para superficies compatibles. El tamaño de salida no cambia.
- Filtrado anisotrópico 2x, 4x, 8x o 16x en texturas compatibles. FXAA
  suaviza bordes cuando la escena lo admite. La escala de sombras solo afecta
  a mapas de profundidad que cumplen las comprobaciones del motor.
- El límite de 30, 40 o 60 FPS regula la presentación. No cambia el reloj del
  juego. Una pantalla fija de 60 Hz puede mostrar intervalos desiguales a 40.
  La opción sin VSync es una petición. La salida puede imponer sincronización.
- Las copias asíncronas se aplican a transferencias de vértices compatibles.
  La precarga en paralelo es opcional, solo en Equilibrada y con inventario ya
  comprobado. Limita la selección a 128 MiB. Si falta memoria o no se puede
  iniciar el hilo, se conserva la ruta de lectura normal.
- Las mejoras de calidad pueden aumentar el uso de memoria y el tiempo de GPU.
  Para comparar empieza en Equilibrada, activa Informe de sesión y cambia un ajuste
  cada vez, repitiendo el mismo recorrido.

DIAGNÓSTICO Y CACHÉS
- Al salir normalmente se guarda logs/metrics-*.json junto al juego si
  activaste Informe de sesión. Un cierre forzado puede impedir la escritura.
  Última sesión muestra el informe válido más reciente de ese juego.
  Los guiones indican datos no disponibles.
- Se miden intervalos entre presentaciones, el 1 % bajo estimado, los
  percentiles p95 y p99 y los picos superiores a 50 ms. El JSON detalla
  hasta 64 picos. Las lecturas y compilaciones coincidentes son indicios.
  La memoria refleja el mayor valor observado en las muestras del proceso.
  La carga mide la preparación del motor. El tiempo total incluye esa fase.
  Las consultas dinámicas sin resolver no prueban que falte una función
  necesaria para jugar.
- En la biblioteca, Y ofrece respaldar las cachés gráficas generadas en la
  consola. X confirma y B cancela. Conserva los archivos .coffee-N.bak, las
  fuentes de shaders y la caché incluida. El juego regenerará las cachés
  locales durante el uso, por lo que puede haber tirones al principio.
- Los perfiles están en coffee-handheld.cfg y coffee-dock.cfg dentro de cada
  carpeta de juego. Se aceptan los perfiles anteriores de 0.4.20.
  La precarga máxima requiere el motor automático 0.4.23 o el dedicado
  0.1.10. El automático 0.4.22 conserva sus opciones anteriores. El dedicado
  0.1.9 permite jugar con sus propios ajustes.

ENGLISH
Merge the switch directory into the microSD root. This package contains an
empty switch/CoffeePort/games folder. CoffeePort creates it again if needed.
Extract full ports made in CoffeePort for Windows 0.4.23 to the SD root.
Keep the original title folder and its matching NRO, game/code and game/content
together. The launcher scans only this folder at startup. Press R3 to rescan.
Unconverted Wii U files, ZIPs and standalone game executables are insufficient.
Renamed NROs are supported. Keep one matching executable in each folder.
Earlier ports show “Update needed”. If you see “Check folder”, use the name
shown by the launcher. Launching is disabled while paths disagree to keep
different installations and saves separate. No folders are renamed automatically.

For previous installations back up the complete port folder and generate an
update in CoffeePort for Windows. Move the entire old folder into games and
rename it to match the new folder in the update ZIP before applying it.
Keep game data, saves, logs and caches. Keep your older executable with your
backup. Never merge different editions with identical folder names.

Minus switches the session language. Select a title with Up and Down.
L/R selects the handheld or docked profile for editing. X edits the profile.
ZL/ZR changes tabs. Use the D-pad to select and adjust options. A saves all
changes, B cancels, Y restores defaults in the editor. A in the library asks
the host to launch the title. If NextLoad is unavailable, launch the game
from homebrew. At startup the game reads the actual operation mode.

To use Max preload go to Startup > Load, press X, move right from Balanced
and press A to save. The game prepares known shaders and caches as much
content as its RAM budget allows, keeping a reserve for play. Remaining data
streams from SD. Startup may take longer.
Choose Balanced for the existing behavior. Quick skips optional preparation.
Files only skips shader preparation and prioritizes files using previous reads. Shaders only prepares
known shaders. Verify files repeats inventory checks. Safe mode uses native
scale and synchronous vertex copies without optional preload. Parallel
preload is optional, in Balanced mode after verification, up to 128 MiB.
Graphics overrides affect eligible passes only. Frame limits do not unlock
game speed. The system can enforce sync. Fixed 60 Hz screens may show
uneven pacing at 40 FPS. From the library, Y offers a backup and rebuild of
local graphics caches. X confirms and B cancels.

Enable Session report and exit the game normally to create logs/metrics-*.json.
Last run shows the latest valid report for the game. Missing values appear
as dashes. Memory is the highest sampled process value. Session time includes
startup. The 1% low and frame time percentiles are estimates. The first 64
spikes over 50 ms include read and compiler deltas. Unresolved function
lookups alone cannot establish a missing required service.
Max preload requires automatic 0.4.23 or dedicated 0.1.10. Automatic 0.4.22
retains its previous options. Dedicated 0.1.9 uses its own settings.
