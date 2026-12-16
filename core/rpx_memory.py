"""Plan the memory copied by the generic RPX loader, before linking the NRO."""

import itertools
import os
from pathlib import Path

from . import rpx

_ALLOC, _EXEC = 2, 4
_CODE = 0x02000000
_INITIAL_END = 0x04000000
_GRANULE = 0x10000
_MEM2, _MEM2_END = 0x10000000, 0x50000000
_IMPORTS = 0xC0000000


def plan(path: Path) -> int:
    """Return the exclusive upper bound of low memory, rounded up to 64 KiB.

    The RPX has already passed inspect_rpx, including zlib integrity. Read the
    sizes again from the verified file without allocating decompressed buffers.
    Import tables and symbols at 0xC0000000 and above are handled separately by
    the translator. They are never copied into guest memory by load_rpx.
    """
    ranges = []
    code_end = _INITIAL_END
    has_entry = has_mem2 = False
    with path.open("rb") as stream:
        entry, sections, _ = rpx._headers(stream, os.fstat(stream.fileno()).st_size)
        for index, section in enumerate(sections):
            start = section.addr
            if not section.flags & _ALLOC or start >= _IMPORTS or not section.size:
                continue
            length = section.size
            if section.kind != rpx._NOBITS and section.flags & rpx._ZLIB:
                if length < 4:
                    raise rpx.RPXError(f"Sección RPX {index} sin longitud zlib.")
                stream.seek(section.offset)
                length = int.from_bytes(rpx._read(stream, 4), "big")
            if not length:
                continue
            end = start + length
            if _CODE <= start < _MEM2 and end <= _MEM2:
                code_end = max(code_end, end)
                if section.kind != rpx._NOBITS and section.flags & _EXEC:
                    has_entry |= start <= entry and entry + 4 <= end
            elif _MEM2 <= start and end < _MEM2_END - 0x1000:
                # mem_setup_heaps needs at least one free page after the data.
                has_mem2 = True
            else:
                raise rpx.RPXError(
                    f"Sección RPX {index} fuera de la memoria admitida "
                    f"(0x{start:08X}–0x{end - 1:08X})."
                )
            ranges.append((start, end, index))
    ranges.sort()
    for (_, end, first), (start, _, second) in itertools.pairwise(ranges):
        if end > start:
            raise rpx.RPXError(
                f"Las secciones RPX {first} y {second} se solapan en memoria (0x{start:08X})."
            )
    if not has_entry or entry & 3:
        raise rpx.RPXError(f"Entrada RPX fuera del código ejecutable (0x{entry:08X}).")
    if not has_mem2:
        raise rpx.RPXError("El RPX no define el inicio de la memoria dinámica en MEM2.")
    return (code_end + _GRANULE - 1) & -_GRANULE
