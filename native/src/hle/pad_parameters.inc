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
    Pair position, acceleration, distance, horizontal, correction{.03f,.4f};
    coffee_vpad::CrossStick emulation[2];
    coffee_vpad::Repeat repeat;
    coffee_vpad::Basis reference, direction;
    coffee_vpad::Vec3 angle{}, magnification{1,1,1};
    float height=0, zero=0, dir_weight=0, dpd_weight=0, direction_gain=1;
    uint32_t drift=1, mpls_callback=0, dpd_callback=0;
    bool request_ir=false, aim=false, revise=false, power_save=false;
    uint32_t mpls=0, extension_hold=0;
    uint8_t dummy=0, led=1, ir_format=1;
    bool calibrated=false, have_angle=false, pointing=false;
    input::PadState origin{};
    coffee_vpad::Vec3 bias{}, sum{}, prior_angle{};
    uint64_t calibration_sample=0;
    int calibration=-1;
    float pointer_x=0, pointer_y=0, pointer_center=0;
    uint32_t buffer=0, count=0, latest=0, sample_format=0;
    coffee_vpad::Repeat::Clock::time_point activity=coffee_vpad::Repeat::Clock::now();
    uint32_t last_buttons=0;
    uint16_t pending_title[17]{};
    bool tight_acc=false, tight_pos=false, tight_hori=false, tight_dist=false, tight_buttons=false;
    bool dir_correct=false, acc_correct=false, dpd_correct=false, zero_play=false;
};
Remote remote[4];
uint32_t mpls_workspace=0;
struct BoardZero {
    double offset[4]{};
    bool set=false;
} board_zero;
std::atomic<uint32_t> sampling[4]{}, sync_callback{0}, clear_callback{0};
std::atomic<uint8_t> dpd_detection{0}, dpd_sensitivity{3}, sensor_position{0}, speaker_volume{0};
std::atomic<bool> kpad_callback{false}, sensor_power{false}, sensor_request{false};
std::atomic<uint8_t> sleep_minutes{0};
std::atomic<uint32_t> inactive_period{0};
std::atomic<int> fs_low{15}, fs_high{72};

std::atomic<bool> im_ready{false}, board_enabled{false};
void clear_session();
void init() {
    if (accept_connection) disconnected=false;
    im_ready=true;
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
        callbacks[i] = connect_cb[i] = extension_cb[i] = format[i] = sampling[i] = 0;
    }
    last_pro = last_extension = -1;
    sync_callback = clear_callback = dpd_detection = speaker_volume = sensor_position = 0;
    dpd_sensitivity=3;
    kpad_callback=sensor_power=sensor_request=false;
    sleep_minutes=0; inactive_period=0;
    fs_low=15; fs_high=72;
    urcc_enabled=true;
    remote_enabled=false;
    accept_connection=true;
    disconnected=false;
    im_ready=board_enabled=false;
    std::lock_guard lock(mutex);
    clear_session();
    mpls_workspace=0;
    board_zero={};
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
    const auto index = arg(c, 0);
    if (index>=4) return;
    uint32_t cb;
    {
        std::lock_guard lock(mutex);
        if (remote[index].request_ir == enable) return;
        remote[index].request_ir = enable;
        remote[index].ir_format = 1;
        cb=remote[index].dpd_callback;
    }
    // A disconnected remote finishes the request without producing IR data.
    static thread_local bool busy=false;
    if (cb && !busy) {
        busy=true;
        guest_call(c,cb,{index,0});
        guest_call(c,cb,{index,1});
        busy=false;
    }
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
