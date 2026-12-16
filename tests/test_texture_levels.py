"""Exercise Deko's real per-level address map and detiler on the host."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WW = Path(
    os.environ.get(
        "NEXO_REFERENCE", Path.home() / "development/OunceWakerHD"
    )
)


def build_decoder(temp, driver):
    source = ROOT / "native/src"
    host_bin = os.environ.get("COFFEEPORT_HOST_BIN")
    host = (
        Path(host_bin) / "clang++.exe"
        if host_bin
        else next(
            (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
    )
    compiler = host or shutil.which("clang++") or shutil.which("g++")
    if not compiler:
        raise RuntimeError("Host C++ compiler required for texture-level tests")
    vendor = WW / "runtime/third_party"
    cemu = vendor / "cemu"
    addr = cemu / "Cafe/HW/Latte/LatteAddrLib"
    cpp = (source / "gfx/deko/surfaces.cpp").read_text(encoding="utf-8")

    def section(start, end):
        first = cpp.index(start)
        return cpp[first : cpp.index(end, first)] + "\n"

    # Keep console-only commands out of the host build. Use the same code for
    # guest address resolution, block decoding and CPU surface reuse.
    code = (
        section("struct GuestLayout {", "uint64_t next_write_seq()")
        + section("GuestLayout& layout(", "using guest_texture::fnv")
        + section("uint64_t sparse_hash(", "// the host size of one level")
        + section("struct LevelGeom {", "uint32_t level_address(")
        + section("bool same_upload_layout(", "Surface* find_or_create_surface(")
    )
    (temp / "texture_methods.inc").write_text(code, encoding="utf-8")
    exe = temp / "texture-test.exe"
    inc = (temp, source, cemu, cemu / "Cafe", addr, vendor / "fmt/include")
    subprocess.run(
        [
            compiler,
            "-std=c++20",
            "-static",
            "-O1",
            "-fno-strict-aliasing",
            "-include",
            cemu / "cemu_shim.h",
            *(arg for d in inc for arg in ("-I", d)),
            driver,
            addr / "LatteAddrLib.cpp",
            addr / "LatteAddrLib_Coord.cpp",
            "-o",
            exe,
        ],
        cwd=temp,
        check=True,
        timeout=120,
    )
    return exe


class TextureLevelTests(unittest.TestCase):
    def test_swizzled_texture_upload(self):
        with tempfile.TemporaryDirectory() as work:
            exe = build_decoder(
                Path(work), ROOT / "native/tests/check_texture_levels.cpp"
            )
            for enabled in ("0", "1"):
                subprocess.run(
                    [exe],
                    cwd=work,
                    env=dict(os.environ, WWHD_DK_FAST_DETILE=enabled),
                    check=True,
                    timeout=15,
                )
