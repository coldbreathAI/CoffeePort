#include "../game_clock.h"
// snd_core (AX): voices, the 3 ms audio frame, mixing and output.
//
// Every 3 ms (96 or 144 samples) each playing voice is decoded (ADPCM/PCM16/PCM8),
// resampled, run through its volume envelope and filters and mixed into the buses (main + 3 aux)
// of two devices: the TV and the (first) GamePad, each with its own device mix per voice. The
// game's aux effects (reverb...) and final-mix callbacks run on each device's result, which is
// upsampled to 48 kHz and sent to the host as stereo or discrete 5.1: the TV, or in Off-TV Play (the game moves
// its sound to the GamePad) TV + GamePad (audio_output_mode.h).
// Behaviour follows Cemu's snd_core (ax_mix.cpp, ax_ist.cpp, ax_aux.cpp).
#include "../platform/host.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "../audio_output_mode.h"
#include "guest_addr.h"
#include "../audio_out.h"
#include "../audio_channels.h"
#include "../dsp_overload_guard.h"
#include "../runtime.h"

#ifdef NEXO_GENERIC
#include "coreinit_generic_range.inc"
#include "../service_callback.h"
#endif


namespace {

constexpr int kMaxVoices = 96;
constexpr int kSamples = 96;       // per frame at 32 kHz
constexpr int kSamples48 = 144;    // per frame at 48 kHz
constexpr int kTvChannels = 6, kDrcChannels = 4, kBuses = 4, kAuxBuses = 3;
constexpr auto kFramePeriod = std::chrono::microseconds(3000);

// AXVPB (guest) offsets
constexpr uint32_t kVpbIndex = 0x00, kVpbState = 0x04, kVpbPriority = 0x1C, kVpbCallback = 0x20, kVpbUser = 0x24,
                   kVpbOffsets = 0x34, kVpbCallbackEx = 0x48;
constexpr uint32_t kVpbSize = 0x58;

enum Format : uint16_t { ADPCM = 0, PCM16 = 0x0A, PCM8 = 0x19 };
enum FilterMode : uint16_t { FILTER_TAP = 0, FILTER_LINEAR = 1, FILTER_NONE = 2 };

struct ChMix {
    uint16_t vol = 0;
    int16_t delta = 0;
};

struct Voice {
    bool acquired = false;
    uint32_t vpb = 0;
    uint32_t state = 0;  // 1 = playing
    uint16_t type = 0;   // 0 normal, 1 stream (keeps ADPCM history across loops)
    // offsets, absolute in format units (bytes / halfwords / nibbles) like the DSP sees them
    uint16_t format = 0, loop = 0;
    uint32_t loop_abs = 0, end_abs = 0, cur_abs = 0, samples = 0;
    uint32_t loop_count = 0;
    // ADPCM decoder
    int16_t coef[16] = {};
    uint16_t scale = 0;
    int16_t yn1 = 0, yn2 = 0;
    uint16_t loop_scale = 0;
    int16_t loop_yn1 = 0, loop_yn2 = 0;
    // sample rate conversion (16.16 ratio)
    uint16_t filter = FILTER_TAP;
    uint32_t ratio = 0x10000, frac = 0;
    int32_t prev = 0, cur = 0;
    // volume envelope
    uint16_t ve_vol = 0x8000;
    int16_t ve_delta = 0;
    // filters
    uint16_t lpf_on = 0;
    int16_t lpf_yn1 = 0, lpf_a0 = 0, lpf_b0 = 0;
    uint16_t bq_on = 0;
    int16_t bq_b0 = 0, bq_b1 = 0, bq_b2 = 0, bq_a1 = 0, bq_a2 = 0;
    float bq_xn1 = 0, bq_xn2 = 0, bq_yn1 = 0, bq_yn2 = 0;
    // TV device mix: [channel][bus]
    ChMix tv[kTvChannels][kBuses];
    // (the GamePad device mix is g_drc.mix: Voice keeps its layout in save states)
};

std::mutex g_ax_mutex;
Voice g_voices[kMaxVoices];
uint32_t g_vpb_base = 0;
uint32_t g_app_frame_cb[64] = {};
#ifdef NEXO_GENERIC
uint64_t g_app_frame_epoch[64]{};
#endif
uint32_t g_final_mix_cb[3] = {};
uint32_t g_aux_cb[kAuxBuses] = {}, g_aux_user[kAuxBuses] = {};
uint16_t g_aux_return[kAuxBuses] = {0x8000, 0x8000, 0x8000};
uint32_t g_upsample_stage[3] = {};  // 0 = before final mix (final mix sees 48 kHz)
std::atomic<bool> g_running{false};
#ifdef NEXO_GENERIC
// One process-lifetime mixer. AXQuit can run in a guest callback or on a
// thread holding its emulated core. Never join or wait for the mixer there.
bool g_ax_worker = false;
uint64_t g_ax_generation = 0;  // protected by g_ax_mutex, including voice drops
bool g_clear_aux = false;
std::condition_variable& ax_resume() {
    // Like the detached mixer, this wait channel lives until process exit.
    static auto* channel = new std::condition_variable;
    return *channel;
}
std::atomic<uint32_t> g_drc_vs_mode{0};
#endif
#ifdef NEXO_GENERIC
// Host bookkeeping, separate from the guest AXVoice and the saved Voice layout.
struct MixDevice {
    int16_t aux[kAuxBuses] = {-960, -960, -960};
    int16_t pan = 64, span = 127, fader = 0;
    uint8_t pre_fader = 0, active = 0, dirty = 0, pending = 0;
    uint16_t target[2][kBuses]{};
};
struct MixChannel {
    MixDevice device[2];  // TV and DRC 0
    int16_t input = 0;
    uint16_t target = 0;
    uint8_t assigned = 0, muted = 0, dirty = 0, pending = 0, started = 0, reserved = 0;
};
struct AxControls {
    uint16_t master = 0x8000;
    uint8_t mode = 0xff;  // negotiate with the host until AXSetMode
    uint8_t budget = 100;
    uint8_t initialized = 0, mono = 0;
} g_controls;
// Optional tail on full audio snapshots. Old MIX1 snapshots end immediately
// after the channels. No host addresses or locks are ever serialized.
constexpr uint32_t kDeviceTag = 0x31564544;  // DEV1
// Host compression curves use a bounded, guest-address-keyed cache.
// Never store a host pointer in guest memory or in a debug snapshot.
struct AxCompression {
    uint32_t guest_id = 0;
    uint16_t gain[65]{};
};
struct AxDeviceControls {
    AxCompression tables[8]{};
    uint8_t selected[2]{}, enabled[2]{};
    uint32_t frame_callback = 0, dropped = 0;
    uint16_t drc_master = 0x8000;
    uint8_t sound_mode[2] = {1, 1};
} g_device_controls;

constexpr uint32_t kRendererTag = 0x31584152; // RAX1
struct AxRenderer {
    uint8_t high_rate=0, pipeline=0, mixer=1, limiter=0;
    uint8_t linear[2]{1,1};
    uint16_t delay[kMaxVoices]{};
    uint8_t voice_mixer[kMaxVoices]{};
    float gain[2]{1,1}, depth[2]{1,1}, balance[2]{.5f,.5f};
    float threshold=1;
} g_renderer;
// Last complete 3 ms device frames, before the host combines TV and GamePad.
// No guest pointers are retained. The mixer lock protects both frames.
struct DeviceFrame {
    unsigned channels = 0;
    int16_t pcm[kTvChannels*kSamples48]{};
    void capture(int32_t plane[][kSamples48], unsigned count) {
        channels = count;
        for (int i = 0; i < kSamples48; ++i)
            for (unsigned ch = 0; ch < count; ++ch) {
                const auto source = count == 6 ? audio::kHostToAx[ch] : int(ch);
                pcm[i*count+ch] = int16_t(std::clamp(plane[source][i],-32768,32767));
            }
    }
} g_device_frame[2];

// AI reads the completed TV transfer before host-only volume, routing and
// GamePad mixing. Match Cemu ax_out.cpp's three interleaved 16-bit buffers.
// A guest can retain the result, so storage belongs to the runtime arena.
// Publish every frame in the renderer, under the same AX lock as both
// queries. A read from a guest callback observes the previous completed
// transfer. Query order and polling frequency never advance the ring.
struct TvTransfer {
    static constexpr unsigned stride = 2 * kTvChannels * kSamples48;
    uint32_t base = 0;
    unsigned slot = 0;
    uint32_t bytes = 0;

