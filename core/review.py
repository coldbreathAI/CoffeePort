"""Offline, versioned repairs. Console logs are observations, never executable instructions."""

import hashlib
import re
import secrets
import zipfile
from collections import Counter
from pathlib import Path

from core.locales import spanish

from . import catalog, identity, knowledge, memory, pipeline, ports, report, sd_layout
from .build import digest, read, store

PROJECT = re.compile(
    r"(?:[A-F0-9]{16}|Modulo)-v(?:x|\d+)-[a-f0-9]{12}(?:-port02(?:-r[a-f0-9]{12})?)?"
)


def projects(output):
    folder = output / "Proyectos"
    if not folder.is_dir() or catalog.linked(folder):
        return
    for p in sorted(
        folder.glob("*/manifest.json"), key=lambda f: f.stat().st_mtime_ns, reverse=True
    ):
        if (
            not PROJECT.fullmatch(p.parent.name)
            or catalog.linked(p.parent)
            or catalog.linked(p)
        ):
            continue
        try:
            d = read(p)
            if (
                isinstance(d, dict)
                and isinstance(d.get("title"), str)
                and isinstance(d.get("title_id"), str)
                and isinstance(d.get("modules"), list)
                and all(
                    isinstance(m, dict) and isinstance(m.get("sha256"), str)
                    for m in d["modules"]
                )
                and isinstance(d.get("translation", {}), dict)
                and isinstance(d.get("bytes"), int)
                and isinstance(d.get("version"), (int, type(None)))
                and isinstance(d.get("kind"), str)
            ):
                yield p.parent, d
        except (ValueError, OSError):
            continue


def profiles(*, strict=False):
    complaint = spanish("diagnostics", "review.runtime")
    for directory, spec in ports.engines(strict=strict):
        if spec.get("type") == "automatic":
            if strict:
                ports.verify_kit(directory, spec)
            continue
        try:
            if not (
                isinstance(spec, dict)
                and spec.get("format") == 1
                and isinstance(spec.get("log_profile"), str)
                and spec["log_profile"]
                and isinstance(spec.get("folder"), str)
                and spec["folder"]
                and version(spec.get("release"))
                and isinstance(spec.get("files"), dict)
                and isinstance(spec.get("hooks"), list)
                and isinstance(spec.get("sha256"), str)
                and re.fullmatch("[a-f0-9]{64}", spec["sha256"])
            ):
                raise ValueError(complaint)
        except (ValueError, OSError) as exc:
            if strict:
                raise ValueError(complaint) from exc
            continue
        yield directory, spec


def version(v):
    if not isinstance(v, str) or not re.fullmatch(r"\d{1,5}\.\d{1,5}\.\d{1,5}", v):
        return None
    return tuple(map(int, v.split(".")))


def revision_id(spec):
    return hashlib.sha256(
        (spec["sha256"] + "." + spec["release"]).encode("ascii")
    ).hexdigest()[:12]


def _resolved_dynamic(session, rule, spec, missing):
    """A missing export and an unrelated null branch are not a diagnosis."""
    symbol = rule.get("dynamic")
    branch = session.get("branch")
    frame = session.get("crash_frame")
    exports = spec.get("exports")
    if not (
        spec.get("type") == "automatic"
        and isinstance(symbol, str)
        and symbol in missing
        and isinstance(exports, list)
        and session.get("status") == "branch"
        and isinstance(branch, dict)
        and branch.get("target") == branch.get("ctr") == "00000000"
        and type(frame) is int
        and frame == 0
    ):
        return set()
    # Match the entire, case-sensitive function name in the same library.
    # Data imports, near misses and other libraries still need investigation.
    library = symbol.partition(".")[0]
    covered = set()
    for item in missing:
        match = re.fullmatch(r"(\w+)\.(\w+) \(func\)", item, re.ASCII)
        if match and match[1] == library and f"imp_{library}_{match[2]}" in exports:
            covered.add(item)
    return covered if symbol in covered else set()


