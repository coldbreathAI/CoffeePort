"""Diagnóstico local de sesiones de CoffeePort. No se copian registros ni volcados de memoria."""

import hashlib
import os
import re
from collections import defaultdict, deque
from html import escape
from pathlib import Path

from . import texture_report, worker_report
from .build import store, write
from .catalog import linked
from .report import _STYLE, _metrics, _number

_FILE_BYTES = 16 * 1024 * 1024
_TOTAL_BYTES = 64 * 1024 * 1024
_MAX_FILES = 64
_SIGNATURE = re.compile(rb"(?m)^(?:\xef\xbb\xbf)?\[(?:coffeeport|nexo)\](?:[ \t]|\r?$)")
_BRANCH = re.compile(
    r"FATAL: indirect branch to unknown address (?:0x)?([0-9a-f]{8})\b"
    r"(?: \(lr=(?:0x)?([0-9a-f]{8}) ctr=(?:0x)?([0-9a-f]{8})\))?",
    re.IGNORECASE,
)
_FPS = re.compile(r"\[dk\] (\d{1,4}(?:\.\d{1,3})?) fps\b")
_AUDIO = re.compile(r"\baudio gaps (\d{1,10}) ms\b")
_HITCH = re.compile(r"\[hitch\] frame (\d{1,20}) took (\d{1,10}) ms\b")
_SHADER_TIME = re.compile(
    r", shaders ([0-9]{1,10}(?:\.[0-9]{1,3})?) ms \(([0-9]{1,20}) DKSH loads\)(?:,|$)"
)
_QUEUE_FAULT = re.compile(
    r"(?:FATAL:|\[fatal\]) \[dk\] the deko3d queue is in an error state \(a GPU fault\)"
    r"(?: before [^;\r\n]{1,120} of frame ([0-9]{1,20})\b)?"
)
_PREP_START = re.compile(
    r"cached=(?P<cached>[0-9]{1,20}) known_pending=(?P<known_pending>[0-9]{1,20}) "
    r"embedded=(?P<embedded>[0-9]{1,20}) new=(?P<new>[0-9]{1,20})"
)
_PREP_END = re.compile(
    r"(done|continued) ready=(?P<ready>[0-9]{1,20}) failed=(?P<failed>[0-9]{1,20}) "
    r"remaining=(?P<remaining>[0-9]{1,20}) elapsed_ms=(?P<elapsed_ms>[0-9]{1,20})"
)
_PREP_USAGE = re.compile(
    r"usage new_vs=(?P<new_vs>[0-9]{1,20}) new_ps=(?P<new_ps>[0-9]{1,20}) "
    r"cached_vs=(?P<cached_vs>[0-9]{1,20}) cached_ps=(?P<cached_ps>[0-9]{1,20})"
)
_PREP_COMPILE = re.compile(
    r"compile jobs=(?P<compile_jobs>[0-9]{1,20}) worker_ms=(?P<worker_ms>[0-9]{1,20}) "
    r"elapsed_ms=(?P<compile_elapsed_ms>[0-9]{1,20})"
)
_FILES = re.compile(
    r"\[files\] mode=(full|warm) read=(?P<read>[0-9]{1,20}) planned=(?P<planned>[0-9]{1,20}) "
    r"bytes=(?P<bytes>[0-9]{1,20}) kept=(?P<kept>[0-9]{1,20}) ram=(?P<ram>[0-9]{1,20}) "
    r"errors=(?P<errors>[0-9]{1,20}) skipped=(?P<skipped>[01]) elapsed_ms=(?P<elapsed_ms>[0-9]{1,20})"
)
_FILE_ERROR = re.compile(
    r"\[files\] entry [0-9]{1,20} (?:unreadable|changed or incomplete)"
)
_PLAY_READS = re.compile(
    r"\[preload\] content_bytes ram=(?P<ram>[0-9]{1,20}) sd=(?P<sd>[0-9]{1,20})"
)
_GUEST_EXIT = re.compile(
    r"\[exit\] reason=guest api=(exit|_Exit|__PPCExit) code=(-?[0-9]{1,10}) lr=([0-9A-Fa-f]{8})"
)
_LEGACY_EXIT = re.compile(
    r"\[game\] (_?[Ee]xit|__PPCExit)\((-?[0-9]{1,11})\)(?:, lr=([0-9A-Fa-f]{8}))?"
)
_HOST_EXIT = re.compile(
    r"\[exit\] reason=(applet-stop|host-quit) phase=(boot|game) host_code=0"
)
_HOST_FRAME = re.compile(r"\[boot\] host loop ended at frame ([0-9]{1,20})")
_SCENE = re.compile(r"\[scene\] occlusion site=([0-2]) requested=([01]) active=0")
_QUERY_READS = re.compile(
    r"\[gx2\] query reads=(?P<reads>[0-9]{1,20}) visible=(?P<visible>[0-9]{1,20}) "
    r"zero=(?P<zero>[0-9]{1,20}) deferred=(?P<deferred>[0-9]{1,20}) "
    r"unresolved=(?P<unresolved>[0-9]{1,20}) invalid=(?P<invalid>[0-9]{1,20}) "
    r"host=(?P<host>[0-9]{1,20}) cancelled=(?P<cancelled>[0-9]{1,20})"
)
_VISIBILITY = re.compile(
    r"\[gx2\] occlusion queries=(?P<queries>[0-9]{1,20}) visible=(?P<visible>[0-9]{1,20}) "
    r"zero=(?P<zero>[0-9]{1,20}) pending=(?P<pending>[0-9]{1,20}) "
    r"via_stamp=(?P<via_stamp>[0-9]{1,20}) waits=(?P<waits>[0-9]{1,20})"
)
# Fixed names from the release GPU reporter. Do not retain free-form fields,
# method arguments, register contents or GPU addresses from the log.
_NOTIFICATIONS = {
    "idle timeout": "Tiempo de inactividad agotado",
    "graphics exception": "Excepción gráfica",
    "semaphore timeout": "Tiempo de espera del semáforo agotado",
    "illegal notify": "Notificación no válida",
    "MMU fault": "Fallo de la unidad de gestión de memoria",
    "pushbuffer DMA error": "Error DMA en el búfer de comandos",
    "channel reset": "Reinicio del canal",
    "pushbuffer CRC mismatch": "CRC incorrecto en el búfer de comandos",
}
_GPU_ERRORS = {
    "GPU page fault": "Fallo de página de la GPU",
    "GPU method error": "Error de método de la GPU",
    "GPU rejected command list": "La GPU rechazó la lista de comandos",
    "GPU timeout": "Tiempo de espera de la GPU agotado",
}
_SURFACE = re.compile(r"\[dk\] unsupported GX2 surface format 0x([\da-fA-F]{1,8})\b")
_COPY = re.compile(
    r"\[dk\] unsupported CPU GX2CopySurface format layout \(0x([\da-fA-F]{1,8}) -> 0x([\da-fA-F]{1,8})\)"
)
_END = {
    "branch": "Error fatal al saltar a una dirección desconocida",
    "fatal": "Error fatal registrado",
    "crash": "Fallo registrado sin línea FATAL",
    "exit": "El juego indicó su salida",
    "unknown": "El registro termina sin indicar cómo acabó la sesión",
}