    uint32_t address() const { return bytes ? base + slot * stride : 0; }
    void reset() {
        slot = 0;
        bytes = 0;
        if (base) std::memset(mem::ptr(base), 0, stride * 3);
    }
    void publish(const DeviceFrame& frame) {
        if (!base) return;
        const unsigned next = (slot + 1) % 3;
        const uint32_t dst = base + next * stride;
        const unsigned samples = frame.channels * kSamples48;
        for (unsigned i = 0; i < samples; ++i) st16(dst + 2 * i, uint16_t(frame.pcm[i]));
        // A switch from 5.1 to mono must not expose the unused rear channels.
        if (samples * 2 < stride) std::memset(mem::ptr(dst + samples * 2), 0, stride - samples * 2);
        bytes = samples * 2;
        slot = next;
    }
} g_tv_transfer;
uint32_t g_pad_mode = 0;
int input_samples() { return g_renderer.high_rate ? kSamples48 : kSamples; }
// Append only pointer-free controls to full debug snapshots. Keep the
// existing Voice records byte-compatible with pre-MIX snapshots.
constexpr uint32_t kMixTag = 0x3158494D;  // MIX1
static_assert(sizeof(MixChannel) == 74 && sizeof(AxControls) == 6);
uint32_t tv_mode() {
    return g_controls.mode == 0xff ? (audio::channels() == 6 ? 3 : 0) : g_controls.mode;
}
bool over_mix_budget(std::chrono::steady_clock::duration elapsed) {
    return elapsed > kFramePeriod * g_controls.budget / 100;
}

struct VoiceEdit {
    Cpu* owner = nullptr;
    int depth = 0;
    bool recycling = false;
    int16_t lfe = -960;
    MixChannel mix{};
};
VoiceEdit g_edits[kMaxVoices] = {};
#include "ax_multivoice_state.inc"
// AXUserBegin groups writes to multiple voices. Only a voice edited by
// that guest thread is deferred. Unrelated streams keep playing.
struct AxUser {
    Cpu* owner = nullptr;
    unsigned depth = 0;
};
AxUser g_ax_users[kMaxVoices]{};
unsigned g_ax_user_count = 0;
thread_local bool g_in_ax_callback = false;
AxUser* ax_user(Cpu* c) {
    for (unsigned i = 0; i < g_ax_user_count; ++i)
        if (g_ax_users[i].owner == c) return &g_ax_users[i];
    return nullptr;
}
uint32_t g_voice_limit = kMaxVoices;
std::atomic<uint32_t> g_exceed_cb{0};
#endif

#ifndef NEXO_GENERIC
constexpr int input_samples() { return kSamples; }
#endif

// GamePad (DRC 0) device: per voice mix [channel L, R, SL, SR][bus], aux callbacks and returns.
// A second GamePad (deviceIndex 1) is not mixed: the game drives one.
struct DrcState {
    ChMix mix[kMaxVoices][kDrcChannels][kBuses];
    uint32_t aux_cb[kAuxBuses], aux_user[kAuxBuses];
    uint16_t aux_return[kAuxBuses];
};
DrcState g_drc = {{}, {}, {}, {0x8000, 0x8000, 0x8000}};
audio::OutputSelect g_output;  // which device mixes the host hears

#ifdef NEXO_GENERIC
// Signed tenths of a decibel to unsigned AX gains. Reserve the bottom
// code for silence and saturate at +6 dB. Pan uses equal power.
uint16_t mix_gain(int level) {
    if (level <= -904) return 0;
    if (level >= 60) return 0xff64;
    if (!level) return 0x7fff;
    return uint16_t(32768.0 * std::pow(10.0, level / 200.0));
}
constexpr uint32_t kRouteTag = 0x3154554f; // OUT1
struct SavedRoutes {
    uint32_t pad_mode;
    int16_t lfe[kMaxVoices];
};
// MIX owns a single frame of interpolation. Raw AX setters can override a
// scheduled ramp before it starts. Settle the integer remainder exactly once,
// even if no further MIXUpdateSettings call arrives.
void mix_ramp(Voice& voice, bool end) {
    const auto index = &voice - g_voices;
    auto& mix = g_edits[index].mix;
    if (!mix.assigned) return;
    auto apply = [end](uint16_t& volume, int16_t& delta, uint16_t target) {
        if (end) volume = target;
        delta = int16_t((int(target) - int(volume)) / input_samples());
    };
    if (mix.pending) {
        if (!mix.started) {
            voice.ve_vol = 0;
            mix.started = 1;
        }
        apply(voice.ve_vol, voice.ve_delta, mix.target);
        if (end) mix.pending = 0;
    }
    for (unsigned d = 0; d < 2; ++d) {
        auto& control = mix.device[d];
        if (!control.pending) continue;
        auto* routes = d ? g_drc.mix[index] : voice.tv;
        for (int ch = 0; ch < (d ? kDrcChannels : kTvChannels); ++ch)
            for (int b = 0; b < kBuses; ++b) {
                auto& route = routes[ch][b];
                uint16_t target = ch < 2 ? control.target[ch][b] : 0;
                if (!d && ch==5 && g_device_controls.sound_mode[0]==4) {
                    const bool pre = b && (control.pre_fader & (1u<<(b-1)));
                    const auto base = (pre ? 0 : control.fader) + (b ? control.aux[b-1] : 0);
                    target = mix_gain(base+g_edits[index].lfe);
                }
                apply(route.vol, route.delta, target);
            }
        if (end) control.pending = 0;
    }
}
#endif

// ------------------------------------------------------------------ offsets
uint32_t base_units(uint16_t fmt, uint32_t samples_ptr) {
    switch (fmt) {
    case ADPCM: return samples_ptr * 2;
    case PCM16: return samples_ptr / 2;
    default: return samples_ptr;
    }
}

// mirror the playback position into the guest VPB (offsets relative to the sample buffer)
void write_offsets(const Voice& v) {
    uint32_t o = v.vpb + kVpbOffsets, b = base_units(v.format, v.samples);
    st16(o + 0, v.format);
    st16(o + 2, v.loop);
    st32(o + 4, v.loop_abs - b);
    st32(o + 8, v.end_abs - b);
    st32(o + 0xC, v.cur_abs - b);
    st32(o + 0x10, v.samples);
}

// ------------------------------------------------------------------ decoding
void voice_end(Voice& v) {
    if (v.loop) {
        v.cur_abs = v.loop_abs;
        v.loop_count++;
        if (v.format == ADPCM) {
            v.scale = v.loop_scale;
            if (v.type == 0) { v.yn1 = v.loop_yn1; v.yn2 = v.loop_yn2; }
        }
    } else {
        v.state = 0;
    }
}

#ifdef NEXO_GENERIC
// A release, seek or loop update can change the cursor between frames.
// Check the bytes actually consumed, including ADPCM headers. A bad voice
// should stop locally instead of taking the renderer down with it.
inline bool readable_sample(uint32_t p, unsigned bytes) {
    if (p >= mem::kMem2Start && p < mem::kMem2End) return bytes <= mem::kMem2End - p;
    return (p < mem::kMem2Start || p >= mem::kRuntimeStart) && cafe_sync::mapped(p, bytes);
}
#endif

// next source sample (s16 range); 0 once the voice has stopped
int32_t next_sample(Voice& v) {
    if (!v.state) return 0;
    int32_t s;
    switch (v.format) {
    case ADPCM: {
        uint32_t off = v.cur_abs;
        // A 32-bit nibble index loses bit 31 of the byte address. Restore
        // it from the sample base for streams in MEM1 and the FG bucket.
        uint32_t p = (off >> 1) | (v.samples & 0x80000000u);
        const bool header = (off & 15) < 2;
#ifdef NEXO_GENERIC
        if (!readable_sample(p, header ? 2 : 1)) { v.state = 0; return 0; }
#endif
        if (header) {
            v.scale = *mem::ptr(p++);
            off = (off & ~15u) + 2;
        }
        uint8_t byte = *mem::ptr(p);
        int32_t nib = (off & 1) ? (int8_t)(byte << 4) >> 4 : (int8_t)byte >> 4;
        int ci = (v.scale >> 4) & 7;
        const int64_t predicted = int64_t(v.coef[ci*2]) * v.yn1 + int64_t(v.coef[ci*2+1]) * v.yn2;
        const int64_t residual = int64_t(nib) * (2048 << (v.scale & 15));
        s = int32_t(std::clamp<int64_t>((residual + predicted + 0x400) >> 11, -32768, 32767));
        v.yn2 = v.yn1;
        v.yn1 = (int16_t)s;
        uint32_t end = v.end_abs;
        if ((end & 15) < 2) end += 2 - (end & 15);  // unreachable header position (see Cemu)
        if (off == end) voice_end(v);
        else v.cur_abs = off + 1;
        return s;
    }
    case PCM16:
#ifdef NEXO_GENERIC
        if (v.cur_abs > UINT32_MAX/2 || !readable_sample(v.cur_abs * 2, 2)) { v.state = 0; return 0; }
#endif
        s = (int16_t)ld16(v.cur_abs * 2);
        break;
    case PCM8:
#ifdef NEXO_GENERIC
        if (!readable_sample(v.cur_abs, 1)) { v.state = 0; return 0; }
#endif
        s = int8_t(*mem::ptr(v.cur_abs)) * 256;
        break;
    default: v.state = 0; return 0;
    }
    if (v.cur_abs == v.end_abs) voice_end(v);
    else v.cur_abs++;
    return s;
}

// decode one frame into out (samples scaled by 256, as the DSP mixes)
void decode(Voice& v, float* out) {
    int first=0;
#ifdef NEXO_GENERIC
    auto& delay=g_renderer.delay[&v-g_voices];
    first=std::min<int>(delay,input_samples());
    if (first) { std::fill_n(out,first,0.f); delay-=first; }
#endif
    if (v.filter == FILTER_NONE) {
        for (int i = first; i < input_samples(); i++) out[i] = (float)(next_sample(v) * 256);
        return;
    }
    uint32_t ratio = std::min<uint32_t>(v.ratio, 0x80000);
    for (int i = first; i < input_samples(); i++) {
        v.frac += ratio;
        while (v.frac >= 0x10000) {
            v.prev = v.cur;
            v.cur = next_sample(v);
            v.frac -= 0x10000;
        }
        float f = v.frac / 65536.0f;
        out[i] = ((float)v.prev + (float)(v.cur - v.prev) * f) * 256.0f;
    }
}

void apply_envelope(Voice& v, float* s) {
    if (v.ve_vol == 0x8000 && v.ve_delta == 0) return;
    float vol = v.ve_vol / 32768.0f, d = v.ve_delta / 32768.0f;
    for (int i = 0; i < input_samples(); i++) {
        vol += d;
        s[i] *= vol;
    }
    if (v.ve_delta) v.ve_vol = (uint16_t)std::clamp<int32_t>((int32_t)v.ve_vol + v.ve_delta * input_samples(), 0, 0xFFFF);
}

void apply_biquad(Voice& v, float* s) {
    if (!v.bq_on) return;
    float b0 = v.bq_b0 / 16384.0f, b1 = v.bq_b1 / 16384.0f, b2 = v.bq_b2 / 16384.0f;
    float a1 = v.bq_a1 / 16384.0f, a2 = v.bq_a2 / 16384.0f;
    for (int i = 0; i < input_samples(); i++) {
        float x = s[i] / 256.0f;
        float y = b0 * x + b1 * v.bq_xn1 + b2 * v.bq_xn2 + a1 * v.bq_yn1 + a2 * v.bq_yn2;
        s[i] = y * 256.0f;
        y = std::clamp(y, -32768.0f, 32767.0f);
        v.bq_yn2 = v.bq_yn1;
        v.bq_xn2 = v.bq_xn1;
        v.bq_yn1 = y;
        v.bq_xn1 = x;
    }
}

void apply_lpf(Voice& v, float* s) {
    if (!v.lpf_on) return;
    float a0 = v.lpf_a0 / 32767.0f, b0 = v.lpf_b0 / 32767.0f;
    float prev = v.lpf_yn1 * 256.0f / 32767.0f;
    for (int i = 0; i < input_samples(); i++) {
        s[i] = a0 * s[i] - b0 * prev;
        prev = s[i];
    }
    v.lpf_yn1 = (int16_t)std::clamp(prev / 256.0f * 32767.0f, -32768.0f, 32767.0f);
}

// ------------------------------------------------------------------ mixing
float g_tv_bus[kBuses][kTvChannels][kSamples48];
float g_drc_bus[kBuses][kDrcChannels][kSamples48];
// Host-only scratch, deliberately outside Voice/DrcState and save-state serialization.
float g_gamepad_only[2][kSamples48];
float g_gamepad_only_hist[2] = {};
double g_sfx_energy = 0;   // stats: output of non-stream voices
uint32_t g_sfx_started = 0;

void mix_into(const float* in, float* out, ChMix& m) {
    float vol = m.vol / 32768.0f;
    if (m.delta) {
        float d = m.delta / 32768.0f;
        for (int i = 0; i < input_samples(); i++) {
            vol += d;
            out[i] += in[i] * vol;
        }
        m.vol = (uint16_t)std::clamp(vol * 32768.0f, 0.0f, 65535.0f);
    } else {
        for (int i = 0; i < input_samples(); i++) out[i] += in[i] * vol;
    }
}

#ifdef NEXO_GENERIC
// Decaf sndcore2_constants.h models four independent mono outputs, one
// gain each. The actual wireless transport remains the WPAD service's job.
constexpr uint32_t kRemoteTag = 0x31544d52; // RMT1
struct AxRemote {
    static constexpr unsigned channels = 4;
    // WPAD_SPEAKER_CMD_ON selects a 3 kHz stream. Keep 32 frames of
    // pending PCM, dropping the oldest if the application stops draining.
    static constexpr unsigned per_frame = 9, capacity = 32 * per_frame;
    struct Route { ChMix mix[channels]{}; uint8_t on=0; } route[kMaxVoices]{};
    uint16_t master[channels]{0x8000,0x8000,0x8000,0x8000};
    int16_t pcm[channels][capacity]{};
    uint32_t head=0, available=0;

