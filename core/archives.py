"""Local archive import. Only Python writes files, even when 7-Zip decodes them."""

from __future__ import annotations

import bz2
import gzip
import lzma
import os
import re
import shutil
import stat
import subprocess
import tarfile
import tempfile
import unicodedata
import zipfile
import zlib
from contextlib import closing, contextmanager, nullcontext
from dataclasses import dataclass
from lzma import LZMAError
from pathlib import Path

from .volumes import identify

_RESERVED = re.compile(
    r"(?:CON|PRN|AUX|NUL|CONIN\$|CONOUT\$|(?:COM|LPT)[0-9¹²³])", re.IGNORECASE
)
_INVALID = re.compile(r'[\x00-\x1f<>:"|?*\x7f]')
_REPARSE = getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400)
_CHUNK = 1024 * 1024
WRAPPERS = ("TAR", "GZip", "BZip2", "XZ", "LZMA", "Zstandard")


def volumes(source):
    """Include every member of a split container in the conversion cache key."""
    return identify(source).parts


def find_sevenzip(sevenzip=None) -> Path | None:
    """Prefer an explicit executable, the private tools directory or an installed copy."""
    if sevenzip:
        path = Path(sevenzip).expanduser()
        if path.is_file():
            return path.resolve()
        found = shutil.which(str(path))
        return Path(found).resolve() if found else None
    tools = Path(__file__).resolve().parents[1] / "tools"
    folders = [tools / "7zip", tools / "7-Zip", tools]
    if os.name == "nt":
        folders.extend(
            Path(os.environ[key]) / "7-Zip"
            for key in ("ProgramW6432", "ProgramFiles", "ProgramFiles(x86)")
            if key in os.environ
        )
        if "LOCALAPPDATA" in os.environ:
            folders.append(Path(os.environ["LOCALAPPDATA"]) / "Programs" / "7-Zip")
    # Avoid Windows' implicit lookup in the working directory.
    folders.extend(
        Path(entry) for entry in os.get_exec_path() if Path(entry).is_absolute()
    )
    for folder in folders:
        for name in ("7z", "7zz", "7za"):
            path = folder / (name + ".exe" if os.name == "nt" else name)
            if path.is_file() and os.access(path, os.X_OK):
                return path.resolve()
    return None


@dataclass
class _Member:
    name: str
    directory: bool
    size: int
    crc: int | None = None
    info: zipfile.ZipInfo | tarfile.TarInfo | None = None


def _validate(entries, root: Path) -> list[_Member]:
    # Keep implicit parents as well, so "Game/file", "game/other" never merge.
    seen = {}
    members = []
    total = 0
    for item in entries:
        name = item.name.replace("\\", "/")
        if item.directory:
            name = name.removesuffix("/")
        parts = name.split("/")
        if (
            len(parts) > 256
            or len(name) > 32767
            or any(
                not part
                or len(part.encode("utf-16-le")) > 510
                or part.endswith((" ", "."))
                or _INVALID.search(part)
                or _RESERVED.fullmatch(part.split(".", 1)[0].rstrip(" "))
                for part in parts
            )
        ):
            raise RuntimeError(f"Ruta no válida dentro del archivo: {name!r}.")
        if item.size < 0 or (item.directory and item.size):
            raise RuntimeError(f"Tamaño no válido en {name!r}.")
        key = ""
        for i, part in enumerate(parts):
            key += "/" + unicodedata.normalize("NFC", part).casefold()
            last = i == len(parts) - 1
            directory = item.directory or not last
            if key in seen:
                previous, was_dir, explicit = seen[key]
                if previous != part or was_dir != directory or (last and explicit):
                    raise RuntimeError(f"Rutas duplicadas o incompatibles en {name!r}.")
                if not last:
                    continue
            seen[key] = (part, directory, last)
            if len(seen) > 500_000:
                raise RuntimeError("El archivo contiene más de 500 000 rutas.")
        item.name = name
        members.append(item)
        total += item.size
    if not any(not item.directory for item in members):
        raise RuntimeError("El archivo está vacío o solo contiene carpetas.")
    if total > shutil.disk_usage(root).free:
        raise RuntimeError(f"Falta espacio para extraer {total / 1024**3:.2f} GiB.")
    return members


def _archive_members(entries):
    """Allow Unix archives made from '.' while validating canonical names."""
    for entry in entries:
        name = entry.name.replace("\\", "/")
        # Only strip leading "./". Empty components and ".." still fail
        # validation, as do names that collide after normalization.
        if name.startswith("./"):
            name = re.sub(r"^(?:\./)+", "", name)
            if not name and entry.directory and not entry.size:
                continue
        if name == "." and entry.directory and not entry.size:
            continue
        entry.name = name
        yield entry


