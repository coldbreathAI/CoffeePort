// SPDX-License-Identifier: MPL-2.0
// Synthetic guest, real AX entry points and OSDynLoad lookup.
#include <bit>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#define TRACE(...)
#define WWHD_WW_IMPORT_SCAN(...)
#define HLE_CALL_MARK(...)
#define HLE_BODY_CALL(lib, name, cpu) hle_impl_##lib##_##name(cpu)
struct Cpu;
static void trace_voice_start(Cpu*, uint32_t, uint32_t) {}
#include "audio_host.inc"
static std::vector<uint32_t> callbacks;
struct EndAudioThread {};
static uint32_t guest_call(Cpu*, uint32_t fn, std::initializer_list<uint32_t> args) {
    if (fn == 600) {
        assert(args.size() == 3 && ld32(args.begin()[2]) == 6);
        callbacks.push_back(args.begin()[1]);
        call(hle_find("snduser2", "AXFXDelayExpCallbackDpl2"), {*args.begin(), args.begin()[1]});
        return 0;
    }
    if (fn == 508) throw EndAudioThread{};
    if (fn == 604) {
        st32(ld32(*args.begin()), 0x7777);
        call(imp_snd_core_AXRegisterAuxCallback, {0, 0, 0, 608, 0x8888});
        return 0;
    }
    if (fn == 608) {
        assert(args.begin()[1] == 0x8888 && !ld32(ld32(*args.begin())));
        callbacks.push_back(fn);
        return 0;
    }
    if (fn == 500 || fn == 504) {
        assert(args.size() == 3 && args.begin()[1] == 0xdecaf && !args.begin()[2]);
        callbacks.push_back(*args.begin());
        assert(!call(imp_snd_core_AXIsVoiceRunning, {*args.begin()}));
        if (fn == 504) {
            call(imp_snd_core_AXQuit);
            call(imp_snd_core_AXInit);
            assert(call(imp_snd_core_AXAcquireVoice, {7, 0, 0}) == g_vpb_base);
        }
        return 0;
    }
    if (fn == 400) {
        assert(args.size() == 3);
        const auto info = args.begin()[2], channels = ld32(info), ptrs = *args.begin();
        assert(channels == 6 || channels == 4);
        assert(ld32(info + 4) == 144);
        for (unsigned ch = 1; ch < channels; ++ch)
            assert(ld32(ptrs + ch*4) == ld32(ptrs) + ch*144*4);
        callbacks.push_back(channels);
        return 0;
    }
    assert(args.size() == 0 && (fn == 200 || fn == 300));
    callbacks.push_back(fn);
    assert(call(imp_snd_core_AXUserBegin) == uint32_t(-2));
    if (fn == 200) assert(call(imp_snd_core_AXRegisterFrameCallback, {0}) == fn);
    return 0;
}
static float ldf32(uint32_t p) { return std::bit_cast<float>(ld32(p)); }
static void stf32(uint32_t p, float value) { st32(p, std::bit_cast<uint32_t>(value)); }
#include "hle/ax_reverb.inc"
#include "hle/ax_legacy.inc"


namespace mem {
std::string read_cstr(uint32_t p) { return reinterpret_cast<char*>(ptr(p)); }
}
namespace coffee_metrics { void unresolved(bool) {} }
namespace dispatch {
std::vector<PpcFunc> entries{nullptr};
PpcFunc lookup(uint32_t address) {
    return address < entries.size() ? entries[address] : nullptr;
}
uint32_t register_host(PpcFunc fn, char* label) {
    std::free(label);
    entries.push_back(fn);
    return uint32_t(entries.size() - 1);
}
}
namespace dispatch {
uint32_t register_host(PpcFunc fn, const char*) {
    entries.push_back(fn);
    return uint32_t(entries.size() - 1);
}
}
static uint32_t freed_address;
uint32_t mem_default_alloc(uint32_t size, int32_t align) {
    assert(size == 0x210 && align == 0x40);
    return 0x88800;
}
void mem_default_free(uint32_t address) { freed_address = address; }
#include "hle/ax_hooks.inc"
#include "hle/ax_resources.inc"
#include "hle/ax_expanded.inc"
#include "hle/ax_aliases.inc"
constexpr unsigned g_recomp_import_count = 0;
struct Import { bool is_func; const char *name, *lib; uint32_t addr; };
static const Import g_recomp_imports[1]{};
static void st8(uint32_t p, uint8_t x) { *mem::ptr(p) = x; }
// This fixture links audio imports without a scheduler or guest thread.
// Loader callbacks and stack bounds are exercised by check_coreinit_services.
namespace threads {
bool current_stack_bounds(const Cpu*, uint32_t&, uint32_t&) { return false; }
}
#include "audio_loader.inc"

