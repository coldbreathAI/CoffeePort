"""Verify driver diagnostics without a game or a running console."""

import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
NAME = "_ZN2dk6detail10RaiseErrorE8DkResult"


class DriverAbortTests(unittest.TestCase):
    def test_release_archive_redirects_real_memory_block_failure(self):
        # The production builder verifies the AArch64 call relocations for
        # both SDKs. Run in a child to isolate the toolchain environment.
        with tempfile.TemporaryDirectory() as work:
            result = subprocess.run(
                [
                    sys.executable,
                    "-B",
                    "-c",
                    (
                        "import gpu_report, sys\n"
                        "flags = ['-Wl,--start-group', '@SDK@/' + gpu_report.LIB, '-Wl,--end-group']\n"
                        "gpu_report.add(sys.argv[1], flags)\n"
                        "print(*flags, sep='\\n')"
                    ),
                    work,
                ],
                cwd=ROOT / "native",
                check=True,
                stdout=subprocess.PIPE,
                text=True,
                timeout=120,
            )
            self.assertEqual(
                result.stdout.splitlines()[:3],
                [
                    "-Wl,--wrap=" + NAME,
                    "@KIT@/coffee_gpu_report.o",
                    "-Wl,--start-group",
                ],
            )
            data = (Path(work) / "coffee_gpu_report.o").read_bytes()
            self.assertIn(b"[gpu] driver abort result=%u", data)

    def test_forward_result_and_flush_message_before_termination(self):
        reference = Path(
            os.environ.get(
                "NEXO_REFERENCE",
                Path.home() / "development/OunceWakerHD",
            )
        )
        host = next(
            (reference.parent / "Switch2-SDK/host").glob(
                "llvm-mingw-*/bin/clang++.exe"
            ),
            None,
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler)
        path = ROOT / "native/src/gfx/deko/coffee_gpu_report.cpp"
        body = path.read_text("utf8")
        start = body.index('extern "C" [[noreturn]] void __real_' + NAME)
        source = (
            "#include <cstdio>\n#include <cstdlib>\nusing DkResult = unsigned;\n"
            + body[start:]
            + f"""
extern "C" [[noreturn]] void __real_{NAME}(DkResult result) {{
    std::_Exit(result);
}}
int main(int argc, char **argv) {{
    if (argc != 2) return 80;
    setvbuf(stderr, nullptr, _IOFBF, 4096);
    __wrap_{NAME}(unsigned(std::atoi(argv[1])));
}}
"""
        )
        with tempfile.TemporaryDirectory() as work:
            src = Path(work) / "test.cpp"
            exe = Path(work) / "test.exe"
            src.write_text(source, encoding="utf8")
            subprocess.run(
                [compiler, "-std=c++17", src, "-o", exe], check=True, timeout=90
            )
            for value in (1, 2, 3, 7, 9):
                result = subprocess.run(
                    [exe, str(value)],
                    check=False,
                    capture_output=True,
                    text=True,
                    timeout=10,
                )
                self.assertEqual(result.returncode, value)
                self.assertEqual(result.stderr, f"[gpu] driver abort result={value}\n")
