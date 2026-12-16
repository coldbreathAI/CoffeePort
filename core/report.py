"""Informe local autónomo de CoffeePort. Todos los nombres del juego se tratan como texto."""

from html import escape
from pathlib import Path, PureWindowsPath
from urllib.parse import quote

from . import sd_layout

_KINDS = {
    "base": "Juego base",
    "update": "Actualización",
    "dlc": "Contenido adicional",
    "module": "Módulo independiente",
    "homebrew": "Aplicación homebrew de Wii U",
    "unknown": "Tipo sin identificar",
    "demo": "Demo",
}
UNSUPPORTED_MESSAGE = "Esta edición aún no se puede empaquetar. CoffeePort ha conservado el trabajo realizado. Puedes volver a compilar el proyecto cuando haya una actualización compatible."
LEGACY_UNSUPPORTED_MESSAGE = UNSUPPORTED_MESSAGE.replace("CoffeePort", "Nexo")
_PORT_STAGES = {
    "ready": "Port listo",
    "pending": "Proceso pendiente",
    "error": "Error al crear el port",
}

_STYLE = """
*{box-sizing:border-box}
:root{color-scheme:dark;--bg:#0b1019;--panel:#131d2b;--line:#283648;--muted:#a3b5c9;
      --ink:#f2f6fb;--accent:#69e4c4;--pending:#f9c580}
body{margin:0;background:var(--bg);color:var(--ink);font:16px/1.55 "Segoe UI",system-ui,sans-serif}
main{width:min(90%,1020px);margin:auto;padding:28px 0 64px;overflow-wrap:anywhere}
header,.brand,summary,.meta{display:flex;align-items:center;gap:12px}
header,summary{justify-content:space-between}
header{padding-bottom:23px;border-bottom:1px solid var(--line);margin-bottom:38px}
.brand{font-weight:700;font-size:23px;letter-spacing:-.7px}
.brand svg{color:var(--accent);flex:none}
.brand span{font-size:14px;letter-spacing:0;font-weight:500;color:var(--muted);
            margin-left:6px;padding-left:17px;border-left:1px solid var(--line)}
a{font-size:14px;color:var(--accent);text-decoration:none;padding:6px 0}
a:hover{text-decoration:underline}
:focus-visible{outline:2px solid var(--accent);outline-offset:3px}
h1,h2,h3,p,dl,dd{margin:0}
h1{font-size:clamp(28px,4.2vw,46px);letter-spacing:-.035em;line-height:1.13;
   margin:10px 0 16px;text-wrap:balance}
h2{font-size:22px;letter-spacing:-.55px;line-height:1.3}
h3{font-size:16px;margin:20px 0 8px}
.kicker,dt{font-weight:600;letter-spacing:.07em;text-transform:uppercase;font-size:12px}
.kicker,.done,.ok{color:var(--accent)}
.meta,.hint,dt,footer{color:var(--muted)}
.meta{flex-wrap:wrap;font-size:14px;gap:5px 18px}
code{font:14px/1.55 Consolas,monospace}
.steps{padding:0;display:grid;grid-template-columns:repeat(4,1fr);gap:8px;
       margin:30px 0;list-style:none;color:var(--muted);font-size:14px;font-weight:600}
.steps li{border-top:3px solid var(--line);padding-top:10px}
.steps .done{border-color:var(--accent)}
.steps .last{border-top-style:dashed}
.last,.attention,.notice h2{color:var(--pending)}
section{margin-top:32px}
.panel{border:1px solid var(--line);border-radius:15px;background:var(--panel);padding:22px 24px}
dl{display:grid;grid-template-columns:2fr repeat(3,1fr);gap:20px}
dt{margin-bottom:4px}
dd{font-size:18px;font-weight:600;line-height:1.3;font-variant-numeric:tabular-nums}
.notice{border-color:#5a4730;background:#211e1b}
.notice h2{font-size:18px}
.notice ul{padding-left:19px;margin:8px 0 0}
.notice li+li{margin-top:5px}
.port{margin:0 0 20px}
.port.ready{border-color:#286357;background:#112b2b}
.port.ready h2{color:var(--accent)}
.port.error h2,.steps .error,.error{color:#ff9f9f}
.downloads{display:flex;flex-wrap:wrap;gap:12px;margin:15px 0 6px}
.downloads a{font-weight:600;background:#223d42;border-radius:8px;padding:8px 14px}
.downloads a:first-child{background:var(--accent);color:#082522}
.hint,footer{font-size:14px;margin-top:8px}
.translation dl{grid-template-columns:repeat(3,1fr);margin:18px 0}
.translation dd{font-size:26px}
article{margin-top:16px}
.title{font-size:19px;font-weight:600;line-height:1.4;margin:0 0 6px}
.counts{display:flex;flex-wrap:wrap;gap:6px 20px;font-size:15px;margin-top:16px}
details{border-top:1px solid var(--line)}
summary{cursor:pointer;list-style:none;padding:11px 0;font-weight:600;line-height:1.4}
summary::-webkit-details-marker{display:none}
summary:before{content:"+";width:1em;color:var(--accent);font:18px Consolas,monospace}
details[open] summary:before{content:"−"}
summary:hover{color:var(--accent)}
summary span{margin-left:auto;color:var(--muted);font-size:14px}
.symbols{list-style:none;margin:0 0 16px;padding:12px 16px;max-height:23rem;overflow:auto;
         background:var(--bg);border-radius:9px}
.symbols li+li{margin-top:4px}
.digest{margin-top:16px;color:var(--muted);font-size:12px}
.digest code{font-size:12px;user-select:all}
footer{margin-top:32px;border-top:1px solid var(--line);padding-top:18px}
@media(max-width:720px){
  main{padding:20px 0 42px}.brand span{display:none}header{margin-bottom:25px}
  .steps,dl,.translation dl{grid-template-columns:repeat(2,minmax(0,1fr));row-gap:16px}
  .steps{font-size:13px}.panel{padding:16px}section{margin-top:24px}
}
"""


