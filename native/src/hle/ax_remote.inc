// SPDX-License-Identifier: MPL-2.0
// Guest-facing PCM queue only. This does not claim WPAD speaker hardware.
// devkitPro/wut sndcore2/rmt.h distinguishes peeking from consumption.
HLE(snd_core, AXSetVoiceRmtOn) {
    std::lock_guard lk(g_ax_mutex);
    if (auto* v = writable_voice(c))
        g_remote.route[v - g_voices].on = uint16_t(arg(c,1)) != 0;
}
HLE(snd_core, AXRmtGetSamplesLeft) {
    std::lock_guard lk(g_ax_mutex);
    ret(c, g_remote.available);
}
HLE(snd_core, AXRmtAdvancePtr) {
    std::lock_guard lk(g_ax_mutex);
    const auto count = std::min(g_remote.available, arg(c,0));
    g_remote.head = (g_remote.head + count) % AxRemote::capacity;
    g_remote.available -= count;
    ret(c, count);
}
HLE(snd_core, AXRmtGetSamples) {
    const auto index = arg(c,0), dst = arg(c,1), requested = arg(c,2);
    std::lock_guard lk(g_ax_mutex);
    const auto count = std::min(g_remote.available, requested);
    if (index >= AxRemote::channels || (dst & 1) || !count ||
        dst < mem::kMem2Start || (dst >= mem::kRuntimeEnd && dst < mem::kFgBucket) ||
        !cafe_sync::mapped(dst, count*2)) { ret(c, 0); return; }
    for (unsigned i=0; i<count; ++i) {
        const auto pos = (g_remote.head+i) % AxRemote::capacity;
        st16(dst + 2*i, uint16_t(g_remote.pcm[index][pos]));
    }
    ret(c, count);
}
