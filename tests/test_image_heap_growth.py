"""Use the production image allocator with virtual GPU blocks."""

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


class ImageHeapGrowth(unittest.TestCase):
    def test_burst_budget_and_reclamation(self):
        source = ROOT / "native/src/gfx/deko"
        host = next(
            (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler)
        code = (source / "memory.cpp").read_text(encoding="utf-8")
        header = (source / "dk.h").read_text(encoding="utf-8")

        def part(text, start, end):
            begin = text.index(start)
            return text[begin : text.index(end, begin)] + "\n"

        with tempfile.TemporaryDirectory() as work:
            temp = Path(work)
            (temp / "allocator.inc").write_text(
                part(
                    header,
                    "constexpr uint32_t kImageChunkSize =",
                    "constexpr uint32_t kCodeSize",
                )
                + part(header, "struct ImageAlloc {", "void memory_init();")
                + part(header, "struct ImageHeapFigures {", "// WWHD_DK_IMAGE_TRACE=")
                + part(code, "constexpr uint32_t align_up(", "// ---- per-frame slots")
                + part(code, "struct Chunk {", "}  // namespace")
                + part(code, "ImageAlloc image_alloc(", "void image_free_later(")
                + part(
                    code,
                    "ImageHeapFigures image_heap_figures() {",
                    "void image_trace_flush(",
                ),
                encoding="utf-8",
            )
            exe = temp / "heap-test.exe"
            subprocess.run(
                [
                    compiler,
                    "-std=c++20",
                    "-static",
                    "-O1",
                    "-I",
                    temp,
                    ROOT / "native/tests/check_image_heap_growth.cpp",
                    "-o",
                    exe,
                ],
                cwd=temp,
                check=True,
                timeout=60,
            )
            env = dict(os.environ)
            env.pop("WWHD_DK_IMAGE_CHUNKS_MAX", None)
            subprocess.run([exe], cwd=temp, env=env, check=True, timeout=10)
            env["WWHD_DK_IMAGE_CHUNKS_MAX"] = "3"
            subprocess.run([exe, "limited"], cwd=temp, env=env, check=True, timeout=10)
