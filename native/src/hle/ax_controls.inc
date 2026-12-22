// SPDX-License-Identifier: MPL-2.0
// The original MIX API and its device-indexed successor address the same
// per-voice controls. Apply edits at MIXUpdateSettings, once per frame.
// Calling conventions: Cemu, src/Cafe/OS/libs/snd_user/snd_user.cpp.
namespace {
enum class MixOp { Get, Set, Adjust };
enum class Parameter { Pan, SPan, Fader, Aux };
enum class Tap { Pre, Post, Query };

void level(Cpu* c, MixOp op, int16_t& field, unsigned reg, uint8_t& dirty, bool position = false) {
    if (op == MixOp::Get) {
        ret(c, uint32_t(int32_t(field)));
        return;
    }
    const int value = int16_t(arg(c, reg)) + (op == MixOp::Adjust ? field : 0);
    const auto next = int16_t(position ? std::clamp(value, 0, 127) : std::clamp(value, -960, 60));
    if (field == next) return;
    field = next;
    dirty = 1;
}

// A device-indexed call passes (voice, type, id, [bus,] value). The TV and
// first GamePad are the two physical sinks provided by this renderer.
void mix_control(Cpu* c, MixOp op, Parameter parameter, unsigned dev, unsigned bus = 0,
                 unsigned value_reg = 1) {
    std::lock_guard lk(g_ax_mutex);
    auto* mix = assigned_channel(arg(c, 0));
    if (!mix || dev > 1 || bus >= kAuxBuses || (value_reg > 1 && arg(c, 2)) ||
        !mix->device[dev].active) {
        if (op == MixOp::Get) ret(c, 0);
        return;
    }
    auto& d = mix->device[dev];
    switch (parameter) {
    case Parameter::Pan:   level(c, op, d.pan, value_reg, d.dirty, true); break;
    case Parameter::SPan:  level(c, op, d.span, value_reg, d.dirty, true); break;
    case Parameter::Fader: level(c, op, d.fader, value_reg, d.dirty); break;
    case Parameter::Aux:   level(c, op, d.aux[bus], value_reg, d.dirty); break;
    }
}

void mix_tap(Cpu* c, Tap op, unsigned dev, unsigned bus, unsigned index = 0) {
    std::lock_guard lk(g_ax_mutex);
    auto* mix = assigned_channel(arg(c, 0));
    if (!mix || dev > 1 || index || bus >= kAuxBuses || !mix->device[dev].active) {
        if (op == Tap::Query) ret(c, 0);
        return;
    }
    auto& d = mix->device[dev];
    const uint8_t bit = uint8_t(1u << bus);
    if (op == Tap::Query) { ret(c, !(d.pre_fader & bit)); return; }
    if (op == Tap::Pre) d.pre_fader |= bit;
    else d.pre_fader &= ~bit;
    d.dirty = 1;
}

void set_mute(Cpu* c, bool muted) {
    std::lock_guard lk(g_ax_mutex);
    if (auto* mix = assigned_channel(arg(c, 0))) {
        mix->muted = muted;
        mix->dirty = 1;
    }
}
}  // namespace