def _zip_members(archive: zipfile.ZipFile):
    for info in archive.infolist():
        if info.flag_bits & 1:
            raise RuntimeError("El ZIP está protegido. Extráelo antes de importarlo.")
        mode = stat.S_IFMT(info.external_attr >> 16)
        if mode not in (0, stat.S_IFREG, stat.S_IFDIR) or info.external_attr & _REPARSE:
            raise RuntimeError(
                f"El ZIP contiene un enlace o archivo especial: {info.orig_filename!r}."
            )
        directory = info.orig_filename.endswith(("/", "\\")) or bool(
            info.external_attr & 0x10
        )
        if mode and directory != (mode == stat.S_IFDIR):
            raise RuntimeError(
                f"Tipo de entrada ZIP incoherente: {info.orig_filename!r}."
            )
        yield _Member(info.orig_filename, directory, info.file_size, info=info)


def _tar_members(archive):
    for info in archive:
        if not (info.isfile() or info.isdir()) or info.issparse():
            raise RuntimeError(
                f"El TAR contiene un enlace o archivo especial: {info.name!r}."
            )
        yield _Member(info.name, info.isdir(), info.size, info=info)


@contextmanager
def _pipe(program: Path, source: Path, *args):
    # Use stdout only. The decoder never receives a destination or any output paths.
    cmd = [
        str(program),
        *args,
        "-bd",
        "-bb0",
        "-sccUTF-8",
        "-bsp0",
        "-bse2",
        "--",
        str(source),
    ]
    with subprocess.Popen(
        cmd,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
        cwd=program.parent,
        creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
    ) as proc:
        try:
            yield proc.stdout
        except BaseException:
            proc.kill()
            raise
        if proc.wait():
            raise RuntimeError(
                "7-Zip no pudo leer el archivo. Comprueba la integridad, "
                "la contraseña y que estén todas las partes juntas."
            )


def _seven_members(stream):
    fields = {}
    while True:
        raw = stream.readline(65537)
        if len(raw) > 65536:
            raise RuntimeError("La lista de 7-Zip contiene una línea demasiado larga.")
        line = raw.rstrip(b"\r\n").decode("utf-8")
        if line:
            key, sep, value = line.partition(" = ")
            if (
                not sep
                or key in fields
                or (not fields and key != "Path")
                or len(fields) >= 128
            ):
                raise RuntimeError("La lista de 7-Zip tiene datos ambiguos.")
            fields[key] = value
            continue
        if fields:
            name = fields["Path"]
            attrs = fields.get("Attributes", "").split()
            if fields.get("Encrypted") == "+":
                raise RuntimeError(
                    "El archivo está protegido. Extráelo antes de importarlo."
                )
            if (
                any(
                    fields.get(key)
                    for key in ("Symbolic Link", "Hard Link", "Copy Link")
                )
                or fields.get("Alternate Stream") == "+"
                or fields.get("Anti") == "+"
                or any(
                    "L" in attr or re.match(r"[lbpcs][rwxstST-]{9}", attr)
                    for attr in attrs
                )
            ):
                raise RuntimeError(
                    f"7-Zip detectó un enlace o archivo especial en {name!r}."
                )
            directory = fields.get("Folder") == "+" or any(
                "D" in a or a.startswith("d") for a in attrs
            )
            size = fields.get("Size", "")
            crc = fields.get("CRC", "")
            if not re.fullmatch(r"[0-9]{1,20}", size) or (
                crc and not re.fullmatch(r"[\dA-Fa-f]{8}", crc)
            ):
                raise RuntimeError(f"7-Zip devolvió datos incompletos para {name!r}.")
            yield _Member(name, directory, int(size), int(crc, 16) if crc else None)
            fields.clear()
        if not raw:
            break


def _seven_listing(program, source):
    with _pipe(program, source, "l", "-slt", "-ba") as listing:
        yield from _seven_members(listing)


