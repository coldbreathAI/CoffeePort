// SPDX-License-Identifier: MPL-2.0
// Legacy snd_core bus-major gain records and final-mix matrix registration.
// The existing AXSetVoiceDeviceMix path takes channel-major records instead.
namespace {
void legacy_mix(Cpu* c, bool pad) {
    ax_stat(10);
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    Voice* v = writable_voice(c);
    if (!v) { ret(c, uint32_t(-4)); return; }
    const uint32_t p = arg(c, 1);
    const auto mode = tv_mode();
    const bool stereo = mode == 0 || mode == 5;
    const int channels = pad ? 2 : stereo ? 2 : 4;
    const int buses = pad ? 2 : stereo ? kBuses : 3;
    if ((p & 1) || !cafe_sync::mapped(p, 4 * channels * buses)) { ret(c, uint32_t(-3)); return; }

    auto* dest = pad ? g_drc.mix[v - g_voices] : v->tv;
    g_edits[v - g_voices].mix.device[pad ? 1 : 0].pending = 0;
    // The original snd_core GamePad interface exposes the first feed of
    // each pair (main, auxiliary). Never address the modern 4x4 input array.
    const int feeds = pad ? 1 : channels;
    for (int channel = 0; channel < (pad ? kDrcChannels : kTvChannels); ++channel) {
        for (int bus = 0; bus < kBuses; ++bus) {
            ChMix entry{};
            if (channel < feeds && bus < buses) {
                const uint32_t at = p + 4 * (bus * channels + channel);
                entry = {uint16_t(ld16(at)), int16_t(ld16(at + 2))};
            }
            dest[channel][bus] = entry;
        }
    }
    ret(c, 0);
}

void device_remix(Cpu* c, bool query) {
    const uint32_t dev = arg(c, 0), in = arg(c, 1), out = arg(c, 2), addr = arg(c, 3);
    if (dev > 1) { ret(c, uint32_t(-1)); return; }
    const uint32_t maxChannels = dev ? kDrcChannels : kTvChannels;
    if (!in || in > maxChannels) { ret(c, uint32_t(-7)); return; }
    if (out != 1 && out != 2 && out != maxChannels) { ret(c, uint32_t(-8)); return; }
    // A null setter disables this conversion. Output parameters must be writable.
    if ((addr & 3) || (query ? !cafe_sync::mapped(addr, 4) || addr < mem::kMem2Start ||
                                (addr >= mem::kRuntimeEnd && addr < mem::kFgBucket)
                              : addr && !cafe_sync::mapped(addr, 4 * in * out))) {
        ret(c, uint32_t(-3));
        return;
    }
    std::lock_guard<std::mutex> lk(g_ax_mutex);
    auto& bank = g_matrices[dev];
    AxMatrix* entry = bank.find(in, out);
    if (query) {
        if (!entry) { ret(c, uint32_t(-10)); return; }
        st32(addr, entry->pointer);
    } else {
        if (!entry) {
            if (bank.used == 12) { ret(c, uint32_t(-9)); return; }
            entry = &bank.slots[bank.used++];
        }
        *entry = {in, out, addr};
    }
    ret(c, 0);
}
} // namespace

HLE(snd_core, AXSetVoiceMix) { legacy_mix(c, false); }
HLE(snd_core, AXSetVoiceDRCMix) { legacy_mix(c, true); }
HLE(snd_core, AXSetDeviceRemixMatrix) { device_remix(c, false); }
HLE(snd_core, AXGetDeviceRemixMatrix) { device_remix(c, true); }
