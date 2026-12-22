// SPDX-License-Identifier: MPL-2.0
#include "../vpad_state.h"
#include "../audio_output_mode.h"
#include "coreinit_generic_range.inc"

#include "vpad_settings.inc"
#include "vpad_disconnected.inc"

namespace coffee_vpad {
void set_basis(Cpu* c,bool target) {
    const auto p=arg(c,1);
    if (arg(c,0) || (p&3) || !cafe_sync::mapped(p,36)) return;
    Basis v;
    for (unsigned i=0;i<3;i++) {
        const auto a=p+i*12;
        v.axis[i]={float(ldf32(a)),float(ldf32(a+4)),float(ldf32(a+8))};
    }
    std::lock_guard guard(mutex);
    if (state.pose.direction(v,target) && !target) state.flush();
}
void write_sample(uint32_t st,const Sample& s) {
    const auto& p=s.pad;
    const auto& m=s.motion;
    memset(mem::ptr(st),0,0xAC);
    st32(st,s.hold); st32(st+4,s.down); st32(st+8,s.up);
    stf32(st+0x0C,p.lx); stf32(st+0x10,p.ly);
    stf32(st+0x14,p.rx); stf32(st+0x18,p.ry);
    auto vec=[st](uint32_t off,Vec3 v){
        stf32(st+off,v.x); stf32(st+off+4,v.y); stf32(st+off+8,v.z);
    };
    vec(0x1C,m.acc);
    stf32(st+0x28,m.acc_magnitude); stf32(st+0x2C,m.acc_variation);
    stf32(st+0x30,m.acc_xy[0]); stf32(st+0x34,m.acc_xy[1]);
    vec(0x38,m.gyro); vec(0x44,m.angle);
    for (unsigned i=0;i<3;i++) vec(0x6C+i*12,m.dir[i]);
    for (unsigned tp=0x52;tp<=0x62;tp+=8) {
        st16(st+tp,s.tx); st16(st+tp+2,s.ty);
        st16(st+tp+4,p.touch?1:0); st16(st+tp+6,p.touch?0:3);
    }
    const auto volume=audio::vpad_level.load(std::memory_order_relaxed);
    st8(st+0xA0,volume); st8(st+0xA3,volume); st8(st+0xA1,0xC0);
}
static void clamp_mode(Cpu* c,unsigned index,bool enabled) {
    if (arg(c,0)) return;
    std::lock_guard guard(mutex);
    if (index==2) state.cross=enabled;
    else state.sticks[index].zero=enabled;
    state.flush();
}
static void threshold(Cpu* c,unsigned index,bool set) {
    if (arg(c,0)) return;
    std::lock_guard guard(mutex);
    auto& a=state.sticks[index];
    const auto hi=arg(c,1), lo=arg(c,2);
    if (set) {
        if (hi>32767 || lo>=hi) return;
        a.high=hi; a.low=lo; state.flush();
        return;
    }
    auto store=[](uint32_t p, uint32_t v) {
        if (p>=mem::kMem2Start && !(p&3) && cafe_sync::mapped(p,4)) st32(p,v);
    };
    store(hi,a.high); store(lo,a.low);
}
} // namespace coffee_vpad
HLE(vpad, VPADDisableStickCrossClamp) { coffee_vpad::clamp_mode(c,2,false); }
HLE(vpad, VPADEnableStickCrossClamp) { coffee_vpad::clamp_mode(c,2,true); }
HLE(vpad, VPADDisableLStickZeroClamp) { coffee_vpad::clamp_mode(c,0,false); }
HLE(vpad, VPADDisableRStickZeroClamp) { coffee_vpad::clamp_mode(c,1,false); }
HLE(vpad, VPADEnableLStickZeroClamp) { coffee_vpad::clamp_mode(c,0,true); }
HLE(vpad, VPADEnableRStickZeroClamp) { coffee_vpad::clamp_mode(c,1,true); }
HLE(vpad, VPADSetLStickClampThreshold) { coffee_vpad::threshold(c,0,true); }
HLE(vpad, VPADSetRStickClampThreshold) { coffee_vpad::threshold(c,1,true); }
HLE(vpad, VPADGetLStickClampThreshold) { coffee_vpad::threshold(c,0,false); }
HLE(vpad, VPADGetRStickClampThreshold) { coffee_vpad::threshold(c,1,false); }

