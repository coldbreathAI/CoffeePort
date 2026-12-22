"""Use the actual DMA services, guest endian helpers and Latte surface calculator."""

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


class DmaServicesTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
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
            raise RuntimeError("Host C++ compiler required for DMA tests")
        vendor = WW / "runtime/third_party"
        cemu = vendor / "cemu"
        addr = cemu / "Cafe/HW/Latte/LatteAddrLib"
        inc = (source, WW / "runtime/include", cemu, cemu / "Cafe", addr, vendor / "fmt/include")
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        work = Path(temp.name)
        cls.exe = work / "dma-test.exe"
        subprocess.run(
            [
                compiler,
                "-std=c++20",
                "-static",
                "-O1",
                "-pthread",
                "-DNEXO_GENERIC=1",
                "-fno-strict-aliasing",
                "-include",
                cemu / "cemu_shim.h",
                *(arg for d in inc for arg in ("-I", d)),
                ROOT / "native/tests/check_dma_services.cpp",
                cemu / "gx2_surface_calc.cpp",
                cemu / "gx2_texture_regs.cpp",
                addr / "LatteAddrLib.cpp",
                addr / "LatteAddrLib_Coord.cpp",
                "-o",
                cls.exe,
            ],
            cwd=work,
            check=True,
            timeout=120,
        )

    def test_copy_and_semaphores(self):
        subprocess.run([self.exe], cwd=self.exe.parent, check=True, timeout=15)

    def test_streaming_residency(self):
        subprocess.run([self.exe, "stream"], cwd=self.exe.parent, check=True, timeout=15)

    def test_device_state_shader_patches_and_predication(self):
        subprocess.run([self.exe, "device"], cwd=self.exe.parent, check=True, timeout=15)
