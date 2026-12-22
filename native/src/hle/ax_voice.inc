// SPDX-License-Identifier: MPL-2.0
// AXVoice uses two different callback signatures at +0x20 and +0x48.
namespace {
uint32_t acquire_locked(Cpu* c, std::unique_lock<std::mutex>& lk, bool extended,
                        uint32_t priority, uint32_t callback, uint32_t user) {
    if (!g_running || !g_vpb_base) return 0;
    Voice *available = nullptr, *victim = nullptr;
    uint32_t lowest = priority, used = 0;
    for (auto& v : g_voices) {
        const auto& edit = g_edits[&v - g_voices];
        if (!v.acquired) {
            if (!available) available = &v;
            continue;
        }
        ++used;
        if (edit.owner || edit.recycling) continue;
        const uint32_t p = ld32(v.vpb + kVpbPriority);
        if (p < lowest) { victim = &v; lowest = p; }
    }
    // Reducing the limit never tears down an active stream.
    if (used > g_voice_limit) return 0;
    Voice* slot = used < g_voice_limit ? available : victim;
    if (!slot) return 0;
    const int index = int(slot - g_voices);
    const uint32_t vpb = slot->vpb;
    if (slot->acquired) {
        detach_channel(unsigned(index));
        ++g_device_controls.dropped;
        g_edits[index].recycling = true;
        slot->state = 0;
        st32(vpb + kVpbState, 0);
        st32(vpb + 0x4C, 0);
        const uint32_t cb = ld32(vpb + kVpbCallback), ex = ld32(vpb + kVpbCallbackEx);
        const uint32_t context = ld32(vpb + kVpbUser);
        // A drop callback can call AX again. Reserve the slot across that call.
        const uint64_t generation = g_ax_generation;
        // The guest can terminate its thread during a drop. Reacquire the
        // lock before its caller rolls back any other reserved channels.
        struct DropScope {
            std::unique_lock<std::mutex>& lock;
            Voice* slot;
            int index;
            uint32_t vpb;
            uint64_t generation;
            bool complete = false;
            ~DropScope() {
                lock.lock();
                if (complete || generation != g_ax_generation || slot->vpb != vpb) return;
                g_edits[index] = {};
                slot->acquired = false;
            }
        };
        {
            DropScope drop{lk, slot, index, vpb, generation};
            lk.unlock();
            if (cb) guest_call(c, cb, {vpb});
            if (ex) guest_call(c, ex, {vpb, context, 0});
            drop.complete = true;
        }
        if (!g_running || generation != g_ax_generation || slot->vpb != vpb) return 0;
    }
    *slot = Voice{};
    slot->vpb = vpb;
    slot->acquired = true;
    g_edits[index] = {};
    g_renderer.delay[index]=0;
    g_remote.route[index]={};
    g_renderer.voice_mixer[index]=g_renderer.mixer;
    for (auto& channel : g_drc.mix[index])
        std::fill_n(channel, kBuses, ChMix{});
    memset(mem::ptr(vpb), 0, kVpbSize);
    st32(vpb + kVpbIndex, uint32_t(index));
    st32(vpb + kVpbPriority, priority);
    st32(vpb + (extended ? kVpbCallbackEx : kVpbCallback), callback);
    st32(vpb + kVpbUser, user);
    return vpb;
}

uint32_t acquire_voice(Cpu* c, bool extended) {
    ax_stat(0);
    sound_trace_env();
    std::unique_lock lk(g_ax_mutex);
    return acquire_locked(c, lk, extended, arg(c, 0), arg(c, 1), arg(c, 2));
}

int32_t edit_voice(Cpu* c, bool begin) {
    std::lock_guard lk(g_ax_mutex);
    auto* v = voice(arg(c, 0));
    if (!v) return -1;
    auto& edit = g_edits[v - g_voices];
    if (edit.owner && edit.owner != c) return -1;
    if (begin) {
        if (edit.depth == INT32_MAX) return -1;
        edit.owner = c;
        return ++edit.depth;
    }
    if (!edit.depth) return -1;
    if (!--edit.depth && !ax_user(c)) edit.owner = nullptr;
    return edit.depth;
}

enum class OffsetField { Current, End, Loop };
void set_relative_offset(Cpu* c, OffsetField field, bool rebase = false) {
    std::lock_guard lk(g_ax_mutex);
    if (Voice* v = writable_voice(c)) {
        // Format units are ADPCM nibbles, PCM16 halfwords or PCM8 bytes.
        if (rebase) v->samples = arg(c, 2);
        const uint32_t absolute = base_units(v->format, v->samples) + arg(c, 1);
        if (field == OffsetField::Current) {
            v->cur_abs = absolute;
            // Samples interpolated before a seek belong to the old position.
            v->frac = 0;
            v->prev = v->cur = 0;
        } else if (field == OffsetField::Loop) {
            v->loop_abs = absolute;
        } else {
            v->end_abs = absolute;
        }
        write_offsets(*v);
    }
}
}  // namespace

