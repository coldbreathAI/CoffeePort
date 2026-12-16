"""Human-facing status and bilingual reports. Identifiers and file names stay unchanged."""

import hashlib
import html
import re
import time
from urllib.parse import quote

from . import knowledge, memory, report, sd_layout
from .build import read, write
from .session_report import graphics_fields


def tr(lang, en, es):
    return es if lang == "es" else en


def resume_note(lang):
    return tr(
        lang,
        "This version supports the missing functions. Select Resume port in the project. CoffeePort checks the game and reuses verified work.",
        "Esta versión ya incluye las funciones pendientes. Pulsa Continuar port en el proyecto. CoffeePort comprobará el juego y reutilizará el trabajo verificado.",
    )


def missing_note(data, lang):
    n = len(report.missing_functions(data))
    if data["port"].get("preflight"):
        return tr(
            lang,
            "CoffeePort checked the game's requirements before compiling. "
            + ("One Wii U function is missing." if n == 1 else f"{n} Wii U functions are missing.")
            + " The project is saved. No package was created.",
            "CoffeePort comprobó los requisitos del juego antes de compilar. "
            + ("Falta una función de Wii U." if n == 1 else f"Faltan {n} funciones de Wii U.")
            + " El proyecto está guardado. No se generó ningún paquete.",
        )
    if n == 1:
        return tr(
            lang,
            "The built-in engine lacks one Wii U function this game needs. CoffeePort kept your work but could not create a Switch 2 package.",
            "Al motor de CoffeePort le falta una función de Wii U que necesita el juego. Se ha conservado el trabajo, pero no se ha podido crear el paquete para Switch 2.",
        )
    return tr(
        lang,
        "The built-in engine lacks "
        + (str(n) if n else "some")
        + " Wii U functions this game needs. CoffeePort kept your work but could not create a Switch 2 package.",
        "Al motor de CoffeePort le faltan "
        + (str(n) if n else "algunas")
        + " funciones de Wii U que necesita el juego. Se ha conservado el trabajo, pero no se ha podido crear el paquete para Switch 2.",
    )


def package_note(lang):
    return tr(
        lang,
        "Files checked on PC. Startup, graphics, sound and controls still need testing on Switch 2.",
        "Archivos comprobados en el PC. Falta probar en Switch 2 el arranque, la imagen, el sonido y los controles.",
    )


def install_note(info, lang):
    if note := sd_layout.instructions(info, lang):
        return note
    if info.get("update_zip"):
        return tr(
            lang,
            "Use the full ZIP for a new installation. If you already installed this edition with CoffeePort, use only the update.",
            "Usa el ZIP completo para instalar desde cero. Si ya instalaste esta edición con CoffeePort, usa solo la actualización.",
        )
    return tr(
        lang,
        "Only the full installation ZIP is available. Back up your saves before merging its files.",
        "Solo está disponible el ZIP de instalación completa. Haz una copia de tus partidas antes de combinar los archivos.",
    )


