"""Build the decoder-only Cisco OpenH264 static library and optional combined Switch object."""

import argparse
import concurrent.futures
import hashlib
import shutil
import subprocess
import tarfile
import tempfile
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent
VERSION = "2.7.0"
URL = f"https://codeload.github.com/cisco/openh264/tar.gz/refs/tags/v{VERSION}"
ARCHIVE_HASH = "5178775c8b440073e70920e97d195efff721c0e56d0a78cc82c919e95d54924d"


def prepare(archive, dest, switch):
    if not archive.is_file():
        archive.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=archive.parent) as tmp:
            incoming = Path(tmp) / "download.tgz"
            with (
                urllib.request.urlopen(URL, timeout=90) as s,
                incoming.open("xb") as out,
            ):
                shutil.copyfileobj(s, out)
            with incoming.open("rb") as f:
                if hashlib.file_digest(f, "sha256").hexdigest() != ARCHIVE_HASH:
                    raise ValueError("Unexpected OpenH264 download")
            incoming.replace(archive)
    with archive.open("rb") as f:
        if hashlib.file_digest(f, "sha256").hexdigest() != ARCHIVE_HASH:
            raise ValueError("Unexpected OpenH264 archive")
    extracted = []
    with tarfile.open(archive, "r:gz") as src:
        for m in src:
            if not m.isfile():
                continue
            name = m.name.removeprefix(f"openh264-{VERSION}/")
            if name == "LICENSE":
                name = "OpenH264-LICENSE.txt"
            elif not name.startswith(("codec/common/", "codec/api/", "codec/decoder/")):
                continue
            path = dest / name
            if not path.resolve().is_relative_to(dest):
                raise ValueError("Invalid archive path")
            path.parent.mkdir(parents=True, exist_ok=True)
            data = src.extractfile(m).read()
            if switch and name == "codec/common/src/WelsThreadLib.cpp":
                # Horizon provides POSIX threads but no BSD sysctl and no
                # scheduler policy override. Only decode on the caller thread.
                data = data.replace(b"#include <sys/sysctl.h>", b"")
                data = data.replace(
                    b"&& !defined(__Fuchsia__)",
                    b"&& !defined(__Fuchsia__) && !defined(__SWITCH__)",
                )
                data = data.replace(
                    b"#elif defined(__Fuchsia__)",
                    b"#elif defined(__SWITCH__)\n  pInfo->ProcessorCount = 1;\n  return WELS_THREAD_ERROR_OK;\n#elif defined(__Fuchsia__)",
                )
            path.write_bytes(data)
            extracted.append(path)
    return extracted


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target", choices=("linux", "switch", "arm-linux"))
    parser.add_argument("output", type=Path)
    parser.add_argument("--archive", type=Path)
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument(
        "--adapter",
        action="store_true",
        help="Link nexo_offline.o with the built library",
    )
    parser.add_argument(
        "--reuse", action="store_true", help="Reuse a previously built libopenh264.a"
    )
    opts = parser.parse_args()
    out = opts.output.resolve()
    out.mkdir(exist_ok=True, parents=True)
    switch = opts.target == "switch"
    arm = opts.target != "linux"
    if switch:
        from port import PFX, params

        prefix = PFX
        compiler = prefix + "g++.exe"
        archive_tool = prefix + "ar.exe"
        base = [
            "-D__SWITCH__",
            "-D__SWITCH2__",
            "-mtp=soft",
            "-ftls-model=local-exec",
            "-march=armv8-a+crc+crypto",
            "-mtune=cortex-a57",
        ]
    else:
        prefix = "aarch64-linux-gnu-" if arm else ""
        compiler = prefix + "g++"
        archive_tool = prefix + "ar"
        base = ["-pthread"]
    inc = [
        "-Icodec/api",
        "-Icodec/api/wels",
        "-Icodec/common/inc",
        "-Icodec/decoder/core/inc",
        "-Icodec/decoder/plus/inc",
        "-Icodec/common/arm64",
    ]
    flags = base + [
        "-O3",
        "-fPIC",
        "-ffunction-sections",
        "-fdata-sections",
        "-fno-strict-aliasing",
        "-fvisibility=hidden",
        "-fwrapv",
        "-DNDEBUG",
        f'-DGENERATED_VERSION_STR="{VERSION}"',
    ]
    if arm:
        flags.append("-DHAVE_NEON_AARCH64")
    version = out / "codec/api/wels/codec_ver.h"
    reusable = (
        opts.reuse
        and (out / "libopenh264.a").is_file()
        and (out / "OpenH264-LICENSE.txt").is_file()
        and version.is_file()
        and f"version:{VERSION}." in version.read_text()
    )
    if not reusable:
        extracted = prepare(opts.archive or out / "source.tgz", out, switch)
        files = []
        for pattern in [
            "common/src/*.cpp",
            "decoder/core/src/*.cpp",
            "decoder/plus/src/*.cpp",
        ]:
            files += [
                p
                for p in extracted
                if p.match("codec/" + pattern)
                and p.stem not in ("WelsThreadPool", "WelsThread", "WelsTaskThread")
            ]
        if arm:
            files += [
                p
                for p in extracted
                if p.match("codec/common/arm64/*_neon.S")
                or p.match("codec/decoder/core/arm64/*_neon.S")
            ]

        def compile_one(source):
            name = source.stem + ".o"
            language = ["-std=gnu++17"] if source.suffix == ".cpp" else []
            proc = subprocess.run(
                [
                    compiler,
                    *flags,
                    *language,
                    *inc,
                    "-c",
                    source.relative_to(out).as_posix(),
                    "-o",
                    name,
                ],
                check=False,
                cwd=out,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
            )
            (out / (name + ".log")).write_bytes(proc.stdout)
            if proc.returncode:
                raise RuntimeError(
                    source.name + " " + proc.stdout.decode(errors="replace")[-2000:]
                )
            return name

        with concurrent.futures.ThreadPoolExecutor(opts.jobs) as pool:
            objects = list(pool.map(compile_one, sorted(files)))
        with tempfile.TemporaryDirectory(dir=out) as tmp:
            lib = Path(tmp) / "libopenh264.a"
            subprocess.run([archive_tool, "rcs", lib, *objects], cwd=out, check=True)
            lib.replace(out / lib.name)
        print(
            f"Built {opts.target} library from {len(objects)} files in {out}",
            flush=True,
        )
    if opts.adapter:
        options = (
            params()
            if switch
            else [
                compiler,
                *base,
                "-std=gnu++20",
                "-O2",
                "-fPIC",
                "-I" + str(ROOT / "include"),
            ]
        )
        subprocess.run(
            [
                *options,
                "-DNEXO_GENERIC=1",
                "-DNEXO_OPENH264=1",
                "-Icodec/api",
                "-c",
                str(ROOT / "src/nexo_offline.cpp"),
                "-o",
                "adapter.o",
            ],
            cwd=out,
            check=True,
        )
        subprocess.run(
            [
                compiler,
                "-nostdlib",
                "-r",
                "adapter.o",
                "libopenh264.a",
                "-o",
                "nexo_offline.o",
            ],
            cwd=out,
            check=True,
        )
        print(f"Built {out / 'nexo_offline.o'}", flush=True)


if __name__ == "__main__":
    main()
