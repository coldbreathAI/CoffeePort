// SPDX-License-Identifier: MPL-2.0
// Guest-side input configuration. Per-channel settings can be prepared
// before attachment. Hardware presence is reported separately.
namespace pad_config {
template<class F> void change(Cpu* c,F action) {
    auto i=arg(c,0);
    if (i>=4) return;
    std::lock_guard lock(mutex);
    action(remote[i]);
}
void boolean(Cpu* c,bool Remote::*member,int value,bool floating=false) {
    bool result=false;
    change(c,[&](Remote& r) {
        if (value>=0) r.*member = value!=0;
        result=r.*member;
    });
    if (value<0) {
        if (floating) c->f[1].ps0=result ? 1.f : 0.f;
        else ret(c,result);
    }
}
enum class Operation { Read, Set, Reset };
void scalar(Cpu* c,float Remote::*member,Operation op) {
    change(c,[&](Remote& r) {
        auto& f=r.*member;
        if (op==Operation::Read) save(arg(c,1),f);
        else if (op==Operation::Set) f=parameter(c,0,f);
        else f=Remote{}.*member;
    });
}
void axes(Cpu* c,unsigned index,bool set) {
    change(c,[&](Remote& r) {
        auto& p=r.emulation[index];
        if (set) p.set(c->f[1].ps0,c->f[2].ps0,c->f[3].ps0);
        else {
            save(arg(c,1),p.rotation); save(arg(c,2),p.range); save(arg(c,3),p.radius);
        }
    });
}
void basis(Cpu* c,bool reference) {
    const auto p=arg(c,1);
    if (!output(p) || !cafe_sync::mapped(p,36)) return;
    coffee_vpad::Basis b;
    for (unsigned i=0;i<3;i++) {
        const auto row=p+12*i;
        b.axis[i]={float(ldf32(row)),float(ldf32(row+4)),float(ldf32(row+8))};
    }
    if (b.normalize()) change(c,[&](Remote& r){(reference ? r.reference : r.direction)=b;});
}
void triple(Cpu* c,bool gain) {
    change(c,[&](Remote& r) {
        auto& v=gain ? r.magnification : r.angle;
        v={parameter(c,0,v.x),parameter(c,1,v.y),parameter(c,2,v.z)};
    });
}
void pro_status(uint32_t out,const input::PadState& p);
void note(uint32_t state,uint32_t type,uint32_t index);
void sample_callback(Cpu* c,unsigned i,const input::PadState& p) {
    static thread_local bool busy=false;
    if (busy || !connected(i)) return;
    bool activity=false;
    {
        std::lock_guard lock(mutex);
        auto& r=remote[i];
        if (p.buttons!=r.last_buttons || std::hypot(p.lx,p.ly)>.2f || std::hypot(p.rx,p.ry)>.2f) {
            activity=true;
            r.activity=coffee_vpad::Repeat::Clock::now();
            r.last_buttons=p.buttons;
        }
        // Never reuse a guest allocation after the report stride changes.
        if (r.count && format[i]!=r.sample_format) r.count=0;
        if (r.count) {
            r.latest=(r.latest+1)%r.count;
            const auto stride=report_size(r.sample_format);
            const auto dst=r.buffer+r.latest*stride;
            std::memset(mem::ptr(dst),0,stride);
            if (virtual_remote(i)) raw_locked(dst,stride);
            else if (stride==0x40) pro_status(dst,p);
            else st8(dst+0x28,kDevURCC);
        }
    }
    if (activity) note(2,0,i);
    const auto fn=sampling[i].load();
    if (!fn) return;
    busy=true;
    guest_call(c,fn,{i});
    busy=false;
}
void pro_status(uint32_t out,const input::PadState& p) {
    st8(out+0x28,kDevURCC);
    st32(out+0x2c,pro_buttons(p.buttons));
    auto axis=[](float v){return int16_t(std::clamp(v,-1.f,1.f)*1024.f);};
    st16(out+0x30,axis(p.lx)); st16(out+0x32,axis(p.ly));
    st16(out+0x34,axis(p.rx)); st16(out+0x36,axis(p.ry));
}
} // namespace pad_config

