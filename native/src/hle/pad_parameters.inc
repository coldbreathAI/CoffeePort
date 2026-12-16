// SPDX-License-Identifier: MPL-2.0
// Guest-side preferences, using the public devkitPro/wut vpad/input.h,
// padscore/kpad.h and padscore/wpad.h interfaces. The Pro Controller has no
// infrared sensor. GamePad motion is stationary until a host sensor is available.
#include "coreinit_generic_range.inc"
#include "../vpad_state.h"

namespace {
std::atomic<uint32_t> connect_cb[4]{}, extension_cb[4]{}, format[4]{};
std::atomic<int> last_pro{-1}, last_extension{-1};
}
namespace pad_config {
std::atomic<bool> initialized{false};
using coffee_vpad::mutex;
using coffee_vpad::Pair;
using coffee_vpad::Motion;
using coffee_vpad::gamepad;
struct Remote {
    Pair position, acceleration, distance;
    bool request_ir = false;
};
Remote remote[4];

void init() {
    previous_hold = 0;
    initialized = true;
}

void reset() {
    previous_hold = 0;
    if (connected(0)) rumble::pro_motor(0, false);
}

void shutdown() {
    initialized = false;
    reset();
    for (unsigned i = 0; i < 4; ++i) {
        callbacks[i] = connect_cb[i] = extension_cb[i] = format[i] = 0;
    }
    last_pro = last_extension = -1;
    std::lock_guard lock(mutex);
    for (auto& r : remote) r = Remote{};
}

void connection(Cpu* c) {
    const auto i = arg(c, 0), current = arg(c, 1);
    const auto previous = i < 4 ? connect_cb[i].exchange(current) : 0;
    if (!i && previous != current) last_pro = -1;
    ret(c, previous);
}

bool output(uint32_t p) {
    return !(p & 3) && cafe_sync::mapped(p, 4) &&
           (p < mem::kRuntimeEnd ? p >= mem::kMem2Start : p >= mem::kFgBucket);
}

float parameter(Cpu* c, unsigned i, float old) {
    const float val = float(c->f[i + 1].ps0);
    return std::isfinite(val) ? val : old;
}

void save(uint32_t p, float value) {
    if (output(p)) stf32(p, value);
}

template<class T, size_t N>
void params(Cpu* c, T (&channels)[N], Pair T::*member, bool write) {
    const auto index = arg(c, 0);
    if (index >= N) return;
    std::lock_guard lock(mutex);
    auto& p = channels[index].*member;
    if (write) {
        p.tolerance = std::max(0.f, parameter(c, 0, p.tolerance));
        p.sensitivity = std::clamp(parameter(c, 1, p.sensitivity), 0.f, 1.f);
    } else {
        save(arg(c, 1), p.tolerance);
        save(arg(c, 2), p.sensitivity);
    }
}

template<class F> void update(Cpu* c, F operation) {
    const auto index = arg(c, 0);
    if (index >= 2) return;
    std::lock_guard lock(mutex);
    operation(gamepad[index]);
}
void ir(Cpu* c, bool enable) {
    std::lock_guard lock(mutex);
    const auto index = arg(c, 0);
    if (index < 4) remote[index].request_ir = enable;
    // Do not fabricate a valid IR coordinate for an emulated Pro Controller.
}
} // namespace pad_config

HLE(padscore, KPADSetConnectCallback) { pad_config::connection(c); }
HLE(padscore, KPADReset) { pad_config::reset(); }
HLE(padscore, KPADEnableDPD) { pad_config::ir(c, true); }
HLE(padscore, KPADDisableDPD) { pad_config::ir(c, false); }

#define REMOTE_PAIR(Name, field) \
    HLE(padscore, KPADSet##Name##Param) { \
        pad_config::params(c, pad_config::remote, &pad_config::Remote::field, true); \
    } \
    HLE(padscore, KPADGet##Name##Param) { \
        pad_config::params(c, pad_config::remote, &pad_config::Remote::field, false); \
    }