def _number(value):
    return f"{int(value):,}".replace(",", " ") if value is not None else "—"


def _size(value):
    if value is None:
        return "—"
    size = int(value)
    for unit in ("B", "KiB", "MiB", "GiB", "TiB"):
        if size < 1024 or unit == "TiB":
            return (
                f"{size} B" if unit == "B" else f"{size:.2f} {unit}".replace(".", ",")
            )
        size /= 1024


def _available(project, relative):
    if project is None:
        return True
    try:
        file = project.resolve() / relative
        return file.resolve() == file and file.is_file()
    except (OSError, RuntimeError, ValueError):
        return False


def _archive(value, project):
    """Keep package links inside this project's Switch2 directory, including after relocation."""
    if not isinstance(value, str) or not value:
        return ""
    path = PureWindowsPath(value)
    if (
        path.suffix.casefold() != ".zip"
        or path.parent.name.casefold() != "switch2"
        or ".." in path.parts
        or ":" in path.name
        or "://" in value
        or "\x00" in value
        or (
            project is not None
            and path.parent.parent.name
            and path.parent.parent.name.casefold() != project.name.casefold()
        )
    ):
        return ""
    relative = f"Switch2/{path.name}"
    return relative if _available(project, relative) else ""


def missing_functions(data):
    """Only final unresolved imports block the build. Name comparisons are advisory."""
    port = data.get("port")
    if not isinstance(port, dict) or port.get("issue") != "missing_imports":
        return []
    values = port.get("missing_imports")
    if not isinstance(values, list):
        return []
    return sorted({v for v in values if isinstance(v, str) and v.strip()})


