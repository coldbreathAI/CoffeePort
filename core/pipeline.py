"""Import in stages and keep the output directory separate from the original files."""

import hashlib
import os
import re
import sys
import tempfile
import zipfile
from pathlib import Path

from core.locales import spanish

from . import archives, catalog, disc, library, packages, ports, report, wua, wuhb
from .build import ROOT, arm64, digest, generate_c, read, store, write
from .edition import WORKSPACE as DEFAULT_OUTPUT
from .presentation import ZipMeter
from .project_bin import building

CONVERTER = ROOT / "tools/cdecrypt/cdecrypt.exe"
FORMATS = {
    **dict.fromkeys(archives.WRAPPERS, archives.unpack),
    "ZIP": archives.unpack,
    "7z": archives.unpack,
    "RAR": archives.unpack,
    "WUA": wua.unpack,
    "WUHB": wuhb.unpack,
    "WUD": disc.unpack,
    "WUX": disc.unpack,
}
sys.path.insert(0, str(ROOT / "vendor"))


def stamp(path):
    """Fingerprint local input including sidecars and multi-volume sets."""
    root = path if path.is_dir() else path.parent
    files = archives.volumes(path) if path.is_file() else catalog.inventory(path)
    h = hashlib.sha256()
    for f in files:
        stat = f.stat()
        h.update(f.relative_to(root).as_posix().encode("utf-8"))
        h.update(f"\0{stat.st_size}/{stat.st_mtime_ns}\0".encode())
        if f.suffix.lower() in (".rpx", ".rpl", ".xml", ".tmd", ".h3"):
            h.update(digest(f).encode())
    return h.hexdigest()


def convert(kind, src, output, log, cancelled, revision=""):
    pkg = packages.check_package(src) if kind == "WUP" else None
    token = stamp(src)
    name = (pkg["title_id"] if pkg else kind) + "-" + token[:16]
    if revision:
        if not re.fullmatch(r"[a-f0-9]{12}", revision):
            raise ValueError(spanish("diagnostics", "pipeline.invalid_revision_id"))
        name += "-r" + revision
    cache = output / "Datos" / name
    data = cache / "Juego"
    if cache.exists():
        if (cache / "estado.json").is_file() and data.is_dir():
            state = read(cache / "estado.json")
            if (
                isinstance(state, dict)
                and state.get("input") == token
                and state.get("result") == stamp(data)
            ):
                log(spanish("diagnostics", "pipeline.convert", kind))
                return data, pkg
        raise RuntimeError(spanish("diagnostics", "pipeline.conversion_changed", name))
    cache.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".entrada-", dir=cache.parent) as tmp:
        stage = Path(tmp) / "salida"
        stage.mkdir()
        dest = stage / "Juego"
        if pkg:
            packages.convert(src, dest, CONVERTER, log, cancelled)
        else:
            FORMATS[kind](src, dest, log)
        if cancelled():
            raise InterruptedError(spanish("diagnostics", "pipeline.cancelled"))
        if stamp(src) != token:
            raise RuntimeError(spanish("diagnostics", "pipeline.input_changed"))
        if not dest.is_dir() or not any(dest.iterdir()):
            raise ValueError(spanish("diagnostics", "pipeline.empty_container"))
        if kind in ("WUP", "WUD", "WUX"):
            check = catalog.inspect(dest, kind)
            if pkg and check["title_id"] and check["title_id"] != pkg["title_id"]:
                raise ValueError(spanish("diagnostics", "pipeline.id_changed"))
        store(
            stage / "estado.json",
            {"input": token, "result": stamp(dest), "format": kind},
        )
        stage.rename(cache)
    return data, pkg


def publish(dest, info):
    store(dest / "manifest.json", info)
    write(dest / "Informe.html", report.render(info, dest))
    return dest / "Informe.html"


def verify_files(root, dest, log, cancelled, *, total=None):
    index = dest / "Archivos.sha256"
    base = root if root.is_dir() else root.parent
    files = sorted(catalog.inventory(root))
    if total is None:
        total = sum(f.stat().st_size for f in files)
    progress = ZipMeter(log, "source", total, len(files))
    lines = []
    for f in files:
        if cancelled():
            raise InterruptedError(spanish("diagnostics", "pipeline.verifying"))
        with f.open("rb") as stream:
            checksum = progress.digest(stream, cancelled)
        lines.append(f"{checksum}  {f.relative_to(base).as_posix()}\n")
        progress.file_done()
    content = "".join(lines)
    if index.exists() and index.read_text(encoding="utf-8") != content:
        raise ValueError(spanish("diagnostics", "pipeline.data_changed"))
    if not index.exists():
        write(index, content)
    checksum = digest(index)
    progress.finish()
    return checksum


