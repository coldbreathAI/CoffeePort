"""Subprocesos aislados para generar C y objetos de biblioteca. Nunca se ejecuta el juego."""

import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from .catalog import inventory

ROOT = Path(__file__).resolve().parents[1]
CREATE = getattr(subprocess, "CREATE_NO_WINDOW", 0)


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def write(path, content):
    with tempfile.NamedTemporaryFile("w", encoding="utf-8", dir=path.parent, delete=False) as f:
        f.write(content)
    Path(f.name).replace(path)


def store(path, data):
    write(path, json.dumps(data, ensure_ascii=False, indent=2))


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


def run(cmd, trace, log, cancelled, native=False):
    with trace.open("w", encoding="utf-8") as out:
        proc = subprocess.Popen(
            cmd,
            stdout=out,
            stderr=subprocess.STDOUT,
            creationflags=CREATE,
            env={**os.environ, "PYTHONUTF8": "1", "PYTHONDONTWRITEBYTECODE": "1"},
        )
        last = ""
        try:
            while proc.poll() is None:
                if cancelled() and not native:
                    raise InterruptedError("Generación cancelada.")
                if native:
                    rows = trace.read_text(encoding="utf-8", errors="replace").splitlines()
                    if rows and rows[-1] != last and rows[-1].startswith("ARM64"):
                        last = rows[-1]
                        log(last)
                time.sleep(0.35)
        finally:
            if proc.poll() is None:
                if native:
                    proc.wait()
                else:
                    proc.terminate()
                    proc.wait()
    if proc.returncode:
        raise RuntimeError(f"La etapa falló. Consulta {trace.name} en la carpeta del proyecto.")


def to_linux(path):
    if os.name != "nt":
        return str(path)
    if not re.fullmatch("[a-zA-Z]:", path.drive):
        raise RuntimeError("La compilación ARM64 necesita una unidad local.")
    return "/mnt/" + path.drive[0].lower() + path.as_posix()[2:]


def native_cmd(src):
    sdk = os.environ.get("NEXO_SDK", "auto")
    args = ["python3", "-u", to_linux(ROOT / "tools/build_a64.py"), to_linux(src), sdk]
    if os.name == "nt":
        wsl = shutil.which("wsl.exe")
        if not wsl:
            raise RuntimeError(
                "Se guardó el código C. La biblioteca ARM64 requiere WSL y devkitA64 con libounce."
            )
        return [wsl, "-d", os.environ.get("NEXO_WSL", "Ubuntu-24.04"), "--exec", *args]
    return args


def generate_c(rpx, target, tid, sha, log, cancelled):
    dst = target / "Codigo"
    if dst.exists():
        manifest = dst / "translation.json"
        if manifest.is_file():
            info = read(manifest)
            entries = info.get("integrity") if isinstance(info, dict) else None
            actual = {p.name for p in dst.iterdir() if p.suffix in (".c", ".h")}
            if (
                isinstance(entries, dict)
                and entries
                and info.get("sha256") == sha
                and info.get("title_id") == tid
                and all(
                    type(info.get(key)) is int and info[key] >= 0
                    for key in ("entry", "functions", "files", "unhandled")
                )
                and info["files"] == len(list(dst.glob("*.c")))
                and set(entries) == actual
                and all(
                    re.fullmatch("[a-zA-Z0-9_]+[.][ch]", k)
                    and (dst / k).is_file()
                    and digest(dst / k) == val
                    for k, val in entries.items()
                )
            ):
                log("Se ha verificado el código C guardado.")
                return info
        raise RuntimeError(
            "El código guardado ha cambiado. Consérvalo y elige una salida nueva para regenerarlo."
        )
    log("Traduciendo el ejecutable PowerPC a C…")
    with tempfile.TemporaryDirectory(dir=target, prefix=".ppc-") as tmp:
        stage = Path(tmp) / "Codigo"
        cmd = [sys.executable]
        if not getattr(sys, "frozen", False):
            cmd.append(str(ROOT / "nexo.py"))
        try:
            run(
                [*cmd, "--worker", str(rpx), str(stage), tid, sha], target / "traductor.log", log, cancelled
            )
        except RuntimeError:
            if (stage.parent / "error.txt").is_file():
                shutil.copyfile(stage.parent / "error.txt", target / "traductor.log")
            raise
        info = read(stage / "translation.json")
        info["integrity"] = {p.name: digest(p) for p in inventory(stage) if p.suffix in (".h", ".c")}
        store(stage / "translation.json", info)
        stage.rename(dst)
        return info


def arm64(target, info, log, cancelled):
    from . import codegen, portable

    src = target / "Codigo"
    meta = src / "arm64.json"
    lib = src / "libgamecode.a"

    def verified(cached):
        data = read(meta)
        if (
            not isinstance(data, dict)
            or type(data.get("functions")) is not int
            or data["functions"] != info["functions"]
            or type(data.get("objects")) is not int
            or data["objects"] <= 0
            or not isinstance(data.get("pending"), list)
            or not all(isinstance(s, str) for s in data["pending"])
            or data.get("sha256") != digest(lib)
        ):
            if cached:
                raise RuntimeError("No se pudo verificar la biblioteca guardada.")
            raise RuntimeError("La biblioteca generada no pasó la verificación.")
        return data

    data = verified(True) if lib.exists() and meta.exists() else None
    if data is not None and data.get("codegen") == codegen.STAMP:
        log("Biblioteca ARM64 verificada. Se reutiliza sin compilar otra vez.")
    else:
        log("Compilando la biblioteca ARM64 con devkitA64 y libounce…")
        if os.name == "nt" and (portable.SDK.exists() or getattr(sys, "frozen", False)):
            portable.build(src, target / "compilador.log", log, cancelled)
        else:
            run(native_cmd(src), target / "compilador.log", log, cancelled, True)
        data = verified(False)
        if data.get("codegen") != codegen.STAMP:
            raise RuntimeError("El compilador ARM64 no coincide con esta versión de CoffeePort.")
    info.update(
        arm64=True,
        objects=data["objects"],
        library_sha256=data["sha256"],
        pending_symbols=len(data["pending"]),
        has_unimplemented="ppc_unimplemented" in data["pending"],
    )
    if (src / "validation.json").is_file():
        validation = read(src / "validation.json")
        if isinstance(validation, dict) and validation.get("sha256") == data["sha256"]:
            info["validation"] = validation