    void submit(float (&bus)[channels][kSamples48]) {
        const unsigned n = input_samples();
        for (unsigned j=0; j<per_frame; ++j) {
            if (available==capacity) {
                head=(head+1)%capacity;
                --available;
            }
            const unsigned slot=(head+available++)%capacity;
            // Box-filter the exact fractional source window, including
            // both edge contributions at 32 kHz. A constant signal keeps
            // its amplitude at either rate.
            const unsigned left=j*n, right=left+n;
            for (unsigned ch=0; ch<channels; ++ch) {
                double sum=0;
                for (unsigned i=left/per_frame; i*per_frame<right; ++i) {
                    const unsigned weight=std::min(right,(i+1)*per_frame)-std::max(left,i*per_frame);
                    sum+=double(bus[ch][i])*weight;
                }
                const double sample=sum*master[ch]/(double(n)*256*32768);
                pcm[ch][slot]=int16_t(std::lround(std::clamp(sample,-32768.,32767.)));
            }
        }
    }
} g_remote;
#endif

// debug: WWHD_AX_STATS=1 logs the active voices about once a second
void log_stats() {
    static bool on = getenv("WWHD_AX_STATS") != nullptr;
    static int frame = 0;
    if (!on || ++frame % 333) return;
    int n = 0, fmt[3] = {}, filt[3] = {}, loops = 0, streams = 0;
    for (Voice& v : g_voices) {
        if (!v.acquired || v.state != 1) continue;
        n++;
        fmt[v.format == ADPCM ? 0 : v.format == PCM16 ? 1 : 2]++;
        filt[v.filter]++;
        loops += v.loop != 0;
        streams += v.type == 1;
    }
    uint64_t ur, dr;
    audio::stats(ur, dr);
    LOG("[ax] device queue %d frames, underrun %llu, dropped %llu", audio::buffered_frames(), (unsigned long long)ur,
        (unsigned long long)dr);
    LOG("[ax] sfx started %u, sfx mean level %.1f", g_sfx_started, g_sfx_energy / (333.0 * input_samples()));
    g_sfx_energy = 0;
    LOG("[ax] %d playing: adpcm %d pcm16 %d pcm8 %d | tap %d linear %d none %d | looping %d stream %d | aux cb %d%d%d final mix %d%d",
        n, fmt[0], fmt[1], fmt[2], filt[0], filt[1], filt[2], loops, streams, !!g_aux_cb[0], !!g_aux_cb[1], !!g_aux_cb[2],
        !!g_final_mix_cb[0], !!g_final_mix_cb[1]);
    LOG("[ax] GamePad aux cb %d%d%d, host plays %s", !!g_drc.aux_cb[0], !!g_drc.aux_cb[1], !!g_drc.aux_cb[2],
        g_output.play_drc ? (g_output.play_tv ? "TV + GamePad" : "GamePad") : "TV");
}

void process_voices() {
    log_stats();
    memset(g_tv_bus, 0, sizeof g_tv_bus);
    memset(g_drc_bus, 0, sizeof g_drc_bus);
    memset(g_gamepad_only, 0, sizeof g_gamepad_only);
    static uint64_t block = 0;
    const uint64_t trace_block = block++;
    float buf[kSamples48];
#ifdef NEXO_GENERIC
    float remote[AxRemote::channels][kSamples48];
    bool send_remote=false;
#endif
    for (Voice& v : g_voices) {
        if (!v.acquired || v.state != 1) continue;
#ifdef NEXO_GENERIC
        // A loop flag and the new end offset must reach the mixer together.
        if (g_edits[&v - g_voices].owner) continue;
        mix_ramp(v, false);
#endif
        decode(v, buf);
        apply_envelope(v, buf);
        apply_biquad(v, buf);
        apply_lpf(v, buf);
#ifdef NEXO_GENERIC
        auto& route=g_remote.route[&v-g_voices];
        if (route.on) {
            if (!send_remote) std::memset(remote,0,sizeof remote);
            send_remote=true;
            for (unsigned ch=0; ch<AxRemote::channels; ++ch) {
                auto& gain=route.mix[ch];
                if (gain.vol || gain.delta) mix_into(buf,remote[ch],gain);
            }
        }
#endif
        if (v.type == 0) {
            float tv = 0;
            for (int ch = 0; ch < 2; ch++) tv += v.tv[ch][0].vol / 32768.0f;
            for (int i = 0; i < input_samples(); i++) g_sfx_energy += std::fabs(buf[i] / 256.0f) * tv;
        }
        auto& drc = g_drc.mix[&v - g_voices];
        const bool pad_only = audio::gamepad_only_voice(v.tv, drc);
        if (pad_only) {
            // Copy the ramp: the real device mix below advances it exactly once.
            // Menu effects use the dry main L/R bus; do not replay stream final-mix callbacks.
            for (int ch = 0; ch < 2; ++ch) {
                ChMix mix = drc[ch][0];
                mix_into(buf, g_gamepad_only[ch], mix);
            }
        }
        // Opt-in diagnostic: inspect every channel/bus before mix_into advances deltas.
        static const bool trace_pad = getenv("WWHD_AX_GAMEPAD_TRACE") != nullptr;
        if (trace_pad && g_output.play_tv && !g_output.play_drc) {
            if (pad_only) {
                LOG("[ax-pad] block=%llu time=%llu voice=%d format=%u samples=%08X envelope=%u/%d",
                    (unsigned long long)trace_block, (unsigned long long)timebase::now(), int(&v - g_voices), v.format, v.samples, v.ve_vol, v.ve_delta);
                for (int ch = 0; ch < kDrcChannels; ++ch)
                    for (int bus = 0; bus < kBuses; ++bus)
                        if (drc[ch][bus].vol || drc[ch][bus].delta)
                            LOG("[ax-pad] ch=%d bus=%d vol=%u delta=%d", ch, bus, drc[ch][bus].vol, drc[ch][bus].delta);
            }
        }
        for (int c = 0; c < kTvChannels; c++)
            for (int b = 0; b < kBuses; b++)
                if (v.tv[c][b].vol || v.tv[c][b].delta) mix_into(buf, g_tv_bus[b][c], v.tv[c][b]);
        for (int c = 0; c < kDrcChannels; c++)
            for (int b = 0; b < kBuses; b++)
                if (drc[c][b].vol || drc[c][b].delta) mix_into(buf, g_drc_bus[b][c], drc[c][b]);
#ifdef NEXO_GENERIC
        mix_ramp(v, true);
#endif
        if (!v.state) st32(v.vpb + kVpbState, 0);
        st32(v.vpb + kVpbOffsets + 0xC, v.cur_abs - base_units(v.format, v.samples));
    }
#ifdef NEXO_GENERIC
    if (send_remote) g_remote.submit(remote);
#endif
}

// ------------------------------------------------------------------ aux, final mix, output (guest buffers)
struct GuestBuffers {
    uint32_t aux[2][kAuxBuses];  // per aux frame and bus: 6 channels x up to 144 int32
    uint32_t aux_ptrs = 0, aux_info = 0;
    uint32_t tv48 = 0, tv_ptrs = 0, tv_param = 0;     // 6 channels x 144 int32
    uint32_t drc48 = 0, drc_ptrs = 0, drc_param = 0;  // 8 channels x 144 int32
} G;
int g_aux_frame = 0;
// Only the mixer touches delayed sample buffers. A registration on another
// core can invalidate a route even while the old effect is still running.
bool g_aux_changed[2][kAuxBuses] = {};
void bind_effect(unsigned dev, unsigned bus, uint32_t fn, uint32_t user) {
    auto& current = dev ? g_drc.aux_cb[bus] : g_aux_cb[bus];
    auto& context = dev ? g_drc.aux_user[bus] : g_aux_user[bus];
#ifdef NEXO_GENERIC
    if (current != fn || context != user) g_aux_changed[dev][bus] = true;
#endif
    current = fn;
    context = user;
}
float g_up_hist[kTvChannels] = {};
// GamePad aux buffers (per aux frame and bus: 4 channels x up to 144 int32). Host scratch memory, not
// runtime_alloc: they only carry one frame to the next, and new runtime objects would change the
// layout that save states check.
uint32_t g_drc_aux[2][kAuxBuses] = {};
int g_drc_aux_idle[kAuxBuses] = {};  // frames without GamePad aux input (the effect is skipped)
float g_drc_up_hist[kDrcChannels] = {};
float g_post_hist[2][kTvChannels] = {};  // upsampling after the final mix: [device][AX channel]

void init_buffers() {
    for (auto& f : G.aux)
        for (auto& b : f) {
            b = mem::runtime_alloc(4 * kTvChannels * kSamples48, 64);
            memset(mem::ptr(b), 0, 4 * kTvChannels * kSamples48);
        }
    G.aux_ptrs = mem::runtime_alloc(4 * kTvChannels, 32);
    G.aux_info = mem::runtime_alloc(8, 32);
    G.tv48 = mem::runtime_alloc(4 * kTvChannels * kSamples48, 64);
    G.tv_ptrs = mem::runtime_alloc(4 * kTvChannels, 32);
    G.tv_param = mem::runtime_alloc(0x10, 32);
    G.drc48 = mem::runtime_alloc(4 * kDrcChannels * 2 * kSamples48, 64);
    G.drc_ptrs = mem::runtime_alloc(4 * kDrcChannels * 2, 32);
    G.drc_param = mem::runtime_alloc(0x10, 32);
#ifdef NEXO_GENERIC
    g_tv_transfer.base = mem::runtime_alloc(3 * TvTransfer::stride, 64);
#endif
    for (auto& f : g_drc_aux)
        for (auto& b : f) b = mem::host_alloc(4 * kDrcChannels * kSamples48, 64);  // zeroed
    g_output.source = audio::OutputSelect::parse(getenv("WWHD_AUDIO_OUTPUT"));
}

// Nexo uses the TV bus plus GamePad-only voices. There is no Zelda fader object.
bool read_game_faders(audio::Fader&,audio::Fader&){ return false; }
void update_output_mode() {
    audio::Fader tv, drc;
    bool ok = read_game_faders(tv, drc);
    bool before = g_output.play_drc;
    g_output.update(ok, tv, drc);
    static const bool trace_pad = getenv("WWHD_AX_GAMEPAD_TRACE") != nullptr;
    static float last_tv = -1, last_drc = -1;
    if (trace_pad && ok && (tv.value != last_tv || drc.value != last_drc)) {
        LOG("[ax-pad-mode] TV=%.3f->%.3f GamePad=%.3f->%.3f selected=%d final=%08X/%08X",
            tv.value, tv.goal(), drc.value, drc.goal(), g_output.play_gamepad_only, g_final_mix_cb[0], g_final_mix_cb[1]);
        last_tv = tv.value; last_drc = drc.value;
    }
    static bool stats = getenv("WWHD_AX_STATS") != nullptr;
    if (stats && g_output.play_drc != before)
        LOG("[ax] host output: %s (TV fader %.2f -> %.2f, GamePad fader %.2f -> %.2f)",
            g_output.play_drc ? "TV + GamePad (Off-TV Play)" : "TV", tv.value, tv.goal(), drc.value, drc.goal());
}

// a GamePad aux effect without input for this long has finished its tail: it is not called (in
// TV play the GamePad buses are mostly silent; this keeps their effects from costing guest time)
constexpr int kDrcAuxIdleFrames = 1000;  // 3 s

// Callback code may re-enter any AX API, including AXQuit followed by AXInit.
// Drop the lock while running guest code, then abandon the remainder of an
// obsolete frame before reading any more callbacks or queuing its audio.
struct AxFrame {
    Cpu* cpu;
    uint64_t generation;
#ifdef NEXO_GENERIC
    std::unique_lock<std::mutex> state{g_ax_mutex};
    bool abandoned = false;
#endif
    bool current() const {
#ifdef NEXO_GENERIC
        return !abandoned && g_running && generation == g_ax_generation;
#else
        return true;
#endif
    }
    bool invoke(uint32_t callback, std::initializer_list<uint32_t> args = {}) {
        if (!callback) return true;
#ifdef NEXO_GENERIC
        struct CallbackScope {
            bool was_active = g_in_ax_callback;
            CallbackScope() { g_in_ax_callback = true; }
            ~CallbackScope() { g_in_ax_callback = was_active; }
        } scope;
        state.unlock();
        abandoned = !cafe_service::invoke(cpu, callback, args);
        state.lock();
#else
        guest_call(cpu, callback, args);
#endif
        return current();
    }
};

// aux effects run one frame behind: process the buffers stored last frame
void run_aux_callbacks(AxFrame& frame) {
    int out = 1 - g_aux_frame;
    for (int b = 0; b < kAuxBuses; b++) {
        uint32_t buf = G.aux[out][b];
        if (!g_aux_cb[b] || g_aux_changed[0][b]) {
            memset(mem::ptr(buf), 0, 4 * kTvChannels * input_samples());
            continue;
        }
        for (int ch = 0; ch < kTvChannels; ch++) st32(G.aux_ptrs + 4 * ch, buf + 4 * ch * input_samples());
        st32(G.aux_info, kTvChannels);
        st32(G.aux_info + 4, input_samples());
        if (!frame.invoke(g_aux_cb[b], {G.aux_ptrs, g_aux_user[b], G.aux_info})) return;
    }
    for (int b = 0; b < kAuxBuses; b++) {
        uint32_t buf = g_drc_aux[out][b];
        // only while the host plays the GamePad mix (Off-TV Play), and not while idle
        if (!g_drc.aux_cb[b] || g_aux_changed[1][b] || !g_output.play_drc || g_drc_aux_idle[b] > kDrcAuxIdleFrames) {
            memset(mem::ptr(buf), 0, 4 * kDrcChannels * input_samples());
            continue;
        }
        for (int ch = 0; ch < kDrcChannels; ch++) st32(G.aux_ptrs + 4 * ch, buf + 4 * ch * input_samples());
        st32(G.aux_info, kDrcChannels);
        st32(G.aux_info + 4, input_samples());
        if (!frame.invoke(g_drc.aux_cb[b], {G.aux_ptrs, g_drc.aux_user[b], G.aux_info})) return;
    }
}

void store_aux_input() {
    for (int b = 0; b < kAuxBuses; b++) {
        if (!g_aux_cb[b] || g_aux_changed[0][b]) continue;
        uint32_t buf = G.aux[g_aux_frame][b];
        for (int ch = 0; ch < kTvChannels; ch++)
            for (int i = 0; i < input_samples(); i++) st32(buf + 4 * (ch * input_samples() + i), (uint32_t)((int32_t)g_tv_bus[b + 1][ch][i] >> 8));
    }
    for (int b = 0; b < kAuxBuses; b++) {
        if (!g_drc.aux_cb[b] || g_aux_changed[1][b]) continue;
        uint32_t buf = g_drc_aux[g_aux_frame][b];
        bool any = false;
        for (int ch = 0; ch < kDrcChannels; ch++)
            for (int i = 0; i < input_samples(); i++) {
                int32_t s = (int32_t)g_drc_bus[b + 1][ch][i] >> 8;
                any |= s != 0;
                st32(buf + 4 * (ch * input_samples() + i), (uint32_t)s);
            }
        g_drc_aux_idle[b] = any ? 0 : std::min(g_drc_aux_idle[b] + 1, kDrcAuxIdleFrames + 1);
    }
}

// main bus + returned aux, in s16<<8 units
void merge_tv(int32_t out[kTvChannels][kSamples48]) {
    int in = 1 - g_aux_frame;
    for (int ch = 0; ch < kTvChannels; ch++)
        for (int i = 0; i < input_samples(); i++) {
            float s = g_tv_bus[0][ch][i];
            for (int b = 0; b < kAuxBuses; b++)
                if (g_aux_cb[b] && !g_aux_changed[0][b]) s += (float)((int32_t)ld32(G.aux[in][b] + 4 * (ch * input_samples() + i)) << 8) * (g_aux_return[b] / 32768.0f);
            out[ch][i] = (int32_t)std::clamp(s, -2147483648.0f, 2147483520.0f);
        }
}

// the same for the GamePad
void merge_drc(int32_t out[kDrcChannels][kSamples48]) {
    int in = 1 - g_aux_frame;
    for (int ch = 0; ch < kDrcChannels; ch++)
        for (int i = 0; i < input_samples(); i++) {
            float s = g_drc_bus[0][ch][i];
            for (int b = 0; b < kAuxBuses; b++)
                if (g_drc.aux_cb[b] && !g_aux_changed[1][b])
                    s += (float)((int32_t)ld32(g_drc_aux[in][b] + 4 * (ch * input_samples() + i)) << 8) * (g_drc.aux_return[b] / 32768.0f);
            out[ch][i] = (int32_t)std::clamp(s, -2147483648.0f, 2147483520.0f);
        }
}

// 2 -> 3 linear upsampler (Cemu's AXUpsampleLinear32To48)
void upsample(const int32_t* in, int32_t* out, float& hist, int shift) {
    if (input_samples()==kSamples48) {
        for (int i=0;i<kSamples48;++i) out[i]=in[i] >> shift;
        hist=float(in[kSamples48-1]);
        return;
    }
    float prev = hist;
#ifdef NEXO_GENERIC
    // A non-linear request uses a cubic interpolation kernel. Keep the
    // original one-sample history so mode changes don't jump a whole frame.
    bool linear=true;
    for (int d=0;d<2;++d)
        for (int ch=0;ch<(d ? kDrcChannels : kTvChannels);++ch)
            if (&hist==&g_post_hist[d][ch] || &hist==(d ? &g_drc_up_hist[ch] : &g_up_hist[ch]))
                linear=g_renderer.linear[d];
    if (!linear) {
        auto at=[&](int i) { return i<0 ? double(prev) : double(in[std::min(i,kSamples-1)]); };
        for (int j=0;j<kSamples48;++j) {
            const double x=(j-1)*2./3.;
            const int i=int(std::floor(x));
            const double f=x-i, a=at(i-1), b=at(i), d=at(i+1), e=at(i+2);
            const double y=b+.5*f*(d-a+f*(2*a-5*b+4*d-e+f*(3*(b-d)+e-a)));
            out[j]=int32_t(std::clamp(y,double(INT32_MIN),double(INT32_MAX))) >> shift;
        }
        hist=float(in[kSamples-1]);
        return;
    }
#endif
    for (int i = 0; i < kSamples; i += 2) {
        float s0 = (float)in[i], s1 = (float)in[i + 1];
        *out++ = (int32_t)(prev * 0.66666669f + s0 * 0.33333331f) >> shift;
        *out++ = (int32_t)s0 >> shift;
        *out++ = (int32_t)(s1 * 0.66666669f + s0 * 0.33333331f) >> shift;
        prev = s1;
    }
    hist = prev;
}

bool call_final_mix(AxFrame& frame, int dev, uint32_t param, uint32_t ptrs, uint32_t data, int channels, int devices, int samples) {
    for (int i = 0; i < channels * devices; i++) st32(ptrs + 4 * i, data + 4 * i * samples);
    st32(param + 0, ptrs);
    st16(param + 4, channels);
    st16(param + 6, samples);
    st16(param + 8, devices);
    st16(param + 0xA, channels);
    return frame.invoke(g_final_mix_cb[dev], {param});
}

// a device's final-mix input: its merged buses as s16-range int32 per channel, at 48 kHz when the
// device upsamples before the final mix; returns the samples per channel
int final_mix_input(const int32_t (*in)[kSamples48], int channels, uint32_t data, bool before, float* hist) {
    int n = before ? kSamples48 : input_samples();
    for (int ch = 0; ch < channels; ch++) {
        if (before) {
            int32_t tmp[kSamples48];
            upsample(in[ch], tmp, hist[ch], 8);
            for (int i = 0; i < n; i++) st32(data + 4 * (ch * n + i), (uint32_t)tmp[i]);
        } else {
            for (int i = 0; i < n; i++) st32(data + 4 * (ch * n + i), (uint32_t)(in[ch][i] >> 8));
        }
    }
    return n;
}

// A device's requested channels after its final mix, at 48 kHz.
void final_mix_lr(uint32_t data, int n, float* hist, int32_t lr[][kSamples48], int channels = 2) {
    for (int ch = 0; ch < channels; ch++) {
        if (n == kSamples48) {
            for (int i = 0; i < kSamples48; i++) lr[ch][i] = (int32_t)ld32(data + 4 * (ch * n + i));
        } else {
            int32_t in[kSamples48];
            for (int i = 0; i < n; i++) in[i] = (int32_t)ld32(data + 4 * (ch * n + i));
            upsample(in, lr[ch], hist[ch], 0);
        }
    }
}

#ifdef NEXO_GENERIC
// AX stores the guest pointer, not a copy. Guest code may change coefficients
// between frames. All registry accesses, including final mix, hold g_ax_mutex.
struct AxMatrix {
    uint32_t inputs = 0, outputs = 0, pointer = 0;
};
struct AxMatrices {
    AxMatrix slots[12]{};
    unsigned used = 0;
    AxMatrix* find(uint32_t inputs, uint32_t outputs) {
        for (unsigned i = 0; i < used; ++i)
            if (slots[i].inputs == inputs && slots[i].outputs == outputs) return &slots[i];
        return nullptr;
    }
} g_matrices[2];

bool remix_device(unsigned dev, uint32_t param, uint32_t data, int samples, int32_t out[][kSamples48], int dest) {
    auto& bank = g_matrices[dev];
    if (!bank.used) return false;
    const unsigned maximum = dev ? kDrcChannels : kTvChannels;
    const unsigned inputs = ld16(param + 4), returned = ld16(param + 0xA);
    // A final-mix callback may reduce its output to stereo on a 5.1 TV.
    const auto* entry = bank.find(returned, dest);
    if (!entry && inputs != returned) entry = bank.find(inputs, dest);
    if (!entry || !entry->pointer || entry->inputs > maximum) return false;
    const int count = int(entry->inputs);
    float coefficients[kTvChannels][kTvChannels];
    for (int d = 0; d < dest; ++d)
        for (int s = 0; s < count; ++s) {
            uint32_t bits = ld32(entry->pointer + 4 * (d * count + s));
            float gain;
            memcpy(&gain, &bits, sizeof(gain));
            if (!std::isfinite(gain)) return false;
            coefficients[d][s] = gain;
        }
    final_mix_lr(data, samples, g_post_hist[dev], out, count);
    // Snapshot one sample from every input before writing any output. This
    // matters for permutations and downmixes, even if input and output match.
    for (int i = 0; i < kSamples48; ++i) {
        float input[kTvChannels];
        for (int s = 0; s < count; ++s) input[s] = float(out[s][i]);
        for (int d = 0; d < dest; ++d) {
            int64_t sum = 0;
            for (int s = 0; s < count; ++s) {
                const float product = input[s] * coefficients[d][s];
                sum += int32_t(std::clamp(product, -2147483648.f, 2147483520.f));
            }
            out[d][i] = int32_t(std::clamp<int64_t>(sum, -32768, 32767));
        }
    }
    return true;
}

// The host has a stereo GamePad output. Preserve the two rear feeds of
// a four-channel DRC mix at -3 dB when virtual surround was requested.
// This is an ordinary downmix, without the original headphone filters.
void final_mix_gamepad(uint32_t address, int samples, int32_t lr[][kSamples48]) {
    if (remix_device(1, G.drc_param, address, samples, lr, 2)) return;
    const bool surround = g_drc_vs_mode.load(std::memory_order_relaxed) != 0;
    if (!surround || !remix_device(1, G.drc_param, address, samples, lr, kDrcChannels))
        final_mix_lr(address, samples, g_post_hist[1], lr, surround ? kDrcChannels : 2);
    if (!surround) {
        g_post_hist[1][2] = g_post_hist[1][3] = 0.f;
        return;
    }
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < kSamples48; ++i) {
            const unsigned output=g_drc_vs_mode.load()==2 ? 1 : 0;
            const auto& r=g_renderer;
            const double rear=double(lr[ch+2][i])*23170/32768*r.depth[output];
            const float blend=r.balance[output];
            const double mixed=2*((1-blend)*lr[ch][i]+blend*rear);
            lr[ch][i]=int32_t(std::clamp(mixed,-32768.,32767.));
        }
}

