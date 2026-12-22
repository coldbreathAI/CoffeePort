"""Exercise the Cafe zlib125 exports on anonymous guest memory."""

import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

HARNESS = r"""
#include "runtime.h"
#include <cassert>
#include <map>
#include <sys/mman.h>
#include <zlib.h>

extern "C" const unsigned nexo_code_end = 0x05000000;
// zlib125 never calls guest allocators. The LZMA tests exercise those callbacks separately.
PpcFunc dispatch::lookup(uint32_t) { std::abort(); }
uint32_t guest_call(Cpu*, uint32_t, std::initializer_list<uint32_t>) { std::abort(); }
static std::map<std::string, PpcFunc> exports;
HleReg::HleReg(const char* lib, const char* name, PpcFunc fn) {
    if (!strcmp(lib, "lzma920")) {
        assert(fn && (!strncmp(name, "Lzma", 4) || !strncmp(name, "MatchFinder_", 12)));
        return; // Also built into this translation unit, exercised by test_local_compat.
    }
    assert(!strcmp(lib, "zlib125") && fn);
    assert(exports.emplace(name, fn).second);
}

template<class... Args> int32_t call(const char* name, Args... args) {
    Cpu c{};
    uint32_t vals[] = {uint32_t(args)..., 0};
    std::copy_n(vals, sizeof...(args), c.r + 3);
    exports.at(name)(&c);
    return int32_t(c.r[3]);
}

constexpr uint32_t g = 0x10000000, h = g + 128, v = g + 256, size = v + 16;
constexpr uint32_t src = g + 512, zip = src + 128, dst = zip + 128, n = 9;
void buffers(uint32_t stream, uint32_t in, uint32_t len, uint32_t out, uint32_t cap) {
    st32(stream, in); st32(stream + 4, len);
    st32(stream + 12, out); st32(stream + 16, cap);
}

int main() {
    assert(mmap(mem::ptr(g), 4096, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == mem::ptr(g));
    memcpy(mem::ptr(v), "1.2.5", 6);
    memcpy(mem::ptr(src), "123456789", n);
    assert((call("zlibCompileFlags") & 255) == 0x55);
    for (auto name : {"crc32", "adler32"}) {
        int seed = call(name, 37, 0, 0);
        bool crc = !strcmp(name, "crc32");
        assert(seed == (crc ? 0 : 1));
        int a = call(name, seed, src, 3), b = call(name, seed, src + 3, 6);
        int check = call(name, seed, src, n);
        assert(uint32_t(check) == (crc ? 0xcbf43926u : 0x091e01deu));
        assert(call(crc ? "crc32_combine" : "adler32_combine", a, b, 6) == check);
    }
    int bound = call("compressBound", n);
    assert(bound >= int(n) && bound <= 128);
    st32(size, bound);
    assert(call("compress", zip, size, src, n) == Z_OK);
    assert(ld32(size) <= unsigned(bound) && ld8(size + 3) == ld32(size));
    st32(size, 128);
    assert(call("compress2", zip, size, src, n, 10) == Z_STREAM_ERROR);
    assert(call("compress2", zip, size, src, n, 9) == Z_OK);
    auto packed = ld32(size);
    st32(size, 3);
    assert(call("uncompress", dst, size, zip, packed) == Z_BUF_ERROR && ld32(size) == 3);
    st32(size, 128);
    assert(call("uncompress", dst, size, zip, packed) == Z_OK);
    assert(ld32(size) == n && !memcmp(mem::ptr(dst), mem::ptr(src), n));
    assert(call("uncompress", dst, size, src, n) == Z_DATA_ERROR);
    assert(call("compress", zip, 0xfffffffe, src, n) == Z_STREAM_ERROR);
    assert(call("compress", zip, size, 0x4ffffffe, n) == Z_STREAM_ERROR);

    assert(call("inflateInit_", g, v, 55) == Z_VERSION_ERROR);
    assert(call("inflateInit2_", g, 15, v, 56) == Z_OK);
    assert(call("deflateEnd", g) == Z_STREAM_ERROR);
    assert(call("inflatePrime", g, 17, 0) == Z_STREAM_ERROR);
    assert(call("inflateSyncPoint", g) == 0 && call("inflateMark", g) == -65536);
    buffers(g, zip, packed, dst, 3);
    assert(call("inflate", g, Z_NO_FLUSH) == Z_OK);
    assert(ld32(g + 12) == dst + 3 && ld32(g + 20) == 3);
    assert(call("inflateCopy", h, g) == Z_OK);
    assert(call("inflateEnd", g) == Z_OK);
    st32(h + 16, 6);
    assert(call("inflate", h, Z_FINISH) == Z_STREAM_END);
    assert(ld32(h + 8) == packed && ld32(h + 20) == n);
    assert(call("inflateReset", h) == Z_OK && !ld32(h + 20));
    assert(call("inflateReset2", h, 99) == Z_STREAM_ERROR);
    assert(call("inflateReset2", h, -15) == Z_OK);
    buffers(h, src, n, 0, 0);
    assert(call("inflateSync", h) == Z_DATA_ERROR && ld32(h + 4) == 0);
    assert(call("inflateEnd", h) == Z_OK && !ld32(h + 28));
    assert(call("inflateEnd", h) == Z_STREAM_ERROR);

    assert(call("deflateInit2_", g, 6, Z_DEFLATED, 15, 8, 0, v, 56) == Z_OK);
    assert(call("deflateReset", g) == Z_OK && call("deflateBound", g, n) >= int(n));
    assert(call("deflatePrime", g, 17, 0) == Z_STREAM_ERROR);
    assert(call("deflateTune", g, 4, 4, 8, 8) == Z_OK);
    buffers(g, src, n, zip, 128);
    assert(call("deflateParams", g, 5, 0) == Z_OK);
    assert(call("deflateSetDictionary", g, src, 4) == Z_OK);
    assert(call("deflateCopy", h, g) == Z_OK);
    assert(call("deflateEnd", g) == Z_OK);
    assert(call("deflate", h, Z_FINISH) == Z_STREAM_END);
    packed = ld32(h + 20);
    assert(ld32(h) == src + n && ld32(h + 12) == zip + packed);
    assert(call("deflateEnd", h) == Z_OK);
    memset(mem::ptr(dst), 0, n);
    assert(call("inflateInit_", g, v, 56) == Z_OK);
    buffers(g, zip, packed, dst, 128);
    assert(call("inflate", g, Z_NO_FLUSH) == Z_NEED_DICT);
    assert(call("inflateSetDictionary", g, src + 1, 4) == Z_DATA_ERROR);
    assert(call("inflateSetDictionary", g, src, 4) == Z_OK);
    assert(call("inflate", g, Z_FINISH) == Z_STREAM_END);
    assert(!memcmp(mem::ptr(dst), mem::ptr(src), n));
    assert(call("inflateEnd", g) == Z_OK);
    assert(call("deflateInit_", g, -1, v, 56) == Z_OK);
    buffers(g, src, n, 0xffffffff, 2);
    assert(call("deflate", g, Z_FINISH) == Z_STREAM_ERROR);
    assert(call("deflateEnd", g) == Z_OK);
}
"""


class ZlibMore(unittest.TestCase):
    def test_zlib_services(self):
        if sys.platform == "win32" and shutil.which("wsl.exe"):
            subprocess.run(
                ["wsl.exe", "--exec", "python3", "-B", "tests/test_zlib_more.py"],
                cwd=ROOT,
                timeout=120,
                check=True,
            )
            return
        if sys.platform != "linux":
            self.skipTest("Linux or WSL required for the fixed Cafe guest mapping")
        with tempfile.TemporaryDirectory() as work:
            source = Path(work) / "check.cpp"
            source.write_text(HARNESS, encoding="utf-8")
            exe = Path(work) / "check"
            subprocess.run(
                [
                    shutil.which("g++") or "clang++",
                    "-std=c++20",
                    "-O1",
                    "-pthread",
                    "-DNEXO_GENERIC=1",
                    "-Inative/include",
                    "-Inative/src",
                    source,
                    "native/src/hle/zlib_hle.cpp",
                    "-lz",
                    "-o",
                    exe,
                ],
                cwd=ROOT,
                check=True,
                timeout=90,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=15)


if __name__ == "__main__":
    unittest.main()
