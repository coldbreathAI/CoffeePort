"""Legacy AX gains and device remixing against the production mixer."""

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests import test_ax_lifecycle as lifecycle


def driver():
    source = lifecycle.driver().removesuffix(lifecycle.TESTS)
    source = source.replace(
        "int channels() { return 2; }",
        "static int count = 2; int channels() { return count; }",
    ).replace(
        "void push(const int16_t*, int n) {",
        """int16_t captured[144*6];
void push(const int16_t* p, int n) {
    std::copy_n(p, count*n, captured);""",
    )
    return source + CHECKS


CHECKS = r"""
namespace mem {
constexpr uint32_t kMem2Start = 0x10000, kMem2End = sizeof(bytes);
constexpr uint32_t kRuntimeStart = 0x60000000, kRuntimeEnd = 0x70000000;
constexpr uint32_t kFgBucket = 0xE0000000, kFgBucketSize = 0x2800000;
constexpr uint32_t kMem1 = 0xF4000000, kMem1Size = 0x2000000;
}
#include "hle/coreinit_generic_range.inc"
#include "hle/ax_remix.inc"
static constexpr uint32_t buf = 0x80000, result = buf + 256;
static uint32_t guest_call(Cpu*, uint32_t cb, std::initializer_list<uint32_t> args) {
    assert(cb == 1 && args.size() == 1 && *args.begin() == G.tv_param);
    const auto param = *args.begin();
    const auto ptrs = ld32(param);
    st16(param + 10, 2);  // the callback produced only L and R
    for (int i = 0; i < ld16(param + 6); ++i) {
        st32(ld32(ptrs) + 4*i, 1000);
        st32(ld32(ptrs+4) + 4*i, uint32_t(-250));
    }
    return 0;
}
static void legacy() {
    call(AXInit);
    uint32_t id = call(AXAcquireVoice, {7, 0, 0});
    assert(id && voice(id) == &g_voices[0]);
    auto& tv = g_voices[0].tv;
    auto& pad = g_drc.mix[0];
    for (int i = 0; i < 12; ++i) {
        st16(buf + 4*i, 0x8000+i);
        st16(buf + 4*i+2, uint16_t(-i-1));
    }
    assert(call(AXSetVoiceMix,{0,buf})==uint32_t(-4));
    assert(call(AXSetVoiceMix,{id,0})==uint32_t(-3));
    assert(call(AXSetVoiceMix,{id,0xFFFFFFF0u})==uint32_t(-3));
    audio::count = 6;
    assert(!call(AXSetVoiceMix,{id,buf}));
    assert(tv[3][2].vol==0x800b && tv[3][2].delta==-12);
    assert(!tv[0][3].vol && !tv[5][0].vol);
    audio::count = 2;
    assert(!call(AXSetVoiceMix,{id,buf}));
    assert(tv[1][3].vol==0x8007 && tv[1][3].delta==-8);
    assert(tv[0][1].vol==0x8002 && !tv[3][2].vol);
    pad[3][3].vol=1;
    assert(!call(AXSetVoiceDRCMix,{id,buf}));
    assert(pad[0][0].vol==0x8000 && pad[0][1].delta==-3);
    assert(!pad[3][3].vol && !pad[1][0].vol && tv[1][3].delta==-8);
    call(AXQuit);
    assert(call(AXSetVoiceDRCMix,{id,buf})==uint32_t(-4));
}
static void gain(uint32_t address, float f) {
    uint32_t bits; memcpy(&bits,&f,4); st32(address,bits);
}
static void render() {
    Cpu cpu{};
    AxFrame frame{&cpu, g_ax_generation};
    output_frame(frame);
}
static void remix() {
    call(AXInit);
    audio::count = 6;
    call(AXRegisterDeviceFinalMixCallback,{0,1});
    assert(call(AXGetDeviceRemixMatrix,{0,2,6,result})==uint32_t(-10));
    assert(call(AXSetDeviceRemixMatrix,{2,2,6,buf})==uint32_t(-1));
    assert(call(AXSetDeviceRemixMatrix,{0,7,6,buf})==uint32_t(-7));
    assert(call(AXSetDeviceRemixMatrix,{1,2,6,buf})==uint32_t(-8));
    assert(call(AXSetDeviceRemixMatrix,{0,2,6,0xFFFFFFFCu})==uint32_t(-3));
    assert(call(AXGetDeviceRemixMatrix,{0,2,6,0})==uint32_t(-3));
    render();
    assert(audio::captured[0]==1000 && audio::captured[1]==-250 && !audio::captured[4]);
    // Output-major coefficients: swap the front channels, copy both rears,
    // take half the sum for centre and saturate a large LFE feed.
    float matrix[] = {0,1,1,0,1,0,0,1,0.5f,0.5f,50,0};
    for (int i=0; i<12; ++i) gain(buf+4*i,matrix[i]);
    assert(!call(AXSetDeviceRemixMatrix,{0,2,6,buf}));
    assert(!call(AXGetDeviceRemixMatrix,{0,2,6,result}) && ld32(result)==buf);
    render();
    assert(audio::captured[0]==-250 && audio::captured[1]==1000);
    assert(audio::captured[2]==375 && audio::captured[3]==32767);
    assert(audio::captured[4]==1000 && audio::captured[5]==-250);
    gain(buf+4,0.5f);
    render();
    assert(audio::captured[0]==-125);
    g_upsample_stage[0]=1;
    render();
    assert(audio::captured[6]==-125 && audio::captured[7]==1000);
    st32(buf,0x7FC00000u);
    render();
    assert(audio::captured[6]==1000);  // invalid gain falls back to original mix
    assert(!call(AXSetDeviceRemixMatrix,{0,2,6,0}));
    assert(!call(AXGetDeviceRemixMatrix,{0,2,6,result}) && !ld32(result));
    assert(!call(AXSetDeviceRemixMatrix,{1,4,2,buf+64}));
    gain(buf+64+2*4,1);
    gain(buf+64+7*4,1);
    st32(G.drc48+2*144*4,710);
    st32(G.drc48+3*144*4,915);
    int32_t drc[4][144]{};
    final_mix_gamepad(G.drc48,144,drc);
    assert(drc[0][0]==710 && drc[1][0]==915);
    for (unsigned c=1; c<=6; ++c)
        for (auto dest : {2u,6u}) assert(!call(AXSetDeviceRemixMatrix,{0,c,dest,buf}));
    assert(call(AXSetDeviceRemixMatrix,{0,1,1,buf})==uint32_t(-9));
    assert(!call(AXSetDeviceRemixMatrix,{0,2,6,buf+8}));
    assert(!call(AXGetDeviceRemixMatrix,{0,2,6,result}) && ld32(result)==buf+8);
    call(AXQuit);
    assert(call(AXGetDeviceRemixMatrix,{0,2,6,result})==uint32_t(-10));
    assert(call(AXGetDeviceRemixMatrix,{1,4,2,result})==uint32_t(-10));
}
int main(int argc, char** argv) {
    assert(argc==2);
    if(!strcmp(argv[1],"legacy")) legacy();
    else if(!strcmp(argv[1],"remix")) remix();
    else std::abort();
}
"""


class AudioCompat(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ww = Path(
            os.environ.get(
                "NEXO_REFERENCE",
                Path.home() / "development/OunceWakerHD",
            )
        )
        host = next(
            (ww.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None
        )
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        if not compiler:
            raise RuntimeError("Host C++ compiler required for AX compatibility tests")
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        work = Path(temp.name)
        (work / "ax.cpp").write_text(driver(), encoding="utf-8")
        cls.exe = work / "ax.exe"
        subprocess.run(
            [
                compiler,
                "-std=c++20",
                "-O2",
                "-static",
                "-pthread",
                "-I",
                lifecycle.SRC,
                "ax.cpp",
                "-o",
                cls.exe,
            ],
            cwd=work,
            check=True,
            timeout=60,
        )

    def test_legacy_voice_mix(self):
        subprocess.run([self.exe, "legacy"], cwd=self.exe.parent, check=True, timeout=8)

    def test_device_remix(self):
        subprocess.run([self.exe, "remix"], cwd=self.exe.parent, check=True, timeout=8)
