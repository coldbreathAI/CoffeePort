// g++ -std=gnu++20 -O2 -pthread -ffunction-sections -fdata-sections
//     -Inative/include -Inative/src native/test/ax_legacy.cpp -Wl,--gc-sections
#define NEXO_GENERIC 1
#include "../src/hle/ax.cpp"
#include "../src/hle/snd_user.cpp"
#include <cassert>
#include <map>
#include <sys/mman.h>

HleReg::HleReg(const char*, const char*, PpcFunc) {}
void log_msg(const char*, ...) {}
void audio::flush() {}  // no host audio device in this test
uint64_t timebase::now() { return 1; }
uint32_t guest_call(Cpu*, uint32_t, std::initializer_list<uint32_t>) { return 0; }

namespace {
constexpr uint32_t fx = mem::kMem2Start, ptrs = fx + 0x300, pcm = fx + 0x400;
uint32_t call(const std::string& name, uint32_t a, uint32_t b = 0) {
    // Keep AXInit and its host device dependencies out of this isolated test.
#define FX(Name, Suffix) \
    {"AXFX" #Name "Init" #Suffix, imp_snd_user_AXFX##Name##Init##Suffix}, \
    {"AXFX" #Name "Shutdown" #Suffix, imp_snd_user_AXFX##Name##Shutdown##Suffix}, \
    {"AXFX" #Name "Callback" #Suffix, imp_snd_user_AXFX##Name##Callback##Suffix}
    static const std::map<std::string,PpcFunc> fns = {
        {"AXGetDRCVSMode", imp_snd_core_AXGetDRCVSMode},
        {"AXSetDRCVSMode", imp_snd_core_AXSetDRCVSMode},
        {"AXQuit", imp_snd_core_AXQuit},
        FX(Delay,), FX(Delay,Dpl2), FX(Chorus,), FX(Chorus,Dpl2),
        FX(ReverbStd,), FX(ReverbStd,Dpl2), FX(ReverbHi,), FX(ReverbHi,Dpl2),
    };
#undef FX
    Cpu c{};
    c.r[3] = a;
    c.r[4] = b;
    fns.at(name)(&c);
    return c.r[3];
}
void check_surround() {
    assert(!call("AXGetDRCVSMode", fx) && ld32(fx) == 0);
    assert(call("AXGetDRCVSMode", 0) && call("AXGetDRCVSMode", 0xfffffffe));
    st32(pcm + 4 * (2 * 144 + 12), 32768);
    st32(pcm + 4 * (3 * 144 + 17), uint32_t(-16384));
    int32_t result[4][144]{};
    final_mix_gamepad(pcm, 144, result);
    assert(!result[0][12] && !result[1][17]);
    assert(!call("AXSetDRCVSMode", 1));
    assert(!call("AXGetDRCVSMode", fx) && ld32(fx) == 1);
    final_mix_gamepad(pcm, 144, result);
    assert(result[0][12] == 23170 && result[1][17] == -11585);
    assert(!result[0][17] && !result[1][12]);
    st32(pcm + 4 * 12, 20000);
    final_mix_gamepad(pcm, 144, result);
    assert(result[0][12] == 32767);
    assert(call("AXSetDRCVSMode", 0xffffffff));
    assert(!call("AXGetDRCVSMode", fx) && ld32(fx) == 1);
    call("AXQuit", 0);
    assert(!call("AXGetDRCVSMode", fx) && !ld32(fx));
}
void check_fx(std::string name, bool four) {
    const std::string suffix = four ? "Dpl2" : "";
    const auto init = "AXFX" + name + "Init" + suffix;
    const auto callback = "AXFX" + name + "Callback" + suffix;
    const auto shutdown = "AXFX" + name + "Shutdown" + suffix;
    constexpr uint32_t stride = 512;
    const unsigned channels = four ? 4 : 3;
    std::memset(mem::ptr(fx), 0, 0x2000);
    for (unsigned ch = 0; ch < channels; ++ch) st32(ptrs + ch*4, pcm + ch*stride);
    if (name == "Chorus") {
        const auto start = fx + (four ? 180 : 160);
        st32(start, 10); st32(start+4, 8); st32(start+8, 320);
    } else if (name == "Delay") {
        const auto start = fx + (four ? 84 : 64);
        st32(start, 0xffffffff);
        assert(!call(init, fx));
        for (unsigned ch = 0; ch < channels; ++ch) {
            st32(start+ch*4, 6);
            st32(start+(channels+ch)*4, 50);
            st32(start+(2*channels+ch)*4, 100);
        }
    } else {
        const bool hi = name == "ReverbHi";
        const auto start = fx + (hi ? (four ? 376 : 328) : (four ? 260 : 232));
        stf32(start, .65f); stf32(start+4, .9f);
        stf32(start+8, .8f); stf32(start+12, .5f);
        if (hi) stf32(start+16, .2f);
        stf32(start+(hi ? 20 : 16), .005f);
    }
    assert(!call(init, 0) && !call(init, 0xfffffffc));
    assert(call(init, fx));
    uint64_t energy[4]{}, tail = 0;
    for (unsigned frame = 0; frame < 500; ++frame) {
        std::memset(mem::ptr(pcm), 0, 4*stride);
        for (unsigned ch = 0; ch < channels; ++ch) {
            st32(pcm + ch*stride + 96*4, 0xDEADBEEF);
            if (!frame) st32(pcm + ch*stride, uint32_t(ch & 1 ? -20000 : 20000));
        }
        call(callback, ptrs, fx);
        if (name == "Delay" && frame <= 4) {
            const int expected = frame == 2 ? 20000 : frame == 4 ? 10000 : 0;
            assert(int32_t(ld32(pcm)) == expected);
            assert(int32_t(ld32(pcm + stride)) == -expected);
        }
        for (unsigned ch = 0; ch < channels; ++ch) {
            for (unsigned i = 0; i < 96; ++i) {
                const auto n = std::abs(int32_t(ld32(pcm + ch*stride + i*4)));
                assert(n <= 32768);
                if (frame) energy[ch] += n;
                if (frame > 485) tail += n;
            }
            assert(ld32(pcm + ch*stride + 96*4) == 0xDEADBEEF);
        }
    }
    for (unsigned ch = 0; ch < channels; ++ch) assert(energy[ch] > 0);
    assert(!tail);
    st32(pcm, 137);
    const auto last = ptrs + (channels-1)*4;
    st32(last, 0xfffffff0);
    call(callback, ptrs, fx);
    assert(ld32(pcm) == 137); // each pointer checked before writing the first channel
    st32(last, pcm+(channels-1)*stride);
    assert(call(shutdown, fx));
    call(callback, ptrs, fx);
    assert(ld32(pcm) == 137 && ax_legacy::effects.empty());
}
}
int main() {
    assert(mmap(mem::ptr(fx), 0x2000, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == mem::ptr(fx));
    check_surround();
    for (auto name : {"Chorus","Delay","ReverbStd","ReverbHi"})
        for (bool four : {false,true}) check_fx(name,four);
    std::puts("AX legacy: DRC surround, 8 FX paths, delay timing, impulse tails and buffer bounds passed");
}