class _MixedSessions(ValueError):
    """Two launches in one file cannot share an edition or an error signature."""


def _check(cancelled):
    if cancelled():
        raise InterruptedError("Análisis de sesiones cancelado.")


def _gpu_event(gpu, event):
    if re.fullmatch(r"Queue \([0-9]{1,10}\) entered error state", event):
        gpu["queue_fault"] = True
    elif match := re.fullmatch(r"info32: [0-9]{1,10} \(([^()]{1,40})\)", event):
        if match[1] in _NOTIFICATIONS:
            gpu["notification"] = match[1]
    elif (match := re.fullmatch(r"Access type: (Read|Write)", event)) and gpu.get(
        "error"
    ) == "GPU page fault":
        gpu["access"] = match[1]
    else:
        kind = event.partition(" (")[0]
        if kind in _GPU_ERRORS:
            gpu["error"] = kind
            gpu.pop("access", None)


def _shader_prep(prep, event):
    if start := _PREP_START.fullmatch(event):
        fields = {k: int(v) for k, v in start.groupdict().items()}
        if prep.get("invalid_list"):
            fields["invalid_list"] = True
        return fields
    if end := _PREP_END.fullmatch(event):
        prep.update({k: int(v) for k, v in end.groupdict().items()})
        prep["status"] = end[1]
    elif stats := _PREP_USAGE.fullmatch(event) or _PREP_COMPILE.fullmatch(event):
        # Snapshot counters replace earlier readings. The elapsed time for
        # compiler jobs is independent of the total preparation duration.
        prep.update({k: int(v) for k, v in stats.groupdict().items()})
    elif event in ("starting now", "nothing pending"):
        prep["status"] = event
    elif event == "invalid embedded shader list ignored":
        prep["invalid_list"] = True
    elif event == "no progress for 30 seconds, returning to normal compilation":
        prep["timeout"] = True
    elif used := re.fullmatch(
        r"exact matches used VS=([0-9]{1,20}) PS=([0-9]{1,20})", event
    ):
        # These are cumulative snapshots of distinct prepared shaders used.
        prep["used_vs"], prep["used_ps"] = map(int, used.groups())
        # If logging stops here, the previous detailed snapshot is stale.
        for key in _PREP_USAGE.groupindex:
            prep.pop(key, None)
    elif deferred := re.fullmatch(
        r"reserving code space for game draws, deferring ([0-9]{1,20}) sources", event
    ):
        prep["deferred"] = int(deferred[1])
    return prep


def _files(source, cancelled):
    if source.is_file() and source.suffix.lower() == ".log":
        return [source]
    if not source.is_dir():
        raise ValueError("Selecciona un archivo .log de CoffeePort o la carpeta logs.")
    files = []
    with os.scandir(source) as entries:
        for i, entry in enumerate(entries):
            _check(cancelled)
            if i >= 4096:
                raise ValueError(
                    "La carpeta es demasiado grande. Selecciona solo la carpeta logs."
                )
            if entry.name.lower().endswith(".log") and entry.is_file(
                follow_symlinks=False
            ):
                path = Path(entry.path)
                if not linked(path):
                    files.append(path)
                    if len(files) > _MAX_FILES:
                        raise ValueError(
                            f"Selecciona un máximo de {_MAX_FILES} registros a la vez."
                        )
    return sorted(files, key=lambda p: p.name, reverse=True)


