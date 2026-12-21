"""Build a self-contained, private Windows toolchain from the developer SDK.

The kit is constructed from an explicit file list plus GCC's own C header
dependencies. No game image, project, user configuration or Python is copied.
"""

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from core import codegen
from core.ports import CFLAGS, engines

TRIPLE = "aarch64-none-elf"
PREFIX = f"devkitA64/bin/{TRIPLE}-"
LICENSES = ROOT / "local/portable-notices"

NOTES = """CoffeePort · Offline Windows build tools
Private build, Windows x64, AArch64 target

This is a reduced developer toolchain for the application. It compiles the
generated C units and links the bundled runtime. It does not contain a game.
No online installer, administrator access, MSYS or WSL is required at runtime.
Keep this folder next to the other CoffeePort runtime components.

devkitPro devkitA64 r30 (GCC 16.1.0, GNU binutils 2.46, newlib 4.6.0.20260123)
https://devkitpro.org/  https://github.com/devkitPro/buildscripts
https://gcc.gnu.org/  https://sourceware.org/binutils/
https://sourceware.org/pub/newlib/newlib-4.6.0.20260123.tar.gz
switch-tools 1.13.1 (nacptool, elf2nro)
https://github.com/switchbrew/switch-tools
libounce, libnx, mimalloc
https://github.com/ouncebrew/libounce
drako3d, uam2 and Mesa
https://github.com/ouncebrew/drako3d
https://github.com/ouncebrew/uam2
https://docs.mesa3d.org/license.html
zlib 1.3.1 and LZ4 1.9.3
https://zlib.net/  https://github.com/lz4/lz4

Static SDK libraries have been stripped of debug information. Local paths in
uam2 Rust diagnostic strings have been replaced with a neutral prefix.
License notices accompany this private kit. Corresponding sources for public
redistribution are not bundled.
"""


def run(tool, *args, **kwargs):
    return subprocess.run(
        [tool, *args], stdout=subprocess.PIPE, check=True, **kwargs
    ).stdout


def dependency_headers(sdk):
    # Only the standard headers used by generated C, including the nested
    # machine headers selected by the actual target flags.
    headers = [
        "stdio",
        "stdlib",
        "stdint",
        "stddef",
        "stdarg",
        "stdbool",
        "setjmp",
        "math",
        "string",
        "limits",
        "assert",
        "inttypes",
        "float",
    ]
    content = "".join(f"#include <{h}.h>\n" for h in headers)
    # CFLAGS force-include a project header. Generate it in the scratch
    # directory, just as a real build does, without touching the SDK.
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        codegen.prepare(work)
        deps = run(
            sdk / (PREFIX + "gcc.exe"), *CFLAGS, "-M", "-xc", "-",
            input=content.encode(), cwd=work,
        )
    deps = deps.decode("mbcs" if os.name == "nt" else "utf-8").replace("\\ ", " ")
    selected = set()
    for name in re.findall(r"(?im)([a-z]:/[^\r\n\\]+?\.h)(?=\s|$)", deps):
        p = Path(name).resolve().relative_to(sdk)
        if p.parts[0] != "devkitA64" or "include" not in p.parts:
            raise ValueError(f"Unexpected SDK header {p}")
        selected.add(p.as_posix())
    if not {h + ".h" for h in headers} <= {Path(p).name for p in selected}:
        raise ValueError("GCC did not supply the expected target headers.")
    return selected


def tool_files(sdk):
    version = run(sdk / (PREFIX + "gcc.exe"), "-dumpfullversion").decode().strip()
    if not re.fullmatch(r"\d+\.\d+\.\d+", version):
        raise ValueError("Unexpected GCC version.")
    files = {PREFIX + tool + ".exe" for tool in ("gcc", "ar", "nm", "g++")}
    files.update(f"devkitA64/{TRIPLE}/bin/{tool}.exe" for tool in ("as", "ld"))
    files.update(
        f"devkitA64/libexec/gcc/{TRIPLE}/{version}/{tool}"
        for tool in (
            "cc1.exe",
            "collect2.exe",
            "liblto_plugin.dll",
            "lto-wrapper.exe",
        )
    )
    files.update(
        f"devkitA64/lib/gcc/{TRIPLE}/{version}/pic/{name}"
        for name in (
            "crti.o",
            "crtn.o",
            "crtbegin.o",
            "crtend.o",
            "libgcc.a",
        )
    )
    files.update(
        f"devkitA64/{TRIPLE}/lib/pic/lib{name}.a"
        for name in ("stdc++", "c", "m", "sysbase")
    )
    files.update(
        [
            "libounce/lib/libounce_core.a",
            "libounce/lib/libdrako3d.a",
            "libounce/switch.specs",
            "libounce/switch.ld",
            "tools/bin/nacptool.exe",
            "tools/bin/elf2nro.exe",
        ]
    )
    # Use the same verified release manifests as the linker. Stop on a missing kit.
    for _, spec in engines():
        for arg in spec["link"]:
            if arg.startswith("@SDK@/") and arg.endswith(".a"):
                name = arg.removeprefix("@SDK@/")
                if not re.fullmatch(
                    r"(?:portlibs/\w+|libounce)/lib/lib[A-Za-z0-9_+-]+\.a", name
                ):
                    raise ValueError(f"Unexpected profile archive {name}")
                files.add(name)
    return files | dependency_headers(sdk)


