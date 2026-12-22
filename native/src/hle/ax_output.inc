// SPDX-License-Identifier: MPL-2.0
// Device ABI from Decaf sndcore2_device.h and Cemu snd_core/ax_exports.cpp.
// Output frames use interleaved big-endian signed PCM as in ax_out.cpp.
namespace {
bool ax_half_output(uint32_t p) {
    return !(p&1) && cafe_sync::mapped(p,2) && p>=mem::kMem2Start &&
           (p<mem::kRuntimeEnd || p>=mem::kFgBucket);
}
}
// Decaf sndcore2_ai.h declares both queries as uint32_t (void).
// The transfer length in AIInitDMA is a byte count. We expose the latest
// complete renderer frame, without simulating the host hardware DMA clock.
HLE(snd_core, AIGetDMALength) {
    std::lock_guard lk(g_ax_mutex);
    ret(c, g_running ? g_tv_transfer.bytes : 0);
}
HLE(snd_core, AIGetDMAStartAddr) {
    std::lock_guard lk(g_ax_mutex);
    ret(c, g_running ? g_tv_transfer.address() : 0);
}

// AVM reports the configured output, independent of temporary AX remixes.
// Cemu ax_out.cpp uses 2 for stereo and 3 for surround.
HLE(avm, AVMGetTVAudioMode) {
    const auto out=arg(c,0);
    if (!valid_aux_output(out)) { ret(c,0); return; }
    audio::init();
    st32(out,audio::channels()==6 ? 3 : 2);
    ret(c,1);
}
HLE(sndcore2, AXGetDeviceVolume) {
    const auto dev=arg(c,0), index=arg(c,1), out=arg(c,2);
    if (dev>2) { ret(c,-1); return; }
    if (index >= (dev==2 ? AxRemote::channels : 1u)) { ret(c,-2); return; }
    if (out && !ax_half_output(out)) { ret(c,-3); return; }
    std::lock_guard lk(g_ax_mutex);
    if (out) st16(out, dev==2 ? g_remote.master[index] :
                  dev ? g_device_controls.drc_master : g_controls.master);
    ret(c,0);
}
HLE(sndcore2, AXGetAuxReturnVolume) {
    const auto dev=arg(c,0), bus=arg(c,2), out=arg(c,3);
    if (dev>1) { ret(c,-1); return; }
    if (arg(c,1)) { ret(c,-2); return; }
    if (bus>=kAuxBuses) { ret(c,-5); return; }
    if (out && !ax_half_output(out)) { ret(c,-3); return; }
    std::lock_guard lk(g_ax_mutex);
    if (out) st16(out,dev ? g_drc.aux_return[bus] : g_aux_return[bus]);
    ret(c,0);
}
HLE(snd_core, AXGetDeviceUpsampleStage) {
    const auto dev=arg(c,0), out=arg(c,1);
    if (!out) { ret(c,0); return; }
    if (dev>2) { ret(c,-1); return; }
    if (!valid_aux_output(out)) { ret(c,-3); return; }
    std::lock_guard lk(g_ax_mutex);
    st32(out,g_upsample_stage[dev] != 0);
    ret(c,0);
}
HLE(sndcore2, AXSetDeviceMode) {
    const auto dev=arg(c,0), mode=arg(c,1);
    if (dev>1) { ret(c,-1); return; }
    if (mode!=5 && mode>(dev ? 0u : 3u)) { ret(c,-5); return; }
    std::lock_guard lk(g_ax_mutex);
    if (dev) g_pad_mode=mode;
    else g_controls.mode=uint8_t(mode);
    ret(c,0);
}
HLE(snd_core, AXGetDeviceFinalOutput) {
    const auto dev=arg(c,0), dst=arg(c,1), size=arg(c,2), info=arg(c,3);
    if (dev>1) { ret(c,-1); return; }
    std::lock_guard lk(g_ax_mutex);
    const auto& frame=g_device_frame[dev];
    if (!g_running || !frame.channels) { ret(c,-4); return; }
    const unsigned bytes=frame.channels*kSamples48*2;
    if (size<bytes) { ret(c,-11); return; }
    if (!valid_aux_output(info) || !cafe_sync::mapped(info,20) ||
        !ax_half_output(dst) || !cafe_sync::mapped(dst,bytes) ||
        (uint64_t(dst)<uint64_t(info)+20 && uint64_t(info)<uint64_t(dst)+bytes)) {
        ret(c,-3);
        return;
    }
    for (unsigned i=0; i<bytes/2; ++i) st16(dst+2*i,uint16_t(frame.pcm[i]));
    st32(info,frame.channels);
    st32(info+4,1);
    st32(info+16,bytes);
    ret(c,0);
}