def _exit_detail(line):
    """Keep only known markers, never arbitrary caller-supplied log text."""
    if line == "[exit] reason=main-return host_code=0":
        return {"reason": "main-return"}
    if stop := _HOST_EXIT.fullmatch(line):
        return {"reason": stop[1], "phase": stop[2]}
    if call := _GUEST_EXIT.fullmatch(line) or _LEGACY_EXIT.fullmatch(line):
        code = int(call[2])
        if -(1 << 31) <= code < 1 << 31:
            detail = {"reason": "guest", "api": call[1], "code": code}
            if call[3]:
                detail["lr"] = call[3].upper()
            return detail
    return {}


def _parse(file, name, size, cancelled):
    # Each [dk] FPS report covers a new interval. The hitch counter, in contrast,
    # is cumulative and the renderer only prints details for the first 300 events.
    digest = hashlib.sha256()
    profile, build = "", ""
    has_header = False
    version = None
    legacy_header = False
    branch = frame = peak_frame = peak = last_gap = None
    gpu, prep, shader_hitches = {}, {}, {}
    file_check = {}
    play_reads = {}
    visibility = {}
    scene_requests = set()
    depth_alias = False
    query_reads = {}
    texture_uploads = {}
    workers = worker_report.Workers()
    abort_trace = None
    branch_abort = {}
    method_line = -2
    unrelated_fault = False
    fatal = crash = exited = False
    exit_detail = {}
    skip_requested = False
    samples = gap_samples = gaps = hitches = cumulative = 0
    total = 0.0
    tail = deque(maxlen=3)
    formats = set()
    dynamic = set()
    observations = set()
    game_data_issue = False
    consumed = 0
    for i, raw in enumerate(iter(lambda: file.readline(65537), b"")):
        if i % 128 == 0:
            _check(cancelled)
        consumed += len(raw)
        if i >= 200_000 or len(raw) > 65536 or consumed > size:
            raise ValueError(
                "El registro es demasiado extenso o ha cambiado durante la lectura."
            )
        digest.update(raw)
        # A concatenated log may have a second UTF-8 byte order mark.
        line = raw.decode("utf-8", "replace").removeprefix("\ufeff").rstrip("\r\n")
        workers.record(line, prep)
        if abort_trace is not None:
            evidence = abort_trace.record(line)
            if abort_trace.done:
                abort_trace = None
            if evidence:
                # Preserve the later generic result without turning a recorded
                # guest failure into a primary GPU incident in the case history.
                branch_abort = evidence
                continue
        if line.startswith(("FATAL:", "[fatal]", "[coffeeport]", "[nexo]")) and any(
            marker in line.replace("CoffeePort:", "Nexo:")
            for marker in (
                "Nexo: falta game/code/",
                "Nexo: este RPX no coincide con la edicion",
                "Nexo: este RPX no coincide con la compilacion",
                "Nexo: error al cargar RPX",
            )
        ):
            game_data_issue = True
            fatal = True
        # A lookup is not a call. Keep misses in the legacy repair channel
        # and store only symbol names and outcomes for the library inventory.
        if len(observations) < 512:
            if event := re.fullmatch(
                r"\[dynload\] FindExport\(([A-Za-z0-9_@$?]+(?:\.[rR][pP][lL])?)\.([A-Za-z0-9_.@$?]{1,250}), (func|data)\) (resolved|not implemented)",
                line,
            ):
                observations.add(
                    (
                        event[1],
                        event[2],
                        event[3],
                        "lookup_hit" if event[4] == "resolved" else "lookup_miss",
                    )
                )
            elif event := re.fullmatch(
                r"\[hle\] unimplemented ([A-Za-z0-9_]+)\.([A-Za-z0-9_.@$?]{1,250})\([0-9a-fA-F]{8}(?:, [0-9a-fA-F]{8}){3}\) lr=[0-9a-fA-F]{8}",
                line,
            ):
                observations.add((event[1], event[2], "func", "call_unimplemented"))
            elif event := re.fullmatch(
                r"\[exit\] reason=guest api=(exit|_Exit|__PPCExit) code=-?\d+ lr=[0-9a-fA-F]{8}",
                line,
            ):
                observations.add(("coreinit", event[1], "func", "call"))
        if line.startswith("[dynload] FindExport(") and len(dynamic) < 128:
            match = re.fullmatch(
                r"\[dynload\] FindExport\(([A-Za-z0-9_.@$?]{1,250}), (func|data)\) not implemented",
                line,
            )
            if match:
                dynamic.add(match[1] + " (" + match[2] + ")")
        if line.startswith(("[coffeeport] ", "[nexo] ")):
            if ", build " in line:
                if has_header:
                    raise _MixedSessions(
                        "El registro contiene varias sesiones. Selecciona un archivo por sesión."
                    )
                has_header = True
                legacy_header = line.startswith("[nexo] ")
                title, _, stamp = line.partition("] ")[2].partition(", build ")
                if header := re.fullmatch(
                    r"(.{1,120}), (?:CoffeePort|Nexo) ([0-9][0-9a-zA-Z.+_-]{0,30})", title
                ):
                    title, version = header.groups()
                # Keep the existing identity for matching prior dedicated sessions.
                if title == "New Super Mario Bros. U + New Super Luigi U EUR v0":
                    title = "Mario + Luigi U EUR v0"
                profile, build = title[:120], stamp[:64]
            elif line in ("[coffeeport] fin del hilo principal", "[nexo] fin del hilo principal"):
                exited = True
        elif line.startswith(("[exit] ", "[game] ")):
            if detail := _exit_detail(line):
                # The runtime writes a detailed marker and a legacy line.
                # Preserve the caller address and the first nonzero status.
                reason = detail["reason"]
                if reason == "guest":
                    if detail["code"]:
                        unrelated_fault = True
                    if not exit_detail.get("code") and (
                        detail["code"]
                        or exit_detail.get("reason") != "guest"
                        or "lr" in detail
                    ):
                        exit_detail = detail
                    exited = True
                elif reason == "main-return":
                    exited = True
                    if exit_detail.get("reason") != "guest":
                        exit_detail = detail
                elif not exited:
                    # A stop requested by the host says nothing about whether
                    # the game passed the last failure or reached gameplay.
                    exit_detail = detail
        elif line == "[boot] preparation skip requested by input":
            skip_requested = True
        elif stop := _HOST_FRAME.fullmatch(line):
            if not exit_detail:
                exit_detail = {"reason": "host-stop", "phase": "game"}
            if exit_detail.get("phase") == "game":
                exit_detail["frame"] = int(stop[1])
        elif line.startswith(("FATAL:", "[fatal]")):
            fatal = True
            if fault := _QUEUE_FAULT.match(line):
                gpu["queue_fault"] = True
                if fault[1]:
                    gpu["queue_frame"] = int(fault[1])
            else:
                unrelated_fault = True
            if not branch and (match := _BRANCH.match(line)):
                branch = {
                    key: value.upper() if value else None
                    for key, value in zip(("target", "lr", "ctr"), match.groups())
                }
                if match.end() == len(line):
                    abort_trace = worker_report.BranchAbort(branch["lr"])
        elif line.startswith("[crash] "):
            crash = True
            if match := re.search(r", frame (\d{1,20})\b", line):
                frame = int(match[1])
                if line.startswith(
                    '[crash] abort() called in thread "GX2 render", frame '
                ):
                    gpu["renderer_abort_frame"] = frame
        elif driver := texture_report.DRIVER_ABORT.fullmatch(line):
            gpu["driver_abort"] = int(driver[1])
            fatal = True
            unrelated_fault = True
        elif line.startswith(("[dk] upload pool:", "[dk] upload staging:")):
            texture_report.record(texture_uploads, line)
        elif line.startswith("[gpu] "):
            event = line[6:].strip()
            # Match the exact pair of consecutive messages. Keep a boolean
            # so device register values never enter the saved session.
            if event.partition(" (")[0] in _GPU_ERRORS or event.startswith("Queue ("):
                gpu.pop("vertex_size_index_header", None)
                if "error" in gpu:
                    unrelated_fault = True
            if event.startswith("info32:") and not event.endswith(
                "(graphics exception)"
            ):
                unrelated_fault = True
            if event == "GPU method error (irq 0x00100000)":
                method_line = i
            elif (
                i == method_line + 1
                and event == "[c797:184] = 0x200205f2 (VertexArraySize[2])"
            ):
                gpu["vertex_size_index_header"] = True
            _gpu_event(gpu, event)
        elif line.startswith("[prep] "):
            prep = _shader_prep(prep, line[7:])
        elif match := _PLAY_READS.fullmatch(line):
            play_reads = {k: int(v) for k, v in match.groupdict().items()}
        elif match := _SCENE.fullmatch(line):
            if match[2] == "1":
                scene_requests.add(int(match[1]))
        elif line == "[scene] depth alias selected":
            depth_alias = True
        elif match := _QUERY_READS.fullmatch(line):
            counters = {k: int(v) for k, v in match.groupdict().items()}
            if counters["reads"] == counters["visible"] + counters["zero"]:
                query_reads = counters
        elif match := _VISIBILITY.fullmatch(line):
            counters = {k: int(v) for k, v in match.groupdict().items()}
            if (
                counters["queries"] == counters["visible"] + counters["zero"]
                and counters["via_stamp"] <= counters["queries"]
            ):
                visibility = counters
        elif check := _FILES.fullmatch(line):
            fields = {k: int(v) for k, v in check.groupdict().items()}
            fields["mode"] = check[1]
            # An earlier read error must survive a later, clean summary.
            if not file_check.get("errors") or fields["errors"]:
                file_check = fields
        elif _FILE_ERROR.fullmatch(line):
            # A crash can truncate a scan before its summary reaches the log.
            # Keep only the presence of the warning, never a path or index.
            if "mode" not in file_check or not file_check["errors"]:
                file_check = {
                    "errors": file_check.get("errors", 0) + 1,
                    "partial": True,
                }
        elif match := _HITCH.match(line):
            hitches += 1
            if peak is None or int(match[2]) > peak:
                peak_frame, peak = map(int, match.groups())
            if shader := _SHADER_TIME.search(line, match.end()):
                shader_ms = float(shader[1])
                if shader_ms > 0:
                    shader_hitches["count"] = shader_hitches.get("count", 0) + 1
                if shader_ms > shader_hitches.get("peak_ms", 0):
                    shader_hitches.update(
                        peak_ms=shader_ms,
                        peak_frame=int(match[1]),
                        frame_ms=int(match[2]),
                        dksh_loads=int(shader[2]),
                    )
        elif match := _FPS.match(line):
            fps = float(match[1])
            samples += 1
            total += fps
            tail.append(fps)
            last_gap = None
            if audio := _AUDIO.search(line):
                gap_samples += 1
                last_gap = int(audio[1])
                gaps += last_gap
        elif line.startswith("[dk] surfaces:"):
            if match := re.search(r"; hitches (\d{1,20})\b", line):
                cumulative = max(cumulative, int(match[1]))
        elif match := _SURFACE.match(line) or _COPY.match(line):
            formats.update(f"0x{int(code, 16):X}" for code in match.groups())
            if len(formats) > 256:
                raise ValueError("Demasiados formatos GX2 distintos en un registro.")
    if consumed != size:
        raise ValueError("El registro cambió durante la lectura. Vuelve a analizarlo.")
    status = "exit" if exited else "unknown"
    if fatal or crash:
        status = "branch" if branch else "fatal" if fatal else "crash"
    elif exit_detail.get("code"):
        status = "fatal"
    if unrelated_fault:
        gpu.pop("vertex_size_index_header", None)
    startup_workers = {}
    if (
        status == "unknown"
        and not exit_detail
        and not (
            samples
            or hitches
            or cumulative
            or gpu
            or file_check.get("errors")
            or dynamic
            or formats
        )
    ):
        startup_workers = workers.interrupted()
    return {
        "name": name,
        "sha256": digest.hexdigest(),
        "profile": profile,
        ("nexo_version" if legacy_header else "engine_version"): version,
        "build": build,
        "status": status,
        "exit_detail": exit_detail,
        "skip_requested": skip_requested,
        "crash_frame": frame,
        "gpu": gpu,
        "shader_prep": prep,
        "workers": workers.snapshot,
        "startup_workers": startup_workers,
        "file_check": file_check,
        "play_reads": play_reads,
        "visibility": visibility,
        "scene_requests": sorted(scene_requests),
        "depth_alias": depth_alias,
        "query_reads": query_reads,
        "texture_uploads": texture_uploads,
        "shader_hitches": shader_hitches,
        "branch": branch,
        "branch_abort": branch_abort,
        "gx2_formats": sorted(formats),
        "dynamic_imports": sorted(dynamic),
        **(
            {"symbol_observations": [list(x) for x in sorted(observations)]}
            if observations
            else {}
        ),
        "game_data_issue": game_data_issue,
        "fps": {
            "samples": samples,
            "mean": round(total / samples, 2) if samples else None,
            "tail_samples": len(tail),
            "tail_mean": round(sum(tail) / len(tail), 2) if tail else None,
            "last": tail[-1] if tail else None,
        },
        "audio": {
            "samples": gap_samples,
            "gaps_ms": gaps if gap_samples else None,
            "last_ms": last_gap,
        },
        "hitches": {
            "count": max(hitches, cumulative),
            "peak_ms": peak,
            "peak_frame": peak_frame,
        },
    }


