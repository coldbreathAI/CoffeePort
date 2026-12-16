// SPDX-License-Identifier: MPL-2.0
#include "../vpad_state.h"
#include "coreinit_generic_range.inc"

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
    st8(st+0xA0,0xFF); st8(st+0xA3,0xFF); st8(st+0xA1,0xC0);
}
} // namespace coffee_vpad

HLE(vpad, VPADInit) { ret(c,0); }
HLE(vpad, VPADShutdown) {
    std::lock_guard guard(coffee_vpad::mutex);
    coffee_vpad::requested=false;
    coffee_vpad::state={};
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
    const auto count=std::min(arg(c,2),coffee_vpad::capacity);
    const bool pro=input::pro_controller();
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
    result(n,0);
}
