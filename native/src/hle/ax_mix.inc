// SPDX-License-Identifier: MPL-2.0
// Legacy snd_core output controls and snd_user software mixer.
// Keep MIX with the voice pool so edits, steals and the 3 ms renderer share
// one lock. ABI reference: Cemu, src/Cafe/OS/libs/snd_user/snd_user.{h,cpp}
// and snd_core/{ax.h,ax_voice.cpp}.
namespace {
MixChannel* assigned_channel(uint32_t address) {
    auto* v = voice(address);
    if (!v) return nullptr;
    auto& mix = g_edits[v - g_voices].mix;
    return mix.assigned ? &mix : nullptr;
}

int pan_gain(int position) {
    return position <= 0 ? -904 : int(std::lround(100.0 * std::log10(position / 127.0)));
}

void stage_routes(MixDevice& device, bool mono) {
    // Both output pairs are stereo. Preserve rear-only voices in the
    // downmix, attenuated by at most 12 dB.
    const int front = std::max(-120, pan_gain(device.span));
    for (int ch = 0; ch < 2; ++ch) {
        const int position = ch ? device.pan : 127 - device.pan;
        const int gain = front + (mono ? 0 : pan_gain(position));
        device.target[ch][0] = mix_gain(gain + device.fader);
        for (int b = 0; b < kAuxBuses; ++b) {
            const int fader = device.pre_fader & (1u << b) ? 0 : device.fader;
            device.target[ch][b + 1] = mix_gain(gain + fader + device.aux[b]);
        }
    }
    device.dirty = 0;
    device.pending = 1;
}

void set_sound_mode(uint32_t dev, uint32_t mode) {
    if (dev > 1 || mode > (dev ? 3u : 4u)) return;
    std::lock_guard lk(g_ax_mutex);
    if (g_device_controls.sound_mode[dev] == mode) return;
    g_device_controls.sound_mode[dev] = uint8_t(mode);
    if (!dev) g_controls.mono = !mode;
    for (auto& edit : g_edits)
        if (edit.mix.device[dev].active) edit.mix.device[dev].dirty = 1;
}
}  // namespace

HLE(snd_core, AXSetMasterVolume) {
    std::lock_guard lk(g_ax_mutex);
    g_controls.master = uint16_t(arg(c, 0));
}
HLE(snd_core, AXSetMode) {
    const auto mode = arg(c, 0);
    if (mode > 3 && mode != 5) { ret(c, uint32_t(-5)); return; }
    std::lock_guard lk(g_ax_mutex);
    g_controls.mode = uint8_t(mode);
    ret(c, 0);
}
HLE(snd_core, AXSetPpcLoadLimit) {
    std::lock_guard lk(g_ax_mutex);
    // Approximate PPC load as a share of the host's 3 ms voice pass.
    // Keep the frame deadline for zero or out-of-range requests. Overruns
    // go through AXRegisterExceedCallback without killing playing voices.
    const uint32_t percent = arg(c, 0);
    g_controls.budget = percent && percent <= 100 ? uint8_t(percent) : 100;
}
HLE(snd_core, AXSetVoiceSamplesAddr) {
    std::lock_guard lk(g_ax_mutex);
    if (auto* v = writable_voice(c)) {
        // Rebase relative offsets only. A streaming voice keeps decoding
        // at the same absolute cursor with the same ADPCM and SRC history.
        v->samples = arg(c, 1);
        write_offsets(*v);
    }
}

