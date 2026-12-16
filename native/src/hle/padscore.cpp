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

namespace {
constexpr int32_t kWpadErrNone = 0, kWpadErrNoController = -1;
constexpr int32_t kKpadErrNone = 0, kKpadErrNoController = -2;
constexpr uint8_t kDevURCC = 31, kDevNone = 253, kFormatURCC = 22;
std::atomic<uint32_t> callbacks[4]{};
std::atomic<int16_t> platform_angle{0};
std::atomic<uint32_t> previous_hold{0};

bool connected(uint32_t chan) { return chan == 0 && input::pro_controller(); }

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
HLE(padscore, KPADInit) { pad_config::init(); ret(c,0); }
HLE(padscore, KPADInitEx) { pad_config::init(); ret(c,0); }
HLE(padscore, KPADShutdown) { pad_config::shutdown(); ret(c,0); }
#else
HLE(padscore, KPADInitEx) { previous_hold=0; ret(c,0); }
#endif
HLE(padscore, KPADGetMplsWorkSize) { ret(c, 0x5FE0); }
HLE(padscore, KPADSetMplsWorkarea) {}
HLE(padscore, WPADEnableURCC) {}
HLE(padscore, WPADEnableWiiRemote) {}
HLE(padscore, WPADDisconnect) {}
// The Pro Controller motor: cmd 0 stops it, 1 runs it until the game stops it. The Pro
// Controller is only connected while the keyboard/controllers act as one (see connected).
HLE(padscore, WPADControlMotor) {
    uint32_t chan = arg(c, 0), cmd = arg(c, 1);
    if (connected(chan) && input::pro_controller()) {
        TRACE("[pad] WPADControlMotor(%u, %u) -> %s", chan, cmd, cmd ? "rumble" : "stop");
        rumble::pro_motor(chan, cmd != 0);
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
    if (type) st32(type, on ? kDevURCC : kDevNone);
    ret(c, (uint32_t)(on ? kWpadErrNone : kWpadErrNoController));
}

HLE(padscore, KPADReadEx) {
    if (arg(c, 0) == 0) nexo_pad::player_one(!input::pro_controller());
    // (chan, KPADStatus* buf, count, int32* err) -> samples written
    uint32_t chan = arg(c, 0), st = arg(c, 1), count = arg(c, 2), err = arg(c, 3);
    TRACE("[pad] KPADReadEx(%u, %08X, %u) connected=%d", chan, st, count, connected(chan));
    if (!connected(chan) || !st || (int32_t)count <= 0) {
        if (err) st32(err, (uint32_t)(connected(chan) ? kKpadErrNone : kKpadErrNoController));
        ret(c, 0);
        return;
    }
    const input::PadState p = input::read();
    const uint32_t hold = pro_buttons(p.buttons);
    const uint32_t previous = previous_hold.exchange(hold, std::memory_order_relaxed);
    memset(mem::ptr(st), 0, 0xF0);
    st8(st + 0x5C, kDevURCC);
    st8(st + 0x5F, kFormatURCC);
    for (uint32_t slot : {st, st + 0x60}) {
        st32(slot, hold);
        st32(slot + 4, hold & ~previous);
        st32(slot + 8, previous & ~hold);
    }
    stf32(st + 0x6C, p.lx); stf32(st + 0x70, p.ly);
    stf32(st + 0x74, p.rx); stf32(st + 0x78, p.ry);
    st32(st + 0x7C, 1); st32(st + 0x80, 1);
    if (err) st32(err, kKpadErrNone);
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
HLE(padscore, WPADGetSpeakerVolume) { ret(c, 0); }
// The host OS manages controller sleep.
HLE(padscore, WPADResetAutoSleepTimeCount) { ret(c, 0); }
HLE(padscore, WPADSetAutoSleepTime) { ret(c, 0); }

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
    if (last_extension.exchange(active) != int(active) && active)
        if (auto cb = extension_cb[0].load()) guest_call(c, cb, {0, kDevURCC});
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

void set_platform_tilt(float stick) {
    const auto angle = std::lround(std::clamp(stick,-1.f,1.f) * 16384.f);
    platform_angle.store(int16_t(angle), std::memory_order_relaxed);
}
}

#ifdef NEXO_GENERIC
// Expose the emulated Pro Controller only on channel zero. WPAD disconnected
// samples need the packed status prefix, not a full KPADStatus write.

HLE(padscore, WPADInit) { pad_config::initialized = true; ret(c,0); }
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
    if(i<4)format[i]=arg(c,1);
    ret(c,connected(i)?0:uint32_t(-1));
}
HLE(padscore, WPADRead) {
    unsigned i=arg(c,0),out=arg(c,1);
    if(!out)return;
    const bool pro=connected(i);
    std::memset(mem::ptr(out),0,0x2a);
    st8(out+0x28,pro?kDevURCC:kDevNone);
    st8(out+0x29,pro?0:0xff);
    if (pro && format[i]==kFormatURCC) {
        std::memset(mem::ptr(out+0x2a),0,0x40-0x2a);
        const auto p=input::read();
        st32(out+0x2c,pro_buttons(p.buttons));
        auto axis=[](float v){return int16_t(std::clamp(v,-1.f,1.f)*1024.f);};
        st16(out+0x30,axis(p.lx));st16(out+0x32,axis(p.ly));
        st16(out+0x34,axis(p.rx));st16(out+0x36,axis(p.ry));
    }
}
#else
// 0250ECAC in the reference maps to 0250EF20 in this EU combo RPX. The first
// load at 0250EF24 consumes the signed platform angle at offset 0x130.
extern "C" void f_0250EF20_orig(Cpu* c);
extern "C" void f_0250EF20(Cpu* c) {
    static const bool combo = !std::strcmp(g_guest_build_rpx_sha256,
        "1faa7ce3e07de9376a0495f95f32331c910282397e3eb7551bf714a6aba2a285");
    if (combo && c->r[3] && !input::pro_controller())
        st16(c->r[3] + 0x130, uint16_t(platform_angle.load(std::memory_order_relaxed)));
    f_0250EF20_orig(c);
}

#endif
