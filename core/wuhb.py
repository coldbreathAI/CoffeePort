"""Read standard Wii U Homebrew Bundles as data, without launching any code.

Format references from devkitPro's wuhbtool:
https://github.com/devkitPro/wut-tools/blob/master/src/wuhbtool/services/RomFSStructs.h
https://github.com/devkitPro/wut-tools/blob/master/src/wuhbtool/services/RomFSService.cpp
https://github.com/devkitPro/wut-tools/blob/master/src/wuhbtool/main.cpp
"""

import struct
from pathlib import Path
from tempfile import TemporaryDirectory
from typing import NamedTuple

from core.locales import spanish

from .archives import _Member, _validate
from .rpx import inspect_rpx
from .volumes import identify

_HEADER = struct.Struct(">4sI9Q")
_DIR = struct.Struct(">6I")
_FILE = struct.Struct(">IIQQII")
_NONE = 0xFFFFFFFF
_MAX_ENTRIES = 100_000
_MAX_INDEX = 32 << 20
_MAX_PATHS = 16 << 20
_CHUNK = 1 << 20


class _Record(NamedTuple):
    parent: int
    sibling: int
    first: int  # first subdirectory, or relative file data offset
    second: int  # first file, or byte length
    link: int  # next record in the same hash bucket
    name: str


def _read(stream, size):
    data = stream.read(size)
    if len(data) != size:
        raise ValueError(spanish("diagnostics", "wuhb.incomplete"))
    return data


def _records(data, layout):
    records = {}
    offset = 0
    while offset < len(data):
        # wuhbtool reserves the root twice when computing the directory
        # table length. The unused final 24 bytes are zero, never a node.
        if (
            layout is _DIR
            and offset
            and len(data) - offset == _DIR.size
            and data[offset:] == bytes(_DIR.size)
        ):
            break
        if offset + layout.size > len(data) or len(records) >= _MAX_ENTRIES:
            raise ValueError(spanish("diagnostics", "wuhb.table"))
        *fields, length = layout.unpack_from(data, offset)
        start = offset + layout.size
        end = start + length
        is_root = layout is _DIR and offset == 0
        if (length == 0) != is_root or length > 1020 or end > len(data):
            raise ValueError(spanish("diagnostics", "wuhb.length"))
        name = data[start:end].decode("utf-8")
        if name in (".", "..") or any(c in name for c in ("/", "\\", "\0")):
            raise ValueError(spanish("diagnostics", "wuhb.name"))
        records[offset] = _Record(*fields, name)
        offset = (end + 3) & ~3
    return records


def _bucket(record, count):
    # Wii U path hashes fold ASCII case only. The parent is a byte offset.
    h = record.parent ^ 123456789
    for c in record.name.encode("utf-8").upper():
        h = ((h >> 5) | ((h & 31) << 27)) ^ c
    return h % count


def _check_buckets(data, records):
    count = len(data) // 4
    seen = set()
    for bucket, (offset,) in enumerate(struct.iter_unpack(">I", data)):
        while offset != _NONE:
            record = records.get(offset)
            if record is None or offset in seen or _bucket(record, count) != bucket:
                raise ValueError(spanish("diagnostics", "wuhb.index"))
            seen.add(offset)
            offset = record.link
    if len(seen) != len(records):
        raise ValueError(spanish("diagnostics", "wuhb.invalid_index"))


def _walk(dirs, files, capacity):
    root = dirs.get(0)
    if root is None or root.parent or root.sibling != _NONE or root.second != _NONE:
        raise ValueError(spanish("diagnostics", "wuhb.root"))
    visited_dirs, visited_files = {0}, set()
    stack = [(0, "", 0)]
    spans = []
    path_bytes = 0
    found = False
    while stack:
        parent, prefix, depth = stack.pop()
        folder = dirs[parent]
        for entries, offset, seen in (
            (dirs, folder.first, visited_dirs),
            (files, folder.second, visited_files),
        ):
            while offset != _NONE:
                entry = entries.get(offset)
                if offset in seen or entry is None or entry.parent != parent:
                    raise ValueError(spanish("diagnostics", "wuhb.directories"))
                seen.add(offset)
                name = prefix + entry.name
                path_bytes += len(name.encode("utf-8"))
                if depth >= 64 or path_bytes > _MAX_PATHS:
                    raise ValueError(spanish("diagnostics", "wuhb.file_limit"))
                if entries is dirs:
                    stack.append((offset, name + "/", depth + 1))
                    yield _Member(name, True, 0), 0
                else:
                    start, size = entry.first, entry.second
                    if start % 16 or start + size > capacity:
                        raise ValueError(spanish("diagnostics", "wuhb.data"))
                    if size:
                        spans.append((start, start + size))
                    if name == "code/root.rpx":
                        if not 52 <= size <= 512 << 20:
                            raise ValueError(spanish("diagnostics", "wuhb.size"))
                        found = True
                    yield _Member(name, False, size), start
                offset = entry.sibling
    if len(visited_dirs) != len(dirs) or len(visited_files) != len(files):
        raise ValueError(spanish("diagnostics", "wuhb.contents"))
    if not found:
        raise ValueError(spanish("diagnostics", "wuhb.missing_code"))
    previous = 0
    for start, end in sorted(spans):
        if start < previous:
            raise ValueError(spanish("diagnostics", "wuhb.overlapping_files"))
        previous = end


