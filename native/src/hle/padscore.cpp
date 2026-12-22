// SPDX-License-Identifier: MPL-2.0
// Virtual controller channel zero. Derived from OunceWakerHD and
// NSMBU-Recomp d35573d (hle/padscore.cpp, hooks/game_hooks.cpp).
#include "../input.h"
#include "../nexo_pad.h"
#include "../runtime.h"
#include "../rumble.h"
#include "guest_addr.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

namespace {
constexpr int32_t kWpadErrNone = 0, kWpadErrNoController = -1;
constexpr int32_t kKpadErrNone = 0, kKpadErrNoController = -2;
constexpr uint8_t kDevURCC = 31, kDevNone = 253, kFormatURCC = 22;
std::atomic<uint32_t> callbacks[4]{};
std::atomic<uint32_t> previous_hold{0};
std::atomic<bool> motor_enabled{true}, cross_clamp{false};
std::mutex motor_guard;
std::atomic<uint32_t> max_controllers{4};

std::atomic<bool> urcc_enabled{true};
std::atomic<bool> remote_enabled{false};
std::atomic<bool> accept_connection{true}, disconnected{false};
bool virtual_remote(uint32_t chan) {
    // Opt in only when the title enables remotes AND disables Pro input.
    return !chan && !disconnected && remote_enabled && !urcc_enabled && !input::pro_controller();
}
bool connected(uint32_t chan) {
    return chan==0 && !disconnected && ((urcc_enabled && input::pro_controller()) || virtual_remote(chan));
}

// VPAD button bits (input::PadState) -> Pro Controller (URCC) bits
uint32_t pro_buttons(uint32_t v) {
    static const uint32_t map[][2] = {
        {input::kUp, 0x1},     {input::kLeft, 0x2},    {input::kZR, 0x4},     {input::kX, 0x8},
        {input::kA, 0x10},     {input::kY, 0x20},      {input::kB, 0x40},     {input::kZL, 0x80},
        {input::kR, 0x200},    {input::kPlus, 0x400},  {input::kHome, 0x800}, {input::kMinus, 0x1000},
        {input::kL, 0x2000},   {input::kDown, 0x4000}, {input::kRight, 0x8000},
        {input::kStickR, 0x10000}, {input::kStickL, 0x20000},
    };
    uint32_t out = 0;
    for (auto& m : map)
        if (v & m[0]) out |= m[1];
    return out;
}
}  // namespace

#ifdef NEXO_GENERIC
namespace nexo_pad { void service_pro(Cpu* c); }
#include "pad_parameters.inc"
#include "pad_remote.inc"
#include "pad_settings.inc"
#include "pad_session.inc"
#include "pad_documented.inc"
#include "pad_disconnected.inc"
#include "accessories.inc"
HLE(padscore, KPADInit) { pad_config::init(); ret(c,0); }
HLE(padscore, KPADInitEx) { pad_config::init(); ret(c,0); }
HLE(padscore, KPADShutdown) {
    pad_config::shutdown();
    cross_clamp=false; max_controllers=4;
    ret(c,0);
}
HLE(padscore, KPADGetMaxControllers) { ret(c,max_controllers.load()); }
HLE(padscore, KPADGetGameMaxControllers) { ret(c,max_controllers.load()); }
HLE(padscore, KPADSetMaxControllers) {
    const auto count=arg(c,0);
    if (count!=4 && count!=7) { ret(c,~0u); return; }
    max_controllers=count; ret(c,0);
}
HLE(padscore, KPADEnableStickCrossClamp) { cross_clamp=true; }
HLE(padscore, KPADDisableStickCrossClamp) { cross_clamp=false; }
HLE(padscore, WPADEnableMotor) {
    std::lock_guard hold(motor_guard);
    motor_enabled=arg(c,0)!=0;
    if (!motor_enabled) rumble::pro_motor(0,false);
}
HLE(padscore, WPADIsMotorEnabled) { ret(c,motor_enabled.load()); }
#else
HLE(padscore, KPADInitEx) { previous_hold=0; ret(c,0); }
#endif
HLE(padscore, KPADGetMplsWorkSize) { ret(c, 0x5FE0); }
#ifndef NEXO_GENERIC
HLE(padscore, KPADSetMplsWorkarea) {}
#endif
HLE(padscore, WPADEnableURCC) {
    if (!arg(c,0) && connected(0)) rumble::pro_motor(0,false);
    const bool change=urcc_enabled.exchange(bool(arg(c,0)))!=bool(arg(c,0));
    if (arg(c,0) && accept_connection) disconnected=false;
#ifdef NEXO_GENERIC
    if (change) pad_config::reset_device();
#endif
    if (change) previous_hold=0;
}
#ifndef NEXO_GENERIC
HLE(padscore, WPADEnableWiiRemote) {}
#endif
HLE(padscore, WPADDisconnect) {
    if (!connected(arg(c,0))) return;
    std::lock_guard hold(motor_guard);
    rumble::pro_motor(0,false);
    disconnected=true;
#ifdef NEXO_GENERIC
    pad_config::reset_device();
#endif
}
// The Pro Controller motor: cmd 0 stops it, 1 runs it until the game stops it. The Pro
// Controller is only connected while the keyboard/controllers act as one (see connected).
HLE(padscore, WPADControlMotor) {
    uint32_t chan = arg(c, 0), cmd = arg(c, 1);
    if (connected(chan) && input::pro_controller()) {
        TRACE("[pad] WPADControlMotor(%u, %u) -> %s", chan, cmd, cmd ? "rumble" : "stop");
        std::lock_guard hold(motor_guard);
        rumble::pro_motor(chan, motor_enabled && cmd != 0);
    }
    ret(c, (uint32_t)kWpadErrNone);
}
HLE(padscore, WPADGetBatteryLevel) { ret(c, 4); }  // full
HLE(padscore, WPADCanSendStreamData) { ret(c, 0); }
HLE(padscore, WPADSendStreamData) { ret(c, (uint32_t)kWpadErrNoController); }
HLE(padscore, WPADControlSpeaker) { ret(c, (uint32_t)kWpadErrNoController); }

