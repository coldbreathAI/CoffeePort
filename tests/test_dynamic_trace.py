"""Exercise the actual automatic loader with synthetic guest strings and slots."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests.test_community_services import ROOT, WW

HARNESS = r"""
namespace coffee_metrics { inline void unresolved(bool) {} }
#include <cassert>
#include <algorithm>
#include <vector>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#define NEXO_GENERIC 1
#define LOG(...) do { std::printf(__VA_ARGS__); std::puts(""); } while (0)
#define TRACE(...) ((void)0)
#define HLE(lib, fn) void fn(Cpu* c)
#define hle_impl_coreinit_OSDynLoad_AddNotifyCallback OSDynLoad_AddNotifyCallback
struct Cpu { uint32_t handle, data, result, r[32]; };
namespace cafe_sync { bool mapped(uint32_t p, uint32_t) { return p != 0; } }
namespace threads { bool current_stack_bounds(const Cpu*, uint32_t&, uint32_t&) { return false; } }
void st8(uint32_t, uint8_t) { assert(false); }
void guest_call(Cpu*, uint32_t, std::initializer_list<uint32_t>) { assert(false); }
static uint32_t output;
uint32_t arg(Cpu* c, unsigned i) { return !i ? c->handle : i == 1 ? c->data : 1; }
void st32(uint32_t, uint32_t value) { output = value; }
void ret(Cpu* c, uint32_t value) { c->result = value; }
namespace mem {
    uint8_t* ptr(uint32_t) { std::abort(); }
    std::string symbol;
    std::string read_cstr(uint32_t) { return symbol; }
}
using PpcFunc = void (*)(Cpu*);
void service(Cpu*) { assert(false); }
PpcFunc hle_find(const char*, const char* name) {
    return std::strncmp(name,"Known",5) ? nullptr : service;
}
namespace dispatch {
    PpcFunc lookup(uint32_t) { return nullptr; }
    uint32_t register_host(PpcFunc, char* name) {
        std::free(name);
        static uint32_t slot = 0x1000;
        return ++slot;
    }
}
struct Import { bool is_func; const char *lib, *name; uint32_t addr; };
const Import g_recomp_imports[] = {{false, "SAMPLE.rpl", "Known", 0x2000}};
constexpr unsigned g_recomp_import_count = 1;
"""

MAIN = r"""
int main() {
    Cpu cpu{1,1,1};
    mem::symbol = "Sample.RPL";
    OSDynLoad_Acquire(&cpu);
    cpu.handle = output;
    auto query = [&](std::string name, bool data, uint32_t address) {
        mem::symbol = name;
        cpu.data = data;
        output = 0xFFFFFFFF;
        OSDynLoad_FindExport(&cpu);
        assert(output == address);
        assert(cpu.result == (address ? 0u : 0xFFFFFFFAu));
    };
    for (int i = 0; i < 500; ++i) {
        query("Known", false, 0x1001);
        query("Known", true, 0x2000);
        query("Missing", false, 0);
        query("Missing", true, 0);
    }
    query("known", true, 0);
    query("no\n[game] exit(0)", false, 0);
    query("folder/file", false, 0);
    query(std::string(244, 'X'), false, 0);
    for (int i = 0; i < 300; ++i)
        query("Unknown" + std::to_string(i), false, 0);
    for (int i = 0; i < 300; ++i)
        query("Known" + std::to_string(i), false, 0x1002+i);
}
"""


class DynamicTrace(unittest.TestCase):
    def test_unique_bounded_lookups(self):
        source = (ROOT / "native/src/hle/coreinit_misc.cpp").read_text("utf-8")
        start = source.index("static std::mutex g_dyn_mutex")
        end = source.index("// ---", start)
        host = next(
            (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler, "Host C++ compiler required for loader tests")
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "loader.cpp"
            path.write_text(HARNESS + source[start:end] + MAIN, encoding="utf-8")
            exe = path.with_suffix(".exe")
            subprocess.run(
                [compiler, "-std=c++20", "-static", "-I", ROOT / "native/src/hle", path, "-o", exe],
                cwd=work,
                check=True,
                timeout=60,
            )
            lines = subprocess.check_output([exe], cwd=work, text=True, timeout=15)
        expected = [
            "[dynload] FindExport(sample.Known, func) resolved",
            "[dynload] FindExport(sample.Known, data) resolved",
            "[dynload] FindExport(sample.Missing, func) not implemented",
            "[dynload] FindExport(sample.Missing, data) not implemented",
            "[dynload] FindExport(sample.known, data) not implemented",
        ]
        expected.extend(
            f"[dynload] FindExport(sample.Unknown{i}, func) not implemented"
            for i in range(125)
        )
        expected.extend(
            f"[dynload] FindExport(sample.Known{i}, func) resolved" for i in range(254)
        )
        self.assertEqual(lines.splitlines(), expected)
