// SPDX-License-Identifier: MPL-2.0
#pragma once

// Compiled into the launcher. Keep spaces in button prompts and label prefixes.
namespace launcher_es {

// Cache management
inline constexpr char unexpected_cache_path[] = "Ruta de caché inesperada";
inline constexpr char cache_read_error[] = "No se puede leer la caché";
inline constexpr char no_local_cache[] = "No hay caché local para reconstruir";
inline constexpr char cache_backup_saved[] = "Copia guardada. La caché se regenerará al jugar.";
inline constexpr char check_backup_files[] = "Comprueba los archivos .bak de la SD";
inline constexpr char cache_backup_failed[] = "No se pudo guardar la copia. Caché sin cambios.";
inline constexpr char no_backup_slot[] = "Sin espacio para más copias";

// Tabs
inline constexpr char startup_tab[] = "Inicio";
inline constexpr char picture_tab[] = "Imagen";
inline constexpr char performance_tab[] = "Rendimiento";
inline constexpr char last_run_tab[] = "Última sesión";

// Settings
inline constexpr char load_mode[] = "Carga";
inline constexpr char preload_limit[] = "Límite de precarga";
inline constexpr char screen_layout[] = "Pantalla";
inline constexpr char session_report[] = "Informe de sesión";
inline constexpr char fps_counter[] = "Contador FPS";
inline constexpr char internal_resolution[] = "Resolución interna";
inline constexpr char anisotropic_filtering[] = "Filtrado anisotrópico";
inline constexpr char shadow_maps[] = "Mapas de sombras";
inline constexpr char anti_aliasing[] = "Suavizado (FXAA)";
inline constexpr char frame_limit[] = "Límite de FPS";
inline constexpr char display_sync[] = "Sincronización";
inline constexpr char async_vertex_copies[] = "Copia asíncrona de vértices";
inline constexpr char parallel_preload[] = "Precarga en paralelo";

// Values
inline constexpr char inactive[] = "Inactivo";
inline constexpr char game_default[] = "Predeterminado";
inline constexpr char automatic[] = "Automático";
inline constexpr char max_preload[] = "Precarga máxima";
inline constexpr char available_ram[] = "RAM disponible";
inline constexpr char auto_preload_limit[] = "Auto (máx. 128 MiB)";
inline constexpr char dynamic_scale[] = "Dinámica 75-100%";
inline constexpr char request_sync_off[] = "Solicitar sin VSync";
inline constexpr char fixed_sync[] = "VSync fija";
inline constexpr char on[] = "Sí";
inline constexpr char off[] = "No";

inline constexpr const char* load_modes[] = {
    "Equilibrada", "Rápida", "Solo archivos", "Solo shaders", "Verificar archivos", "Modo seguro"
};
inline constexpr const char* screen_layouts[] = {
    "Predeterminada", "TV", "GamePad", "Ventana flotante", "Dividida"
};

// Setting descriptions
inline constexpr char safe_mode_restriction[] = "El modo seguro usa escala nativa y copias síncronas.";
inline constexpr char max_preload_hint[] = "Carga lo que cabe en RAM. El resto se lee desde la SD.";
inline constexpr char quick_load_hint[] = "Omite la precarga opcional. Mantiene la primera revisión.";
inline constexpr char files_only_hint[] = "Elige archivos según el historial. Omite preparar shaders.";
inline constexpr char shaders_only_hint[] = "Prepara shaders conocidos sin precargar archivos.";
inline constexpr char verify_files_hint[] = "Comprueba el inventario y los archivos en cada inicio.";
inline constexpr char safe_mode_hint[] = "Escala nativa sin precarga opcional ni mejoras gráficas.";
inline constexpr char balanced_hint[] = "Prepara shaders conocidos y archivos de uso frecuente.";
inline constexpr char preload_unavailable_hint[] = "Elige Equilibrada o Solo archivos para precargar.";
inline constexpr char memory_limit_hint[] = "Es un máximo. El motor reserva memoria para jugar.";
inline constexpr char screen_layout_hint[] = "Selecciona la vista de TV o GamePad al arrancar.";
inline constexpr char session_report_hint[] = "Guarda un JSON al salir. Consulta Última sesión.";
inline constexpr char fps_counter_hint[] = "Muestra el contador del motor durante la partida.";
inline constexpr char internal_resolution_hint[] = "Escala superficies 3D compatibles. Subirla consume más RAM.";
inline constexpr char filtering_hint[] = "Mejora las texturas compatibles vistas en ángulo.";
inline constexpr char shadow_maps_hint[] = "Ajusta solo mapas de profundidad compatibles.";
inline constexpr char anti_aliasing_hint[] = "Suaviza bordes cuando la escena lo permite.";
inline constexpr char uneven_frame_rate_hint[] = "A 40 FPS puede haber saltos en pantallas fijas de 60 Hz.";
inline constexpr char frame_limit_hint[] = "Fija un máximo. Cada juego conserva su propio ritmo.";
inline constexpr char display_sync_hint[] = "La pantalla puede imponer sincronización al desactivarla.";
inline constexpr char async_vertex_copies_hint[] = "Usa un hilo auxiliar para transferir vértices compatibles.";
inline constexpr char parallel_unavailable_hint[] = "Disponible con la carga Equilibrada.";
inline constexpr char parallel_preload_hint[] = "Tras verificar, lee hasta 128 MiB mientras prepara shaders.";

// Session report
inline constexpr char no_report[] = "Aún no hay informes";
inline constexpr char enable_report[] = "Activa Informe de sesión en Inicio y sal del juego con normalidad.";
inline constexpr char mean_fps[] = "FPS medios";
inline constexpr char low_fps[] = "1% bajo (est.)";
inline constexpr char slow_frames[] = "Más de 50 ms";
inline constexpr char session_time[] = "Sesión*";
inline constexpr char peak_memory[] = "Memoria máx.*";
inline constexpr char sd_reads[] = "Lecturas SD";
inline constexpr char ram_reads[] = "Lecturas RAM";
inline constexpr char warmup_jobs[] = "Compil. iniciales";
inline constexpr char in_game_jobs[] = "Al jugar";
inline constexpr char load_time[] = "Carga";
inline constexpr char report_footnote[] = "* La sesión incluye el inicio. Memoria medida por muestreo.";
inline constexpr char unresolved_lookups[] = "Consultas de funciones sin resolver  ";

// Library and migration
inline constexpr char library_title[] = "BIBLIOTECA";
inline constexpr char update_needed[] = "Necesita actualización";
inline constexpr char check_folder[] = "Revisar carpeta";
inline constexpr char engine_prefix[] = "Motor  ";
inline constexpr char update_port[] = "Actualiza este port";
inline constexpr char legacy_path[] = "Esta versión busca los archivos fuera de games.";
inline constexpr char legacy_rename_warning[] = "Cambiar el nombre del ejecutable no cambia esa ruta.";
inline constexpr char backup_folder[] = "1. Guarda una copia de la carpeta completa.";
inline constexpr char generate_update[] = "2. Genera una actualización de esta edición en CoffeePort para PC.";
inline constexpr char replace_executable[] = "3. Usa el nombre de carpeta de la actualización y sustituye el NRO.";
inline constexpr char check_install_folder[] = "Revisa la carpeta de instalación";
inline constexpr char expected_folder[] = "Este ejecutable necesita esta carpeta dentro de games.";
inline constexpr char verify_edition[] = "Comprueba la edición antes de renombrar la carpeta completa.";
inline constexpr char separate_saves[] = "Mantén separadas las distintas copias y sus partidas.";
inline constexpr char keep_folders_together[] = "Conserva game y save juntos. Pulsa R3 al terminar.";
inline constexpr char ready_to_play[] = "Listo para jugar";
inline constexpr char automatic_loading[] = "Esta versión gestiona la carga automáticamente.";
inline constexpr char loading_options_hint[] = "¿Quieres cambiar la carga o ver los FPS?";
inline constexpr char create_desktop_update[] = "Crea una actualización del juego en CoffeePort 0.4.31 para PC.";
inline constexpr char replace_matching_nro[] = "Sustituye el NRO de esta edición. Conserva los datos y partidas.";

// Profiles and controls
inline constexpr char docked[] = "En base";
inline constexpr char handheld[] = "Portátil";
inline constexpr char upgrade_for_preload[] = "Actualiza el port con CoffeePort 0.4.31 para usar Precarga máxima.";
inline constexpr char preload_reserve_hint[] = "Reserva memoria para jugar. El inicio puede tardar más.";
inline constexpr char open_load_editor[] = "X   Elige la carga, incluida la precarga máxima";
inline constexpr char save_load_mode[] = "< >   Elige la carga y pulsa A para guardar";
inline constexpr char other_profile[] = "Editas el otro perfil. Al jugar se usa el modo actual.";

// Notifications
inline constexpr char library_refreshed[] = "Biblioteca actualizada";
inline constexpr char path_mismatch[] = "Inicio y ajustes desactivados hasta que coincida la ruta.";
inline constexpr char missing_game_files[] = "Faltan datos. Copia el paquete completo del juego a la SD.";
inline constexpr char direct_launch_unavailable[] = "Arranque directo no disponible. Abre el juego desde homebrew.";
inline constexpr char defaults_restored[] = "Valores iniciales restaurados. Pulsa A para guardar el perfil.";
inline constexpr char profile_saved[] = "Perfil guardado";
inline constexpr char profile_save_failed[] = "No se pudo guardar. Comprueba la SD.";

// Empty library and scan results
inline constexpr char cannot_open_library[] = "No se puede abrir la carpeta de juegos";
inline constexpr char empty_library[] = "Tu biblioteca está vacía";
inline constexpr char copy_port_folder[] = "Copia la carpeta completa de cada port en tu microSD.";
inline constexpr char keep_port_together[] = "Conserva el nombre del juego y guarda juntos el ejecutable y los datos.";
inline constexpr char desktop_zip_layout[] = "El ZIP completo de CoffeePort para PC ya incluye esta estructura.";
inline constexpr char check_sd_permissions[] = "Comprueba la microSD y sus permisos de escritura.";
inline constexpr char nested_folders[] = "Hay carpetas de más. Extrae el ZIP completo en la raíz de la microSD.";
inline constexpr char extract_full_zip[] = "Extrae el ZIP completo del port en la raíz de la microSD.";
inline constexpr char loose_nro[] = "Hay un NRO suelto. Copia su carpeta completa con game/code y game/content.";
inline constexpr char unconverted_source[] = "Se detectó un juego de Wii U sin convertir. Crea el port en CoffeePort para PC.";
inline constexpr char invalid_nro[] = "Comprueba si falta el NRO de CoffeePort, está dañado o hay varios candidatos.";
inline constexpr char incomplete_folder[] = "Se han omitido carpetas incompletas. Revisa game/code y game/content.";

// Button prompts
inline constexpr char confirm_cache_rebuild[] = "¿Guardar copia de la caché local y regenerarla al jugar?";
inline constexpr char confirm_cancel_controls[] = "X   Confirmar        B   Cancelar";
inline constexpr char refresh_controls[] = "R3   Actualizar biblioteca          B   Salir";
inline constexpr char play_controls[] = "A   Jugar          R3   Actualizar          B   Salir";
inline constexpr char library_controls[] = "A   Jugar      X   Editar      ZL / ZR   Pestañas      Y   Reconstruir caché      R3   Actualizar      B   Salir";
inline constexpr char edit_controls[] = "< >   Ajustar         ZL / ZR   Pestañas         A   Guardar         Y   Restaurar         B   Cancelar";
inline constexpr char switch_to_spanish[] = "-   Español";

inline constexpr char save_before_switch[] = "Guarda o cancela antes de cambiar de perfil.";
inline constexpr char theme[] = "Tema";
inline constexpr char exit_menu[] = "Salir";
inline constexpr char reload_menu[] = "Actualizar";
inline constexpr char open_menu[] = "Opciones";
inline constexpr char cache_menu[] = "Caché";
inline constexpr char play_menu[] = "Jugar";
inline constexpr char save_prefs_failed[] = "No se pudo guardar la preferencia del menú en la microSD.";
inline constexpr char report_back[] = "ZL / ZR   Pestañas         B   Volver";
inline constexpr char verify_engines[] = "Verificando actualizaciones del motor";
inline constexpr char reading_library[] = "Leyendo la biblioteca";
inline constexpr char update_unavailable[] = "Actualización no disponible. Revisa la versión instalada antes de iniciar.";
inline constexpr char short_return_hint[] = "En el juego, mantén Más y Menos 2 s para volver";
inline constexpr char return_hint[] = "En el juego, mantén L + R + Más + Menos 3 s para volver";
inline constexpr char back[] = "B   Volver";
inline constexpr const char* days[] = {"Dom","Lun","Mar","Mié","Jue","Vie","Sáb"};

} // namespace launcher_es
