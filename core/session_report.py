"""Analyze CoffeePort sessions locally without copying logs or memory dumps."""

import hashlib
import os
import re
from collections import defaultdict, deque
from html import escape
from pathlib import Path

from core.locales import spanish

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
_CRASH_HEADER = re.compile(
    r"\[crash\] (?:abort\(\) called|CPU exception: [a-z ()]{1,64} "
    r"\(desc 0x[0-9a-f]{1,8}, esr 0x([0-9a-f]{8})\)) "
    r'in thread "[^"\r\n]{0,128}", frame ([0-9]{1,20})'
)
_CRASH_PC = re.compile(
    r"\[crash\] pc (code\+0x[0-9a-f]{1,8}|0x[0-9a-f]{1,16}), "
    r"lr (code\+0x[0-9a-f]{1,8}|0x[0-9a-f]{1,16}), "
    r"sp 0x[0-9a-f]{1,16}, fault address 0x[0-9a-f]{1,16}"
)
_CRASH_GUEST = re.compile(
    r"\[crash\] guest thread [0-9a-f]{8}: lr ([0-9a-f]{8}), "
    r"r1 [0-9a-f]{8}, r3 [0-9a-f]{8}, r4 [0-9a-f]{8}"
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
    "idle timeout": spanish("reports", "session_report.idle_timeout"),
    "graphics exception": spanish("reports", "session_report.graphics_exception"),
    "semaphore timeout": spanish("reports", "session_report.semaphore_timeout"),
    "illegal notify": spanish("reports", "session_report.illegal_notify"),
    "MMU fault": spanish("reports", "session_report.mmu_fault"),
    "pushbuffer DMA error": spanish("reports", "session_report.pushbuffer_dma_error"),
    "channel reset": spanish("reports", "session_report.channel_reset"),
    "pushbuffer CRC mismatch": spanish(
        "reports", "session_report.pushbuffer_crc_mismatch"
    ),
}
_GPU_ERRORS = {
    "GPU page fault": spanish("reports", "session_report.gpu_page_fault"),
    "GPU method error": spanish("reports", "session_report.gpu_method_error"),
    "GPU rejected command list": spanish(
        "reports", "session_report.gpu_rejected_command_list"
    ),
    "GPU timeout": spanish("reports", "session_report.gpu_timeout"),
}
_SURFACE = re.compile(r"\[dk\] unsupported GX2 surface format 0x([\da-fA-F]{1,8})\b")
_COPY = re.compile(
    r"\[dk\] unsupported CPU GX2CopySurface format layout \(0x([\da-fA-F]{1,8}) -> 0x([\da-fA-F]{1,8})\)"
)
_END = {
    "branch": spanish("reports", "session_report.fatal_branch"),
    "fatal": spanish("reports", "session_report.fatal"),
    "crash": spanish("reports", "session_report.crash"),
    "exit": spanish("reports", "session_report.exit"),
    "unknown": spanish("reports", "session_report.incomplete"),
}


class _MixedSessions(ValueError):
    """Two launches in one file cannot share an edition or an error signature."""


