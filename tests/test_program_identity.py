"""Verify shader program identity when guest memory is recycled between frames."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class ProgramIdentityTests(unittest.TestCase):
    def test_shader_program_identity(self):
        ww = Path(
            os.environ.get(
                "NEXO_REFERENCE",
                Path.home() / "development/OunceWakerHD",
            )
        )
        host_bin = os.environ.get("COFFEEPORT_HOST_BIN")
        host = (
            Path(host_bin) / "clang++.exe"
            if host_bin
            else next(
                (ww.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"),
                None,
            )
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler, "Host C++ compiler required for shader validation")
        cpp = (ROOT / "native/src/gfx/deko/shaders_dk.cpp").read_text(encoding="utf-8")
        # Compile the actual validation path in isolation from the console SDK.
        first = cpp.index("struct ProgramHash {")
        block = cpp[
            first : cpp.index("std::unordered_map<uint64_t, ProgramHash>", first)
        ]
        block += cpp[
            cpp.index("uint64_t hash_bytes(") : cpp.index("uint64_t program_hash(")
        ]
        with tempfile.TemporaryDirectory() as work:
            temp = Path(work)
            (temp / "program_identity.inc").write_text(block, encoding="utf-8")
            exe = temp / "identity.exe"
            subprocess.run(
                [
                    compiler,
                    "-std=c++20",
                    "-O2",
                    "-static",
                    "-I",
                    temp,
                    ROOT / "native/tests/check_program_identity.cpp",
                    "-o",
                    exe,
                ],
                cwd=work,
                check=True,
                timeout=60,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=10)