def service_preflight(dest, data, module, log):
    """Stop only a fresh or already blocked port. Keep delivered builds intact."""
    missing = ports.unavailable(module)
    if not missing:
        return False
    if any(dest.iterdir()):
        prior = dest / "manifest.json"
        if not prior.is_file() or catalog.linked(prior):
            return False
        saved = read(prior)
        port = saved.get("port") if isinstance(saved, dict) else None
        if (
            not isinstance(port, dict)
            or port.get("status") != "pending"
            or port.get("issue") != "missing_imports"
        ):
            return False
        # Advisory only. A successful retry must revalidate all generated
        # files, the ARM archive and the complete game index.
        old = saved.get("translation")
        if (
            isinstance(old, dict)
            and old.get("sha256") == module["sha256"]
            and (dest / "Codigo").is_dir()
        ):
            data["translation"] = old
            if saved.get("files_sha256"):
                data["files_sha256"] = saved["files_sha256"]
    data["port"] = ports.diagnose(dest, data, module)
    data["port"]["preflight"] = True
    if data["port"].get("guest_libraries"):
        log(
            spanish("diagnostics", "pipeline.pending_rpl")
            + str(len(data["port"]["guest_libraries"]))
        )
    if data["port"].get("missing_imports"):
        log(
            spanish(
                "diagnostics",
                "pipeline.pending_services",
                len(data["port"]["missing_imports"]),
            )
        )
    return True