struct Binding {
    const char *old_module, *module, *symbol;
    PpcFunc original, alias;
};
static const Binding bindings[] = {
#include "audio_entries.inc"
};
static PpcFunc resolve(const char* module, const char* symbol, bool data = false) {
    constexpr uint32_t input = 0x80000, result = 0x80100;
    strcpy(reinterpret_cast<char*>(mem::ptr(input)), module);
    assert(!call(imp_coreinit_OSDynLoad_Acquire, {input, result}));
    const uint32_t handle = ld32(result);
    strcpy(reinterpret_cast<char*>(mem::ptr(input)), symbol);
    st32(result, 0xffffffffu);
    const auto status = call(imp_coreinit_OSDynLoad_FindExport, {handle, data, input, result});
    const auto address = ld32(result);
    assert(status == (address ? 0u : 0xfffffffau));
    return dispatch::entries.at(address);
}
static void exports() {
    for (const auto& entry : bindings) {
        assert(hle_find(entry.old_module, entry.symbol) == entry.original);
        assert(hle_find(entry.module, entry.symbol) == entry.alias);
        assert(resolve(entry.module, entry.symbol) == entry.alias);
        assert(resolve(entry.module, entry.symbol) == entry.alias);
        assert(!resolve(entry.module, entry.symbol, true));
    }
    assert(dispatch::entries.size() == std::size(bindings) + 1);
    constexpr uint32_t hooks = 0x87400;
    call(imp_snduser2_AXFXGetHooks, {hooks, hooks + 4});
    auto alloc = ld32(hooks), release = ld32(hooks + 4);
    assert(alloc && release);
    auto buffer = call(dispatch::lookup(alloc), {0x210});
    call(dispatch::lookup(release), {buffer});
    assert(buffer == 0x88800 && freed_address == buffer);
    call(imp_snd_user_AXFXSetHooks, {0x234, 0x678});
    call(imp_snduser2_AXFXGetHooks, {hooks, hooks + 4});
    assert(ld32(hooks) == 0x234 && ld32(hooks + 4) == 0x678);
    call(imp_snduser2_AXFXSetHooks, {alloc, release});
    call(imp_snd_user_AXFXGetHooks, {hooks, 0xfffffffe});
    assert(ld32(hooks) == 0x234);
    call(imp_snd_user_AXFXGetHooks, {hooks, hooks + 4});
    assert(ld32(hooks) == alloc && ld32(hooks + 4) == release);
    assert(resolve("SndCore2.RPL", "AXInit") == imp_sndcore2_AXInit);
    assert(!resolve("sndcore2", "axinit") && !resolve("snduser2", "AXInit"));
    assert(resolve("sndcore2", "AXInitWithParams") && resolve("sndcore2", "AXDecodeAdpcmData"));
    constexpr uint32_t samples = 0x86000;
    st32(samples, 0x1234abcd);
    assert(!call(resolve("sndcore2", "AXRmtGetSamplesLeft")));
    assert(!call(resolve("sndcore2", "AXRmtGetSamples"), {0, samples, 2}));
    assert(ld32(samples) == 0x1234abcd);
    assert(!call(resolve("sndcore2", "AXRmtGetSamples"), {4, UINT32_MAX-1, 2}));
    assert(!call(resolve("sndcore2", "AXRmtAdvancePtr"), {64}));
    assert(!resolve("sndcore2", "AXInitProfile") && !resolve("sndcore2", "AXGetSwapProfile"));
    assert(resolve("snduser2", "AXFXChorusExpCallback") == imp_snduser2_AXFXChorusExpCallback);
    assert(!resolve("snduser2", "AXFX2ChorusCallback") && !resolve("sndcore2", "MIXInit"));
}
static void render() {
    call(imp_sndcore2_AXInit);
    assert(call(imp_snd_core_AXIsInit));
    g_output.source = audio::OutputSelect::kTv;
    const uint32_t id = call(resolve("SNDCORE2.RPL", "AXAcquireVoice"), {5, 0, 0});
    assert(id && voice(id));
    Cpu cpu{};
    cpu.r[3] = id;
    cpu.f[1].ps0 = .5;
    imp_sndcore2_AXSetVoiceSrcRatio(&cpu);
    assert(!cpu.r[3] && voice(id)->ratio == 0x8000);
    constexpr uint32_t offsets = 0x81000, controls = 0x82000, data = 0x83000;
    st16(offsets, PCM16);
    st16(offsets + 2, 1);
    st32(offsets + 16, data);
    st16(data, 12000);
    call(imp_sndcore2_AXSetVoiceOffsets, {id, offsets});
    call(imp_sndcore2_AXSetVoiceSrcType, {id, 0});
    call(imp_snduser2_MIXInit);
    call(imp_snd_user_MIXAssignChannel, {id});
    st16(controls + 6, 127);
    st16(controls + 8, 127);
    call(imp_snduser2_MIXInitDeviceControl, {id, 0, 0, controls, 0});
    call(resolve("snduser2", "MIXSetInput"), {id, uint32_t(-60)});
    call(imp_snduser2_MIXUpdateSettings);
    call(imp_sndcore2_AXSetVoiceState, {id, 1});
    mix_frame(&cpu);
    mix_frame(&cpu);
    assert(!audio::captured[100] && audio::captured[101] > 6000 && audio::captured[101] < 6020);
    assert(call(imp_snduser2_AXFXMultiChReverbParametersPreset, {controls, 1}));
    assert(call(imp_snduser2_AXFXMultiChReverbInit, {controls, 1, 1}));
    assert(ld32(controls + 0x28) == 32000);
    assert(call(imp_snd_user_AXFXMultiChReverbSettingsUpdate, {controls}));
    call(imp_snduser2_AXFXMultiChReverbShutdown, {controls});
    assert(!call(imp_snduser2_AXFXMultiChReverbSettingsUpdate, {controls}));
    call(imp_snd_core_AXFreeVoice, {id});
    assert(!call(imp_sndcore2_AXIsVoiceRunning, {id}));
    call(imp_sndcore2_AXQuit);
    assert(!call(imp_snd_core_AXIsInit));
}
static void effects() {
    // At 32 kHz a 1 ms delay places the impulse 32 samples into this frame.
    constexpr uint32_t fx = 0x81000, ptrs = 0x82000, data = 0x83000;
    for (unsigned i = 0; i < 3; ++i) {
        st32(fx + 64 + 4*i, 1);
        st32(fx + 76 + 4*i, 0);
        st32(fx + 88 + 4*i, 100);
    }
    assert(!call(imp_snduser2_AXFXDelaySettings, {fx}));
    assert(call(imp_snd_user_AXFXDelayInit, {fx}));
    st32(ptrs, data);
    st32(data, 1000);
    call(imp_snduser2_AXFXDelayCallback, {ptrs, fx});
    assert(!ld32(data) && ld32(data + 32*4) == 1000);
    st32(fx + 64, 2);
    st32(fx + 88, 50);
    assert(call(imp_snduser2_AXFXDelaySettings, {fx}));
    st32(fx + 64, 0);
    assert(!call(imp_snduser2_AXFXDelaySettings, {fx})); // failed update preserves last good settings
    st32(data + 32*4, 0);
    st32(data, 1000);
    call(imp_snd_user_AXFXDelayCallback, {ptrs, fx});
    assert(!ld32(data) && ld32(data + 64*4) == 500);
    assert(call(imp_snduser2_AXFXDelayShutdown, {fx}));
    assert(!call(imp_snd_user_AXFXDelayShutdown, {fx}));
}
static void devices() {
    constexpr uint32_t cb = 0x81000, ctx = cb + 4, opaque = cb + 16;
    call(imp_snd_core_AXInit);
    for (unsigned dev : {0u, 1u}) {
        assert(!call(imp_sndcore2_AXRegisterAuxCallback, {dev, 0, 2, 0x111+dev, 0x222+dev}));
        assert(!call(imp_snd_core_AXGetAuxCallback, {dev, 0, 2, cb, ctx}));
        assert(ld32(cb) == 0x111+dev && ld32(ctx) == 0x222+dev);
        assert(!call(imp_snd_core_AXRegisterAuxCallback, {dev, 0, 2, 0, 0}));
    }
    st32(cb, 0xcafe);
    assert(call(imp_sndcore2_AXGetAuxCallback, {1, 0, 2, cb, UINT32_MAX-3}) == uint32_t(-3));
    assert(call(imp_sndcore2_AXGetAuxCallback, {1, 1, 2, cb, ctx}) == uint32_t(-2));
    assert(call(imp_snd_core_AXGetAuxCallback, {1, 0, 3, cb, ctx}) == uint32_t(-5));
    assert(ld32(cb) == 0xcafe); // second output validation precedes both writes
    call(imp_sndcore2_AXSetAuxReturnVolume, {0, 0, 1, 100});
    assert(call(imp_snd_core_AXGetAuxBReturnVolume) == 100);
    call(imp_sndcore2_AXSetDRCAuxReturnVolume, {70});
    assert(call(imp_snd_core_AXGetDRCAuxReturnVolume) == 70);
    assert(!call(imp_snd_core_AXRegisterFrameCallback, {100}));
    assert(call(imp_sndcore2_AXRegisterCallback, {200}) == 100);
    assert(!call(imp_sndcore2_AXRegisterAppFrameCallback, {300}));
    Cpu cpu{};
    mix_frame(&cpu);
    mix_frame(&cpu);
    assert((callbacks == std::vector<uint32_t>{200, 300, 300}));
    call(imp_sndcore2_AXDeregisterAppFrameCallback, {300});

    st32(opaque, 0xbeef);
    assert(call(imp_snd_core_AXMakeCompressorTable, {0}) == uint32_t(-3));
    assert(call(imp_snd_core_AXSetDeviceCompressorTable, {1, opaque}) == uint32_t(-3));
    assert(!call(imp_snd_core_AXMakeCompressorTable, {opaque}));
    assert(ld32(opaque) == 0xbeef);
    assert(!call(imp_sndcore2_AXSetDeviceCompressorTable, {1, opaque}));
    assert(!call(imp_sndcore2_AXSetDeviceCompressor, {1, 1}));
    int32_t samples[2][kSamples48] = {{12000, 32767, -32767, INT32_MAX, INT32_MIN}};
    apply_device_gain(0, samples, 2, 0x8000);
    assert(samples[0][1] == 32767);
    apply_device_gain(1, samples, 2, 0x8000);
    assert(samples[0][0] == 12000 && samples[0][1] < 32767 && samples[0][1] > 24576);
    assert(samples[0][2] == -samples[0][1] && samples[0][3] > 0 && samples[0][4] < 0);
    call(imp_snd_core_AXQuit);
    call(imp_sndcore2_AXInit);
    assert(call(imp_sndcore2_AXSetDeviceCompressorTable, {1, opaque}) == uint32_t(-3));
    assert(!call(imp_sndcore2_AXRegisterFrameCallback, {0}));
    call(imp_sndcore2_AXQuit);
}

