// SPDX-License-Identifier: MPL-2.0
// Guest entry points for the AX renderer shared by snd_core and sndcore2.
namespace {
void register_frame_callback(Cpu* c) {
    std::lock_guard lk(g_ax_mutex);
    auto& cb = g_device_controls.frame_callback;
    const uint32_t previous = cb;
    cb = arg(c, 0);
    ret(c, previous);
}
bool valid_aux_output(uint32_t p) {
    return !(p & 3) && cafe_sync::mapped(p, 4) && p >= mem::kMem2Start &&
           (p < mem::kRuntimeEnd || p >= mem::kFgBucket);
}
void aux_return(Cpu* c, bool drc, unsigned bus, bool query) {
    std::lock_guard lk(g_ax_mutex);
    auto& volume = drc ? g_drc.aux_return[bus] : g_aux_return[bus];
    if (query) ret(c, volume);
    else volume = uint16_t(arg(c, 0));
}
}  // namespace

// Legacy AXAux.h gives each TV return bus its own pair of callback and
// context pointers. Share the slots with the device-based Cafe API so
// registration through either interface survives a module change.
namespace {
void legacy_tv_aux(Cpu* c, unsigned bus, bool query) {
    const auto callback = arg(c, 0), context = arg(c, 1);
    std::lock_guard lk(g_ax_mutex);
    if (query) {
        if (!valid_aux_output(callback) || !valid_aux_output(context) || callback == context) return;
        st32(callback, g_aux_cb[bus]);
        st32(context, g_aux_user[bus]);
    } else {
        bind_effect(0, bus, callback, context);
    }
}
}
HLE(sndcore2, AXRegisterAuxACallback) { legacy_tv_aux(c, 0, false); }
HLE(sndcore2, AXRegisterAuxBCallback) { legacy_tv_aux(c, 1, false); }
HLE(sndcore2, AXRegisterAuxCCallback) { legacy_tv_aux(c, 2, false); }
HLE(sndcore2, AXGetAuxACallback) { legacy_tv_aux(c, 0, true); }
HLE(sndcore2, AXGetAuxBCallback) { legacy_tv_aux(c, 1, true); }
HLE(sndcore2, AXGetAuxCCallback) { legacy_tv_aux(c, 2, true); }

