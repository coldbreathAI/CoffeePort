// SPDX-License-Identifier: MPL-2.0
// Legacy AXFX callbacks process 3 ms of planar signed 32-bit AX samples at
// the active renderer rate. The regular variants use L/R/S, Dpl2 uses L/R/SL/SR. Only the
// parameter tail belongs to the public control interface. Keep the delay
// lines and filter state on the host without writing host pointers to Cafe.
#include "coreinit_generic_range.inc"

namespace ax { unsigned frame_samples(); }

namespace {
namespace ax_legacy {
enum class Kind { Chorus, Delay, ReverbStd, ReverbHi };

float sample(float x) { return std::clamp(x, -8388608.f, 8388607.f); }

// Offsets of the first public parameter in the 3- and 4-channel ABI.
constexpr unsigned controls(Kind kind, bool dpl2) {
    switch (kind) {
        case Kind::Chorus:    return dpl2 ? 180 : 160;
        case Kind::Delay:     return dpl2 ? 84 : 64;
        case Kind::ReverbStd: return dpl2 ? 260 : 232;
        case Kind::ReverbHi:  return dpl2 ? 376 : 328;
    }
    return 0;
}

struct Effect {
    uint32_t address;
    Kind kind;
    unsigned channels, sample_count;
    bool expanded = false;
    Delay line[4];
    float volume[4]{};
    float delay_fraction = 0, delay_damping = 0;
    float center = 0, sweep = 0, phase = 0, step = 0;
    FxChannel reflections[4];
    Room room{};

    bool prepare(uint32_t p, Kind effect, bool dpl2) {
        sample_count = ax::frame_samples();
        const unsigned sample_rate = sample_count * 1000 / 3;
        address = p;
        kind = effect;
        channels = dpl2 ? 4 : 3;
        const unsigned offset = controls(kind, dpl2);
        unsigned count = kind == Kind::Chorus ? 3 : kind == Kind::Delay ? 3 * channels :
                         kind == Kind::ReverbStd ? 5 : 6;
        if (!buffer(p, offset + count * 4)) return false;
        const uint32_t data = p + offset;
        if (kind == Kind::Delay) {
            // Three planar arrays of milliseconds, feedback % and output %.
            for (unsigned ch = 0; ch < channels; ++ch) {
                unsigned ms = ld32(data + 4 * ch);
                unsigned feedback = ld32(data + 4 * (channels + ch));
                unsigned level = ld32(data + 4 * (channels * 2 + ch));
                if (!ms || ms > 5000 || feedback > 100 || level > 100) return false;
                line[ch].data.resize(ms * (sample_rate / 1000));
                line[ch].feedback = feedback * .01f;
                volume[ch] = level * .01f;
            }
        } else if (kind == Kind::Chorus) {
            const unsigned delay = ld32(data), variation = ld32(data + 4), period = ld32(data + 8);
            if (!delay || delay > 100 || variation > 100 || !period || period > 60000) return false;
            center = delay * float(sample_rate / 1000);
            sweep = std::min(center - 1.f, variation * float(sample_rate) / 10000.f);
            step = 1000.f / (period * sample_rate);
            for (unsigned ch = 0; ch < channels; ++ch)
                line[ch].data.resize(unsigned(std::ceil(center + sweep)) + 2);
        } else {
            // AXFXReverb controls: coloration, mix, time, damping,
            // optional crossfeed, pre-delay. Use the same Schroeder network
            // as AXFXMultiChReverb with a distinct room per effect.
            const bool high = kind == Kind::ReverbHi;
            float values[6]{};
            for (unsigned i = 0; i < count; ++i) {
                values[i] = float(ldf32(data + 4 * i));
                if (!std::isfinite(values[i])) return false;
            }
            const float color = std::clamp(values[0], 0.f, 1.f);
            const float mix = std::clamp(values[1], 0.f, 1.f);
            room = {high ? 2u : 0u, high ? 2u : 1u,
                    mix * .35f, mix * .65f, std::clamp(values[count-1], 0.f, .2f),
                    std::clamp(values[2], .05f, 12.f), color * .88f,
                    std::clamp(values[3], 0.f, .97f),
                    high ? std::clamp(values[4], 0.f, 1.f) : 0.f};
            for (unsigned ch = 0; ch < channels; ++ch)
                reflections[ch].setup(room, sample_rate, ch);
        }
        return true;
    }

    float chorus(unsigned ch, float input) {
        auto& ring = line[ch];
        float f = phase + float(ch) / channels;
        if (f >= 1.f) f -= 1.f;
        const float distance = center + sweep * (4.f * std::abs(f - .5f) - 1.f);
        const unsigned whole = unsigned(distance);
        const unsigned size = unsigned(ring.data.size());
        const unsigned near_index = (ring.head + size - whole) % size;
        const unsigned far_index = near_index ? near_index - 1 : size - 1;
        const float near = ring.data[near_index];
        const float wet = near + (distance - whole) * (ring.data[far_index] - near);
        ring.push(sample(input + wet * ring.feedback));
        return expanded ? wet * volume[ch] : (input + wet) * .5f;
    }