static void voices() {
    call(imp_sndcore2_AXInit);
    assert(call(imp_sndcore2_AXGetInputSamplesPerSec) == 32000);
    assert(call(imp_sndcore2_AXGetInputSamplesPerFrame) == 96);
    assert(!call(imp_sndcore2_AXSetMaxVoices, {1}));
    assert(call(imp_sndcore2_AXGetMaxVoices) == 1);
    const auto id = call(imp_sndcore2_AXAcquireVoice, {2, 0, 0});
    assert(id && call(imp_sndcore2_AXGetNumVoices) == 1);
    Cpu owner{}, other{};
    auto protect = [id](Cpu& cpu, PpcFunc fn) {
        cpu.r[3] = id;
        fn(&cpu);
        return cpu.r[3];
    };
    assert(protect(owner, imp_sndcore2_AXVoiceBegin) == 1);
    assert(protect(owner, imp_snd_core_AXVoiceIsProtected) == 1);
    assert(!protect(other, imp_sndcore2_AXVoiceIsProtected));
    assert(!call(imp_snd_core_AXAcquireVoice, {3, 0, 0}));
    assert(!protect(owner, imp_sndcore2_AXVoiceEnd));
    assert(!protect(owner, imp_snd_core_AXVoiceIsProtected));
    assert(protect(owner, imp_sndcore2_AXUserBegin) == 1);
    assert(protect(owner, imp_snd_core_AXUserBegin) == 2);
    assert(protect(other, imp_sndcore2_AXUserBegin) == 1);
    assert(protect(owner, imp_sndcore2_AXUserIsProtected));
    owner.r[4] = 12;
    protect(owner, imp_snd_core_AXSetVoiceLoopOffset);
    assert(protect(owner, imp_sndcore2_AXVoiceIsProtected));
    other.r[4] = 42;
    protect(other, imp_sndcore2_AXSetVoiceLoopOffset);
    assert(voice(id)->loop_abs == 12); // a competing thread cannot rewrite a protected voice
    assert(protect(owner, imp_sndcore2_AXVoiceBegin) == 1);
    assert(!protect(owner, imp_snd_core_AXVoiceEnd));
    assert(protect(owner, imp_snd_core_AXUserEnd) == 1);
    assert(protect(owner, imp_snd_core_AXVoiceIsProtected));
    assert(!protect(owner, imp_sndcore2_AXUserEnd));
    assert(!protect(owner, imp_snd_core_AXVoiceIsProtected));
    assert(protect(owner, imp_snd_core_AXUserEnd) == uint32_t(-3));
    assert(protect(other, imp_sndcore2_AXUserIsProtected));
    assert(!protect(other, imp_snd_core_AXUserEnd));
    assert(!protect(owner, imp_sndcore2_AXUserIsProtected));
    constexpr uint32_t offsets = 0x81000, data = 0x82000;
    st32(offsets + 16, data);
    st32(offsets + 8, 24);
    st32(offsets + 12, 4);
    for (auto format : {PCM8, PCM16, ADPCM}) {
        st16(offsets, format);
        assert(call(imp_sndcore2_AXCheckVoiceOffsets, {offsets}));
        call(imp_sndcore2_AXSetVoiceOffsets, {id, offsets});
        call(imp_snd_core_AXSetVoiceLoopOffset, {id, 3});
        assert(voice(id)->loop_abs == base_units(format, data) + 3);
        assert(ld32(id + kVpbOffsets + 4) == 3 && ld32(id + kVpbOffsets + 12) == 4);
        call(imp_sndcore2_AXSetVoiceCurrentOffsetEx, {id, 7, data+8});
        assert(voice(id)->cur_abs == base_units(format, data+8) + 7);
    }
    st32(offsets + 12, 25);
    assert(!call(imp_sndcore2_AXCheckVoiceOffsets, {offsets}));
    assert(!call(imp_sndcore2_AXCheckVoiceOffsets, {UINT32_MAX - 3}));
    call(imp_sndcore2_AXSetVoiceVeDelta, {id, uint32_t(-20)});
    assert(voice(id)->ve_delta == -20);
    assert(call(imp_snd_core_AXAcquireVoice, {3, 0, 0}) == id);
    assert(call(imp_sndcore2_AXGetDroppedVoiceCount) == 1);
    call(imp_sndcore2_AXQuit);
}

