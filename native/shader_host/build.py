"""Build the offline x64 Windows Latte shader translator from local sources."""

import concurrent.futures
import os
import re
import subprocess
from pathlib import Path

HERE = Path(__file__).resolve().parent
PROJECT = HERE.parents[1]
OUT = PROJECT / "local/shaderhost"
OBJ = OUT / "build"
REFERENCE = Path(
    os.environ.get(
        "NEXO_REFERENCE",
        Path.home() / "development/OunceWakerHD",
    )
)
BIN = Path(
    os.environ.get(
        "COFFEEPORT_HOST_BIN",
        REFERENCE.parent / "Switch2-SDK/host/llvm-mingw-20261117-ucrt-x86_64/bin",
    )
)
THIRD = REFERENCE / "runtime/third_party"
CEMU = THIRD / "cemu"
INCLUDES = (CEMU, CEMU / "Cafe", THIRD / "fmt/include", PROJECT / "native/src")
CXX = BIN / "clang++.exe"
FLAGS = [
    "-std=c++20",
    "-O2",
    "-DNDEBUG",
    "-DENABLE_OPENGL=1",
    "-ffunction-sections",
    "-fdata-sections",
    "-include",
    CEMU / "cemu_shim.h",
    *(arg for path in INCLUDES for arg in ("-isystem", path)),
    "-ffile-prefix-map=" + REFERENCE.as_posix() + "=.",
    "-ffile-prefix-map=" + PROJECT.as_posix() + "=.",
]


def build():
    OBJ.mkdir(exist_ok=True, parents=True)
    sources = [
        p
        for p in sorted(CEMU.rglob("*.cpp"))
        if not p.name.startswith("LatteDecompilerEmitMSL")
    ]
    if not sources:
        raise FileNotFoundError(CEMU)
    # This file uses a relative include of the adjacent Cemu source tree.
    # Check it against our runtime before compiling from the reference tree.
    fetch = Path("src/gx2/fetch_attributes.cpp")
    for path in (fetch, fetch.with_suffix(".h")):
        reference = REFERENCE / "runtime" / path
        runtime = PROJECT / "native" / path
        if reference.read_bytes() != runtime.read_bytes():
            raise ValueError(f"Different fetch layout code: {path}")
    sources.append(REFERENCE / "runtime" / fetch)
    headers = [
        p
        for d in (CEMU, THIRD / "fmt/include", PROJECT / "native/src/gfx/vulkan")
        for p in d.rglob("*")
        if p.suffix in {".h", ".hpp", ".inc"}
    ]
    headers.extend([REFERENCE / "runtime" / fetch.with_suffix(".h"), *HERE.glob("*.h")])
    newest = max(p.stat().st_mtime_ns for p in [CXX, Path(__file__), *headers])

    def compile_unit(source):
        obj = OBJ / (source.stem + ".o")
        if obj.is_file() and obj.stat().st_mtime_ns > max(
            newest, source.stat().st_mtime_ns
        ):
            return obj
        print("Compiling", source.name, flush=True)
        args = (
            ["-w"]
            if source.parent != HERE
            else ["-Wall", "-Wextra", "-Wno-unused-parameter"]
        )
        subprocess.run(
            [CXX, *FLAGS, *args, "-c", source, "-o", obj], check=True, cwd=OUT
        )
        return obj

    if len({s.stem.lower() for s in sources}) != len(sources):
        raise ValueError("Duplicate object names")
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        objects = list(pool.map(compile_unit, sources))
    objects.append(compile_unit(HERE / "main.cpp"))
    exe = OUT / "coffee-shaders.exe"
    stage = OBJ / exe.name
    subprocess.run(
        [
            CXX,
            "-static",
            "-s",
            "-Wl,--gc-sections,--no-insert-timestamp",
            *objects,
            "-o",
            stage,
        ],
        check=True,
        cwd=OUT,
    )
    imports = subprocess.check_output(
        [BIN / "llvm-readobj.exe", "--coff-imports", stage], text=True
    )
    dlls = set(re.findall(r"name: (\S+\.dll)", imports.lower()))
    if not dlls or any(
        name not in {"kernel32.dll", "msvcrt.dll", "ucrtbase.dll", "advapi32.dll"}
        and not name.startswith("api-ms-win-")
        for name in dlls
    ):
        raise RuntimeError(f"Check Windows dependencies: {sorted(dlls)}")
    stage.replace(exe)
    print(f"{exe} ({exe.stat().st_size:,} bytes) · {len(dlls)} system imports")


if __name__ == "__main__":
    build()