def _vertex_failure(session, gpu):
    """The renderer reports the next frame before issuing commands."""
    if not isinstance(gpu, dict):
        return False
    aborted = gpu.get("renderer_abort_frame")
    return (
        session.get("status") in ("fatal", "crash")
        and not session.get("game_data_issue")
        and not session.get("branch")
        and not gpu.get("driver_abort")
        and gpu.get("queue_fault") is True
        and gpu.get("error") == "GPU method error"
        and gpu.get("notification") in (None, "graphics exception")
        and gpu.get("vertex_size_index_header") is True
        and type(aborted) is int
        and aborted >= 0
        and aborted == session.get("crash_frame")
        and ("queue_frame" not in gpu or gpu["queue_frame"] == aborted + 1)
    )


def _same_guest_abort(session, branch):
    """The guest and branch records must identify the same post-startup failure."""
    detail = session.get("branch_abort")
    return (
        session.get("status") == "branch"
        and isinstance(detail, dict)
        and detail.get("guest_lr_matches") is True
        and type(detail.get("frame")) is int
        and detail["frame"] > 0
        and detail["frame"] == session.get("crash_frame")
        and branch.get("target") == branch.get("ctr")
        and not session.get("gpu")
        and not session.get("game_data_issue")
    )


def inspect_sessions(sessions, spec):
    """Check all the logs. Don't retry a known fix if it failed again in an updated build."""
    matches = [s for s in sessions if s.get("profile") == spec["log_profile"]]
    state = {
        "profile": spec["log_profile"],
        "target": spec["release"],
        "fixes": [],
        "repeated": [],
        "other": 0,
        "incomplete": 0,
        "followup": [],
        "labels": {
            r["id"]: r["labels"] for r in spec.get("repairs", []) if r.get("labels")
        },
    }
    target = version(spec["release"])
    for s in matches:
        raw = s.get("engine_version") or s.get("nexo_version")
        current = (
            version(raw)
            if raw
            else (0, 1, 0)
            if (
                s.get("build") in spec.get("legacy_builds", [])
                or hashlib.sha256(str(s.get("build") or "").encode()).hexdigest()
                in spec.get("legacy_hashes", [])
            )
            else None
        )
        branch = s.get("branch") or {}
        events = set(s.get("gx2_formats", []))
        dynamic = s.get("dynamic_imports") or []
        valid = isinstance(dynamic, list) and all(isinstance(v, str) for v in dynamic)
        missing = set(dynamic) if valid else set()
        fatal = s.get("status") in ("fatal", "branch", "crash")
        # A driver fault can be logged before the process has time to emit
        # FATAL. Shader timing and an intentional skip are not failures.
        gpu = s.get("gpu") or {}
        prep = s.get("shader_prep") or {}
        gpu_issue = not isinstance(gpu, dict) or bool(
            gpu.get("queue_fault")
            or gpu.get("driver_abort")
            or gpu.get("error")
            or gpu.get("notification")
            or "renderer_abort_frame" in gpu
        )
        prep_issue = not isinstance(prep, dict) or bool(
            prep.get("failed") or prep.get("timeout") or prep.get("invalid_list")
        )
        files = s.get("file_check") or {}
        file_issue = not isinstance(files, dict) or bool(files.get("errors"))
        workers = s.get("workers") or {}
        worker_issue = not isinstance(workers, dict) or bool(workers.get("failed"))
        if worker_issue:
            state["worker_failure"] = state.get("worker_failure", 0) + 1
        elif s.get("startup_workers") and s.get("status") == "unknown":
            # A watchdog sample is diagnostic context for an incomplete log.
            # It cannot establish a crash or authorize an automatic rebuild.
            state["startup_workers"] = state.get("startup_workers", 0) + 1
        incomplete = s.get("status") not in ("exit", "fatal", "branch", "crash") or (
            isinstance(prep, dict) and "cached" in prep and not prep.get("status")
        )
        state["incomplete"] += int(incomplete)
        if s.get("game_data_issue") and current and target and current <= target:
            state["full_install"] = True
            if "game_data" not in state["fixes"]:
                state["fixes"].append("game_data")
            if not branch:
                fatal = False
        for rule in spec.get("repairs", []):
            fixed = version(rule.get("fixed"))
            if rule.get("rpx_sha256") and rule["rpx_sha256"] != spec.get("sha256"):
                continue
            if (
                rule.get("branch")
                and spec.get("type") == "automatic"
                and not rule.get("rpx_sha256")
            ):
                continue
            affected = rule.get("affected")
            if (
                affected
                and current
                and fixed
                and current < fixed
                and raw not in affected
            ):
                continue
            if rule.get("gpu"):
                if (
                    not knowledge.valid_vertex_rule(rule, knowledge.scope(spec))
                    or not current
                    or not fixed
                    or not target
                    or fixed > target
                    or not _vertex_failure(s, gpu)
                ):
                    continue
                fatal = gpu_issue = False
            elif rule.get("dynamic"):
                # Only shipped automatic releases can trigger a rebuild. A
                # later recurrence is a regression, never a request to retry.
                if (
                    not current
                    or not target
                    or not fixed
                    or fixed > target
                    or (
                        current < fixed
                        and not affected
                        and (
                            rule["id"] != "erreula_dynamic"
                            or raw not in ("0.4.0", "0.4.1")
                        )
                    )
                ):
                    continue
                covered = _resolved_dynamic(s, rule, spec, missing)
                if not covered:
                    continue
                missing.difference_update(covered)
                fatal = False
            elif (
                rule.get("branch")
                and branch.get("target") == rule["branch"]
                and branch.get("lr") == rule.get("lr")
                and (
                    not rule.get("require_guest_abort") or _same_guest_abort(s, branch)
                )
            ):
                fatal = False
            elif rule.get("format") and rule["format"] in events:
                events.remove(rule["format"])
            else:
                continue
            if not current or not fixed or not target or fixed > target:
                state["other"] += 1
                continue
            key = "repeated" if current >= fixed else "fixes"
            if rule["id"] not in state[key]:
                state[key].append(rule["id"])
        state["other"] += (
            int(fatal or gpu_issue)
            + int(prep_issue)
            + int(file_issue)
            + int(worker_issue)
            + len(events)
            + int(bool(missing) or not valid)
        )
        fps = s.get("fps") or {}
        if (
            current
            and target
            and current >= target
            and s.get("status") == "exit"
            and not (
                incomplete or gpu_issue or prep_issue or file_issue or worker_issue
            )
            and not s.get("gx2_formats")
            and not dynamic
            and not s.get("game_data_issue")
            and fps.get("samples", 0) >= 3
            and (fps.get("tail_mean") or 0) > 0
        ):
            state["followup"].append(s["name"])
    # A clean exit on the same runtime does not establish that the specific
    # missing game files were restored. Only compare versioned engine fixes.
    observed = (
        state["followup"]
        and state["fixes"]
        and not state.get("full_install")
        and not state["other"]
        and not state["incomplete"]
    )
    state["status"] = (
        "regression"
        if state["repeated"]
        else "observed"
        if observed
        else "available"
        if state["fixes"]
        else "unknown"
        if state["other"] or state["incomplete"]
        else "clear"
    )
    return state


