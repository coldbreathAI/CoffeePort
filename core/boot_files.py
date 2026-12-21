"""Embed a bounded SD inventory into the executable, including update-only ZIPs."""

import hashlib
import struct
from pathlib import PurePosixPath

from core.locales import spanish

LIMIT = 32 << 20
MAX_FILES = 200_000
HEADER = struct.Struct("<4sIQ")
ENTRY = struct.Struct("<IH32s")


def pack(game, entries, checkpoint):
    if not 0 < len(entries) <= MAX_FILES:
        raise OverflowError
    body = bytearray()
    total = 0
    for name, value in entries.items():
        checkpoint()
        rel = PurePosixPath(name)
        encoded = name.encode("utf-8")
        if (
            len(rel.parts) < 2
            or rel.parts[0] not in ("content", "meta", "code")
            or rel.as_posix() != name
            or ".." in rel.parts
            or any(c in name for c in (":", "\\", "\0", "\n", "\r"))
        ):
            raise ValueError(spanish("diagnostics", "boot_files.invalid_path"))
        if len(encoded) > 1023:
            raise OverflowError
        size = (game / name).stat().st_size
        sha = bytes.fromhex(value)
        if not 0 <= size < 2**32 or len(sha) != 32:
            raise ValueError(spanish("diagnostics", "boot_files.invalid_inventory"))
        total += size
        body += ENTRY.pack(size, len(encoded), sha) + encoded
        if len(body) > LIMIT - 48:
            raise OverflowError
    header = HEADER.pack(b"CFI1", len(entries), total)
    return header + hashlib.sha256(header + body).digest() + body


def embed(game, entries, work, checkpoint, log):
    try:
        index = pack(game, entries, checkpoint)
    except OverflowError:
        # Preserve on-demand I/O when an unusual layout exceeds the embedded budget.
        index = b""
        log(spanish("diagnostics", "boot_files.preload_inventory_too_large"))
    (work / "coffee.files").write_bytes(index)
    with (work / "coffee.s").open("a", encoding="ascii") as assembly:
        assembly.write(
            '\n.section .rodata.coffee,"a",%progbits\n.balign 8\n'
            ".global coffee_files_start, coffee_files_end\n.hidden coffee_files_start, coffee_files_end\n"
            'coffee_files_start:\n.incbin "coffee.files"\ncoffee_files_end:\n'
            '.section .note.GNU-stack,"",%progbits\n'
        )