HLE(snd_core, AXAcquireVoice) { ret(c, acquire_voice(c, false)); }
HLE(snd_core, AXAcquireVoiceEx) { ret(c, acquire_voice(c, true)); }
HLE(snd_core, AXIsInit) { ret(c, g_running.load()); }
HLE(snd_core, AXIsVoiceRunning) {
    std::lock_guard lk(g_ax_mutex);
    auto* v = voice(arg(c, 0));
    ret(c, v && v->state == 1);
}
HLE(snd_core, AXRegisterExceedCallback) { ret(c, g_exceed_cb.exchange(arg(c, 0))); }
HLE(snd_core, AXSetMaxVoices) {
    std::lock_guard lk(g_ax_mutex);
    const uint32_t count = arg(c, 0);
    if (!count || count > kMaxVoices) { ret(c, -1); return; }
    g_voice_limit = count;
    ret(c, 0);
}
HLE(snd_core, AXVoiceBegin) { ret(c, edit_voice(c, true)); }
HLE(snd_core, AXVoiceEnd) { ret(c, edit_voice(c, false)); }
HLE(snd_core, AXVoiceIsProtected) {
    std::lock_guard lk(g_ax_mutex);
    const auto* v = voice(arg(c, 0));
    const auto* owner = v ? g_edits[v - g_voices].owner : nullptr;
    ret(c, g_in_ax_callback ? owner != nullptr : owner == c);
}
HLE(snd_core, AXSetVoiceCurrentOffset) { set_relative_offset(c, OffsetField::Current); }
HLE(snd_core, AXSetVoiceCurrentOffsetEx) { set_relative_offset(c, OffsetField::Current, true); }
HLE(snd_core, AXSetVoiceEndOffset) { set_relative_offset(c, OffsetField::End); }
HLE(snd_core, AXSetVoiceLoopOffset) { set_relative_offset(c, OffsetField::Loop); }
HLE(snd_core, AXSetVoiceVeDelta) {
    std::lock_guard lk(g_ax_mutex);
    if (auto* v = writable_voice(c)) {
        auto& control = g_edits[v - g_voices].mix;
        control.pending = 0;
        control.started = 1;
        v->ve_delta = int16_t(arg(c, 1));
    }
}
HLE(snd_core, AXGetInputSamplesPerFrame) { std::lock_guard lk(g_ax_mutex); ret(c,input_samples()); }
HLE(snd_core, AXGetInputSamplesPerSec) { std::lock_guard lk(g_ax_mutex); ret(c,input_samples()*1000/3); }
HLE(snd_core, AXGetMaxVoices) {
    std::lock_guard lk(g_ax_mutex);
    ret(c, g_voice_limit);
}
HLE(snd_core, AXGetNumVoices) {
    std::lock_guard lk(g_ax_mutex);
    uint32_t used = 0;
    for (const auto& v : g_voices) used += v.acquired;
    ret(c, used);
}
HLE(snd_core, AXGetDroppedVoiceCount) {
    std::lock_guard lk(g_ax_mutex);
    ret(c, g_device_controls.dropped);
}
