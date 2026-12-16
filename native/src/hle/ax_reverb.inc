// SPDX-License-Identifier: MPL-2.0
// Host implementation of AXFXMultiChReverb for the signed planar AX buses.
// The exposed parameter block is guest-owned. DSP history stays on the host.
// This uses a Schroeder network, not the original DSP's proprietary impulse.
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace {
constexpr unsigned kFxChannels = 6;

// Two integer reflection patterns and seven scalar controls at +08..+20.
// These acoustic presets approximate the room sizes, with time in seconds.
struct Room {
    uint32_t early_pattern, late_pattern;
    float early, late, predelay, decay, diffusion, damping, width;
};
constexpr Room rooms[] = {
    {0, 0, .35f, .32f, .005f,  .48f, .48f, .56f, .08f},
    {1, 1, .32f, .44f, .010f,  .92f, .60f, .46f, .13f},
    {2, 1, .28f, .54f, .015f, 1.65f, .68f, .36f, .18f},
    {3, 2, .22f, .62f, .024f, 2.64f, .74f, .32f, .22f},
    {4, 3, .18f, .65f, .038f, 4.20f, .80f, .27f, .26f},
};

struct Delay {
    std::vector<float> data;
    unsigned head = 0;
    float filtered = 0, feedback = 0;
    float read() const { return data[head]; }
    void push(float sample) {
        data[head] = sample;
        if (++head == data.size()) head = 0;
    }
};

struct FxChannel {
    Delay predelay, comb[4], diffuse[2];
    void setup(const Room& room, unsigned rate, unsigned ch) {
        predelay.data.resize(std::max(1u, unsigned(rate * room.predelay) +
                                           (room.early_pattern % 5) * 7 + ch * 3));
        constexpr unsigned lengths[] = {1013, 1151, 1277, 1429};
        for (int i = 0; i < 4; ++i) {
            unsigned n = (lengths[i] + ch * 19 + (room.late_pattern % 4) * 43) * rate / 32000;
            comb[i].data.resize(n | 1u);
            // The feedback gain falls by 60 dB after one decay period.
            comb[i].feedback = std::pow(.001f, float(n | 1u) / (rate * room.decay));
        }
        diffuse[0].data.resize(((163 + 3 * ch) * rate / 32000) | 1u);
        diffuse[1].data.resize(((383 + 5 * ch) * rate / 32000) | 1u);
    }
    float tick(float input, const Room& room) {
        const float early = predelay.read();
        predelay.push(input);
        float tail = 0;
        for (auto& d : comb) {
            const float delayed = d.read();
            d.filtered += (1.0f - room.damping) * (delayed - d.filtered);
            d.push(early + d.feedback * d.filtered);
            tail += .25f * delayed;
        }
        for (auto& d : diffuse) {
            const float delayed = d.read();
            const float output = delayed - room.diffusion * tail;
            d.push(tail + room.diffusion * output);
            tail = output;
        }
        return room.early * early + room.late * tail;
    }
};

struct Reverb {
    Room params;
    FxChannel channels[kFxChannels];
    Reverb(uint32_t address, uint32_t rate) {
        auto control = [address](int index, float low, float high, float fallback) {
            float value = float(ldf32(address + 8 + 4 * index));
            return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
        };
        params = {ld32(address), ld32(address + 4),
                  control(0, 0, 1, .25f), control(1, 0, 1, .5f),
                  control(2, 0, .2f, .01f), control(3, .05f, 12.f, 1.f),
                  control(4, 0, .88f, .65f), control(5, 0, .97f, .35f),
                  control(6, 0, 1, .15f)};
        for (unsigned ch = 0; ch < kFxChannels; ++ch) channels[ch].setup(params, rate, ch);
    }
    void process(uint32_t ptrs, unsigned count, unsigned samples) {
        // Read a sample from every active channel before writing the wet return.
        // The AX mixer already adds the dry bus and applies the aux return gain.
        uint32_t addr[kFxChannels]{};
        unsigned active = 0;
        for (unsigned ch = 0; ch < count; ++ch) {
            addr[ch] = ld32(ptrs + ch * 4);
            if (addr[ch] > UINT32_MAX - samples * 4) return;
            active += addr[ch] != 0;
        }
        if (!active) return;
        const float mix = params.width / float(active);
        for (unsigned i = 0; i < samples; ++i) {
            float inputs[kFxChannels]{}, sum = 0;
            for (unsigned ch = 0; ch < count; ++ch) {
                if (!addr[ch]) continue;
                inputs[ch] = float(int32_t(ld32(addr[ch] + i * 4)));
                sum += inputs[ch];
            }
            for (unsigned ch = 0; ch < count; ++ch) {
                if (!addr[ch]) continue;
                float input = inputs[ch] * (1.0f - params.width) + sum * mix;
                float wet = channels[ch].tick(input, params);
                st32(addr[ch] + i * 4, uint32_t(int32_t(std::clamp(wet, -8388608.f, 8388607.f))));
            }
        }
    }
};

std::mutex g_reverb_lock;
std::unordered_map<uint32_t, std::unique_ptr<Reverb>> g_reverbs;

bool configure_reverb(uint32_t address, uint32_t type, uint32_t rate, bool initial) {
    if (!address || address > UINT32_MAX - 0x2B || !type || type > 4 ||
        (rate != 32000 && rate != 48000)) return false;
    // Build the delay network off the audio lock. Destruction of replaced
    // history happens after releasing it too. The callback never allocates.
    auto next = std::make_unique<Reverb>(address, rate);
    std::lock_guard lk(g_reverb_lock);
    if (!initial && !g_reverbs.contains(address)) return false;
    if (initial) {
        st32(address + 0x24, type);
        st32(address + 0x28, rate);
    }
    g_reverbs[address].swap(next);
    return true;
}
}  // namespace

