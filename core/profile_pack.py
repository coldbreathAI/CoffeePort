"""Offline profile packages. The trusted ID is the digest of the exact manifest.

The manifest pins all payload hashes. No file names or linker options from an
unrecognized manifest are used, and extraction never merges with a prior kit.
"""

import hashlib
import shutil
import stat
import tempfile
import zipfile
import zlib
from pathlib import Path

from .catalog import linked
from .engine_verify import (
    _MANIFEST,
    _MAX_FILES,
    _MAX_MANIFEST,
    _MAX_TOTAL,
    _manifest,
    _plain,
    _read,
    _size,
    validate,
)

_INVALID = "El archivo del motor está incompleto o dañado."


def _verify(folder, spec):
    from .ports import verify_kit

    try:
        verify_kit(folder, spec)
    except ValueError as exc:
        raise ValueError(_INVALID) from exc


def create(kit: Path, destination: Path) -> str:
    """Package only declared files in a stable order with fixed ZIP metadata."""
    raw = _read(kit)
    identity, spec = _manifest(raw)
    if sum(_size(kit / name) for name in spec["files"]) > _MAX_TOTAL:
        raise ValueError(_INVALID)
    _verify(kit, spec)
    _plain(destination)
    if destination.exists():
        raise FileExistsError(destination)
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=destination.parent) as tmp:
        packed = Path(tmp) / "pack"
        with zipfile.ZipFile(packed, "x") as archive:
            for name in [_MANIFEST, *sorted(spec["files"])]:
                info = zipfile.ZipInfo(name)
                info.create_system = 3
                info.external_attr = (stat.S_IFREG | 0o644) << 16
                info.compress_type = zipfile.ZIP_DEFLATED
                data = raw if name == _MANIFEST else (kit / name).read_bytes()
                if (
                    name != _MANIFEST
                    and hashlib.sha256(data).hexdigest() != spec["files"][name]
                ):
                    raise ValueError(_INVALID)
                archive.writestr(info, data)
        packed.rename(destination)
    return identity


def _inspect(archive, allowed):
    infos = archive.infolist()
    if not 2 <= len(infos) <= _MAX_FILES + 1:
        raise ValueError(_INVALID)
    for entry in infos:
        if (
            entry.filename != entry.orig_filename
            or entry.external_attr
            & (stat.FILE_ATTRIBUTE_DIRECTORY | stat.FILE_ATTRIBUTE_REPARSE_POINT)
            or stat.S_IFMT(entry.external_attr >> 16) not in (0, stat.S_IFREG)
            or entry.flag_bits & 1
            or entry.compress_type not in (zipfile.ZIP_DEFLATED, zipfile.ZIP_STORED)
        ):
            raise ValueError(_INVALID)
    if (
        _MANIFEST not in archive.namelist()
        or archive.getinfo(_MANIFEST).file_size > _MAX_MANIFEST
    ):
        raise ValueError(_INVALID)
    raw = archive.read(_MANIFEST)
    identity, spec = _manifest(raw, allowed)
    if (
        len(infos) != len(spec["files"]) + 1
        or set(archive.namelist()) != {*spec["files"], _MANIFEST}
        or sum(entry.file_size for entry in infos) > _MAX_TOTAL + len(raw)
    ):
        raise ValueError(_INVALID)
    return raw, identity, spec


def install(source: Path, root: Path, allowed: set[str]) -> dict:
    """Install a pinned profile in one rename. A valid existing copy is reused."""
    _plain(source)
    _plain(root)
    if _size(source) > _MAX_TOTAL + _MAX_MANIFEST + (2 << 20):
        raise ValueError(_INVALID)
    try:
        with zipfile.ZipFile(source) as archive:
            raw, identity, spec = _inspect(archive, allowed)
            target = root / identity
            root.mkdir(parents=True, exist_ok=True)
            with tempfile.TemporaryDirectory(dir=root, prefix=".import-") as tmp:
                stage = Path(tmp) / identity
                stage.mkdir()
                (stage / _MANIFEST).write_bytes(raw)
                for name in spec["files"]:
                    with archive.open(name) as src, (stage / name).open("xb") as dst:
                        shutil.copyfileobj(src, dst, 1 << 20)
                _verify(stage, spec)
                if target.exists() or linked(target):
                    _verify(target, validate(target, allowed))
                else:
                    stage.rename(target)
    except (
        zipfile.BadZipFile,
        NotImplementedError,
        EOFError,
        zlib.error,
        UnicodeError,
    ) as exc:
        raise ValueError(_INVALID) from exc
    return spec