def _group(sessions, skipped):
    targets, formats = defaultdict(list), defaultdict(list)
    for index, session in enumerate(sessions, 1):
        session["id"] = index
        if branch := session["branch"]:
            targets[session["profile"], branch["target"]].append(index)
        for code in session["gx2_formats"]:
            formats[code].append(index)
    return {
        "sessions": sessions,
        "skipped": skipped,
        "branches": [
            {"profile": profile, "target": target, "sessions": ids}
            for (profile, target), ids in targets.items()
        ],
        "gx2_formats": dict(formats),
    }


def _fps(value):
    return f"{value:.1f}".replace(".", ",") if value is not None else "—"


def _ms(value):
    return f"{_number(value)} ms" if value is not None else "—"


def graphics_fields(session, lang):
    """Localized measurements for both session reports and the desktop summary."""

    def t(en, es):
        return es if lang == "es" else en

    fields = list(texture_report.fields(session, lang))
    fields.extend(worker_report.fields(session, lang))
    detail = session.get("exit_detail") or {}
    reason = detail.get("reason")
    if reason == "guest":
        code = detail["code"]
        label = t("Game exit code", "Código de salida del juego")
        value = f"{code} · {detail['api']}"
        if detail.get("lr"):
            value += f" · LR {detail['lr']}"
        fields.append((label, value))
    elif reason == "main-return":
        fields.append(
            (
                t("Session end", "Fin de la sesión"),
                t(
                    "The main game thread returned",
                    "Terminó el hilo principal del juego",
                ),
            )
        )
    elif reason in ("host-stop", "applet-stop", "host-quit"):
        source = {
            "applet-stop": t(
                "Console requested a stop", "La consola solicitó el cierre"
            ),
            "host-quit": t(
                "Application requested a stop", "La aplicación solicitó el cierre"
            ),
            "host-stop": t("Host loop ended", "Terminó el bucle de la aplicación"),
        }[reason]
        phase = (
            t("during startup", "durante el arranque")
            if detail["phase"] == "boot"
            else t("after launch", "tras el arranque")
        )
        value = f"{source} · {phase}"
        if "frame" in detail:
            value += t(" · frame ", " · fotograma ") + str(detail["frame"])
        fields.append((t("Session end", "Fin de la sesión"), value))
    if session.get("skip_requested"):
        fields.append(
            (
                t("Startup", "Arranque"),
                t(
                    "Skip requested with the controller",
                    "Se solicitó omitir la preparación con el mando",
                ),
            )
        )
    files = session.get("file_check") or {}
    reads = session.get("play_reads") or {}
    if reads:
        fields.append(
            (
                t("Content read during play", "Contenido leído durante la partida"),
                f"RAM · {reads['ram']} bytes · microSD · {reads['sd']} bytes",
            )
        )
    queries = session.get("visibility") or {}
    if queries:
        fields.append(
            (
                t("GPU visibility queries", "Consultas de visibilidad de la GPU"),
                t(
                    f"{queries['queries']} completed · {queries['visible']} with visible samples · {queries['zero']} with none",
                    f"{queries['queries']} completadas · {queries['visible']} con muestras visibles · {queries['zero']} sin ellas",
                ),
            )
        )
        fields.append(
            (
                t("GPU synchronization", "Sincronización de la GPU"),
                t(
                    f"{queries['via_stamp']} results at a timestamp · {queries['pending']} pending reports · {queries['waits']} waits",
                    f"{queries['via_stamp']} resultados al completar una marca de tiempo · {queries['pending']} informes pendientes · {queries['waits']} esperas",
                ),
            )
        )
    sites = session.get("scene_requests") or []
    if session.get("depth_alias"):
        fields.append(
            (
                t("Shared texture memory", "Memoria compartida de texturas"),
                t(
                    "Used a newer depth image instead of an older color image",
                    "Se usó la imagen de profundidad más reciente en lugar de la imagen de color anterior",
                ),
            )
        )
    if sites:
        passes = []
        if 0 in sites or 1 in sites:
            passes.append(t("GPU queries", "Consultas de GPU"))
        if 2 in sites:
            passes.append(t("CPU occluders", "Ocultación por CPU"))
        fields.append(
            (
                t("Scene filters bypassed", "Filtros de escena omitidos"),
                " · ".join(passes),
            )
        )
    results = session.get("query_reads") or {}
    if results:
        fields.append(
            (
                t(
                    "Visibility results read by the game",
                    "Resultados de visibilidad leídos por el juego",
                ),
                t(
                    f"{results['reads']} reads · {results['zero']} with no visible samples · {results['unresolved']} unresolved · {results['invalid']} invalid",
                    f"{results['reads']} lecturas · {results['zero']} sin muestras visibles · {results['unresolved']} sin resolver · {results['invalid']} no válidas",
                ),
            )
        )
    if "mode" in files:
        mode = (
            t("Full scan", "Lectura completa")
            if files["mode"] == "full"
            else t("Warm start", "Inicio con caché")
        )
        status = (
            t(" · skipped the rest", " · resto omitido") if files["skipped"] else ""
        )
        fields.append(
            (
                t("Game files", "Archivos del juego"),
                f"{mode} · {files['read']}/{files['planned']} · {files['bytes']} bytes · {files['elapsed_ms']} ms{status}",
            )
        )
        fields.append(
            (
                t("Files retained in RAM", "Archivos conservados en RAM"),
                f"{files['kept']} · {files['ram']} bytes",
            )
        )
    if files.get("errors"):
        detail = (
            t(
                f"Unverified files · {files['errors']}",
                f"Archivos sin verificar · {files['errors']}",
            )
            if "mode" in files
            else t("A file check failed", "Falló una comprobación de archivos")
        )
        fields.append(
            (
                t("Game data warning", "Aviso sobre datos del juego"),
                detail
                + t(
                    ". Check the game files on the SD card.",
                    ". Comprueba los archivos del juego en la tarjeta SD.",
                ),
            )
        )
    gpu = session.get("gpu") or {}
    if gpu.get("queue_fault"):
        detail = t("Fault detected", "Fallo detectado")
        if "queue_frame" in gpu:
            detail += t(" at frame ", " en el fotograma ") + str(gpu["queue_frame"])
        fields.append((t("GPU queue", "Cola de la GPU"), detail))
    for key, labels, names in (
        ("error", ("GPU error", "Error de GPU"), _GPU_ERRORS),
        ("notification", ("GPU notification", "Aviso de la GPU"), _NOTIFICATIONS),
    ):
        value = gpu.get(key)
        if value in names:
            detail = t(value, names[value])
            if key == "error" and gpu.get("access") in ("Read", "Write"):
                detail += " · " + t(
                    gpu["access"], "Lectura" if gpu["access"] == "Read" else "Escritura"
                )
            fields.append((t(*labels), detail))
    if "renderer_abort_frame" in gpu:
        fields.append(
            (
                t("Render thread", "Hilo de renderizado"),
                t("Aborted at frame ", "Interrumpido en el fotograma ")
                + str(gpu["renderer_abort_frame"]),
            )
        )
    hitch = session.get("shader_hitches")
    if hitch:
        frame = hitch["peak_frame"]
        duration = hitch["frame_ms"]
        loads = hitch["dksh_loads"]
        peak = str(hitch["peak_ms"])
        fields.append(
            (
                t(
                    "Peak shader time during a hitch",
                    "Mayor tiempo de shaders en una pausa",
                ),
                t(
                    f"{peak} ms of {duration} ms · frame {frame} · {loads} DKSH loads",
                    f"{peak.replace('.', ',')} ms de {duration} ms · fotograma {frame} · {loads} cargas DKSH",
                ),
            )
        )
    prep = session.get("shader_prep") or {}
    if "cached" in prep:
        fields.append(
            (
                t("Shaders at startup", "Shaders al iniciar"),
                t(
                    f"{prep['cached']} cached · {prep['known_pending']} pending from earlier sessions · "
                    f"{prep['embedded']} included · {prep['new']} new",
                    f"{prep['cached']} en caché · {prep['known_pending']} pendientes de sesiones anteriores · "
                    f"{prep['embedded']} incluidos · {prep['new']} nuevos",
                ),
            )
        )
    if "cached" in prep or "status" in prep:
        status = {
            "done": ("Finished", "Finalizada"),
            "continued": ("Game continued", "El juego continuó"),
            "starting now": ("Immediate start", "Inicio inmediato"),
            "nothing pending": ("Nothing pending", "Sin pendientes"),
        }.get(prep.get("status"), ("No final entry", "Sin registro final"))
        detail = t(*status)
        if "ready" in prep:
            detail += (
                " · "
                + t(
                    f"{prep['ready']} ready · {prep['failed']} failed · {prep['remaining']} remaining",
                    f"{prep['ready']} listos · {prep['failed']} fallidos · {prep['remaining']} pendientes",
                )
                + f" · {prep['elapsed_ms']} ms"
            )
        if "deferred" in prep:
            detail += f" · {prep['deferred']} " + t("deferred", "aplazados")
        fields.append((t("Shader preparation", "Preparación de shaders"), detail))
    if prep.get("invalid_list"):
        fields.append(
            (
                t("Included shaders", "Shaders incluidos"),
                t("Invalid list skipped", "Se ha omitido la lista por no ser válida"),
            )
        )
    if prep.get("timeout"):
        fields.append(
            (
                t("Preparation timeout", "Tiempo de preparación agotado"),
                t("30 seconds without progress", "30 segundos sin avances"),
            )
        )
    if "compile_jobs" in prep:
        fields.append(
            (
                t("Shader compilation", "Compilación de shaders"),
                t(
                    f"{prep['compile_jobs']} jobs · {prep['worker_ms']} ms combined worker time · {prep['compile_elapsed_ms']} ms wall time",
                    f"{prep['compile_jobs']} tareas · {prep['worker_ms']} ms de trabajo acumulado · {prep['compile_elapsed_ms']} ms de tiempo real",
                ),
            )
        )
    if "new_vs" in prep:
        for prefix, en, es in (
            ("new", "New shaders used", "Shaders nuevos utilizados"),
            ("cached", "Cached shaders used", "Shaders de caché utilizados"),
        ):
            vs, ps = prep[prefix + "_vs"], prep[prefix + "_ps"]
            fields.append(
                (
                    t(en, es),
                    t(
                        f"{vs} vertex · {ps} pixel",
                        f"{vs} de vértices · {ps} de píxeles",
                    ),
                )
            )
    elif "used_vs" in prep:
        fields.append(
            (
                t("Prepared shaders used", "Shaders preparados que se usaron"),
                t(
                    f"{prep['used_vs']} vertex · {prep['used_ps']} pixel",
                    f"{prep['used_vs']} de vértices · {prep['used_ps']} de píxeles",
                ),
            )
        )
    return fields