// One virtual GamePad. Zero mutes its mix and 255 leaves AX gain unchanged.
HLE(vpad, VPADSetAudioVolumeOverride) {
    if (arg(c,0) || arg(c,1)>1 || (arg(c,1) && arg(c,2)>255)) { ret(c,-1); return; }
    audio::vpad_level=arg(c,1) ? uint8_t(arg(c,2)) : 255;
    ret(c,0);
}
HLE(vpad, VPADInit) { ret(c,0); }
HLE(vpad, VPADShutdown) {
    std::lock_guard guard(coffee_vpad::mutex);
    coffee_vpad::requested=false;
    audio::vpad_level=255;
    coffee_vpad::state={};
    coffee_vpad::state.calibration=coffee_vpad::touch_memory.value;
    for (auto& m : coffee_vpad::gamepad) m={};
    ret(c,0);
}
HLE(vpad, VPADSetGyroAngle) {
    if (arg(c,0)) return;
    std::lock_guard guard(coffee_vpad::mutex);
    auto& s=coffee_vpad::state;
    s.pose.set_angle({float(c->f[1].ps0),float(c->f[2].ps0),float(c->f[3].ps0)});
    s.flush();
}
HLE(vpad, VPADSetGyroDirection) { coffee_vpad::set_basis(c,false); }
HLE(vpad, VPADSetGyroDirReviseBase) { coffee_vpad::set_basis(c,true); }
HLE(vpad, VPADSetStickOrigin) {
    std::lock_guard guard(coffee_vpad::mutex);
    if (!arg(c,0)) coffee_vpad::state.calibrate();
}
HLE(vpad, VPADSetButtonProcMode) {
    std::lock_guard guard(coffee_vpad::mutex);
    if (!arg(c,0) && arg(c,1)<=1) coffee_vpad::state.mode=arg(c,1);
}
HLE(vpad, VPADGetButtonProcMode) {
    std::lock_guard guard(coffee_vpad::mutex);
    ret(c,arg(c,0)?0:coffee_vpad::state.mode);
}
HLE(vpad, VPADRead) {
    const auto chan=arg(c,0), st=arg(c,1), err=arg(c,3);
    const auto count=std::min(arg(c,2),nexo_pad::sample_motion ? 1u : coffee_vpad::capacity);
    const bool pro=input::pro_controller();
    if (!chan) nexo_pad::player_one(!pro);
    if (!chan && pro) nexo_pad::service_pro(c);
    auto result=[&](uint32_t n,int status){
        if (cafe_sync::mapped(err,4)) st32(err,uint32_t(status));
        ret(c,n);
    };
    if (chan || pro) return result(0,-2);
    if (!count || int32_t(arg(c,2))<0 || !cafe_sync::mapped(st,count*0xAC))
        return result(0,-1);
    coffee_vpad::requested=true;
    coffee_vpad::Sample samples[coffee_vpad::capacity];
    const unsigned n=coffee_vpad::consume(samples,count);
    for (unsigned i=0;i<n;++i) coffee_vpad::write_sample(st+0xAC*i,samples[i]);
    if (n && nexo_pad::sample_motion) {
        // This profile supplies its own tilt. Keep host gyro, previous pose
        // and right-stick values out of the guest's simulated sensor sample.
        std::memset(mem::ptr(st+0x14),0,0x52-0x14);
        st32(st,ld32(st)&~0x07800000u);
        st32(st+4,ld32(st+4)&~0x07800000u);
        st32(st+8,ld32(st+8)&~0x07800000u);
        nexo_pad::sample_motion(st,samples[0].pad.rx,samples[0].pad.ry);
    }
    if (n) coffee_vpad::sampled(c);
    result(n,0);
}