// Soft knee above -2.5 dBFS with a 4:1 slope. This approximates the DSP
// dynamics stage without assuming a layout for the private Cafe table.
AxCompression make_curve(uint32_t address) {
    AxCompression result{};
    result.guest_id = address;
    for (int i = 0; i <= 64; ++i) {
        const double x = i * 1024.0;
        const double over = std::max(0., x - 24576.);
        const double y = x - .75 * over * over / (over + 2048.);
        result.gain[i] = i ? uint16_t(std::lround(32768. * y / x)) : 0x8000;
    }
    return result;
}

void apply_device_gain(unsigned dev, int32_t out[][kSamples48], int channels, uint16_t master) {
    const auto& ctrl = g_device_controls;
    if (!ctrl.enabled[dev] && master == 0x8000) return;
    static const AxCompression standard = make_curve(0);
    const unsigned slot = ctrl.selected[dev];
    const auto& curve = slot >= 1 && slot <= 8 ? ctrl.tables[slot - 1] : standard;
    for (int ch = 0; ch < channels; ++ch) {
        for (int i = 0; i < kSamples48; ++i) {
            int64_t value = int64_t(out[ch][i]) * master / 32768;
            if (ctrl.enabled[dev]) {
                // Saturate the index even for out-of-range guest callback samples.
                const int mag = int(std::min<int64_t>(std::abs(value), 65535));
                const int bin = mag >> 10, frac = mag & 1023;
                const int gain = curve.gain[bin] * (1024 - frac) + curve.gain[bin + 1] * frac;
                value = value * gain / (32768 * 1024);
            }
            out[ch][i] = int32_t(std::clamp<int64_t>(value, INT32_MIN, INT32_MAX));
        }
    }
}

// Legacy AX controls affect the TV after final-mix callbacks. A GamePad
// stream can stay audible while the TV master is muted.
void final_mix_tv(int samples, int32_t out[][kSamples48], int channels) {
    const uint32_t mode = tv_mode();
    const bool surround = mode >= 1 && mode <= 3;
    const int dest = surround ? channels : 2;
    const bool remixed = remix_device(0, G.tv_param, G.tv48, samples, out, dest);
    if (!remixed)
        final_mix_lr(G.tv48, samples, g_post_hist[0], out, surround ? kTvChannels : 2);
    if (!surround) {
        std::fill_n(g_post_hist[0] + 2, kTvChannels - 2, 0.f);
        for (int ch = 2; ch < channels; ++ch) std::fill_n(out[ch], kSamples48, 0);
    }
    if (surround && channels == 2 && !remixed) {
        // Fold rear and centre feeds down at -3 dB on stereo hosts.
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < kSamples48; ++i) {
                const int64_t extra = int64_t(out[ch + 2][i]) + (mode == 3 ? out[4][i] : 0);
                out[ch][i] = int32_t(std::clamp<int64_t>(
                    out[ch][i] + extra * 23170 / 32768, INT32_MIN, INT32_MAX));
            }
    }
    if (mode == 5)
        for (int i = 0; i < kSamples48; ++i)
            out[0][i] = out[1][i] = int32_t((int64_t(out[0][i]) + out[1][i]) / 2);
    apply_device_gain(0, out, channels, g_controls.master);
}
#endif

