"""Verify that the draw cache cannot read a program rejected by translation."""

import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEKO = ROOT / "native/src/gfx/deko"

HARNESS = r"""
#include "shader_program.h"
#include <cassert>
using namespace gfxdk;

static_assert(!valid_shader_program(0, 8));
static_assert(!valid_shader_program(256, 0));
static_assert(valid_shader_program(0xfff00000, 1u << 20));
static_assert(!valid_shader_program(0xfff00100, 1u << 20));
static_assert(!valid_shader_program(256, (1u << 20) + 8));

struct Shader {
    bool compiled = false;
    bool ready() const { return compiled; }
};
struct LatteFetchShader {};
#include "combo.inc"

unsigned refs{}, reads{}, fetches{};
void* program_hash_ref(uint32_t, uint32_t) { ++refs; return &refs; }
uint64_t program_hash_of(void*, uint32_t addr, uint32_t size, uint64_t) {
    assert(valid_shader_program(addr, size));
    ++reads;
    return addr;
}
bool fetch_shader_range(const uint32_t*, uint32_t& addr, uint32_t& size) {
    ++fetches;
    addr = 0x3000;
    size = 8;
    return true;
}

int main() {
    LatteFetchShader fetch, *fs = &fetch;
    Shader vertex{true}, pixel{true}, *vs = &vertex, *ps = &pixel;
    Combo c;
    const uint64_t frame = 2, fsKey = 1;
    uint32_t programs[6] = {0, 0, 0x10, 1, 0x20, 1};
    const uint32_t* r = programs;
    auto refill = [&](bool usable) {
        refs = reads = fetches = 0;
        c.frame = frame;
        c.vsRef = c.psRef = c.fsRef = &refs;  // A reused entry must lose stale references.
        #include "refill.inc"
        assert(refs == (usable ? 3 : 0));
        assert(reads == (usable ? 2 : 0));
        assert(fetches == (usable ? 1 : 0));
        assert(c.frame == (usable ? frame : ~0ull));
        assert(bool(c.vsRef) == usable && bool(c.psRef) == usable && bool(c.fsRef) == usable);
    };
    refill(true);
    fs = nullptr;
    refill(false);
    fs = &fetch;
    ps = nullptr;
    refill(false);
    ps = &pixel;
    vertex.compiled = false;
    refill(false);
    vertex.compiled = true;
    programs[5] = (1u << 17) + 1;
    refill(false);
    programs[5] = 1;
    programs[2] = 0xffffff;
    programs[3] = 33;
    refill(false);
    programs[3] = 32;
    refill(true);
}
"""


class ShaderProgramTests(unittest.TestCase):
    def test_draw_cache_only_reads_valid_programs(self):
        if sys.platform == "win32" and shutil.which("wsl.exe"):
            subprocess.run(
                ["wsl.exe", "--exec", "python3", "-B", "tests/test_shader_program.py"],
                cwd=ROOT,
                timeout=90,
                check=True,
            )
            return
        code = (DEKO / "draw.cpp").read_text(encoding="utf-8")
        combo = code.index("struct Combo {")
        refill = code.index("const uint32_t vsAddr = programs[2]", combo)
        end = code.index("memo = {g_shader_state_gen", refill)
        with tempfile.TemporaryDirectory() as work:
            temp = Path(work)
            (temp / "combo.inc").write_text(
                code[combo : code.index("auto stillValid", combo)], encoding="utf-8"
            )
            (temp / "refill.inc").write_text(
                code[refill:end].rsplit("}", 1)[0], encoding="utf-8"
            )
            source = temp / "test.cpp"
            source.write_text(HARNESS, encoding="utf-8")
            exe = temp / "test.exe"
            subprocess.run(
                [
                    shutil.which("g++") or "clang++",
                    "-std=c++20",
                    "-I",
                    DEKO,
                    source,
                    "-o",
                    exe,
                ],
                cwd=temp,
                check=True,
                timeout=45,
            )
            subprocess.run([exe], cwd=temp, check=True, timeout=10)


if __name__ == "__main__":
    unittest.main()