def _index(stream):
    size = stream.seek(0, 2)
    stream.seek(0)
    magic, hsize, *tables, partition = _HEADER.unpack(_read(stream, _HEADER.size))
    if magic != b"WUHB" or hsize != _HEADER.size or partition != 0x200:
        raise ValueError(spanish("diagnostics", "wuhb.header"))
    index = tables[0]
    if index < partition or index % 4 or size - index > _MAX_INDEX:
        raise ValueError(spanish("diagnostics", "wuhb.offset"))
    boundary = index
    for pos, length in zip(tables[::2], tables[1::2]):
        if pos != boundary or not length or length % 4 or pos + length > size:
            raise ValueError(spanish("diagnostics", "wuhb.bounds"))
        boundary += length
    if boundary != size:
        raise ValueError(spanish("diagnostics", "wuhb.file_size"))
    stream.seek(index)
    dh, dt, fh, ft = (_read(stream, length) for length in tables[1::2])
    dirs, files = _records(dt, _DIR), _records(ft, _FILE)
    _check_buckets(dh, dirs)
    _check_buckets(fh, files)
    return partition, list(_walk(dirs, files, index - partition))


def _extract(stream, staging, log):
    partition, entries = _index(stream)
    _validate((member for member, _ in entries), staging)
    log(spanish("diagnostics", "wuhb.extracting", len(entries)))
    written = 0
    report_at = 32 << 20
    for member, offset in entries:
        path = staging / member.name
        if member.directory:
            path.mkdir()
            continue
        stream.seek(partition + offset)
        remaining = member.size
        with path.open("xb") as target:
            while remaining:
                data = _read(stream, min(_CHUNK, remaining))
                target.write(data)
                remaining -= len(data)
                written += len(data)
                if written >= report_at:
                    log(spanish("diagnostics", "wuhb.extracted_mib", written // _CHUNK))
                    report_at += 32 << 20
    # Validate the executable as a Wii U PowerPC module before publishing.
    # The RomFS hashes check names only. They are not file checksums.
    inspect_rpx(staging / "code/root.rpx")


def unpack(source: Path, dest: Path, log=print):
    """Extract into an empty or new folder. Validate every table before writing."""
    dest = Path(dest)
    if (
        dest.is_symlink()
        or getattr(dest, "is_junction", lambda: False)()
        or (dest.exists() and (not dest.is_dir() or any(dest.iterdir())))
    ):
        raise ValueError(spanish("diagnostics", "wuhb.select_destination"))
    parts = identify(source)
    before = parts.snapshot()
    dest.mkdir(parents=True, exist_ok=True)
    with parts.open() as stream, TemporaryDirectory(dir=dest, prefix=".wuhb-") as tmp:
        staging = Path(tmp)
        _extract(stream, staging, log)
        if before != identify(source).snapshot():
            raise ValueError(spanish("diagnostics", "wuhb.changed"))
        for child in list(staging.iterdir()):
            child.rename(dest / child.name)


def title(root):
    """Read display names from [menu] without interpreting any INI expressions."""
    path = root / "meta/meta.ini"
    if not path.is_file() or path.stat().st_size > 65536:
        return "WUHB"
    fields = {}
    active = False
    for line in path.read_text("utf-8-sig", errors="replace").splitlines():
        line = line.strip()
        if line.startswith("["):
            active = line.casefold() == "[menu]"
        elif active:
            key, _, value = line.partition("=")
            key = key.strip().casefold()
            if key in ("longname", "shortname"):
                name = " ".join("".join(c for c in value if c.isprintable()).split())
                fields.setdefault(key, name[:256])
    return fields.get("longname") or fields.get("shortname") or "WUHB"