void output_frame(AxFrame& frame) {
    static int32_t tv[kTvChannels][kSamples48], drc[kDrcChannels][kSamples48];
    merge_tv(tv);
    merge_drc(drc);
    int n_tv = final_mix_input(tv, kTvChannels, G.tv48, g_upsample_stage[0] == 0, g_up_hist);
    if (!call_final_mix(frame, 0, G.tv_param, G.tv_ptrs, G.tv48, kTvChannels, 1, n_tv)) return;
    // GamePad: DRC 0 mixed, DRC 1 silent (data: 4 channels of DRC 0, then 4 of DRC 1). Its final-mix
    // callback runs in every mode: the game's stream mixer keeps its GamePad position there.
    int n_drc = final_mix_input(drc, kDrcChannels, G.drc48, g_upsample_stage[1] == 0, g_drc_up_hist);
    memset(mem::ptr(G.drc48 + 4 * kDrcChannels * n_drc), 0, 4 * kDrcChannels * n_drc);
    if (!call_final_mix(frame, 1, G.drc_param, G.drc_ptrs, G.drc48, kDrcChannels, 2, n_drc)) return;

    const int channels = audio::channels();
    int32_t tv_lr[kTvChannels][kSamples48], drc_lr[kDrcChannels][kSamples48], lr[2][kSamples48];
#ifdef NEXO_GENERIC
    final_mix_tv(n_tv, tv_lr, channels);
    final_mix_gamepad(G.drc48, n_drc, drc_lr);
    if (g_drc_vs_mode.load()) {
        const auto& r=g_renderer;
        const double gain=r.gain[g_drc_vs_mode.load()==2 ? 1 : 0];
        const double peak=r.limiter ? r.threshold*32767. : double(INT32_MAX);
        for (int ch=0;ch<2;ch++)
            for (int i=0;i<kSamples48;i++) drc_lr[ch][i]=int32_t(std::clamp(gain*drc_lr[ch][i],-peak,peak));
    }
    const auto drc_master=audio::drc_volume(g_device_controls.drc_master);
    if (g_pad_mode == 5)
        for (int i=0; i<kSamples48; ++i)
            drc_lr[0][i] = drc_lr[1][i] = int32_t((int64_t(drc_lr[0][i])+drc_lr[1][i])/2);
    apply_device_gain(1, drc_lr, 2, drc_master);
    g_device_frame[0].capture(tv_lr, tv_mode()==5 ? 1 : tv_mode()==3 ? channels : 2);
    g_device_frame[1].capture(drc_lr, g_pad_mode==5 ? 1 : 2);
    g_tv_transfer.publish(g_device_frame[0]);
#else
    final_mix_lr(G.tv48, n_tv, g_post_hist[0], tv_lr, channels);
    final_mix_lr(G.drc48, n_drc, g_post_hist[1], drc_lr);
#endif
    int32_t pad_lr[2][kSamples48];
    // Keep a separate resampling history even while disabled: toggling cannot leak a stale tail.
    for (int ch = 0; ch < 2; ++ch) {
        int32_t input[kSamples48];
        for (int i = 0; i < input_samples(); ++i)
            input[i] = (int32_t)std::clamp(g_gamepad_only[ch][i], -2147483648.0f, 2147483520.0f);
        upsample(input, pad_lr[ch], g_gamepad_only_hist[ch], 8);
    }
#ifdef NEXO_GENERIC
    apply_device_gain(1, pad_lr, 2, drc_master);
#endif
    const float pad_gain = g_output.play_gamepad_only && audio::gamepad_sounds() ? audio::gamepad_sounds_volume() : 0.f;
    static const bool trace_pad = getenv("WWHD_AX_GAMEPAD_TRACE") != nullptr;
    static uint64_t output_block = 0;
    if (trace_pad) {
        double energy = 0; int32_t peak = 0;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < kSamples48; ++i) {
                const int32_t sample = pad_lr[ch][i];
                energy += double(sample) * sample;
                peak = std::max(peak, std::abs(sample));
            }
        if (peak) LOG("[ax-pad-level] block=%llu rms=%.3f peak=%d gain=%.3f", (unsigned long long)output_block,
                      std::sqrt(energy / (2 * kSamples48)), peak, pad_gain);
    }
    ++output_block;
    int16_t pcm[kSamples48 * kTvChannels];
    if (channels == 2) {
        // Preserve the original stereo path, including its rounding and fader rules.
        g_output.mix(tv_lr[0], tv_lr[1], drc_lr[0], drc_lr[1], kSamples48, lr[0], lr[1]);
        for (int i = 0; i < kSamples48; ++i)
            for (int ch = 0; ch < 2; ++ch)
                pcm[i * 2 + ch] = int16_t(std::clamp<int64_t>(int64_t(lr[ch][i]) + int64_t(pad_lr[ch][i] * pad_gain), -32768, 32767));
    } else {
        for (int i = 0; i < kSamples48; ++i) {
            int32_t ax[kTvChannels];
            for (int ch = 0; ch < kTvChannels; ++ch)
                ax[ch] = tv_lr[ch][i];
            for (int ch = 0; ch < kTvChannels; ++ch)
                pcm[i * kTvChannels + ch] =
                    audio::tv_sample(ax, ch, g_output.play_tv,
                                     ch < 2 ? (g_output.play_drc ? drc_lr[ch][i] : 0) + int32_t(pad_lr[ch][i] * pad_gain) : 0,
                                     g_output.play_drc || pad_gain > 0);
        }
    }
    audio::push(pcm, kSamples48);
}

void finish_frame(AxFrame& frame, uint32_t exceeded) {
    if (!frame.current() || !frame.invoke(exceeded)) return;
    update_output_mode();
    run_aux_callbacks(frame);
    if (!frame.current()) return;
    uint32_t cbs[64];
    {
#ifndef NEXO_GENERIC
        std::lock_guard<std::mutex> lk(g_ax_mutex);
#endif
        memcpy(cbs, g_app_frame_cb, sizeof cbs);
    }
#ifdef NEXO_GENERIC
    // A device callback or an earlier application callback can deregister a
    // later one and release the scene's audio objects. Skip removed slots,
    // including a re-registration of the same address during this frame.
    uint64_t epochs[64];
    memcpy(epochs, g_app_frame_epoch, sizeof epochs);
    if (!frame.invoke(g_device_controls.frame_callback)) return;
    for (unsigned i = 0; i < 64; ++i)
        if (cbs[i] && epochs[i] == g_app_frame_epoch[i] && cbs[i] == g_app_frame_cb[i] &&
            !frame.invoke(cbs[i])) return;
#else
    for (uint32_t cb : cbs)
        if (!frame.invoke(cb)) return;
#endif
    store_aux_input();
    output_frame(frame);
    if (frame.current()) g_aux_frame = 1 - g_aux_frame;
}

void mix_frame(Cpu* c) {
    uint64_t generation = 0;
    uint32_t exceeded = 0;
    {
        std::lock_guard<std::mutex> lk(g_ax_mutex);
#ifdef NEXO_GENERIC
        if (!g_running) return;
        generation = g_ax_generation;
        for (int b = 0; b < kAuxBuses; ++b) {
            if (g_clear_aux || g_aux_changed[0][b])
                for (auto& f : G.aux) memset(mem::ptr(f[b]), 0, 4 * kTvChannels * kSamples48);
            if (g_clear_aux || g_aux_changed[1][b])
                for (auto& f : g_drc_aux) memset(mem::ptr(f[b]), 0, 4 * kDrcChannels * kSamples48);
            g_aux_changed[0][b] = g_aux_changed[1][b] = false;
        }
        g_clear_aux = false;
        const auto mix_start = std::chrono::steady_clock::now();
#endif
        process_voices();
#ifdef NEXO_GENERIC
        if (over_mix_budget(std::chrono::steady_clock::now() - mix_start))
            exceeded = g_exceed_cb.load();
#endif
    }
    bool took = threads::ensure_core();
    {
        AxFrame frame{c, generation};
        finish_frame(frame, exceeded);
    }
    if (took) threads::release_core();
}

void frame_thread() {
    Cpu* c = threads::make_service_cpu("AX frame", 0x20000);
    host::set_thread_name("AX frame");
    threads::set_service_core(0);  // the game's audio threads live on core 0
    auto next = std::chrono::steady_clock::now();
#ifdef NEXO_GENERIC
    for (;;) {
        if (!g_running) {
            std::unique_lock<std::mutex> lk(g_ax_mutex);
            ax_resume().wait(lk, [] { return g_running.load(); });
            next = std::chrono::steady_clock::now();
        }
#else
    while (g_running) {
#endif
        // pace frames by the device: run slightly faster/slower to keep the target queued (up to 15%
        // faster while refilling after a stall, at most 5% slower)
        double level = (double)(audio::buffered_frames() - audio::target_frames()) / audio::target_frames();
        double stretch = 1.0 + std::clamp(level * 0.15, -0.15, 0.05);
        next += std::chrono::microseconds((int64_t)(3000 * stretch / game_clock::rate()));
        threads::service_begin();  // a save state waits until the frame is done (voices, callbacks)
        mix_frame(c);
        threads::service_end();
        std::this_thread::sleep_until(next);
        auto now = std::chrono::steady_clock::now();
        if (now - next > std::chrono::milliseconds(30)) next = now;  // don't try to catch up after a stall
    }
}

Voice* voice(uint32_t vpb) {
    if (!g_vpb_base || vpb < g_vpb_base) return nullptr;
    uint32_t i = (vpb - g_vpb_base) / kVpbSize;
#ifdef NEXO_GENERIC
    if (i >= kMaxVoices || vpb != g_voices[i].vpb || !g_voices[i].acquired || g_edits[i].recycling)
        return nullptr;
#endif
    return i < kMaxVoices ? &g_voices[i] : nullptr;
}
Voice* writable_voice(Cpu* c) {
    auto* v = voice(arg(c, 0));
#ifdef NEXO_GENERIC
    if (v) {
        auto& edit = g_edits[v - g_voices];
        if (edit.owner && edit.owner != c) return nullptr;
        if (ax_user(c)) edit.owner = c;
    }
#endif
    return v;
}

}  // namespace

