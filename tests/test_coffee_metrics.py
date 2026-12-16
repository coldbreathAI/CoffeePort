import json
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests.test_community_services import ROOT, WW

MAIN = r"""
#include "coffee_metrics.h"
using namespace coffee_metrics;
int main() {
    start("v1","a\"b\n","fast",0);
    ready(100,5,3000);
    uint64_t t=100;
    frame(t,0,0,0);
    for (int i=0;i<98;i++) frame(t+=10000000,0,0,0);
    frame(t+=50000000,10,20,1);
    frame(t+=100000000,42,84,3);
    finish();
    finish();
    start("v2","default","cold",0);
    finish();
}
"""

BENCHMARK = r"""
#include "coffee_metrics.h"
#include <cassert>
#include <thread>
using namespace coffee_metrics;
int main() {
    uint64_t t=500;
    static int probes=0;
    auto memory=[]()->uint64_t{
        const uint64_t values[]={0,2048,8192,4096};
        assert(probes<4);
        return values[probes++];
    };
    auto clock=[]()->uint64_t{return 3000000500;};
    unresolved(false);
    finish();
    start("v3","sample","dock",t,clock,memory);
    frame(550,50000,50000,50000); // before ready
    ready(t+=100,12,2048,400,300);
    ready(t+1,333,0);
    frame(t+=100,401,301,13);
    frame(t,40000,40000,30000); // duplicate
    frame(t-2,44000,44000,44000); // backward
    for (unsigned i=1;i<=100;++i) {
        t+=i==100 ? 600000000 : i>95 ? 60000000 : 10000000;
        frame(t,401+i,301+i*2,13+i);
    }
    unresolved(false); unresolved(true); unresolved(false);
    std::thread a(finish),b(finish);
    a.join(); b.join();
    assert(probes==4);
    unresolved(true);
    start("v4","sample","handheld",t,clock,[]()->uint64_t{return 0;});
    ready(t,1,0,50,100);
    frame(t,55,120,7);
    for (int i=0;i<70;++i)frame(t+=100000000,3,7,2); // reset, then constant
    finish();
    start("v5","sample","quick",t);
    ready(t,0,0);
    frame(t,0,0,0); // only one present
    finish();
}
"""


class CoffeeMetrics(unittest.TestCase):
    def run_metrics(self, main):
        host = next((WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None)
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler)
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "metrics.cpp"
            path.write_text(main, encoding="utf-8")
            exe = path.with_suffix(".exe")
            subprocess.run([compiler, "-std=c++20", "-static", "-pthread", "-I", ROOT / "native/src",
                            path, "-o", exe], cwd=work, check=True, timeout=60)
            subprocess.run([exe], cwd=work, check=True, timeout=15)
            reports = [json.loads(p.read_text()) for p in (path.parent / "logs").glob("*.json")]
        return sorted(reports, key=lambda report: report["version"])

    def test_sessions(self):
        first, second = self.run_metrics(MAIN)
        self.assertEqual(first["version"], "v1")
        self.assertEqual(first["profile"], 'a"b\n')
        self.assertEqual(first["load_ns"], 100)
        self.assertAlmostEqual(first["mean_fps"], 100/1.13, places=4)
        self.assertEqual(first["low_1pct_fps_estimate"], 10)
        self.assertIsNone(first["memory_bytes"])
        self.assertEqual(first["spikes_over_50ms"], 1)
        self.assertEqual(first["spikes"], [{"offset_ns": 1130000100, "duration_ns": 100000000,
                                               "sd_bytes": 32, "ram_bytes": 64, "shader_jobs": 2}])
        self.assertIsNone(second["mean_fps"])
        self.assertEqual(second["spikes"], [])
        self.assertIsNone(second["game_shader_jobs"])

    def test_benchmark(self):
        first, second, third = self.run_metrics(BENCHMARK)
        self.assertEqual(first["session_ns"], 3_000_000_000)
        self.assertEqual(first["frame_window_ns"], 1_790_000_000)
        self.assertEqual(first["frame_intervals"], 100)
        self.assertEqual(first["memory_bytes"], 8192)
        self.assertEqual(first["memory_samples"], 3)
        self.assertEqual(first["frame_p95_ns_estimate"], 10_000_000)
        self.assertEqual(first["frame_p99_ns_estimate"], 60_000_000)
        self.assertEqual(first["game_sd_bytes"], 101)
        self.assertEqual(first["game_ram_bytes"], 201)
        self.assertEqual(first["game_shader_jobs"], 101)
        self.assertEqual(first["shaders_prepared"], 12)
        self.assertEqual(first["unresolved_dynamic_lookups"], {"functions": 2, "data": 1, "record_limit": 128})
        self.assertIsNone(second["memory_bytes"])
        self.assertIsNone(second["session_ns"])
        self.assertEqual(second["unresolved_dynamic_lookups"]["functions"], 0)
        self.assertEqual(second["unresolved_dynamic_lookups"]["data"], 0)
        self.assertEqual(second["spikes_over_50ms"], 70)
        self.assertEqual(len(second["spikes"]), 64)
        self.assertEqual(second["game_sd_bytes"], 8)
        self.assertEqual(second["game_ram_bytes"], 27)
        self.assertEqual(second["game_shader_jobs"], 8)
        self.assertIsNone(third["frame_p95_ns_estimate"])
        self.assertIsNone(third["frame_p99_ns_estimate"])
        self.assertIsNone(third["mean_fps"])
        self.assertEqual(third["game_shader_jobs"], 0)
