"""A single read-only view over numbered parts, without a second 25 GB image.

RAR and spanned ZIP have their own volume tables. Only the decoder may
interpret those. Raw splits are read across boundaries by every format reader.
"""

import io
import os
import re
from bisect import bisect_right
from dataclasses import dataclass
from pathlib import Path

from core.locales import spanish

# These formats can be read from one logical byte stream. Native RAR volumes
# and spanned ZIPs instead need the original names and their decoder's index.
RAW_EXTENSIONS = (
    "wud",
    "wux",
    "wua",
    "wuhb",
    "zar",
    "zarchive",
    "iso",
    "bin",
    "img",
    "rom",
    "zip",
    "7z",
    "wup",
    "nus",
    "tar",
    "gz",
    "gzip",
    "tgz",
    "bz2",
    "bzip2",
    "tbz",
    "tbz2",
    "xz",
    "txz",
    "lzma",
    "tlz",
    "zst",
    "zstd",
    "tzst",
)
_RAW = "|".join(RAW_EXTENSIONS)
_PART = r"parte?[._ -]?"
_SUFFIX = re.compile(rf"(.+[.](?:{_RAW}))([._-](?:{_PART})?)(\d{{1,6}})", re.IGNORECASE)
# Keep the separator explicit: "Example Part 2.wua" can be a complete sequel.
_PREFIX = re.compile(rf"(.+)([._-]{_PART})(\d{{1,6}})([.](?:{_RAW}))", re.IGNORECASE)
_RAR = re.compile(r"(.+[.]part)(\d{1,6})([.]rar)", re.IGNORECASE)
_OLD = re.compile(r"(.+)[.](rar|r\d{2,4}|zip|z\d{2,4})", re.IGNORECASE)
_BARE = re.compile(r"(.+[.])(\d{3})", re.IGNORECASE)


@dataclass(frozen=True)
class Volumes:
    primary: Path
    name: Path
    parts: tuple[Path, ...]
    joined: bool = False
    spanned_zip: bool = False

    def open(self):
        if self.joined:
            return io.BufferedReader(_Parts(self.parts), buffer_size=256 * 1024)
        return self.primary.open("rb")

    def snapshot(self):
        return tuple(
            (st.st_size, st.st_mtime_ns) for st in (f.stat() for f in self.parts)
        )


class _Parts(io.RawIOBase):
    def __init__(self, parts):
        super().__init__()
        self.stream = None
        self.part = None
        self.parts = parts
        self.offset = 0
        self.start = [0]
        for part in self.parts:
            self.start.append(self.start[-1] + part.stat().st_size)

    def close(self):
        try:
            if self.stream is not None:
                self.stream.close()
        finally:
            super().close()

    def readable(self):
        return True

    def seekable(self):
        return True

    def tell(self):
        return self.offset

    def seek(self, offset, whence=os.SEEK_SET):
        if whence == os.SEEK_END:
            offset += self.start[-1]
        elif whence == os.SEEK_CUR:
            offset += self.offset
        elif whence != os.SEEK_SET:
            raise ValueError(spanish("diagnostics", "volumes.invalid_reference"))
        if offset < 0:
            raise OSError(spanish("diagnostics", "volumes.invalid_position"))
        self.offset = offset
        return offset

    def readinto(self, buf):
        if self.offset >= self.start[-1] or not buf:
            return 0
        index = bisect_right(self.start, self.offset) - 1
        if self.part != index:
            if self.stream is not None:
                self.stream.close()
            self.stream = self.parts[index].open("rb", buffering=0)
            self.part = index
        pos = self.offset - self.start[index]
        if self.stream.tell() != pos:
            self.stream.seek(pos)
        n = self.stream.readinto(memoryview(buf)[: self.start[index + 1] - self.offset])
        if not n:
            raise OSError(
                spanish("diagnostics", "volumes.short_read", self.parts[index].name)
            )
        self.offset += n
        return n