HLE(snd_user, AXFXMultiChReverbParametersPreset) {
    const uint32_t address = arg(c, 0), preset = arg(c, 1);
    if (!address || address > UINT32_MAX - 0x23 || !preset || preset > std::size(rooms)) {
        ret(c, 0);
        return;
    }
    const Room& room = rooms[preset - 1];
    st32(address, room.early_pattern);
    st32(address + 4, room.late_pattern);
    const float values[] = {room.early, room.late, room.predelay, room.decay,
                            room.diffusion, room.damping, room.width};
    for (unsigned i = 0; i < std::size(values); ++i) stf32(address + 8 + 4 * i, values[i]);
    ret(c, 1);
}
HLE(snd_user, AXFXMultiChReverbInit) {
    const uint32_t rate = arg(c, 2) == 1 ? 32000 : arg(c, 2) == 2 ? 48000 : 0;
    ret(c, configure_reverb(arg(c, 0), arg(c, 1), rate, true));
}
HLE(snd_user, AXFXMultiChReverbShutdown) {
    std::unique_ptr<Reverb> old;
    std::lock_guard lk(g_reverb_lock);
    auto it = g_reverbs.find(arg(c, 0));
    if (it != g_reverbs.end()) {
        old = std::move(it->second);
        g_reverbs.erase(it);
    }
}
HLE(snd_user, AXFXMultiChReverbSettingsUpdate) {
    const uint32_t address = arg(c, 0);
    if (!address || address > UINT32_MAX - 0x2B) { ret(c, 0); return; }
    ret(c, configure_reverb(address, ld32(address + 0x24), ld32(address + 0x28), false));
}
HLE(snd_user, AXFXMultiChReverbCallback) {
    const uint32_t ptrs = arg(c, 0), address = arg(c, 1), info = arg(c, 2);
    if (!ptrs || !info || !address || info > UINT32_MAX - 7) return;
    const uint32_t channels = ld32(info), samples = ld32(info + 4);
    if (!channels || channels > kFxChannels || !samples || samples > 144 ||
        ptrs > UINT32_MAX - channels * 4) return;
    std::lock_guard lk(g_reverb_lock);
    auto it = g_reverbs.find(address);
    if (it != g_reverbs.end()) it->second->process(ptrs, channels, samples);
}