def readable(message, lang):
    s = str(message)
    if s.startswith("Falta un servicio de Wii U en el registro del ejecutable."):
        return tr(
            lang,
            "The linked executable is missing a Wii U service. No package was created. "
            "First missing symbol · " + s.rpartition(" · ")[2],
            s,
        )
    if s in (
        report.UNSUPPORTED_MESSAGE,
        report.LEGACY_UNSUPPORTED_MESSAGE,
    ) or s.startswith("Falta un perfil para esta edición"):
        return tr(
            lang,
            "CoffeePort could not package this edition. Your progress is saved. Rebuild the project when a compatible CoffeePort update is available.",
            report.UNSUPPORTED_MESSAGE,
        )
    if any(
        w in s.casefold()
        for w in (
            "funciones pendientes",
            "faltan funciones",
            "importaciones pendientes",
            "funciones sin implementar",
            "funciones sin resolver",
        )
    ):
        return missing_note({}, lang)
    if lang == "es":
        return s
    low = s.casefold()
    for words, en in [
        (
            ("catálogo de correcciones",),
            "Reinstall CoffeePort to restore the verified fix catalog.",
        ),
        (
            ("varias sesiones",),
            "This file contains multiple launches. Use a separate log for each session.",
        ),
        (
            ("compilador integrado", "motor integrado", "entorno de ejecución"),
            "Reinstall the complete CoffeePort package. The bundled compiler or runtime is missing or damaged.",
        ),
        (("cancelad",), "Cancelled. Completed stages have been kept."),
        (
            (
                "no hay suficiente espacio",
                "sin espacio",
                "no queda espacio",
                "not enough space",
            ),
            "Free up space or choose a different workspace in Settings.",
        ),
        (
            (
                "se conservan las fases",
                "no se encontró el zip",
                "un paquete ha cambiado",
                "ya hay una carpeta switch2",
                "guardado ha cambiado",
                "la biblioteca guardada",
                "otra carpeta de salida",
                "elige otro destino",
                "elige una salida nueva",
                "índice de archivos",
            ),
            "The previous result is missing or has changed. Use Rebuild to make a separate revision.",
        ),
        (
            ("copia incompleta", "incompleto", "faltan archivos", "archivo ausente"),
            "The copy is incomplete. Keep all parts together or select the original game folder.",
        ),
        (
            ("registro y el juego",),
            "The game and the log do not match. Select the same region and version.",
        ),
        (
            ("registro", "sesión", "registros"),
            "Select a game .log file or its logs folder. Each file must be 16 MiB or smaller.",
        ),
        (
            ("clave", "key", "cifrad", "cdecrypt", "disc reader"),
            "The disc reader could not open this copy. Select a readable, extracted code/content/meta folder.",
        ),
        (
            ("wux", "wud"),
            "The disc image could not be opened. Check that the copy is complete or choose an extracted game folder.",
        ),
        (
            ("contraseña", "password"),
            "Extract the password-protected archive before importing it.",
        ),
        (
            ("volumen", "parte ", "partido", "segmento"),
            "One or more archive parts are missing or inconsistent. Keep all volumes in one folder.",
        ),
        (
            ("juego base", "complementario"),
            "Add the matching base game. Updates and DLC are stored separately.",
        ),
        (
            ("requiere revisión",),
            "The translation needs further work. Your intermediate files are saved.",
        ),
        (
            ("un único", "varios rpx"),
            "Select a game folder with one main RPX or open one module for analysis.",
        ),
        (
            ("rpx", "rpl", "módulo"),
            "Check the executable and include the code, content and meta folders for a playable build.",
        ),
        (
            ("traductor.log",),
            "PowerPC to C translation stopped. Check the translation log in the project report.",
        ),
        (
            ("compilador.log",),
            "ARM64 compilation stopped. Check the build log in the project report.",
        ),
        (
            ("enlace", "fuera de la carpeta", "dentro de los datos", "fuera del juego"),
            "Use a local folder outside the game directory, without shortcuts or linked folders.",
        ),
        (
            ("permis", "acceso denegado"),
            "The folder is not writable. Select a workspace you can write to.",
        ),
        (
            (
                "no se encontraron",
                "no reconoc",
                "formato",
                "entrada",
                "archivo",
                "contenedor",
            ),
            "Check the file format and choose a complete game copy or a supported archive.",
        ),
        (
            ("sdk", "toolchain", "devkit", "herramienta", "entorno de ejecución"),
            "Check the bundled tools in Settings or reinstall the complete CoffeePort package.",
        ),
    ]:
        if any(w in low for w in words):
            return en
    if not re.search(
        r"[áéíóúñ]|(?:\b(?:los|para|de|el|no se|hay|una|las|la|juego|falta|carpeta|falló|copia)\b)",
        low,
    ):
        return s[:360]
    return "Processing stopped. Check the original copy and workspace. The previous files have been kept."