// ---- save states: voices and the registered callbacks (the AX frame thread is idle meanwhile)
#include "../savestate.h"
void ax_ss_save(ss::Writer& w) {
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    w.u8(g_running);
    w.u32(g_vpb_base);
    w.u32(kMaxVoices);
    for (auto& v : g_voices) w.pod(v);
    w.pod(g_app_frame_cb);
    w.pod(g_final_mix_cb);
    w.pod(g_aux_cb);
    w.pod(g_aux_user);
    w.pod(g_aux_return);
    w.pod(g_upsample_stage);
    w.pod(G);
    w.u32((uint32_t)g_aux_frame);
    w.pod(g_drc);  // added later: states without it load with a silent GamePad mix
    w.u8(audio::channels()); // cached guest mixer modes must match the host session
#ifdef NEXO_GENERIC
    w.u32(kMixTag);
    w.pod(g_controls);
    for (const auto& edit : g_edits) w.pod(edit.mix);
    w.u32(kDeviceTag);
    w.pod(g_device_controls);
    w.u32(kRendererTag);
    w.pod(g_renderer);
    w.u32(kRemoteTag);
    w.pod(g_remote);
    SavedRoutes routes{};
    routes.pad_mode=g_pad_mode;
    bool extra=g_pad_mode!=0;
    for (unsigned i=0; i<kMaxVoices; ++i) {
        routes.lfe[i]=g_edits[i].lfe;
        extra |= routes.lfe[i]!=-960;
    }
    if (extra) {
        w.u32(kRouteTag);
        w.pod(routes);
    }
    if (g_multi_base) {
        w.u32(kMultiTag);
        w.u32(g_multi_base);
        w.pod(g_multi);
    }
#endif
}
bool ax_ss_check(ss::Reader r, std::string& why) {
    bool running = r.u8();
    uint32_t base = r.u32();
    if (running && !g_running) { why = "audio is not initialized yet"; return false; }
    if (running && base != g_vpb_base) { why = "audio voices live elsewhere in this session"; return false; }
    uint32_t voices = r.u32();
    if (voices > kMaxVoices) {
        why = "invalid audio voice count";
        return false;
    }
    r.bytes(nullptr, voices * sizeof(Voice) + sizeof(g_app_frame_cb) + sizeof(g_final_mix_cb) + sizeof(g_aux_cb) +
                         sizeof(g_aux_user) + sizeof(g_aux_return) + sizeof(g_upsample_stage) + sizeof(G) +
                         sizeof(uint32_t));
    if (!r.at_end())
        r.bytes(nullptr, sizeof(DrcState));
    int saved_channels = r.at_end() ? 2 : r.u8(); // legacy full states were always stereo
#ifdef NEXO_GENERIC
    if (!r.at_end()) {
        if (r.u32() != kMixTag) { why = "unknown audio controls"; return false; }
        r.bytes(nullptr, sizeof(AxControls) + voices * sizeof(MixChannel));
        if (!r.at_end()) {
            if (r.u32() != kDeviceTag) { why = "unknown audio device controls"; return false; }
            r.bytes(nullptr, sizeof(AxDeviceControls));
            if (!r.at_end()) {
                if (r.u32()!=kRendererTag) { why="unknown audio renderer"; return false; }
                r.bytes(nullptr,sizeof(AxRenderer));
                if (!r.at_end()) {
                    if (r.u32()!=kRemoteTag) { why="unknown remote audio state"; return false; }
                    const auto remote=r.pod<AxRemote>();
                    if (!r.ok || remote.head>=AxRemote::capacity || remote.available>AxRemote::capacity) {
                        why="invalid remote audio queue"; return false;
                    }
                    auto peek=r;
                    if (!peek.at_end() && peek.u32()==kRouteTag) {
                        auto mode=peek.pod<SavedRoutes>().pad_mode;
                        if (!peek.ok || (mode!=0 && mode!=5)) {
                            why="invalid audio routing"; return false;
                        }
                        r=peek;
                    }
                    if (!r.at_end() && (r.u32()!=kMultiTag || !g_multi_base ||
                        r.u32()!=g_multi_base || !r.pod<MultiPool>().valid(voices))) {
                        why="invalid multivoice pool"; return false;
                    }
                }
            }
        }
    }
#endif
    if (!r.ok || !r.at_end() || (saved_channels != 2 && saved_channels != 6)) {
        why = "invalid audio state";
        return false;
    }
    if (saved_channels != audio::channels()) {
        why = std::string("Full save state uses ") + (saved_channels == 6 ? "Surround 5.1" : "Stereo") +
              " speakers. Restart with that setting, or load a normal save / portable state.";
        return false;
    }
    return true;
}
void ax_ss_load(ss::Reader& r) {
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    r.u8();
    r.u32();
    uint32_t n = r.u32();
    for (uint32_t i = 0; i < n && i < (uint32_t)kMaxVoices; i++) g_voices[i] = r.pod<Voice>();
    g_app_frame_cb[0] = 0;
    r.bytes(g_app_frame_cb, sizeof g_app_frame_cb);
    r.bytes(g_final_mix_cb, sizeof g_final_mix_cb);
    r.bytes(g_aux_cb, sizeof g_aux_cb);
    r.bytes(g_aux_user, sizeof g_aux_user);
    r.bytes(g_aux_return, sizeof g_aux_return);
    r.bytes(g_upsample_stage, sizeof g_upsample_stage);
    GuestBuffers g = r.pod<GuestBuffers>();
    if (G.tv48 && g.tv48 != G.tv48) LOG("[savestate] AX buffers moved (%08X -> %08X)", g.tv48, G.tv48);
    g_aux_frame = (int)r.u32() & 1;
    g_drc = DrcState{{}, {}, {}, {0x8000, 0x8000, 0x8000}};
    if (!r.at_end()) g_drc = r.pod<DrcState>();
    if (!r.at_end()) r.u8(); // mode was validated before restoring guest memory
#ifdef NEXO_GENERIC
    g_controls = {};
    g_device_controls = {};
    g_renderer = {};
    g_remote = {};
    g_device_frame[0] = g_device_frame[1] = {};
    g_tv_transfer.reset();
    g_pad_mode = 0;
    g_ax_user_count = 0;
    for (auto& edit : g_edits) edit = {};
    g_multi = {};
    if (!r.at_end() && r.u32() == kMixTag) {
        g_controls = r.pod<AxControls>();
        for (uint32_t i = 0; i < n && i < kMaxVoices; ++i)
            g_edits[i].mix = r.pod<MixChannel>();
        g_device_controls.sound_mode[0] = g_controls.mono ? 0 : 1;
        if (!r.at_end() && r.u32() == kDeviceTag)
            g_device_controls = r.pod<AxDeviceControls>();
        if (!r.at_end() && r.u32()==kRendererTag) g_renderer=r.pod<AxRenderer>();
        if (!r.at_end() && r.u32()==kRemoteTag) {
            auto remote=r.pod<AxRemote>();
            if (r.ok && remote.head<AxRemote::capacity && remote.available<=AxRemote::capacity)
                g_remote=remote;
            auto peek=r;
            if (!peek.at_end() && peek.u32()==kRouteTag) {
                const auto routes=peek.pod<SavedRoutes>();
                if (!peek.ok || (routes.pad_mode!=0 && routes.pad_mode!=5)) return;
                g_pad_mode=routes.pad_mode;
                for (unsigned i=0; i<kMaxVoices; ++i) g_edits[i].lfe=routes.lfe[i];
                r=peek;
            }
            if (!r.at_end() && r.u32()==kMultiTag && r.u32()==g_multi_base) {
                auto pool=r.pod<MultiPool>();
                if (r.ok && pool.valid(n)) g_multi=pool;
            }
        }
    }
#endif
    memset(g_up_hist, 0, sizeof g_up_hist);
    memset(g_drc_up_hist, 0, sizeof g_drc_up_hist);
    memset(g_post_hist, 0, sizeof g_post_hist);
    memset(g_gamepad_only_hist, 0, sizeof g_gamepad_only_hist);
    memset(g_gamepad_only, 0, sizeof g_gamepad_only);
    memset(g_drc_aux_idle, 0, sizeof g_drc_aux_idle);
    audio::flush();
}

static void start_renderer(uint32_t rate,uint32_t pipeline) {
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    if (g_running) return;
#ifdef NEXO_GENERIC
    std::fill_n(g_edits, kMaxVoices, VoiceEdit{});
    g_controls = {};
    g_device_controls = {};
    g_renderer = {};
    g_remote = {};
    g_device_frame[0] = g_device_frame[1] = {};
    g_tv_transfer.reset();
    g_pad_mode = 0;
    g_ax_user_count = 0;
    g_exceed_cb = 0;
    g_voice_limit = kMaxVoices;
    g_renderer.high_rate=uint8_t(rate);
    g_renderer.pipeline=uint8_t(pipeline);
    const bool allocate = !g_vpb_base;
#else
    constexpr bool allocate = true;
#endif
    if (allocate) g_vpb_base = mem::runtime_alloc(kVpbSize * kMaxVoices, 32);
    else memset(mem::ptr(g_vpb_base), 0, kVpbSize * kMaxVoices);
    for (int i = 0; i < kMaxVoices; i++) {
        g_voices[i] = Voice{};
        memset(g_drc.mix[i], 0, sizeof g_drc.mix[i]);
        g_voices[i].vpb = g_vpb_base + i * kVpbSize;
        st32(g_voices[i].vpb + kVpbIndex, i);
    }
    if (allocate) {
        init_buffers();
        audio::init();
    }
#ifdef NEXO_GENERIC
    if (!g_ax_worker) {
        g_ax_worker = host::start_thread(frame_thread, 4 << 20);
        if (!g_ax_worker) {
            LOG("[ax] audio worker creation failed");
            return;
        }
    }
    g_running = true;
    ax_resume().notify_one();
#else
    g_running = true;
    host::start_thread(frame_thread, 4 << 20);
#endif
    LOG("[ax] initialized, %d voices", kMaxVoices);
}
HLE(snd_core, AXInit) { start_renderer(0,0); }
HLE(snd_core, AXQuit) {
#ifdef NEXO_GENERIC
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    g_drc_vs_mode = 0;
    g_device_controls = {};
    g_renderer = {};
    g_remote = {};
    g_device_frame[0] = g_device_frame[1] = {};
    g_tv_transfer.reset();
    g_pad_mode = 0;
    g_ax_user_count = 0;
    for (auto& bank : g_matrices) bank = AxMatrices{};
    if (!g_running) return;
    g_running = false;
    ++g_ax_generation;
    clear_groups();
    for (auto& v : g_voices) {
        v.acquired = false;
        v.state = 0;
        st32(v.vpb + kVpbState, 0);
    }
    memset(g_app_frame_cb, 0, sizeof g_app_frame_cb);
    memset(g_final_mix_cb, 0, sizeof g_final_mix_cb);
    memset(g_aux_cb, 0, sizeof g_aux_cb);
    memset(g_aux_user, 0, sizeof g_aux_user);
    std::fill_n(g_aux_return, kAuxBuses, uint16_t(0x8000));
    memset(g_upsample_stage, 0, sizeof g_upsample_stage);
    g_drc = DrcState{{}, {}, {}, {0x8000, 0x8000, 0x8000}};
    memset(g_up_hist, 0, sizeof g_up_hist);
    memset(g_drc_up_hist, 0, sizeof g_drc_up_hist);
    memset(g_post_hist, 0, sizeof g_post_hist);
    memset(g_gamepad_only_hist, 0, sizeof g_gamepad_only_hist);
    memset(g_drc_aux_idle, 0, sizeof g_drc_aux_idle);
    g_aux_frame = 0;
    g_clear_aux = true;
    g_exceed_cb = 0;
    audio::flush();
#else
    g_running = false;
#endif
}
#ifdef NEXO_GENERIC
HLE(snd_core, AXUserBegin) {
    if (g_in_ax_callback) { ret(c, -2); return; }
    std::lock_guard lk(g_ax_mutex);
    auto* user = ax_user(c);
    if (!user) {
        if (g_ax_user_count == kMaxVoices) { ret(c, -4); return; }
        user = &g_ax_users[g_ax_user_count++];
        *user = {c, 0};
    }
    if (user->depth == INT32_MAX) { ret(c, -4); return; }
    ret(c, ++user->depth);
}
HLE(snd_core, AXUserEnd) {
    if (g_in_ax_callback) { ret(c, -2); return; }
    std::lock_guard lk(g_ax_mutex);
    auto* user = ax_user(c);
    if (!user) { ret(c, -3); return; }
    ret(c, --user->depth);
    if (user->depth) return;
    *user = g_ax_users[--g_ax_user_count];
    for (auto& edit : g_edits)
        if (edit.owner == c && !edit.depth) edit.owner = nullptr;
}
HLE(snd_core, AXUserIsProtected) {
    std::lock_guard lk(g_ax_mutex);
    ret(c, g_ax_user_count != 0);
}
#else
HLE(snd_core, AXUserBegin) {}
HLE(snd_core, AXUserEnd) {}
HLE(snd_core, AXUserIsProtected) { ret(c, 0); }
#endif
HLE(snd_core, AXInitProfile) {}
HLE(snd_core, AXGetSwapProfile) { ret(c, 0); }

