// SPDX-License-Identifier: MPL-2.0
// Virtual controller 0. Only use samples already published by the GamePad
// host driver. Polling KPAD must not consume VPAD's button transition queue.
// Layouts and units follow devkitPro/wut padscore/{kpad,wpad}.h.
namespace pad_config {
using coffee_vpad::Vec3;
constexpr unsigned calibration_frames=24;
bool sensor(uint32_t channel) {
    return virtual_remote(channel) && coffee_vpad::state.pose.started;
}
bool motion_active(uint32_t channel) {
    return sensor(channel) && remote[0].mpls;
}
bool pointing_enabled() {
    return virtual_remote(0) && remote[0].request_ir &&
        (sensor_request.load() || sensor_power.load() || gamepad[0].sensor_bar);
}
bool point_available() {
    const auto& p=coffee_vpad::state.latest;
    return pointing_enabled() && p.touch && std::isfinite(p.tx) && std::isfinite(p.ty);
}
uint8_t extension_id() {
    return remote[0].mpls==7 ? 7 : remote[0].mpls==5 ? 6 : 5;
}
uint32_t extension(uint32_t channel) {
    if (!virtual_remote(channel)) return kDevURCC;
    std::lock_guard guard(mutex);
    return motion_active(channel) ? extension_id() : remote[0].dummy;
}
void finish(Cpu* c,uint32_t fn,int status,bool start=false) {
    static thread_local bool active=false;
    const auto i=arg(c,0);
    if (!fn || active || i>=4) return;
    struct Guard { bool& flag; ~Guard() { flag=false; } } guard{active};
    active=true;
    if (start) guest_call(c,fn,{i,0});
    guest_call(c,fn,{i,uint32_t(status)});
}
void request_motion(Cpu* c,uint32_t mode,bool low=false) {
    const auto i=arg(c,0);
    if (i>=4) return;
    uint32_t cb=0;
    int status=0;
    {
        std::lock_guard guard(mutex);
        auto& r=remote[i];
        cb=low ? arg(c,2) : r.mpls_callback;
        if (!connected(i)) status=low ? -1 : 1;
        else if (!mode || (!r.dummy && (mode==4 || mode==5 || mode==7) && sensor(i))) {
            r.mpls=mode;
            r.extension_hold=0;
            r.have_angle=false;
            r.calibration=-1;
            r.calibrated=false;
            r.bias={};
            status=low ? 0 : 1;
        } else status=low ? -4 : mode==7 ? -3 : mode==5 ? -2 : -1;
    }
    finish(c,cb,status,!low);
}
void reset_device() {
    std::lock_guard guard(mutex);
    auto& r=remote[0];
    r.origin={};
    r.mpls=r.extension_hold=r.dummy=0;
    r.calibrated=r.have_angle=r.pointing=false;
    r.pointer_center=0;
    r.calibration=-1;
    r.bias={};
    r.count=0;
    r.repeat.buttons=0;
    previous_hold=0;
    last_extension=-1;
    if (virtual_remote(0)) coffee_vpad::requested=true;
}
input::PadState centered(input::PadState p) {
    std::lock_guard guard(mutex);
    const auto& r=remote[0];
    if (!r.calibrated) return p;
    auto adjust=[](float v,float offset) {
        return std::clamp((v-offset)/(1.f-(v>offset ? offset : -offset)),-1.f,1.f);
    };
    p.lx=adjust(p.lx,r.origin.lx); p.ly=adjust(p.ly,r.origin.ly);
    p.rx=adjust(p.rx,r.origin.rx); p.ry=adjust(p.ry,r.origin.ry);
    return p;
}
uint16_t buttons(uint32_t raw) {
    static constexpr uint32_t map[][2]={
        {input::kLeft,1}, {input::kRight,2}, {input::kDown,4}, {input::kUp,8},
        {input::kPlus,0x10}, {input::kX,0x100}, {input::kY,0x200},
        {input::kB,0x400}, {input::kA,0x800}, {input::kMinus,0x1000},
        {input::kHome,0x8000},
    };
    uint16_t bits=0;
    for (auto& pair:map) if (raw & pair[0]) bits|=pair[1];
    if (remote[0].mpls==5 || remote[0].dummy==1) {
        if (raw & input::kZL) bits|=0x2000;
        if (raw & input::kL) bits|=0x4000;
    }
    return bits;
}
void vec(uint32_t at, Vec3 v) {
    stf32(at,v.x); stf32(at+4,v.y); stf32(at+8,v.z);
}
void calibrate(Remote& r,const coffee_vpad::Pose& pose) {
    if (r.calibration<=0 || pose.last==r.calibration_sample) return;
    r.calibration_sample=pose.last;
    const auto& m=pose.value;
    if (m.gyro.length()>.025f || std::abs(m.acc_magnitude-1.f)>.15f) {
        r.sum={};
        r.calibration=calibration_frames;
        return;
    }
    r.sum=r.sum+m.gyro;
    if (!--r.calibration) {
        r.bias=r.sum*(1.f/calibration_frames);
        r.calibrated=true;
    }
}
input::PadState read_motion(uint32_t out) {
    coffee_vpad::requested=true;
    std::lock_guard guard(mutex);
    auto& r=remote[0];
    const auto& pose=coffee_vpad::state.pose;
    const auto& p=coffee_vpad::state.latest;
    const auto hold=buttons(p.buttons);
    const auto prior=previous_hold.exchange(hold);
    std::memset(mem::ptr(out),0,0xf0);
    st32(out,hold | r.repeat.flag(hold));
    st32(out+4,hold&~prior);
    st32(out+8,prior&~hold);
    const bool active=motion_active(0);
    st8(out+0x5c,active ? extension_id() : r.dummy);
    st8(out+0x5f,active ? 16 : 3*r.dummy+(pointing_enabled() ? 2 : pose.started ? 1 : 0));
    if (point_available()) {
        // A live touch supplies a virtual pointer. No touch means no IR fix.
        const float x=std::clamp(2*p.tx-1-r.pointer_center,-1.f,1.f);
        const float y=std::clamp(2*p.ty-1,-1.f,1.f);
        const float dx=r.pointing ? x-r.pointer_x : 0;
        const float dy=r.pointing ? y-r.pointer_y : 0;
        stf32(out+0x20,x); stf32(out+0x24,y);
        stf32(out+0x28,dx); stf32(out+0x2c,dy);
        stf32(out+0x30,std::hypot(dx,dy));
        stf32(out+0x34,1.f);
        st8(out+0x5e,1);
        r.pointer_x=x; r.pointer_y=y; r.pointing=true;
    } else r.pointing=false;
    const auto& m=pose.value;
    if (!pose.started) {
        r.have_angle=false;
        r.calibration=-1;
        r.calibrated=false;
        r.bias={};
    } else {
        vec(out+0x0c,m.acc);
        stf32(out+0x18,m.acc_magnitude);
        stf32(out+0x1c,m.acc_variation);
        stf32(out+0x54,m.acc_xy[0]);
        stf32(out+0x58,m.acc_xy[1]);
    }
    // The guest requests passthrough explicitly. Use the existing host
    // sticks and digital shoulders, without allocating an extra channel.
    if (r.dummy || (active && (r.mpls==5 || r.mpls==7))) {
        const bool nunchuk=r.mpls==5 || r.dummy==1;
        const auto ext=nunchuk ? (hold&0x6000u) : (pro_buttons(p.buttons)&0xffffu);
        const auto at=out+(nunchuk ? 0x7c : 0x60);
        st32(at,ext);
        st32(at+4,ext&~r.extension_hold);
        st32(at+8,r.extension_hold&~ext);
        r.extension_hold=ext;
        if (nunchuk) {
            stf32(out+0x60,p.lx); stf32(out+0x64,p.ly);
            if (pose.started) {
                vec(out+0x68,m.acc);
                stf32(out+0x74,m.acc_magnitude); stf32(out+0x78,m.acc_variation);
            }
        } else {
            stf32(out+0x6c,p.lx); stf32(out+0x70,p.ly);
            stf32(out+0x74,p.rx); stf32(out+0x78,p.ry);
            stf32(out+0x7c,(p.buttons&input::kL) ? 1.f : 0.f);
            stf32(out+0x80,(p.buttons&input::kR) ? 1.f : 0.f);
        }
    }
    if (!active) return p;
    calibrate(r,pose);
    if (!mpls_workspace) return p;
    const auto limit=[](float x){return std::clamp(x,-100.f,100.f);};
    auto scale=[&](Vec3 v) {
        return Vec3{v.x*limit(r.magnification.x),v.y*limit(r.magnification.y),
                    v.z*limit(r.magnification.z)};
    };
    Vec3 speed=scale(m.gyro-r.bias);
    const bool dead=r.zero_play && speed.length()<r.zero;
    if (dead) speed={};
    if (r.have_angle && !dead) {
        const auto delta=scale(m.angle-r.prior_angle);
        r.angle=r.angle+delta;
        r.direction.rotate(delta*(coffee_vpad::tau*limit(r.direction_gain)));
    }
    r.prior_angle=m.angle;
    r.have_angle=true;
    vec(out+0xb0,speed);
    vec(out+0xbc,r.angle);
    for (int i=0;i<3;i++) vec(out+0xc8+12*i,r.direction.axis[i]);
    return p;
}
uint32_t report_size(uint32_t type) {
    return type==kFormatURCC ? 0x40 : type==16 ? 0x3e : type==9 ? 0x5a :
           type>=6 && type<=8 ? 0x36 : type>=3 && type<=5 ? 0x32 : 0x2a;
}
// Caller holds the input lock. Each output is bounded by the selected
// WPAD format, including the 0x2a-byte common prefix.
void raw_locked(uint32_t out,uint32_t bytes) {
    const auto& s=coffee_vpad::state;
    const auto& p=s.latest;
    std::memset(mem::ptr(out),0,bytes);
    st16(out,buttons(p.buttons));
    if (s.pose.started) {
        const auto g=s.pose.value.acc;
        auto raw=[](float v){return uint16_t(std::lround(99*std::clamp(v,-4.f,4.f)));};
        st16(out+2,raw(g.x)); st16(out+4,raw(g.y)); st16(out+6,raw(g.z));
    }
    if (point_available()) {
        const int x=std::lround(std::clamp(p.tx,0.f,1.f)*959)+32;
        const int y=std::lround(std::clamp(p.ty,0.f,1.f)*767);
        for (int i=0;i<2;++i) {
            const auto dot=out+8+8*i;
            st16(dot,x+(i ? 31 : -31)); st16(dot+2,y);
            st16(dot+4,1); st8(dot+6,i);
            if (bytes==0x5a) {
                const auto bounds=out+0x2a+12*i;
                st16(bounds,ld16(dot)); st16(bounds+2,y);
                st16(bounds+4,ld16(dot)); st16(bounds+6,y);
                st16(bounds+8,1); st8(bounds+10,1);
            }
        }
    }
    const bool enabled=motion_active(0);
    const auto dummy=remote[0].dummy;
    st8(out+0x28,enabled ? extension_id() : dummy);
    const bool nunchuk=(bytes==0x32 || bytes==0x3e) && dummy==1;
    const bool classic=(bytes==0x36 || bytes==0x3e) && dummy==2;
    if ((bytes==0x3e && enabled) || nunchuk || classic) {
        // Virtual 14-bit ADC, with a slow range for each axis.
        // https://wiibrew.org/wiki/Motion_Plus (Data Format)
        const auto g=s.pose.value.gyro-remote[0].bias;
        uint8_t flags=0x80;
        if (remote[0].mpls==5 || nunchuk) {
            flags|=0x41;
            std::memcpy(mem::ptr(out+0x2a),mem::ptr(out+2),6);
            auto stick=[](float v){return uint8_t(std::lround(127*std::clamp(v,-1.f,1.f)));};
            st8(out+0x30,stick(p.lx)); st8(out+0x31,stick(p.ly));
        } else if (remote[0].mpls==7 || classic) {
            flags|=0x41;
            auto stick=[](float v){return uint16_t(std::lround(511*std::clamp(v,-1.f,1.f)));};
            st16(out+0x2a,uint16_t(pro_buttons(p.buttons)));
            st16(out+0x2c,stick(p.lx)); st16(out+0x2e,stick(p.ly));
            st16(out+0x30,stick(p.rx)); st16(out+0x32,stick(p.ry));
            st8(out+0x34,(p.buttons&input::kL) ? 255 : 0);
            st8(out+0x35,(p.buttons&input::kR) ? 255 : 0);
        }
        if (!enabled) return;
        auto code=[&](float v,uint8_t bit) {
            const float degrees=v*360.f;
            const bool slow=std::abs(degrees)<=440.f;
            if (slow) flags|=bit;
            const float units=13.768f*(slow ? 1.f : 440.f/2000.f);
            return uint16_t(std::lround(std::clamp(8192+degrees*units,0.f,16383.f)));
        };
        st16(out+0x38,code(g.x,4));
        st16(out+0x3a,code(g.y,8));
        st16(out+0x3c,code(g.z,2));
        st8(out+0x36,flags);
    }
}
input::PadState read_raw(uint32_t out,uint32_t bytes) {
    coffee_vpad::requested=true;
    std::lock_guard guard(mutex);
    raw_locked(out,bytes);
    return coffee_vpad::state.latest;
}
} // namespace pad_config