HLE(padscore, WPADProbe) {
    if (arg(c, 0) == 0) nexo_pad::player_one(!input::pro_controller());
    // (chan, uint32* type) -> WPAD error
    uint32_t chan = arg(c, 0), type = arg(c, 1);
    bool on = connected(chan);
    TRACE("[pad] WPADProbe(%u) -> %s", chan, on ? "pro" : "none");
#ifdef NEXO_GENERIC
    if (pad_config::output(type)) st32(type,on ? pad_config::extension(chan) : kDevNone);
#else
    if (type) st32(type, on ? kDevURCC : kDevNone);
#endif
    ret(c, (uint32_t)(on ? kWpadErrNone : kWpadErrNoController));
}

HLE(padscore, KPADReadEx) {
    if (arg(c, 0) == 0) nexo_pad::player_one(!input::pro_controller());
    // (chan, KPADStatus* buf, count, int32* err) -> samples written
    uint32_t chan = arg(c, 0), st = arg(c, 1), count = arg(c, 2), err = arg(c, 3);
    TRACE("[pad] KPADReadEx(%u, %08X, %u) connected=%d", chan, st, count, connected(chan));
#ifdef NEXO_GENERIC
    if (!pad_config::output(err)) err=0;
    if (!pad_config::output(st) || !cafe_sync::mapped(st,0xf0)) st=0;
#endif
    if (!connected(chan) || !st || (int32_t)count <= 0) {
        if (err) st32(err, (uint32_t)(connected(chan) ? kKpadErrNone : kKpadErrNoController));
        ret(c, 0);
        return;
    }
#ifdef NEXO_GENERIC
    if (virtual_remote(chan)) {
        const auto p=pad_config::read_motion(st);
        if (err) st32(err,0);
        pad_config::sample_callback(c,chan,p);
        ret(c,1);
        return;
    }
    input::PadState p = pad_config::centered(input::read());
    if (cross_clamp) {
        const coffee_vpad::Stick stick;
        stick.apply(p.lx,p.ly,true);
        stick.apply(p.rx,p.ry,true);
    }
#endif
#ifndef NEXO_GENERIC
    input::PadState p = input::read();
#endif
    uint32_t hold=pro_buttons(p.buttons), repeat=0;
#ifdef NEXO_GENERIC
    {
        std::lock_guard lock(pad_config::mutex);
        auto& r=pad_config::remote[chan];
        if (r.emulation[0].configured)
            hold |= r.emulation[0].directions(p.lx,p.ly,0x40000,0x80000,0x100000,0x200000);
        if (r.emulation[1].configured)
            hold |= r.emulation[1].directions(p.rx,p.ry,0x400000,0x800000,0x1000000,0x2000000);
        if (r.repeat.pulse) repeat=r.repeat.flag(hold);
    }
#endif
    const uint32_t previous = previous_hold.exchange(hold, std::memory_order_relaxed);
    memset(mem::ptr(st), 0, 0xF0);
    st8(st + 0x5C, kDevURCC);
    st8(st + 0x5F, kFormatURCC);
    for (uint32_t slot : {st, st + 0x60}) {
        st32(slot, hold | repeat);
        st32(slot + 4, hold & ~previous);
        st32(slot + 8, previous & ~hold);
    }
    stf32(st + 0x6C, p.lx); stf32(st + 0x70, p.ly);
    stf32(st + 0x74, p.rx); stf32(st + 0x78, p.ry);
    st32(st + 0x7C, 1); st32(st + 0x80, 1);
    if (err) st32(err, kKpadErrNone);
#ifdef NEXO_GENERIC
    pad_config::sample_callback(c,chan,p);
#endif
    ret(c, 1);
}

