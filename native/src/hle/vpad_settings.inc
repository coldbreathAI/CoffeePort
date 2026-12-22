// SPDX-License-Identifier: MPL-2.0
// Cafe's vpad/input.h uses a 12-byte touch transform in 720p coordinates.
// Decaf's vpad_controller.cpp documents the inverted 12-bit Y axis.
namespace coffee_vpad {
bool writable(uint32_t p, uint32_t size, uint32_t align = 4) {
    return !(p % align) && cafe_sync::mapped(p,size) && p >= mem::kMem2Start &&
           (p < mem::kRuntimeEnd || p >= mem::kFgBucket);
}
void save_calibration(uint32_t p, const Calibration& t) {
    st16(p,t.x); st16(p+2,t.y);
    stf32(p+4,t.sx); stf32(p+8,t.sy);
}
void transform_touch(uint32_t out,uint32_t raw,int w,int h) {
    if (!writable(out,8,2) || !writable(raw,8,2)) return;
    std::lock_guard lock(mutex);
    const auto& t = state.calibration;
    auto pixel = [](float f,int size) {
        return uint16_t(std::lround(std::clamp(f,0.f,float(size-1))));
    };
    const auto x = pixel((int(ld16(raw))-t.x)*t.sx*w/1280.f,w);
    const auto y = pixel((4096-int(ld16(raw+2))-t.y)*t.sy*h/720.f,h);
    const auto down=ld16(raw+4), validity=ld16(raw+6);
    st16(out,x); st16(out+2,y); st16(out+4,down); st16(out+6,validity);
}
void cross_params(Cpu* c,unsigned index,bool set) {
    if (arg(c,0)) return;
    std::lock_guard lock(mutex);
    auto& p = state.emulation[index];
    if (set) {
        if (p.set(c->f[1].ps0,c->f[2].ps0,c->f[3].ps0)) state.flush();
    } else {
        const float values[]{p.rotation,p.range,p.radius};
        for (unsigned i=0;i<3;i++)
            if (writable(arg(c,1+i),4)) stf32(arg(c,1+i),values[i]);
    }
}
void sampled(Cpu* c) {
    // Guest callbacks may recursively poll or unregister. Never call guest
    // functions on the host HID thread or while holding the sample lock.
    static thread_local bool active=false;
    if (active) return;
    uint32_t fn;
    { std::lock_guard lock(mutex); fn=state.sampling_callback; }
    if (fn) {
        active=true;
        guest_call(c,fn,{0});
        active=false;
    }
}
// PPC passes the ninth integer argument in the parameter area at SP+8.
bool calibration_points(Cpu* c, Calibration& value) {
    const auto sp=c->r[1];
    if (!writable(sp,12)) return false;
    const int x=uint16_t(arg(c,1)), y=4096-int(uint16_t(arg(c,2)));
    const int a=uint16_t(arg(c,3)), b=uint16_t(arg(c,4));
    const int dx=int(uint16_t(arg(c,5)))-x, dy=4096-int(uint16_t(arg(c,6)))-y;
    const int da=int(uint16_t(arg(c,7)))-a, db=int(uint16_t(ld32(sp+8)))-b;
    if (std::abs(dx)<2 || std::abs(dy)<2 || !da || !db) return false;
    const float sx=float(da)/dx, sy=float(db)/dy;
    const double ox=x-double(a)/sx, oy=y-double(b)/sy;
    if (!(ox>-.5 && oy>-.5 && ox<4096.5 && oy<4096.5 && sx>0 && sy>0)) return false;
    value={uint16_t(std::lround(ox)),uint16_t(std::lround(oy)),sx,sy};
    return true;
}
} // namespace coffee_vpad
HLE(vpad, VPADWriteTPCalibrationValueToEEPROM) {
    using namespace coffee_vpad;
    TouchMemory next;
    if (arg(c,0) || !calibration_points(c,next.value)) { ret(c,-1); return; }
    for (unsigned i=0;i<8;++i) {
        const auto v=uint16_t(i<7 ? arg(c,i+1) : ld32(c->r[1]+8));
        if ((i%4<2 && v>4096) || (i%4==2 && v>1280) || (i%4==3 && v>720)) {
            ret(c,-1);
            return;
        }
        // The panel stores screen points in 854 x 480, while the public
        // transform still works in 720p. Preserve both representations.
        next.panel[i]=i%4==2 ? uint16_t(v*.6672004f) :
                      i%4==3 ? uint16_t(v*.6666667f) : v;
    }
    std::lock_guard lock(mutex);
    touch_memory=next;
    state.calibration=next.value;
    ret(c,0);
}
HLE(vpad, VPADSetSensorBar) {
    if (arg(c,0) || arg(c,1)>1) { ret(c,-1); return; }
    std::lock_guard lock(coffee_vpad::mutex);
    coffee_vpad::gamepad[0].sensor_bar=bool(arg(c,1));
    ret(c,0);
}
HLE(vpad, VPADCalcTPCalibrationParam) {
    const auto out=arg(c,0);
    coffee_vpad::Calibration result;
    if (!coffee_vpad::writable(out,12) || !coffee_vpad::calibration_points(c,result)) {
        ret(c,-1);
        return;
    }
    coffee_vpad::save_calibration(out,result);
    ret(c,1);
}
HLE(vpad, VPADGetTPCalibrationParam) {
    if (arg(c,0) || !coffee_vpad::writable(arg(c,1),12)) return;
    std::lock_guard lock(coffee_vpad::mutex);
    coffee_vpad::save_calibration(arg(c,1),coffee_vpad::state.calibration);
}
HLE(vpad, VPADSetTPCalibrationParam) {
    const auto p=arg(c,1);
    if (arg(c,0) || !coffee_vpad::writable(p,12)) return;
    const float sx=ldf32(p+4), sy=ldf32(p+8);
    if (!(sx>0 && sx<=65535 && sy>0 && sy<=65535)) return;
    std::lock_guard lock(coffee_vpad::mutex);
    coffee_vpad::state.calibration={ld16(p),ld16(p+2),sx,sy};
}
HLE(vpad, VPADResetTPToDefault) {
    if (arg(c,0)) { ret(c,-1); return; }
    std::lock_guard lock(coffee_vpad::mutex);
    coffee_vpad::state.calibration={};
    coffee_vpad::touch_memory={};
    ret(c,0);
}
HLE(vpad, VPADSetBtnRepeat) {
    std::lock_guard lock(coffee_vpad::mutex);
    if (!arg(c,0)) coffee_vpad::state.repeat.set(c->f[1].ps0,c->f[2].ps0);
}
HLE(vpad, VPADSetSamplingCallback) {
    std::lock_guard lock(coffee_vpad::mutex);
    auto& fn=coffee_vpad::state.sampling_callback;
    const auto previous=fn;
    if (!arg(c,0)) fn=arg(c,1);
    ret(c,arg(c,0) ? 0 : previous);
}
HLE(vpad, VPADSetAccPlayMode) {
    std::lock_guard lock(coffee_vpad::mutex);
    if (!arg(c,0) && arg(c,1)<=1) coffee_vpad::gamepad[0].tight=bool(arg(c,1));
}
HLE(vpad, VPADGetAccPlayMode) {
    std::lock_guard lock(coffee_vpad::mutex);
    ret(c,!arg(c,0) && coffee_vpad::gamepad[0].tight);
}
HLE(vpad, VPADResetAccToDefault) {
    if (arg(c,0)) { ret(c,-1); return; }
    std::lock_guard lock(coffee_vpad::mutex);
    coffee_vpad::gamepad[0].acceleration={};
    coffee_vpad::gamepad[0].tight=false;
    coffee_vpad::gamepad[0].calibrate_acc=false;
    coffee_vpad::gamepad[0].acc_bias={};
    coffee_vpad::state.pose.detach();
    coffee_vpad::state.flush();
    ret(c,0);
}
HLE(vpad, VPADStartAccCalibration) {
    std::lock_guard lock(coffee_vpad::mutex);
    if (!arg(c,0)) coffee_vpad::gamepad[0].calibrate_acc=true;
}
HLE(vpad, VPADSetGyroDirectionMag) {
    const float f=c->f[1].ps0;
    std::lock_guard lock(coffee_vpad::mutex);
    if (!arg(c,0) && std::abs(f)<=100.f) coffee_vpad::gamepad[0].direction_gain=f;
}
HLE(vpad, VPADSetGyroMagReviseParam) {
    const float a=c->f[1].ps0, b=c->f[2].ps0;
    std::lock_guard lock(coffee_vpad::mutex);
    if (!arg(c,0) && a>=0 && a<=1 && b>=0 && std::isfinite(b)) coffee_vpad::gamepad[0].magnetic={a,b};
}
HLE(vpad, VPADGetGyroMagReviseParam) {
    if (arg(c,0)) return;
    std::lock_guard lock(coffee_vpad::mutex);
    auto& p=coffee_vpad::gamepad[0].magnetic;
    if (coffee_vpad::writable(arg(c,1),4)) stf32(arg(c,1),p.tolerance);
    if (coffee_vpad::writable(arg(c,2),4)) stf32(arg(c,2),p.sensitivity);
}
HLE(vpad, VPADSetLcdMode) {
    const auto mode=arg(c,1);
    if (arg(c,0) || (mode!=0 && mode!=1 && mode!=255)) { ret(c,-1); return; }
    std::lock_guard lock(coffee_vpad::mutex);
    coffee_vpad::state.lcd=uint8_t(mode);
    ret(c,0);
}
HLE(vpad, VPADGetLcdMode) {
    if (arg(c,0) || !coffee_vpad::writable(arg(c,1),4)) { ret(c,-1); return; }
    std::lock_guard lock(coffee_vpad::mutex);
    st32(arg(c,1),coffee_vpad::state.lcd);
    ret(c,0);
}
HLE(vpad, VPADGetCrossStickEmulationParamsL) { coffee_vpad::cross_params(c,0,false); }
HLE(vpad, VPADGetCrossStickEmulationParamsR) { coffee_vpad::cross_params(c,1,false); }
HLE(vpad, VPADSetCrossStickEmulationParamsL) { coffee_vpad::cross_params(c,0,true); }
HLE(vpad, VPADSetCrossStickEmulationParamsR) { coffee_vpad::cross_params(c,1,true); }
