// SPDX-License-Identifier: MPL-2.0
// Signatures, state bits, channel layout and parameter offsets from Decaf's
// snduser2_axfx{,_delayexp,_reverbstdexp,_reverbhiexp,_multichreverb}.h.
// The optional control tails follow the public Wii IPL reconstruction
// (koopthekoopa/wii-ipl, revision 43469364, include/revolution/axfx).
// Their offsets agree with Cafe's known size, maximum delay and state fields
// and the Dpl2 wrapper boundaries. Never follow unverified bus pointers.
// The host renders its own modulation, filtered feedback and reflection network.

namespace {
namespace ax_expanded {
using ax_legacy::Kind;
using ax_legacy::Effect;
enum class Change { Init, Reset, Update };

// Keep the newest samples in chronological order when a delay changes
// length. Extending a line inserts silence before, not after, its history.
void carry(Delay& next, Delay& old) {
    next.filtered = old.filtered;
    const auto src = old.data.size(), dst = next.data.size();
    if (src == dst) {
        next.data.swap(old.data);
        next.head = old.head;
        return;
    }
    const auto count = std::min(src, dst);
    if (!count) return;
    const auto start = (old.head + src - count) % src;
    const auto first = std::min(src - start, count);
    auto tail = next.data.end() - count;
    std::copy_n(old.data.begin() + start, first, tail);
    std::copy_n(old.data.begin(), count - first, tail + first);
}
void carry(FxChannel& next, FxChannel& old) {
    carry(next.predelay, old.predelay);
    for (unsigned i = 0; i < std::size(next.comb); ++i) carry(next.comb[i], old.comb[i]);
    for (unsigned i = 0; i < std::size(next.diffuse); ++i) carry(next.diffuse[i], old.diffuse[i]);
}

bool unit(float x) { return x >= 0.f && x <= 1.f; }

bool setup_chorus(Effect& next, uint32_t p, unsigned rate, bool quad) {
    const auto base = p + (quad ? 0x94 : 0x80);
    const float ms = ldf32(base), depth = ldf32(base + 4), hz = ldf32(base + 8);
    const float feedback = ldf32(base + 12), gain = ldf32(base + 24);
    if (!(ms >= .1f && ms <= 50.f && hz >= .1f && hz <= 2.f) || !unit(depth) ||
        !unit(feedback) || feedback == 1.f || !unit(gain)) return false;
    next.center = ms * (rate / 1000.f);
    next.sweep = (next.center - 1.f) * depth;
    next.step = hz / rate;
    for (unsigned ch = 0; ch < next.channels; ++ch) {
        next.line[ch].data.resize(rate / 10);
        next.line[ch].feedback = feedback;
        next.volume[ch] = gain;
    }
    return true;
}

bool setup_delay(Effect& next, uint32_t p, unsigned rate, bool quad) {
    const auto base = p + (quad ? 0x40 : 0x38);
    const float capacity = ldf32(base);
    if (!(capacity > 0 && capacity <= 5000)) return false;
    float ms = capacity, feedback = 0, gain = 1;
    // The short Cafe prefix ends after capacity. A zero active length
    // selects that layout and retains its original single-tap behavior.
    if (ax_legacy::buffer(base, 0x20) && ld32(base + 4)) {
        ms = ldf32(base + 4);
        feedback = ldf32(base + 8);
        next.delay_damping = ldf32(base + 12);
        gain = ldf32(base + 24);
        if (!(ms > 0 && ms <= capacity) || !unit(feedback) ||
            !unit(next.delay_damping) || !unit(gain)) return false;
    }
    const float samples = ms * (rate / 1000.f);
    if (!(samples >= 1)) return false;
    const auto count = unsigned(std::ceil(samples));
    next.delay_fraction = count - samples;
    for (unsigned ch = 0; ch < next.channels; ++ch) {
        next.line[ch].data.resize(count);
        next.line[ch].feedback = feedback;
        next.volume[ch] = gain;
    }
    return true;
}

bool setup_room(Effect& next, uint32_t p, unsigned rate, bool quad) {
    const bool high = next.kind == Kind::ReverbHi;
    const auto base = p + (high ? (quad ? 0x144 : 0x114) : (quad ? 0xd4 : 0xb8));
    const auto levels = base + (high ? 28 : 24);
    const float capacity = ldf32(base);
    if (!(capacity >= 0 && capacity <= .2f)) return false;
    Room& room = next.room;
    // Controls with only a maximum pre-delay use the original room response.
    // Preserve an explicitly muted wet signal if other controls are present.
    if (!(ld32(base-4) | ld32(base+4) | ld32(base+8) | ld32(base+12) | ld32(base+16) |
          ld32(base+20) | (high ? ld32(base+24) : 0u) | ld32(levels) | ld32(levels+4) |
          ld32(levels+16))) {
        room = rooms[high ? 3 : 1];
        room.predelay = capacity;
    } else {
        const float delay = ldf32(base + 4), decay = ldf32(base + 12);
        const float diffusion = ldf32(base + 16), damping = ldf32(base + 20);
        const float width = high ? ldf32(base + 24) : 0.f;
        const float early = ldf32(levels), late = ldf32(levels + 4), gain = ldf32(levels + 16);
        const uint32_t first = ld32(base - 4), last = ld32(base + 8);
        if (first >= 8 || last >= 6 || !(delay >= 0 && delay <= capacity) ||
            !(decay >= 0 && std::isfinite(decay)) || !unit(diffusion) || !unit(damping) ||
            !unit(width) || !unit(early) || !unit(late) || !unit(gain)) return false;
        room = {first, last, early * gain, late * gain, delay, std::clamp(decay, .05f, 12.f),
                .88f * diffusion, .97f * damping, width};
    }
    for (unsigned ch = 0; ch < next.channels; ++ch)
        next.reflections[ch].setup(room, rate, ch);
    return true;
}

bool setup(Effect& next, uint32_t address, Kind kind, bool quad) {
    // The public wrappers embed the expanded block at byte zero. Their
    // first standard control provides the upper bound for reading each
    // expanded chorus and reverb block. Delay has its own smaller prefix.
    const auto extent = kind == Kind::Delay ? (quad ? 0x60u : 0x3cu)
                                            : ax_legacy::controls(kind, quad);
    if (!ax_legacy::buffer(address, extent)) return false;
    next.address = address;
    next.kind = kind;
    next.channels = quad ? 4 : 3;
    next.expanded = true;
    next.sample_count = ax::frame_samples();
    const auto rate = next.sample_count * 1000 / 3;
    if (rate != 32000 && rate != 48000) return false;
    if (kind == Kind::Chorus) return setup_chorus(next, address, rate, quad);
    if (kind == Kind::Delay) return setup_delay(next, address, rate, quad);
    return setup_room(next, address, rate, quad);
}

void delay_state(uint32_t p, uint32_t active) {
    if (ax_legacy::buffer(p, 0x38))
        st32(p + 0x34, (ld32(p + 0x34) & ~3u) | active);
}
bool configure(uint32_t p, Kind kind, Change change, bool quad) {
    auto next = std::make_unique<Effect>();
    if (!setup(*next, p, kind, quad)) return false;
    std::lock_guard lock(ax_legacy::bus_lock);
    auto& effects = ax_legacy::effects;
    const auto it = effects.find(p);
    if (change != Change::Init) {
        if (it == effects.end() || !it->second->expanded || it->second->kind != kind ||
            it->second->channels != next->channels) return false;
        auto& old = *it->second;
        if (change == Change::Update && old.sample_count == next->sample_count) {
            next->phase = old.phase;
            for (unsigned ch = 0; ch < next->channels; ++ch) {
                if (kind == Kind::Delay || kind == Kind::Chorus) carry(next->line[ch], old.line[ch]);
                else carry(next->reflections[ch], old.reflections[ch]);
            }
        }
    }
    if (it == effects.end() && effects.size() >= 24) return false;
    if (!quad && kind == Kind::Delay) delay_state(p, 2);
    effects[p].swap(next);
    return true;
}
void shutdown(uint32_t p, Kind kind, bool quad) {
    std::unique_ptr<Effect> old;
    std::lock_guard lock(ax_legacy::bus_lock);
    auto& effects = ax_legacy::effects;
    auto it = effects.find(p);
    if (it == effects.end() || !it->second->expanded || it->second->kind != kind ||
        it->second->channels != (quad ? 4u : 3u)) return;
    if (!quad && kind == Kind::Delay) delay_state(p, 1);
    old = std::move(it->second);
    effects.erase(it);
}
void callback(Cpu* c, Kind kind, bool quad) {
    const auto samples = ax::frame_samples();
    std::lock_guard lock(ax_legacy::bus_lock);
    auto& effects = ax_legacy::effects;
    const auto it = effects.find(arg(c, 1));
    if (it != effects.end() && it->second->expanded && it->second->kind == kind &&
        it->second->channels == (quad ? 4u : 3u) && it->second->sample_count == samples)
        it->second->process(arg(c, 0));
}

bool continue_reverb(uint32_t address) {
    if (!Reverb::valid_controls(address)) return false;
    const auto type = ld32(address + 0x24), rate = ld32(address + 0x28);
    if (!type || type > 4 || (rate != 32000 && rate != 48000)) return false;
    auto next = std::make_unique<Reverb>(address, type, rate);
    std::lock_guard lock(g_reverb_lock);
    auto it = g_reverbs.find(address);
    if (it == g_reverbs.end() || it->second->rate != rate || it->second->type != type) return false;
    for (unsigned ch = 0; ch < kFxChannels; ++ch)
        carry(next->channels[ch], it->second->channels[ch]);
    it->second.swap(next);
    return true;
}
} // namespace ax_expanded
} // namespace

