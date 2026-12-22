// SPDX-License-Identifier: MPL-2.0
// Guest video configuration. A system write affects later reads in this
// process only. Live output and saved preferences are distinct on Cafe.
#include "../gx2/generic_display.h"
namespace video_session {
using namespace gx2::display;
inline std::atomic<uint32_t> preferred_aspect{1}, preferred_resolution{4}, preferred_port{},
    preferred_margin{}, margin{}, port{}, region{1};
bool resolution(uint32_t value) { return (value >= 1 && value <= 7) || (value >= 10 && value <= 14); }
bool select(uint32_t connector, uint32_t mode, bool save = false) {
    if (connector > 3 || !resolution(mode)) return false;
    (save ? preferred_resolution : tv_resolution) = mode;
    (save ? preferred_port : port) = connector;
    return true;
}
void update(Cpu* c, std::atomic<uint32_t>& dest, bool valid, bool boolean = false) {
    if (valid) dest = arg(c,0);
    ret(c, boolean ? uint32_t(valid) : (valid ? 0u : failed));
}
void read(Cpu* c, uint32_t value, uint32_t ok = 1, uint32_t error = 0) {
    uint32_t p = arg(c,0);
    if ((p & 3) || !writable_buffer(p,4)) { ret(c,error); return; }
    st32(p,value);
    ret(c,ok);
}
}
HLE(avm, AVMDebugIsNTSC) { ret(c,video_session::region == 1); }
HLE(avm, AVMGetCurrentPort) { video_session::read(c,video_session::port); }
HLE(avm, AVMGetHDMIState) { video_session::read(c,video_session::port == 0 ? 10 : 0); }
HLE(tve, TVEGetAnalogStat) { video_session::read(c,video_session::port != 0); }
HLE(tve, TVEGetCurrentPort) { ret(c,video_session::port); }
HLE(tve, TVEGetHDMIErrorStat) { video_session::read(c,0); }
HLE(avm, AVMGetTVAspectRatio) { video_session::read(c,gx2::display::tv_aspect); }
HLE(avm, AVMGetTVScanMode) { video_session::read(c,gx2::display::tv_resolution); }
HLE(avm, AVMGetTVUnderScan) { video_session::read(c,video_session::margin,0,failed); }
HLE(avm, AVMIsAVOutReady) { ret(c,video_session::port <= 3); }
HLE(avm, AVMSetTVEnable) { gx2::display::tv_enabled = arg(c,0) != 0; ret(c,1); }
HLE(avm, AVMSetTVAspectRatio) { video_session::update(c,gx2::display::tv_aspect,arg(c,0) <= 1,true); }
HLE(avm, AVMSetTVOutPort) { ret(c,video_session::select(arg(c,0),arg(c,1)) ? 0 : failed); }
HLE(avm, AVMSetTVScanMode) { ret(c,video_session::select(arg(c,2),arg(c,0))); }
HLE(avm, AVMSetTVScanResolution) {
    video_session::update(c,gx2::display::tv_resolution,video_session::resolution(arg(c,0)));
}
HLE(avm, AVMSetTVUnderScan) { video_session::update(c,video_session::margin,arg(c,0) < 21); }
HLE(avm, AVMSetTVUnderScanParam) { video_session::update(c,video_session::margin,arg(c,0) < 21); }
HLE(avm, AVMSetTVVideoRegion) {
    auto region = arg(c,0);
    if ((region != 1 && region != 2) || !video_session::select(arg(c,1),arg(c,2))) {
        ret(c,failed); return;
    }
    video_session::region = region;
    ret(c,0);
}
HLE(avm, AVMReadSystemAspectRatioConfig) { video_session::read(c,video_session::preferred_aspect,0,failed); }
HLE(avm, AVMReadSystemPortConfig) { video_session::read(c,video_session::preferred_port,0,failed); }
HLE(avm, AVMReadSystemTVUnderScanConfig) { video_session::read(c,video_session::preferred_margin,0,failed); }
HLE(avm, AVMReadSystemVideoResConfig) { video_session::read(c,video_session::preferred_resolution,0,failed); }
HLE(avm, AVMWriteSystemAspectRatioConfig) { video_session::update(c,video_session::preferred_aspect,arg(c,0) <= 1); }
HLE(avm, AVMWriteSystemTVUnderScanConfig) { video_session::update(c,video_session::preferred_margin,arg(c,0) < 21); }
HLE(avm, AVMWriteSystemVideoOutConfig) { ret(c,video_session::select(arg(c,0),arg(c,1),true) ? 0 : failed); }
HLE(avm, AVMWriteSystemVideoResConfig) {
    video_session::update(c,video_session::preferred_resolution,video_session::resolution(arg(c,0)));
}
// The WiiUBrew AVM ABI reports zero for stereoscopic TV capability.
// The host renders one TV view regardless of its speaker configuration.
HLE(avm, AVMGetTVStereoCapability) { video_session::read(c,0); }
HLE(avm, AVMGetDRCScanMode) { video_session::read(c,1); }
HLE(avm, AVMGetDRCSystemAudioMode) { video_session::read(c,1); }
HLE(avm, AVMGetSystemDRCAudioMode) { video_session::read(c,1,0,uint32_t(-2)); }
HLE(avm, AVMGetDRCVertCount) { ret(c,gx2::display::presentations); }
HLE(avm, AVMIsDRCFirstFlippDone) { ret(c,gx2::display::presentations != 0); }
HLE(avm, AVMSetDRCEnable) { gx2::display::drc_enabled = arg(c,0) != 0; ret(c,1); }
HLE(avm, AVMSetDRCGamma) {
    uint32_t p = arg(c,0);
    ret(c, !(p & 3) && cafe_sync::mapped(p,4) && gx2::display::set_gamma(true,float(ldf32(p))));
}
