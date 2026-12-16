"""Verify the Switch 2 vertex-binding helper with the local SDK and host C++."""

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
SDK = WW.parent / "Switch2-SDK"


class VertexCommandTests(unittest.TestCase):
    def test_command_boundaries(self):
        source = ROOT / "native/src"
        host = next((SDK / "host").glob("llvm-mingw-*/bin/clang++.exe"), None)
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler, "Host C++ compiler required for the command test")
        draw = (source / "gfx/deko/draw.cpp").read_text(encoding="utf-8")
        self.assertIn("bind_vertex_run(R.cmd, first, e, n)", draw)
        self.assertNotIn("dkCmdBufBindVtxBuffers(", draw)
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "check-vertex.exe"
            command = [
                compiler,
                "-std=c++17",
                "-O2",
                "-static",
                "-I",
                source,
                "-I",
                WW / "cmake/switch2/include",
                "-I",
                SDK / "msys64/opt/devkitpro/libounce/include",
                ROOT / "native/tests/check_vertex_commands.cpp",
                "-o",
                exe,
            ]
            subprocess.run(command, cwd=work, check=True, timeout=60)
            subprocess.run([exe], cwd=work, check=True, timeout=10)
