// SPDX-License-Identifier: MPL-2.0
// Guest ABI: Cemu Cafe/OS/libs/snd_core/{ax.h,ax_multivoice.cpp,ax_exports.cpp}.
// Only sndcore2 exports these verified interfaces. Groups share the AX voice
// pool, priority callbacks, per-thread edit protection and the actual mixer.
namespace {
namespace ax_multi {
constexpr uint32_t no_group = uint32_t(-20), bad_channels = uint32_t(-21);
constexpr uint32_t no_voice = uint32_t(-22), bad_format = uint32_t(-23);

MultiGroup* lookup(uint32_t address) {
    if (!g_running || !g_multi_base || address < g_multi_base) return nullptr;
    const unsigned offset = address - g_multi_base;
    if (offset >= kMaxVoices*kMultiSize || offset % kMultiSize) return nullptr;
    auto& group = g_multi.groups[offset / kMultiSize];
    return group.count ? &group : nullptr;
}

void release(unsigned slot) {
    auto& v = g_voices[slot];
    g_edits[slot] = {};
    v.acquired = false;
    v.state = 0;
    st32(v.vpb + kVpbState, 0);
}

uint32_t acquire(Cpu* c) {
    const auto priority = arg(c,0), callback = arg(c,1), user = arg(c,2);
    const auto header = arg(c,3), out = arg(c,4);
    if ((header & 1) || !cafe_sync::mapped(header,0x4c) || !valid_aux_output(out))
        return bad_channels;
    const unsigned count = ld16(header+0x4a);
    if (!count || count > kMultiChannels) return bad_channels;
    std::unique_lock lk(g_ax_mutex);
    if (!g_running || !g_vpb_base) return no_voice;
    if (!g_multi_base) {
        g_multi_base = mem::runtime_alloc(kMaxVoices*kMultiSize, 32);
        if (!g_multi_base) return no_group;
        clear_groups();
    }
    const auto end = g_multi_base + kMaxVoices*kMultiSize;
    if (out >= g_multi_base && out < end) return bad_channels;
    if (out >= g_vpb_base && out < g_vpb_base+kMaxVoices*kVpbSize) return bad_channels;

    // Check capacity before dropping any voice. AX drop callbacks may re-enter
    // and allocate other voices while acquire_locked releases the mixer lock.
    unsigned used = 0, replaceable = 0, occupied = 0;
    for (auto& group : g_multi.groups) occupied += group.count != 0;
    if (occupied == kMaxVoices) return no_group;
    for (unsigned i = 0; i < kMaxVoices; ++i) {
        auto& v = g_voices[i];
        if (!v.acquired) continue;
        ++used;
        if (!g_edits[i].owner && !g_edits[i].recycling && ld32(v.vpb+kVpbPriority)<priority)
            ++replaceable;
    }
    if (used > g_voice_limit || count > g_voice_limit-used+replaceable) return no_voice;
    const uint64_t generation = g_ax_generation;
    MultiGroup pending{};
    struct PendingChannels {
        MultiGroup& group;
        uint64_t generation;
        bool committed = false;
        ~PendingChannels() {
            if (!committed && generation == g_ax_generation)
                for (auto id : group.slots) if (id) release(id-1);
        }
    } reservation{pending, generation};
    for (unsigned ch = 0; ch < count; ++ch) {
        const auto vpb = acquire_locked(c, lk, true, priority, callback, user);
        if (!vpb) return no_voice;
        const unsigned slot = (vpb-g_vpb_base)/kVpbSize;
        g_edits[slot].recycling = true;
        pending.slots[ch] = uint8_t(slot+1);
    }
    // A reentrant allocation can consume an earlier free descriptor.
    for (unsigned i = 0; i < kMaxVoices; ++i) {
        if (g_multi.groups[i].count) continue;
        const auto address = g_multi_base + i*kMultiSize;
        pending.count = uint8_t(count);
        g_multi.groups[i] = pending;
        st32(address, 1);
        st32(address+4, count);
        for (unsigned ch = 0; ch < kMultiChannels; ++ch) {
            const unsigned id = pending.slots[ch];
            if (id) g_edits[id-1].recycling = false;
            st32(address+8+4*ch, id ? g_voices[id-1].vpb : 0);
        }
        reservation.committed = true;
        st32(out,address);
        return 0;
    }
    return no_group;
}

// Validate the whole group before changing its first channel. A priority
// drop leaves a hole, and the next owner of that voice is never edited.
bool writable(Cpu* c, const MultiGroup& group) {
    for (auto id : group.slots) if (id) {
        const auto& edit = g_edits[id-1];
        if (!g_voices[id-1].acquired || edit.recycling ||
            (edit.owner && edit.owner != c)) return false;
    }
    return true;
}
template<class F> bool apply(Cpu* c, F update, unsigned bytes = 0, unsigned stride = 0) {
    std::lock_guard lk(g_ax_mutex);
    auto* group = lookup(arg(c,0));
    if (!group || !writable(c,*group)) return false;
    const auto p = arg(c,1);
    if (bytes && ((p&1) || !cafe_sync::mapped(p, bytes+(group->count-1)*stride)))
        return false;
    const bool protect = ax_user(c) != nullptr;
    for (unsigned ch = 0; ch < group->count; ++ch) {
        const auto id = group->slots[ch];
        if (!id) continue;
        if (protect) g_edits[id-1].owner = c;
        update(g_voices[id-1], p+stride*ch, ch);
    }
    return true;
}
} // namespace ax_multi
} // namespace

