"""Run Cafe atomics on synthetic guest memory with the runtime's PPC helpers."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests.test_community_services import ROOT, WW

HARNESS = r"""
#include <cassert>
#include <mutex>
#include <thread>
#include "runtime.h"
#include "coreinit_generic_range.inc"
#undef HLE
#define HLE(lib, name) void name(Cpu* c)
"""

MAIN = r"""
constexpr uint32_t p = 0x10000, out = p + 16, q = p + 36;
static uint32_t call(PpcFunc fn, uint32_t ptr, uint32_t a, uint32_t b=0, uint32_t o=0) {
    Cpu cpu{};
    cpu.r[3]=ptr; cpu.r[4]=a; cpu.r[5]=b; cpu.r[6]=o;
    fn(&cpu);
    return cpu.r[3];
}
static uint64_t wide(PpcFunc fn, uint32_t ptr, uint64_t a, uint64_t b=0) {
    Cpu cpu{};
    cpu.r[3]=ptr; cpu.r[4]=0xBAD;
    cpu.r[5]=a>>32; cpu.r[6]=uint32_t(a);
    cpu.r[7]=b>>32; cpu.r[8]=uint32_t(b);
    fn(&cpu);
    return fn == OSCompareAndSwapAtomic64 ? cpu.r[3] : arg64(&cpu, 3);
}
int main() {
    assert(call(OSSwapAtomic,p,0x1234FFFF)==0 && ld8(p)==0x12);
    assert(call(OSAddAtomic,p,1)==0x1234FFFF && ld32(p)==0x12350000);
    assert(call(OSAndAtomic,p,0xFF0000)==0x12350000 && ld32(p)==0x350000);
    assert(call(OSOrAtomic,p,0x45)==0x350000 && ld32(p)==0x350045);
    assert(call(OSXorAtomic,p,0x350045)==0x350045 && ld32(p)==0);
    assert(call(OSAddAtomic,p,UINT32_MAX)==0 && ld32(p)==UINT32_MAX);
    assert(call(OSAddAtomic,p,1)==UINT32_MAX && ld32(p)==0);
    assert(!call(OSTestAndSetAtomic,p,31) && ld32(p)==0x80000000);
    assert(call(OSTestAndSetAtomic,p,31)==1);
    assert(call(OSTestAndClearAtomic,p,31)==1 && ld32(p)==0);
    assert(!call(OSTestAndClearAtomic,p,0));
    assert(!call(OSCompareAndSwapAtomic,p,1,7) && ld32(p)==0);
    assert(call(OSCompareAndSwapAtomic,p,0,7) && ld32(p)==7);
    assert(!call(OSCompareAndSwapAtomicEx,p,3,1,out) && ld32(out)==7 && ld32(p)==7);
    st32(out,0);
    assert(call(OSCompareAndSwapAtomicEx,p,7,9,out) && ld32(out)==7 && ld32(p)==9);
    assert(!call(OSCompareAndSwapAtomicEx,p,9,1,0x03FFFFFE) && ld32(p)==9);
    assert(!call(OSSwapAtomic,p+1,1) && ld32(p)==9);
    assert(!call(OSCompareAndSwapAtomicEx,0,0,3,out) && ld32(out)==7);

    constexpr uint64_t x=0xABCDEF0198765432ull, hi=x & 0xFFFFFFFF00000000ull;
    assert(!wide(OSSetAtomic64,q,x) && ld32(q)==0xABCDEF01 && ld32(q+4)==0x98765432);
    assert(wide(OSAndAtomic64,q,hi)==x && ld64(q)==hi);
    assert(wide(OSOrAtomic64,q,7)==hi && ld64(q)==hi+7);
    assert(wide(OSXorAtomic64,q,hi)==hi+7 && ld64(q)==7);
    assert(!wide(OSCompareAndSwapAtomic64,q,hi+7,x) && ld64(q)==7);
    assert(wide(OSCompareAndSwapAtomic64,q,7,x) && ld64(q)==x);
    assert(call(OSTestAndClearAtomic64,q,63)==1 && ld64(q)==(x ^ (1ull<<63)));
    assert(!call(OSTestAndSetAtomic64,q,63) && ld64(q)==x);
    assert(call(OSTestAndSetAtomic64,q,63)==1 && ld64(q)==x);
    assert(!call(OSTestAndClearAtomic64,q,0) && ld64(q)==x);
    assert(!wide(OSSetAtomic64,UINT32_MAX-3,x));
    assert(!wide(OSCompareAndSwapAtomic64,0x03FFFFFC,0,x));

    // Interleave with native PPC reservations and existing packed 64-bit adds.
    st32(p,0); st64(q,0);
    constexpr int n=20000;
    std::thread a([] {
        for (int i=0;i<n;++i) {
            call(OSAddAtomic,p,1);
            wide(OSAddAtomic64,q,1);
        }
    });
    Cpu cpu{};
    for (int i=0;i<n;++i) {
        do {
            const uint32_t x=ppc_lwarx(&cpu,p);
            ppc_stwcx(&cpu,p,x+1);
        } while (!cpu.cr[2]);
        wide(OSXorAtomic64,q,1ull<<63);
    }
    a.join();
    assert(ld32(p)==2*n && ld64(q)==n);
}
"""


class CoreinitMore(unittest.TestCase):
    def test_guest_atomic_operations(self):
        src = ROOT / "native/src"
        hle = src / "hle"
        source = (hle / "coreinit_mem.cpp").read_text("utf-8")
        start = source.index("static std::mutex cafe_atomic64")
        end = source.index("#endif", start)
        host = next(
            (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler, "Host C++ compiler required for Cafe atomics")
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "atomic.cpp"
            # Keep the actual guest load/store and reservation implementation.
            ppc = (ROOT / "native/include/ppc.h").read_text("utf-8")
            anchor = "typedef struct Cpu {"
            path.with_name("ppc.h").write_text(
                ppc.replace(anchor, "#undef PPC_MEM_BASE\n"
                            "alignas(8) static uint8_t test_base[0x11000];\n"
                            "#define PPC_MEM_BASE test_base\n" + anchor),
                encoding="utf-8",
            )
            path.write_text(HARNESS + source[start:end] + MAIN, encoding="utf-8")
            exe = path.with_suffix(".exe")
            subprocess.run(
                [compiler, "-std=c++20", "-O2", "-static", "-pthread", "-I", work,
                 "-I", src, "-I", hle, path, "-o", exe],
                cwd=work, check=True, timeout=60,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=15)