def licenses(sdk, dest):
    msys = sdk.parent.parent
    source = msys.parent / "src"
    dest.mkdir()
    for subfolder in [
        "libounce/licenses",
        "licenses/switch-tools",
        "portlibs/switch/licenses/switch-zlib",
    ]:
        path = sdk / subfolder
        shutil.copytree(
            path, dest / ("libounce" if path.name == "licenses" else path.name)
        )
    shutil.copytree(msys / "usr/share/licenses/gcc-libs", dest / "GCC")
    for name in ("GPL-2", "LGPL-2", "LGPL-3", "COPYING.NEWLIB", "COPYING.LIBGLOSS"):
        notice = LICENSES / (name + ".txt")
        if not notice.is_file():
            notice = ROOT / "local/portable/licenses" / (name + ".txt")
        shutil.copyfile(notice, dest / (name + ".txt"))
    for name in ("drako3d", "uam2"):
        shutil.copyfile(source / name / "LICENSE", dest / (name + ".txt"))
    shutil.copyfile(
        source / "uam2/subprojects/mesa/docs/license.rst", dest / "Mesa.txt"
    )
    lz4 = (sdk / "portlibs/switch/include/lz4.h").read_bytes()
    (dest / "lz4.txt").write_bytes(lz4[: lz4.index(b"*/") + 2])
    (dest / "README.txt").write_text(NOTES, encoding="utf-8")


def archive(sdk, source, target):
    # Build inputs stay untouched. Keep libgcc/newlib as supplied.
    if source.is_relative_to(sdk / "devkitA64"):
        shutil.copyfile(source, target)
        return
    run(sdk / (PREFIX + "strip.exe"), "-g", "-o", target, source)
    if target.name == "libuam2rt.a":
        # Rust's diagnostic file names are length-prefixed. Preserve every
        # byte offset, including in the archive index and relocations.
        prefix = (sdk.parents[2] / "host").as_posix()
        data = target.read_bytes()
        for name in (prefix, prefix.replace("/", "\\")):
            needle = name.encode()
            text = b"NexoSDK".ljust(len(needle), b"_")
            data = data.replace(needle, text)
        target.write_bytes(data)


def assemble(sdk, destination):
    sdk = sdk.resolve()
    files = tool_files(sdk)
    for name in sorted(files):
        source = sdk / name
        target = destination / name
        target.parent.mkdir(exist_ok=True, parents=True)
        if source.suffix == ".a":
            archive(sdk, source, target)
        else:
            shutil.copyfile(source, target)
    licenses(sdk, destination / "licenses")
    inventory = {}
    root = Path.home().as_posix().lower()
    for p in sorted(destination.rglob("*")):
        if not p.is_file():
            continue
        name = p.relative_to(destination).as_posix()
        data = p.read_bytes()
        if root.encode() in data.lower().replace(b"\\", b"/"):
            raise ValueError(f"Local profile path in {name}")
        inventory[name] = hashlib.sha256(data).hexdigest()
    manifest = {
        "format": 1,
        "platform": "windows-x64",
        "target": TRIPLE,
        "files": inventory,
    }
    (destination / "manifest.json").write_text(
        json.dumps(manifest, indent=2), encoding="utf-8"
    )
    print(
        f"{len(inventory)} files, {sum((destination / name).stat().st_size for name in inventory)} bytes"
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path)
    parser.add_argument("--output", type=Path, default=ROOT / "local/portable")
    args = parser.parse_args()
    sdk = args.sdk
    if not sdk:
        cfg = Path(os.environ["LOCALAPPDATA"]) / "Nexo/local-build.json"
        sdk = Path(json.loads(cfg.read_text(encoding="utf-8"))["sdk"])
    target = args.output.resolve()
    if target.exists():
        raise FileExistsError("Use a new empty destination for this kit.")
    target.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=target.parent, prefix=".sdk-") as tmp:
        stage = Path(tmp) / "portable"
        stage.mkdir()
        assemble(sdk, stage)
        stage.rename(target)
    print(target)


if __name__ == "__main__":
    main()
