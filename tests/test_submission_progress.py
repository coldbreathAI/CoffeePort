"""Use the real CPU-only renderer callbacks with synthetic draw workloads."""

import io
import os
import shutil
import subprocess
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path

from native.test import smoke_auto


class SubmissionProgress(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        work = tempfile.TemporaryDirectory()
        cls.addClassCleanup(work.cleanup)
        tmp = Path(work.name)
        native = Path(__file__).resolve().parents[1] / "native"
        ref = Path(
            os.environ.get(
                "NEXO_REFERENCE",
                Path.home() / "development/OunceWakerHD",
            )
        )
        host_bin = os.environ.get("COFFEEPORT_HOST_BIN")
        compiler = (
            (
                Path(host_bin) / "clang++.exe"
                if host_bin
                else next(
                    (ref.parent / "Switch2-SDK/host").glob(
                        "llvm-mingw-*/bin/clang++.exe"
                    ),
                    None,
                )
            )
            or shutil.which("clang++")
            or shutil.which("g++")
        )
        if not compiler:
            raise RuntimeError("Host C++ compiler required for submission tests")
        driver = tmp / "driver.cpp"
        driver.write_text(
            """
#include "gfx/renderer.h"
#include <cstdio>
int main() {
    const auto& b = *render::g_backend;
    unsigned n;
    while (std::scanf("%u", &n) == 1) {
        for (unsigned i = 0; i < n; ++i) b.draw(nullptr, 0, 0, 0, 0, 0, 1);
        b.copy_to_scan(0, 1);
        b.copy_to_scan(0, 2);
        b.swap();
    }
    return 97; // the test renderer must stop the run at 1800 swaps
}
""",
            encoding="utf-8",
        )
        cls.exe = tmp / "submission.exe"
        subprocess.run(
            [
                compiler,
                "-std=c++20",
                "-static",
                "-DNEXO_TEST_SWAPS=1800",
                "-I",
                native / "src",
                driver,
                native / "test/null_render.cpp",
                "-o",
                cls.exe,
            ],
            check=True,
            timeout=60,
            cwd=tmp,
        )

    def simulate(self, draws):
        return subprocess.run(
            [self.exe],
            input=" ".join(map(str, draws)),
            text=True,
            capture_output=True,
            check=True,
            timeout=10,
        ).stderr

    def test_constant_draws_do_not_prove_progress(self):
        # 7,170 draws and both scan targets look healthy in cumulative reports.
        text = self.simulate([2] * 15 + [4] * 1785)
        self.assertIn("swaps=1800 draws=7170 TV=1800 DRC=1800", text)
        self.assertIn("first=2 last=4 changes=1 longest=1785", text)
        out = io.StringIO()
        with redirect_stdout(out):
            smoke_auto.check_submissions(text, 1800)
            with self.assertRaises(SystemExit) as exc:
                smoke_auto.check_submissions(text, 1800, require_progress=True)
        self.assertEqual(exc.exception.code, 3)
        self.assertIn("INDETERMINATE", out.getvalue())

    def test_variation_between_printed_samples(self):
        # Identical 60-frame totals, different counts on every frame.
        text = self.simulate([1, 7] * 900)
        self.assertIn("first=1 last=7 changes=1799 longest=1", text)
        with redirect_stdout(io.StringIO()):
            smoke_auto.check_submissions(text, 1800, require_progress=True)

    def test_longest_run_can_end_before_final_swap(self):
        text = self.simulate([0] * 900 + [5, 6] * 450)
        self.assertIn("first=0 last=6 changes=900 longest=900", text)
        with redirect_stdout(io.StringIO()), self.assertRaises(SystemExit) as exc:
            smoke_auto.check_submissions(text, 1800, require_progress=True)
        self.assertEqual(exc.exception.code, 3)

    def test_launch_failures_still_fail(self):
        text = self.simulate([1, 7] * 900)
        for invalid in (
            "",
            "FATAL: launch\n" + text,
            text.replace("swaps=1800", "swaps=1799"),
        ):
            with self.assertRaises(SystemExit) as exc:
                smoke_auto.check_submissions(invalid, 1800)
            self.assertNotEqual(exc.exception.code, 3)