def _write(root: Path, members, *, archive=None, stream=None, log=print):
    # 7-Zip streams all entries in archive order. Check boundaries and CRCs before
    # committing anything. A single pass matters for solid archives with many files.
    created = set()
    total = sum(item.size for item in members)
    written = 0
    percent = 0
    for item in members:
        path = root
        parts = item.name.split("/")
        for part in parts if item.directory else parts[:-1]:
            path /= part
            if path not in created:
                path.mkdir()
                created.add(path)
        if item.directory:
            continue
        if archive is None:
            reader = nullcontext(stream)
        elif isinstance(archive, tarfile.TarFile):
            reader = archive.extractfile(item.info)
        else:
            reader = archive.open(item.info)
        with reader as src, (path / parts[-1]).open("xb") as dst:
            remaining, crc = item.size, 0
            while remaining:
                chunk = src.read(min(_CHUNK, remaining))
                if not chunk:
                    raise RuntimeError(f"Faltan datos en {item.name!r}.")
                dst.write(chunk)
                remaining -= len(chunk)
                written += len(chunk)
                progress = written * 100 // max(total, 1)
                if total > 64 << 20 and progress > percent:
                    percent = progress
                    log(f"Extracción · {progress} %")
                if item.crc is not None:
                    crc = zlib.crc32(chunk, crc)
            if item.crc is not None and crc != item.crc:
                raise RuntimeError(f"Error de integridad en {item.name!r}.")
            if archive is not None and src.read(1):
                raise RuntimeError(f"Sobran datos en {item.name!r}.")
    if stream is not None and stream.read(1):
        raise RuntimeError(
            "La extracción de 7-Zip no coincide con su lista de archivos."
        )


@contextmanager
def _decoder_file(parts, dest, log):
    if not parts.joined or (
        parts.name.suffix.casefold() == ".7z"
        and all(
            p == parts.name.with_name(parts.name.name + f".{i:03d}")
            for i, p in enumerate(parts.parts, 1)
        )
    ):
        yield parts.primary
        return
    # 7-Zip cannot handle arbitrary part names. Materialize just these inputs,
    # never WUA/WUD/WUX, which have a native seekable multi-volume reader.
    with tempfile.TemporaryDirectory(dir=dest, prefix=".partes-") as tmp:
        joined = Path(tmp) / "source.bin"
        size = sum(p.stat().st_size for p in parts.parts)
        if size > shutil.disk_usage(dest).free:
            raise RuntimeError(
                "Falta espacio para recomponer los volúmenes del archivo."
            )
        with parts.open() as stream, joined.open("xb") as target:
            _copy_stream(stream, target, log)
        yield joined


def _copy_stream(stream, target, log):
    _copy_chunks(iter(lambda: stream.read(_CHUNK), b""), target, log)


def _lzma_chunks(raw):
    """Read one bounded, complete LZMA-alone stream with no trailing data."""
    decoder = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE, memlimit=320 << 20)
    while not decoder.eof:
        block = b""
        if decoder.needs_input:
            block = raw.read(_CHUNK)
            if not block:
                raise EOFError("El archivo LZMA está incompleto.")
        data = decoder.decompress(block, max_length=_CHUNK)
        if data:
            yield data
    if decoder.unused_data or raw.read(1):
        raise ValueError("Sobran datos al final del archivo LZMA.")


def _copy_chunks(chunks, target, log):
    total = report_at = 0
    for chunk in chunks:
        if total >= report_at:
            report_at = total + (64 << 20)
            if shutil.disk_usage(Path(target.name).parent).free < len(chunk):
                raise RuntimeError("Falta espacio para descomprimir el archivo.")
            if total:
                log(f"Extracción · {total // (1 << 20)} MiB")
        total += len(chunk)
        target.write(chunk)
    if not total:
        raise RuntimeError("El archivo comprimido está vacío.")


def _unpack_wrapper(kind, parts, root, log, sevenzip):
    from .catalog import sniff

    log(f"Extrayendo {parts.primary.name} con {kind}.")
    if kind == "TAR":
        with parts.open() as raw, tarfile.open(fileobj=raw, mode="r:") as archive:
            members = _validate(_archive_members(_tar_members(archive)), root)
            _write(root, members, archive=archive, log=log)
        return
    temp = root / "payload"
    with temp.open("xb") as target:
        if kind == "Zstandard":
            program = find_sevenzip(sevenzip)
            if not program:
                raise RuntimeError("No se encontró el lector Zstandard de 7-Zip.")
            with (
                _decoder_file(parts, root, log) as source,
                _pipe(program, source, "x", "-so", "-tzstd") as stream,
            ):
                _copy_stream(stream, target, log)
        elif kind == "LZMA":
            with parts.open() as raw:
                _copy_chunks(_lzma_chunks(raw), target, log)
        else:
            decoder = {
                "GZip": gzip.GzipFile,
                "BZip2": bz2.BZ2File,
                "XZ": lzma.LZMAFile,
            }[kind]
            with parts.open() as raw:
                obj = (
                    decoder(fileobj=raw, mode="rb")
                    if kind == "GZip"
                    else decoder(raw, "rb")
                )
                with obj as stream:
                    _copy_stream(stream, target, log)
    # Ignore any embedded Unix path. Determine the next reader by the bytes.
    inner = sniff(temp)
    base = parts.name.stem
    suffix = Path(base).suffix.lower()
    if inner == "RPX" and suffix == ".rpl":
        inner = "RPL"
    ext = {"GZip": ".gz", "XZ": ".xz", "BZip2": ".bz2", "Zstandard": ".zst"}.get(
        inner, "." + inner.lower()
    )
    if suffix != ext:
        base += ext
    if (
        not base
        or len(base.encode("utf-16-le")) > 510
        or _RESERVED.fullmatch(base.split(".", 1)[0].rstrip(" "))
    ):
        base = "payload" + ext
    temp.rename(root / base)


