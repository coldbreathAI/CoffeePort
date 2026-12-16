"""Verify offline session selection against the actual metrics writer."""

import json
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests.test_community_services import ROOT, WW

MAIN = r"""
#include "reports.h"
#include "coffee_metrics.h"
#include <cassert>
int main(int argc, char**) {
    if (argc>1) {
        using namespace coffee_metrics;
        assert(coffee_reports::latest("./").file.empty());
        start("v3","a\"b\n","test",9,[]()->uint64_t{return 4000000009;},
              []()->uint64_t{return 3u<<20;});
        ready(1500000009,11,1000,10,20);
        frame(1600000009,10,20,11);
        frame(1625000009,10+(1u<<20),20+(3u<<19),18);
        frame(1725000009,10+(1u<<20),20+(3u<<19),18);
        unresolved(false);unresolved(true);unresolved(true);
        finish();
    }
    auto r=coffee_reports::latest("./");
    if (r.file.empty()) return 0;
    std::printf("%s %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g\n",
        r.file.c_str(),r.mean,r.low,r.p95,r.p99,r.spikes,r.seconds,r.peak,r.sd,
        r.ram,r.compiled,r.prepared,r.load,r.missing);
}
"""


class LauncherReports(unittest.TestCase):
    def test_latest(self):
        host = next((WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None)
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler)
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "reports.cpp"
            path.write_text(MAIN, encoding="utf-8")
            exe = path.with_suffix(".exe")
            subprocess.run(
                [compiler, "-std=c++20", "-static", "-pthread", "-I", ROOT / "native/src",
                 "-I", ROOT / "native/launcher", path, "-o", exe],
                cwd=work, check=True, timeout=60,
            )

            def read(*args):
                result = subprocess.run(
                    [exe, *args], cwd=work, check=True, timeout=15, capture_output=True, text=True
                )
                return result.stdout.strip()

            def put(name, content, timestamp):
                output = Path(work) / "logs" / name
                output.write_text(content, encoding="utf-8")
                os.utime(output, (timestamp, timestamp))
                return output

            expected = "metrics-9-0.json 16 10 100 100 1 4 3 1 1.5 7 11 1.5 1"
            self.assertEqual(read("write"), expected)
            source = Path(work) / "logs/metrics-9-0.json"
            raw = source.read_text(encoding="utf-8")
            os.utime(source, (1600000000, 1600000000))
            # Truncation, invalid syntax, duplicate fields, nonfinite values,
            # invalid nested shapes, partial groups and misleading filenames.
            bad = [raw[:-4], raw+"extra", raw.replace('"mean_fps":16', '"mean_fps":16,"mean_fps":1'),
                   raw.replace('"mean_fps":16', '"mean_fps":1e9999'),
                   raw.replace('"functions":1', '"functions":1.5'),
                   raw.replace('"sd_bytes":', '"fake":'),
                   raw.replace('"load_ns":1500000000,', ''),
                   raw.replace('"frame_intervals":2', '"frame_intervals":-2'),
                   raw.replace('"game_sd_bytes":1048576', '"game_sd_bytes":18446744073709551616'),
                   raw+" "*32768]
            self.assertNotIn(raw, bad)
            for i, data in enumerate(bad):
                put(f"metrics-42-{i}.json", data, 1700000000)
            put("metrics-fake-0.json", raw, 1700000000)
            self.assertEqual(read(), expected)
            source.unlink()
            self.assertEqual(read(), "")
            old = {
                "profile": 'ignored "mean_fps":9999', "version": "0.4.20", "mode": "quick",
                "memory_bytes": None, "frame_intervals": 0, "mean_fps": None,
                "low_1pct_fps_estimate": None, "spikes_over_50ms": 0, "spikes": [],
            }
            put("metrics-100-0.json", raw, 1600000000)
            put("metrics-1-0.json", json.dumps(old), 1600000100)
            self.assertEqual(read(), "metrics-1-0.json -1 -1 -1 -1 0 -1 -1 -1 -1 -1 -1 -1 -1")
            put("metrics-1-9.json", json.dumps(old), 1600000100)
            put("metrics-1-10.json", raw, 1600000100)
            self.assertEqual(read(), expected.replace("metrics-9-0", "metrics-1-10"))