def build_failure(project, trace, lang="es"):
    """Describe only the active build log. Never insert a traceback or local paths."""
    if not project or trace not in ("traductor.log", "compilador.log"):
        return ""
    if not _available(project, trace):
        return ""
    try:
        with (project / trace).open("rb") as stream:
            stream.seek(max(0, stream.seek(0, 2) - 8192))
            tail = stream.read(8192).decode("utf-8", "replace").rstrip()
    except OSError:
        return ""
    last = tail.rpartition("\n")[2].strip()
    es = lang == "es"
    if trace == "traductor.log":
        if last == "ValueError: RPX name length or aggregate name budget exceeds limit":
            return (
                "El traductor alcanzó su límite interno al leer los nombres de los símbolos del RPX. "
                "La traducción se detuvo antes de generar el paquete para Switch 2. "
                "Con una versión de CoffeePort que admita tablas de nombres más grandes, abre el proyecto y pulsa Recompilar."
                if es else
                "The translator reached its internal limit while reading symbol names in the RPX. "
                "Translation stopped before CoffeePort could create the Switch 2 package. "
                "Open this project in a version of CoffeePort that supports larger name tables and choose Rebuild."
            )
        return (
            "La traducción de PowerPC a C se detuvo. Abre el registro de traducción para consultar el último error."
            if es else
            "PowerPC to C translation stopped. Open the translation log to see the last error."
        )
    return (
        "La compilación para ARM64 se detuvo. Abre el registro de compilación para consultar el último error."
        if es else
        "ARM64 compilation stopped. Open the build log to see the last error."
    )


def shader_summary(port):
    """Report only what the verified link stage actually packed."""
    info = port.get("shader_sources") if isinstance(port, dict) else None
    if not isinstance(info, dict) or info.get("scanned") is not True:
        return None
    values = [info.get(k) for k in ("gfd", "pixel", "vertex", "bytes")]
    if any(type(n) is not int or n < 0 for n in values):
        return None
    gfd, pixel, vertex, size = values
    if (
        pixel + vertex > 4096
        or not 4 <= size <= 16 << 20
        or (size == 4) != (pixel + vertex == 0)
    ):
        return None
    return gfd, pixel, vertex


def native_count(port):
    """Old project receipts contain only GLSL. Never present those as DKSH."""
    summary = shader_summary(port)
    if not summary:
        return None
    info = port["shader_sources"]
    count = info.get("native")
    size = info.get("native_bytes")
    if (type(count) is int and type(size) is int and 0 <= count <= sum(summary[1:])
            and ((count == 0 and size == 0) or (count and 16 + 657 * count <= size <= 24 << 20))):
        return count
    return None


def port_summary(data, project=None):
    """Share normalized states and project-relative paths among the GUI and local reports."""
    raw = data.get("port")
    if not isinstance(raw, dict) or not raw:
        return {}
    status = raw.get("status")
    if status not in ("ready", "pending", "error"):
        status = "error"
    message = str(raw.get("message") or "")
    issue = raw.get("issue")
    if status == "pending" and (
        message.startswith("Falta un perfil para esta edición")
        or message == LEGACY_UNSUPPORTED_MESSAGE
    ):
        issue = "unsupported_edition"
        message = UNSUPPORTED_MESSAGE
    unsupported = status == "pending" and issue == "unsupported_edition"
    missing = status == "pending" and issue == "missing_imports"
    package = update = diagnostic = trace = ""
    if status == "ready":
        package = _archive(raw.get("zip"), project)
        if not package:
            status, message = (
                "error",
                "No se encontró el ZIP completo en la carpeta Switch2 del proyecto.",
            )
        else:
            update = _archive(raw.get("update_zip"), project)
            if update.casefold() == package.casefold():
                update = ""
            if not update and raw.get("update_zip"):
                message = "El ZIP completo está disponible. Falta el ZIP de actualización independiente."
    if (
        status == "pending"
        and raw.get("diagnostic") == "Diagnostico-port.json"
        and _available(project, "Diagnostico-port.json")
    ):
        diagnostic = "Diagnostico-port.json"
    if status == "error" and project is not None:
        for name in ("traductor.log", "compilador.log"):
            if name in message and _available(project, name):
                trace = name
                break
    stage = _PORT_STAGES[status]
    if unsupported:
        stage = "Edición aún no compatible"
    elif missing:
        stage = "Faltan funciones"
    elif status == "ready" and (raw.get("engine") or raw.get("nro_sha256")):
        stage = "Paquete generado"
    return {
        "status": status,
        "stage": stage,
        "unsupported": unsupported,
        "profile": str(raw.get("profile") or ""),
        "author": str(raw.get("author") or ""),
        "version": str(raw.get("version") or ""),
        "message": message,
        "zip": package,
        "update_zip": update,
        "sd_prefix": sd_layout.installed_path(raw.get("sd_prefix")),
        "diagnostic": diagnostic,
        "trace": trace,
    }


