// SPDX-License-Identifier: MPL-2.0
// Virtual controller requests. The guest ABI follows devkitPro/wut's
// padscore/wpad.h. No device pairing or reads of a physical remote.
extern "C" const unsigned long long nexo_title_id;
namespace idle_policy {
extern std::mutex lock;
uint32_t activity(uint32_t state,uint32_t type,uint32_t index);
}
namespace pad_config {
// The Wiimote's writable user area starts at 0x2a and ends before the two
// profile slots. See https://www.wiibrew.org/wiki/Wiimote#EEPROM_Memory
// The entire device image is private to this process and expires on shutdown.
constexpr unsigned user_base=0x2a, header_size=0x38, data_base=user_base+2*header_size;
constexpr unsigned profile_base=0xfca;
static uint8_t bytes[0x1700]{};
static uint32_t guest_title, guest_code;
static uint32_t identifier() {
    // A title-scoped virtual identifier. The runtime has no disc header.
    return uint32_t(nexo_title_id);
}
void clear_session() {
    std::memset(bytes,0,sizeof bytes);
    if (guest_title) std::memset(mem::ptr(guest_title),0,34);
}
void note(uint32_t state,uint32_t type,uint32_t index) {
    if (!im_ready) return;
    std::lock_guard guard(idle_policy::lock);
    idle_policy::activity(state,type,index);
}
bool callback(uint32_t address) {
    return !address || (!(address&3) && dispatch::lookup(address));
}
static uint8_t sum(const uint8_t* p) {
    uint8_t value=0x55;
    for (unsigned i=0;i<0x2f;++i) value+=p[i];
    return value;
}
static const uint8_t* header() {
    for (unsigned i=0;i<2;++i) {
        const auto* p=bytes+user_base+i*header_size;
        if (p[0x2f]==sum(p)) return p;
    }
    return nullptr;
}
static uint32_t code(const uint8_t* p) {
    return uint32_t(p[42])<<24 | uint32_t(p[43])<<16 | uint32_t(p[44])<<8 | p[45];
}
static void commit(const Remote& r) {
    auto* p=bytes+user_base;
    const auto now=timebase::guest_now();
    std::memset(p,0,header_size);
    for (int i=0;i<8;i++) p[i]=uint8_t(now>>(56-8*i));
    for (int i=0;i<17;i++) {
        p[8+2*i]=uint8_t(r.pending_title[i]>>8);
        p[9+2*i]=uint8_t(r.pending_title[i]);
    }
    for (int i=0;i<4;i++) p[42+i]=uint8_t(identifier()>>(24-8*i));
    p[46]=0x80;
    p[47]=sum(p);
    std::memcpy(p+header_size,p,header_size);
}
void transfer(Cpu* c,bool write,bool game) {
    const auto chan=arg(c,0),ptr=arg(c,1),len=arg(c,2),offset=arg(c,3),cb=arg(c,4);
    if (!connected(chan)) { ret(c,-1); return; }
    if (!virtual_remote(chan)) { ret(c,-4); return; }
    const auto max=game ? profile_base-data_base : uint32_t(sizeof bytes);
    if (!len || offset>=max || len>max-offset || !callback(cb) ||
        (write ? !cafe_sync::mapped(ptr,len) : !destination(ptr,len))) {
        ret(c,-4);
        return;
    }
    {
        std::lock_guard guard(mutex);
        auto* location=bytes+offset+(game ? data_base : 0);
        if (write) {
            std::memcpy(location,mem::ptr(ptr),len);
            if (game) commit(remote[chan]);
        } else {
            if (game) {
                const auto* h=header();
                if (!h) { ret(c,-6); return; }
                if (code(h)!=identifier() || h[46]!=0x80) { ret(c,-5); return; }
            }
            std::memcpy(mem::ptr(ptr),location,len);
        }
    }
    finish(c,cb,0);
    ret(c,0);
}
void metadata(Cpu* c,bool title) {
    const auto chan=arg(c,0),dst=arg(c,1);
    if (!connected(chan)) { ret(c,-1); return; }
    if (!virtual_remote(chan) || !output(dst) ||
        (!title && ((dst&7) || !destination(dst,8)))) { ret(c,-4); return; }
    std::lock_guard guard(mutex);
    const auto* h=header();
    if (!h) { ret(c,-4); return; }
    if (title) {
        if (!guest_title) guest_title=mem::runtime_alloc(34,4);
        std::memcpy(mem::ptr(guest_title),h+8,32);
        st16(guest_title+32,0);
        st32(dst,guest_title);
    } else std::memcpy(mem::ptr(dst),h,8);
    ret(c,0);
}
void info(Cpu* c,bool async) {
    const auto chan=arg(c,0),p=arg(c,1),cb=async ? arg(c,2) : 0;
    if (!connected(chan)) { ret(c,-2); return; }
    if (!output(p) || !destination(p,0x18) || !callback(cb)) { ret(c,-4); return; }
    {
        std::lock_guard guard(mutex);
        const auto& r=remote[chan];
        std::memset(mem::ptr(p),0,0x18);
        st32(p,virtual_remote(chan) && r.request_ir);
        st32(p+8,virtual_remote(chan) && (motion_active(chan) || r.dummy));
        st8(p+0x14,4); // virtual battery, matching WPADGetBatteryLevel
        st8(p+0x15,r.led);
    }
    finish(c,cb,0);
    ret(c,0);
}
void control(Cpu* c,bool dpd) {
    const auto chan=arg(c,0),mode=arg(c,1),cb=arg(c,2);
    if (!connected(chan)) { ret(c,-1); return; }
    if (!callback(cb) || (dpd && !virtual_remote(chan))) { ret(c,-4); return; }
    if (dpd ? (mode!=0 && mode!=1 && mode!=3 && mode!=5) : mode>15) {
        ret(c,-8); return;
    }
    {
        std::lock_guard guard(mutex);
        auto& r=remote[chan];
        if (dpd) {
            r.request_ir=bool(mode);
            r.ir_format=uint8_t(mode);
            r.pointing=false;
        } else r.led=uint8_t(mode);
    }
    finish(c,cb,0);
    ret(c,0);
}
} // namespace pad_config
HLE(padscore, WPADReadMemoryAsync) { pad_config::transfer(c,false,false); }
HLE(padscore, WPADWriteMemoryAsync) { pad_config::transfer(c,true,false); }
HLE(padscore, WPADiReadGameData) { pad_config::transfer(c,false,true); }
HLE(padscore, WPADiWriteGameData) { pad_config::transfer(c,true,true); }
HLE(padscore, WPADGetGameDataTimeStamp) { pad_config::metadata(c,false); }
HLE(padscore, WPADGetGameTitleUtf16) { pad_config::metadata(c,true); }
HLE(padscore, WPADiGetGameCode) {
    std::lock_guard guard(pad_config::mutex);
    auto& p=pad_config::guest_code;
    if (!p) p=mem::runtime_alloc(4,4);
    st32(p,pad_config::identifier());
    ret(c,p);
}
HLE(padscore, WPADGetInfo) { pad_config::info(c,false); }
HLE(padscore, WPADGetInfoAsync) { pad_config::info(c,true); }
HLE(padscore, WPADControlLed) { pad_config::control(c,false); }
HLE(padscore, WPADControlDpd) { pad_config::control(c,true); }
HLE(padscore, WPADIsDpdEnabled) {
    std::lock_guard guard(pad_config::mutex);
    ret(c,virtual_remote(arg(c,0)) && pad_config::remote[0].request_ir);
}
HLE(padscore, WPADEnableSensorBar) { imp_padscore_WPADSetSensorBar(c); }
HLE(padscore, WPADEnableWBC) { pad_config::board_enabled=true; }
HLE(padscore, WPADIsEnabledWBC) { ret(c,pad_config::board_enabled.load()); }
HLE(padscore, WPADIsEnableWBC) { ret(c,pad_config::board_enabled.load()); }
// Clearing devices retires the virtual pairing only. Sensor configuration
// and per-remote game data survive. A guest may reconnect explicitly.
HLE(padscore, WPADStartClearDevice) {
    static thread_local bool completing=false;
    if (completing) return;
    {
        std::lock_guard hold(motor_guard);
        if (connected(0) && input::pro_controller()) rumble::pro_motor(0,false);
        disconnected=true;
        pad_config::reset_device();
        last_pro=-1;
    }
    const auto cb=pad_config::clear_callback.load();
    if (cb && pad_config::callback(cb)) {
        struct Guard { bool& active; ~Guard() { active=false; } } guard{completing};
        completing=true;
        guest_call(c,cb,{0});
    }
}
HLE(padscore, WPADSetAcceptConnection) {
    accept_connection=bool(arg(c,0));
    if (accept_connection) disconnected=false;
    else if (!connected(0)) disconnected=true;
    ret(c,1);
}
HLE(padscore, WPADGetAcceptConnection) { ret(c,accept_connection.load()); }
HLE(padscore, WPADAttachDummyExtension) {
    const auto chan=arg(c,0),type=arg(c,1);
    std::lock_guard guard(pad_config::mutex);
    auto& r=pad_config::remote[0];
    if (!virtual_remote(chan) || r.dummy || r.mpls || (type!=1 && type!=2)) { ret(c,0); return; }
    r.dummy=uint8_t(type);
    r.extension_hold=0;
    previous_hold=0;
    ret(c,1);
}
HLE(padscore, WPADDetachDummyExtension) {
    std::lock_guard guard(pad_config::mutex);
    auto& r=pad_config::remote[0];
    if (!virtual_remote(arg(c,0)) || !r.dummy) { ret(c,0); return; }
    r.dummy=0;
    r.extension_hold=0;
    previous_hold=0;
    ret(c,1);
}
HLE(padscore, WPADiIsDummyExtension) {
    std::lock_guard guard(pad_config::mutex);
    ret(c,virtual_remote(arg(c,0)) && pad_config::remote[0].dummy!=0);
}
// The virtual Wii Remote publishes 99 units per g, with a 4 g range.
// A spherical clamp preserves direction. A component clamp preserves axes.
HLE(padscore, WPADClampAcc) {
    const auto p=arg(c,1);
    if (arg(c,0)>=max_controllers || (p&1) || !pad_config::destination(p,8)) return;
    const float x=int16_t(ld16(p+2)),y=int16_t(ld16(p+4)),z=int16_t(ld16(p+6));
    const auto radius=std::hypot(x,y,z);
    const auto gain=arg(c,2) && radius>396.f ? 396.f/radius : 1.f;
    auto store=[&](unsigned off,float v) {
        st16(p+off,uint16_t(std::lround(std::clamp(v*gain,-396.f,396.f))));
    };
    store(2,x); store(4,y); store(6,z);
}
// Virtual Classic Controller shoulders are digital, represented as 0 or
// 255. Normalise analog readings around their midpoint in threshold mode.
HLE(padscore, WPADGetCLTriggerThreshold) {
    const auto l=arg(c,1),r=arg(c,2);
    if (arg(c,0)>=max_controllers || !pad_config::destination(l,1) || !pad_config::destination(r,1)) return;
    st8(l,128); st8(r,128);
}
HLE(padscore, WPADClampTrigger) {
    const auto p=arg(c,1);
    if (arg(c,0)>=max_controllers || !pad_config::destination(p,0x36)) return;
    if (ld8(p+0x28)!=2 && ld8(p+0x28)!=7) return;
    for (unsigned i=0x34;i<=0x35;i++) {
        const auto v=ld8(p+i);
        const auto bit=(i==0x34 ? 0x2000 : 0x200);
        st8(p+i,(ld16(p+0x2a)&bit) ? 255 : arg(c,2) ? (v>=128 ? 255 : 0) : v);
    }
}
HLE(padscore, WPADiGetMplsCalibration) {
    const auto high=arg(c,1),low=arg(c,2);
    std::lock_guard guard(pad_config::mutex);
    if (!pad_config::sensor(arg(c,0)) || !pad_config::output(high) || !pad_config::output(low) ||
        !pad_config::destination(high,28) || !pad_config::destination(low,28)) return;
    // Raw samples already have measured bias removed. The zero and scale
    // are the two reference points of the ADC used in raw_locked().
    for (const auto p:{high,low}) {
        for (unsigned i=0;i<24;i+=8) {
            stf32(p+i,8192.f); stf32(p+i+4,8192.f+440.f*13.768f);
        }
        st32(p+24,p==high ? 2000 : 440);
    }
}
HLE(padscore, WPADiCopyOut) {
    if (!connected(arg(c,0))) return;
    input::PadState sample;
    if (virtual_remote(0)) {
        std::lock_guard guard(pad_config::mutex);
        sample=coffee_vpad::state.latest;
    } else sample=pad_config::centered(input::read());
    pad_config::sample_callback(c,0,sample);
}
HLE(padscore, wpad_im_setup) { pad_config::im_ready=true; }
HLE(padscore, wpad_im_teardown) { pad_config::im_ready=false; }
HLE(padscore, wpad_im_state_active) {
    if (arg(c,0)<max_controllers) pad_config::note(2,0,arg(c,0));
}
HLE(padscore, wpad_im_state_inactive) {
    if (arg(c,0)<max_controllers) pad_config::note(1,0,arg(c,0));
}
HLE(padscore, wpad_im_state_home) { pad_config::note(3,arg(c,0),arg(c,1)); }
HLE(padscore, wpad_im_state_power) { pad_config::note(4,0,0); }