HLE(snd_user, MIXInit) {
    std::lock_guard lk(g_ax_mutex);
    for (auto& edit : g_edits) { edit.mix = {}; edit.lfe = -960; }
    g_controls.mono = 0;
    g_device_controls.sound_mode[0] = g_device_controls.sound_mode[1] = 1;
    g_controls.initialized = 1;
}
HLE(snd_user, MIXSetSoundMode) {
    set_sound_mode(0, arg(c, 0));
}
HLE(snd_user, MIXAssignChannel) {
    std::lock_guard lk(g_ax_mutex);
    auto* v = voice(arg(c, 0));
    if (!v || !g_controls.initialized) return;
    auto& mix = g_edits[v - g_voices].mix;
    mix = {};
    g_edits[v-g_voices].lfe = -960;
    mix.assigned = mix.dirty = 1;
}
HLE(snd_user, MIXReleaseChannel) {
    std::lock_guard lk(g_ax_mutex);
    if (auto* mix = assigned_channel(arg(c, 0))) *mix = {};
}
HLE(snd_user, MIXSetDeviceLFE) {
    if (arg(c,1) || arg(c,2)) return;
    std::lock_guard lk(g_ax_mutex);
    auto* v=writable_voice(c);
    if (!v) return;
    auto& edit=g_edits[v-g_voices];
    if (!edit.mix.assigned || !edit.mix.device[0].active) return;
    edit.lfe=int16_t(arg(c,3));
    edit.mix.device[0].dirty=1;
}
HLE(snd_user, MIXInitDeviceControl) {
    const uint32_t dev = arg(c, 1), index = arg(c, 2), p = arg(c, 3);
    // The guest record is seven big-endian s16 fields: aux A/B/C, pan,
    // surround pan, fader and LFE. Only the six-channel TV mix uses LFE.
    if (dev > 1 || index || (p & 1) || !cafe_sync::mapped(p, 14)) return;
    std::lock_guard lk(g_ax_mutex);
    auto* mix = assigned_channel(arg(c, 0));
    if (!mix) return;
    auto& device = mix->device[dev];
    device.active = 1;
    device.pre_fader = arg(c, 4) & 7;
    for (int b = 0; b < kAuxBuses; ++b) device.aux[b] = int16_t(ld16(p + b * 2));
    device.pan = std::clamp<int>(int16_t(ld16(p + 6)), 0, 127);
    device.span = std::clamp<int>(int16_t(ld16(p + 8)), 0, 127);
    device.fader = int16_t(ld16(p + 10));
    if (!dev) g_edits[voice(arg(c,0))-g_voices].lfe = int16_t(ld16(p+12));
    stage_routes(device, !g_device_controls.sound_mode[dev]);
}
HLE(snd_user, MIXInitInputControl) {
    std::lock_guard lk(g_ax_mutex);
    if (auto* mix = assigned_channel(arg(c, 0))) {
        mix->muted = (arg(c, 2) & 8) != 0;
        mix->input = int16_t(arg(c, 1));
        mix->dirty = 1;
    }
}
HLE(snd_user, MIXSetInput) {
    std::lock_guard lk(g_ax_mutex);
    if (auto* mix = assigned_channel(arg(c, 0))) {
        mix->input = int16_t(arg(c, 1));
        mix->dirty = 1;
    }
}
HLE(snd_user, MIXSetDeviceAux) {
    const uint32_t dev = arg(c, 1), index = arg(c, 2), bus = arg(c, 3);
    if (dev > 1 || index || bus >= kAuxBuses) return;
    std::lock_guard lk(g_ax_mutex);
    auto* mix = assigned_channel(arg(c, 0));
    if (!mix || !mix->device[dev].active) return;
    auto& device = mix->device[dev];
    const auto value = int16_t(arg(c, 4));
    if (device.aux[bus] == value) return;
    device.aux[bus] = value;
    device.dirty = 1;
}
HLE(snd_user, MIXUpdateSettings) {
    std::lock_guard lk(g_ax_mutex);
    if (!g_controls.initialized) return;
    for (auto& edit : g_edits) {
        auto& mix = edit.mix;
        if (!mix.assigned || edit.recycling) continue;
        if (mix.dirty) {
            mix.target = mix.muted ? 0 : mix_gain(mix.input);
            mix.dirty = 0;
            mix.pending = 1;
        }
        for (int d = 0; d < 2; ++d)
            if (mix.device[d].dirty) stage_routes(mix.device[d], !g_device_controls.sound_mode[d]);
    }
}
