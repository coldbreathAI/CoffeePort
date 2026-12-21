# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Import ZArchive v1 (.wua) files locally, keeping each title separate.

Adapted from OunceWakerHD a11127f, tools/wuaextract.py and tools/wudextract/
zarchive.cpp. Format by Exzap, https://github.com/Exzap/ZArchive.
"""

import hashlib
import itertools
import re
import shutil
import struct
from pathlib import Path
from tempfile import TemporaryDirectory

from core.locales import spanish

from .volumes import identify

try:
    import zstandard as _zstd
except ImportError:
    _zstd = None
    try:
        from compression import zstd as _stdlib_zstd  # Python 3.14+
    except ImportError:
        _stdlib_zstd = None

_BLOCK = 65536
_FOOTER = 144
_RECORD = struct.Struct(">Q16H")
_NODE = struct.Struct(">4I")
_DEVICE = re.compile(
    r"(?:CON|PRN|AUX|NUL|CONIN\$|CONOUT\$|(?:COM|LPT)[0-9¹²³])", re.IGNORECASE
)


def _name(names, pos):
    if pos >= len(names):
        raise RuntimeError(spanish("diagnostics", "wua.path"))
    size = names[pos] & 127
    if names[pos] & 128:
        pos += 1
        if pos >= len(names):
            raise RuntimeError(spanish("diagnostics", "wua.name"))
        size |= names[pos] << 7
    pos += 1
    if not size or pos + size > len(names):
        raise RuntimeError(spanish("diagnostics", "wua.entry"))
    raw = names[pos : pos + size]
    try:
        name = raw.decode("utf-8")
    except UnicodeDecodeError:
        name = raw.decode("cp1252")
    if (
        name.endswith((" ", "."))
        or re.search(r'[<>:"/\\|?*\x00-\x1f]', name)
        or _DEVICE.fullmatch(name.partition(".")[0].rstrip(" "))
        or len(name.encode("utf-16-le")) > 510
    ):
        raise RuntimeError(
            spanish("diagnostics", "wua.invalid_windows_name", f"{name!r}")
        )
    return name


def _decode(raw, decoder):
    if decoder is not None:
        # zstandard ignores max_output_size when the frame declares its length.
        if _zstd.frame_content_size(raw) not in (-1, _BLOCK):
            raise ValueError(spanish("diagnostics", "wua.length"))
        return decoder.decompress(raw, max_output_size=_BLOCK, allow_extra_data=False)
    if _stdlib_zstd is None:
        raise RuntimeError(spanish("diagnostics", "wua.missing_support"))
    frame = _stdlib_zstd.ZstdDecompressor()
    data = frame.decompress(raw, _BLOCK + 1)
    if not frame.eof or frame.unused_data:
        raise ValueError(spanish("diagnostics", "wua.truncated_frame"))
    return data


class _Archive:
    def __init__(self, stream, log):
        self.stream = stream
        self.log = log
        self.decoder = _zstd.ZstdDecompressor(max_window_size=_BLOCK) if _zstd else None
        self.cached = None, None
        self.size = stream.seek(0, 2)
        if self.size <= _FOOTER:
            raise RuntimeError(spanish("diagnostics", "wua.invalid_file"))
        end = self.size - _FOOTER
        footer = self._read(end, _FOOTER)
        size, version, magic = struct.unpack_from(">QII", footer, 128)
        if (version, magic) != (0x61BF3A01, 0x169F52D6):
            raise RuntimeError(spanish("diagnostics", "wua.unsupported_archive"))
        if size != self.size:
            raise RuntimeError(spanish("diagnostics", "wua.size"))
        sections = list(struct.iter_unpack(">QQ", footer[:96]))
        spans = sorted((p, p + n) for p, n in sections if n)
        if any(stop > end for _, stop in spans) or any(
            a[1] > b[0] for a, b in itertools.pairwise(spans)
        ):
            raise RuntimeError(spanish("diagnostics", "wua.invalid_section_bounds"))
        (self.data_start, self.data_size), blocks, names, tree = sections[:4]
        if (
            blocks[1] % _RECORD.size
            or blocks[1] > 32 << 20
            or names[1] > 128 << 20
            or tree[1] % _NODE.size
            or not 0 < tree[1] <= 1_000_000 * _NODE.size
        ):
            raise RuntimeError(spanish("diagnostics", "wua.bad_index"))
        self._verify(footer)
        self.records = self._read(*blocks) if blocks[1] else b""
        self.names = self._read(*names) if names[1] else b""
        self.tree = self._read(*tree)
        self.capacity = len(self.records) // _RECORD.size * 16 * _BLOCK

    def _read(self, pos, size):
        self.stream.seek(pos)
        data = self.stream.read(size)
        if len(data) != size:
            raise RuntimeError(spanish("diagnostics", "wua.file_size"))
        return data

    def _verify(self, footer):
        self.log(spanish("diagnostics", "wua.checking"))
        self.stream.seek(0)
        sha = hashlib.sha256()
        pos, end, step = 0, self.size - _FOOTER, 1
        while pos < end:
            chunk = self.stream.read(min(end - pos, 4 << 20))
            if not chunk:
                raise RuntimeError(spanish("diagnostics", "wua.read_error"))
            sha.update(chunk)
            pos += len(chunk)
            if end > 64 << 20 and pos * 10 >= step * end:
                self.log(spanish("diagnostics", "wua.verification", pos * 100 // end))
                step += 1
        sha.update(footer[:96] + bytes(32) + footer[128:])
        if sha.digest() != footer[96:128]:
            raise RuntimeError(spanish("diagnostics", "wua.wrong_hash"))

    def entries(self):
        """Walk the tree without keeping an object for every file in memory."""
        count = len(self.tree) // _NODE.size
        visited = bytearray(count)
        visited[0] = 1

        def walk(parent, folder, depth):
            flags, first, n, _ = _NODE.unpack_from(self.tree, parent * _NODE.size)
            if (
                flags >> 31
                or depth > 64
                or (n and (first <= parent or first + n > count))
            ):
                raise RuntimeError(spanish("diagnostics", "wua.invalid_tree"))
            seen = set()
            for i in range(first, first + n):
                if visited[i]:
                    raise RuntimeError(
                        spanish("diagnostics", "wua.multiple_parent_directories")
                    )
                visited[i] = 1
                tag, lo, size, hi = _NODE.unpack_from(self.tree, i * _NODE.size)
                name = _name(self.names, tag & 0x7FFFFFFF)
                key = name.casefold()
                if key in seen:
                    raise RuntimeError(
                        spanish(
                            "diagnostics", "wua.duplicate_windows_names", f"{name!r}"
                        )
                    )
                seen.add(key)
                path = folder / name
                if tag >> 31:
                    pos = lo | ((hi & 0xFFFF) << 32)
                    size |= (hi >> 16) << 32
                    if pos + size > self.capacity:
                        raise RuntimeError(
                            spanish("diagnostics", "wua.invalid_payload", path)
                        )
                    yield path, pos, size
                else:
                    yield path, None, 0
                    yield from walk(i, path, depth + 1)

        yield from walk(0, Path(), 0)
        if 0 in visited:
            raise RuntimeError(spanish("diagnostics", "wua.missing_parent_directory"))

    def _block(self, index):
        if index == self.cached[0]:
            return self.cached[1]
        record, k = divmod(index, 16)
        pos, *sizes = _RECORD.unpack_from(self.records, record * _RECORD.size)
        pos += sum(sizes[:k]) + k
        size = sizes[k] + 1
        if pos + size > self.data_size:
            raise RuntimeError(spanish("diagnostics", "wua.block_header", index))
        data = self._read(self.data_start + pos, size)
        if size != _BLOCK:
            try:
                data = _decode(data, self.decoder)
                if len(data) != _BLOCK:
                    raise ValueError(spanish("diagnostics", "wua.length"))
            except RuntimeError:
                raise
            except Exception as exc:
                raise RuntimeError(
                    spanish("diagnostics", "wua.block_length", index)
                ) from exc
        self.cached = index, data
        return data

    def extract(self, dest):
        total = files = 0
        for _, pos, size in self.entries():
            if pos is not None:
                files += 1
                total += size
        if not files:
            raise RuntimeError(spanish("diagnostics", "wua.no_files"))
        if total > self.capacity:
            raise RuntimeError(spanish("diagnostics", "wua.output_size"))
        if total > shutil.disk_usage(dest).free:
            raise RuntimeError(
                spanish("diagnostics", "wua.space", f"{total / 2**30:.2f}")
            )
        self.log(
            spanish("diagnostics", "wua.extracting", files, f"{total / 2**20:.1f}")
        )
        written, step = 0, 1
        for rel, pos, remaining in self.entries():
            path = dest / rel
            if pos is None:
                path.mkdir()
                continue
            with path.open("xb") as target:
                while remaining:
                    block, offset = divmod(pos, _BLOCK)
                    length = min(remaining, _BLOCK - offset)
                    target.write(self._block(block)[offset : offset + length])
                    pos += length
                    remaining -= length
                    written += length
                    if total > 64 << 20 and written * 20 >= step * total:
                        self.log(
                            spanish(
                                "diagnostics",
                                "wua.extraction_percent",
                                written * 100 // total,
                            )
                        )
                        step += 1


def unpack(source: Path, dest: Path, log=print) -> None:
    """Extract all versions without mixing titles or overwriting data."""
    dest = Path(dest)
    try:
        if (
            dest.is_symlink()
            or getattr(dest, "is_junction", lambda: False)()
            or (dest.exists() and (not dest.is_dir() or any(dest.iterdir())))
        ):
            raise RuntimeError(spanish("diagnostics", "wua.select_directory"))
        parts = identify(source)
        before = parts.snapshot()
        with parts.open() as stream:
            archive = _Archive(stream, log)
            dest.mkdir(parents=True, exist_ok=True)
            # Keep partial extractions out of the list of imported titles.
            with TemporaryDirectory(dir=dest, prefix=".wua-") as tmp:
                staging = Path(tmp)
                archive.extract(staging)
                if before != identify(source).snapshot():
                    raise RuntimeError(spanish("diagnostics", "wua.changed"))
                for child in list(staging.iterdir()):
                    child.rename(dest / child.name)
    except InterruptedError:
        raise
    except (OSError, UnicodeError) as exc:
        raise RuntimeError(spanish("diagnostics", "wua.failed", exc)) from exc
