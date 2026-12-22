"""Windows ARM64 build backend. Child processes use only the packaged toolset."""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from concurrent.futures import FIRST_COMPLETED, ThreadPoolExecutor, wait
from pathlib import Path, PurePosixPath

from core.locales import spanish

from .build import CREATE, ROOT, digest, read, store
from .catalog import linked

SDK = ROOT / ("portable" if getattr(sys, "frozen", False) else "local/portable")
_PREFIX = "devkitA64/bin/aarch64-none-elf-"
_REQUIRED = {
    *(_PREFIX + tool + ".exe" for tool in ("gcc", "ar", "nm", "g++")),
    "devkitA64/aarch64-none-elf/bin/as.exe",
    "devkitA64/aarch64-none-elf/bin/ld.exe",
    "devkitA64/aarch64-none-elf/include/setjmp.h",
    "devkitA64/aarch64-none-elf/include/machine/setjmp.h",
    "tools/bin/nacptool.exe",
    "tools/bin/elf2nro.exe",
    "libounce/switch.specs",
    "libounce/switch.ld",
    "libounce/lib/libounce_core.a",
}
_HEADERS = ("ppc.h", "guest_addr.h", "recomp_table.h", "funcs.h", "inline_leaves.h")


def available():
    """Cheap UI check. Always verify the actual tool files before running them."""
    return (
        os.name == "nt"
        and (SDK / "manifest.json").is_file()
        and all((SDK / name).is_file() for name in _REQUIRED)
    )


def verify():
    """Report partial extractions and damaged files before starting a build."""
    message = spanish("diagnostics", "portable.compiler")
    try:
        index = read(SDK / "manifest.json")
        if (
            not isinstance(index, dict)
            or index.get("format") != 1
            or index.get("platform") != "windows-x64"
            or index.get("target") != "aarch64-none-elf"
        ):
            raise ValueError(message)
        files = index.get("files")
        if not isinstance(files, dict) or not _REQUIRED.issubset(files):
            raise ValueError(message)
        for name, expected in files.items():
            path = PurePosixPath(name)
            if (
                not re.fullmatch(r"[a-zA-Z0-9+_/.-]+", name)
                or path.is_absolute()
                or ".." in path.parts
                or path.as_posix() != name
                or linked(SDK / name)
                or digest(SDK / name) != expected
            ):
                raise RuntimeError(f"{message} ({name})")
    except (ValueError, OSError) as exc:
        raise RuntimeError(message) from exc
    return True


def environment(sdk):
    # Avoid installed GCCs or headers changing results on the end user's PC.
    keep = {
        "SYSTEMROOT",
        "WINDIR",
        "SYSTEMDRIVE",
        "COMSPEC",
        "TEMP",
        "TMP",
        "PATHEXT",
        "PROCESSOR_ARCHITECTURE",
        "NUMBER_OF_PROCESSORS",
    }
    env = {k: v for k, v in os.environ.items() if k.upper() in keep}
    env["DEVKITPRO"] = sdk.as_posix()
    env["DEVKITA64"] = (sdk / "devkitA64").as_posix()
    env["PATH"] = os.pathsep.join(str(sdk / p) for p in ("devkitA64/bin", "tools/bin"))
    return env


def _check(cancelled):
    if cancelled():
        raise InterruptedError(spanish("diagnostics", "portable.build_cancelled"))


def _commands(work, sdk):
    env = environment(sdk)

    def invoke(tool, *args):
        process = subprocess.run(
            [sdk / (_PREFIX + tool + ".exe"), *args],
            cwd=work,
            env=env,
            capture_output=True,
            creationflags=CREATE,
            check=False,
        )
        if process.returncode:
            detail = (process.stderr or process.stdout)[:4096].decode(
                "utf-8", errors="replace"
            )
            raise RuntimeError(f"{tool} ({process.returncode}) · {detail}")
        return process.stdout.decode("utf-8", errors="replace").splitlines()

    return invoke


def _summary(invoke, lib, info, objects):
    if invoke("ar", "t", lib.name) != objects:
        raise RuntimeError(spanish("diagnostics", "portable.library"))
    values = invoke("nm", "-g", lib.name)
    defined = set()
    unresolved = set()
    for line in values:
        parts = line.split()
        if len(parts) == 3 and len(parts[1]) == 1:
            defined.add(parts[2])
        elif len(parts) == 2 and parts[0] == "U":
            unresolved.add(parts[1])
    pending = sorted(unresolved - defined)
    if (
        any(n.startswith("f_") for n in pending)
        or "g_recomp_entry_point" not in defined
    ):
        raise RuntimeError(spanish("diagnostics", "portable.references"))
    count = sum(bool(re.fullmatch(r"f_[0-9A-F]{8}", s)) for s in defined)
    if count != info["functions"] or f"f_{info['entry']:08X}" not in defined:
        raise RuntimeError(spanish("diagnostics", "portable.functions"))
    return {
        "objects": len(objects),
        "functions": count,
        "architecture": "AArch64",
        "pending": pending,
        "compiler": invoke("gcc", "--version")[0],
        "sha256": digest(lib),
    }