HLE(snd_user, MIXInitChannel) {
    // The ninth integer argument is at r1+8 on Cafe PPC, not in r11.
    const uint32_t sp = c->r[1];
    if ((sp & 3) || !cafe_sync::mapped(sp, 12)) return;
    std::lock_guard lk(g_ax_mutex);
    auto* v = voice(arg(c, 0));
    if (!v || !g_controls.initialized) return;
    auto& mix = g_edits[v - g_voices].mix;
    mix = {};
    g_edits[v-g_voices].lfe = -960;
    mix.assigned = mix.dirty = 1;
    mix.input = int16_t(arg(c, 2));
    mix.muted = (arg(c, 1) & 8) != 0;
    auto& d = mix.device[0];
    d.active = 1;
    d.pre_fader = arg(c, 1) & 7;
    for (int i = 0; i < kAuxBuses; ++i) d.aux[i] = int16_t(arg(c, 3 + i));
    d.pan = std::clamp<int>(int16_t(arg(c, 6)), 0, 127);
    d.span = std::clamp<int>(int16_t(arg(c, 7)), 0, 127);
    d.fader = int16_t(ld32(sp + 8));
    stage_routes(d, !g_device_controls.sound_mode[0]);
}
HLE(snd_user, MIXDRCInitChannel) {
    std::lock_guard lk(g_ax_mutex);
    auto* mix = assigned_channel(arg(c, 0));
    if (!mix) return;
    auto& d = mix->device[1];
    d = {};
    d.active = 1;
    d.pre_fader = arg(c, 1) & 7;
    d.aux[0] = int16_t(arg(c, 2));
    d.pan = std::clamp<int>(int16_t(arg(c, 3)), 0, 127);
    d.fader = int16_t(arg(c, 4));
    stage_routes(d, !g_device_controls.sound_mode[1]);
}
HLE(snd_user, MIXQuit) {
    std::lock_guard lk(g_ax_mutex);
    // AX voices are independently acquired and may still be playing.
    for (auto& edit : g_edits) { edit.mix = {}; edit.lfe = -960; }
    g_controls.initialized = 0;
}
HLE(snd_user, MIXGetSoundMode) {
    std::lock_guard lk(g_ax_mutex);
    ret(c, g_device_controls.sound_mode[0]);
}
HLE(snd_user, MIXGetDeviceSoundMode) {
    std::lock_guard lk(g_ax_mutex);
    const auto dev = arg(c, 0);
    ret(c, dev < 2 ? g_device_controls.sound_mode[dev] : 0);
}
HLE(snd_user, MIXSetDeviceSoundMode) { set_sound_mode(arg(c, 0), arg(c, 1)); }
HLE(snd_user, MIXGetInput) {
    std::lock_guard lk(g_ax_mutex);
    auto* mix = assigned_channel(arg(c, 0));
    ret(c, mix ? uint32_t(int32_t(mix->input)) : 0);
}
HLE(snd_user, MIXAdjustInput) {
    std::lock_guard lk(g_ax_mutex);
    if (auto* mix = assigned_channel(arg(c, 0)))
        level(c, MixOp::Adjust, mix->input, 1, mix->dirty);
}
HLE(snd_user, MIXMute) { set_mute(c, true); }
HLE(snd_user, MIXUnMute) { set_mute(c, false); }
HLE(snd_user, MIXIsMute) {
    std::lock_guard lk(g_ax_mutex);
    auto* mix = assigned_channel(arg(c, 0));
    ret(c, mix && mix->muted);
}

HLE(snd_user, MIXGetPan) { mix_control(c, MixOp::Get, Parameter::Pan, 0); }
HLE(snd_user, MIXSetPan) { mix_control(c, MixOp::Set, Parameter::Pan, 0); }
HLE(snd_user, MIXAdjustPan) { mix_control(c, MixOp::Adjust, Parameter::Pan, 0); }
HLE(snd_user, MIXGetSPan) { mix_control(c, MixOp::Get, Parameter::SPan, 0); }
HLE(snd_user, MIXSetSPan) { mix_control(c, MixOp::Set, Parameter::SPan, 0); }
HLE(snd_user, MIXAdjustSPan) { mix_control(c, MixOp::Adjust, Parameter::SPan, 0); }
HLE(snd_user, MIXGetFader) { mix_control(c, MixOp::Get, Parameter::Fader, 0); }
HLE(snd_user, MIXSetFader) { mix_control(c, MixOp::Set, Parameter::Fader, 0); }
HLE(snd_user, MIXAdjustFader) { mix_control(c, MixOp::Adjust, Parameter::Fader, 0); }
HLE(snd_user, MIXGetAuxA) { mix_control(c, MixOp::Get, Parameter::Aux, 0, 0); }
HLE(snd_user, MIXSetAuxA) { mix_control(c, MixOp::Set, Parameter::Aux, 0, 0); }
HLE(snd_user, MIXAdjustAuxA) { mix_control(c, MixOp::Adjust, Parameter::Aux, 0, 0); }
HLE(snd_user, MIXAuxAPreFader) { mix_tap(c, Tap::Pre, 0, 0); }
HLE(snd_user, MIXAuxAPostFader) { mix_tap(c, Tap::Post, 0, 0); }
HLE(snd_user, MIXAuxAIsPostFader) { mix_tap(c, Tap::Query, 0, 0); }
HLE(snd_user, MIXGetAuxB) { mix_control(c, MixOp::Get, Parameter::Aux, 0, 1); }
HLE(snd_user, MIXSetAuxB) { mix_control(c, MixOp::Set, Parameter::Aux, 0, 1); }
HLE(snd_user, MIXAdjustAuxB) { mix_control(c, MixOp::Adjust, Parameter::Aux, 0, 1); }
HLE(snd_user, MIXAuxBPreFader) { mix_tap(c, Tap::Pre, 0, 1); }
HLE(snd_user, MIXAuxBPostFader) { mix_tap(c, Tap::Post, 0, 1); }
HLE(snd_user, MIXAuxBIsPostFader) { mix_tap(c, Tap::Query, 0, 1); }
HLE(snd_user, MIXGetAuxC) { mix_control(c, MixOp::Get, Parameter::Aux, 0, 2); }
HLE(snd_user, MIXSetAuxC) { mix_control(c, MixOp::Set, Parameter::Aux, 0, 2); }
HLE(snd_user, MIXAdjustAuxC) { mix_control(c, MixOp::Adjust, Parameter::Aux, 0, 2); }
HLE(snd_user, MIXAuxCPreFader) { mix_tap(c, Tap::Pre, 0, 2); }
HLE(snd_user, MIXAuxCPostFader) { mix_tap(c, Tap::Post, 0, 2); }
HLE(snd_user, MIXAuxCIsPostFader) { mix_tap(c, Tap::Query, 0, 2); }

