// SPDX-License-Identifier: MPL-2.0
// Virtual base station. All state belongs to this process. No physical
// pairing, raw USB, firmware, EEPROM or host power access is exposed.
namespace station {
struct Pad {
    uint32_t mode{}, remaining{}, tick{}, status{}, disabled{};
    uint8_t sensor{};
};
std::mutex guard;
Pad pads[2];
bool base_ready{}, ccr_ready{}, cfg_ready{};
uint32_t brightness=3, version_flag{}, boot{}, compat{}, caffeine_slot{}, caffeine{}, drc_caffeine{};
uint8_t receiver=0xff, controller{};
struct Handler { uint32_t fn, context; };
Handler handlers[7]{};
void attach(Cpu* c, unsigned index) {
    uint32_t fn=arg(c,0);
    if (fn && ((fn&3) || !dispatch::lookup(fn))) { ret(c,failed); return; }
    std::lock_guard hold(guard);
    handlers[index]={fn,arg(c,1)};
    ret(c,0);
}
template<typename F> void pad(Cpu* c,F action) {
    std::lock_guard hold(guard);
    uint32_t chan=arg(c,0);
    if (chan>1) { ret(c,failed); return; }
    action(pads[chan]);
}
void word(Cpu* c, uint32_t value) {
    video_session::read(c,value,0,failed);
}
void byte(Cpu* c, uint32_t address, uint8_t value) {
    if (!writable_buffer(address,1)) { ret(c,failed); return; }
    st8(address,value); ret(c,0);
}
void update_check(Cpu* c) {
    if (arg(c,0)!=0 || !idle_policy::buffer(arg(c,1))) { ret(c,failed); return; }
    st32(arg(c,1),0);
    ret(c,0);
}
}
HLE(vpadbase, VPADBASEInit) { std::lock_guard hold(station::guard); station::base_ready=true; }
HLE(vpadbase, VPADBASEIsInit) { std::lock_guard hold(station::guard); ret(c,station::base_ready); }
HLE(vpadbase, VPADBASEShutdown) {
    std::lock_guard hold(station::guard);
    station::base_ready=false;
    for (auto& pad:station::pads) pad={};
}
HLE(vpadbase, VPADBASEGetGameControllerMode) {
    station::pad(c,[&](auto& pad){ ret(c,idle_policy::put(arg(c,1),pad.mode)); });
}
HLE(vpadbase, VPADBASESetGameControllerMode) {
    station::pad(c,[&](auto& pad){ pad.mode=arg(c,1); });
}
HLE(vpadbase, VPADBASEGetMotorOnRemainingCount) {
    station::pad(c,[&](auto& pad){ ret(c,pad.remaining); });
}
HLE(vpadbase, VPADBASESetMotorOnRemainingCount) {
    station::pad(c,[&](auto& pad){
        if (arg(c,1)>INT32_MAX) { ret(c,failed); return; }
        pad.remaining=arg(c,1); ret(c,0);
    });
}
// Both APIs operate on the same virtual button. Never alter host power.
HLE(vpad, VPADEnablePowerButton) {
    station::pad(c,[](auto& pad){ pad.disabled=0; });
}
HLE(vpad, VPADDisablePowerButton) {
    station::pad(c,[](auto& pad){ pad.disabled=1; });
}
HLE(vpadbase, VPADBASEGetPowerButtonPressStatus) {
    station::pad(c,[&](auto& pad){
        if (!idle_policy::buffer(arg(c,1)) || !idle_policy::buffer(arg(c,2))) return;
        st32(arg(c,1),pad.tick); st32(arg(c,2),pad.disabled ? 0 : pad.status);
    });
}
HLE(vpadbase, VPADBASESetPowerButtonDisableMode) {
    station::pad(c,[&](auto& pad){ pad.disabled=arg(c,1); });
}
HLE(vpadbase, VPADBASESetPowerButtonPressStatus) {
    station::pad(c,[&](auto& pad){ pad.tick=arg(c,1); pad.status=arg(c,2); });
}
HLE(vpadbase, VPADBASEGetSensorBarSetting) {
    station::pad(c,[&](auto& pad){ station::byte(c,arg(c,1),pad.sensor); });
}
HLE(vpadbase, VPADBASESetSensorBarSetting) {
    station::pad(c,[&](auto& pad){ pad.sensor=uint8_t(arg(c,1)); });
}
HLE(nn_ccr, CCRSysInit) { std::lock_guard hold(station::guard); station::ccr_ready=true; }
HLE(nn_ccr, CCRSysExit) {
    std::lock_guard hold(station::guard);
    station::ccr_ready=false;
    for (auto& item:station::handlers) item={};
}
HLE(nn_ccr, CCRSysInitializeSettings) {
    std::lock_guard hold(station::guard);
    station::brightness=3; station::version_flag=station::boot=0;
    station::caffeine=station::drc_caffeine=station::caffeine_slot=0;
    ret(c,0);
}
HLE(nn_ccr, CCRSysGetCurrentLCDMode) {
    std::lock_guard hold(station::guard); station::word(c,station::brightness);
}
HLE(nn_ccr, CCRSysGetVersionCheckFlag) {
    std::lock_guard hold(station::guard); station::word(c,station::version_flag);
}
HLE(nsysccr, CCRCFGGetVersionCheckFlag) {
    std::lock_guard hold(station::guard); station::word(c,station::version_flag);
}
HLE(nn_ccr, CCRSysGetUpdateState) {
    if (idle_policy::buffer(arg(c,0),8)) { st32(arg(c,0),0); st32(arg(c,0)+4,0); }
}
HLE(nn_ccr, CCRSysNeedsDRCFWUpdate) { station::update_check(c); }
HLE(nn_ccr, __CCRSysNeedsDRCFWUpdate) { station::update_check(c); }
#include "station_config.inc"
HLE(nn_ccr, __CCRSysDRCIsAttached) {
    std::lock_guard hold(station::guard);
    ret(c,arg(c,0)<station::count && station::device(arg(c,0))!=6);
}
HLE(nn_ccr, __CCRSysWaitReattach) {
    std::lock_guard hold(station::guard);
    ret(c,arg(c,0)<station::count && station::device(arg(c,0))!=6 ? 0 : failed);
}
HLE(nn_ccr, CCRSysCaffeineGetAppLaunchParam) {
    if (writable_buffer(arg(c,0),0xff)) std::memset(mem::ptr(arg(c,0)),0,0xff);
}
HLE(nsysccr, CCRCFGInit) { std::lock_guard hold(station::guard); station::cfg_ready=true; ret(c,0); }
HLE(nsysccr, CCRCDCSysGetDrcState) {
    std::lock_guard hold(station::guard);
    if (arg(c,0)-2>=station::count) { ret(c,failed); return; }
    station::byte(c,arg(c,1),station::device(arg(c,0)-2));
}
HLE(nsysccr, CCRCDCSysGetDrhState) {
    std::lock_guard hold(station::guard);
    station::byte(c,arg(c,0),station::receiver);
}
HLE(nsysccr, CCRCDCSysSetDrhState) {
    auto p=arg(c,0);
    if (!cafe_sync::mapped(p,1)) { ret(c,failed); return; }
    auto v=ld8(p);
    if (v>4 && v!=0x7f && v!=0xff) { ret(c,failed); return; }
    std::lock_guard hold(station::guard); station::receiver=v; ret(c,0);
}
HLE(nsysccr, CCRCDCSysSetDrcState) {
    auto p=arg(c,1);
    if (!cafe_sync::mapped(p,1)) { ret(c,failed); return; }
    auto v=ld8(p);
    if (v!=0 && v!=3 && v!=4) { ret(c,failed); return; }
    std::lock_guard hold(station::guard);
    if (arg(c,0)-2>=station::count) { ret(c,failed); return; }
    station::device(arg(c,0)-2)=v; ret(c,0);
}
HLE(nsysccr, CCRCDCRegisterAOAttachCallback) { station::attach(c,0); }
HLE(nsysccr, CCRCDCRegisterCFGAttachCallback) { station::attach(c,1); }
HLE(nsysccr, CCRCDCRegisterHIDAttachCallback) { station::attach(c,2); }
HLE(nsysccr, CCRCDCRegisterSYSAttachCallback) { station::attach(c,3); }
HLE(nsysccr, CCRCDCRegisterUACAttachCallback) { station::attach(c,4); }
HLE(nsysccr, CCRCDCRegisterUVCAttachCallback) { station::attach(c,5); }
HLE(nsysccr, CCRCDCRegisterVOAttachCallback) { station::attach(c,6); }
HLE(nn_ccr, CCRSysSetCurrentLCDMode) {
    if (arg(c,0)<1 || arg(c,0)>5) { ret(c,failed); return; }
    std::lock_guard hold(station::guard);
    station::brightness=arg(c,0); ret(c,0);
}
HLE(nn_ccr, CCRSysSetVersionCheckFlag) {
    if (arg(c,0)>1) { ret(c,failed); return; }
    std::lock_guard hold(station::guard);
    station::version_flag=arg(c,0); ret(c,0);
}
HLE(nsysccr, CCRCFGSetVersionCheckFlag) {
    if (arg(c,0)>1) { ret(c,failed); return; }
    std::lock_guard hold(station::guard);
    station::version_flag=arg(c,0); ret(c,0);
}
HLE(nn_ccr, CCRSysSetInitBootFlag) {
    if (arg(c,0)>1) { ret(c,failed); return; }
    std::lock_guard hold(station::guard);
    station::boot=arg(c,0); ret(c,0);
}
HLE(nn_ccr, CCRSysCaffeineSetCaffeineSlot) {
    if (arg(c,0)>1) { ret(c,failed); return; }
    std::lock_guard hold(station::guard);
    station::caffeine_slot=arg(c,0); ret(c,0);
}
HLE(nn_ccr, CCRSysCaffeineSetDRCEnableFlag) {
    if (arg(c,0)>1) { ret(c,failed); return; }
    std::lock_guard hold(station::guard);
    station::drc_caffeine=arg(c,0); ret(c,0);
}
HLE(nn_ccr, CCRSysCaffeineSetEnableFlag) {
    if (arg(c,0)>1) { ret(c,failed); return; }
    std::lock_guard hold(station::guard);
    station::caffeine=arg(c,0); ret(c,0);
}
HLE(nsysccr, CCRSetCompatMode) {
    if (arg(c,0)>1) { ret(c,failed); return; }
    std::lock_guard hold(station::guard);
    station::compat=arg(c,0); ret(c,0);
}
