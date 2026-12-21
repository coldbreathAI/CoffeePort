"""Compiler contract shared by translated units, replacements and cache validation."""

import hashlib

# Keep translated object boundaries stable when the runtime changes size.
# A visibility pragma also covers extern declarations, unlike the compiler flag.
HEADER = r"""__asm__(".pushsection .text.0_align, \"axR\", @progbits\n\t.balign 64\n\t.popsection");
#pragma GCC visibility push(hidden)
"""
HEADER_NAME = "coffee_codegen.h"
CFLAGS = [
    "-march=armv8-a+crc+crypto",
    "-mtune=cortex-a57",
    "-mtp=soft",
    "-ftls-model=local-exec",
    "-D__SWITCH__",
    "-D__SWITCH2__",
    "-DNDEBUG",
    "-ffunction-sections",
    "-fdata-sections",
    "-std=gnu11",
    "-fPIC",
    "-fsigned-char",
    "-O3",
    "-ffp-contract=off",
    "-fno-fast-math",
    "-fno-strict-aliasing",
    "-fwrapv",
    "-fomit-frame-pointer",
    "-Werror=implicit-function-declaration",
    "-fvisibility=hidden",
    "-include",
    HEADER_NAME,
]
# The recompiler emits the same tail sequence in branch tables and plain
# bctr blocks. Apply the upstream two-target dispatch cache at staging time
# so existing, verified translations also benefit. HLE calls remain uncached.
TAIL = b"c->pc = c->ctr; MUSTTAIL return ppc_dispatch(c);"
CACHED_TAIL = b"c->pc = c->ctr; MUSTTAIL return PPC_IJUMP(c)(c);"
STAMP = hashlib.sha256(
    ("\\0".join(CFLAGS) + "\\0" + HEADER).encode("ascii") + TAIL + CACHED_TAIL
).hexdigest()


def stage_unit(source, target, headers):
    """Only modify the private compiler copy, including patched units."""
    data = source.read_bytes()
    if TAIL in data and b"#define PPC_IJUMP(c)" in (headers / "ppc.h").read_bytes():
        data = data.replace(TAIL, CACHED_TAIL)
    target.write_bytes(data)


def prepare(directory):
    (directory / HEADER_NAME).write_bytes(HEADER.encode("ascii"))