def library_module(data):
    """Match the build selector. A companion RPL is never a second executable."""
    modules = [
        m
        for m in data["modules"]
        if isinstance(m.get("name"), str) and m["name"].lower().endswith(".rpx")
    ]
    if len(modules) > 1:
        modules = [m for m in modules if m["name"] == data.get("main_module")]
    return modules[0] if len(modules) == 1 else None


def library_engines(output):
    specific = list(profiles())
    yield from specific
    seen = {(s["title_id"], s["version"], s["sha256"]) for _, s in specific}
    for path, spec in ports.engines(strict=False):
        if spec.get("type") != "automatic":
            continue
        for _, data in projects(output):
            if (
                data.get("kind") != "base"
                or not isinstance(data.get("port"), dict)
                or data["port"].get("status") != "ready"
            ):
                continue
            mod = library_module(data)
            if not mod or (data["title_id"], data["version"], mod["sha256"]) in seen:
                continue
            try:
                bound = ports.automatic.bind(spec, data, mod)
            except (AttributeError, TypeError, KeyError, ValueError):
                continue
            if bound:
                seen.add((data["title_id"], data["version"], mod["sha256"]))
                yield path, bound


def screen_games(output):
    """Only show titles the user added to the currently selected library."""
    available = [spec for _, spec in library_engines(output) if spec.get("layouts")]
    seen = set()
    for _, data in projects(output):
        for spec in available:
            if (
                spec["folder"] not in seen
                and data.get("kind") == "base"
                and data.get("title_id") == spec["title_id"]
                and data.get("version") == spec["version"]
                and any(
                    m.get("name") == spec["rpx"] and m.get("sha256") == spec["sha256"]
                    for m in data["modules"]
                )
            ):
                seen.add(spec["folder"])
                yield data["title"], spec["folder"]