def _check(path):
    if (
        path.is_symlink()
        or getattr(path, "is_junction", lambda: False)()
        or not path.is_file()
    ):
        raise ValueError(spanish("diagnostics", "volumes.volume_error", path.name))


def _members(path, pattern, start, *, allow_zero=False):
    numbers = {}
    for f in path.parent.iterdir():
        m = pattern.fullmatch(f.name)
        if not m:
            continue
        _check(f)
        k = int(m[1])
        if k in numbers:
            raise ValueError(
                spanish("diagnostics", "volumes.numbering", numbers[k].name, f.name)
            )
        numbers[k] = f
    if not numbers:
        return ()
    if 0 in numbers and allow_zero:
        start = 0
    if start not in numbers:
        raise ValueError(spanish("diagnostics", "volumes.missing_part", path.name))
    result = []
    for expected, k in enumerate(sorted(numbers), start):
        if k != expected:
            raise ValueError(
                spanish("diagnostics", "volumes.missing_volume", expected, path.name)
            )
        if not numbers[k].stat().st_size:
            raise ValueError(
                spanish("diagnostics", "volumes.invalid_volume", numbers[k].name)
            )
        result.append(numbers[k])
    return tuple(result)


def _pattern(prefix, suffix):
    return re.compile(
        re.escape(prefix) + r"(\d{1,6})" + re.escape(suffix), re.IGNORECASE
    )


def identify(path):
    """Find every volume, even when the user selected a later one."""
    path = Path(path)
    _check(path)
    name = path.name
    if m := _RAR.fullmatch(name):
        parts = _members(path, _pattern(m[1], m[3]), 1)
        return Volumes(parts[0], parts[0], parts)
    if m := _OLD.fullmatch(name):
        is_zip = m[2][0].lower() == "z"
        ext = ".zip" if is_zip else ".rar"
        if (
            os.name == "nt"
            and m[2].casefold() in ("zip", "rar")
            and not any(
                os.path.lexists(
                    path.with_suffix("." + ext[1] + str(int(is_zip)).zfill(width))
                )
                for width in (2, 3, 4)
            )
        ):
            # A directory containing only single-file ZIPs does not need a
            # fresh enumeration for every archive in the library.
            return Volumes(path, path, (path,))
        pattern = re.compile(
            re.escape(m[1]) + r"[.]" + ext[1] + r"(\d{2,4})", re.IGNORECASE
        )
        tail = _members(path, pattern, 1 if is_zip else 0)
        if tail:
            heads = [
                f
                for f in path.parent.iterdir()
                if f.name.casefold() == (m[1] + ext).casefold()
            ]
            if len(heads) != 1:
                raise ValueError(
                    spanish("diagnostics", "volumes.required_part", m[1] + ext)
                )
            head = heads[0]
            _check(head)
            return Volumes(head, head, (head, *tail), spanned_zip=is_zip)
    if m := _SUFFIX.fullmatch(name):
        logical = m[1]
        pattern = _pattern(m[1] + m[2], "")
    elif m := _PREFIX.fullmatch(name):
        logical = m[1] + m[4]
        pattern = _pattern(m[1] + m[2], m[4])
    elif m := _BARE.fullmatch(name):
        logical = m[1][:-1]
        if logical in ("", ".", ".."):
            raise ValueError(spanish("diagnostics", "volumes.bad_volume", name))
        pattern = re.compile(re.escape(m[1]) + r"(\d{3})", re.IGNORECASE)
    else:
        return Volumes(path, path, (path,))
    parts = _members(path, pattern, 1, allow_zero=True)
    return Volumes(parts[0], parts[0].with_name(logical), parts, joined=True)


def part_candidate(name):
    """Match split names independently of a misleading last extension."""
    return any(p.fullmatch(name) for p in (_SUFFIX, _PREFIX, _BARE, _RAR, _OLD))
