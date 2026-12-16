"""Build the optional Switch 2 release queue reporter without modifying the SDK.

Run native/gpu_report.py OUTPUT_DIR for a standalone ABI and link check.
Kit builders call add(kit, flags) before recording their final file hashes.
"""

import argparse
import subprocess
import tempfile
from pathlib import Path

import port

NAME = "coffee_gpu_report.o"
LIB = "libounce/lib/libdrako3d.a"
SDK = port.DK.parents[2]
SOURCE = SDK / "src/drako3d"
GENERATED = SDK / "build/drako3d/generated"
WRAPPER = port.SRC / "gfx/deko/coffee_gpu_report.cpp"
RAISE = "_ZN2dk6detail10RaiseErrorE8DkResult"
WRAP = "--wrap=" + RAISE
EXPORTS = {
    "_ZN2dk6detail5Queue10checkErrorEv",
    "_ZN2dk6detail6Device16checkQueueErrorsEv",
    "__wrap_" + RAISE,
}


def _flags():
    # Match build-drako.py: build_target_libraries(), including VPATH order.
    source = SOURCE / "source"
    return [
        "-g",
        "-Wall",
        "-Werror",
        "-ffunction-sections",
        "-fdata-sections",
        f"-fmacro-prefix-map={source.as_posix()}/=",
        "-march=armv8-a",
        "-mtune=cortex-a57",
        "-mtp=soft",
        "-fPIC",
        "-ftls-model=local-exec",
        "-D__SWITCH__",
        "-D__SWITCH2__",
        "-D__DK_INTERNAL__",
        "-DDK_GPU_AMPERE=1",
        "-fno-rtti",
        "-fno-exceptions",
        "-std=gnu++17",
        "-O2",
        "-DNDEBUG=1",
        "-fpredictive-commoning",
        "-fgcse-after-reload",
        "-ftree-loop-distribution",
        "-ftree-loop-distribute-patterns",
        "-ftree-vectorize",
        "-floop-interchange",
        "-fsplit-paths",
        "-fvect-cost-model=cheap",
        "-ftree-partial-pre",
        "-I",
        port.DK / "portlibs/switch2/include",
        "-I",
        SOURCE / "include",
        f"-I{source / 'ampere'}",
        f"-I{source / 'maxwell'}",
        f"-I{source}",
        "-I",
        port.DK / "libounce/include",
        "-I",
        GENERATED,
    ]


def _run(work, tool, *args):
    return subprocess.check_output([port.PFX + tool + ".exe", *args], cwd=work)


def _compile(work, src, dest):
    _run(work, "g++", *_flags(), "-c", src, "-o", "raw.o")
    _run(work, "strip", "-g", "-o", dest, "raw.o")


def _exports(work, obj):
    names = _run(work, "nm", "-g", "--defined-only", obj).decode("ascii").splitlines()
    return [line.split()[-1] for line in names if line.strip()]


def _check_archive(work, archive):
    members = _run(work, "ar", "t", archive).decode("ascii").splitlines()
    if members.count("gpu_error.o") != 1:
        raise ValueError(f"Unexpected GPU diagnostic members in {archive.name}")
    _run(work, "ar", "x", archive, "gpu_error.o")
    _run(work, "strip", "-g", "-o", "original.o", "gpu_error.o")
    if (work / "original.o").read_bytes() != (work / "reference.o").read_bytes():
        raise ValueError(f"GPU reporter SDK ABI differs from {archive}")

    # Pull in the SDK objects that consume these methods. A normal archive link
    # must resolve both from the reporter and leave the old member unselected.
    _run(
        work,
        "ld",
        "-r",
        WRAP,
        "-u",
        "dkMemBlockCreate",
        "-u",
        "dkQueueFlush",
        "-u",
        "dkFenceWait",
        "-Map=probe.map",
        "-o",
        "probe.o",
        NAME,
        archive,
    )
    names = _exports(work, "probe.o")
    if any(
        names.count(name) != 1
        for name in EXPORTS | {"dkQueueFlush", "dkFenceWait", "dkMemBlockCreate", RAISE}
    ):
        raise ValueError("Missing or duplicate GPU queue definitions")
    if b"(gpu_error.o)" in (work / "probe.map").read_bytes():
        raise ValueError("The original GPU report object was also linked")
    # A wrapper symbol alone does not establish that the call was intercepted.
    # Verify the AArch64 call relocations from the actual SDK archive.
    for symbol, expected in (
        ("dkMemBlockCreate", "__wrap_" + RAISE),
        ("__wrap_" + RAISE, RAISE),
        (RAISE, "diagAbortWithResult"),
    ):
        body = _run(work, "objdump", "-dr", "--disassemble=" + symbol, "probe.o")
        calls = [
            line.split()[-1].decode("ascii")
            for line in body.splitlines()
            if b"R_AARCH64_CALL26" in line or b"R_AARCH64_JUMP26" in line
        ]
        if not calls or calls[-1] != expected:
            raise ValueError(f"Unexpected GPU diagnostic call from {symbol}")


def build(kit):
    """Produce a stripped AArch64 object only after both SDK archives pass."""
    kit = Path(kit).resolve()
    kit.mkdir(parents=True, exist_ok=True)
    if (kit / NAME).exists():
        raise FileExistsError(kit / NAME)
    with tempfile.TemporaryDirectory(dir=kit) as temp:
        work = Path(temp)
        _compile(work, SOURCE / "source/ampere/gpu_error.cpp", "reference.o")
        _compile(work, WRAPPER, NAME)
        if sorted(_exports(work, NAME)) != sorted(EXPORTS):
            raise ValueError("Unexpected exports in the release reporter")
        data = (work / NAME).read_bytes()
        if (
            b"[gpu] " not in data
            or b"[gpu] driver abort result=%u" not in data
            or b"c:/users/" in data.lower().replace(b"\\", b"/")
        ):
            raise ValueError("Missing diagnostic or embedded local path")
        for root in (port.DK, port.ROOT.parent / "local/portable"):
            _check_archive(work, root / LIB)
        (work / NAME).rename(kit / NAME)
    return NAME


def add(kit, flags):
    """Put the reporter before the SDK archive so its original stays unused."""
    group = "-Wl,--start-group"
    sdk = "@SDK@/" + LIB
    token = "@KIT@/" + NAME
    if (
        flags.count(group) != 1
        or flags.count(sdk) != 1
        or flags.index(group) >= flags.index(sdk)
    ):
        raise ValueError("Unexpected SDK archive order")
    if token in flags or any(
        "--whole-archive" in flag or WRAP in flag for flag in flags
    ):
        raise ValueError("Unsafe GPU reporter link order")
    name = build(kit)
    insert = flags.index(group)
    flags[insert:insert] = ["-Wl," + WRAP, token]
    return name


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    folder = parser.parse_args().output
    print(folder / build(folder))