def _compile_units(names, objects, unit, emit, cancelled, *, interval=5):
    """Report completed objects and the elapsed time of the oldest running unit."""
    starts = {}
    guard = threading.Lock()

    def run(name, obj):
        _check(cancelled)
        with guard:
            starts[name] = time.monotonic()
        try:
            unit(name, obj)
        finally:
            with guard:
                del starts[name]

    with ThreadPoolExecutor(max_workers=min(5, os.cpu_count() or 2)) as pool:
        jobs = {
            pool.submit(run, name, obj)
            for name, obj in zip(names, objects, strict=True)
        }
        pending = jobs
        completed = 0
        stopping = False
        try:
            while pending:
                done, pending = wait(
                    pending, timeout=interval, return_when=FIRST_COMPLETED
                )
                stopping = stopping or cancelled()
                if stopping:
                    # The temporary directory must survive until cc1 and as exit.
                    pending = {job for job in pending if not job.cancel()}
                    if not pending:
                        raise InterruptedError(
                            spanish("diagnostics", "portable.build_cancelled")
                        )
                elif done:
                    for job in done:
                        job.result()
                        completed += 1
                        emit(f"ARM64 · {completed}/{len(jobs)}")
                    continue
                with guard:
                    if not starts:
                        continue
                    name, started = min(starts.items(), key=lambda item: item[1])
                    workers = len(starts)
                seconds = int(time.monotonic() - started)
                emit(
                    f"ARM64 · {completed}/{len(jobs)} · {name} · {seconds}s · {workers} active"
                )
        finally:
            for job in pending:
                job.cancel()


def _compile(src, work, emit, cancelled):
    # Use exactly the ABI flags used to compile profile overrides at link time.
    from . import codegen

    _check(cancelled)
    verify()
    info = read(src / "translation.json")
    invoke = _commands(work, SDK)
    codegen.prepare(work)
    names = sorted(
        p.name for p in src.glob("code_*.c") if re.fullmatch(r"code_\d+\.c", p.name)
    )
    if not names or not (src / "table.c").is_file():
        raise RuntimeError(spanish("diagnostics", "portable.missing_generated"))
    # Do not compile imports.c. A weak fallback must not hide missing services.
    names.append("table.c")
    for name in _HEADERS:
        shutil.copyfile(src / name, work / name)
    objects = [name[:-2] + ".o" for name in names]

    def unit(name, obj):
        codegen.stage_unit(src / name, work / name, work)
        try:
            invoke("gcc", *codegen.CFLAGS, "-c", name, "-o", obj)
        finally:
            (work / name).unlink(missing_ok=True)
        with (work / obj).open("rb") as f:
            h = f.read(20)
        if h[:6] != b"\x7fELF\x02\x01" or h[16:20] != b"\x01\x00\xb7\x00":
            raise RuntimeError(spanish("diagnostics", "portable.invalid_object"))

    _compile_units(names, objects, unit, emit, cancelled)
    _check(cancelled)
    emit("ARM64 · archive")
    lib = work / "libgamecode.a"
    (work / "members.rsp").write_text("\n".join(objects), encoding="ascii")
    invoke("ar", "rcsD", lib.name, "@members.rsp")
    _check(cancelled)
    emit("ARM64 · verify")
    summary = _summary(invoke, lib, info, objects)
    summary["codegen"] = codegen.STAMP
    _check(cancelled)
    lib.replace(src / lib.name)
    store(src / "arm64.json", summary)
    emit(
        spanish("diagnostics", "portable.progress", summary["functions"], len(objects))
    )


def build(src, trace, log, cancelled):
    """Compile into a staging directory on the same volume, then commit the verified archive."""
    with trace.open("w", encoding="utf-8") as stream:

        def emit(text):
            print(text, file=stream, flush=True)
            log(text)

        try:
            with tempfile.TemporaryDirectory(dir=src.parent, prefix=".arm64-") as tmp:
                _compile(src, Path(tmp), emit, cancelled)
        except InterruptedError:
            raise
        except (OSError, ValueError, RuntimeError) as exc:
            print(exc, file=stream, flush=True)
            raise RuntimeError(
                spanish(
                    "diagnostics",
                    "portable.report",
                    str(exc).splitlines()[0][:250],
                    trace.name,
                )
            ) from exc
