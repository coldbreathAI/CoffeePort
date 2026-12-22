"""Check peripheral failure paths with synthetic guest memory and no devices."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests.test_community_services import ROOT, WW


class PeripheralServices(unittest.TestCase):
    def test_disconnected_devices(self):
        host = next(
            (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler, "Host C++ compiler required for Cafe device services")
        native = ROOT / "native"
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "peripherals.exe"
            ppc = (native / "include/ppc.h").read_text("utf-8")
            anchor = "typedef struct Cpu {"
            self.assertIn(anchor, ppc)
            exe.with_name("ppc.h").write_text(
                ppc.replace(
                    anchor,
                    "#undef PPC_MEM_BASE\n"
                    "alignas(8) static uint8_t test_base[0x11000];\n"
                    "#define PPC_MEM_BASE test_base\n" + anchor,
                ),
                encoding="utf-8",
            )
            subprocess.run(
                [
                    compiler,
                    "-std=c++20",
                    "-O2",
                    "-static",
                    "-pthread",
                    "-I",
                    work,
                    "-I",
                    native / "src",
                    native / "tests/check_peripheral_services.cpp",
                    "-o",
                    exe,
                ],
                cwd=work,
                check=True,
                timeout=60,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=15)
