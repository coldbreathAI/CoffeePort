# Pruebas locales del motor automático

En Linux x86-64, `smoke_auto.py` ejecuta la traducción de un proyecto de confianza sin escribir en las partidas de la consola. Requiere Python 3.11 o posterior, Clang 21, g++, zlib y el árbol de referencia empleado para desarrollar el motor. Estas dependencias son solo para desarrollo. La prueba queda fuera del instalador de Windows.

    python3 native/test/smoke_auto.py "$PROYECTO" "$JUEGO" "$REFERENCIA" --swaps 600 --jobs 4

El primer directorio contiene manifest.json y Codigo. El segundo contiene code y content. El tercero contiene runtime/third_party. El script comprueba la huella del RPX y de las unidades generadas antes de compilar. Trabaja sobre una copia temporal del motor con la cola de trabajo de Switch y pilas de 16 MiB. Usa el juego como origen de lectura. Los guardados temporales se eliminan al terminar.

La prueba exige órdenes de dibujo y el número solicitado de intercambios de imagen, en múltiplos de 60. Si hay un cierre temprano, una textura rechazada o un fallo al crear hilos, devuelve un error. La entrada es simulada y el destino gráfico solo cuenta órdenes. Un resultado positivo no verifica la imagen, el sonido, el rendimiento, la progresión ni la estabilidad en consola. Las comparaciones entre dos cambios deben usar el mismo juego, los mismos datos, el mismo límite y guardados nuevos.

# Pruebas privadas de Mario y Luigi U

El ejecutable de Switch 2 se genera desde native con el intérprete de la .venv del proyecto. La conversión de datos y la traducción ya se realizaron. port.py prep verifica el SHA-256 del RPX y de la biblioteca de esta versión, genera las seis unidades con enganches y conserva intactos los originales. Para repetir un enlace desde el estado actual se usa port.py compile link. Si se edita una cabecera, recompilar también los consumidores, pues la compilación incremental solo compara las fechas de los .cpp y del script. Conservar los símbolos de la versión distribuida.

El script bundle.py crea la imagen para el menú con nacptool y elf2nro mediante la acción nro. Usa el JPEG convertido del icono de esta misma copia, ya presente en local/native. La acción content prepara un ZIP64 temporal con los archivos del juego. La acción finish incorpora el NRO y las instrucciones y solo mueve el paquete al escritorio después de verificar todas las entradas. El empaquetado evita sobrescribir la entrega existente. Cambiar el número de versión para una entrega nueva.

La acción patch crea un ZIP de actualización con el NRO bajo switch/Nexo-Mario y ACTUALIZAR.txt en la raíz. El verificador rechaza cualquier otra entrada en ese ZIP. Para comprobar solo esta entrega se puede usar --patch-only.

Desde native se puede ejecutar el control de esta versión con el siguiente comando de PowerShell.

    & ../.venv/Scripts/python.exe test/check_release.py --full --traces

## Cierre en Dehesa Bellotera-1, versión 0.1.0

Los dos cierres en la consola tienen el mismo destino 02836388 y registro de retorno 02836334. El ejecutable de Wii U contiene una tabla de 16 instrucciones de salto inmediatamente después de 02836380. La reubicación del inmediato bajo está 46 bytes antes de la tabla. El detector antiguo miraba solo 40 bytes. El nuevo reconoce también una dirección formada con antelación y comprueba su uso por mtctr y bctr. Conserva las entradas de llamada y los punteros independientes.

La generación corregida se conserva en local/native/regen-011. El armazón de la 0.1.0 se usa para los objetos sin cambios. Al ejecutar port.py prep se verifican ambas traducciones y se sustituyen code_059.o y table.o además de las unidades con enganches. La reducción a 86.431 funciones refleja que ahora las 16 ramas pertenecen a la función 028362A8. El NRO conserva sus 456 importaciones de función.

En WSL, branch_4136.sh requiere W como ruta del proyecto WiiU-Switch2, CODE como ruta de la traducción original, BUILD como directorio de trabajo de las pruebas, el SDK de Linux en DEVKITPRO y devkitA64/bin en PATH. Se ejecuta con Bash. Extrae el objeto de la versión anterior y emplea en paralelo el objeto ARM64 que entró en la versión 0.1.1. A partir de registros y memoria de prueba, ejecuta las instrucciones reales de la función en QEMU hasta la primera llamada externa de cada caso. Las funciones externas quedan sustituidas por comprobaciones. Se verifican el destino y el retorno de cada caso, además de PC, LR, CTR, r3 y r4 en la ruta antigua. El informe de 32 casos se guarda en local/native/qa/branch_4136.log para --traces.

## Prueba de carga en Linux

Los ensayos están en ~/.local/share/nexo/mario/host en Ubuntu-24.04 de WSL. Allí se usa host.a con las traducciones recompiladas para x86-64, las seis unidades ajustadas y table.c. El fichero head.cpp inicia la entrada real del RPX. Se usan el planificador, los servicios de archivo y guardado, las instrucciones GX2 y los cálculos de superficies reales. El procesado de órdenes termina en null_render.cpp. El dispositivo de audio y los botones están simulados. Estos ficheros quedan fuera del NRO.

La primera secuencia, con headless.cpp y null_render.cpp, usa A y + y crea una partida en una carpeta de prueba independiente. El directorio pilot contiene el resultado. La segunda usa headless_level.cpp y null_render_level.cpp bajo los mismos nombres de compilación. Se realiza desde nextlevel con una copia de rp_savedata.dat de la primera secuencia. Emplea A, derecha y Y para comprobar el paso al juego después de cargar el guardado. La prueba registra aperturas de archivos con LOG en la copia de hle/fs.cpp de WSL. El registro del NRO es menos detallado para reducir las escrituras a la SD.

El binario run/test de WSL queda configurado para la segunda secuencia. Para repetirla, trabajar en un directorio de prueba nuevo, enlazar game al directorio Juego ya extraído y copiar el guardado de pilot en save/common. Ejecutar el binario desde ese directorio. No usar partidas de la consola. Los archivos cc, ccgx y lnk documentan las opciones de este entorno. Las pruebas informan del número de intercambios procesados. No miden los FPS, la calidad de imagen o el sonido en hardware.