def state_text(status, lang):
    pairs = {
        "ready": ("Package built", "Paquete generado"),
        "pending": ("Incomplete", "Incompleto"),
        "missing_imports": ("Missing functions", "Faltan funciones"),
        "resume_port": ("Ready to resume", "Listo para continuar"),
        "unsupported_edition": ("Not supported yet", "Edición aún no compatible"),
        "error": ("Needs attention", "Requiere atención"),
        "arm64": ("ARM64 library", "Biblioteca ARM64"),
        "c": ("Translated", "Traducido"),
        "prepared": ("Inspected", "Analizado"),
        "update": ("Game update", "Actualización"),
        "dlc": ("Add-on", "Contenido extra"),
        "module": ("Module", "Módulo"),
        "homebrew": ("WUHB inspected", "WUHB analizado"),
        "branch": ("Unknown jump", "Salto desconocido"),
        "fatal": ("Fatal error", "Error fatal"),
        "crash": ("Crash", "Cierre"),
        "exit": ("Game exited", "Salida del juego"),
        "unknown": ("Inconclusive", "Sin confirmar"),
    }
    return tr(lang, *pairs.get(status, (status, status)))


def project_state(d, folder):
    port = report.port_summary(d, folder)
    if d.get("kind") in ("dlc", "update", "module", "homebrew"):
        return d["kind"]
    if port:
        if port["status"] == "pending" and d["port"].get("issue") == "missing_imports":
            return "resume_port" if memory.resumable(d) else "missing_imports"
        return "unsupported_edition" if port.get("unsupported") else port["status"]
    trans = d.get("translation", {})
    return "arm64" if trans.get("arm64") else "c" if trans else "prepared"


def review_text(r, lang):
    if r["status"] == "unknown" and r.get("incomplete") and not r.get("other"):
        return tr(
            lang,
            "The log is incomplete. The outcome of this session is unknown.",
            "El registro está incompleto. No se puede confirmar cómo terminó la sesión.",
        )
    if r.get("full") and r["status"] in ("verified", "rebuilt"):
        return tr(
            lang,
            "The console could not load its game data. Restore the verified full ZIP by merging its switch folder into the SD root. Keep the existing save folder.",
            "La consola no pudo cargar los datos del juego. Restaura el ZIP completo verificado combinando switch con la raíz de la SD. Conserva la carpeta save actual.",
        )
    return tr(
        lang,
        *{
            "regression": (
                "The fault also occurred on a build that contains the fix. Reapplying it would be unsafe. Keep the last working package.",
                "El fallo se repite en una versión que ya incluye la corrección. Se conserva el último paquete y no se repite el cambio.",
            ),
            "observed": (
                "A session on the updated engine ended without the same fault. This does not confirm the graphics or a full playthrough.",
                "Una sesión con el motor actualizado terminó sin repetir el fallo. El registro no permite confirmar la imagen ni una partida completa.",
            ),
            "verified": (
                "A verified update in your library already includes the correction. Install it and import a fresh session to check the result.",
                "Hay una actualización verificada con la corrección en tu biblioteca. Instálala y carga un registro nuevo para revisar el resultado.",
            ),
            "rebuilt": (
                "A separate revision was built and verified. Install its update and bring back a new session log.",
                "Se ha creado y verificado una revisión independiente. Instala su actualización y carga un nuevo registro.",
            ),
            "available": (
                "A matching correction is available for this build.",
                "Hay una corrección disponible para esta versión.",
            ),
            "needs_source": (
                "Select the original game or a previous full installation ZIP to retry. The edition will be checked before building.",
                "Selecciona el juego original o un ZIP de instalación completa para reintentar. CoffeePort comprobará la edición antes de compilar.",
            ),
            "unknown": (
                "No tested repair matches this fault. Nothing was changed. Save the log and check the project details.",
                "No hay una corrección probada para este fallo. Se conserva el proyecto. Guarda el registro y revisa el informe.",
            ),
            "unsupported": (
                "This version of CoffeePort can analyze the log but has no automatic repair for this edition.",
                "Esta versión de CoffeePort puede analizar el registro, pero no dispone de una reparación automática para esta edición.",
            ),
            "clear": (
                "No known repair was triggered. This does not confirm a normal exit.",
                "No se ha detectado ningún problema con reparación disponible. Esto no confirma una salida normal.",
            ),
        }[r["status"]],
    )