static void renderer() {
    constexpr uint32_t params=0x80000, offsets=0x81000, data=0x82000, route=0x83000;
    constexpr uint32_t info=0x84000, output=0x85000;
    assert(!call(imp_sndcore2_AXIsAudioOutReady));
    constexpr uint32_t transfer=params+64;
    assert(call(imp_coreinit___OSGetTransitionAudioBuffer,{transfer,transfer+4})==UINT32_MAX);
    assert(!ld32(transfer) && !ld32(transfer+4));
    call(imp_coreinit___OSSetTransitionAudioSize,{128});
    assert(!call(imp_coreinit___OSGetTransitionAudioBuffer,{transfer,transfer+4}));
    const auto block=ld32(transfer);
    assert(block && !(block&63) && ld32(transfer+4)==128);
    st32(block,0xaabbccdd);
    call(imp_coreinit___OSSetTransitionAudioSize,{8192});
    call(imp_coreinit___OSSetTransitionAudioSize,{UINT32_MAX});
    assert(!call(imp_coreinit___OSGetTransitionAudioBuffer,{transfer,transfer+4}));
    assert(ld32(transfer+4)==8192 && ld32(ld32(transfer))==0xaabbccdd && !ld32(block));
    assert(call(imp_coreinit___OSGetTransitionAudioBuffer,{transfer,transfer})==UINT32_MAX);
    call(imp_coreinit___OSSetTransitionAudioSize,{0});
    assert(!ld32(ld32(transfer)));
    st32(params, 2);
    assert(call(imp_sndcore2_AXInitWithParams, {params})==uint32_t(-2));
    st32(params,1); st32(params+4,1);
    assert(call(imp_sndcore2_AXInitWithParams, {params})==uint32_t(-3));
    st32(params+4,0); st32(params+8,2);
    assert(call(imp_sndcore2_AXInitWithParams, {params})==uint32_t(-4));
    assert(!call(imp_sndcore2_AXIsInit));
    st32(params, 1);
    st32(params+8, 1);
    call(imp_sndcore2_AXInitWithParams, {params});
    assert(call(imp_sndcore2_AXIsAudioOutReady));
    assert(call(imp_sndcore2_AXInitWithParams, {params})==uint32_t(-1));
    constexpr auto current=params+32;
    st32(current+12,0xa5a5a5a5);
    call(imp_sndcore2_AXGetCurrentParams,{current});
    assert(ld32(current)==1 && !ld32(current+4) && ld32(current+8)==1 && ld32(current+12)==0xa5a5a5a5);
    call(imp_sndcore2_AXGetCurrentParams,{0xfffffffc});
    assert(call(imp_sndcore2_AXGetRendererFreq) == 1);
    assert(call(imp_sndcore2_AXGetInputSamplesPerSec) == 48000);
    assert(call(imp_sndcore2_AXGetInputSamplesPerFrame) == 144);
    assert(!call(imp_sndcore2_AXSetDefaultMixerSelect, {2}));
    const auto id = call(imp_sndcore2_AXAcquireVoice, {1, 0, 0});
    assert(call(imp_sndcore2_AXGetVoiceMixerSelect, {id}) == 2);
    assert(!call(imp_sndcore2_AXSetVoiceMixerSelect, {id,1}));
    assert(call(imp_sndcore2_AXGetDefaultMixerSelect) == 2);
    assert(call(imp_sndcore2_AXGetVoiceMixerSelect, {id}) == 1);
    st16(offsets, PCM16);
    st16(offsets+2, 1);
    st32(offsets+16, data);
    st16(data, 12000);
    st16(route, 0x8000);
    call(imp_sndcore2_AXSetVoiceOffsets, {id, offsets});
    call(imp_sndcore2_AXSetVoiceSrcType, {id, 0});
    assert(!call(imp_sndcore2_AXSetVoiceInitialTimeDelay, {id, 150}));
    for (unsigned d : {0u, 1u}) {
        assert(!call(imp_sndcore2_AXSetVoiceDeviceMix, {id, d, 0, route}));
        assert(!call(imp_sndcore2_AXSetDeviceUpsampleStage, {d, 1}));
        assert(!call(imp_sndcore2_AXRegisterAuxCallback, {d, 0, 2, 400, 0}));
    }
    call(imp_sndcore2_AXSetVoiceState, {id, 1});
    g_output.source = audio::OutputSelect::kTv;
    Cpu cpu{};
    mix_frame(&cpu);
    for (int i=0; i<288; ++i) assert(!audio::captured[i]);
    mix_frame(&cpu);
    for (int i=0; i<144; ++i) {
        assert(audio::captured[2*i] == (i<6 ? 0 : 12000));
        assert(!audio::captured[2*i+1]);
    }
    assert(!callbacks.empty() && callbacks.front() == 6);
    assert(call(imp_sndcore2_AXGetVoiceLoopCount, {id}) == 138);
    g_output.source = audio::OutputSelect::kGamePad;
    call(imp_sndcore2_AXSetDRCVSMode, {1});
    cpu.r[3]=0;
    cpu.f[1].ps0=.5;
    imp_sndcore2_AXSetDRCVSOutputGain(&cpu);
    mix_frame(&cpu);
    assert(audio::captured[286] == 6000);
    audio::vpad_level=0;
    mix_frame(&cpu);
    assert(!audio::captured[286]);
    g_output.source = audio::OutputSelect::kTv;
    mix_frame(&cpu);
    assert(audio::captured[286]==12000);
    g_output.source = audio::OutputSelect::kGamePad;
    audio::vpad_level=255;
    cpu.f[1].ps0=.125;
    imp_sndcore2_AXSetDRCVSLimiterThreshold(&cpu);
    call(imp_sndcore2_AXSetDRCVSLimiter, {1});
    mix_frame(&cpu);
    assert(audio::captured[286] == 4095);
    assert(std::find(callbacks.begin(), callbacks.end(), 4) != callbacks.end());
    assert(ld16(G.tv_param+6) == 144 && ld16(G.drc_param+6) == 144);
    assert(ld32(G.tv_ptrs+4)-ld32(G.tv_ptrs) == 144*4);

    constexpr uint32_t fx=0x86000, ptrs=0x87000, plane=0x88000;
    for (unsigned i=0; i<3; ++i) {
        st32(fx + 64 + 4*i, 1);
        st32(fx + 88 + 4*i, 100);
    }
    assert(call(imp_snduser2_AXFXDelayInit, {fx}));
    st32(ptrs, plane);
    st32(plane, 1500);
    st32(plane+95*4, 2250);
    st32(plane+144*4, 0x11223344);
    call(imp_snduser2_AXFXDelayCallback, {ptrs,fx});
    assert(!ld32(plane) && ld32(plane+48*4)==1500);
    assert(!ld32(plane+95*4) && ld32(plane+143*4)==2250);
    assert(ld32(plane+144*4)==0x11223344);
    call(imp_sndcore2_AXQuit);
    call(imp_sndcore2_AXInitEx, {0});
    assert(!call(imp_sndcore2_AXGetRendererFreq));
    assert(call(imp_sndcore2_AXGetInputSamplesPerFrame) == 96);
    st32(plane, 900);
    st32(plane+96*4, 0x12344321);
    call(imp_snduser2_AXFXDelayCallback, {ptrs,fx});
    assert(ld32(plane)==900 && ld32(plane+96*4)==0x12344321);
    assert(call(imp_snduser2_AXFXDelaySettings,{fx}));
    call(imp_snduser2_AXFXDelayCallback, {ptrs,fx});
    assert(!ld32(plane) && ld32(plane+32*4)==900 && ld32(plane+96*4)==0x12344321);
    assert(call(imp_snduser2_AXFXDelayShutdown,{fx}));
    int32_t impulse[96]{}, linear[144]{}, cubic[144]{};
    impulse[10]=12000;
    upsample(impulse,linear,g_up_hist[0],0);
    assert(!call(imp_sndcore2_AXSetDeviceLinearUpsampler,{0,0,0}));
    upsample(impulse,cubic,g_up_hist[0],0);
    assert(linear[16]==12000 && cubic[16]==12000 && linear[15]!=cubic[15]);
    assert(call(imp_sndcore2_AXSetDeviceLinearUpsampler,{2,0,0})==uint32_t(-5));
    call(imp_sndcore2_AXQuit);

    st16(data, 0x001f);
    st32(info, 2);
    st32(info+4, 4);
    st32(info+20, 3);
    st32(output+4, 0x12345678);
    assert(call(imp_sndcore2_AXDecodeAdpcmData, {data, info, 4, output}) == 2);
    assert(ld32(output) == 0x0001ffff && ld32(output+4) == 0x12345678);
    st16(info+12, 1);
    st32(info+16, 2);
    assert(call(imp_sndcore2_AXDecodeAdpcmData, {data, info, 4, output}) == 4);
    assert(ld32(output+4) == 0x0001ffff);
    st32(info+4, 3);
    assert(!call(imp_sndcore2_AXDecodeAdpcmData, {data, info, 4, output}));
    assert(!call(imp_sndcore2_AXDecodeAdpcmData, {data, info, 4, UINT32_MAX-1}));
}
static void remote() {
    constexpr uint32_t params=0x80000, offsets=0x81000, data=0x82000;
    constexpr uint32_t route=0x83000, out=0x84000;
    for (unsigned rate : {0u,1u}) {
        st32(params,rate);
        call(imp_sndcore2_AXInitWithParams,{params});
        const auto id=call(imp_sndcore2_AXAcquireVoice,{1,0,0});
        st16(offsets,PCM16);
        st16(offsets+2,1);
        st32(offsets+16,data);
        st16(data,12000);
        call(imp_sndcore2_AXSetVoiceOffsets,{id,offsets});
        call(imp_sndcore2_AXSetVoiceSrcType,{id,0});
        call(imp_snd_core_AXSetVoiceRmtOn,{id,1});
        st16(route,0x8000);
        assert(!call(imp_sndcore2_AXSetVoiceDeviceMix,{id,2,0,route}));
        assert(!call(imp_sndcore2_AXSetVoiceDeviceMix,{id,2,2,route}));
        assert(!call(imp_sndcore2_AXSetDeviceVolume,{2,2,0x4000}));
        assert(call(imp_sndcore2_AXSetVoiceDeviceMix,{id,2,4,route})==uint32_t(-2));
        assert(call(imp_sndcore2_AXSetVoiceDeviceMix,{id,2,1,UINT32_MAX-1})==uint32_t(-3));
        call(imp_sndcore2_AXSetVoiceState,{id,1});
        Cpu cpu{};
        mix_frame(&cpu);
        assert(call(imp_sndcore2_AXRmtGetSamplesLeft)==9);
        assert(!call(imp_sndcore2_AXRmtGetSamples,{0,UINT32_MAX-1,2}));
        assert(!call(imp_sndcore2_AXRmtGetSamples,{4,out,2}));
        st16(out+18,0xabcd);
        assert(call(imp_sndcore2_AXRmtGetSamples,{0,out,UINT32_MAX})==9);
        for (int i=0;i<9;++i) assert(ld16(out+i*2)==12000);
        assert(ld16(out+18)==0xabcd);
        assert(call(imp_snd_core_AXRmtGetSamples,{2,out,2})==2);
        assert(ld16(out)==6000 && ld16(out+2)==6000 && ld16(out+4)==12000);
        assert(call(imp_sndcore2_AXRmtGetSamples,{1,out,1})==1 && !ld16(out));
        assert(call(imp_snd_core_AXRmtAdvancePtr,{5})==5);
        assert(call(imp_sndcore2_AXRmtGetSamplesLeft)==4);
        st16(data,uint16_t(-3500));
        mix_frame(&cpu);
        assert(call(imp_sndcore2_AXRmtGetSamples,{0,out,13})==13);
        assert(ld16(out+6)==12000 && int16_t(ld16(out+8))==-3500);
        assert(call(imp_sndcore2_AXRmtAdvancePtr,{999})==13);
        for (int i=0;i<35;++i) {
            st16(data,i);
            mix_frame(&cpu);
        }
        assert(call(imp_sndcore2_AXRmtGetSamplesLeft)==AxRemote::capacity);
        assert(call(imp_sndcore2_AXRmtGetSamples,{0,out,AxRemote::capacity})==AxRemote::capacity);
        assert(ld16(out)==3 && ld16(out+2*AxRemote::capacity-2)==34);
        call(imp_sndcore2_AXSetVoiceRmtOn,{id,0});
        call(imp_sndcore2_AXRmtAdvancePtr,{UINT32_MAX});
        mix_frame(&cpu);
        assert(!call(imp_sndcore2_AXRmtGetSamplesLeft));
        call(imp_sndcore2_AXSetVoiceRmtOn,{id,1});
        call(imp_sndcore2_AXFreeVoice,{id});
        assert(call(imp_sndcore2_AXAcquireVoice,{1,0,0})==id);
        assert(!g_remote.route[0].on && !g_remote.route[0].mix[0].vol);
        call(imp_sndcore2_AXQuit);
    }
}
static void legacy_mix() {
    call(imp_sndcore2_AXInit);
    call(imp_snduser2_MIXInit);
    const auto id = call(imp_sndcore2_AXAcquireVoice, {1, 0, 0});
    constexpr uint32_t sp = 0x80000, offsets = 0x81000, data = 0x82000;
    st16(offsets, PCM16);
    st16(offsets + 2, 1);
    st32(offsets + 16, data);
    st16(data, 12000);
    call(imp_sndcore2_AXSetVoiceOffsets, {id, offsets});
    call(imp_sndcore2_AXSetVoiceSrcType, {id, 0});
    Cpu cpu{};
    cpu.r[1] = UINT32_MAX-3;
    cpu.r[3] = id;
    imp_snd_user_MIXInitChannel(&cpu);
    assert(!assigned_channel(id));
    cpu.r[1] = sp;
    cpu.r[4] = 1;
    cpu.r[6] = 0;
    cpu.r[7] = cpu.r[8] = uint32_t(-960);
    cpu.r[9] = 0;
    cpu.r[10] = 127;
    cpu.r[11] = 45;
    st32(sp + 8, uint32_t(-60));
    imp_snd_user_MIXInitChannel(&cpu);
    call(imp_snd_user_MIXDRCInitChannel, {id, 0, uint32_t(-960), 127, 0});
    assert(call(imp_snduser2_MIXGetFader, {id}) == uint32_t(-60));
    assert(call(imp_snduser2_MIXGetDevicePan, {id, 1, 0}) == 127);
    assert(!call(imp_snduser2_MIXAuxAIsPostFader, {id}));
    call(imp_snduser2_MIXUpdateSettings);
    call(imp_sndcore2_AXSetVoiceState, {id, 1});
    g_output.source = audio::OutputSelect::kTv;
    mix_frame(&cpu);
    mix_frame(&cpu);
    assert(audio::captured[100] > 6000 && audio::captured[100] < 6020 && !audio::captured[101]);
    assert(voice(id)->tv[0][1].vol == 0x7fff);
    call(imp_snduser2_MIXDeviceAuxPostFader, {id, 0, 0, 0});
    assert(call(imp_snduser2_MIXAuxAIsPostFader, {id}));
    call(imp_snduser2_MIXUpdateSettings);
    call(imp_snd_core_AXSetMasterDRCVolume, {0x4000});
    assert(call(imp_sndcore2_AXGetMasterDRCVolume) == 0x4000);
    assert(call(imp_sndcore2_AXGetMasterVolume) == 0x8000);
    g_output.source = audio::OutputSelect::kGamePad;
    mix_frame(&cpu);
    mix_frame(&cpu);
    assert(voice(id)->tv[0][1].vol == 16422);
    assert(!audio::captured[100] && audio::captured[101] == 5999);
    assert(!call(imp_sndcore2_AXSetDeviceVolume, {1, 0, 0x8000}));
    mix_frame(&cpu);
    assert(audio::captured[101] == 11999);
    call(imp_snduser2_MIXDRCAdjustPan, {id, uint32_t(-200)});
    call(imp_snduser2_MIXAdjustDeviceFader, {id, 1, 0, uint32_t(-60)});
    assert(!call(imp_snduser2_MIXDRCGetPan, {id}));
    assert(call(imp_snduser2_MIXDRCGetFader, {id}) == uint32_t(-60));
    call(imp_snduser2_MIXMute, {id});
    assert(call(imp_snduser2_MIXIsMute, {id}));
    call(imp_snduser2_MIXUpdateSettings);
    mix_frame(&cpu);
    mix_frame(&cpu);
    assert(!audio::captured[100] && !audio::captured[101]);
    call(imp_snduser2_MIXUnMute, {id});
    call(imp_snduser2_MIXUpdateSettings);
    mix_frame(&cpu);
    mix_frame(&cpu);
    assert(audio::captured[100] > 6000 && !audio::captured[101]);
    call(imp_snd_user_MIXQuit);
    assert(!assigned_channel(id) && call(imp_sndcore2_AXIsVoiceRunning, {id}));
    call(imp_sndcore2_AXQuit);
}
#include "check_ax_multivoice.inc"
#include "check_ax_output.inc"
#include "check_ax_expanded.inc"
#include "check_ax_shapes.inc"