def _card(session):
    status = session["status"]
    color = {"exit": "ok", "unknown": "attention"}.get(status, "error")
    if status == "exit" and (
        session.get("file_check", {}).get("errors")
        or session.get("workers", {}).get("failed")
    ):
        color = "attention"
    engine_version = session.get("engine_version") or session.get("nexo_version")
    version = f"CoffeePort {engine_version}" if engine_version else ""
    title = " · ".join(filter(None, (session["profile"], version, session["build"])))
    end = _END[status]
    if status == "unknown" and session.get("exit_detail"):
        end = "La aplicación se cerró. El motivo del cierre queda sin confirmar."
    if session["crash_frame"] is not None:
        end += " · Fotograma " + _number(session["crash_frame"])
    fps, audio, hitch = session["fps"], session["audio"], session["hitches"]
    n = fps["tail_samples"]
    tail = (
        "Última muestra" if n == 1 else f"Últimas {n} muestras" if n else "Último tramo"
    )
    metrics = _metrics(
        [
            ("FPS · Todas las muestras", _fps(fps["mean"])),
            (f"FPS · {tail}", _fps(fps["tail_mean"])),
            ("Mayor pausa", _ms(hitch["peak_ms"])),
            ("Cortes de audio", _ms(audio["gaps_ms"])),
        ]
    )
    notes = [
        f"{escape(key)} · {escape(value)}"
        for key, value in graphics_fields(session, "es")
    ]
    if session.get("dynamic_imports"):
        notes.append(
            "Funciones o datos dinámicos no disponibles · "
            + escape(", ".join(session["dynamic_imports"]))
        )
    if fps["samples"]:
        notes.append(f"Muestras de FPS · {fps['samples']}")
        if n > 1:
            notes.append(f"Última lectura · {_fps(fps['last'])} FPS")
    if hitch["count"]:
        notes.append(f"Pausas registradas · {_number(hitch['count'])}")
        if hitch["peak_frame"] is not None:
            notes.append(f"Máxima en el fotograma {_number(hitch['peak_frame'])}")
    if audio["last_ms"] is not None:
        notes.append(f"Cortes en la última muestra · {_ms(audio['last_ms'])}")
    if status == "unknown":
        notes.append("La ausencia de un error fatal no confirma una salida normal.")
    info = "".join(f"<span>{note}</span>" for note in notes)
    return f"""<article class="panel">
<div class="kicker">Sesión {session["id"]}</div><h3 class="title">{escape(session["name"])}</h3>
<div class="meta">{escape(title)}</div><p class="{color}">{end}</p>
{metrics}<div class="meta">{info}</div></article>"""


