"""Reconstrucción de sectores WUX0 e importación local de discos de Wii U."""

import os
import shutil
import struct
import sys
from array import array
from pathlib import Path
from tempfile import TemporaryDirectory

from .archives import _REPARSE, _Member, _validate
from .volumes import identify

_HEADER = struct.Struct("<4sII4xQ8x")
_MAX_IMAGE = 32 << 30
_MAX_MAP = 4 << 20
_BLOCK = 4 << 20
_UNAVAILABLE = (
    "El lector local de discos no está disponible o no ha podido abrir "
    "la imagen con su configuración actual. Importa una copia ya extraída "
    "con las carpetas code, content y meta."
)


def _read(stream, size):
    data = stream.read(size)
    if len(data) != size:
        raise RuntimeError("La imagen WUX está incompleta.")
    return data


def _wux_layout(stream):
    stream.seek(0)
    magic, tag, sector, size = _HEADER.unpack(_read(stream, _HEADER.size))
    if (magic, tag) != (b"WUX0", 0x1099D02E):
        raise RuntimeError("La imagen no es un WUX0 compatible.")
    if not 32 <= sector <= 1 << 20 or sector & (sector - 1):
        raise RuntimeError("Tamaño de sector WUX no válido.")
    count = (size + sector - 1) // sector
    if not 0 < size <= _MAX_IMAGE or count > _MAX_MAP:
        raise RuntimeError(
            "El tamaño del disco o su mapa de sectores WUX no es válido."
        )
    base = ((_HEADER.size + 4 * count + sector - 1) // sector) * sector
    payload = stream.seek(0, os.SEEK_END) - base
    stream.seek(_HEADER.size)
    if not 0 < payload <= count * sector:
        raise RuntimeError("El tamaño del archivo no coincide con el mapa WUX.")
    index = array("I")
    index.frombytes(_read(stream, 4 * count))
    if sys.byteorder != "little":
        index.byteswap()
    full, tail = divmod(payload, sector)
    # Un último sector sin relleno solo puede alimentar el final del disco lógico.
    if tail and (tail != size % sector or index[-1] != full or index.count(full) != 1):
        raise RuntimeError("El último sector físico del WUX está incompleto.")
    if max(index) >= full + bool(tail):
        raise RuntimeError("El mapa WUX apunta a un sector fuera del archivo.")
    return size, sector, base, index


def image_stem(source):
    return identify(source).name.stem


def expand_wux(source: Path, dest: Path, log=print) -> None:
    """Escribe un archivo WUD nuevo, sin interpretar el contenido de los sectores."""
    source, dest = Path(source), Path(dest)
    if os.path.lexists(dest):
        raise RuntimeError("El archivo WUD de destino ya existe. Elige otro nombre.")
    parts = identify(source)
    with parts.open() as stream:
        before = parts.snapshot()
        size, sector, base, index = _wux_layout(stream)
        dest.parent.mkdir(parents=True, exist_ok=True)
        if shutil.disk_usage(dest.parent).free < size:
            raise RuntimeError(
                f"Falta espacio para el WUD. Se necesitan {size / 2**30:.2f} GiB."
            )
        log(f"Reconstruyendo el WUD · {size / 2**30:.2f} GiB")
        with TemporaryDirectory(dir=dest.parent, prefix=".wux-") as tmp:
            staging = Path(tmp) / "disc.wud"
            i = written = percent = 0
            with staging.open("xb") as target:
                while i < len(index):
                    physical = index[i]
                    repeat = i + 1 < len(index) and index[i + 1] == physical
                    # Agrupa tanto sectores idénticos como lecturas secuenciales.
                    stop = min(len(index), i + _BLOCK // sector)
                    j = i + 1
                    while j < stop and index[j] == (
                        physical if repeat else physical + j - i
                    ):
                        j += 1
                    length = min((j - i) * sector, size - written)
                    stream.seek(base + physical * sector)
                    if repeat:
                        chunk = _read(stream, sector) * (j - i)
                        target.write(memoryview(chunk)[:length])
                    else:
                        target.write(_read(stream, length))
                    written += length
                    i = j
                    progress = written * 100 // size
                    if progress > percent:
                        log(f"Reconstrucción WUD · {progress} %")
                        percent = progress
            if before != identify(source).snapshot() or staging.stat().st_size != size:
                raise RuntimeError("La imagen cambió o el WUD quedó incompleto.")
            # rename en Windows falla si el destino apareció durante el proceso.
            if os.name == "nt":
                staging.rename(dest)
            else:
                os.link(staging, dest)


def _members(gm, staging):
    entries, members = [], []
    total = 0
    for i, entry in enumerate(gm.entries):
        if i >= 500_000:
            raise RuntimeError("El índice del disco supera las 500 000 entradas.")
        path = entry.path
        if (not path and entry.is_dir) or getattr(entry, "flags", 0) & 0x80:
            continue
        if (
            not path
            or path.startswith("/")
            or "\\" in path
            or ":" in path
            or any(
                not part or part in (".", "..") or len(part.encode("utf-16-le")) > 510
                for part in path.split("/")
            )
        ):
            raise RuntimeError("El disco contiene una ruta no válida para Windows.")
        folder, _, rest = path.partition("/")
        if folder.casefold() not in ("code", "content", "meta"):
            continue
        if not rest and not entry.is_dir:
            raise RuntimeError(
                "El disco contiene un archivo en lugar de una carpeta de juego."
            )
        # En las carpetas FST, size indica el fin del subárbol, no bytes en disco.
        size = 0 if entry.is_dir else entry.size
        total += size
        if size < 0 or total > _MAX_IMAGE:
            raise RuntimeError(
                "El tamaño declarado por la partición de juego no es válido."
            )
        entries.append(entry)
        members.append(_Member(path, entry.is_dir, size))
    return zip(entries, _validate(members, staging)), total


class _Output:
    """Limita cada lectura al tamaño FST y conserva la cancelación del usuario."""

    def __init__(self, total, log):
        self.total = total
        self.log = log
        self.written = self.percent = 0
        self.cancelled = False

    def write(self, data):
        if len(data) > self.remaining:
            raise RuntimeError("El lector devolvió más datos de los declarados.")
        amount = self.target.write(data)
        self.remaining -= amount
        self.written += amount
        progress = self.written * 100 // max(1, self.total)
        if progress > self.percent:
            self.percent = progress
            try:
                self.log(f"Importación del disco · {progress} %")
            except Exception:
                self.cancelled = True
                raise
        return amount

    def extract(self, gm, entry, path):
        self.remaining = entry.size
        with path.open("xb") as self.target:
            try:
                gm.read_file(entry, self)
            except (Exception, SystemExit):
                if self.cancelled:
                    raise
                raise RuntimeError(
                    "No se pudo leer un archivo del disco. Comprueba la "
                    "integridad de la imagen o importa una copia ya extraída."
                ) from None
        if self.remaining:
            raise RuntimeError("La lectura de un archivo del disco quedó incompleta.")


def unpack(source: Path, dest: Path, log=print) -> None:
    """Importa la partición de juego mediante el lector local ya configurado."""
    source, dest = Path(source), Path(dest)
    if os.path.lexists(dest) and (
        dest.is_symlink()
        or getattr(dest.lstat(), "st_file_attributes", 0) & _REPARSE
        or not dest.is_dir()
        or any(dest.iterdir())
    ):
        raise RuntimeError("Elige una carpeta nueva o vacía para importar el disco.")
    parts = identify(source)
    before = parts.snapshot()
    with parts.open() as stream:
        if stream.read(4) == b"WUX0":
            _wux_layout(stream)
        elif not 0 < stream.seek(0, os.SEEK_END) <= _MAX_IMAGE:
            raise RuntimeError("El tamaño de la imagen WUD no es válido.")
    log("Abriendo la partición de juego…")
    joined = parts.open() if parts.joined else None
    try:
        from wudextract import open_disc

        if joined is not None:
            _, gm, _ = open_disc(str(parts.name), stream=joined)
        else:
            _, gm, _ = open_disc(str(source))
    except (Exception, SystemExit):  # noqa: BLE001 - never include private reader diagnostics
        if joined is not None:
            joined.close()
        raise RuntimeError(_UNAVAILABLE) from None
    try:
        dest.mkdir(parents=True, exist_ok=True)
        with TemporaryDirectory(dir=dest, prefix=".disc-") as tmp:
            staging = Path(tmp)
            pairs, total = _members(gm, staging)
            log(f"Importando la partición de juego · {total / 2**20:.1f} MiB")
            output = _Output(total, log)
            for entry, member in pairs:
                path = staging / member.name
                if member.directory:
                    path.mkdir(parents=True, exist_ok=True)
                else:
                    path.parent.mkdir(parents=True, exist_ok=True)
                    output.extract(gm, entry, path)
            if any(path != staging for path in dest.iterdir()):
                raise RuntimeError(
                    "La carpeta de destino cambió durante la importación."
                )
            if before != identify(source).snapshot():
                raise RuntimeError("La imagen cambió durante la importación.")
            for child in list(staging.iterdir()):
                child.rename(dest / child.name)
    finally:
        stream = getattr(getattr(gm, "wud", None), "f", None)
        if stream is not None:
            stream.close()
        if joined is not None:
            joined.close()