HLE(sndcore2, AXAcquireMultiVoice) { ret(c, ax_multi::acquire(c)); }
HLE(sndcore2, AXFreeMultiVoice) {
    std::lock_guard lk(g_ax_mutex);
    auto* group = ax_multi::lookup(arg(c,0));
    if (!group || !ax_multi::writable(c,*group)) return;
    for (auto id : group->slots) if (id) ax_multi::release(id-1);
    *group = {};
    std::memset(mem::ptr(arg(c,0)), 0, kMultiSize);
}
HLE(sndcore2, AXGetMultiVoiceReformatBufferSize) {
    const auto fmt = arg(c,0), count = arg(c,1), out = arg(c,3);
    if (!count || count > kMultiChannels) { ret(c,ax_multi::bad_channels); return; }
    uint64_t size = arg(c,2);
    if (fmt == ADPCM) size = ((size+7) & ~uint64_t(7))*count;
    else if (fmt == PCM8) size *= 2;
    else if (fmt != PCM16) { ret(c,ax_multi::bad_format); return; }
    if (size > UINT32_MAX || !valid_aux_output(out)) { ret(c,-3); return; }
    st32(out,uint32_t(size));
    ret(c,0);
}
HLE(sndcore2, AXSetMultiVoiceType) {
    ax_multi::apply(c, [](Voice& v, uint32_t type, unsigned){ v.type = uint16_t(type); });
}
HLE(sndcore2, AXSetMultiVoiceAdpcm) {
    // Each channel has one 0x60-byte DSP header. Predictor and histories
    // follow 16 big-endian coefficients and the reserved gain word.
    ax_multi::apply(c, [](Voice& v, uint32_t p, unsigned){
        for (int i = 0; i < 16; ++i) v.coef[i] = int16_t(ld16(p+0x1c+2*i));
        v.scale = ld16(p+0x3e);
        v.yn1 = int16_t(ld16(p+0x40));
        v.yn2 = int16_t(ld16(p+0x42));
    }, 0x60, 0x60);
}
HLE(sndcore2, AXSetMultiVoiceAdpcmLoop) {
    ax_multi::apply(c, [](Voice& v, uint32_t p, unsigned){
        v.loop_scale = ld16(p);
        v.loop_yn1 = int16_t(ld16(p+2));
        v.loop_yn2 = int16_t(ld16(p+4));
    }, 6, 6);
}
HLE(sndcore2, AXSetMultiVoiceOffsets) {
    if (arg(c,1)&3) return;
    ax_multi::apply(c, [c](Voice& v, uint32_t p, unsigned){
        v.format = ld16(p);
        v.loop = ld16(p+2);
        v.samples = ld32(p+16);
        const auto base = base_units(v.format,v.samples);
        v.loop_abs = base + ld32(p+4);
        v.end_abs = base + ld32(p+8);
        v.cur_abs = base + ld32(p+12);
        trace_voice_start(c,v.vpb,v.samples);
        write_offsets(v);
    }, 20, 20);
}
HLE(sndcore2, AXSetMultiVoiceVe) {
    ax_multi::apply(c, [](Voice& v, uint32_t p, unsigned){
        auto& control = g_edits[&v-g_voices].mix;
        control.pending = 0;
        control.started = 1;
        v.ve_vol = ld16(p);
        v.ve_delta = int16_t(ld16(p+2));
    }, 4);
}
HLE(sndcore2, AXSetMultiVoiceSrcType) {
    ax_multi::apply(c, [](Voice& v, uint32_t type, unsigned){
        v.filter = !type ? FILTER_NONE : type==1 ? FILTER_LINEAR : FILTER_TAP;
    });
}
HLE(sndcore2, AXSetMultiVoiceSrcRatio) {
    const auto ratio = c->f[1].ps0;
    if (!std::isfinite(ratio)) return;
    const auto fixed = uint32_t(std::clamp(double(ratio),0.,8.)*65536.);
    ax_multi::apply(c, [fixed](Voice& v, uint32_t, unsigned){ v.ratio = fixed; });
}
HLE(sndcore2, AXSetMultiVoiceSrc) {
    ax_multi::apply(c, [](Voice& v, uint32_t p, unsigned){
        v.ratio = (uint32_t(ld16(p))<<16) | ld16(p+2);
        v.frac = ld16(p+4);
        v.prev = int16_t(ld16(p+6));
        v.cur = int16_t(ld16(p+8));
    }, 14);
}
HLE(sndcore2, AXSetMultiVoiceLoop) {
    ax_multi::apply(c, [](Voice& v, uint32_t loop, unsigned){
        v.loop = uint16_t(loop);
        write_offsets(v);
    });
}
HLE(sndcore2, AXSetMultiVoiceState) {
    ax_multi::apply(c, [c](Voice& v, uint32_t state, unsigned){
        if (v.state != 1 && uint16_t(state) == 1) {
            if (!v.type) ++g_sfx_started;
            trace_voice_start(c,v.vpb,v.samples);
        }
        v.state = uint16_t(state);
        st32(v.vpb+kVpbState,v.state);
    });
}
HLE(sndcore2, AXIsMultiVoiceRunning) {
    std::lock_guard lk(g_ax_mutex);
    const auto* group = ax_multi::lookup(arg(c,0));
    const auto first = group ? group->slots[0] : 0;
    ret(c,first && g_voices[first-1].acquired && g_voices[first-1].state==1);
}
HLE(sndcore2, AXSetMultiVoiceDeviceMix) {
    const auto device = arg(c,1), index = arg(c,2), bus = arg(c,3);
    if (device > 2) { ret(c,-1); return; }
    if (index >= (device==2 ? AxRemote::channels : 1u)) { ret(c,-2); return; }
    // As in the reference, an out-of-range bus leaves all routes unchanged.
    if (bus >= kBuses) { ret(c,0); return; }
    const ChMix gain{uint16_t(arg(c,4)), int16_t(arg(c,5))};
    const bool ok = ax_multi::apply(c, [&](Voice& v, uint32_t, unsigned ch){
        // AX multivoice order L, R, C, LFE, SL, SR differs from AX device order.
        constexpr unsigned route[kMultiChannels] = {0,1,5,4,2,3};
        const unsigned dest = route[ch], slot = unsigned(&v-g_voices);
        if (device==2) {
            g_remote.route[slot].mix[index] = !dest && !bus ? gain : ChMix{};
            return;
        }
        g_edits[slot].mix.device[device].pending = 0;
        auto* channels = device ? g_drc.mix[slot] : v.tv;
        for (unsigned i = 0; i < unsigned(device ? kDrcChannels : kTvChannels); ++i) {
            std::fill_n(channels[i],kBuses,ChMix{});
            if (i==dest) channels[i][bus] = gain;
        }
    });
    ret(c,ok ? 0 : -3);
}
