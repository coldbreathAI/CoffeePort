"""Choose an existing scene rendering path for a verified executable.

The original RPX, translation and static library are never modified. These
guest writes control optional object rejection passes. They do not affect
depth tests, per-pixel rendering, clipping planes or other applications.
"""

import re

from core.locales import spanish

from .catalog import linked

RPX = "2d7da0d2c4321057de79e1a90026d2433f8ff9ccc52f17926e0ed15f1f9fbcb0"
TITLE = "0005000010112E00"
# Each site must belong to the right function and have the expected store
# encoding, source register, base register and member offset. The first
# two set the Z-query gate, the third is the inverse of the scene setting
# DisableOcclusionCulling, before the external configuration is loaded.
SITES = (
    ("037790C4", "0377912C", 31, 12, 384),
    ("03793F68", "03793F78", 3, 4, 384),
    ("0382B8B4", "0382BD38", 10, 7, 0x3434),
)
_DECL = b"extern unsigned coffee_visible_store(unsigned, unsigned);\n"
_ERROR = spanish("diagnostics", "visibility.unexpected_translation")


def applies(spec):
    return (
        spec.get("type") == "automatic"
        and spec.get("title_id") == TITLE
        and type(spec.get("version")) is int
        and spec["version"] == 0
        and spec.get("sha256") == RPX
    )


def _edit(raw, site):
    function, address, base, value, offset = SITES[site]
    signature = f"void f_{function}(Cpu* __restrict c) {{".encode()
    if raw.count(signature) != 1:
        raise ValueError(_ERROR)
    start = raw.index(signature)
    end = raw.find(b"\n}", start)
    # PPC stb rS,d(rA)
    word = (38 << 26) | (value << 21) | (base << 16) | offset
    source = f"c->r[{value}]"
    prefix = f"st8(c->r[{base}] + 0x{offset:08X}u, "
    suffix = f"); /* {address}: {word:08X} */"
    expected = (prefix + source + suffix).encode()
    if end < 0 or raw.count(expected) != 1 or expected not in raw[start:end]:
        raise ValueError(_ERROR)
    replacement = (
        prefix + f"coffee_visible_store({site}u, {source})" + suffix
    ).encode()
    return raw.replace(expected, replacement, 1)


def patch_unit(raw, *sites):
    if not sites or b"coffee_visible_store" in raw:
        raise ValueError(_ERROR)
    for site in sites:
        raw = _edit(raw, site)
    return _DECL + raw


def stage(code, work, spec, checkpoint):
    if not applies(spec):
        return []
    # Locate by function instead of assuming chunk numbers. Always stage
    # all writes, otherwise a transition can turn the pass back on.
    anchors = [f"void f_{fn}(Cpu* __restrict c) {{".encode() for fn, *_ in SITES]
    found = set()
    changed = {}
    for src in sorted(code.glob("code_*.c")):
        checkpoint()
        if not re.fullmatch(r"code_[0-9]+\.c", src.name) or linked(src):
            raise ValueError(_ERROR)
        raw = src.read_bytes()
        sites = [i for i, marker in enumerate(anchors) if marker in raw]
        if sites:
            if found.intersection(sites):
                raise ValueError(_ERROR)
            found.update(sites)
            changed[src.name] = patch_unit(raw, *sites)
    if len(found) != len(SITES):
        raise ValueError(_ERROR)
    for name, body in changed.items():
        with (work / name).open("xb") as out:
            out.write(body)
    return [name[:-2] for name in changed]