def _render(data):
    sessions = data["sessions"]
    n = len(sessions)
    title = "Una sesión analizada" if n == 1 else f"{n} sesiones analizadas"
    issues = []
    for branch in data["branches"]:
        refs = ", ".join(map(str, branch["sessions"]))
        label = "Sesión" if len(branch["sessions"]) == 1 else "Sesiones"
        issues.append(
            f"<li>{label} {refs} · Salto fatal a <code>0x{branch['target']}</code>.</li>"
        )
    for code, ids in data["gx2_formats"].items():
        refs = ", ".join(map(str, ids))
        label = "Sesión" if len(ids) == 1 else "Sesiones"
        issues.append(
            f"<li>{label} {refs} · GX2 omitió superficies o copias con formato <code>{code}</code>.</li>"
        )
    if data["skipped"]:
        issues.append(
            f"<li>Registros omitidos por tamaño o por cabeceras ausentes o múltiples · {data['skipped']}</li>"
        )
    summary = ""
    if issues:
        summary = (
            '<section class="panel notice"><h2>Conviene revisar</h2><ul>'
            + "".join(issues)
            + "</ul>"
        )
        if data["gx2_formats"]:
            summary += '<p class="hint">Los avisos de GX2 indican posibles defectos gráficos. Por sí solos no explican un cierre.</p>'
        summary += "</section>"
    cards = "".join(_card(session) for session in sessions)
    return f"""<!doctype html>
<html lang="es"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'unsafe-inline'; base-uri 'none'">
<title>Sesiones · CoffeePort</title><style>{_STYLE}
article dl{{margin:20px 0;grid-template-columns:repeat(auto-fit,minmax(170px,1fr))}}
article dd{{font-size:23px}} article p{{margin-top:8px}}</style></head>
<body><main><header><div class="brand">CoffeePort<span>Wii U → Switch 2</span></div></header>
<div class="kicker">Diagnóstico local</div><h1>{title}</h1>
<p>Los FPS son medias de las lecturas registradas. El último tramo reúne hasta tres muestras.
La sesión completa puede incluir menús y cargas.</p>{summary}
<section><h2>Detalle por archivo</h2>{cards}</section>
<footer>Los cortes de audio se suman solo en los intervalos medidos. La pausa máxima corresponde
a los fotogramas con duración registrada. El guion indica que falta el dato.</footer>
</main></body></html>"""