HLE(snd_core, AXRegisterAppFrameCallback) {
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    for (uint32_t& cb : g_app_frame_cb)
        if (!cb) { cb = arg(c, 0); break; }
    ret(c, 0);
}
HLE(snd_core, AXDeregisterAppFrameCallback) {
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    for (uint32_t& cb : g_app_frame_cb)
        if (cb == arg(c, 0)) {
#ifdef NEXO_GENERIC
            ++g_app_frame_epoch[&cb - g_app_frame_cb];
#endif
            cb = 0;
        }
    ret(c, 0);
}
HLE(snd_core, AXRegisterDeviceFinalMixCallback) {
#ifdef NEXO_GENERIC
    std::lock_guard<std::mutex> lk(g_ax_mutex);
#endif
    if (arg(c, 0) < 3) g_final_mix_cb[arg(c, 0)] = arg(c, 1);
    ret(c, 0);
}
HLE(snd_core, AXGetDeviceFinalMixCallback) {
#ifdef NEXO_GENERIC
    std::lock_guard<std::mutex> lk(g_ax_mutex);
#endif
    if (arg(c, 1)) st32(arg(c, 1), arg(c, 0) < 3 ? g_final_mix_cb[arg(c, 0)] : 0);
    ret(c, 0);
}
HLE(snd_core, AXRegisterAuxCallback) {
    // (device, deviceIndex, auxBus, func, userParam); the TV's and the first GamePad's buses are mixed
    uint32_t dev = arg(c, 0), idx = arg(c, 1), bus = arg(c, 2);
    LOG("[ax] aux callback: device %u index %u bus %u func %08X", dev, idx, bus, arg(c, 3));
#ifdef NEXO_GENERIC
    if (dev > 1) { ret(c, -1); return; }
    if (idx) { ret(c, -2); return; }
#endif
    if (bus >= kAuxBuses) { ret(c, (uint32_t)-5); return; }
    if (dev == 0) {
#ifdef NEXO_GENERIC
        std::lock_guard<std::mutex> lk(g_ax_mutex);
#endif
        bind_effect(0, bus, arg(c, 3), arg(c, 4));
    } else if (dev == 1 && idx == 0) {
        std::lock_guard<std::mutex> lk(g_ax_mutex);
        bind_effect(1, bus, arg(c, 3), arg(c, 4));
        g_drc_aux_idle[bus] = 0;
    }
    ret(c, 0);
}
HLE(snd_core, AXSetAuxReturnVolume) {
#ifdef NEXO_GENERIC
    std::lock_guard<std::mutex> lk(g_ax_mutex);
#endif
    // (device, deviceIndex, auxBus, volume)
    if (arg(c, 2) < kAuxBuses) {
        if (arg(c, 0) == 0) g_aux_return[arg(c, 2)] = (uint16_t)arg(c, 3);
        else if (arg(c, 0) == 1 && arg(c, 1) == 0) g_drc.aux_return[arg(c, 2)] = (uint16_t)arg(c, 3);
    }
    ret(c, 0);
}
HLE(snd_core, AXGetDeviceMode) {
    audio::init(); // capability negotiation must precede the game's mode queries
#ifdef NEXO_GENERIC
    std::lock_guard lk(g_ax_mutex);
    if (arg(c,0)>2) { ret(c,-1); return; }
    if (arg(c,1) && ((arg(c,1)&3) || !cafe_sync::mapped(arg(c,1),4))) { ret(c,-3); return; }
    const uint32_t mode = arg(c,0)==0 ? tv_mode() : arg(c,0)==1 ? g_pad_mode : 0;
#else
    const uint32_t mode = arg(c, 0) == 0 && audio::channels() == 6 ? 3 : 0; // AX_MODE_6CH / STEREO
#endif
    if (arg(c, 1))
        st32(arg(c, 1), mode);
    if (getenv("WWHD_AUDIO_MODE_TRACE"))
        LOG("[ax] device %u mode %u caller %08x", arg(c, 0), mode, c->lr);
    ret(c, 0);
}
HLE(snd_core, AXSetDeviceUpsampleStage) {
#ifdef NEXO_GENERIC
    std::lock_guard<std::mutex> lk(g_ax_mutex);
#endif
    if (arg(c, 0) > 2) { ret(c, -1); return; }
    g_upsample_stage[arg(c, 0)] = arg(c, 1) != 0;
    ret(c, 0);
}
#ifndef NEXO_GENERIC
HLE(snd_core, AXSetDeviceLinearUpsampler) { ret(c, 0); }
HLE(snd_core, AXSetDeviceCompressor) { ret(c, 0); }
HLE(snd_core, AXSetDefaultMixerSelect) {}
#endif
#ifdef NEXO_GENERIC
HLE(snd_core, AXSetDRCVSMode) {
    const uint32_t mode = arg(c, 0);
    if (mode > 3) { ret(c, uint32_t(-5)); return; }
    g_drc_vs_mode.store(mode, std::memory_order_relaxed);
    ret(c, 0);
}
HLE(snd_core, AXGetDRCVSMode) {
    const uint32_t out = arg(c, 0);
    if ((out & 3) || !cafe_sync::mapped(out, 4) || out < mem::kMem2Start ||
        (out >= mem::kRuntimeEnd && out < mem::kFgBucket)) {
        ret(c, uint32_t(-5));
        return;
    }
    st32(out, g_drc_vs_mode.load(std::memory_order_relaxed));
    ret(c, 0);
}
#else
HLE(snd_core, AXSetDRCVSMode) { ret(c, 0); }
#endif
HLE(snd_core, AXSetDRCVSLC) { ret(c, 0); }
HLE(snd_core, AXSetDRCVSSpeakerPosition) { ret(c, 0); }
#ifndef NEXO_GENERIC
HLE(snd_core, AXSetDRCVSSurroundDepth) { ret(c, 0); }
HLE(snd_core, AXSetDRCVSDownmixBalance) { ret(c, 0); }
#endif
HLE(snd_core, AXSetDRCVSSurroundLevelGain) { ret(c, 0); }
#ifndef NEXO_GENERIC
HLE(snd_core, AXSetDRCVSOutputGain) { ret(c, 0); }
#endif
HLE(snd_core, DRCVS_SetOutputMode) { ret(c, 0); }
HLE(snd_core, DRCVS_Process) { ret(c, 0); }
#ifndef NEXO_GENERIC
HLE(snd_core, AXRmtGetSamplesLeft) { ret(c, 0); }
HLE(snd_core, AXRmtGetSamples) { ret(c, 0); }
HLE(snd_core, AXRmtAdvancePtr) { ret(c, 0); }
#endif

// sound trace window, started by the capture key (input thread) and read by AX calls
static std::mutex g_sound_trace_mutex;
static FILE* g_sound_trace = nullptr;
static uint64_t g_sound_trace_end = 0;
static FILE* sound_trace_file() {  // g_ax_mutex held
    std::lock_guard<std::mutex> lk(g_sound_trace_mutex);
    if (g_sound_trace && timebase::now() > g_sound_trace_end) {
        fclose(g_sound_trace);
        g_sound_trace = nullptr;
        LOG("[ax] sound trace written");
    }
    return g_sound_trace;
}
namespace ax {
void start_sound_trace(const char* path, double seconds) {
    std::lock_guard<std::mutex> lk(g_sound_trace_mutex);
    if (g_sound_trace) fclose(g_sound_trace);
    g_sound_trace = fopen(path, "w");
    g_sound_trace_end = timebase::now() + (uint64_t)(seconds * timebase::kTicksPerSec);
    if (g_sound_trace) {
        fprintf(g_sound_trace, "# voice starts for %.0f s (time, frame phase, voice, sample data, guest call chain)\n", seconds);
        fflush(g_sound_trace);
    }
    LOG("[ax] recording sound activity to %s", path);
}
}  // namespace ax

// one line per voice start while the sound trace runs: time, frame phase, voice, sample data, call chain
static void trace_voice_start(Cpu* c, uint32_t voice_addr, uint32_t samples) {
    FILE* f = sound_trace_file();
    if (!f) return;
    char buf[400];
    int n = snprintf(buf, sizeof buf, "%10.3f ms  %-10s voice %08X samples %08X  lr=%08X",
                     timebase::now() * 1000.0 / timebase::kTicksPerSec, "native", voice_addr, samples, c->lr);
    for (uint32_t sp = c->r[1], i = 0; i < 9 && sp; i++) {
        uint32_t prev = ld32(sp);
        if (!prev || prev <= sp) break;
        n += snprintf(buf + n, sizeof buf - n, " <- %08X", ld32(prev + 4));
        sp = prev;
    }
    fprintf(f, "%s\n", buf);
    fflush(f);
}

// debug: WWHD_AX_STATS=1 logs calls per second of the voice API every 5 s
enum { kAxStatCount = 15 };
static const char* kAxStatNames[kAxStatCount] = {"AXAcquireVoiceEx", "AXFreeVoice", "AXSetVoiceState", "AXSetVoiceOffsets", "AXSetVoiceLoop", "AXSetVoiceEndOffsetEx", "AXSetVoiceLoopOffsetEx", "AXSetVoiceSrcRatio", "AXSetVoiceSrc", "AXSetVoiceVe", "AXSetVoiceDeviceMix", "AXSetVoiceAdpcm", "AXSetVoiceAdpcmLoop", "AXSetVoiceType", "AXSetVoicePriority"};
static std::atomic<uint32_t> g_ax_stats[kAxStatCount];
static void ax_stat(int i) {
    static const bool on = getenv("WWHD_AX_STATS") != nullptr;
    if (!on) return;
    g_ax_stats[i]++;
    static std::atomic<uint64_t> t0{timebase::now()};
    uint64_t t = timebase::now(), s0 = t0.load();
    if (t - s0 > 5 * timebase::kTicksPerSec && t0.compare_exchange_strong(s0, t)) {
        char buf[600];
        int n = snprintf(buf, sizeof buf, "[ax] calls/s (%s):", "native");
        for (int k = 0; k < kAxStatCount; k++) {
            uint32_t v = g_ax_stats[k].exchange(0);
            if (v) n += snprintf(buf + n, sizeof buf - n, " %s=%.1f", kAxStatNames[k] + 2, v * (double)timebase::kTicksPerSec / (double)(t - s0));
        }
        LOG("%s", buf);
    }
}

// test aid: WWHD_SOUND_TRACE=file records voice starts for the first 60 s after the first voice
static void sound_trace_env() {
    static bool done = false;
    if (done) return;
    done = true;
    if (const char* e = getenv("WWHD_SOUND_TRACE")) ax::start_sound_trace(e, 60.0);
}