HLE(padscore, KPADGetUnifiedWpadStatus) {
    const auto i=arg(c,0), out=arg(c,1);
    if (!arg(c,2) || i>=4 || !pad_config::output(out) || !cafe_sync::mapped(out,0x44)) return;
    // The host retains one raw Pro sample. Never duplicate it into older slots.
    std::memset(mem::ptr(out),0,0x44);
    if (virtual_remote(i)) {
        pad_config::read_raw(out,0x3e);
        const auto ext=ld8(out+0x28);
        st8(out+0x40,ext>=5 ? 16 : 3*ext+2);
    } else if (connected(i)) {
        pad_config::pro_status(out,pad_config::centered(input::read()));
        st8(out+0x40,kFormatURCC);
    } else {
        st8(out+0x28,kDevNone); st8(out+0x29,0xff);
    }
}
HLE(padscore, KPADGetProjectionPos) {
    const auto out=arg(c,0), src=arg(c,1), rect=arg(c,2);
    const float ratio=c->f[1].ps0;
    if (!pad_config::output(out) || !cafe_sync::mapped(out,8) ||
        !cafe_sync::mapped(src,8) || !cafe_sync::mapped(rect,16) ||
        !(ratio>0 && std::isfinite(ratio))) return;
    const float x=ldf32(src), y=ldf32(src+4), l=ldf32(rect), t=ldf32(rect+4);
    const float w=ldf32(rect+8)-l, h=ldf32(rect+12)-t;
    const float px=l+w*.5f*(1+x/ratio), py=t+h*.5f*(1+y);
    if (std::isfinite(px) && std::isfinite(py)) { stf32(out,px); stf32(out+4,py); }
}
HLE(padscore, KPADSetBtnRepeat) {
    pad_config::change(c,[&](auto& r){r.repeat.set(c->f[1].ps0,c->f[2].ps0);});
}
HLE(padscore, KPADSetSensorHeight) { pad_config::scalar(c,&pad_config::Remote::height,pad_config::Operation::Set); }
HLE(padscore, KPADGetSensorHeight) {
    c->f[1].ps0=0;
    pad_config::change(c,[&](auto& r){c->f[1].ps0=r.height;});
}
HLE(padscore, KPADSetControlMplsCallback) { pad_config::change(c,[&](auto& r){r.mpls_callback=arg(c,1);}); }
HLE(padscore, KPADSetControlDpdCallback) { pad_config::change(c,[&](auto& r){r.dpd_callback=arg(c,1);}); }
HLE(padscore, KPADGetDpdDetection) { ret(c,pad_config::dpd_detection.load()); }
HLE(padscore, KPADSetDpdDetection) { pad_config::dpd_detection=uint8_t(arg(c,0)); }
HLE(padscore, KPADSetMplsZeroDriftMode) { pad_config::change(c,[&](auto& r){if (arg(c,1)<=2) r.drift=arg(c,1);}); }
HLE(padscore, KPADGetMplsZeroDriftMode) {
    pad_config::change(c,[&](auto& r){if (pad_config::output(arg(c,1))) st32(arg(c,1),r.drift);});
}
HLE(padscore, KPADInitMplsZeroDriftMode) { pad_config::change(c,[](auto& r){r.drift=1;}); }
HLE(padscore, KPADSetMplsAngle) { pad_config::triple(c,false); }
HLE(padscore, KPADSetMplsMagnification) { pad_config::triple(c,true); }
HLE(padscore, KPADSetMplsDirection) { pad_config::basis(c,false); }
HLE(padscore, KPADSetMplsDirReviseBase) { pad_config::basis(c,true); }
HLE(padscore, KPADSetMplsDirectionMag) { pad_config::scalar(c,&pad_config::Remote::direction_gain,pad_config::Operation::Set); }
namespace pad_config { static auto default_correction() { Remote defaults{}; return defaults.correction; } }
HLE(padscore, KPADInitMplsAccReviseParam) { pad_config::change(c,[](auto& r){r.correction=pad_config::default_correction();}); }
HLE(padscore, KPADResetMpls) {
    pad_config::change(c,[](auto& r){
        r.reference={}; r.direction={}; r.angle={}; r.direction_gain=1; r.magnification={1,1,1};
        r.zero=r.dir_weight=r.dpd_weight=0; r.drift=1; r.correction=pad_config::default_correction();
        r.dir_correct=r.acc_correct=r.dpd_correct=r.zero_play=false;
    });
}
HLE(padscore, WPADSetAutoSamplingBuf) {
    pad_config::change(c,[&](auto& r){
        const auto address=arg(c,1), count=arg(c,2), type=format[arg(c,0)].load();
        const auto stride=pad_config::report_size(type);
        r.buffer=r.count=r.latest=0;
        if (!count || count>UINT32_MAX/stride || !pad_config::output(address) ||
            !cafe_sync::mapped(address,count*stride) || (type!=kFormatURCC && type!=16 && type>9)) return;
        r.buffer=address; r.count=count; r.latest=count-1; r.sample_format=type;
    });
}
HLE(padscore, WPADGetLatestIndexInBuf) {
    uint32_t index=0;
    pad_config::change(c,[&](auto& r){index=r.latest;});
    ret(c,index);
}
HLE(padscore, WPADGetAutoSleepTimeCount) {
    uint32_t elapsed=0;
    if (connected(arg(c,0))) pad_config::change(c,[&](auto& r){
        const auto age=coffee_vpad::Repeat::Clock::now()-r.activity;
        elapsed=uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(age).count());
    });
    ret(c,elapsed);
}
HLE(padscore, WPADIsEnabledURC) { ret(c,urcc_enabled.load()); }
HLE(padscore, WPADSetSensorBar) { pad_config::sensor_request=bool(arg(c,0)); }
HLE(padscore, WPADSetSensorBarPower) { pad_config::sensor_power=bool(arg(c,0)); }
HLE(padscore, WPADSetInactivePeriod) { pad_config::inactive_period=arg(c,0); }
HLE(padscore, KPADSetFSStickClamp) {
    const int low=int8_t(arg(c,0)), high=int8_t(arg(c,1));
    if (low>=0 && low<high) { pad_config::fs_low=low; pad_config::fs_high=high; }
}
HLE(padscore, WPADClampStick) {
    const auto p=arg(c,1), mode=arg(c,2);
    if (!pad_config::output(p) || !cafe_sync::mapped(p,0x2a) || mode>3) return;
    const auto ext=ld8(p+0x28);
    if (ext!=1 && ext!=2 && ext!=kDevURCC) return;
    const bool nunchuk=ext==1;
    const auto offset=ext==2 ? 0x2cu : 0x30u;
    if (!cafe_sync::mapped(p,offset+(nunchuk ? 2 : 8))) return;
    const float limit=nunchuk ? pad_config::fs_high.load() : ext==2 ? 511.f : 1024.f;
    const float dead=(mode&1) ? 0.f : nunchuk ? pad_config::fs_low.load() : limit*.1f;
    if (dead>=limit) return;
    for (unsigned j=0;j<(nunchuk?1u:2u);++j) {
        const auto at=p+offset+4*j;
        float x=nunchuk ? int8_t(ld8(at)) : int16_t(ld16(at));
        float y=nunchuk ? int8_t(ld8(at+1)) : int16_t(ld16(at+2));
        const float radius=mode>=2 ? std::hypot(x,y) :
            std::max({std::abs(x),std::abs(y),(std::abs(x)+std::abs(y))*.70710678f});
        const float factor=radius<=dead ? 0.f : std::min(1.f,(radius-dead)/(limit-dead))*limit/radius;
        const int ax=std::lround(x*factor), ay=std::lround(y*factor);
        if (nunchuk) { st8(at,uint8_t(ax)); st8(at+1,uint8_t(ay)); }
        else { st16(at,uint16_t(ax)); st16(at+2,uint16_t(ay)); }
    }
}
HLE(padscore, WPADSetSamplingCallback) {
    const auto i=arg(c,0);
    ret(c,i<4 ? pad_config::sampling[i].exchange(arg(c,1)) : 0);
}
HLE(padscore, WPADSetSyncDeviceCallback) { ret(c,pad_config::sync_callback.exchange(arg(c,0))); }
HLE(padscore, WPADSetClearDeviceCallback) { ret(c,pad_config::clear_callback.exchange(arg(c,0))); }
HLE(padscore, WPADSetCallbackByKPAD) { pad_config::kpad_callback=bool(arg(c,0)); }
HLE(padscore, WPADIsUsedCallbackByKPAD) { ret(c,pad_config::kpad_callback.load()); }
HLE(padscore, WPADGetDataFormat) { ret(c,arg(c,0)<4 ? format[arg(c,0)].load() : 0); }
HLE(padscore, WPADRestoreReportType) {
    pad_config::change(c,[&](auto& r){format[arg(c,0)]=arg(c,1); r.power_save=bool(arg(c,2));});
}
HLE(padscore, WPADGetRegisteredDevNum) { ret(c,connected(0)); }
HLE(padscore, WPADiShutdown) { pad_config::shutdown(); }
HLE(padscore, KPADSetAccPlayMode) { if (arg(c,1)<=1) pad_config::boolean(c,&pad_config::Remote::tight_acc,arg(c,1)); }
HLE(padscore, KPADGetAccPlayMode) { pad_config::boolean(c,&pad_config::Remote::tight_acc,-1); }
HLE(padscore, KPADSetPosPlayMode) { if (arg(c,1)<=1) pad_config::boolean(c,&pad_config::Remote::tight_pos,arg(c,1)); }
HLE(padscore, KPADGetPosPlayMode) { pad_config::boolean(c,&pad_config::Remote::tight_pos,-1); }
HLE(padscore, KPADSetHoriPlayMode) { if (arg(c,1)<=1) pad_config::boolean(c,&pad_config::Remote::tight_hori,arg(c,1)); }
HLE(padscore, KPADGetHoriPlayMode) { pad_config::boolean(c,&pad_config::Remote::tight_hori,-1); }
HLE(padscore, KPADSetDistPlayMode) { if (arg(c,1)<=1) pad_config::boolean(c,&pad_config::Remote::tight_dist,arg(c,1)); }
HLE(padscore, KPADGetDistPlayMode) { pad_config::boolean(c,&pad_config::Remote::tight_dist,-1); }
HLE(padscore, KPADSetButtonProcMode) { if (arg(c,1)<=1) pad_config::boolean(c,&pad_config::Remote::tight_buttons,arg(c,1)); }
HLE(padscore, KPADGetButtonProcMode) { pad_config::boolean(c,&pad_config::Remote::tight_buttons,-1); }
HLE(padscore, WPADSetPowerSaveMode) { if (arg(c,1)<=1) pad_config::boolean(c,&pad_config::Remote::power_save,arg(c,1)); }
HLE(padscore, WPADGetPowerSaveMode) { pad_config::boolean(c,&pad_config::Remote::power_save,-1); }
HLE(padscore, KPADEnableAimingMode) { pad_config::boolean(c,&pad_config::Remote::aim,1); }
HLE(padscore, KPADDisableAimingMode) { pad_config::boolean(c,&pad_config::Remote::aim,0); }
HLE(padscore, KPADIsEnableAimingMode) { pad_config::boolean(c,&pad_config::Remote::aim,-1); }
HLE(padscore, KPADEnableMplsDirRevise) { pad_config::boolean(c,&pad_config::Remote::dir_correct,1,true); }
HLE(padscore, KPADDisableMplsDirRevise) { pad_config::boolean(c,&pad_config::Remote::dir_correct,0,true); }
HLE(padscore, KPADIsEnableMplsDirRevise) { pad_config::boolean(c,&pad_config::Remote::dir_correct,-1,true); }
HLE(padscore, KPADEnableMplsAccRevise) { pad_config::boolean(c,&pad_config::Remote::acc_correct,1,true); }
HLE(padscore, KPADDisableMplsAccRevise) { pad_config::boolean(c,&pad_config::Remote::acc_correct,0,true); }
HLE(padscore, KPADIsEnableMplsAccRevise) { pad_config::boolean(c,&pad_config::Remote::acc_correct,-1,true); }
HLE(padscore, KPADEnableMplsDpdRevise) { pad_config::boolean(c,&pad_config::Remote::dpd_correct,1,true); }
HLE(padscore, KPADDisableMplsDpdRevise) { pad_config::boolean(c,&pad_config::Remote::dpd_correct,0,true); }
HLE(padscore, KPADIsEnableMplsDpdRevise) { pad_config::boolean(c,&pad_config::Remote::dpd_correct,-1,true); }
HLE(padscore, KPADEnableMplsZeroPlay) { pad_config::boolean(c,&pad_config::Remote::zero_play,1,true); }
HLE(padscore, KPADDisableMplsZeroPlay) { pad_config::boolean(c,&pad_config::Remote::zero_play,0,true); }
HLE(padscore, KPADIsEnableMplsZeroPlay) { pad_config::boolean(c,&pad_config::Remote::zero_play,-1,true); }
HLE(padscore, KPADSetMplsZeroPlayParam) { pad_config::scalar(c,&pad_config::Remote::zero,pad_config::Operation::Set); }
HLE(padscore, KPADGetMplsZeroPlayParam) { pad_config::scalar(c,&pad_config::Remote::zero,pad_config::Operation::Read); }
HLE(padscore, KPADInitMplsZeroPlayParam) { pad_config::scalar(c,&pad_config::Remote::zero,pad_config::Operation::Reset); }
HLE(padscore, KPADSetMplsDirReviseParam) { pad_config::scalar(c,&pad_config::Remote::dir_weight,pad_config::Operation::Set); }
HLE(padscore, KPADGetMplsDirReviseParam) { pad_config::scalar(c,&pad_config::Remote::dir_weight,pad_config::Operation::Read); }
HLE(padscore, KPADInitMplsDirReviseParam) { pad_config::scalar(c,&pad_config::Remote::dir_weight,pad_config::Operation::Reset); }
HLE(padscore, KPADSetMplsDpdReviseParam) { pad_config::scalar(c,&pad_config::Remote::dpd_weight,pad_config::Operation::Set); }
HLE(padscore, KPADGetMplsDpdReviseParam) { pad_config::scalar(c,&pad_config::Remote::dpd_weight,pad_config::Operation::Read); }
HLE(padscore, KPADInitMplsDpdReviseParam) { pad_config::scalar(c,&pad_config::Remote::dpd_weight,pad_config::Operation::Reset); }
HLE(padscore, KPADSetHoriParam) { pad_config::params(c,pad_config::remote,&pad_config::Remote::horizontal,true); }
HLE(padscore, KPADSetMplsAccReviseParam) { pad_config::params(c,pad_config::remote,&pad_config::Remote::correction,true); }
HLE(padscore, KPADSetCrossStickEmulationParamsL) { pad_config::axes(c,0,true); }
HLE(padscore, KPADSetCrossStickEmulationParamsR) { pad_config::axes(c,1,true); }
HLE(padscore, WPADSetSensorBarPosition) { pad_config::sensor_position=uint8_t(arg(c,0)); }
HLE(padscore, WPADSetDpdSensitivity) { pad_config::dpd_sensitivity=uint8_t(arg(c,0)); }
HLE(padscore, WPADSetSpeakerVolume) { pad_config::speaker_volume=uint8_t(arg(c,0)); }
HLE(padscore, KPADGetHoriParam) { pad_config::params(c,pad_config::remote,&pad_config::Remote::horizontal,false); }
HLE(padscore, KPADGetMplsAccReviseParam) { pad_config::params(c,pad_config::remote,&pad_config::Remote::correction,false); }
HLE(padscore, KPADGetCrossStickEmulationParamsL) { pad_config::axes(c,0,false); }
HLE(padscore, KPADGetCrossStickEmulationParamsR) { pad_config::axes(c,1,false); }
HLE(padscore, WPADGetSensorBarPosition) { ret(c,pad_config::sensor_position.load()); }
HLE(padscore, WPADGetDpdSensitivity) { ret(c,pad_config::dpd_sensitivity.load()); }