def _port_version(version):
    """Keep arbitrary user labels intact, including a leading v or V."""
    return ("v" if version[:1].isdigit() else "") + escape(version)


def _downloads(port):
    links = []
    for key, label in (
        ("zip", "ZIP completo"),
        ("update_zip", "ZIP de actualización"),
        ("diagnostic", "Ver diagnóstico"),
        ("trace", "Ver registro del error"),
    ):
        if port.get(key):
            links.append(f'<a href="{quote(port[key])}">{label}</a>')
    return '<div class="downloads">' + "".join(links) + "</div>" if links else ""


def _port_panel(port, data, project=None):
    if not port:
        return ""
    ready = port["status"] == "ready"
    style = "ready" if ready else "notice " + port["status"]
    title = port["stage"]
    if port["version"]:
        title += " · " + _port_version(port["version"])
    details = []
    if ready and port.get("author"):
        details.append("Autor del port · " + escape(port["author"]))
    if data["port"].get("engine") == "generic":
        details.append("Motor automático")
        if ready:
            details.append("Un jugador sin conexión. No se ofrecen servicios de red, cámara ni giroscopio físico.")
    elif port["profile"]:
        details.append(f"Edición · {escape(port['profile'])}")
    if port["message"] and not ready:
        details.append(escape(build_failure(project, port.get("trace")) or port["message"]))
    detail = "".join(f'<p class="hint">{text}</p>' for text in details)
    if port["status"] == "pending" and data["port"].get("issue") == "missing_imports":
        if data["port"].get("preflight"):
            detail += "<p>Comprobación previa completada. El proyecto queda guardado sin iniciar la compilación.</p>"
        else:
            detail += "<p>Se conserva el código generado. Para crear el paquete, CoffeePort necesita incorporar las funciones que requiere esta edición.</p>"
        symbols = missing_functions(data)
        if symbols:
            detail += _groups(
                "Compatibilidad del motor", {"Funciones pendientes": symbols}
            )
    if ready:
        tip = "Usa el ZIP completo para instalar desde cero."
        if port["update_zip"]:
            tip += " Si ya instalaste esta misma edición con CoffeePort, utiliza solo la actualización."
        else:
            tip += " Esta instalación no incluye un ZIP de actualización independiente."
        detail += '<p class="attention">Archivos verificados en el PC. Falta probar en Switch 2 el arranque, la imagen, el sonido y los controles.</p>'
        detail += f'<p class="hint">{escape(sd_layout.instructions(port, "es") or tip)}</p>'
    return f'<section class="panel port {style}"><h2>{title}</h2>{detail}{_downloads(port)}</section>'


def _metrics(items):
    return (
        "<dl>"
        + "".join(
            f"<div><dt>{label}</dt><dd>{value}</dd></div>" for label, value in items
        )
        + "</dl>"
    )


def _groups(heading, libraries):
    parts = []
    for name, symbols in sorted(
        libraries.items(), key=lambda item: (-len(item[1]), item[0])
    ):
        if symbols:
            rows = "".join(
                f"<li><code>{escape(symbol)}</code></li>" for symbol in symbols
            )
            parts.append(
                f"<details><summary>{escape(name)}<span>{_number(len(symbols))}</span>"
                f'</summary><ul class="symbols">{rows}</ul></details>'
            )
    return f"<h3>{heading}</h3>" + "".join(parts) if parts else ""