int main(int argc, char** argv) {
    assert(argc == 2);
    if (!strcmp(argv[1], "exports")) exports();
    else if (!strcmp(argv[1], "render")) render();
    else if (!strcmp(argv[1], "devices")) devices();
    else if (!strcmp(argv[1], "effects")) effects();
    else if (!strcmp(argv[1], "voices")) voices();
    else if (!strcmp(argv[1], "renderer")) renderer();
    else if (!strcmp(argv[1], "remote")) remote();
    else if (!strcmp(argv[1], "legacy_mix")) legacy_mix();
    else if (!strcmp(argv[1], "groups")) multi_cases::channels();
    else if (!strcmp(argv[1], "slots")) multi_cases::reservation();
    else if (!strcmp(argv[1], "pool")) multi_cases::snapshot();
    else if (!strcmp(argv[1], "query")) ax_output_tests::controls();
    else if (!strcmp(argv[1], "pcm")) ax_output_tests::output();
    else if (!strcmp(argv[1], "assets")) ax_output_tests::resources();
    else if (!strcmp(argv[1], "expanded")) expanded_effects();
    else if (!strcmp(argv[1], "shapes")) aux_shapes::run();
    else if (!strcmp(argv[1], "aux")) aux_shapes::bus();
    else if (!strcmp(argv[1], "resizing")) aux_shapes::multich();
    else if (!strcmp(argv[1], "scalars")) aux_shapes::scalars();
    else if (!strcmp(argv[1], "ranges")) ax_output_tests::source_ranges();
    else std::abort();
}
