"""Build the portable T239 cache worker from the same sources as the console.
Requires the development SDK's host Mesa+NAK build and the WW reference sources.
Neither CMake nor an SDK is needed on users' computers.
"""

import json
import os
import re
import shlex
import subprocess
from pathlib import Path

from build import BIN, HERE, OUT, PROJECT, REFERENCE

SDK = REFERENCE.parent / "Switch2-SDK"
UB = SDK / "build/uam2-host"
US = SDK / "src/uam2"
G = REFERENCE / "build/switch2-dk/_deps/glslang-src"
GB = OUT / "glslang"
Z = SDK / "build/dksh-cache-host/_deps"
SRC = PROJECT / "native/src"
DK = SRC / "gfx/deko"
OBJ = OUT / "dksh"


def run(*args):
    subprocess.run(args, cwd=UB, check=True)


def build():
    OBJ.mkdir(exist_ok=True, parents=True)
    os.environ["PATH"] = str(BIN) + os.pathsep + os.environ["PATH"]
    run(
        "cmake",
        "-S",
        G,
        "-B",
        GB,
        "-G",
        "Ninja",
        f"-DCMAKE_C_COMPILER={BIN}/clang.exe",
        f"-DCMAKE_CXX_COMPILER={BIN}/clang++.exe",
        "-DCMAKE_BUILD_TYPE=Release",
        "-DCMAKE_SYSTEM_NAME=Windows",
        "-DCMAKE_POLICY_VERSION_MINIMUM=3.5",
        "-DENABLE_OPT=OFF",
        "-DENABLE_GLSLANG_BINARIES=OFF",
        "-DGLSLANG_TESTS=OFF",
        "-DENABLE_HLSL=OFF",
        "-DGLSLANG_ENABLE_INSTALL=OFF",
        "-DBUILD_SHARED_LIBS=OFF",
    )
    run(
        "cmake",
        "--build",
        GB,
        "-j",
        "6",
        "--target",
        "glslang",
        "glslang-default-resource-limits",
        "SPIRV",
    )
    flags = [
        "-O2",
        "-DNDEBUG",
        "-DUAM2_RUNTIME",
        "-DWWHD_DKSH_UAM2",
        "-ffunction-sections",
        "-fdata-sections",
        "-I" + str(US / "include"),
        f"-ffile-prefix-map={REFERENCE.parent.as_posix()}=.",
        f"-ffile-prefix-map={PROJECT.as_posix()}=.",
    ]
    objects = []
    commands = json.loads((UB / "compile_commands.json").read_bytes())
    for name in (
        "compile.c",
        "log.c",
        "lower_abi.c",
        "t239.c",
        "dksh_writer.cpp",
        "runtime.c",
    ):
        template = "log.c" if name == "runtime.c" else name
        command = next(
            c["command"]
            for c in commands
            if c["file"].endswith("/source/" + template) and "uam2.exe.p" in c["output"]
        )
        opts = shlex.split(command.split(" -MD ")[0])[1:]
        obj = OBJ / (name + ".obj")
        run(
            BIN / ("clang++.exe" if name.endswith(".cpp") else "clang.exe"),
            *opts,
            *flags,
            "-c",
            US / "source" / name,
            "-o",
            obj,
        )
        objects.append(obj)
    includes = [
        DK,
        REFERENCE / "runtime/third_party/uam",
        G,
        REFERENCE / "build/switch2-dk/glslang-include",
        GB / "include",
        Z / "zlib-build",
        Z / "zlib-src",
    ]
    for source in (
        HERE / "dksh.cpp",
        SRC / "platform/uam2rt_switch2.cpp",
        DK / "glsl_convert.cpp",
        DK / "shader_files.cpp",
    ):
        obj = OBJ / (source.name + ".obj")
        run(
            BIN / "clang++.exe",
            "-std=c++20",
            *flags,
            *["-I" + str(i) for i in includes],
            "-c",
            source,
            "-o",
            obj,
        )
        objects.append(obj)
    link = (
        (UB / "build.ninja")
        .read_text()
        .split("build source/uam2.exe:")[1]
        .splitlines()[1]
    )
    libs = [
        arg for arg in shlex.split(link.split("LINK_ARGS = ")[1]) if "/glsl/" not in arg
    ]
    stage = OBJ / "coffee-dksh.exe"
    run(
        BIN / "clang++.exe",
        "-static",
        "-s",
        "-Wl,--stack,16777216,--gc-sections,--no-insert-timestamp",
        *objects,
        GB / "glslang/libglslang.a",
        GB / "glslang/libglslang-default-resource-limits.a",
        Z / "zlib-build/libzlibstatic.a",
        *libs,
        "-lwinpthread",
        "-o",
        stage,
    )
    imports = subprocess.check_output(
        [BIN / "llvm-readobj.exe", "--coff-imports", stage], text=True
    )
    dlls = set(re.findall(r"name: (\S+\.dll)", imports.lower()))
    print("System imports", sorted(dlls))
    allowed = {
        "kernel32.dll",
        "ucrtbase.dll",
        "ntdll.dll",
        "msvcrt.dll",
        "advapi32.dll",
        "userenv.dll",
        "user32.dll",
        "ws2_32.dll",
        "dbghelp.dll",
        "bcrypt.dll",
    }
    if not dlls or any(
        d not in allowed and not d.startswith("api-ms-win-") for d in dlls
    ):
        raise RuntimeError("Unexpected dependencies")
    # The static Rust libraries retain build paths in panic locations. Use
    # equal-width prefix remapping for these strings, preserving all offsets.
    image = stage.read_bytes()
    for prefix in (str(SDK), SDK.as_posix()):
        raw = prefix.encode()
        image = image.replace(
            raw, b".".ljust(len(raw) - len("Switch2-SDK"), b"/") + b"Switch2-SDK"
        )
    if any(
        p.encode().lower() in image.lower()
        for p in (str(Path.home()), Path.home().as_posix())
    ):
        raise RuntimeError("Unexpected local prefix in dependency")
    stage.write_bytes(image)
    stage.replace(PROJECT / "tools/shaders/coffee-dksh.exe")


if __name__ == "__main__":
    build()