def analyze(source: Path, output: Path, log, cancelled) -> Path:
    """Analiza un .log o una carpeta no recursiva. Devuelve la ruta del informe HTML."""
    _check(cancelled)
    sources = list(source) if isinstance(source, (tuple, list)) else [source]
    paths = [Path(v).expanduser().absolute() for v in sources]
    out = Path(output).expanduser().absolute()
    if any(linked(p) for path in (*paths, out) for p in (path, *path.parents)):
        raise ValueError("Selecciona rutas directas, sin enlaces.")
    paths = [p.resolve() for p in paths]
    out = out.resolve()
    root = out / "Sesiones"
    if any(src == out or src == root or src in out.parents for src in paths) or linked(
        root
    ):
        raise ValueError("Elige un destino sin enlaces fuera de la carpeta de entrada.")
    sessions = []
    skipped = used = mixed = 0
    files = set()
    for src in paths:
        files.update(_files(src, cancelled))
        if len(files) > _MAX_FILES:
            raise ValueError(
                f"Selecciona un máximo de {_MAX_FILES} registros a la vez."
            )
    for path in sorted(files, key=lambda p: (p.name, str(p)), reverse=True):
        _check(cancelled)
        size = path.stat().st_size
        if size > _FILE_BYTES:
            skipped += 1
            continue
        with path.open("rb") as file:
            if not _SIGNATURE.search(file.read(4096)):
                skipped += 1
                continue
            used += size
            if used > _TOTAL_BYTES:
                raise ValueError(
                    "Selecciona menos registros. El máximo conjunto es de 64 MiB."
                )
            file.seek(0)
            log(f"Leyendo sesión {len(sessions) + 1}…")
            try:
                sessions.append(_parse(file, path.name, size, cancelled))
            except _MixedSessions as exc:
                # Keep independent logs in a batch usable.
                log(str(exc))
                skipped += 1
                mixed += 1
    if not sessions:
        if mixed:
            raise ValueError(
                "Se han detectado registros con varias sesiones. Selecciona un archivo por sesión."
            )
        raise ValueError(
            "No hay registros .log compatibles con CoffeePort de hasta 16 MiB."
        )
    _check(cancelled)
    data = _group(sessions, skipped)
    key = hashlib.sha256()
    for session in sessions:
        key.update(
            session["name"].encode("utf-8") + b"\0" + bytes.fromhex(session["sha256"])
        )
    dest = root / key.hexdigest()[:16]
    report, metadata = dest / "Informe.html", dest / "sesion.json"
    if dest in paths or any(linked(path) for path in (dest, report, metadata)):
        raise ValueError("Elige otra carpeta de salida para guardar el diagnóstico.")
    html = _render(data)
    _check(cancelled)
    dest.mkdir(parents=True, exist_ok=True)
    store(metadata, data)
    write(report, html)
    log("Informe de sesiones guardado.")
    return report