#ifdef NEXO_GENERIC
HLE(padscore, KPADRead) {
    auto saved=c->r[6];c->r[6]=0;
    imp_padscore_KPADReadEx(c); c->r[6]=saved;
}
#endif
HLE(padscore, KPADSetSamplingCallback) {
    const uint32_t chan = arg(c, 0);
    ret(c, chan < 4 ? callbacks[chan].exchange(arg(c, 1)) : 0u);
}

// Neither the GamePad nor a Pro Controller has the Wii Remote's IR camera
// or remote speaker. Do not start an audio stream that cannot be consumed.
#ifndef NEXO_GENERIC
HLE(padscore, KPADDisableDPD) { ret(c, 0); }
#endif
HLE(padscore, WENCGetEncodeData) { ret(c, uint32_t(kWpadErrNoController)); }
#ifdef NEXO_GENERIC
HLE(padscore, WPADGetSpeakerVolume) { ret(c,pad_config::speaker_volume.load()); }
#else
HLE(padscore, WPADGetSpeakerVolume) { ret(c, 0); }
#endif
// The host OS manages controller sleep.
#ifdef NEXO_GENERIC
HLE(padscore, WPADResetAutoSleepTimeCount) {
    pad_config::change(c,[](auto& r){r.activity=coffee_vpad::Repeat::Clock::now();});
}
HLE(padscore, WPADSetAutoSleepTime) { pad_config::sleep_minutes=uint8_t(arg(c,0)); }
#else
HLE(padscore, WPADResetAutoSleepTimeCount) { ret(c, 0); }
HLE(padscore, WPADSetAutoSleepTime) { ret(c, 0); }
#endif

namespace nexo_pad {
void service_pro(Cpu* c) {
    // Execute callbacks in the guest polling thread. The host HID thread
    // must never invoke guest code while it holds its sample mutex.
    const uint32_t fn = callbacks[0].load();
    static thread_local bool busy = false;
    if (busy) return;
    busy = true;
    const bool active = connected(0);
#ifdef NEXO_GENERIC
    const int previous = last_pro.exchange(active);
    if (previous != int(active) && (active || previous == 1)) {
        previous_hold = 0;
        if (auto cb = connect_cb[0].load()) guest_call(c, cb, {0, active ? 0u : 0xffffffffu});
    }
    const int ext=active ? pad_config::extension(0) : kDevNone;
    if (last_extension.exchange(ext) != ext && active)
        if (auto cb = extension_cb[0].load()) guest_call(c, cb, {0, uint32_t(ext)});
#endif
#ifdef NEXO_GENERIC
    // A title can poll KPAD, VPAD and a display callback in one frame.
    static std::atomic<int64_t> next_ms{0};
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    auto next = next_ms.load();
    if (fn && active && now >= next && next_ms.compare_exchange_strong(next,now+8))
        guest_call(c,fn,{0});
#else
    if (fn && active) guest_call(c, fn, {0});
#endif
    busy = false;
}

}

#ifdef NEXO_GENERIC
// Expose the emulated Pro Controller only on channel zero. WPAD disconnected
// samples need the packed status prefix, not a full KPADStatus write.

HLE(padscore, WPADInit) { pad_config::init(); ret(c,0); }
HLE(padscore, WPADShutdown) { pad_config::shutdown(); }
HLE(padscore, WPADGetStatus) { ret(c, pad_config::initialized.load()); }
HLE(padscore, WPADSetConnectCallback) {
    pad_config::connection(c);
}
HLE(padscore, WPADSetExtensionCallback) {
    unsigned i = arg(c,0);
    auto old = i < 4 ? extension_cb[i].exchange(arg(c,1)) : 0;
    if (!i && old != arg(c,1)) last_extension = -1;
    ret(c,old);
}
HLE(padscore, WPADSetDataFormat) {
    unsigned i=arg(c,0);
    if (i<4) {
        const auto type=arg(c,1);
        if (virtual_remote(i) && !(type<=9 || type==16)) { ret(c,-4); return; }
        format[i]=type;
    }
    ret(c,connected(i)?0:uint32_t(-1));
}
HLE(padscore, WPADRead) {
    unsigned i=arg(c,0),out=arg(c,1);
    if (virtual_remote(i)) {
        const auto bytes=pad_config::report_size(format[0].load());
        if (!pad_config::output(out) || !cafe_sync::mapped(out,bytes)) return;
        const auto p=pad_config::read_raw(out,bytes);
        pad_config::sample_callback(c,0,p);
        return;
    }
    const bool pro=connected(i);
    const bool full=pro && format[i]==kFormatURCC;
    if (!pad_config::output(out) || !cafe_sync::mapped(out,full?0x40:0x2a)) return;
    std::memset(mem::ptr(out),0,0x2a);
    st8(out+0x28,pro?kDevURCC:kDevNone);
    st8(out+0x29,pro?0:0xff);
    if (full) {
        std::memset(mem::ptr(out+0x2a),0,0x40-0x2a);
        const auto p=pad_config::centered(input::read());
        pad_config::pro_status(out,p);
        pad_config::sample_callback(c,i,p);
    } else if (pro) pad_config::sample_callback(c,i,{});
}
#endif
