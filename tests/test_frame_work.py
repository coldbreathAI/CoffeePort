"""Host regressions for GX2 queue order and the actual deko index converters."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

NATIVE = Path(__file__).resolve().parents[1] / "native"
SRC = NATIVE / "src"


def extract(work):
    draw = (SRC / "gfx/deko/draw.cpp").read_text(encoding="utf-8")
    a = draw.index("template <int Type> inline uint32_t read_index")
    b = draw.index("template <int Type> IndexList convert_typed", a)
    c = draw.index("// ---- P4 counters", b)
    # Compile the untouched vector path as a second function in the same TU.
    legacy = draw[b:c].replace("convert_typed", "reference")
    (work / "indices.inc").write_text(
        draw[a:c] + "\n#undef NEXO_GENERIC\n" + legacy + "\n#define NEXO_GENERIC 1\n",
        encoding="utf-8",
    )
    gx = (SRC / "gx2/gx2_core.cpp").read_text(encoding="utf-8")
    a = gx.index("namespace {", gx.index("// Staged commands ("))
    b = gx.index("// block the game thread", a)
    (work / "commands.inc").write_text(gx[a:b], encoding="utf-8")


class FrameWork(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ww = Path(
            os.environ.get(
                "NEXO_REFERENCE",
                Path.home() / "development/OunceWakerHD",
            )
        )
        host = next(
            (ww.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        if not compiler:
            raise RuntimeError("Host C++ compiler required for frame tests")
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        work = Path(temp.name)
        extract(work)
        cls.exe = work / "frame.exe"
        subprocess.run(
            [
                compiler,
                "-std=c++20",
                "-O2",
                "-static",
                "-pthread",
                "-I",
                SRC,
                "-I",
                work,
                NATIVE / "tests/check_frame_work.cpp",
                "-o",
                cls.exe,
            ],
            cwd=work,
            check=True,
            timeout=90,
        )

    def run_case(self, mode, **settings):
        env = {k: v for k, v in os.environ.items() if not k.startswith("WWHD_GX2_")}
        subprocess.run([self.exe, mode], check=True, timeout=45, env=env | settings)

    def test_linear_index_stream(self):
        self.run_case("indices")

    def test_queue_order(self):
        self.run_case("queue")
        self.run_case("queue", WWHD_GX2_COALESCE="0")
        self.run_case("direct", WWHD_GX2_STAGING="0")
