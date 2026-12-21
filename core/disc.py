"""Reconstruct WUX0 sectors and import Wii U discs locally."""

import os
import shutil
import struct
import sys
from array import array
from pathlib import Path
from tempfile import TemporaryDirectory

from core.locales import spanish

from .archives import _REPARSE, _Member, _validate
from .volumes import identify

_HEADER = struct.Struct("<4sII4xQ8x")
_MAX_IMAGE = 32 << 30
_MAX_MAP = 4 << 20
_BLOCK = 4 << 20
_UNAVAILABLE = spanish("diagnostics", "disc.reader_missing")


def _read(stream, size):
    data = stream.read(size)
    if len(data) != size:
        raise RuntimeError(spanish("diagnostics", "disc.invalid_image"))
    return data


def _wux_layout(stream):
    stream.seek(0)
    magic, tag, sector, size = _HEADER.unpack(_read(stream, _HEADER.size))
    if (magic, tag) != (b"WUX0", 0x1099D02E):
        raise RuntimeError(spanish("diagnostics", "disc.unsupported_wux"))
    if not 32 <= sector <= 1 << 20 or sector & (sector - 1):
        raise RuntimeError(spanish("diagnostics", "disc.invalid_wux_sector_size"))
    count = (size + sector - 1) // sector
    if not 0 < size <= _MAX_IMAGE or count > _MAX_MAP:
        raise RuntimeError(spanish("diagnostics", "disc.sector_size"))
    base = ((_HEADER.size + 4 * count + sector - 1) // sector) * sector
    payload = stream.seek(0, os.SEEK_END) - base
    stream.seek(_HEADER.size)
    if not 0 < payload <= count * sector:
        raise RuntimeError(spanish("diagnostics", "disc.block_size"))
    index = array("I")
    index.frombytes(_read(stream, 4 * count))
    if sys.byteorder != "little":
        index.byteswap()
    full, tail = divmod(payload, sector)
    # An unpadded final sector can supply data only at the end of the logical disc.
    if tail and (tail != size % sector or index[-1] != full or index.count(full) != 1):
        raise RuntimeError(spanish("diagnostics", "disc.last_block"))
    if max(index) >= full + bool(tail):
        raise RuntimeError(spanish("diagnostics", "disc.sector_map"))
    return size, sector, base, index


def image_stem(source):
    return identify(source).name.stem


def expand_wux(source: Path, dest: Path, log=print) -> None:
    """Write a new WUD file without interpreting the sector contents."""
    source, dest = Path(source), Path(dest)
    if os.path.lexists(dest):
        raise RuntimeError(spanish("diagnostics", "disc.destination_exists"))
    parts = identify(source)
    with parts.open() as stream:
        before = parts.snapshot()
        size, sector, base, index = _wux_layout(stream)
        dest.parent.mkdir(parents=True, exist_ok=True)
        if shutil.disk_usage(dest.parent).free < size:
            raise RuntimeError(
                spanish("diagnostics", "disc.space", f"{size / 2**30:.2f}")
            )
        log(spanish("diagnostics", "disc.rebuilding", f"{size / 2**30:.2f}"))
        with TemporaryDirectory(dir=dest.parent, prefix=".wux-") as tmp:
            staging = Path(tmp) / "disc.wud"
            i = written = percent = 0
            with staging.open("xb") as target:
                while i < len(index):
                    physical = index[i]
                    repeat = i + 1 < len(index) and index[i + 1] == physical
                    # Group identical sectors and sequential reads.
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
                        log(spanish("diagnostics", "disc.rebuilt", progress))
                        percent = progress
            if before != identify(source).snapshot() or staging.stat().st_size != size:
                raise RuntimeError(spanish("diagnostics", "disc.image_error"))
            # On Windows, rename fails if the destination appeared during the operation.
            if os.name == "nt":
                staging.rename(dest)
            else:
                os.link(staging, dest)


def _members(gm, staging):
    entries, members = [], []
    total = 0
    for i, entry in enumerate(gm.entries):
        if i >= 500_000:
            raise RuntimeError(spanish("diagnostics", "disc.too_many_entries"))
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
            raise RuntimeError(spanish("diagnostics", "disc.invalid_windows_path"))
        folder, _, rest = path.partition("/")
        if folder.casefold() not in ("code", "content", "meta"):
            continue
        if not rest and not entry.is_dir:
            raise RuntimeError(spanish("diagnostics", "disc.disc_contents"))
        # For FST directories, size marks the end of the subtree rather than an on-disk byte count.
        size = 0 if entry.is_dir else entry.size
        total += size
        if size < 0 or total > _MAX_IMAGE:
            raise RuntimeError(spanish("diagnostics", "disc.declared_size"))
        entries.append(entry)
        members.append(_Member(path, entry.is_dir, size))
    return zip(entries, _validate(members, staging)), total


class _Output:
    """Bound each read by the FST size and allow the user to cancel."""

    def __init__(self, total, log):
        self.total = total
        self.log = log
        self.written = self.percent = 0
        self.cancelled = False

    def write(self, data):
        if len(data) > self.remaining:
            raise RuntimeError(spanish("diagnostics", "disc.reader_failed"))
        amount = self.target.write(data)
        self.remaining -= amount
        self.written += amount
        progress = self.written * 100 // max(1, self.total)
        if progress > self.percent:
            self.percent = progress
            try:
                self.log(spanish("diagnostics", "disc.import_percent", progress))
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
                raise RuntimeError(spanish("diagnostics", "disc.open_failed")) from None
        if self.remaining:
            raise RuntimeError(spanish("diagnostics", "disc.read_failed"))


def unpack(source: Path, dest: Path, log=print) -> None:
    """Import the game partition using the configured local reader."""
    source, dest = Path(source), Path(dest)
    if os.path.lexists(dest) and (
        dest.is_symlink()
        or getattr(dest.lstat(), "st_file_attributes", 0) & _REPARSE
        or not dest.is_dir()
        or any(dest.iterdir())
    ):
        raise RuntimeError(spanish("diagnostics", "disc.select_destination"))
    parts = identify(source)
    before = parts.snapshot()
    with parts.open() as stream:
        if stream.read(4) == b"WUX0":
            _wux_layout(stream)
        elif not 0 < stream.seek(0, os.SEEK_END) <= _MAX_IMAGE:
            raise RuntimeError(spanish("diagnostics", "disc.image_size"))
    log(spanish("diagnostics", "disc.opening"))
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
            log(spanish("diagnostics", "disc.importing", f"{total / 2**20:.1f}"))
            output = _Output(total, log)
            for entry, member in pairs:
                path = staging / member.name
                if member.directory:
                    path.mkdir(parents=True, exist_ok=True)
                else:
                    path.parent.mkdir(parents=True, exist_ok=True)
                    output.extract(gm, entry, path)
            if any(path != staging for path in dest.iterdir()):
                raise RuntimeError(spanish("diagnostics", "disc.output_folder"))
            if before != identify(source).snapshot():
                raise RuntimeError(spanish("diagnostics", "disc.image_changed"))
            for child in list(staging.iterdir()):
                child.rename(dest / child.name)
    finally:
        stream = getattr(getattr(gm, "wud", None), "f", None)
        if stream is not None:
            stream.close()
        if joined is not None:
            joined.close()