    void process(uint32_t ptrs) {
        if (!buffer(ptrs, channels * 4)) return;
        uint32_t bases[4]{};
        unsigned active = 0;
        for (unsigned ch = 0; ch < channels; ++ch) {
            const uint32_t p = ld32(ptrs + ch * 4);
            if (!p) continue;
            if (!buffer(p, sample_count * 4)) return;
            bases[ch] = p;
            ++active;
        }
        if (!active) return;
        for (unsigned i = 0; i < sample_count; ++i) {
            float inputs[4]{}, sum = 0;
            for (unsigned ch = 0; ch < channels; ++ch) {
                if (!bases[ch]) continue;
                inputs[ch] = sample(float(int32_t(ld32(bases[ch] + i*4))));
                sum += inputs[ch];
            }
            for (unsigned ch = 0; ch < channels; ++ch) {
                if (!bases[ch]) continue;
                const float input = inputs[ch];
                float output;
                if (kind == Kind::Delay) {
                    auto& ring = line[ch];
                    float prior = ring.read();
                    if (delay_fraction > 0) {
                        const unsigned near = ring.head + 1 == ring.data.size() ? 0 : ring.head + 1;
                        prior += delay_fraction * (ring.data[near] - prior);
                    }
                    ring.filtered = prior + delay_damping * (ring.filtered - prior);
                    ring.push(sample(input + ring.filtered * ring.feedback));
                    output = prior * volume[ch];
                } else if (kind == Kind::Chorus) {
                    output = chorus(ch, input);
                } else {
                    const float cross = input + (sum / active - input) * room.width;
                    output = reflections[ch].tick(cross, room);
                }
                st32(bases[ch] + i*4, uint32_t(int32_t(sample(output))));
            }
            if (kind == Kind::Chorus) {
                phase += step;
                if (phase >= 1.f) phase -= 1.f;
            }
        }
    }
};

// A game can retain a prepared effect while another plays. Bound host
// memory across all such instances. Never allocate in the audio callback.
std::mutex bus_lock;
std::unordered_map<uint32_t, std::unique_ptr<Effect>> effects;

bool init(uint32_t p, Kind kind, bool dpl2, bool update = false) {
    auto next = std::make_unique<Effect>();
    if (!next->prepare(p, kind, dpl2)) return false;
    std::lock_guard lock(bus_lock);
    if (update) {
        const auto it = effects.find(p);
        if (it == effects.end() || it->second->expanded || it->second->kind != kind ||
            it->second->channels != next->channels) return false;
    }
    if (effects.size() >= 24 && !effects.contains(p)) return false;
    effects[p].swap(next);
    return true;
}
bool shutdown(uint32_t p, Kind kind, bool dpl2) {
    std::unique_ptr<Effect> old;
    std::lock_guard lock(bus_lock);
    auto it = effects.find(p);
    if (it == effects.end() || it->second->expanded || it->second->kind != kind ||
        it->second->channels != (dpl2 ? 4u : 3u)) return false;
    old = std::move(it->second);
    effects.erase(it);
    return true;
}
void callback(Cpu* c, Kind kind, bool dpl2) {
    // A restart with a smaller frame invalidates effects prepared for the old
    // rate. Wait for the next settings update instead of overrunning a plane.
    const unsigned samples = ax::frame_samples();
    std::lock_guard lock(bus_lock);
    auto it = effects.find(arg(c, 1));
    if (it != effects.end() && !it->second->expanded && it->second->kind == kind &&
        it->second->sample_count == samples && it->second->channels == (dpl2 ? 4u : 3u))
        it->second->process(arg(c, 0));
}
} // namespace ax_legacy
} // namespace

#define LEGACY_AXFX(Name, Suffix, Dpl2) \
    HLE(snd_user, AXFX##Name##Init##Suffix) { \
        ret(c, ax_legacy::init(arg(c, 0), ax_legacy::Kind::Name, Dpl2)); \
    } \
    HLE(snd_user, AXFX##Name##Settings##Suffix) { \
        ret(c, ax_legacy::init(arg(c, 0), ax_legacy::Kind::Name, Dpl2, true)); \
    } \
    HLE(snd_user, AXFX##Name##Shutdown##Suffix) { \
        ret(c, ax_legacy::shutdown(arg(c, 0), ax_legacy::Kind::Name, Dpl2)); \
    } \
    HLE(snd_user, AXFX##Name##Callback##Suffix) { \
        ax_legacy::callback(c, ax_legacy::Kind::Name, Dpl2); \
    }
LEGACY_AXFX(Chorus, , false)
LEGACY_AXFX(Chorus, Dpl2, true)
LEGACY_AXFX(Delay, , false)
LEGACY_AXFX(Delay, Dpl2, true)
LEGACY_AXFX(ReverbStd, , false)
LEGACY_AXFX(ReverbStd, Dpl2, true)
LEGACY_AXFX(ReverbHi, , false)
LEGACY_AXFX(ReverbHi, Dpl2, true)
#undef LEGACY_AXFX
