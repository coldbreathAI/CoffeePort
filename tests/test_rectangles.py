"""Verify the rectangle shader on synthetic coordinates and all compiled variants."""

import itertools
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from native import rectangle_shader

ROOT = Path(__file__).resolve().parents[1]


def expand(pts):
    def score(i):
        p, a, b = pts[i], pts[(i + 1) % 3], pts[(i + 2) % 3]
        return abs(sum((a[j] - p[j]) * (b[j] - p[j]) for j in (0, 1)))

    i = min(range(3), key=score)
    p, a, b = pts[i], pts[(i + 1) % 3], pts[(i + 2) % 3]
    return p, a, b, tuple(x + y - z for x, y, z in zip(a, b, p, strict=True))


class Rectangles(unittest.TestCase):
    def test_strip(self):
        for size in [(1920, 1080), (1, 8192), (64, 1)]:
            rect = [
                (x * size[0], y * size[1], x, 1 - y, 0.25, 1)
                for x, y in itertools.product(range(2), repeat=2)
            ]
            for tri in itertools.permutations(rect, 3):
                strip = expand(tri)
                self.assertEqual(set(strip), set(rect))
                self.assertNotEqual(strip[1][0], strip[2][0])
                self.assertNotEqual(strip[1][1], strip[2][1])
        for bad in (-1, 32, 63):
            with self.assertRaises(ValueError):
                rectangle_shader.source(bad)

    def test_perspective(self):
        for slots in (0, 1, 31):
            src = rectangle_shader.source(slots)
            self.assertIn("p.w == 0.0", src)
            self.assertIn("if (invW == 0.0) return", src)
            self.assertIn("a.xyz/a.w + b.xyz/b.w - o.xyz/o.w", src)
        # A screen-aligned rectangle whose reciprocal depth varies with x and y.
        corners = [(x, y, 0.25, 1 + x + 2 * y, x + y) for x, y in itertools.product(range(2), repeat=2)]
        for tri in itertools.permutations(corners, 3):
            p, a, b, d = expand(tri)
            w = 1 / (a[3] + b[3] - p[3])
            projected = tuple((x + y - z) * w for x, y, z in zip(a, b, p, strict=True))
            self.assertEqual(projected[3], 1)
            self.assertIn(d, corners)
            for i in (0, 1, 2, 4):
                self.assertAlmostEqual(projected[i] / w, d[i])

    def test_stages(self):
        ref = Path(
            os.environ.get("NEXO_REFERENCE", Path.home() / "development/OunceWakerHD")
        )
        sdk = ref.parent / "Switch2-SDK"
        compiler = next(
            (sdk / "host").glob("llvm-mingw-*/bin/clang++.exe"), None
        ) or shutil.which("g++")
        tool = sdk / "msys64/opt/devkitpro/tools/bin/uam2.exe"
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            header = rectangle_shader.prepare(out, tool)
            self.assertEqual(header, rectangle_shader.prepare(out, tool))
            exe = out / "check.exe"
            subprocess.run(
                [
                    compiler,
                    "-std=c++20",
                    "-static",
                    "-I",
                    ROOT / "native/src",
                    "-I",
                    out,
                    ROOT / "native/tests/check_rectangles.cpp",
                    "-o",
                    exe,
                ],
                check=True,
                timeout=60,
            )
            subprocess.run([exe], check=True, timeout=10)