def _module(mod):
    name = escape(mod.get("name") or "Módulo sin nombre")
    meta = [escape(mod["architecture"])] if mod.get("architecture") else []
    if mod.get("size") is not None:
        meta.append(_size(mod["size"]))
    if mod.get("entry") is not None:
        meta.append(f"<code>0x{int(mod['entry']):08X}</code>")
    if mod.get("import_count") is not None:
        meta.append(f"Importaciones · {_number(mod['import_count'])}")
    if mod.get("declared_import_count") is not None:
        meta.append(f"Nombres declarados · {_number(mod['declared_import_count'])}")
    body = "".join(f"<span>{item}</span>" for item in meta)
    hle = mod.get("hle")
    if mod.get("built_in_exports"):
        check = (
            '<p class="ok">Biblioteca del sistema cubierta por el motor integrado. '
            f'Funciones comprobadas · {_number(mod["built_in_exports"])}</p>'
            '<p class="hint">Este juego utiliza la implementación de CoffeePort. '
            'Las dependencias internas de la biblioteca original no se necesitan.</p>'
        )
    elif hle:
        pending = hle.get("unmatched") or {}
        missing = hle.get("unmatched_count", sum(map(len, pending.values())))
        check = (
            f'<div class="counts"><span>Funciones comparadas · {_number(hle.get("function_count"))}</span>'
            f'<span class="ok">Con coincidencia · {_number(hle.get("matched_count"))}</span>'
            f'<span class="attention">Sin coincidencia · {_number(missing)}</span></div>'
        )
        check += _groups("Nombres sin coincidencia en la comparación inicial", pending)
        check += _groups(
            "Datos importados sin comparar",
            hle.get("data_imports") or mod.get("data_imports") or {},
        )
    else:
        check = '<p class="hint">Este módulo está pendiente de comparación con las funciones de referencia.</p>'
        check += _groups("Importaciones sin comparar", mod.get("imports") or {})
    hints = mod.get("dynamic_modules", ())
    if isinstance(hints, list) and hints:
        check += (
            '<p class="hint">Referencias a bibliotecas de carga dinámica, algunas opcionales · '
            + escape(", ".join(str(name) + ".rpl" for name in hints)) + "</p>"
        )
    digest = (
        f'<p class="digest">SHA-256 · <code>{escape(mod["sha256"])}</code></p>'
        if mod.get("sha256")
        else ""
    )
    return (
        f'<article class="panel"><h3 class="title">{name}</h3><div class="meta">{body}</div>'
        f"{check}{digest}</article>"
    )


