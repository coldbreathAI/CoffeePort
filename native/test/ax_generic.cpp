// Linux host test, no audio device or title data required. Build with
// -std=c++20 -O2 -Inative/include -Inative/src -ffunction-sections
// -fdata-sections -Wl,--gc-sections -pthread
#define NEXO_GENERIC 1
#include "../src/hle/ax.cpp"
#include "../src/hle/snd_user.cpp"
#include <cassert>

HleReg::HleReg(const char*, const char*, PpcFunc) {}
void log_msg(const char*, ...) {}
void audio::flush() {}  // no host audio device in this test
uint64_t timebase::now() { return 1; }
static uint32_t last_callback = 0;
static std::vector<uint32_t> last_args;
uint32_t guest_call(Cpu*, uint32_t addr, std::initializer_list<uint32_t> args) {
    last_callback = addr;
    last_args = args;
    return 0;
}
static Cpu cpu{};
static uint32_t call(PpcFunc fn, std::initializer_list<uint32_t> args) {
    std::copy(args.begin(), args.end(), cpu.r + 3);
    fn(&cpu);
    return cpu.r[3];
}
constexpr uint32_t base = 0x10000000;
static void check_voices() {
    assert(!call(imp_snd_core_AXIsInit, {}));
    g_vpb_base = base;
    for (int i = 0; i < kMaxVoices; ++i) g_voices[i].vpb = base + kVpbSize * i;
    g_running = true;
    assert(call(imp_snd_core_AXIsInit, {}));
    assert(call(imp_snd_core_AXSetMaxVoices, {1}) == 0);
    assert(call(imp_snd_core_AXRegisterExceedCallback, {77}) == 0);
    assert(call(imp_snd_core_AXRegisterExceedCallback, {0}) == 77);
    const uint32_t id = call(imp_snd_core_AXAcquireVoice, {5, 33, 99});
    assert(id == base && ld32(id + 0x20) == 33 && ld32(id + 0x24) == 99);
    assert(!ld32(id + 0x48) && !call(imp_snd_core_AXAcquireVoice, {5, 0, 0}));
    assert(call(imp_snd_core_AXVoiceBegin, {id}) == 1);
    assert(call(imp_snd_core_AXVoiceBegin, {id}) == 2);
    Cpu other{};
    other.r[3] = id;
    imp_snd_core_AXVoiceEnd(&other);
    assert(int32_t(other.r[3]) == -1);
    assert(!call(imp_snd_core_AXAcquireVoice, {7, 0, 0}));
    assert(call(imp_snd_core_AXVoiceEnd, {id}) == 1);
    assert(!call(imp_snd_core_AXVoiceEnd, {id}));
    assert(call(imp_snd_core_AXAcquireVoiceEx, {7, 34, 20}) == id);
    assert(last_callback == 33 && last_args == std::vector<uint32_t>{id});
    assert(!ld32(id + 0x20) && ld32(id + 0x48) == 34);
    assert(call(imp_snd_core_AXAcquireVoice, {9, 0, 0}) == id);
    assert(last_callback == 34 && (last_args == std::vector<uint32_t>{id, 20, 0}));
    constexpr uint32_t offsets = base + 0x4000, data = base + 0x4200;
    for (auto format : {PCM16, PCM8, ADPCM}) {
        st16(offsets, format);
        st16(offsets + 2, 0);
        st32(offsets + 4, 2);
        st32(offsets + 8, 41);
        st32(offsets + 12, 0);
        st32(offsets + 16, data);
        call(imp_snd_core_AXSetVoiceOffsets, {id, offsets});
        call(imp_snd_core_AXSetVoiceCurrentOffset, {id, 2});
        call(imp_snd_core_AXSetVoiceEndOffset, {id, 3});
        assert(ld32(id + 0x34 + 8) == 3 && ld32(id + 0x34 + 12) == 2);
        call(imp_snd_core_AXSetVoiceState, {id, 1});
        assert(call(imp_snd_core_AXIsVoiceRunning, {id}) == 1);
        st16(data + 4, 17);
        st8(data + 2, 11);
        st8(data + 1, 0x61);
        const auto first = next_sample(g_voices[0]);
        assert(first == (format == PCM16 ? 17 : format == PCM8 ? 11 << 8 : 6));
        next_sample(g_voices[0]);
        assert(!call(imp_snd_core_AXIsVoiceRunning, {id}));
    }
    call(imp_snd_core_AXFreeVoice, {id});
    assert(!call(imp_snd_core_AXIsVoiceRunning, {id}));
    call(imp_snd_core_AXQuit, {});
}

static void check_reverb(uint32_t rate, uint32_t preset) {
    const uint32_t fx = base + 0x5000, info = fx + 0x300, ptrs = fx + 0x320;
    const uint32_t data = base + 0x6000, samples = rate == 1 ? 96 : 144;
    st32(info, 6);
    st32(info + 4, samples);
    for (uint32_t ch = 0; ch < 6; ++ch) st32(ptrs + ch * 4, data + ch * 1024);
    assert(call(imp_snd_user_AXFXMultiChReverbParametersPreset, {fx, preset}) == 1);
    assert(call(imp_snd_user_AXFXMultiChReverbInit, {fx, 1, rate}) == 1);
    assert(ld32(fx + 0x24) == 1 && ld32(fx + 0x28) == (rate == 1 ? 32000u : 48000u));
    unsigned long long energy[6]{}, late = 0, last = 0;
    for (int frame = 0; frame < 1800; ++frame) {
        memset(mem::ptr(data), 0, 6144);
        if (!frame) st32(data, 31000);
        call(imp_snd_user_AXFXMultiChReverbCallback, {ptrs, fx, info});
        for (int ch = 0; ch < 6; ++ch) {
            for (unsigned i = 0; i < samples; ++i) {
                const int v = int32_t(ld32(data + ch * 1024 + i * 4));
                assert(std::abs(v) <= 31000);
                energy[ch] += std::abs(v);
                if (frame > 30 && frame <= 60) late += std::abs(v);
                if (frame >= 1770) last += std::abs(v);
            }
        }
    }
    assert(late > 0 && last < late);
    for (auto v : energy) assert(v > 0);
    assert(energy[0] > energy[1]);
    st32(fx + 0x10, 0x7FC00000);
    assert(call(imp_snd_user_AXFXMultiChReverbSettingsUpdate, {fx}) == 1);
    memset(mem::ptr(data), 0, 6144);
    call(imp_snd_user_AXFXMultiChReverbCallback, {ptrs, fx, info});
    for (unsigned i = 0; i < 6144; i += 4) assert(ld32(data + i) == 0);
    call(imp_snd_user_AXFXMultiChReverbShutdown, {fx});
    assert(!call(imp_snd_user_AXFXMultiChReverbSettingsUpdate, {fx}));
}
int main() {
    assert(mmap(mem::ptr(base), 0x10000, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == mem::ptr(base));
    check_voices();
    for (unsigned rate : {1u, 2u})
        for (unsigned preset = 1; preset <= 5; ++preset) check_reverb(rate, preset);
    std::puts("AX: voice callbacks, ownership, 3 formats, 5 rooms, 6 channels at 32/48 kHz passed");
}