def _matching(output, spec):
    for folder, d in projects(output):
        if (
            d.get("kind") != "base"
            or d.get("title_id") != spec["title_id"]
            or d.get("version") != spec["version"]
        ):
            continue
        if any(
            m.get("name") == spec["rpx"] and m.get("sha256") == spec["sha256"]
            for m in d.get("modules", [])
            if isinstance(m, dict)
        ):
            yield folder, d


def _valid_update(folder, kit, spec, cancelled):
    """A previous package must pass both its recorded hash and NRO checks before reuse."""
    root = folder / "Switch2"
    file = root / "compilacion.json"
    if catalog.linked(root) or catalog.linked(file) or not file.is_file():
        return None
    receipt = read(file)
    if (
        not isinstance(receipt, dict)
        or receipt.get("release") != spec["release"]
        or not isinstance(receipt.get("signature"), dict)
        or not identity.matches(receipt["signature"], spec)
        or receipt["signature"].get("sd_prefix") != sd_layout.prefix(spec)
        or receipt["signature"].get("kit") != digest(kit / "runtime.json")
    ):
        return None
    if spec.get("type") == "automatic":
        # All titles built with the same automatic runtime share its kit
        # digest. Bind this particular receipt to its project and edition too.
        manifest = folder / "manifest.json"
        if catalog.linked(manifest) or not manifest.is_file():
            return None
        data = read(manifest)
        if not isinstance(data, dict):
            return None
        tr, port = data.get("translation"), data.get("port")
        signature = receipt["signature"]
        if (
            not isinstance(tr, dict)
            or not isinstance(port, dict)
            or data.get("title_id") != spec["title_id"]
            or data.get("version") != spec["version"]
            or receipt.get("profile") != spec["log_profile"]
            or tr.get("sha256") != spec["sha256"]
            or not tr.get("library_sha256")
            or tr["library_sha256"] != signature.get("library")
            or not data.get("files_sha256")
            or data["files_sha256"] != signature.get("files")
            or port.get("status") != "ready"
            or port.get("nro_sha256") != receipt.get("nro_sha256")
        ):
            return None
    ports.checkpoint(cancelled)
    if (
        receipt.get("update")
        != f"{sd_layout.game_name(spec)}-Switch2-{identity.resolve(spec)['version']}-actualizacion.zip"
    ):
        return None
    update = root / receipt["update"]
    if (
        catalog.linked(update)
        or not update.is_file()
        or digest(update) != receipt.get("update_sha256")
    ):
        return None
    path = sd_layout.prefix(spec) + sd_layout.game_name(spec) + ".nro"
    with zipfile.ZipFile(update) as z:
        if (
            sorted(z.namelist()) != ["LEEME.txt", path]
            or z.getinfo(path).file_size > 512 << 20
        ):
            return None
        with z.open(path) as src:
            if hashlib.file_digest(src, "sha256").hexdigest() != receipt["nro_sha256"]:
                return None
    return update