def stage(msg):
    s = msg.casefold()
    for key, terms in [
        ("repair", ("revisión ·",)),
        (
            "compatibility",
            (
                "compatibilidad ·",
                "motor automático",
                "importaciones",
                "funciones pendientes",
            ),
        ),
        ("check", ("validación ·", "port ·", "verificado los paquetes")),
        ("pack", ("paquete ·",)),
        ("link", ("enlace ·",)),
        ("compile", ("arm64", "biblioteca")),
        ("translate", ("traduc", "código c", "funciones candidatas")),
        ("verify", ("integridad", "sha-256", "archivos")),
        ("logs", ("sesión", "sesiones")),
        (
            "extract",
            ("conversión", "extray", "wud", "wux", "wua", "wup", "zip", "7z", "rar"),
        ),
    ]:
        if any(t in s for t in terms):
            return key
    return "detect"


STAGES = {
    "detect": ("Identifying the game", "Identificando el juego"),
    "extract": ("Reading the container", "Leyendo el contenedor"),
    "verify": ("Checking game files", "Comprobando archivos"),
    "translate": ("Translating PowerPC code", "Traduciendo código PowerPC"),
    "compile": ("Compiling for ARM64", "Compilando para ARM64"),
    "compatibility": ("Checking game compatibility", "Comprobando compatibilidad"),
    "link": ("Building the executable", "Generando el ejecutable"),
    "pack": ("Building SD packages", "Creando paquetes para la SD"),
    "check": ("Verifying packages", "Verificando paquetes"),
    "logs": ("Reading console sessions", "Leyendo sesiones de consola"),
    "repair": ("Checking known fixes", "Comprobando correcciones"),
}


ZIP_STAGES = {
    "source": ("Checking game files", "Comprobando archivos de origen"),
    "write_update": ("Writing update ZIP", "Escribiendo ZIP de actualización"),
    "write_full": ("Writing full ZIP", "Escribiendo ZIP completo"),
    "verify_update": (
        "Checking update contents",
        "Verificando el contenido de la actualización",
    ),
    "verify_full": (
        "Checking full ZIP contents",
        "Verificando el contenido del ZIP completo",
    ),
    "hash_update": (
        "Checking update ZIP checksum",
        "Comprobando la huella de la actualización",
    ),
    "hash_full": (
        "Checking full ZIP checksum",
        "Comprobando la huella del ZIP completo",
    ),
    "copy_update": ("Copying update ZIP", "Copiando ZIP de actualización"),
    "copy_full": ("Copying full ZIP", "Copiando ZIP completo"),
    "export_update": (
        "Checking exported update",
        "Verificando la actualización de destino",
    ),
    "export_full": (
        "Checking exported full ZIP",
        "Verificando el ZIP completo de destino",
    ),
}
_ZIP_EN = {es: en for en, es in ZIP_STAGES.values()}


