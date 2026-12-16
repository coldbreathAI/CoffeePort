"""Validate the bundled engine catalog and file boundaries."""

import hashlib
import json
import re
import stat
from pathlib import Path

from .catalog import linked

_MANIFEST = "runtime.json"
_MAX_MANIFEST = 4 << 20
_MAX_TOTAL = 256 << 20
_MAX_FILES = 1024
_INVALID = "El motor integrado está incompleto o dañado."
_UNKNOWN = "El motor integrado no corresponde a esta versión de CoffeePort."
_RESERVED = re.compile(r"(?:con|nul|prn|aux|com[0-9]|lpt[0-9])\.", re.IGNORECASE)


def _plain(path):
    if any(linked(p) for p in (path, *path.absolute().parents)):
        raise ValueError("La ruta del motor no admite enlaces.")


def _size(path):
    info = path.lstat()
    if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
        raise ValueError(_INVALID)
    return info.st_size


def _manifest(raw, allowed=None):
    identity = hashlib.sha256(raw).hexdigest()
    if allowed is not None and identity not in allowed:
        raise ValueError(_UNKNOWN)
    try:
        spec = json.loads(raw.decode("utf-8"))
    except (ValueError, RecursionError) as exc:
        raise ValueError(_INVALID) from exc
    files = spec.get("files") if isinstance(spec, dict) else None
    if (
        not isinstance(files, dict)
        or not 0 < len(files) <= _MAX_FILES
        or spec.get("format") != 1
        or not isinstance(spec.get("hooks"), list)
        or not all(isinstance(s, str) for s in spec["hooks"])
        or len({name.casefold() for name in files}) != len(files)
    ):
        raise ValueError(_INVALID)
    for name, sha in files.items():
        if (
            not re.fullmatch(r"[a-zA-Z0-9_-][a-zA-Z0-9._-]{0,119}\.(?:a|o|h|txt)", name)
            or _RESERVED.match(name)
            or not isinstance(sha, str)
            or not re.fullmatch("[a-f0-9]{64}", sha)
        ):
            raise ValueError(_INVALID)
    return identity, spec


def _read(folder):
    _plain(folder)
    path = folder / _MANIFEST
    if _size(path) > _MAX_MANIFEST:
        raise ValueError(_INVALID)
    return path.read_bytes()


def validate(folder: Path, allowed: set[str]) -> dict:
    """Cheap discovery check. Call ports.verify_kit again before linking."""
    identity, spec = _manifest(_read(folder), allowed)
    if folder.name != identity:
        raise ValueError(_INVALID)
    if {p.name for p in folder.iterdir()} != {*spec["files"], _MANIFEST}:
        raise ValueError(_INVALID)
    if sum(_size(folder / name) for name in spec["files"]) > _MAX_TOTAL:
        raise ValueError(_INVALID)
    return spec
