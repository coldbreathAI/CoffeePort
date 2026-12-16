"""Verify the display policy with a fake VI2 window and a deterministic timer."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests.test_community_services import ROOT, WW

MAIN = r"""
#include <cassert>
#include <cstdint>
struct NWindow {
    unsigned high{}, low{}, interval{1}, calls{}, reject{}, clamp{}, badRead{};
    bool vrr{true};
} display;
NWindow* nwindowGetDefault(){ return &display; }
int nwindowSetFrameRates(NWindow* w, unsigned hi, unsigned lo, bool vrr) {
    ++w->calls;
    if (w->reject) return 1;
    w->high=hi; w->low=lo; w->vrr=vrr; return 0;
}
int nwindowSetSwapInterval(NWindow* w, unsigned interval) {
    ++w->calls;
    w->low=w->high=0;
    w->interval=w->clamp ? 1 : interval;
    return 0;
}
int nwindowGetPresentInterval(NWindow* w, uint16_t* n, uint16_t* d) {
    *n=w->low ? 1 : w->interval;
    *d=w->low ? w->low : 60;
    return w->badRead;
}
int nwindowSetVrr(NWindow* w, bool vrr) { w->vrr=vrr; return 0; }
#define R_SUCCEEDED(result) ((result)==0)
void LOG(const char*, ...) {}
#include "coffee_pacing.h"
using namespace coffee_pacing;
using namespace std::chrono_literals;
int main() {
    assert(configure(0,0,0)==1 && !display.calls);
    assert(configure(1,0,0)==2 && display.high==30 && display.low==30 && display.vrr);
    assert(configure(1,0,0)==2 && display.calls==1);
    assert(configure(1,0,1)==2 && display.calls==2);
    assert(configure(2,1,1)==1 && display.high==40 && display.low==40 && !display.vrr);
    assert(!state.fallback.period.count());
    assert(configure(3,0,1)==1 && display.high==60 && display.low==60 && display.vrr);
    assert(configure(0,1,1)==1 && !display.vrr && display.low==60);
    assert(configure(0,2,1)==0 && !display.interval && !state.fallback.period.count());
    assert(configure(2,2,1)==0 && state.fallback.period==25ms);
    auto& timer=state.fallback;
    const Limiter::Time start{1s};
    assert(timer.deadline(start)==start);
    assert(timer.deadline(start+10ms)==start+25ms);
    assert(timer.deadline(start+85ms)==start+85ms);
    assert(timer.deadline(start+88ms)==start+110ms);
    display.clamp=1;
    assert(configure(1,2,2)==2 && display.low==30 && !timer.period.count());
    display.reject=1;
    assert(configure(3,1,3)==1 && timer.period==16666667ns && !display.vrr);
    display.reject=0;
    display.badRead=1;
    assert(configure(1,0,4)==1 && timer.period==33333334ns && display.interval==1);
    display.badRead=0;
    assert(configure(2,0,5)==1 && !timer.period.count());
}
"""


class Pacing(unittest.TestCase):
    def test_display_policy(self):
        host = next((WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None)
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler)
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "pacing.cpp"
            path.write_text(MAIN, encoding="utf-8")
            exe = path.with_suffix(".exe")
            subprocess.run(
                [compiler, "-std=c++20", "-static", "-I", ROOT / "native/src", path, "-o", exe],
                cwd=work, check=True, timeout=60,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=15)
