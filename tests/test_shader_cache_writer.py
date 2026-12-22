"""Exercise the native WGS1 writer and swap diagnostics on synthetic data."""

import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEKO = ROOT / "native/src/gfx/deko"

SWAP_HARNESS = r"""
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <string>

struct Renderer {
    struct Perf {
        uint64_t drawNs{}, shaderNs{}, dkshLoads{}, uploads{}, uploadNs{},
            clearNs{}, surfaceCopyNs{}, invalidateNs{}, scanNs{}, flushes{}, flushNs{}, presentNs{};
    } perf;
    uint64_t frame{}, drawCount{}, skippedDraws{};
} R;
Renderer::Perf g_hitchBase;
struct { uint64_t presentNs{}; } g_times;
uint64_t clockNs{}, duration{}, g_hitches{}, marked{};
uint64_t now_ns() { return clockNs; }
uint64_t armNsToTicks(uint64_t ns) { return ns; }
namespace gx2 { uint64_t render_thread_wait_ns() { return 0; } }
namespace thread_sampler {
    void start_flagged() {}
    void mark_frame(uint64_t, uint64_t, uint64_t frame) { marked = frame; }
}
void present() { clockNs += duration; }
void frame_stats() {
    assert(g_times.presentNs == duration && R.perf.presentNs == duration);
    g_times = {};
    R.perf = {};
}
char message[1024];
#define LOG(...) snprintf(message, sizeof message, __VA_ARGS__)
#include "swap.inc"
int main() {
    duration = 1'000'000;
    swap();
    clockNs += 12'000'000;
    R.perf.shaderNs = 9'000'000;
    duration = 75'000'000;
    swap();
    assert(g_hitches == 1 && marked == 2);
    assert(std::string(message).find("frame 2 took 87 ms") != std::string::npos);
    assert(std::string(message).find("shaders 9.0 ms") != std::string::npos);
    assert(std::string(message).find("present 75.0 ms") != std::string::npos);
    clockNs += 67'000'000;
    duration = 13'000'000;
    swap();
    assert(g_hitches == 2 && marked == 3);
    assert(std::string(message).find("frame 3 took 80 ms") != std::string::npos);
    assert(std::string(message).find("present 13.0 ms") != std::string::npos);
}
"""


class ShaderCacheWriterTests(unittest.TestCase):
    def test_native_cache_and_hitches(self):
        if sys.platform == "win32" and shutil.which("wsl.exe"):
            subprocess.run(
                [
                    "wsl.exe",
                    "--exec",
                    "python3",
                    "-B",
                    "tests/test_shader_cache_writer.py",
                ],
                cwd=ROOT,
                timeout=120,
                check=True,
            )
            return
        if sys.platform == "win32":
            self.skipTest("Requires host zlib development files in WSL")
        code = (DEKO / "backend.cpp").read_text(encoding="utf-8")
        start = code.index("void check_hitch(")
        end = code.index("R.completed =", start)
        self.assertNotIn("frame_stats();", code[code.index("void present()") : start])
        with tempfile.TemporaryDirectory() as work:
            temp = Path(work)
            (temp / "swap.inc").write_text(
                code[start:end] + "++R.frame;\n}\n", encoding="utf-8"
            )
            swap = temp / "swap.cpp"
            swap.write_text(SWAP_HARNESS, encoding="utf-8")
            for source in (ROOT / "native/tests/check_shader_cache_writer.cpp", swap):
                exe = temp / source.stem
                subprocess.run(
                    [
                        shutil.which("g++") or "clang++",
                        "-std=c++20",
                        "-O1",
                        "-pthread",
                        "-I",
                        DEKO,
                        source,
                        "-lz",
                        "-o",
                        exe,
                    ],
                    cwd=temp,
                    check=True,
                    timeout=45,
                )
                subprocess.run([exe], cwd=temp, check=True, timeout=15)


if __name__ == "__main__":
    unittest.main()
