"""Reversible removal of individual CoffeePort project revisions."""

import os
import re
import secrets
import stat
import threading
from contextlib import contextmanager
from datetime import datetime
from pathlib import Path

from .build import read

PROJECT = re.compile(
    r"(?P<title>[A-F0-9]{16}|Modulo)-v(?P<version>x|[0-9]+)-[a-f0-9]{12}"
    r"(?:-port0[234](?:-r[a-f0-9]{12})?)?"
)
REMOVED = "Deleted projects"
_PREFIX = re.compile(r"([0-9]{8}-[0-9]{6})-[a-f0-9]{12}--(.+)")
_ROOT_FILES = {
    "manifest.json",
    "Informe.html",
    "Report.html",
    "Resumen.html",
    "Archivos.sha256",
    "Diagnostico-port.json",
    "traductor.log",
    "compilador.log",
}
_CODE_FILES = {
    "translation.json",
    "generation.log",
    "imports.json",
    "report.txt",
    "decomp_hooks.txt",
    "randomizer.json",
    "arm64.json",
    "libgamecode.a",
    "validation.json",
    "funcs.h",
    "guest_addr.h",
    "inline_leaves.h",
    "ppc.h",
    "ppc_nan.h",
    "recomp_table.h",
    "table.c",
    "imports.c",
}
_local = threading.local()


class Busy(RuntimeError):
    """Another process holds the workspace, or an incomplete stage is present."""


class Unsafe(ValueError):
    """The selected folder is no longer an identifiable, isolated project."""


class Conflict(FileExistsError):
    """A project with this path exists. Never replace it to restore an older one."""


class IndexFailure(RuntimeError):
    """The directory move succeeded, but the optional library index is stale."""


def _plain(path, *, directory=False):
    """Fail closed on symbolic links, junctions and other reparse points."""
    info = path.lstat()
    test = stat.S_ISDIR if directory else stat.S_ISREG
    if not test(info.st_mode) or (
        getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT
    ):
        raise Unsafe
    return info


def _workspace(output):
    root = Path(output)
    if not root.is_absolute() or ".." in root.parts:
        raise Unsafe
    for part in (*reversed(root.parents), root):
        _plain(part, directory=True)
    return root