// Additional raw input operations. Field widths follow devkitPro/wut
// include/padscore/wpad.h, including the packed six-byte WPADVec3D.
namespace pad_config {
bool destination(uint32_t p, uint32_t length) {
    return p>=mem::kMem2Start && (p<mem::kRuntimeEnd || p>=mem::kFgBucket) &&
           cafe_sync::mapped(p,length);
}
bool command_space(uint32_t q, uint32_t requested) {
    if (!output(q) || !cafe_sync::mapped(q,12)) return false;
    const uint32_t head=ld8(q), tail=ld8(q+1), data=ld32(q+4), count=ld32(q+8);
    // The guest ring stores byte indices and no full/empty flag. Keep a
    // slot unused so equal indices always describe an empty queue.
    if (!count || count>256 || head>=count || tail>=count ||
        !destination(data, count*0x30)) return false;
    const auto used=(tail+count-head)%count;
    return requested<count-used;
}
} // namespace pad_config
HLE(padscore, WPADiClearQueue) {
    const auto q=arg(c,0);
    std::lock_guard lock(pad_config::mutex);
    if (!pad_config::output(q) || !cafe_sync::mapped(q,12)) return;
    // Do not clear the guest-owned allocation, capacity or reserved bytes.
    st8(q,0);
    st8(q+1,0);
}
HLE(padscore, WPADiIsAvailableCmdQueue) {
    std::lock_guard lock(pad_config::mutex);
    ret(c,pad_config::command_space(arg(c,0),arg(c,1)));
}
HLE(padscore, WPADGetAccGravityUnit) {
    const auto channel=arg(c,0), out=arg(c,2);
    if (channel>=max_controllers.load() || (out&1) || !pad_config::destination(out,6)) return;
    // Cemu padscore uses a nominal gravity unit of 99 for uncalibrated
    // remotes. This is a scale, not a sensor sample.
    for (unsigned i=0;i<3;++i) st16(out+2*i,99);
}
HLE(padscore, WPADGetCalibratedDPDObject) {
    const auto dst=arg(c,0), src=arg(c,1);
    if (((dst|src)&1) || !pad_config::destination(dst,8) || !cafe_sync::mapped(src,8)) return;
    // Without a physical sensor correction matrix the transform is identity.
    // Preserve the dot ID and pixel count, including invalid dot markers.
    std::memmove(mem::ptr(dst),mem::ptr(src),8);
}
HLE(padscore, KPADSetReviseMode) {
    pad_config::change(c,[&](auto& r){r.revise=bool(arg(c,1));});
}
HLE(padscore, WPADRestoreDpdData) {
    const auto i=arg(c,3);
    if (i>=4) return;
    std::lock_guard lock(pad_config::mutex);
    pad_config::remote[i].request_ir=bool(arg(c,2));
}
HLE(padscore, WPADDisableBluetooth) {
    // Limit this request to the virtual WPAD radio. The host connection
    // and GamePad channel remain under the user's control.
    std::lock_guard lock(motor_guard);
    if (connected(0)) rumble::pro_motor(0,false);
    urcc_enabled=false;
    remote_enabled=false;
    pad_config::reset_device();
}
// wut documents the EEPROM game type as the fixed byte 0x80.
// This query never reads a physical controller identity or game title.
HLE(padscore, WPADiGetGameType) { ret(c,0x80); }
HLE(padscore, WPADSetGameTitleUtf16) {
    // devkitPro/wut padscore/wpad.h specifies 17 UTF-16 code units
    // including the terminator. WPADiWriteGameData commits this staged
    // title to the process-local virtual remote. Shutdown drops the image.
    const auto src=arg(c,0);
    if ((src&1) || !connected(0)) return;
    uint16_t title[17]{};
    for (unsigned i=0;i<16;++i) {
        if (!cafe_sync::mapped(src,2*(i+1))) return;
        title[i]=ld16(src+2*i);
        if (!title[i]) break;
    }
    // A truncated surrogate pair would not be a valid UTF-16 title.
    if (title[15]>=0xd800 && title[15]<=0xdbff) title[15]=0;
    std::lock_guard lock(pad_config::mutex);
    std::copy_n(title,17,pad_config::remote[0].pending_title);
}