def _full_package(folder, spec, cancelled):
    root = folder / "Switch2"
    if catalog.linked(root) or catalog.linked(root / "compilacion.json"):
        return None
    receipt = read(root / "compilacion.json")
    if (
        not isinstance(receipt, dict)
        or receipt.get("release") != spec["release"]
        or not isinstance(receipt.get("signature"), dict)
        or not identity.matches(receipt["signature"], spec)
        or receipt["signature"].get("sd_prefix") != sd_layout.prefix(spec)
        or receipt.get("full")
        != f"{sd_layout.game_name(spec)}-Switch2-{identity.resolve(spec)['version']}-completo-privado.zip"
    ):
        return None
    ports.checkpoint(cancelled)
    full = root / receipt["full"]
    if (
        full.is_file()
        and not catalog.linked(full)
        and digest(full) == receipt.get("full_sha256")
    ):
        return full
    return None


def delivery(folder, kit, spec, state, cancelled):
    update = _valid_update(folder, kit, spec, cancelled)
    if not update:
        return {}
    if not state.get("full_install"):
        return {"update": str(update)}
    full = _full_package(folder, spec, cancelled)
    return {"full": str(full)} if full else {}


def saved_sources(output, spec, cancelled, log=lambda s: None):
    """Prefer a managed extraction. Use only a verified full package as fallback."""
    backups = []
    attempted = set()
    source_root = (output / "Datos").resolve()
    for folder, d in _matching(output, spec):
        try:
            r = folder / "Switch2"
            if not catalog.linked(r) and not catalog.linked(r / "compilacion.json"):
                rec = read(r / "compilacion.json")
                if sd_layout.archive_name(rec["full"]) and rec["full"].endswith(
                    "-completo-privado.zip"
                ):
                    f = r / rec["full"]
                    if not catalog.linked(f) and f.is_file():
                        backups.append((f, rec["full_sha256"]))
        except (OSError, ValueError, TypeError, KeyError):
            pass
        try:
            ports.checkpoint(cancelled)
            raw = Path(d.get("data_path", ""))
            if raw.drive or raw.root or catalog.linked(output / "Datos"):
                continue
            p = (folder / raw).resolve()
            index = folder / "Archivos.sha256"
            if (
                p in attempted
                or not p.is_relative_to(source_root)
                or not p.is_dir()
                or not index.is_file()
                or catalog.linked(index)
            ):
                continue
            if digest(index) != d.get("files_sha256"):
                continue
            attempted.add(p)
            if (
                pipeline.verify_files(p, folder, log, cancelled) == d["files_sha256"]
                and digest(p / "code" / spec["rpx"]) == spec["sha256"]
            ):
                yield p
        except InterruptedError:
            raise
        except (OSError, ValueError, TypeError, KeyError):
            continue
    for f, h in backups:
        ports.checkpoint(cancelled)
        try:
            if digest(f) == h:
                yield f
        except InterruptedError:
            raise
        except OSError:
            continue