HLE(snd_user, MIXDRCGetPan) { mix_control(c, MixOp::Get, Parameter::Pan, 1); }
HLE(snd_user, MIXDRCSetPan) { mix_control(c, MixOp::Set, Parameter::Pan, 1); }
HLE(snd_user, MIXDRCAdjustPan) { mix_control(c, MixOp::Adjust, Parameter::Pan, 1); }
HLE(snd_user, MIXDRCGetSPan) { mix_control(c, MixOp::Get, Parameter::SPan, 1); }
HLE(snd_user, MIXDRCSetSPan) { mix_control(c, MixOp::Set, Parameter::SPan, 1); }
HLE(snd_user, MIXDRCAdjustSPan) { mix_control(c, MixOp::Adjust, Parameter::SPan, 1); }
HLE(snd_user, MIXDRCGetFader) { mix_control(c, MixOp::Get, Parameter::Fader, 1); }
HLE(snd_user, MIXDRCSetFader) { mix_control(c, MixOp::Set, Parameter::Fader, 1); }
HLE(snd_user, MIXDRCAdjustFader) { mix_control(c, MixOp::Adjust, Parameter::Fader, 1); }
HLE(snd_user, MIXDRCGetAux) { mix_control(c, MixOp::Get, Parameter::Aux, 1); }
HLE(snd_user, MIXDRCSetAux) { mix_control(c, MixOp::Set, Parameter::Aux, 1); }
HLE(snd_user, MIXDRCAdjustAux) { mix_control(c, MixOp::Adjust, Parameter::Aux, 1); }
HLE(snd_user, MIXDRCAuxPreFader) { mix_tap(c, Tap::Pre, 1, 0); }
HLE(snd_user, MIXDRCAuxPostFader) { mix_tap(c, Tap::Post, 1, 0); }
HLE(snd_user, MIXDRCAuxIsPostFader) { mix_tap(c, Tap::Query, 1, 0); }

HLE(snd_user, MIXGetDevicePan) { mix_control(c, MixOp::Get, Parameter::Pan, arg(c, 1), 0, 3); }
HLE(snd_user, MIXSetDevicePan) { mix_control(c, MixOp::Set, Parameter::Pan, arg(c, 1), 0, 3); }
HLE(snd_user, MIXAdjustDevicePan) { mix_control(c, MixOp::Adjust, Parameter::Pan, arg(c, 1), 0, 3); }
HLE(snd_user, MIXGetDeviceSPan) { mix_control(c, MixOp::Get, Parameter::SPan, arg(c, 1), 0, 3); }
HLE(snd_user, MIXSetDeviceSPan) { mix_control(c, MixOp::Set, Parameter::SPan, arg(c, 1), 0, 3); }
HLE(snd_user, MIXAdjustDeviceSPan) { mix_control(c, MixOp::Adjust, Parameter::SPan, arg(c, 1), 0, 3); }
HLE(snd_user, MIXGetDeviceFader) { mix_control(c, MixOp::Get, Parameter::Fader, arg(c, 1), 0, 3); }
HLE(snd_user, MIXSetDeviceFader) { mix_control(c, MixOp::Set, Parameter::Fader, arg(c, 1), 0, 3); }
HLE(snd_user, MIXAdjustDeviceFader) { mix_control(c, MixOp::Adjust, Parameter::Fader, arg(c, 1), 0, 3); }
HLE(snd_user, MIXGetDeviceAux) { mix_control(c, MixOp::Get, Parameter::Aux, arg(c, 1), arg(c, 3), 4); }
HLE(snd_user, MIXAdjustDeviceAux) { mix_control(c, MixOp::Adjust, Parameter::Aux, arg(c, 1), arg(c, 3), 4); }
HLE(snd_user, MIXDeviceAuxPreFader) { mix_tap(c, Tap::Pre, arg(c, 1), arg(c, 3), arg(c, 2)); }
HLE(snd_user, MIXDeviceAuxPostFader) { mix_tap(c, Tap::Post, arg(c, 1), arg(c, 3), arg(c, 2)); }
HLE(snd_user, MIXDeviceAuxIsPostFader) { mix_tap(c, Tap::Query, arg(c, 1), arg(c, 3), arg(c, 2)); }