REMOTE_PAIR(Pos, position)
REMOTE_PAIR(Acc, acceleration)
REMOTE_PAIR(Dist, distance)
#undef REMOTE_PAIR

HLE(vpad, VPADSetAccParam) {
    pad_config::params(c, pad_config::gamepad, &pad_config::Motion::acceleration, true);
}
HLE(vpad, VPADGetAccParam) {
    pad_config::params(c, pad_config::gamepad, &pad_config::Motion::acceleration, false);
}

#define GYRO_FLAG(Name, field) \
    HLE(vpad, VPADEnableGyro##Name) { \
        pad_config::update(c, [](auto& m) { m.field = true; }); \
    } \
    HLE(vpad, VPADDisableGyro##Name) { \
        pad_config::update(c, [](auto& m) { m.field = false; }); \
    } \
    HLE(vpad, VPADIsEnableGyro##Name) { \
        bool value = false; \
        pad_config::update(c, [&](auto& m) { value = m.field; }); \
        ret(c, value); \
    }
GYRO_FLAG(ZeroPlay, zero_play)
GYRO_FLAG(DirRevise, direction)
GYRO_FLAG(AccRevise, gravity)
#undef GYRO_FLAG

HLE(vpad, VPADSetGyroZeroDriftMode) {
    pad_config::update(c, [&](auto& m) { if (arg(c, 1) <= 3) m.drift = arg(c, 1); });
}
HLE(vpad, VPADInitGyroZeroDriftMode) {
    pad_config::update(c, [](auto& m) { m.drift = 1; });
}
HLE(vpad, VPADGetGyroZeroDriftMode) {
    pad_config::update(c, [&](auto& m) {
        if (pad_config::output(arg(c, 1))) st32(arg(c, 1), m.drift);
    });
}
HLE(vpad, VPADIsEnableGyroZeroDrift) {
    bool enabled = false;
    pad_config::update(c, [&](auto& m) { enabled = m.drift != 3; });
    ret(c, enabled);
}
HLE(vpad, VPADSetGyroMagnification) {
    pad_config::update(c, [&](auto& m) {
        for (int i = 0; i < 3; ++i) m.gain[i] = pad_config::parameter(c, i, m.gain[i]);
    });
}
HLE(vpad, VPADSetGyroAccReviseParam) {
    pad_config::update(c, [&](auto& m) {
        auto& p = m.correction;
        p.tolerance = std::clamp(pad_config::parameter(c, 0, p.tolerance), 0.f, 1.f);
        p.sensitivity = std::max(0.f, pad_config::parameter(c, 1, p.sensitivity));
    });
}
HLE(vpad, VPADGetGyroAccReviseParam) {
    pad_config::params(c, pad_config::gamepad, &pad_config::Motion::correction, false);
}
HLE(vpad, VPADInitGyroAccReviseParam) {
    pad_config::update(c, [](auto& m) { m.correction = pad_config::Motion{}.correction; });
}
HLE(vpad, VPADSetGyroZeroPlayParam) {
    pad_config::update(c, [&](auto& m) {
        m.zero_radius = std::max(0.f, pad_config::parameter(c, 0, m.zero_radius));
    });
}
HLE(vpad, VPADGetGyroZeroPlayParam) {
    pad_config::update(c, [&](auto& m) { pad_config::save(arg(c, 1), m.zero_radius); });
}
HLE(vpad, VPADInitGyroZeroPlayParam) {
    pad_config::update(c, [](auto& m) { m.zero_radius = 0.f; });
}
HLE(vpad, VPADSetGyroDirReviseParam) {
    pad_config::update(c, [&](auto& m) {
        m.direction_weight = std::clamp(pad_config::parameter(c, 0, m.direction_weight), 0.f, 1.f);
    });
}
HLE(vpad, VPADGetGyroDirReviseParam) {
    pad_config::update(c, [&](auto& m) { pad_config::save(arg(c, 1), m.direction_weight); });
}
HLE(vpad, VPADInitGyroDirReviseParam) {
    pad_config::update(c, [](auto& m) { m.direction_weight = 0.f; });
}