def repair(session_report, output, log, cancelled, source=None, apply=True):
    """Rebuild from a checked game only. Revisions never overwrite the prior installation."""
    record = read(session_report.with_name("sesion.json"))
    sessions = record["sessions"]
    journal = memory.Journal(output, cancelled)
    candidates = [
        (kit, spec)
        for kit, spec in library_engines(output)
        if any(s.get("profile") == spec["log_profile"] for s in sessions)
    ]
    # Generic logs identify title ID and version, but not the RPX digest.
    # Two distinct executables with that same label cannot be disambiguated.
    counts = Counter(spec["log_profile"] for _, spec in candidates)
    states = []
    plans = []
    pins = journal.pins(sessions)
    for kit, spec in candidates:
        group = [s for s in sessions if s["profile"] == spec["log_profile"]]
        if counts[spec["log_profile"]] > 1 or any(
            pins.get(s["sha256"], spec["sha256"]) != spec["sha256"] for s in group
        ):
            continue
        pins.update({s["sha256"]: spec["sha256"] for s in group})
        state = inspect_sessions(sessions, spec)
        journal.compare(state, sessions, spec)
        states.append(state)
        plans.append((kit, spec, state))
    receipt = {
        "checks": states,
        "logs": [s["sha256"] for s in sessions],
        "bindings": {key: value for key, value in pins.items() if value != "ambiguous"},
    }
    # Pin before compiling so the new build can trace its own triggering case.
    store(session_report.with_name("Revision.json"), receipt)
    for kit, spec, state in plans:
        if not apply or state["status"] != "available":
            continue
        ports.verify_kit(kit, spec)
        if not source:
            for folder, _ in _matching(output, spec):
                ports.checkpoint(cancelled)
                try:
                    result = delivery(folder, kit, spec, state, cancelled)
                except InterruptedError:
                    raise
                except (ValueError, KeyError, OSError, zipfile.BadZipFile):
                    continue
                if result:
                    state.update(status="verified", **result)
                    break
            if state["status"] == "verified":
                continue
        state["status"] = "needs_source"
        seen = set()
        inputs = [source] if source else saved_sources(output, spec, cancelled, log)
        for origin in inputs:
            if origin in seen:
                continue
            seen.add(origin)
            ports.checkpoint(cancelled)
            try:
                log(spanish("diagnostics", "review.review") + spec["log_profile"])
                rev = revision_id(spec)
                if (
                    source
                    or len(seen) > 1
                    or any((output / "Proyectos").glob("*-r" + rev))
                ):
                    rev = secrets.token_hex(6)
                files = pipeline.process(
                    origin,
                    output,
                    "port",
                    log,
                    cancelled,
                    expected=spec["sha256"],
                    revision=rev,
                )
                for f in files:
                    data = read(f.with_name("manifest.json"))
                    info = report.port_summary(data, f.parent)
                    if info.get("status") != "ready":
                        state["detail"] = info.get("message", "")
                        continue
                    result = delivery(f.parent, kit, spec, state, cancelled)
                    if result:
                        state.update(status="rebuilt", report=str(f), **result)
                        break
                if state["status"] == "rebuilt":
                    break
            except InterruptedError:
                raise
            except (OSError, ValueError, RuntimeError, zipfile.BadZipFile) as exc:
                state["detail"] = str(exc)
        if state["status"] == "rebuilt":
            state.pop("detail", None)
    covered = {s["profile"] for s in states}
    if any(s["profile"] not in covered for s in sessions):
        states.append(
            {
                "status": "unsupported",
                "profile": "",
                "fixes": [],
                "other": 0,
                "repeated": [],
            }
        )
    store(session_report.with_name("Revision.json"), receipt)
    return states


def screen_pack(output, folder, layout, controller="auto"):
    """A separate patch keeps an existing user's layout intact on future game updates."""
    spec = next((s for _, s in library_engines(output) if s["folder"] == folder), None)
    if (
        not spec
        or not re.fullmatch("[a-zA-Z0-9_-]+", folder)
        or layout not in ("tv", "gamepad", "pip", "split")
        or layout not in spec.get("layouts", [])
        or controller not in ("auto", "pro", "gamepad")
        or (controller != "auto" and spec.get("controller") != 3)
    ):
        raise ValueError(spanish("diagnostics", "review.configuration"))
    dest = output / "GamePad"
    if catalog.linked(dest):
        raise ValueError(spanish("diagnostics", "review.destination"))
    dest.mkdir(parents=True, exist_ok=True)
    name = sd_layout.prefix(spec) + "coffeeport-screen.ini"
    title = sd_layout.game_name(spec)
    payload = f"layout={layout}\n".encode("ascii")
    if controller != "auto":
        payload += f"controller={controller}\n".encode("ascii")
        layout += "-" + controller
    path = dest / f"{title}-{layout}.zip"
    if path.exists() or catalog.linked(path):
        if not catalog.linked(path):
            try:
                with zipfile.ZipFile(path) as z:
                    if (
                        z.namelist() == [name]
                        and z.getinfo(name).file_size == len(payload)
                        and z.read(name) == payload
                    ):
                        return path
            except (OSError, zipfile.BadZipFile):
                pass
        path = dest / f"{title}-{layout}-{secrets.token_hex(3)}.zip"
    with zipfile.ZipFile(path, "x") as z:
        z.writestr(name, payload)
    with zipfile.ZipFile(path) as z:
        if z.read(name) != payload:
            raise ValueError(spanish("diagnostics", "review.failed"))
    return path