def render(data: dict, project: Path | None = None) -> str:
    """Genera HTML sin scripts ni dependencias de red, junto a manifest.json."""
    title = escape(
        data.get("title") or data.get("title_id") or "Título sin identificar"
    )
    kind = _KINDS.get(data.get("kind"), _KINDS["unknown"])
    meta = "".join(
        f"<code>{escape(data[key])}</code>"
        for key in ("title_id", "product_code")
        if data.get(key)
    )
    if data.get("version") is not None:
        meta += f"<span>Versión {_number(data['version'])}</span>"
    modules = data.get("modules") or []
    tr = data.get("translation") or {}
    arm = tr.get("arm64") is True
    generated = arm or bool(tr.get("files"))
    port = port_summary(data, project)
    ready = port.get("status") == "ready"
    final_step = (
        "done" if ready else "last error" if port.get("status") == "error" else "last"
    )
    steps = (
        '<li class="done">Preparado</li>'
        + (
            '<li class="done">C generado</li>'
            if generated
            else "<li>Generación de C pendiente</li>"
        )
        + (
            '<li class="done">Biblioteca ARM64</li>'
            if arm
            else "<li>Biblioteca ARM64 pendiente</li>"
        )
        + f'<li class="{final_step}">{port.get("stage", "Port jugable pendiente")}</li>'
    )
    if data.get("kind") == "homebrew":
        steps = '<li class="done">WUHB analizado</li><li>Sin paquete para Switch 2</li>'
    overview = _metrics(
        [
            ("Formato de origen", escape(data.get("format") or "Sin identificar")),
            ("Archivos", _number(data.get("files"))),
            ("Tamaño total", _size(data.get("bytes"))),
            ("Módulos", _number(len(modules))),
        ]
    )
    notes = "".join(
        f"<li>{escape(text)}</li>"
        for text in data.get("warnings") or []
        if text != port.get("message")
    )
    warnings = (
        f'<section class="panel notice"><h2>Conviene revisar</h2><ul>{notes}</ul></section>'
        if notes
        else ""
    )
    translation = ""
    if tr:
        figures = _metrics(
            [
                ("Funciones", _number(tr.get("functions"))),
                ("Archivos de C", _number(tr.get("files"))),
                (
                    "Posiciones marcadas en C"
                    if arm and tr.get("has_unimplemented") is False
                    else "Instrucciones sin traducir",
                    _number(tr.get("unhandled")),
                ),
            ]
        )
        translation = f'<section class="panel translation"><h2>Traducción de PowerPC a C</h2>{figures}</section>'
        if tr.get("validation"):
            proof = tr["validation"]
            translation += (
                '<section class="panel"><h2>Prueba de cálculo en ARM64</h2>'
                f"<p>Se verificaron {_number(proof['cases'])} casos de {_number(proof['functions'])} "
                f"funciones de enteros en {escape(proof['backend'])}. En cada caso coincidieron "
                f"los {_number(proof['compared_registers'])} registros de propósito general.</p>"
                '<p class="hint">La prueba cubre funciones sencillas sin llamadas externas. '
                "La imagen, el sonido y los controles se comprueban en la consola.</p></section>"
            )
    if ready and (shader := shader_summary(data.get("port"))):
        gfd, pixel, vertex = shader
        figures = _metrics([
            ("Registros GFD", _number(gfd)),
            ("Fuentes de píxel", _number(pixel)),
            ("Fuentes de vértice", _number(vertex)),
        ])
        if (native := native_count(data.get("port"))) is not None:
            figures += _metrics([("Shaders compilados en PC para Switch 2", _number(native))])
        translation += (
            f'<section class="panel"><h2>Preparación gráfica en PC</h2>{figures}'
            '<p class="hint">Un archivo puede contener muchos registros, incluso repetidos. '
            'La consola reutiliza su caché y compila las fuentes pendientes según el espacio disponible. '
            'Otros efectos se preparan durante la partida.</p></section>'
        )
    if data.get("files_sha256"):
        overview += '<p><a href="Archivos.sha256">Ver las huellas SHA-256 de los archivos ↗</a></p>'
    if modules:
        comparison = (
            '<p class="hint">La comparación inicial revisa nombres de funciones. '
            "Algunas pueden ser opcionales. Solo las funciones que CoffeePort identifica como "
            "pendientes en el resultado de la compilación impiden crear el paquete por ese motivo.</p>"
            if any(m.get("hle") for m in modules)
            else ""
        )
        content = comparison + "".join(_module(mod) for mod in modules)
    else:
        content = '<p class="hint">No se han analizado módulos RPX o RPL en este contenido.</p>'
    if ready:
        footer = (
            "Extrae el ZIP en el PC y combina la carpeta switch con la de la microSD. "
            "Comprueba el funcionamiento en la consola y conserva el paquete en privado."
        )
    elif data.get("kind") == "homebrew":
        footer = "Puedes consultar los módulos y los archivos extraídos. CoffeePort no empaqueta aplicaciones WUHB como NRO."
    elif port:
        footer = "Los resultados de las etapas completadas se conservan en la carpeta del proyecto."
    else:
        footer = (
            "Para preparar la instalación, añade el juego en CoffeePort. "
            "CoffeePort comprobará automáticamente si admite esta edición."
        )
    return f"""<!doctype html>
<html lang="es"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'unsafe-inline'; base-uri 'none'">
<title>{title} · CoffeePort</title><style>{_STYLE}</style></head>
<body><main>
<header><div class="brand"><svg aria-hidden="true" width="30" height="30" viewBox="0 0 32 32">
<path fill="currentColor" d="M2 28V4H8L24 20V4H30V28H24L8 12V28Z"/></svg>
CoffeePort<span>Wii U → Switch 2</span></div><a href="manifest.json">Abrir manifest.json ↗</a></header>
<div class="kicker">{kind}</div><h1>{title}</h1><div class="meta">{meta}</div>
<ol class="steps" aria-label="Estado del proyecto">{steps}</ol>
{_port_panel(port, data, project)}
<div class="panel">{overview}</div>{warnings}{translation}
<section><h2>Módulos e importaciones</h2>{content}</section>
<footer>Informe local de CoffeePort · Wii U → Switch 2<br>{footer}</footer>
</main></body></html>"""