def _check(cancelled):
    if cancelled():
        raise InterruptedError(spanish("reports", "session_report.analysis"))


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
        raise ValueError(spanish("reports", "session_report.select_log"))
    files = []
    with os.scandir(source) as entries:
        for i, entry in enumerate(entries):
            _check(cancelled)
            if i >= 4096:
                raise ValueError(spanish("reports", "session_report.folder"))
            if entry.name.lower().endswith(".log") and entry.is_file(
                follow_symlinks=False
            ):
                path = Path(entry.path)
                if not linked(path):
                    files.append(path)
                    if len(files) > _MAX_FILES:
                        raise ValueError(
                            spanish(
                                "reports", "session_report.select_directory", _MAX_FILES
                            )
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


def _crash_kind(esr):
    """Match the exception classes reported by the runtime, without the syndrome."""
    if esr is None:
        return "abort"
    ec = int(esr, 16) >> 26
    if ec in (0x24, 0x25):
        return "data"
    if ec in (0x20, 0x21):
        return "instruction"
    if ec in (0x22, 0x26):
        return "alignment"
    return {0: "undefined", 0x3C: "breakpoint"}.get(ec, "other")


def _crash_location(context, line, offset):
    # Only the three fixed lines immediately after the header are relevant.
    # Never export absolute host addresses, labels, stack or fault contents.
    if offset == 1 and (pc := _CRASH_PC.fullmatch(line)):
        for field, value in zip(("pc", "lr"), pc.groups()):
            if value.startswith("code+") and int(value[5:], 16) % 4 == 0:
                context[field] = value
        return True
    if offset == 2:
        return bool(re.fullmatch(r"\[crash\] render thread: [^\r\n]{1,128}", line))
    if offset == 3 and (guest := _CRASH_GUEST.fullmatch(line)):
        address = int(guest[1], 16)
        if 0x02000000 <= address < 0x10000000 and address % 4 == 0:
            context["guest_lr"] = guest[1].upper()
    return False


def _parse(file, name, size, cancelled):
    # Each [dk] FPS report covers a new interval. The hitch counter, in contrast,
    # is cumulative and the renderer only prints details for the first 300 events.
    digest = hashlib.sha256()
    profile, build = "", ""
    has_header = False
    version = None
    legacy_header = False
    branch = frame = peak_frame = peak = last_gap = None
    crash_context = {}
    crash_line = None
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
            raise ValueError(spanish("reports", "session_report.invalid_log"))
        digest.update(raw)
        # A concatenated log may have a second UTF-8 byte order mark.
        line = raw.decode("utf-8", "replace").removeprefix("\ufeff").rstrip("\r\n")
        if crash_line is not None and not line.startswith("[crash] "):
            crash_line = None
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
                spanish("reports", "session_report.missing_game"),
                spanish("reports", "session_report.invalid_rpx"),
                spanish("reports", "session_report.changed_rpx"),
                spanish("reports", "session_report.load_error"),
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
                    raise _MixedSessions(spanish("reports", "session_report.wrong_log"))
                has_header = True
                legacy_header = line.startswith("[nexo] ")
                title, _, stamp = line.partition("] ")[2].partition(", build ")
                if header := re.fullmatch(
                    r"(.{1,120}), (?:CoffeePort|Nexo) ([0-9][0-9a-zA-Z.+_-]{0,30})",
                    title,
                ):
                    title, version = header.groups()
                # Keep the existing identity for matching prior dedicated sessions.
                if title == "New Super Mario Bros. U + New Super Luigi U EUR v0":
                    title = "Mario + Luigi U EUR v0"
                profile, build = title[:120], stamp[:64]
            elif line in (
                spanish("reports", "session_report.coffee_end"),
                spanish("reports", "session_report.legacy_end"),
            ):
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
            if header := _CRASH_HEADER.fullmatch(line):
                frame = int(header[2])
                crash_context = {"kind": _crash_kind(header[1])}
                crash_line = i
                if line.startswith('[crash] abort() called in thread "GX2 render", '):
                    gpu["renderer_abort_frame"] = frame
            elif match := re.search(r", frame (\d{1,20})\b", line):
                # Older logs may lack quoted thread names or a syndrome.
                frame = int(match[1])
                crash_context = {}
                crash_line = None
            elif crash_line is not None and not _crash_location(
                crash_context, line, i - crash_line
            ):
                crash_line = None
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
                raise ValueError(spanish("reports", "session_report.too_many_formats"))
    if consumed != size:
        raise ValueError(spanish("reports", "session_report.multiple_sessions"))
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
        **({"crash_context": crash_context} if crash_context else {}),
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
    if context := session.get("crash_context"):
        if context["kind"] != "abort":
            label = t(
                "CPU exception", spanish("reports", "session_report.cpu_exception")
            )
            reason = {
                "data": t(
                    "Invalid memory access",
                    spanish("reports", "session_report.cpu_data_abort"),
                ),
                "instruction": t(
                    "Instruction fetch failed",
                    spanish("reports", "session_report.cpu_instruction_abort"),
                ),
                "alignment": t(
                    "Misaligned address",
                    spanish("reports", "session_report.cpu_alignment"),
                ),
                "undefined": t(
                    "Undefined instruction",
                    spanish("reports", "session_report.cpu_undefined"),
                ),
                "breakpoint": t(
                    "Breakpoint", spanish("reports", "session_report.cpu_breakpoint")
                ),
            }.get(context["kind"], "—")
            fields.append((label, reason))
        for key, label in (
            ("pc", "ARM64 PC"),
            ("lr", "ARM64 LR"),
            ("guest_lr", "PowerPC LR"),
        ):
            if key in context:
                fields.append((label, context[key]))
    detail = session.get("exit_detail") or {}
    reason = detail.get("reason")
    if reason == "guest":
        code = detail["code"]
        label = t("Game exit code", spanish("reports", "session_report.game_exit_code"))
        value = f"{code} · {detail['api']}"
        if detail.get("lr"):
            value += f" · LR {detail['lr']}"
        fields.append((label, value))
    elif reason == "main-return":
        fields.append(
            (
                t("Session end", spanish("reports", "session_report.session_end")),
                t(
                    "The main game thread returned",
                    spanish("reports", "session_report.main_game_thread_returned"),
                ),
            )
        )
    elif reason in ("host-stop", "applet-stop", "host-quit"):
        source = {
            "applet-stop": t(
                "Console requested a stop",
                spanish("reports", "session_report.console_requested_stop"),
            ),
            "host-quit": t(
                "Application requested a stop",
                spanish("reports", "session_report.application_requested_stop"),
            ),
            "host-stop": t(
                "Host loop ended", spanish("reports", "session_report.host_loop_ended")
            ),
        }[reason]
        phase = (
            t("during startup", spanish("reports", "session_report.during_startup"))
            if detail["phase"] == "boot"
            else t("after launch", spanish("reports", "session_report.after_launch"))
        )
        value = f"{source} · {phase}"
        if "frame" in detail:
            value += t(" · frame ", spanish("reports", "session_report.frame")) + str(
                detail["frame"]
            )
        fields.append(
            (t("Session end", spanish("reports", "session_report.session_end")), value)
        )
    if session.get("skip_requested"):
        fields.append(
            (
                t("Startup", spanish("reports", "session_report.startup")),
                t(
                    "Skip requested with the controller",
                    spanish("reports", "session_report.skip_requested_with_controller"),
                ),
            )
        )
    files = session.get("file_check") or {}
    reads = session.get("play_reads") or {}
    if reads:
        fields.append(
            (
                t(
                    "Content read during play",
                    spanish("reports", "session_report.content_read_during_play"),
                ),
                f"RAM · {reads['ram']} bytes · microSD · {reads['sd']} bytes",
            )
        )
    queries = session.get("visibility") or {}
    if queries:
        fields.append(
            (
                t(
                    "GPU visibility queries",
                    spanish("reports", "session_report.gpu_visibility_queries"),
                ),
                t(
                    f"{queries['queries']} completed · {queries['visible']} with visible samples · {queries['zero']} with none",
                    spanish(
                        "reports",
                        "session_report.visibility_summary",
                        queries["queries"],
                        queries["visible"],
                        queries["zero"],
                    ),
                ),
            )
        )
        fields.append(
            (
                t(
                    "GPU synchronization",
                    spanish("reports", "session_report.gpu_synchronization"),
                ),
                t(
                    f"{queries['via_stamp']} results at a timestamp · {queries['pending']} pending reports · {queries['waits']} waits",
                    spanish(
                        "reports",
                        "session_report.waits",
                        queries["via_stamp"],
                        queries["pending"],
                        queries["waits"],
                    ),
                ),
            )
        )
    sites = session.get("scene_requests") or []
    if session.get("depth_alias"):
        fields.append(
            (
                t(
                    "Shared texture memory",
                    spanish("reports", "session_report.shared_texture_memory"),
                ),
                t(
                    "Used a newer depth image instead of an older color image",
                    spanish("reports", "session_report.newer_depth_image"),
                ),
            )
        )
    if sites:
        passes = []
        if 0 in sites or 1 in sites:
            passes.append(
                t("GPU queries", spanish("reports", "session_report.gpu_queries"))
            )
        if 2 in sites:
            passes.append(
                t("CPU occluders", spanish("reports", "session_report.cpu_occluders"))
            )
        fields.append(
            (
                t(
                    "Scene filters bypassed",
                    spanish("reports", "session_report.scene_filters_bypassed"),
                ),
                " · ".join(passes),
            )
        )
    results = session.get("query_reads") or {}
    if results:
        fields.append(
            (
                t(
                    "Visibility results read by the game",
                    spanish(
                        "reports", "session_report.visibility_results_read_by_game"
                    ),
                ),
                t(
                    f"{results['reads']} reads · {results['zero']} with no visible samples · {results['unresolved']} unresolved · {results['invalid']} invalid",
                    spanish(
                        "reports",
                        "session_report.invalid_read_count",
                        results["reads"],
                        results["zero"],
                        results["unresolved"],
                        results["invalid"],
                    ),
                ),
            )
        )
    if "mode" in files:
        mode = (
            t("Full scan", spanish("reports", "session_report.full_scan"))
            if files["mode"] == "full"
            else t("Warm start", spanish("reports", "session_report.warm_start"))
        )
        status = (
            t(" · skipped the rest", spanish("reports", "session_report.skipped_rest"))
            if files["skipped"]
            else ""
        )
        fields.append(
            (
                t("Game files", spanish("reports", "session_report.game_files")),
                f"{mode} · {files['read']}/{files['planned']} · {files['bytes']} bytes · {files['elapsed_ms']} ms{status}",
            )
        )
        fields.append(
            (
                t(
                    "Files retained in RAM",
                    spanish("reports", "session_report.files_retained_ram"),
                ),
                f"{files['kept']} · {files['ram']} bytes",
            )
        )
    if files.get("errors"):
        detail = (
            t(
                f"Unverified files · {files['errors']}",
                spanish("reports", "session_report.unverified_files", files["errors"]),
            )
            if "mode" in files
            else t(
                "A file check failed",
                spanish("reports", "session_report.file_check_failed"),
            )
        )
        fields.append(
            (
                t(
                    "Game data warning",
                    spanish("reports", "session_report.game_data_warning"),
                ),
                detail
                + t(
                    ". Check the game files on the SD card.",
                    spanish("reports", "session_report.check_game_files_sd_card"),
                ),
            )
        )
    gpu = session.get("gpu") or {}
    if gpu.get("queue_fault"):
        detail = t(
            "Fault detected", spanish("reports", "session_report.fault_detected")
        )
        if "queue_frame" in gpu:
            detail += t(
                " at frame ", spanish("reports", "session_report.at_frame")
            ) + str(gpu["queue_frame"])
        fields.append(
            (t("GPU queue", spanish("reports", "session_report.gpu_queue")), detail)
        )
    for key, labels, names in (
        (
            "error",
            ("GPU error", spanish("reports", "session_report.gpu_error")),
            _GPU_ERRORS,
        ),
        (
            "notification",
            ("GPU notification", spanish("reports", "session_report.gpu_notification")),
            _NOTIFICATIONS,
        ),
    ):
        value = gpu.get(key)
        if value in names:
            detail = t(value, names[value])
            if key == "error" and gpu.get("access") in ("Read", "Write"):
                detail += " · " + t(
                    gpu["access"],
                    spanish("reports", "session_report.read_access")
                    if gpu["access"] == "Read"
                    else spanish("reports", "session_report.write_access"),
                )
            fields.append((t(*labels), detail))
    if "renderer_abort_frame" in gpu:
        fields.append(
            (
                t("Render thread", spanish("reports", "session_report.render_thread")),
                t(
                    "Aborted at frame ",
                    spanish("reports", "session_report.aborted_frame"),
                )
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
                    spanish("reports", "session_report.peak_shader_time_during_hitch"),
                ),
                t(
                    f"{peak} ms of {duration} ms · frame {frame} · {loads} DKSH loads",
                    spanish(
                        "reports",
                        "session_report.shader_timing",
                        peak.replace(".", ","),
                        duration,
                        frame,
                        loads,
                    ),
                ),
            )
        )
    prep = session.get("shader_prep") or {}
    if "cached" in prep:
        fields.append(
            (
                t(
                    "Shaders at startup",
                    spanish("reports", "session_report.shaders_startup"),
                ),
                t(
                    f"{prep['cached']} cached · {prep['known_pending']} pending from earlier sessions · "
                    f"{prep['embedded']} included · {prep['new']} new",
                    spanish(
                        "reports",
                        "session_report.cached_shaders_summary",
                        prep["cached"],
                        prep["known_pending"],
                        prep["embedded"],
                        prep["new"],
                    ),
                ),
            )
        )
    if "cached" in prep or "status" in prep:
        status = {
            "done": ("Finished", spanish("reports", "session_report.finished")),
            "continued": (
                "Game continued",
                spanish("reports", "session_report.game_continued"),
            ),
            "starting now": (
                "Immediate start",
                spanish("reports", "session_report.immediate_start"),
            ),
            "nothing pending": (
                "Nothing pending",
                spanish("reports", "session_report.nothing_pending"),
            ),
        }.get(
            prep.get("status"),
            ("No final entry", spanish("reports", "session_report.no_final_entry")),
        )
        detail = t(*status)
        if "ready" in prep:
            detail += (
                " · "
                + t(
                    f"{prep['ready']} ready · {prep['failed']} failed · {prep['remaining']} remaining",
                    spanish(
                        "reports",
                        "session_report.preparation_summary",
                        prep["ready"],
                        prep["failed"],
                        prep["remaining"],
                    ),
                )
                + f" · {prep['elapsed_ms']} ms"
            )
        if "deferred" in prep:
            detail += f" · {prep['deferred']} " + t(
                "deferred", spanish("reports", "session_report.deferred")
            )
        fields.append(
            (
                t(
                    "Shader preparation",
                    spanish("reports", "session_report.shader_preparation"),
                ),
                detail,
            )
        )
    if prep.get("invalid_list"):
        fields.append(
            (
                t(
                    "Included shaders",
                    spanish("reports", "session_report.included_shaders"),
                ),
                t(
                    "Invalid list skipped",
                    spanish("reports", "session_report.invalid_list_skipped"),
                ),
            )
        )
    if prep.get("timeout"):
        fields.append(
            (
                t(
                    "Preparation timeout",
                    spanish("reports", "session_report.preparation_timeout"),
                ),
                t(
                    "30 seconds without progress",
                    spanish("reports", "session_report.timeout_interval"),
                ),
            )
        )
    if "compile_jobs" in prep:
        fields.append(
            (
                t(
                    "Shader compilation",
                    spanish("reports", "session_report.shader_compilation"),
                ),
                t(
                    f"{prep['compile_jobs']} jobs · {prep['worker_ms']} ms combined worker time · {prep['compile_elapsed_ms']} ms wall time",
                    spanish(
                        "reports",
                        "session_report.compile_elapsed_ms",
                        prep["compile_jobs"],
                        prep["worker_ms"],
                        prep["compile_elapsed_ms"],
                    ),
                ),
            )
        )
    if "new_vs" in prep:
        for prefix, en, es in (
            (
                "new",
                "New shaders used",
                spanish("reports", "session_report.new_shaders_used"),
            ),
            (
                "cached",
                "Cached shaders used",
                spanish("reports", "session_report.cached_shaders_used"),
            ),
        ):
            vs, ps = prep[prefix + "_vs"], prep[prefix + "_ps"]
            fields.append(
                (
                    t(en, es),
                    t(
                        f"{vs} vertex · {ps} pixel",
                        spanish("reports", "session_report.vertex_pixel", vs, ps),
                    ),
                )
            )
    elif "used_vs" in prep:
        fields.append(
            (
                t(
                    "Prepared shaders used",
                    spanish("reports", "session_report.prepared_shaders_used"),
                ),
                t(
                    f"{prep['used_vs']} vertex · {prep['used_ps']} pixel",
                    spanish(
                        "reports",
                        "session_report.vertex_pixel",
                        prep["used_vs"],
                        prep["used_ps"],
                    ),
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
        end = spanish("reports", "session_report.app")
    if session["crash_frame"] is not None:
        end += spanish("reports", "session_report.frame_label") + _number(
            session["crash_frame"]
        )
    fps, audio, hitch = session["fps"], session["audio"], session["hitches"]
    n = fps["tail_samples"]
    tail = (
        spanish("reports", "session_report.last_sample")
        if n == 1
        else spanish("reports", "session_report.last_samples", n)
        if n
        else spanish("reports", "session_report.final_period")
    )
    metrics = _metrics(
        [
            (spanish("reports", "session_report.all_fps_samples"), _fps(fps["mean"])),
            (f"FPS · {tail}", _fps(fps["tail_mean"])),
            (spanish("reports", "session_report.longest_pause"), _ms(hitch["peak_ms"])),
            (spanish("reports", "session_report.audio_gaps"), _ms(audio["gaps_ms"])),
        ]
    )
    notes = [
        f"{escape(key)} · {escape(value)}"
        for key, value in graphics_fields(session, "es")
    ]
    if session.get("dynamic_imports"):
        notes.append(
            spanish("reports", "session_report.missing_imports")
            + escape(", ".join(session["dynamic_imports"]))
        )
    if fps["samples"]:
        notes.append(spanish("reports", "session_report.fps_samples", fps["samples"]))
        if n > 1:
            notes.append(
                spanish("reports", "session_report.last_read", _fps(fps["last"]))
            )
    if hitch["count"]:
        notes.append(
            spanish("reports", "session_report.stalls", _number(hitch["count"]))
        )
        if hitch["peak_frame"] is not None:
            notes.append(
                spanish(
                    "reports", "session_report.max_frame", _number(hitch["peak_frame"])
                )
            )
    if audio["last_ms"] is not None:
        notes.append(spanish("reports", "session_report.gaps", _ms(audio["last_ms"])))
    if status == "unknown":
        notes.append(spanish("reports", "session_report.warning"))
    info = "".join(f"<span>{note}</span>" for note in notes)
    return spanish(
        "reports",
        "session_report.session_heading",
        session["id"],
        escape(session["name"]),
        escape(title),
        color,
        end,
        metrics,
        info,
    )


def _render(data):
    sessions = data["sessions"]
    n = len(sessions)
    title = (
        spanish("reports", "session_report.one_session")
        if n == 1
        else spanish("reports", "session_report.many_sessions", n)
    )
    issues = []
    for branch in data["branches"]:
        refs = ", ".join(map(str, branch["sessions"]))
        label = (
            spanish("reports", "session_report.session")
            if len(branch["sessions"]) == 1
            else spanish("reports", "session_report.sessions")
        )
        issues.append(
            spanish(
                "reports", "session_report.fatal_jump", label, refs, branch["target"]
            )
        )
    for code, ids in data["gx2_formats"].items():
        refs = ", ".join(map(str, ids))
        label = (
            spanish("reports", "session_report.session")
            if len(ids) == 1
            else spanish("reports", "session_report.sessions")
        )
        issues.append(
            spanish("reports", "session_report.skipped_surfaces", label, refs, code)
        )
    if data["skipped"]:
        issues.append(spanish("reports", "session_report.logs", data["skipped"]))
    summary = ""
    if issues:
        summary = (
            spanish("reports", "session_report.review") + "".join(issues) + "</ul>"
        )
        if data["gx2_formats"]:
            summary += spanish("reports", "session_report.notes")
        summary += "</section>"
    cards = "".join(_card(session) for session in sessions)
    return spanish("reports", "session_report.page", _STYLE, title, summary, cards)


def analyze(source: Path, output: Path, log, cancelled) -> Path:
    """Analyze one .log file or a directory without recursion. Return the HTML report path."""
    _check(cancelled)
    sources = list(source) if isinstance(source, (tuple, list)) else [source]
    paths = [Path(v).expanduser().absolute() for v in sources]
    out = Path(output).expanduser().absolute()
    if any(linked(p) for path in (*paths, out) for p in (path, *path.parents)):
        raise ValueError(spanish("reports", "session_report.select_source"))
    paths = [p.resolve() for p in paths]
    out = out.resolve()
    root = out / "Sesiones"
    if any(src == out or src == root or src in out.parents for src in paths) or linked(
        root
    ):
        raise ValueError(spanish("reports", "session_report.select_destination"))
    sessions = []
    skipped = used = mixed = 0
    files = set()
    for src in paths:
        files.update(_files(src, cancelled))
        if len(files) > _MAX_FILES:
            raise ValueError(
                spanish("reports", "session_report.select_directory", _MAX_FILES)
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
                raise ValueError(spanish("reports", "session_report.select_fewer"))
            file.seek(0)
            log(spanish("reports", "session_report.reading", len(sessions) + 1))
            try:
                sessions.append(_parse(file, path.name, size, cancelled))
            except _MixedSessions as exc:
                # Keep independent logs in a batch usable.
                log(str(exc))
                skipped += 1
                mixed += 1
    if not sessions:
        if mixed:
            raise ValueError(spanish("reports", "session_report.detected"))
        raise ValueError(spanish("reports", "session_report.no_logs"))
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
        raise ValueError(spanish("reports", "session_report.other_directory"))
    html = _render(data)
    _check(cancelled)
    dest.mkdir(parents=True, exist_ok=True)
    store(metadata, data)
    write(report, html)
    log(spanish("reports", "session_report.report"))
    return report