HLE(snduser2, AXFXMultiChReverbSettingsUpdateNoReset) {
    ret(c, ax_expanded::continue_reverb(arg(c, 0)));
}
// Both import libraries share the same control and history maps.
// Only Dpl2 accepts a fourth plane. Configuration, callbacks and shutdown
// must use the same channel count for a given running instance.
#define EXPANDED_AXFX(Module, Name, Suffix, Quad) \
    HLE(Module, AXFX##Name##ExpInit##Suffix) { \
        ret(c, ax_expanded::configure(arg(c, 0), ax_legacy::Kind::Name, ax_expanded::Change::Init, Quad)); \
    } \
    HLE(Module, AXFX##Name##ExpSettings##Suffix) { \
        ret(c, ax_expanded::configure(arg(c, 0), ax_legacy::Kind::Name, ax_expanded::Change::Reset, Quad)); \
    } \
    HLE(Module, AXFX##Name##ExpSettingsUpdate##Suffix) { \
        ret(c, ax_expanded::configure(arg(c, 0), ax_legacy::Kind::Name, ax_expanded::Change::Update, Quad)); \
    } \
    HLE(Module, AXFX##Name##ExpShutdown##Suffix) { ax_expanded::shutdown(arg(c, 0), ax_legacy::Kind::Name, Quad); } \
    HLE(Module, AXFX##Name##ExpCallback##Suffix) { ax_expanded::callback(c, ax_legacy::Kind::Name, Quad); }

EXPANDED_AXFX(snd_user, Chorus, , false)
EXPANDED_AXFX(snd_user, Delay, , false)
EXPANDED_AXFX(snd_user, ReverbHi, , false)
EXPANDED_AXFX(snd_user, ReverbStd, , false)
EXPANDED_AXFX(snduser2, Chorus, , false)
EXPANDED_AXFX(snduser2, Delay, , false)
EXPANDED_AXFX(snduser2, ReverbHi, , false)
EXPANDED_AXFX(snduser2, ReverbStd, , false)
EXPANDED_AXFX(snduser2, Chorus, Dpl2, true)
EXPANDED_AXFX(snduser2, Delay, Dpl2, true)
EXPANDED_AXFX(snduser2, ReverbHi, Dpl2, true)
EXPANDED_AXFX(snduser2, ReverbStd, Dpl2, true)
#undef EXPANDED_AXFX