#ifdef NEXO_GENERIC
#include "ax_voice.inc"
#else
HLE(snd_core, AXAcquireVoiceEx) {
    ax_stat(0);
    sound_trace_env();
    {
        // debug: WWHD_VOICE_RATE=1 logs voice acquisitions per second every 5 s
        static const bool rate = getenv("WWHD_VOICE_RATE") != nullptr;
        if (rate) {
            static uint64_t n = 0, t0 = timebase::now();
            n++;
            uint64_t t = timebase::now();
            if (t - t0 > 5 * timebase::kTicksPerSec) {
                LOG("[ax] %.1f voices/s (%s)", n * (double)timebase::kTicksPerSec / (double)(t - t0), "native");
                n = 0;
                t0 = t;
            }
        }
        // debug: WWHD_TRACE_VOICE=n logs voice acquisitions with the frame phase (frame interpolation)
        static int trace = getenv("WWHD_TRACE_VOICE") ? atoi(getenv("WWHD_TRACE_VOICE")) : 0;
        if (trace > 0) {
            trace--;
            char buf[256];
            int n = snprintf(buf, sizeof buf, "[ax] acquire voice (%s) lr=%08X", "native", c->lr);
            for (uint32_t sp = c->r[1], i = 0; i < 7 && sp; i++) {
                uint32_t prev = ld32(sp);
                if (!prev || prev <= sp) break;
                n += snprintf(buf + n, sizeof buf - n, " <- %08X", ld32(prev + 4));
                sp = prev;
            }
            LOG("%s", buf);
        }
    }
    // (priority, callbackEx, userParam)
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    for (Voice& v : g_voices) {
        if (v.acquired) continue;
        uint32_t vpb = v.vpb;
        v = Voice{};
        memset(g_drc.mix[&v - g_voices], 0, sizeof g_drc.mix[0]);
        v.vpb = vpb;
        v.acquired = true;
        st32(vpb + kVpbState, 0);
        st32(vpb + kVpbPriority, arg(c, 0));
        st32(vpb + kVpbCallback, 0);
        st32(vpb + kVpbCallbackEx, arg(c, 1));
        st32(vpb + kVpbUser, arg(c, 2));
        ret(c, vpb);
        return;
    }
    LOG("[ax] out of voices");
    ret(c, 0);
}
#endif
HLE(snd_core, AXFreeVoice) {
    ax_stat(1);
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    if (Voice* v = writable_voice(c)) {
#ifdef NEXO_GENERIC
        detach_channel(unsigned(v - g_voices));
        g_edits[v - g_voices] = {};
#endif
        v->acquired = false;
        v->state = 0;
        st32(v->vpb + kVpbState, 0);
    }
}
HLE(snd_core, AXSetVoiceState) {
    ax_stat(2);
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    if (Voice* v = writable_voice(c)) {
        if (v->state != 1 && (arg(c, 1) & 0xFFFF) == 1) {
            if (v->type == 0) g_sfx_started++;
            trace_voice_start(c, arg(c, 0), v->samples);
        }
        v->state = arg(c, 1) & 0xFFFF;
        st32(v->vpb + kVpbState, v->state);
    }
}
HLE(snd_core, AXSetVoiceType) {
    ax_stat(13);
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    if (Voice* v = writable_voice(c)) v->type = (uint16_t)arg(c, 1);
}
HLE(snd_core, AXSetVoiceOffsets) {
    ax_stat(3);
    // AXPBOFFSET: +0 format, +2 loop, +4 loopOffset, +8 endOffset, +C currentOffset, +10 samples (relative to samples)
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    Voice* v = writable_voice(c);
    uint32_t o = arg(c, 1);
    if (!v) return;
#ifdef NEXO_GENERIC
    if ((o & 3) || !cafe_sync::mapped(o, 20)) return;
#endif
    v->format = ld16(o);
    v->loop = ld16(o + 2);
    v->samples = ld32(o + 0x10);
    trace_voice_start(c, arg(c, 0), v->samples);  // new sample data on a voice = a (re)started sound
    uint32_t b = base_units(v->format, v->samples);
    v->loop_abs = b + ld32(o + 4);
    v->end_abs = b + ld32(o + 8);
    v->cur_abs = b + ld32(o + 0xC);
    write_offsets(*v);
}
#ifdef NEXO_GENERIC
// The Ex forms operate in the format's native address units. The setter
// must leave the caller's offsets record intact even when rebasing.
HLE(snd_core, AXSetVoiceOffsetsEx) {
    const auto p=arg(c,1), samples=arg(c,2);
    if ((p&3) || !cafe_sync::mapped(p,20) || !samples) return;
    std::lock_guard lk(g_ax_mutex);
    auto* v=writable_voice(c);
    if (!v) return;
    v->format=ld16(p);
    v->loop=ld16(p+2);
    v->samples=samples;
    const auto base=base_units(v->format,samples);
    v->loop_abs=base+ld32(p+4);
    v->end_abs=base+ld32(p+8);
    v->cur_abs=base+ld32(p+12);
    trace_voice_start(c,v->vpb,samples);
    write_offsets(*v);
}
HLE(sndcore2, AXGetVoiceOffsetsEx) {
    const auto p=arg(c,1), samples=arg(c,2);
    if ((p&3) || !cafe_sync::mapped(p,20) || !samples) return;
    std::lock_guard lk(g_ax_mutex);
    auto* v=writable_voice(c);
    if (!v) return;
    v->samples=samples;
    write_offsets(*v);
    std::memmove(mem::ptr(p),mem::ptr(v->vpb+kVpbOffsets),20);
}
#endif
HLE(snd_core, AXGetVoiceOffsets) {
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    Voice* v = voice(arg(c, 0));
    uint32_t o = arg(c, 1);
    if (!v) return;
#ifdef NEXO_GENERIC
    if ((o&3) || !cafe_sync::mapped(o,20)) return;
#endif
    uint32_t b = base_units(v->format, v->samples);
    st16(o, v->format);
    st16(o + 2, v->loop);
    st32(o + 4, v->loop_abs - b);
    st32(o + 8, v->end_abs - b);
    st32(o + 0xC, v->cur_abs - b);
    st32(o + 0x10, v->samples);
}
HLE(snd_core, AXSetVoiceLoop) {
    ax_stat(4);
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    if (Voice* v = writable_voice(c)) { v->loop = (uint16_t)arg(c, 1); write_offsets(*v); }
}
// "Ex" offsets are relative to a new sample base
HLE(snd_core, AXSetVoiceEndOffsetEx) {
    ax_stat(5);
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    if (Voice* v = writable_voice(c)) {
        v->samples = arg(c, 2);
        v->end_abs = base_units(v->format, v->samples) + arg(c, 1);
        write_offsets(*v);
    }
}
HLE(snd_core, AXSetVoiceLoopOffsetEx) {
    ax_stat(6);
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    if (Voice* v = writable_voice(c)) {
        v->samples = arg(c, 2);
        v->loop_abs = base_units(v->format, v->samples) + arg(c, 1);
        write_offsets(*v);
    }
}
HLE(snd_core, AXGetVoiceCurrentOffsetEx) {
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    Voice* v = voice(arg(c, 0));
    ret(c, v ? v->cur_abs - base_units(v->format, arg(c, 1)) : 0);
}
HLE(snd_core, AXGetVoiceLoopCount) {
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    Voice* v = voice(arg(c, 0));
    ret(c, v ? v->loop_count : 0);
}
HLE(snd_core, AXSetVoiceSrcRatio) {
    ax_stat(7);
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    if (Voice* v = writable_voice(c)) {
        double r = c->f[1].ps0 * 65536.0;
        v->ratio = (uint32_t)std::clamp(r, 0.0, (double)0x80000);
    }
    ret(c, 0);
}
HLE(snd_core, AXSetVoiceSrc) {
    ax_stat(8);
    // AXPBSRC: +0 ratioHi, +2 ratioLo, +4 currentFrac, +6 history[4]
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    uint32_t s = arg(c, 1);
    if (Voice* v = writable_voice(c)) {
        v->ratio = (uint32_t)ld16(s) << 16 | ld16(s + 2);
        v->frac = ld16(s + 4);
        v->prev = (int16_t)ld16(s + 6);
        v->cur = (int16_t)ld16(s + 8);
    }
}
HLE(snd_core, AXSetVoiceSrcType) {
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    if (Voice* v = writable_voice(c)) {
        uint32_t t = arg(c, 1);
        v->filter = t == 0 ? FILTER_NONE : t == 1 ? FILTER_LINEAR : FILTER_TAP;
    }
}
HLE(snd_core, AXSetVoiceVe) {
    ax_stat(9);
    // AXPBVE: +0 currentVolume u16, +2 currentDelta s16
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    if (Voice* v = writable_voice(c)) {
#ifdef NEXO_GENERIC
        auto& control = g_edits[v - g_voices].mix;
        control.pending = 0;
        control.started = 1;
#endif
        v->ve_vol = ld16(arg(c, 1));
        v->ve_delta = (int16_t)ld16(arg(c, 1) + 2);
    }
}
#ifdef NEXO_GENERIC
#include "ax_mix.inc"
#include "ax_controls.inc"
#include "ax_devices.inc"
#include "ax_output.inc"
#include "ax_renderer.inc"
#include "ax_remote.inc"
#include "ax_remix.inc"
#endif
HLE(snd_core, AXSetVoiceDeviceMix) {
    ax_stat(10);
    // (vpb, device, deviceIndex, AXCHMIX* mix): per channel, 4 buses of {vol u16, delta s16}
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    Voice* v = writable_voice(c);
    uint32_t dev = arg(c, 1), idx = arg(c, 2), mix = arg(c, 3);
    if (!v || !mix) { ret(c, (uint32_t)-3); return; }
#ifdef NEXO_GENERIC
    if (dev>2) { ret(c,-1); return; }
    if (idx >= (dev==2 ? AxRemote::channels : 1u)) { ret(c,-2); return; }
    const unsigned bytes = dev==2 ? 4u : 4*kBuses*(dev ? kDrcChannels : kTvChannels);
    if ((mix&1) || !cafe_sync::mapped(mix, bytes)) { ret(c,-3); return; }
    if (dev==2) {
        g_remote.route[v-g_voices].mix[idx]={ld16(mix),int16_t(ld16(mix+2))};
        ret(c,0);
        return;
    }
    g_edits[v - g_voices].mix.device[dev].pending = 0;
#endif
    if (dev == 0 && idx == 0)
        for (int ch = 0; ch < kTvChannels; ch++)
            for (int b = 0; b < kBuses; b++) {
                uint32_t e = mix + 4 * (ch * kBuses + b);
                v->tv[ch][b].vol = ld16(e);
                v->tv[ch][b].delta = (int16_t)ld16(e + 2);
            }
    // GamePad: the game sets it for every voice (NW4F, 028A710C) and moves all sound here in
    // Off-TV Play; the second GamePad (idx 1) is not mixed
    if (dev == 1 && idx == 0)
        for (int ch = 0; ch < kDrcChannels; ch++)
            for (int b = 0; b < kBuses; b++) {
                uint32_t e = mix + 4 * (ch * kBuses + b);
                g_drc.mix[v - g_voices][ch][b].vol = ld16(e);
                g_drc.mix[v - g_voices][ch][b].delta = (int16_t)ld16(e + 2);
            }
    ret(c, 0);
}
HLE(snd_core, AXSetVoiceAdpcm) {
    ax_stat(11);
    // AXPBADPCM: a[16], gain, pred_scale, yn1, yn2
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    uint32_t a = arg(c, 1);
    if (Voice* v = writable_voice(c)) {
        for (int i = 0; i < 16; i++) v->coef[i] = (int16_t)ld16(a + 2 * i);
        v->scale = ld16(a + 0x22);
        v->yn1 = (int16_t)ld16(a + 0x24);
        v->yn2 = (int16_t)ld16(a + 0x26);
    }
}
HLE(snd_core, AXSetVoiceAdpcmLoop) {
    ax_stat(12);
    // AXPBADPCMLOOP: loop_pred_scale, loop_yn1, loop_yn2
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    uint32_t a = arg(c, 1);
    if (Voice* v = writable_voice(c)) {
        v->loop_scale = ld16(a);
        v->loop_yn1 = (int16_t)ld16(a + 2);
        v->loop_yn2 = (int16_t)ld16(a + 4);
    }
}
#ifdef NEXO_GENERIC
#include "ax_multivoice.inc"
#endif
HLE(snd_core, AXSetVoiceLpf) {
    // AXPBLPF: on, yn1, a0, b0
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    uint32_t p = arg(c, 1);
    if (Voice* v = writable_voice(c)) {
        v->lpf_on = ld16(p);
        v->lpf_yn1 = (int16_t)ld16(p + 2);
        v->lpf_a0 = (int16_t)ld16(p + 4);
        v->lpf_b0 = (int16_t)ld16(p + 6);
    }
}
HLE(snd_core, AXSetVoiceLpfCoefs) {
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    if (Voice* v = writable_voice(c)) {
        v->lpf_a0 = (int16_t)arg(c, 1);
        v->lpf_b0 = (int16_t)arg(c, 2);
    }
}
HLE(snd_core, AXSetVoiceBiquad) {
    // AXPBBIQUAD: on, xn1, xn2, yn1, yn2, b0, b1, b2, a1, a2
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    uint32_t p = arg(c, 1);
    if (Voice* v = writable_voice(c)) {
        v->bq_on = ld16(p);
        v->bq_xn1 = (int16_t)ld16(p + 2);
        v->bq_xn2 = (int16_t)ld16(p + 4);
        v->bq_yn1 = (int16_t)ld16(p + 6);
        v->bq_yn2 = (int16_t)ld16(p + 8);
        v->bq_b0 = (int16_t)ld16(p + 0xA);
        v->bq_b1 = (int16_t)ld16(p + 0xC);
        v->bq_b2 = (int16_t)ld16(p + 0xE);
        v->bq_a1 = (int16_t)ld16(p + 0x10);
        v->bq_a2 = (int16_t)ld16(p + 0x12);
    }
}
HLE(snd_core, AXSetVoiceBiquadCoefs) {
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    if (Voice* v = writable_voice(c)) {
        v->bq_b0 = (int16_t)arg(c, 1);
        v->bq_b1 = (int16_t)arg(c, 2);
        v->bq_b2 = (int16_t)arg(c, 3);
        v->bq_a1 = (int16_t)arg(c, 4);
        v->bq_a2 = (int16_t)arg(c, 5);
    }
}
HLE(snd_core, AXComputeLpfCoefs) {
    // (freq, u16* a0, u16* b0)
    std::lock_guard lk(g_ax_mutex);
    float t1 = cosf((float)arg(c, 0) / (input_samples()*1000/3) * 6.2831855f);
    float t2 = 2.0f - t1;
    t1 = -((sqrtf(t2 * t2 - 1.0f) - t2) * 32768.0f);
    uint16_t r = (uint16_t)t1;
    st16(arg(c, 1), 0x7FFF - r);
    st16(arg(c, 2), r);
}
HLE(snd_core, AXSetVoicePriority) {
    ax_stat(14);
#ifdef NEXO_GENERIC
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    if (auto* v = writable_voice(c)) st32(v->vpb + kVpbPriority, arg(c, 1));
#endif
}
#ifndef NEXO_GENERIC
HLE(snd_core, AXSetVoiceMixerSelect) { ret(c, 0); }
#endif
#ifndef NEXO_GENERIC
HLE(snd_core, AXSetVoiceRmtOn) {}
#endif
HLE(snd_core, AXSetVoiceRmtIIR) {}
HLE(snd_core, AXSetVoiceRmtIIRCoefs) {}
#ifndef NEXO_GENERIC
HLE(snd_core, AXDecodeAdpcmData) { LOG("[ax] AXDecodeAdpcmData called (not implemented)"); }
#endif

HLE(snd_core, AXRegisterCallback) {
#ifdef NEXO_GENERIC
    register_frame_callback(c);
#else
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    for (uint32_t& cb : g_app_frame_cb)
        if (!cb) { cb = arg(c, 0); break; }
    ret(c, 0);
#endif
}
#ifdef NEXO_GENERIC
HLE(sndcore2, AIGetDMALength) { HLE_BODY_CALL(snd_core, AIGetDMALength, c); }
HLE(sndcore2, AIGetDMAStartAddr) { HLE_BODY_CALL(snd_core, AIGetDMAStartAddr, c); }
#endif
HLE(snd_core, AXPrepareEfxData) {
#ifdef NEXO_GENERIC
    prepare_effect_data(c);
#else
    ret(c, 0);
#endif
}
#ifndef NEXO_GENERIC
HLE(snd_core, AIGetDMAStartAddr) { ret(c, 0); }
HLE(snd_core, AIGetDMALength) { ret(c, 0); }
#endif
HLE(snd_core, AI2GetDMAStartAddr) { ret(c, 0); }
HLE(snd_core, AI2GetDMALength) { ret(c, 0); }

#ifdef NEXO_GENERIC
#include "ax_aliases.inc"
#endif