def _unpack_seven(parts, root, log, sevenzip, expected=None):
    program = find_sevenzip(sevenzip)
    if not program:
        raise RuntimeError("No se encontró el lector 7-Zip del programa.")
    with _decoder_file(parts, root, log) as file:
        with closing(_seven_listing(program, file)) as listing:
            members = _validate(_archive_members(listing), root)
        if expected is not None:
            # Deflate64 and other ZIP codecs not offered by this Python build.
            index = {m.name: m for m in expected}
            if len(members) != len(index):
                raise RuntimeError("Los índices ZIP y 7-Zip no coinciden.")
            for m in members:
                previous = index.get(m.name)
                if not previous or (previous.directory, previous.size) != (
                    m.directory,
                    m.size,
                ):
                    raise RuntimeError("Los índices ZIP y 7-Zip no coinciden.")
                m.crc = previous.info.CRC
        log(f"Extrayendo {parts.primary.name} con 7-Zip ({len(members)} entradas).")
        with _pipe(program, file, "x", "-so") as stream:
            _write(root, members, stream=stream, log=log)


def unpack(source: Path, dest: Path, log=print, sevenzip=None) -> None:
    """Unpack into an empty or new staging directory. Never run files from it."""
    source, dest = Path(source).absolute(), Path(dest).absolute()
    try:
        from .catalog import _sniff

        parts = identify(source)
        before = parts.snapshot()
        try:
            kind = _sniff(parts)
        except ValueError as exc:
            raise RuntimeError(f"Formato no reconocido. {exc}") from exc
        if kind not in (*WRAPPERS, "ZIP", "7z", "RAR"):
            raise RuntimeError("Formato de archivo comprimido no reconocido.")
        dest.mkdir(parents=True, exist_ok=True)
        if (
            dest.is_symlink()
            or getattr(dest.lstat(), "st_file_attributes", 0) & _REPARSE
            or any(dest.iterdir())
        ):
            raise RuntimeError(
                "La carpeta temporal debe estar vacía y no ser un enlace."
            )
        with tempfile.TemporaryDirectory(prefix=".import-", dir=dest) as tmp:
            root = Path(tmp)
            if kind in WRAPPERS:
                _unpack_wrapper(kind, parts, root, log, sevenzip)
            elif kind == "ZIP" and not parts.spanned_zip:
                with parts.open() as file, zipfile.ZipFile(file) as archive:
                    members = _validate(_archive_members(_zip_members(archive)), root)
                    codecs = (
                        zipfile.ZIP_STORED,
                        zipfile.ZIP_DEFLATED,
                        zipfile.ZIP_BZIP2,
                        zipfile.ZIP_LZMA,
                    )
                    if all(member.info.compress_type in codecs for member in members):
                        log(
                            f"Extrayendo {source.name} con ZIP ({len(members)} entradas)."
                        )
                        _write(root, members, archive=archive, log=log)
                    else:
                        _unpack_seven(parts, root, log, sevenzip, members)
            else:
                _unpack_seven(parts, root, log, sevenzip)
            if before != identify(source).snapshot():
                raise RuntimeError(
                    "El archivo de entrada cambió durante la extracción."
                )
            for path in root.iterdir():
                path.rename(dest / path.name)
    except InterruptedError:
        raise
    except (
        OSError,
        EOFError,
        ValueError,
        zipfile.BadZipFile,
        zlib.error,
        LZMAError,
        tarfile.TarError,
        NotImplementedError,
    ) as exc:
        raise RuntimeError(
            f"No se pudo extraer {source.name}. Comprueba el formato, los permisos "
            f"y el espacio disponible. Detalle: {exc}"
        ) from exc