// Software tare storage, independent of physical load cell acquisition.
// Caller-supplied offsets are not enough to convert device readings to kg.
HLE(padscore, WBCSetZEROPoint) {
    const auto src=arg(c,0);
    if (arg(c,1)!=4 || (src&7) || !cafe_sync::mapped(src,32)) { ret(c,-4); return; }
    pad_config::BoardZero next;
    for (unsigned i=0;i<4;i++) {
        const double value=ldf64(src+8*i);
        if (!std::isfinite(value)) { ret(c,-4); return; }
        next.offset[i]=value;
    }
    next.set=true;
    std::lock_guard guard(pad_config::mutex);
    pad_config::board_zero=next;
    ret(c,0);
}
HLE(padscore, WBCGetZEROPoint) {
    const auto dst=arg(c,0);
    if (arg(c,1)!=4 || (dst&7) || !pad_config::destination(dst,32)) { ret(c,-4); return; }
    std::lock_guard guard(pad_config::mutex);
    if (!pad_config::board_zero.set) { ret(c,-1); return; }
    for (unsigned i=0;i<4;i++) stf64(dst+8*i,pad_config::board_zero.offset[i]);
    ret(c,0);
}
HLE(padscore, KPADResetWbcZeroPoint) {
    std::lock_guard guard(pad_config::mutex);
    pad_config::board_zero={};
}
