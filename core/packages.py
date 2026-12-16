"""Validación estructural de paquetes de instalación y adaptador local para CDecrypt."""

import hashlib
import shutil
import struct
import subprocess
import time
from pathlib import Path

from .catalog import linked


def check_package(path: Path):
    files = {}
    for f in path.iterdir():
        if linked(f):
            raise ValueError(f"Se encontró un enlace en el paquete. Revisa {f.name}.")
        if not f.is_file():
            continue
        key = f.name.casefold()
        if key in files:
            raise ValueError(
                f"El paquete tiene nombres de archivo ambiguos. Revisa {f.name}."
            )
        files[key] = f
    tmd = files.get("title.tmd")
    if not tmd or tmd.stat().st_size > 8 * 1024**2:
        raise ValueError("Falta title.tmd o tiene un tamaño inesperado.")
    data = tmd.read_bytes()
    if len(data) < 0xB04:
        raise ValueError("title.tmd está incompleto.")
    title = data[0x18C:0x194].hex().upper()
    version, n = struct.unpack_from(">HH", data, 0x1DC)
    if n == 0 or len(data) < 0xB04 + n * 48:
        raise ValueError("La tabla de contenidos de title.tmd está vacía o truncada.")
    ids, indices, total, tables = set(), set(), 0, 0
    for i in range(n):
        cid, idx, flags, size, digest = struct.unpack_from(
            ">IHHQ32s", data, 0xB04 + i * 48
        )
        if cid in ids or idx in indices:
            raise ValueError("El paquete contiene entradas repetidas.")
        ids.add(cid)
        indices.add(idx)
        name = f"{cid:08x}"
        app = files.get(name + ".app")
        if not app:
            raise ValueError(f"Falta {name}.app. Vuelve a copiar el paquete completo.")
        if app.stat().st_size not in (size, (size + 15) // 16 * 16):
            raise ValueError(f"{app.name} tiene un tamaño distinto al de title.tmd.")
        total += size
        if flags & 2:
            h = files.get(name + ".h3")
            if not h or not 0 < h.stat().st_size <= 8 * 1024**2:
                raise ValueError(
                    f"Falta la tabla de integridad {name}.h3 o está dañada."
                )
            if hashlib.sha1(h.read_bytes()).digest() != digest[:20]:
                raise ValueError(f"{h.name} no coincide con title.tmd.")
            tables += 1
    if "title.tik" not in files or files["title.tik"].stat().st_size == 0:
        raise ValueError(
            "El paquete está incompleto. Falta title.tik o está vacío. También puedes abrir la carpeta ya extraída."
        )
    return {
        "title_id": title,
        "version": version,
        "contents": n,
        "bytes": total,
        "tables": tables,
    }


def convert(path, dest, tool, log=print, cancelled=lambda: False):
    info = check_package(path)
    log(
        f"{info['title_id']} · {info['contents']} contenidos · {info['tables']} tablas H3 verificadas"
    )
    if not Path(tool).is_file():
        raise RuntimeError(
            "Falta tools/cdecrypt/cdecrypt.exe. Abre una copia extraída o restaura el conversor local."
        )
    if shutil.disk_usage(dest.parent).free < info["bytes"] + 64 * 1024**2:
        raise RuntimeError("Libera espacio en el destino o elige otra unidad.")
    dest.mkdir(exist_ok=True)
    if linked(dest) or any(dest.iterdir()):
        raise RuntimeError("El destino temporal debe estar vacío.")
    log("Convirtiendo el paquete de instalación…")
    with subprocess.Popen(
        [str(Path(tool).resolve()), str(path.resolve()), str(dest.resolve())],
        cwd=dest,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
    ) as proc:
        try:
            start = last = time.monotonic()
            while proc.poll() is None:
                if cancelled():
                    raise InterruptedError("Conversión cancelada.")
                if time.monotonic() - last >= 10:
                    log(f"Extrayendo archivos · {int(time.monotonic() - start)} s")
                    last = time.monotonic()
                time.sleep(0.2)
        finally:
            if proc.poll() is None:
                proc.terminate()
                proc.wait()
        if proc.returncode:
            raise RuntimeError(
                f"El conversor no pudo completar el paquete (código {proc.returncode}). Comprueba la copia o abre la versión extraída."
            )
    if not (dest / "content").is_dir():
        raise RuntimeError("El conversor terminó sin generar la carpeta content.")
    return info