class ZipMeter:
    """Track bytes within one operation and count only fully closed game files."""

    def __init__(self, log, stage, total, files=0):
        self.log = log
        self.label = ZIP_STAGES[stage][1]
        self.total = total
        self.files = files
        self._buffer = None
        self.done = self.closed = 0
        self.next_tick = 0
        self._show()

    def advance(self, size):
        self.done += size
        self._show()

    def file_done(self):
        self.closed += 1
        if self.closed < self.files:
            self._show()

    def digest(self, stream, cancelled):
        """Check cancellation within large files while preserving SHA-256 checks."""
        h = hashlib.sha256()
        if self._buffer is None:
            self._buffer = memoryview(bytearray(2 << 20))
        while size := stream.readinto(self._buffer):
            if cancelled():
                raise InterruptedError("Verificación cancelada.")
            h.update(self._buffer[:size])
            self.advance(size)
        return h.hexdigest()

    def finish(self):
        # The ZIP's central directory or the last checksum can still fail after
        # all payload bytes were processed. Only the caller can confirm success.
        self._show(complete=True)

    def _show(self, complete=False):
        if self.log is None:
            return
        now = time.monotonic()
        if not complete and now < self.next_tick:
            return
        self.next_tick = now + 0.25
        total = self.done if complete else self.total
        tenths = 1000 if complete else min(999, self.done * 1000 // max(1, total))
        percentage = (
            f"{tenths // 10},{tenths % 10}%" if tenths % 10 else f"{tenths // 10}%"
        )
        for unit, name in [(1 << 30, "GiB"), (1 << 20, "MiB"), (1 << 10, "KiB")]:
            if total >= unit:
                size = f"{self.done / unit:.2f}/{total / unit:.2f} {name}".replace(
                    ".", ","
                )
                break
        else:
            size = f"{self.done}/{total} B"
        counts = (
            f" · Archivos del juego {self.closed}/{self.files}" if self.files else ""
        )
        self.log(f"{self.label} · {percentage} · {size}{counts}")


def zip_step(text):
    """Return the localized phase and progress in tenths of a percent for Qt."""
    label, _, details = text.partition(" · ")
    if label not in _ZIP_EN and label not in _ZIP_EN.values():
        return None
    percent = re.match(r"(\d{1,3})(?:[,.](\d))?% · ", details)
    if percent:
        return label, int(percent[1]) * 10 + int(percent[2] or 0)
    return None


def short_progress(msg, lang):
    title, _, detail = msg.partition(" · ")
    if title == "Servicios pendientes" and detail.isdigit():
        return tr(lang, f"Missing Wii U functions · {detail}", msg)
    if title == "Shaders":
        if pc := re.fullmatch(r"PC (\d+)/(\d+) · DKSH (\d+)", detail):
            return tr(
                lang,
                f"Switch 2 shaders · {pc[1]}/{pc[2]} processed · {pc[3]} compiled on PC",
                f"Shaders de Switch 2 · {pc[1]}/{pc[2]} procesados · {pc[3]} compilados en PC",
            )
        if shaders := re.fullmatch(
            r"GFD (\d+) · PS (\d+) · VS (\d+) · SD \+\d+ B", detail
        ):
            return tr(
                lang,
                f"Shader sources for Switch 2 · {shaders[1]} GFD records · Pixel {shaders[2]} · Vertex {shaders[3]}",
                f"Fuentes de shaders para Switch 2 · {shaders[1]} registros GFD · Píxel {shaders[2]} · Vértice {shaders[3]}",
            )
        return "Shaders · " + detail.replace(
            "GPU runtime", tr(lang, "On demand", "Bajo demanda")
        )
    if msg == "Archivos · Inventario demasiado grande para la precarga.":
        return tr(
            lang, "File index too large for preloading. Files will load on demand.", msg
        )
    if title in _ZIP_EN:
        if lang == "es":
            return msg
        return (
            _ZIP_EN[title]
            + " · "
            + detail.replace(",", ".").replace("Archivos del juego", "Game files")
        )
    if msg.startswith(
        (
            "Port · Instalación y actualización listas",
            "Port · Instalación y actualización verificadas",
            "Port · Se han verificado los paquetes existentes.",
        )
    ):
        return tr(lang, "ZIP packages verified", "Paquetes ZIP verificados")
    kind = stage(msg)
    detail = re.search(r"(\d+(?:\.\d+)? GiB · )?\d+/\d+", msg)
    if msg.startswith("Solo análisis ·"):
        return tr(
            lang,
            "Analysis only · CoffeePort will save any code it can generate for this edition.",
            msg,
        )
    if msg.startswith(("Omitido ·", "Etapa pendiente ·")):
        return readable(msg.partition(" · ")[2], lang)
    return tr(lang, *STAGES[kind]) + ("  ·  " + detail[0] if detail else "")


def make_report(path, lang):
    """Render a localized summary without depending on the language used at build time."""
    root = path.parent
    esc = lambda text: html.escape(str(text), quote=True)
    t = lambda a, b: tr(lang, a, b)

    def link(target, label):
        return '<a href="' + quote(target) + '">' + esc(label) + "</a>"

    items = []
    if (root / "sesion.json").is_file():
        data = read(root / "sesion.json")
        title = t("Session report", "Informe de sesiones")
        if (root / "Revision.json").is_file():
            for check in read(root / "Revision.json")["checks"]:
                items.append(
                    "<article><h2>"
                    + esc(check["profile"] or t("Review", "Revisión"))
                    + "</h2><p>"
                    + esc(review_text(check, lang))
                    + "".join("</p><p>" + esc(s) for s in memory.notes(check, lang))
                    + "</p></article>"
                )
        for s in data["sessions"]:
            branch = s["branch"] or {}
            fields = [
                (t("Result", "Resultado"), state_text(s["status"], lang)),
                (
                    t("Version", "Versión"),
                    s.get("engine_version") or s.get("nexo_version") or s.get("build"),
                ),
                *graphics_fields(s, lang),
                (
                    "FPS · " + t("mean / final samples", "media / tramo final"),
                    str(s["fps"]["mean"] or "—")
                    + " / "
                    + str(s["fps"]["tail_mean"] or "—"),
                ),
                (t("Peak pause (ms)", "Pausa máxima (ms)"), s["hitches"]["peak_ms"]),
                (t("Audio gaps (ms)", "Cortes de audio (ms)"), s["audio"]["gaps_ms"]),
                ("GX2", ", ".join(s["gx2_formats"])),
                (
                    t(
                        "Unavailable dynamic functions or data",
                        "Funciones o datos dinámicos no disponibles",
                    ),
                    ", ".join(s.get("dynamic_imports", [])),
                ),
                (t("Jump target", "Destino del salto"), branch.get("target")),
                ("LR", branch.get("lr")),
                ("CTR", branch.get("ctr")),
            ]
            items.append(
                "<article><h2>"
                + esc(s["name"])
                + "</h2>"
                + "".join(
                    "<div>"
                    + esc(k)
                    + "<strong>"
                    + esc(v if v is not None and v != "" else "—")
                    + "</strong></div>"
                    for k, v in fields
                )
                + "</article>"
            )
        items.append(
            t(
                "Averages include loading. The final interval covers up to three samples.",
                "La media incluye las cargas. El tramo final agrupa hasta tres muestras.",
            )
        )
    else:
        d = read(root / "manifest.json")
        title = d["title"]
        info = report.port_summary(d, root)
        status = project_state(d, root)
        fields = [
            (t("Status", "Estado"), state_text(status, lang)),
            ("Title ID", d["title_id"]),
            (t("Game version", "Versión del juego"), d["version"]),
            (t("Files", "Archivos"), d["files"]),
            (t("Size", "Tamaño"), report._size(d["bytes"]).replace(",", t(".", ","))),
        ]
        if status == "ready":
            detail = d["port"]
            if detail.get("author"):
                fields.append((t("Port author", "Autor del port"), detail["author"]))
            if detail.get("version"):
                fields.append(
                    (t("Port version", "Versión del port"), detail["version"])
                )
            if shader := report.shader_summary(detail):
                gfd, pixel, vertex = shader
                fields.extend([
                    (t("GFD records found", "Registros GFD encontrados"), gfd),
                    (t("Pixel sources in the port", "Fuentes de píxel incluidas"), pixel),
                    (t("Vertex sources in the port", "Fuentes de vértice incluidas"), vertex),
                ])
                if (native := report.native_count(detail)) is not None:
                    fields.append((t("Switch 2 shaders compiled on PC", "Shaders de Switch 2 compilados en PC"), native))
        functions = (d.get("translation") or {}).get("functions")
        if functions is not None:
            fields.append(
                (t("Translated functions", "Funciones traducidas"), functions)
            )
        if (d.get("port") or {}).get("engine") == "generic":
            fields.append(
                (
                    t("Build method", "Método de compilación"),
                    t("Automatic", "Automático"),
                )
            )
        if status in ("unsupported_edition", "missing_imports", "resume_port") and d.get(
            "translation", {}
        ).get("arm64"):
            fields.append(("ARM64", t("Library built", "Biblioteca compilada")))
            fields.append(("Switch 2", t("No package", "Sin paquete")))
        items.append(
            "<article>"
            + "".join(
                "<div>"
                + esc(k)
                + "<strong>"
                + esc(v if v is not None else "—")
                + "</strong></div>"
                for k, v in fields
            )
        )
        detail = d.get("port") or {}
        if status == "ready":
            if report.shader_summary(detail):
                items.append(
                    "<p>" + t(
                        "One file can contain many GFD records, including duplicates. The console reuses its cache and compiles missing shaders as space allows. Other effects are prepared during play.",
                        "Un archivo puede contener muchos registros GFD, incluso repetidos. La consola reutiliza su caché y compila los shaders pendientes según el espacio disponible. Otros efectos se preparan al jugar.",
                    ) + "</p>"
                )
            items.extend(
                "<p>" + esc(s) + "</p>"
                for s in knowledge.describe(detail.get("knowledge"), lang)
            )
        libraries = detail.get("guest_libraries", [])
        if isinstance(libraries, list) and libraries:
            items.append(
                "<p>"
                + t(
                    "Additional Wii U libraries cannot be linked yet.",
                    "Aún no se pueden enlazar estas bibliotecas de Wii U.",
                )
                + " "
                + esc(", ".join(str(x) for x in libraries))
                + "</p>"
            )
        if status == "ready":
            if detail.get("engine") == "generic":
                items.append(
                    "<p>"
                    + t(
                        "One player offline. GamePad mode reads motion on supported controllers. Network services and the camera are unavailable.",
                        "Un jugador sin conexión. El modo GamePad lee el movimiento de los mandos compatibles. La red y la cámara no están disponibles.",
                    )
                    + "</p>"
                )
            items.append(
                "<p>"
                + package_note(lang)
                + "</p><p>"
                + esc(install_note(info, lang))
                + "</p>"
            )
        elif status == "homebrew":
            items.append(
                "<p>"
                + t(
                    "CoffeePort extracted this Wii U homebrew app and inspected its RPX. WUHB analysis does not create a Switch 2 NRO.",
                    "CoffeePort ha extraído esta aplicación homebrew de Wii U y ha analizado su RPX. El análisis de un WUHB no genera un NRO para Switch 2.",
                )
                + "</p>"
            )
        elif status == "resume_port":
            items.append("<p>" + resume_note(lang) + "</p>")
        elif status == "missing_imports":
            items.append("<p>" + missing_note(d, lang) + "</p>")
            symbols = report.missing_functions(d)
            if symbols:
                items.append(
                    "<details><summary>"
                    + t("Functions to implement", "Funciones pendientes de implementar")
                    + f' · {len(symbols)}</summary><ul class="symbols">'
                    + "".join(
                        "<li><code>" + esc(symbol) + "</code></li>"
                        for symbol in symbols
                    )
                    + "</ul></details>"
                )
            items.append(
                "<p>"
                + t(
                    "When an update adds these functions, open this project and choose Resume port.",
                    "Cuando una actualización incorpore estas funciones, abre este proyecto y pulsa Continuar port.",
                )
                + "</p>"
            )
        elif status == "error" and info.get("trace"):
            message = report.build_failure(root, info["trace"], lang)
            items.append(
                '<p class="failure">'
                + esc(message or readable(info["message"], lang))
                + "</p>"
            )
        elif not libraries:
            items.append("<p>" + esc(readable(info.get("message", ""), lang)) + "</p>")
        for key, label in (
            ("zip", t("Full installation", "Instalación completa")),
            ("update_zip", t("Update", "Actualización")),
            ("diagnostic", t("Diagnostics", "Diagnóstico")),
            (
                "trace",
                t("Translation log", "Registro de traducción")
                if info.get("trace") == "traductor.log"
                else t("Build log", "Registro de compilación"),
            ),
        ):
            if info.get(key):
                items.append(link(info[key], label))
        items.append("</article>")
        modules = d.get("modules", [])
        if modules:
            items.append(
                "<h2>"
                + t("Module inventory", "Inventario de módulos")
                + "</h2><p>"
                + t(
                    "These lists show names found in the modules. Some may be optional. CoffeePort lists confirmed missing functions separately in the build result above.",
                    "Estas listas muestran los nombres encontrados en los módulos. Algunos pueden ser opcionales. CoffeePort indica por separado las funciones que faltan en el resultado de la compilación.",
                )
                + "</p>"
            )
        for mod in modules:
            items.append("<article><h3>" + esc(mod["name"]) + "</h3>")
            libraries = {
                lib: names for lib, names in mod.get("imports", {}).items() if names
            }
            if mod.get("built_in_exports"):
                items.append(
                    "<p>"
                    + t(
                        "CoffeePort provides this system library. Verified exports",
                        "CoffeePort incorpora esta biblioteca del sistema. Funciones comprobadas",
                    )
                    + " · "
                    + esc(mod["built_in_exports"])
                    + "</p>"
                )
                libraries = {}
            total = sum(len(names) for names in libraries.values())
            declared = mod.get("declared_import_count")
            if declared is not None:
                items.append(
                    "<p>"
                    + t("Declared names", "Nombres declarados")
                    + " · "
                    + esc(declared)
                    + "</p>"
                )
            hints = mod.get("dynamic_modules")
            if isinstance(hints, list) and hints:
                items.append(
                    "<p>"
                    + t(
                        "References to libraries loaded at runtime (some may be optional)",
                        "Referencias a bibliotecas que se cargan al ejecutar el juego (pueden ser opcionales)",
                    )
                    + " · "
                    + esc(", ".join(str(s) + ".rpl" for s in hints))
                    + "</p>"
                )
            if libraries:
                items.append(
                    "<details><summary>"
                    + t("Imported names", "Nombres importados")
                    + f" · {total}</summary>"
                )
            for lib, functions in libraries.items():
                items.append(
                    "<details><summary>"
                    + esc(lib)
                    + " · "
                    + str(len(functions))
                    + '</summary><ul class="symbols">'
                    + "".join(
                        "<li><code>" + esc(name) + "</code></li>" for name in functions
                    )
                    + "</ul></details>"
                )
            if libraries:
                items.append("</details>")
            if mod.get("sha256"):
                items.append(
                    "<small>SHA-256 · <code>" + esc(mod["sha256"]) + "</code></small>"
                )
            items.append("</article>")
    out = root / ("Report.html" if lang == "en" else "Resumen.html")
    write(
        out,
        f"""<!doctype html><html lang="{lang}"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
    <meta http-equiv="Content-Security-Policy" content="default-src 'none';style-src 'unsafe-inline';base-uri 'none'">
    <title>{esc(title)} · CoffeePort</title><style>body{{background:#0b1019;color:#edf4fd;max-width:850px;margin:6vh auto;padding:24px;font:16px/1.6 'Segoe UI',sans-serif;overflow-wrap:anywhere}}b,code,summary{{color:#6be4d0}}article{{background:#131e2d;border:1px solid #253549;padding:24px;border-radius:16px;margin:18px 0}}h2,h3{{margin:0 0 14px}}div{{display:flex;justify-content:space-between;gap:14px;border-bottom:1px solid #293546;padding:8px 0;color:#acbed1}}strong{{color:#edf4fd}}a{{color:#072726;background:#62e1ce;display:inline-block;padding:8px 16px;margin:8px 10px 0 0;border-radius:8px;text-decoration:none}}details{{margin:12px 0}}
    .failure{{border-left:3px solid #f2b66f;padding:12px 16px;background:#302822;color:#ffddbb}}
    small,small code{{color:#acbed1}}summary{{cursor:pointer}}details details{{margin-left:18px}}
    .symbols{{max-height:18rem;overflow:auto;list-style:none;padding:12px;background:#0b1019;border-radius:8px}}
    </style></head>
    <body><b>CoffeePort &nbsp; / &nbsp; Wii U → Switch 2</b><h1>{esc(title)}</h1>{"".join(items)}</body></html>""",
    )
    return out