@contextmanager
def _exclusive(root):
    # The OS releases this lock even when a compiler or app crashes. No PID,
    # account or path is stored in the workspace.
    marker = root / ".coffeeport-projects.lock"
    if os.path.lexists(marker):
        _plain(marker)
    with marker.open("a+b") as lock:
        lock.seek(0)
        try:
            if os.name == "nt":
                import msvcrt

                msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl

                fcntl.flock(lock.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError as exc:
            raise Busy("Another CoffeePort task is using this workspace.") from exc
        yield


@contextmanager
def building(output):
    """Keep the worker's export step and nested pipeline calls in the same lease."""
    root = Path(output).resolve()
    if getattr(_local, "building", None) == root:
        yield
        return
    with _exclusive(root):
        previous = getattr(_local, "building", None)
        _local.building = root
        try:
            yield
        finally:
            _local.building = previous


def active_manifests(output):
    """Check each directory before listing it, including during index refresh."""
    folder = output / "Proyectos"
    try:
        _plain(folder, directory=True)
        children = list(folder.iterdir())
    except (OSError, Unsafe):
        return
    for project in children:
        if not PROJECT.fullmatch(project.name):
            continue
        try:
            _plain(project, directory=True)
            file = project / "manifest.json"
            info = _plain(file)
        except (OSError, Unsafe):
            continue
        yield info.st_mtime_ns, file


def _inspect(path, name, original):
    match = PROJECT.fullmatch(name)
    if not match:
        raise Unsafe
    _plain(path, directory=True)
    manifest = path / "manifest.json"
    if _plain(manifest).st_size > 64 << 20:
        raise Unsafe
    data = read(manifest)
    if not isinstance(data, dict):
        raise Unsafe
    version = data.get("version")
    source = data.get("data_path")
    modules = data.get("modules")
    if (
        data.get("title_id") != ("" if match["title"] == "Modulo" else match["title"])
        or (version is not None and type(version) is not int)
        or ("x" if version is None else str(version)) != match["version"]
        or not isinstance(data.get("title"), str)
        or not data["title"].strip()
        or not isinstance(data.get("kind"), str)
        or type(data.get("bytes")) is not int
        or not isinstance(modules, list)
        or not all(
            isinstance(m, dict) and isinstance(m.get("sha256"), str) for m in modules
        )
        or not isinstance(source, str)
        or not source
        or "\0" in source
        or data.get("source_policy") not in ("external", "converted")
    ):
        raise Unsafe
    # Never open, scan or move the source named in a manifest.
    source = Path(os.path.abspath(original / source))
    if source.is_relative_to(original) or original.is_relative_to(source):
        raise Unsafe
    return data


def _check_tree(project):
    """Recognize only generated files. Do not follow links or move unknown trees."""
    for child in project.iterdir():
        name = child.name
        if name.startswith((".arm64-", ".ppc-", ".port-")):
            raise Busy
        if name in _ROOT_FILES:
            _plain(child)
            continue
        if name == "Codigo":
            _plain(child, directory=True)
            for entry in child.iterdir():
                _plain(entry)
                if entry.name not in _CODE_FILES and not re.fullmatch(
                    r"code_[0-9]+\.c", entry.name
                ):
                    raise Unsafe
            continue
        if not re.fullmatch(r"Switch2(?:-anterior-[0-9]+)?", name):
            raise Unsafe
        _plain(child, directory=True)
        for entry in child.iterdir():
            if entry.name == "Simbolos":
                _plain(entry, directory=True)
                for symbol in entry.iterdir():
                    _plain(symbol)
                    if symbol.name not in {"CoffeePort.elf", "CoffeePort.map"}:
                        raise Unsafe
            elif entry.name == "compilacion.json" or re.fullmatch(
                r".+-Switch2-.+-(?:completo-privado|actualizacion)\.zip", entry.name
            ):
                # Exports may be hard links. A directory rename preserves them.
                _plain(entry)
            else:
                raise Unsafe


def _removed(path):
    match = _PREFIX.fullmatch(path.name)
    if not match or not PROJECT.fullmatch(match[2]):
        raise Unsafe
    return datetime.strptime(match[1], "%Y%m%d-%H%M%S"), match[2]


def deleted(output):
    try:
        root = _workspace(output)
        folder = root / REMOVED
        _plain(folder, directory=True)
        items = sorted(folder.iterdir(), reverse=True)
    except (OSError, Unsafe):
        return
    for path in items:
        try:
            when, name = _removed(path)
            yield path, _inspect(path, name, root / "Proyectos" / name), when, name
        except (OSError, ValueError, RecursionError):
            continue


def checked_folder(output, project, expected):
    root = _workspace(output)
    if project.parent != root / REMOVED:
        raise Unsafe
    _, name = _removed(project)
    _plain(project.parent, directory=True)
    if _inspect(project, name, root / "Proyectos" / name) != expected:
        raise Unsafe
    return project


def _move(root, source, destination, name, expected):
    from . import library

    if os.path.lexists(destination):
        raise Conflict
    for index in ("Biblioteca.json", "Biblioteca.html"):
        if os.path.lexists(root / index):
            _plain(root / index)
    original = root / "Proyectos" / name
    before = _plain(source, directory=True)
    _check_tree(source)
    if _inspect(source, name, original) != expected:
        raise Unsafe
    # Repeat the boundary checks after validation and before the single rename.
    _plain(source.parent, directory=True)
    _plain(destination.parent, directory=True)
    if not os.path.samestat(before, _plain(source, directory=True)):
        raise Unsafe
    if os.path.lexists(destination):
        raise Conflict
    source.rename(destination)
    try:
        library.update(root)
    except (OSError, RuntimeError, TypeError, ValueError, KeyError) as exc:
        # Never try to overwrite a newly created project to undo an index error.
        raise IndexFailure from exc
    return destination


def remove(output, project, expected):
    root = _workspace(output)
    active = root / "Proyectos"
    if project.parent != active or not PROJECT.fullmatch(project.name):
        raise Unsafe
    with _exclusive(root):
        _plain(active, directory=True)
        folder = root / REMOVED
        folder.mkdir(exist_ok=True)
        _plain(folder, directory=True)
        stamp = datetime.now().strftime("%Y%m%d-%H%M%S")
        dest = folder / f"{stamp}-{secrets.token_hex(6)}--{project.name}"
        return _move(root, project, dest, project.name, expected)


def restore(output, project, expected):
    root = _workspace(output)
    if project.parent != root / REMOVED:
        raise Unsafe
    _, name = _removed(project)
    with _exclusive(root):
        _plain(project.parent, directory=True)
        active = root / "Proyectos"
        active.mkdir(exist_ok=True)
        _plain(active, directory=True)
        return _move(root, project, active / name, name, expected)
