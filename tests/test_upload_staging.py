"""Run the actual console staging allocator and texture upload path with mock GPU fences."""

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


class UploadStagingTests(unittest.TestCase):
    def test_transition_uploads_and_fences(self):
        source = ROOT / "native/src/gfx/deko"
        host = next(
            (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler, "Host C++ compiler required for texture staging tests")
        code = (source / "surfaces.cpp").read_text(encoding="utf-8")
        upload = (source / "guest_upload.h").read_text(encoding="utf-8")

        def part(text, start, end):
            begin = text.index(start)
            return text[begin : text.index(end, begin)] + "\n"

        with tempfile.TemporaryDirectory() as work:
            temp = Path(work)
            (temp / "staging.inc").write_text(
                part(code, "uint64_t recording()", "bool env_flag(")
                + part(code, "constexpr uint32_t kStagingSize", "// The copy and 2D engines"),
                encoding="utf-8",
            )
            (temp / "upload.inc").write_text(
                "namespace guest_texture {\n"
                + part(upload, "inline void discard(", "// Called only")
                + "}\n"
                + part(code, "void upload_surface(Surface* s)", "// dk_capture.h: level 0"),
                encoding="utf-8",
            )
            exe = temp / "staging-test.exe"
            subprocess.run(
                [
                    compiler,
                    "-std=c++20",
                    "-static",
                    "-O1",
                    "-I",
                    temp,
                    ROOT / "native/tests/check_upload_staging.cpp",
                    "-o",
                    exe,
                ],
                cwd=temp,
                check=True,
                timeout=60,
            )
            subprocess.run([exe], cwd=temp, check=True, timeout=30)