def prepare(
    path, output, mode, fmt, package, log, cancelled, *, expected=None, revision=""
):
    data = catalog.inspect(path, fmt)
    if data["kind"] == "homebrew" and mode == "port":
        log(spanish("diagnostics", "pipeline.homebrew"))
        mode = "prepare"
    modules = [m for m in data["modules"] if m["name"].lower().endswith(".rpx")]
    if path.is_file() and fmt.split(" → ")[-1] == "RPX":
        modules = data["modules"]
    if len(modules) > 1 and data.get("main_module"):
        modules = [m for m in modules if m["name"] == data["main_module"]]
        log("RPX · " + data["main_module"] + " · code/cos.xml")
    elif len(modules) > 1:
        data["warnings"].append(spanish("diagnostics", "pipeline.multiple_modules"))
    module = modules[0] if len(modules) == 1 else None
    if module and any(m.get("function_exports") for m in data["modules"]):
        chosen = ports.find_profile(data, module)
        if chosen and ports.uses_runtime(chosen[1]):
            # The automatic binder accepted every RPL as a built-in service.
            # Its own private imports are not dependencies of the linked game.
            for m in data["modules"]:
                if m.get("function_exports") and m["name"].lower().endswith(".rpl"):
                    m["built_in_exports"] = len(m["function_exports"])
    if expected is not None:
        match = ports.find_profile(data, module)
        if not match or match[1]["sha256"] != expected:
            raise ValueError(spanish("diagnostics", "pipeline.invalid_log"))
    log(spanish("diagnostics", "pipeline.file_count", data["title"], data["files"]))
    if package:
        data["package"] = package
    ver = data["version"]
    folder = f"{data['title_id'] or 'Modulo'}-v{ver if ver is not None else 'x'}-{stamp(path)[:12]}"
    if mode == "port":
        # Preserve old translations. Version 02 recognizes scheduled branch tables.
        folder += "-port02"
        match = ports.find_profile(data, module)
        if revision:
            if not re.fullmatch(r"[a-f0-9]{12}", revision):
                raise ValueError(spanish("diagnostics", "pipeline.invalid_revision_id"))
            folder += "-r" + revision
        else:
            # Reuse an already repaired revision when its runtime and game are identical.
            if match:
                kit_id = digest(match[0] / "runtime.json")
                choices = []
                for d in (output / "Proyectos").glob(folder + "-r*"):
                    if not re.fullmatch(
                        re.escape(folder) + r"-r[a-f0-9]{12}", d.name
                    ) or catalog.linked(d):
                        continue
                    try:
                        receipt = ports.previous_build(d / "Switch2")
                        if receipt and receipt["signature"]["kit"] == kit_id:
                            choices.append((d.stat().st_mtime_ns, d.name))
                    except (OSError, ValueError, TypeError, KeyError):
                        continue
                if choices:
                    folder = max(choices)[1]
                    log(spanish("diagnostics", "pipeline.review") + match[1]["release"])
    dest = output / "Proyectos" / folder
    if (
        mode == "port"
        and module
        and module.get("preinit_user")
        and (dest / "Codigo").is_dir()
    ):
        from .rpx import translated_startup

        if not translated_startup(dest / "Codigo", module["preinit_user"]):
            # Leave previously delivered projects intact. Rebuild only where the
            # old translator failed to discover a required function.
            dest = output / "Proyectos" / folder.replace("-port02", "-port03", 1)
    if mode == "port" and module and (dest / "Codigo").is_dir():
        from . import jump_context

        if jump_context.needs_retranslation(dest / "Codigo", module):
            # Keep the original translation untouched. Generate just the
            # required OS continuations or guest counter reads in a sibling.
            dest = output / "Proyectos" / folder.replace("-port02", "-port04", 1)
    dest.mkdir(parents=True, exist_ok=True)
    try:
        data["data_path"] = os.path.relpath(path, dest)
    except ValueError:
        data["data_path"] = str(path)
    data["source_policy"] = "external" if " → " not in fmt else "converted"
    if (
        mode == "port"
        and data["kind"] == "base"
        and module
        and not match
        and service_preflight(dest, data, module, log)
    ):
        return publish(dest, data)
    data["files_sha256"] = verify_files(path, dest, log, cancelled, total=data["bytes"])
    if mode == "port":
        data["port"] = {
            "status": "pending",
            "message": spanish("diagnostics", "pipeline.preparing"),
        }
        if not module or data["kind"] in ("update", "dlc"):
            data["port"] = ports.diagnose(dest, data, module)
            log(
                spanish("diagnostics", "pipeline.compatibility")
                + data["port"]["message"]
            )
            return publish(dest, data)
        if data["kind"] == "base" and not match:
            log(spanish("diagnostics", "pipeline.analysis_only"))
    resume = None
    if mode in ("prepare", "port") and (dest / "manifest.json").is_file():
        prev = read(dest / "manifest.json")
        if not isinstance(prev, dict) or any(
            prev.get(field) is not None and not isinstance(prev[field], dict)
            for field in ("port", "translation")
        ):
            raise ValueError(spanish("diagnostics", "pipeline.manifest"))
        if (
            mode == "prepare"
            and prev.get("translation")
            and module
            and prev["translation"].get("sha256") == module["sha256"]
        ):
            return (
                dest / "Informe.html"
                if (dest / "Informe.html").exists()
                else publish(dest, prev)
            )
        # A cancelled recheck must not hide a previously delivered package.
        if mode == "port" and (prev.get("port") or {}).get("status") == "ready":
            resume = prev
    result = dest / "Informe.html" if resume else publish(dest, data)
    if mode == "prepare" or not module or data["kind"] in ("update", "dlc"):
        return result
    rpx = path if path.is_file() else path / "code" / module["name"]
    try:
        info = generate_c(
            rpx,
            dest,
            data["title_id"] or "0000000000000000",
            module["sha256"],
            log,
            cancelled,
        )
        data["translation"] = {k: v for k, v in info.items() if k != "integrity"}
        if info.get("unhandled"):
            data["warnings"].append(
                spanish("diagnostics", "pipeline.translator", info["unhandled"])
            )
        log(
            spanish(
                "diagnostics",
                "pipeline.functions",
                info["functions"],
                info["unhandled"],
            )
        )
        if not resume:
            publish(dest, data)
        if mode in ("arm64", "port") or (dest / "Codigo/arm64.json").exists():
            arm64(dest, data["translation"], log, cancelled)
            if info.get("unhandled") and not data["translation"]["has_unimplemented"]:
                data["warnings"][-1] = spanish(
                    "diagnostics", "pipeline.failed_translation", info["unhandled"]
                )
            if mode == "port":
                log(spanish("diagnostics", "pipeline.checked"))
                data["port"] = ports.build_port(
                    path, dest, data, module, log, cancelled
                )
                log("Port · " + data["port"]["message"])
            else:
                log(spanish("diagnostics", "pipeline.library"))
    except InterruptedError:
        if mode == "port":
            data["port"] = {
                "status": "pending",
                "message": spanish("diagnostics", "pipeline.cancelled_stage"),
            }
            publish(dest, resume or data)
        raise
    except (OSError, ValueError, RuntimeError, zipfile.BadZipFile) as exc:
        if mode == "port":
            data["port"] = ports.diagnose(dest, data, module, error=exc)
        data["warnings"].append(str(exc))
        log(spanish("diagnostics", "pipeline.pending_stage", exc))
    return publish(dest, data)


