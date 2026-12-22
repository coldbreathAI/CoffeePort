"""Exercise the same stream layout and scheduling used by both compilers."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from core import shader_native
from tests.test_coffee_game_dir import SRC, WW
from tests.test_shader_native import source

VERTEX = """#version 450
#extension GL_ARB_enhanced_layouts : enable
#ifdef VULKAN
#define SET_POSITION(p) gl_Position = p
#endif
#define XFB_BLOCK_LAYOUT(i,s,l) layout(location = l, xfb_buffer = i, xfb_stride = s, xfb_offset = 0)
layout(location = 0) in vec4 position;
layout(location = 1) out vec4 passParameterSem7;
layout(location = 0) out vec4 passParameterSem2;
XFB_BLOCK_LAYOUT(0, 16, 0) out XfbBlock0
{
layout(xfb_buffer = 0, xfb_offset = 0) int sb0[4];
};
XFB_BLOCK_LAYOUT(1, 8, 4) out XfbBlock1
{
layout(xfb_buffer = 1, xfb_offset = 0) int sb1[2];
};
void main()
{
    SET_POSITION(position);
    passParameterSem7 = position;
    passParameterSem2 = position.yxzw;
    sb0[0] = floatBitsToInt(position.x);
    sb1[0] = floatBitsToInt(position.w);
}
"""

DRIVER = r"""
#include "gfx/deko/stream_outputs.h"
#include "gfx/deko/shader_safety.h"
#include <cassert>
#include <string>
using namespace gfxdk;
using namespace gfxdk::shader_safety;
std::string change(std::string s, std::string a, std::string b) {
    return s.replace(s.find(a), a.size(), b);
}
void unchanged(std::string original) {
    auto s = original;
    assert(!separate_stream_outputs(s) && s == original);
}
int main() {
    const std::string src = R"SRC(@shader@)SRC";
    std::string s = src;
    assert(separate_stream_outputs(s));
    assert(s == change(change(src, "0, 16, 0)", "0, 16, 2)"), "1, 8, 4)", "1, 8, 6)"));
    unchanged(s);
    unchanged(change(src, "int sb1[2]", "int sb1[3]"));
    unchanged(change(src, "xfb_offset = 0) int", "xfb_offset = 8) int"));
    unchanged(change(src, "0, 16, 0)", "0, 16, 9999999999999)"));
    unchanged(change(src, "out vec4", "out mat4"));
    unchanged(change(src, "1, 8, 4)", "1, 8, 3)"));
    unchanged(src.substr(0, src.find("int sb1")));
    unchanged("layout(location = 0) out vec4 passParameterSem1;");
    std::string full;
    for (int i=2;i<32;++i) {
        full += "layout(location = " + std::to_string(i) + ") out vec4 passParameterSem" +
                std::to_string(30 + i) + ";\n";
        auto dense = full + src;
        assert(separate_stream_outputs(dense) == (i <= 25));
        unchanged(dense);
    }
    assert(valid_block(65536, 256) && !valid_block(65537, 1));
    assert(!valid_block(-1, 0) && !valid_block(16, 257));
    assert(valid_register(4080, 65520) && !valid_register(4096, 0));
    assert(!valid_register(0, 0xfffffff0u) && !valid_register(1, 16));
    assert(valid_bank(1, 28, 16) && !valid_bank(16, 448, 16) && !valid_bank(0, 28, 16));
    assert(readable_vector(0xfffffff0u, 0) && !readable_vector(0xfffffff0u, 1));
    assert(!readable_vector(0xfffffff0u, 16) && !readable_vector(0, 0));
    struct Item { uint64_t hash; };
    std::vector<Item> queue, done;
    for (unsigned i=0;i<1000;++i) queue.push_back({i});
    uint64_t partner = 999;
    take_stages(queue, done, 450, &partner);
    assert(queue.size() == 998 && done.size() == 2);
    assert(done[0].hash == 450 && done[1].hash == 999);
    take_stages(queue, done, 450, nullptr);
    assert(done.size() == 2);
    take_stages(queue, done, 0, nullptr);
    assert(done.size() == 3 && done.back().hash == 0);
    for (auto item : queue) assert(item.hash && item.hash != 999 && item.hash != 450);
}
"""


class StreamOutputs(unittest.TestCase):
    def test_layout_and_limits(self):
        compiler = (
            next(
                (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"),
                None,
            )
            or shutil.which("clang++")
            or shutil.which("g++")
        )
        with tempfile.TemporaryDirectory() as work:
            cpp = Path(work) / "streams.cpp"
            cpp.write_text(DRIVER.replace("@shader@", VERTEX), encoding="utf-8")
            exe = cpp.with_suffix(".exe")
            subprocess.run(
                [compiler, "-std=c++20", "-static", "-I", SRC, cpp, "-o", exe],
                check=True,
                timeout=60,
                cwd=work,
            )
            subprocess.run([exe], check=True, timeout=10, cwd=work)

    @unittest.skipUnless(os.name == "nt", "Windows shader worker")
    def test_compile_both_output_blocks(self):
        seed = b"WGS1" + source(True, VERTEX)
        with tempfile.TemporaryDirectory() as work:
            logs = []
            blob, n = shader_native.compile_seed(
                seed, Path(work), lambda: None, logs.append
            )
            self.assertEqual(n, 1, logs)
            keys = next(shader_native.batches(seed))[1]
            (record,) = shader_native.checked(blob, keys)
            self.assertEqual(record[145:149], b"DKSH")
