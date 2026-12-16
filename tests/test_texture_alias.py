"""Deko sampling must follow the latest GPU writer of a shared float texture."""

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


class TextureAliasTests(unittest.TestCase):
    def test_latest_float32_write(self):
        source = ROOT / "native/src/gfx/deko"
        host = next(
            (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler, "Host C++ compiler required for texture selection")
        header = (source / "dk_surfaces.h").read_text(encoding="utf-8")
        code = (source / "surfaces.cpp").read_text(encoding="utf-8")

        def part(text, start, end):
            begin = text.index(start)
            return text[begin : text.index(end, begin)] + "\n"

        # Exercise the actual lookup up to the point where a new console image
        # would be allocated. Existing images are the only legal answers here.
        with tempfile.TemporaryDirectory() as work:
            temp = Path(work)
            (temp / "texture_lookup.inc").write_text(
                part(header, "struct SurfaceDesc {", "// a DkImage in the image heap")
                + part(header, "struct Surface {", "// every surface, by address")
                + part(header, "struct SurfaceSet {", "extern SurfaceSet S;")
                + "SurfaceSet S;\n"
                + part(header, "inline void note_write(", "// Color surfaces")
                + part(
                    header,
                    "inline bool srgb_twins(",
                    "Surface* find_or_create_surface(",
                )
                + part(
                    code,
                    "bool same_upload_layout(",
                    "    auto s = std::make_unique<Surface>();",
                )
                + "    return nullptr;\n}\n",
                encoding="utf-8",
            )
            exe = temp / "alias-test.exe"
            subprocess.run(
                [
                    compiler,
                    "-std=c++20",
                    "-static",
                    "-O1",
                    "-I",
                    temp,
                    ROOT / "native/tests/check_texture_alias.cpp",
                    "-o",
                    exe,
                ],
                cwd=temp,
                check=True,
                timeout=60,
            )
            subprocess.run([exe], cwd=temp, check=True, timeout=10)