def process(
    source: Path,
    output: Path = DEFAULT_OUTPUT,
    mode="arm64",
    log=print,
    cancelled=lambda: False,
    *,
    expected=None,
    revision="",
):
    if mode not in ("arm64", "c", "prepare", "wud", "port", "logs"):
        raise ValueError(spanish("diagnostics", "pipeline.unknown_preparation_mode"))
    src = Path(source).expanduser().resolve()
    out = Path(output).expanduser().resolve()
    if not src.exists():
        raise ValueError(spanish("diagnostics", "pipeline.missing_input", src.name))
    if out == src or src in out.parents:
        raise ValueError(spanish("diagnostics", "pipeline.select_output"))
    if mode == "logs":
        from .session_report import analyze

        return [analyze(src, out, log, cancelled)]
    # Discover treats a directly selected code, content or meta folder as
    # its whole title. Apply that boundary before creating any output.
    if (
        src.is_dir()
        and (src.parent == out or src.parent in out.parents)
        and catalog._title_subfolder(src)
    ):
        raise ValueError(spanish("diagnostics", "pipeline.invalid_output"))
    if src.is_file() and (
        src.name.lower()
        in ("title.tmd", "title.tik", "title.cert", "meta.xml", "cos.xml", "app.xml")
        or src.suffix.lower() in (".app", ".h3", ".rpx", ".rpl")
    ):
        real_root = (
            src.parent.parent
            if src.parent.name.lower() in ("code", "meta")
            else src.parent
        )
        if (
            (real_root / "content").exists() or (real_root / "title.tmd").exists()
        ) and (out == real_root or real_root in out.parents):
            raise ValueError(spanish("diagnostics", "pipeline.invalid_output"))

    def say(text):
        if cancelled():
            raise InterruptedError(spanish("diagnostics", "pipeline.cancelled_search"))
        log(text)

    say(spanish("diagnostics", "pipeline.searching"))
    out.mkdir(parents=True, exist_ok=True)
    results, errors = [], []

    def warn(msg):
        errors.append(msg)
        say(spanish("diagnostics", "pipeline.skipped") + msg)

    def visit(path, trail=(), package=None):
        if len(trail) > 5:
            raise ValueError(
                spanish("diagnostics", "pipeline.too_many_nested_containers")
            )
        found = list(dict.fromkeys(catalog.discover(path, out, warn=warn)))
        if not found:
            raise ValueError(spanish("diagnostics", "pipeline.no_matches", path.name))
        for kind, item in found:
            try:
                say(f"{kind} · {item.name}")
                if item == out or item in out.parents:
                    raise ValueError(spanish("diagnostics", "pipeline.choose_folder"))
                if mode == "wud":
                    if kind == "WUX":
                        dest = out / (disc.image_stem(item) + ".wud")
                        disc.expand_wux(item, dest, say)
                        results.append(dest)
                    continue
                route = (*trail, kind)
                if kind in FORMATS or kind == "WUP":
                    data, detail = convert(kind, item, out, say, cancelled, revision)
                    visit(data, route, detail)
                else:
                    results.append(
                        prepare(
                            item,
                            out,
                            mode,
                            " → ".join(route),
                            package,
                            say,
                            cancelled,
                            expected=expected,
                            revision=revision,
                        )
                    )
            except InterruptedError:
                raise
            except (OSError, RuntimeError, ValueError) as exc:
                warn(str(exc))

    if mode == "wud":
        visit(src)
    else:
        with building(out):
            try:
                visit(src)
            finally:
                if (out / "Proyectos").exists():
                    library.update(out)
    if not results:
        raise RuntimeError(
            errors[0] if errors else spanish("diagnostics", "pipeline.select_input")
        )
    if errors:
        say(spanish("diagnostics", "pipeline.warnings", len(errors)))
    return results
