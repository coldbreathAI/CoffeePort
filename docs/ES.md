[English](../README.md) · [Compatibilidad por juego](COMPATIBILITY.md) · [Compilación](BUILD.md) · [Créditos](CREDITS.md)

# CoffeePort en español

CoffeePort convierte en Windows el código PowerPC de un juego de Wii U en código ARM64 y lo enlaza con un motor que proporciona gráficos, audio, controles y guardado. El launcher opcional organiza los ports en la microSD de Switch 2.

**Este repositorio contiene las fuentes.** Para usar la aplicación necesitas el instalador de Windows x64 por separado. La compilación de un port exige una copia base completa que aportas tú. La edición y las funciones que utiliza el juego determinan si se puede completar el proceso.

| Windows 0.4.23 | Launcher 1.3.0 |
| --- | --- |
| [![Inicio con la biblioteca vacía](images/desktop.png)](images/desktop.png) | [![Precarga máxima con un título de ejemplo](images/launcher.png)](images/launcher.png) |

*Capturas en PC. La segunda utiliza el simulador de mandos del launcher.*

## Primera instalación

1. Abre CoffeePort y elige **Settings → Language → Español**. Si prefieres que no consulte el catálogo de Nintendo cuando falten imágenes, selecciona **Ajustes → Imágenes del juego → Solo local**.
2. En **Nuevo port**, selecciona la carpeta que contiene `code/`, `content/` y `meta/` o una [entrada admitida](../FORMATOS.txt). Mantén juntas las partes de un archivo dividido. Separa el destino del juego original y del espacio de trabajo.
3. Pulsa **Crear port**. Si aparecen funciones pendientes o solo se genera una biblioteca ARM64, revisa el informe. Para instalar por primera vez, extrae el ZIP **Full** en el PC. Extrae también el ZIP del launcher si vas a utilizarlo.
4. Combina las carpetas `switch/` de ambos paquetes en la raíz de la microSD. El launcher queda en `switch/CoffeePort/CoffeePort.nro`. Cada título debe tener su propio NRO y su carpeta `game/` dentro de `switch/CoffeePort/games/<Título>/`.
5. Abre CoffeePort en modo aplicación. **−** cambia el idioma, **R3** vuelve a buscar títulos y **A** inicia el juego. Si el entorno carece de NextLoad, abre directamente el NRO del título.

## Instalar una actualización

Guarda una copia de la carpeta completa del título fuera de la biblioteca, incluidas las partidas de `save/`. Comprueba la edición. Dos ediciones distintas pueden acabar con el mismo nombre de carpeta. No mezcles sus archivos.

El ZIP **Update** sirve para una instalación de la misma edición. Si aparece **Necesita actualización**, crea una actualización en el PC, mueve la carpeta completa a `games/`, usa el nombre exacto de la carpeta del ZIP y aplica la actualización. Si aparece **Revisar carpeta**, comprueba primero el nombre esperado por el ejecutable. Conserva el respaldo hasta haber recuperado la partida.

Cada NRO lleva su propio motor. Actualizar solo el launcher deja intacto el motor del juego. La precarga máxima requiere el automático **0.4.23** o el dedicado **0.1.10** para la edición correspondiente de Mario + Luigi U.

## Perfiles y diagnóstico

Usa **L/R** para elegir portátil o base, **ZL/ZR** para navegar y **X** para editar. En **Inicio → Carga**, pulsa derecha desde **Equilibrada** para elegir **Precarga máxima**. **A** guarda y **B** cancela. El modo físico al arrancar determina el perfil activo. Para respetar el diseño de pantalla exportado desde Windows, deja el ajuste de pantalla del perfil en **Predeterminada**.

La precarga mantiene una reserva de memoria para jugar. Puede tardar más al iniciar y seguir leyendo desde la microSD. Las pruebas de juegos anteriores a estos motores siguen pendientes de repetición. [Consulta las sesiones y sus límites](COMPATIBILITY.md#hardware-reports).

Para revisar un registro sin iniciar una reparación, usa **Diagnóstico → Solo analizar**. Se pueden guardar informes en el espacio de trabajo. Evita adjuntar registros enteros, partidas, juegos, claves o paquetes generados. Una actualización también puede contener código e imágenes del juego.

## Comprobar el código

Desde la raíz, en Windows con Python 3.13 x64, se pueden ejecutar 29 pruebas sin SDK, juegos ni consola.

```powershell
py -3.13 -B -S -m unittest tests.test_wua tests.test_sd_layout tests.test_report tests.test_source_checkout
```

[Manual de Windows](../LEEME.txt) · [Manual del launcher](../native/launcher/README.txt) · [Arquitectura](ARCHITECTURE.md) · [Historial](../CHANGELOG.md)
