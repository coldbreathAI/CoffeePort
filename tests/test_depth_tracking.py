"""Exercise Deko's draw bookkeeping with guest depth state and aliased surfaces."""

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


class DepthTrackingTests(unittest.TestCase):
    def test_depth_prepass_then_read_only_material(self):
        source = ROOT / "native/src/gfx/deko"
        host = next((WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None)
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler, "Host C++ compiler required for draw tracking tests")
        vendor = WW / "runtime/third_party"
        cemu = vendor / "cemu"
        draw = (source / "draw.cpp").read_text(encoding="utf-8")
        surfaces = (source / "dk_surfaces.h").read_text(encoding="utf-8")

        def part(text, start, end):
            begin = text.index(start)
            return text[begin : text.index(end, begin)] + "\n"

        # Exercise the actual pre-draw write decision, post-draw tracking and
        # alias ordering, without issuing any console GPU commands.
        with tempfile.TemporaryDirectory() as work:
            temp = Path(work)
            (temp / "write.inc").write_text(
                part(surfaces, "inline void note_write(", "// Color surfaces")
                + part(surfaces, "inline void mark_gpu_written(", "// s is read")
                + part(draw, "struct TextureCacheEntry {", "// The ufBlock ("),
                encoding="utf-8",
            )
            (temp / "draw.inc").write_text(
                part(draw, "g_drawSamplesBoundDepth = false;\n    {", "sync_draw_begin();")
                + part(draw, "auto tally = ", "const uint32_t drawIndex ="),
                encoding="utf-8",
            )
            exe = temp / "depth-test.exe"
            subprocess.run(
                [
                    compiler, "-std=c++20", "-static", "-O1", "-fno-strict-aliasing",
                    "-include", cemu / "cemu_shim.h",
                    *(arg for d in (temp, cemu, cemu / "Cafe", vendor / "fmt/include") for arg in ("-I", d)),
                    ROOT / "native/tests/check_depth_tracking.cpp", "-o", exe,
                ],
                cwd=work, check=True, timeout=60,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=10)
