"""Expose finished builds in a folder the user chooses, independent of the cache."""

import os
import re
import shutil
import tempfile
from itertools import count
from pathlib import Path

from . import report, sd_layout
from .build import read
from .catalog import linked
from .presentation import ZipMeter


def writable(path):
    path = Path(path)
    if not path.is_absolute():
        raise ValueError("Choose an absolute path.")
    path = path.resolve()
    path.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryFile(dir=path):
        pass
    return path


def zip_digest(file, stop, log, stage, expected=None):
    progress = ZipMeter(log, stage, file.stat().st_size)
    with file.open("rb") as f:
        checksum = progress.digest(f, stop)
    if expected is None or checksum == expected:
        progress.finish()
    return checksum


def _stage(src, dest, expected, stop, log, typ):
    """Build a verified, private candidate on the destination volume."""
    if stop():
        raise InterruptedError()
    # Avoid duplicating a game's worth of data on NTFS. Other volumes may
    # not support hard links, so check the space before copying there.
    try:
        os.link(src, dest)
    except FileExistsError:
        raise
    except OSError:
        size = src.stat().st_size
        if shutil.disk_usage(dest.parent).free < size:
            raise OSError(28, "Insufficient disk space")
        progress = ZipMeter(log, "copy_" + typ, size)
        with src.open("rb") as inp, dest.open("xb") as out:
            while data := inp.read(4 << 20):
                if stop():
                    raise InterruptedError()
                out.write(data)
                progress.advance(len(data))
        progress.finish()
    if zip_digest(dest, stop, log, "export_" + typ, expected) != expected:
        raise ValueError("Package checksum mismatch.")


def _choose(folder, stem, src, expected, stop, log, typ):
    """Reuse an identical export. Never overwrite another revision or a link."""
    for i in count():
        if stop():
            raise InterruptedError()
        suffix = "" if i == 0 else " - " + expected[:10]
        if i > 1:
            suffix += f" ({i})"
        file = folder / f"{stem}{suffix}.zip"
        if linked(file):
            continue
        if not file.exists():
            return file, False
        if file.is_file() and file.stat().st_size == src.stat().st_size:
            if zip_digest(file, stop, log, "export_" + typ, expected) == expected:
                return file, True
            if file.samefile(src):
                raise ValueError("Package checksum mismatch.")


def _commit(pending):
    # Only enter this short, non-cancellable phase once *all* archives
    # passed validation. A race with another exporter must not replace it.
    created = []
    try:
        for temp, file in pending:
            original = temp.stat()
            if os.name == "nt":
                temp.rename(file)  # On Windows rename refuses an existing path.
            else:
                os.link(temp, file)
            created.append((file, original))
    except OSError:
        for file, original in created:
            if (
                not linked(file)
                and file.is_file()
                and os.path.samestat(file.stat(), original)
            ):
                file.unlink()
        raise


def _export_folder(destination, name, project, data_path):
    root = Path(destination)
    if not root.is_absolute():
        raise ValueError("Choose an absolute path.")
    root = root.resolve()
    protected = {project.resolve()}
    if isinstance(data_path, str) and data_path:
        protected.add((project / data_path).resolve())
    if any(root.is_relative_to(path) for path in protected):
        raise ValueError("Choose an output folder outside the game and project.")
    # A user may import "Title" and select that folder's parent as
    # their destination. Do not mix packages with the original Wii U files.
    for candidate in (root / name, root / (name + " - Ports")):
        if linked(candidate):
            raise ValueError("Unexpected link.")
        if candidate in protected or any(
            (candidate / part).is_dir() for part in ("code", "content", "meta")
        ):
            continue
        folder = writable(candidate)
        if folder.parent != root:
            raise ValueError("Invalid folder.")
        return folder
    raise ValueError("Choose an output folder outside the game and project.")


def publish(result, destination, stop=lambda: False, *, log=None):
    if result.get("kind") != "game":
        return None
    d, p = result["data"], result["path"].parent
    info = report.port_summary(d, p)
    if info.get("status") != "ready":
        return None
    if stop():
        raise InterruptedError()
    metadata = p / "Switch2/compilacion.json"
    if linked(metadata.parent) or linked(metadata):
        raise ValueError("Invalid package receipt.")
    receipt = read(metadata)
    if not isinstance(receipt, dict) or not receipt:
        raise ValueError("Invalid package receipt.")
    tid = str(d.get("title_id", ""))
    if not re.fullmatch(r"[A-Fa-f0-9]{16}", tid):
        raise ValueError("Invalid title ID.")
    # Dedicated ports have their own canonical title. Prefer the verified
    # package layout and still support projects created before it was recorded.
    prefix = info.get("sd_prefix")
    title = prefix.split("/")[-2] if prefix else sd_layout.game_name(d)
    version = re.sub(r"[^a-zA-Z0-9_.-]", "_", str(d["port"].get("version") or "1"))[:15]
    folder = _export_folder(destination, title, p, d.get("data_path"))
    items = []
    pending = []
    with tempfile.TemporaryDirectory(dir=folder, prefix=".coffeeport-") as stage:
        for key, typ, label in (
            ("zip", "full", "Full"),
            ("update_zip", "update", "Update"),
        ):
            if not info.get(key):
                continue
            src = p / info[key]
            if (
                src.resolve().parent != metadata.parent.resolve()
                or linked(src)
                or receipt.get(typ, src.name) != src.name
            ):
                raise ValueError("Invalid archive.")
            sha = receipt.get(typ + "_sha256")
            if not isinstance(sha, str) or not re.fullmatch(r"[0-9a-f]{64}", sha):
                raise ValueError("Missing package checksum.")
            file, exists = _choose(
                folder, f"{title} - {label} - {version}", src, sha, stop, log, typ
            )
            if not exists:
                temp = Path(stage) / (typ + ".part")
                _stage(src, temp, sha, stop, log, typ)
                pending.append((temp, file))
            items.append(file)
        if stop():
            raise InterruptedError()
        _commit(pending)
    return items