HLE(snd_core, AXRegisterFrameCallback) { register_frame_callback(c); }
HLE(snd_core, AXGetAuxCallback) {
    const auto dev = arg(c, 0), index = arg(c, 1), bus = arg(c, 2);
    const auto callback = arg(c, 3), context = arg(c, 4);
    if (dev > 1) { ret(c, -1); return; }
    if (index) { ret(c, -2); return; }
    if (bus >= kAuxBuses) { ret(c, -5); return; }
    if (!valid_aux_output(callback) || !valid_aux_output(context)) {
        ret(c, -3);
        return;
    }
    std::lock_guard lk(g_ax_mutex);
    st32(callback, dev ? g_drc.aux_cb[bus] : g_aux_cb[bus]);
    st32(context, dev ? g_drc.aux_user[bus] : g_aux_user[bus]);
    ret(c, 0);
}
HLE(snd_core, AXSetAuxAReturnVolume) { aux_return(c, false, 0, false); }
HLE(snd_core, AXSetAuxBReturnVolume) { aux_return(c, false, 1, false); }
HLE(snd_core, AXSetAuxCReturnVolume) { aux_return(c, false, 2, false); }
HLE(snd_core, AXGetAuxAReturnVolume) { aux_return(c, false, 0, true); }
HLE(snd_core, AXGetAuxBReturnVolume) { aux_return(c, false, 1, true); }
HLE(snd_core, AXGetAuxCReturnVolume) { aux_return(c, false, 2, true); }
HLE(snd_core, AXSetDRCAuxReturnVolume) { aux_return(c, true, 0, false); }
HLE(snd_core, AXGetDRCAuxReturnVolume) { aux_return(c, true, 0, true); }
HLE(snd_core, AXGetMode) {
    std::lock_guard lk(g_ax_mutex);
    ret(c, tv_mode());
}
HLE(snd_core, AXGetPpcLoadLimit) {
    std::lock_guard lk(g_ax_mutex);
    ret(c, g_controls.budget);
}
HLE(snd_core, AXGetMasterVolume) {
    std::lock_guard lk(g_ax_mutex);
    ret(c, g_controls.master);
}
HLE(snd_core, AXGetMasterDRCVolume) {
    std::lock_guard lk(g_ax_mutex);
    ret(c, g_device_controls.drc_master);
}
HLE(snd_core, AXSetMasterDRCVolume) {
    std::lock_guard lk(g_ax_mutex);
    g_device_controls.drc_master = uint16_t(arg(c, 0));
}
HLE(snd_core, AXSetDeviceVolume) {
    const auto dev = arg(c, 0);
    if (dev > 2) { ret(c, -1); return; }
    if (arg(c, 1)>=(dev==2 ? AxRemote::channels : 1u)) { ret(c, -2); return; }
    std::lock_guard lk(g_ax_mutex);
    if (dev==2) {
        g_remote.master[arg(c,1)]=uint16_t(arg(c,2));
        ret(c,0);
        return;
    }
    auto& master = dev ? g_device_controls.drc_master : g_controls.master;
    master = uint16_t(arg(c, 2));
    ret(c, 0);
}
HLE(snd_core, AXSetDeviceCompressor) {
    const auto dev = arg(c, 0);
    if (dev > 1) { ret(c, -1); return; }
    std::lock_guard lk(g_ax_mutex);
    g_device_controls.enabled[dev] = !!arg(c, 1);
    ret(c, 0);
}
HLE(snd_core, AXMakeCompressorTable) {
    // Opaque-handle emulation. Only tables produced here can be selected.
    // The title retains ownership of its address. No speculative guest
    // writes or reads of undocumented table sizes or fields.
    const uint32_t p = arg(c, 0);
    if (!valid_aux_output(p)) { ret(c, -3); return; }
    const auto table = make_curve(p);
    std::lock_guard lk(g_ax_mutex);
    for (auto& slot : g_device_controls.tables) {
        if (slot.guest_id && slot.guest_id != p) continue;
        slot = table;
        ret(c, 0);
        return;
    }
    ret(c, -9);
}
HLE(snd_core, AXSetDeviceCompressorTable) {
    const auto dev = arg(c, 0), p = arg(c, 1);
    if (dev > 1) { ret(c, -1); return; }
    std::lock_guard lk(g_ax_mutex);
    auto& ctrl = g_device_controls;
    if (!p) {
        ctrl.selected[dev] = 0;
        ret(c, 0);
        return;
    }
    for (unsigned i = 0; i < 8; ++i) {
        if (ctrl.tables[i].guest_id != p) continue;
        ctrl.selected[dev] = uint8_t(i + 1);
        ret(c, 0);
        return;
    }
    ret(c, -3);
}

HLE(snd_core, AXCheckVoiceOffsets) {
    const auto p = arg(c, 0);
    if ((p & 3) || !cafe_sync::mapped(p, 20)) { ret(c, 0); return; }
    const auto format = ld16(p), loop = ld16(p + 2);
    const auto first = ld32(p + 4), end = ld32(p + 8), current = ld32(p + 12);
    const auto samples = ld32(p + 16);
    if ((format != PCM8 && format != PCM16 && format != ADPCM) ||
        (format == PCM16 && (samples & 1)) || loop > 1 ||
        current > end || (loop && first > end)) {
        ret(c, 0);
        return;
    }
    // ADPCM positions are nibble indices. End offsets are inclusive.
    const uint64_t count = uint64_t(end) + 1;
    const uint64_t bytes = format == ADPCM ? (count + 1) / 2 : format == PCM16 ? count * 2 : count;
    ret(c, bytes <= UINT32_MAX && cafe_sync::mapped(samples, uint32_t(bytes)));
}