HLE(padscore, KPADEnableMpls) { pad_config::request_motion(c,arg(c,1)); }
HLE(padscore, KPADDisableMpls) { pad_config::request_motion(c,0); }
HLE(padscore, WPADiControlMpls) { pad_config::request_motion(c,arg(c,1),true); }
HLE(padscore, WPADIsMplsAttached) {
    const auto out=arg(c,1), i=arg(c,0);
    const int status=!connected(i) ? -1 : !pad_config::output(out) ? -4 : 0;
    if (pad_config::output(out)) {
        std::lock_guard guard(pad_config::mutex);
        st32(out,pad_config::sensor(i));
    }
    pad_config::finish(c,arg(c,2),status);
    ret(c,status);
}
HLE(padscore, WPADEnableWiiRemote) {
    if (arg(c,0) && accept_connection) disconnected=false;
    if (remote_enabled.exchange(bool(arg(c,0)))!=bool(arg(c,0)) && !urcc_enabled)
        pad_config::reset_device();
}
HLE(padscore, KPADSetMplsWorkarea) {
    const auto p=arg(c,0);
    std::lock_guard guard(pad_config::mutex);
    pad_config::mpls_workspace=pad_config::output(p) && cafe_sync::mapped(p,0x5fe0) ? p : 0;
    pad_config::remote[0].have_angle=false;
}
HLE(padscore, WPADRecalibrate) {
    const auto i=arg(c,0);
    if (!connected(i)) return;
    const bool pro=!virtual_remote(i);
    const auto p=pro ? input::read() : input::PadState{};
    std::lock_guard guard(pad_config::mutex);
    auto& r=pad_config::remote[i];
    if (pro) {
        // Ignore deflected sticks rather than teaching an extreme as neutral.
        if (!(std::hypot(p.lx,p.ly)<.2f && std::hypot(p.rx,p.ry)<.2f)) return;
        r.origin=p;
        r.calibrated=true;
    } else if (pad_config::motion_active(i)) {
        r.calibration=pad_config::calibration_frames;
        r.sum={};
        r.calibration_sample=coffee_vpad::state.pose.last;
        r.calibrated=false;
    }
}
HLE(padscore, WPADGetCalibrationStatus) {
    std::lock_guard guard(pad_config::mutex);
    ret(c,connected(arg(c,0)) && pad_config::remote[0].calibrated &&
          (!virtual_remote(0) || pad_config::motion_active(0)));
}
HLE(padscore, KPADStartMplsCalibration) {
    std::lock_guard guard(pad_config::mutex);
    if (!pad_config::motion_active(arg(c,0))) return;
    auto& r=pad_config::remote[0];
    r.calibration=pad_config::calibration_frames;
    r.calibration_sample=coffee_vpad::state.pose.last;
    r.sum={};
    r.calibrated=false;
}
HLE(padscore, KPADStopMplsCalibration) {
    std::lock_guard guard(pad_config::mutex);
    if (arg(c,0)) return;
    pad_config::remote[0].calibration=-1;
    pad_config::remote[0].sum={};
}
HLE(padscore, KPADWorkMplsCalibration) {
    std::lock_guard guard(pad_config::mutex);
    const auto n=pad_config::remote[0].calibration;
    c->f[1].ps0=n>=0 && pad_config::motion_active(arg(c,0)) ? double(n)/pad_config::calibration_frames : -1.;
}
HLE(padscore, KPADIsEnableMplsZeroDrift) {
    std::lock_guard guard(pad_config::mutex);
    c->f[1].ps0=pad_config::motion_active(arg(c,0)) ? pad_config::remote[0].bias.length() : -1.;
}
HLE(padscore, KPADGetMplsStatus) {
    std::lock_guard guard(pad_config::mutex);
    ret(c,pad_config::motion_active(arg(c,0)) ? pad_config::remote[0].mpls : 0);
}
HLE(padscore, WPADiGetMplsStatus) {
    std::lock_guard guard(pad_config::mutex);
    ret(c,pad_config::motion_active(0) ? pad_config::remote[0].mpls : 0);
}
HLE(padscore, WPADIsMplsIntegrated) {
    std::lock_guard guard(pad_config::mutex);
    ret(c,connected(arg(c,0)) ? int(pad_config::sensor(arg(c,0))) : -1);
}
HLE(padscore, KPADCalibrateDPD) {
    std::lock_guard guard(pad_config::mutex);
    if (arg(c,0) || !pad_config::point_available()) { ret(c,-1); return; }
    auto& r=pad_config::remote[0];
    r.pointer_center=2*std::clamp(coffee_vpad::state.latest.tx,0.f,1.f)-1;
    r.pointing=false;
    ret(c,2);
}
HLE(padscore, WPADGetDpdFormat) {
    std::lock_guard guard(pad_config::mutex);
    const auto& r=pad_config::remote[0];
    ret(c,virtual_remote(arg(c,0)) && r.request_ir ? r.ir_format : 0);
}
HLE(padscore, WPADGetAddress) {
    // Locally administered guest-only identity. Never read a host MAC.
    const auto i=arg(c,0), p=arg(c,1);
    if (p<mem::kMem2Start || (p>=mem::kRuntimeEnd && p<mem::kFgBucket) ||
        !cafe_sync::mapped(p,6)) return;
    std::memset(mem::ptr(p),0,6);
    if (connected(i)) { st8(p,2); st8(p+5,virtual_remote(i) ? 2 : 1); }
}
