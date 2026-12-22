#include "../coffee_launch.h"
// SPDX-License-Identifier: MPL-2.0
// Joy-Con or Pro Controller as one Wii U GamePad. L3 + R3 swaps the displayed
// output. With a visible DRC the right stick moves the cursor and R3 taps
// it. In simultaneous modes hold L3 for the game's right-stick function.
#include <switch.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include "../input.h"
#ifdef NEXO_GENERIC
#include "../automatic.h"
#include "../vpad_state.h"
#include "../coffee_return.h"
#include "../coffee_keyboard.h"
#include "../overlay/hostui.h"
#endif
#include "../input_map.h"
#include "../nexo_pad.h"
#include "../rumble.h"
#include "../runtime.h"
#include "../gfx/switch_renderer.h"
#include "../gfx/deko/pad_viewport.h"
#include "input_switch.h"

namespace mods {
bool mouse_captured() { return false; }  // no mouse camera on the console
void mouse_release() {}
void mouse_init(void*) {}
bool host_key_down(uint16_t) { return false; }
}
namespace input {
namespace {
std::mutex g_mu;
nexo_pad::Sample g_pad;
nexo_pad::Screen g_screen;
nexo_pad::Contact g_contact;
nexo_display::Selection g_selection;

std::atomic<bool> g_pro{false};
nexo_display::Layout startup_layout() {
#ifdef NEXO_GENERIC
    g_pro = (nexo_controller==2);
#endif
    nexo_display::Layout result = nexo_display::Layout::TV;
    auto* file = std::fopen("coffeeport-screen.ini", "rb");
    if(!file)file=std::fopen("nexo-screen.ini","rb"); // read-only legacy fallback
    if(file){
        char bytes[4097];
        const auto count = std::fread(bytes, 1, sizeof(bytes), file);
        const bool ok = !std::ferror(file) && nexo_display::parse({bytes, count}, result);
        std::fclose(file);
#ifdef NEXO_GENERIC
        if(ok && nexo_controller==3)
            g_pro=nexo_display::use_pro({bytes,count});
#endif
        if (!ok) LOG("[input] invalid coffeeport-screen.ini, using TV");
    }
    // A view override must not change the controller selected for this port.
    if(coffee_launch::cfg.layout)return static_cast<nexo_display::Layout>(coffee_launch::cfg.layout-1);
    return result;
}
std::atomic<bool> g_focused{true};
float g_values[input_map::kPadCount] = {};  // the settings overlay's view of the controller (controller_values)
std::function<void(bool, std::u16string)> g_pending;
std::u16string g_initial;
int g_max_len = 0;

std::string utf8(const std::u16string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        uint32_t c = s[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < s.size()) c = 0x10000 + ((c - 0xD800) << 10) + (s[++i] - 0xDC00);
        uint8_t buf[4];
        ssize_t n = encode_utf8(buf, c);
        if (n > 0) out.append((const char*)buf, (size_t)n);
    }
    return out;
}
std::u16string utf16(const char* s) {
    std::u16string out;
    for (;;) {
        uint32_t c;
        ssize_t n = decode_utf8(&c, (const uint8_t*)s);
        if (n <= 0 || !c) break;
        s += n;
        if (c >= 0x10000) {
            c -= 0x10000;
            out.push_back(char16_t(0xD800 + (c >> 10)));
            out.push_back(char16_t(0xDC00 + (c & 0x3FF)));
        } else
            out.push_back(char16_t(c));
    }
    return out;
}

void show_keyboard() {
    std::function<void(bool, std::u16string)> done;
    std::u16string initial;
    int max_len;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_pending) return;
        done = std::move(g_pending);
        g_pending = nullptr;
        initial = g_initial;
        max_len = g_max_len;
    }
    SwkbdConfig kbd;
    bool ok = false;
    std::u16string text;
    if (R_SUCCEEDED(swkbdCreate(&kbd, 0))) {
        swkbdConfigMakePresetDefault(&kbd);
        swkbdConfigSetInitialText(&kbd, utf8(initial).c_str());
        if (max_len > 0) swkbdConfigSetStringLenMax(&kbd, (u32)max_len);
        char out[512] = {};
        ok = R_SUCCEEDED(swkbdShow(&kbd, out, sizeof out));
        swkbdClose(&kbd);
        if (ok) text = utf16(out);
    }
    if (max_len >= 0 && text.size() > (size_t)max_len) text.resize((size_t)max_len);
    done(ok, text);
}
// Pick the most recently active rumble device.
enum Source { kNone = -1, kHandheld = 0, kPlayer1 = 1 };
int g_source = kNone;
bool g_source_used = false;  // the source was chosen by a press, not by the start's default

bool pad_used(const ::PadState& p) {
    // the sticks' emulated directions are left to the stick test
    constexpr u64 kStickDirs = HidNpadButton_StickLLeft | HidNpadButton_StickLUp | HidNpadButton_StickLRight |
                               HidNpadButton_StickLDown | HidNpadButton_StickRLeft | HidNpadButton_StickRUp |
                               HidNpadButton_StickRRight | HidNpadButton_StickRDown;
    if (padGetButtonsDown(&p) & ~kStickDirs) return true;
    constexpr s32 kHalf = JOYSTICK_MAX / 2;
    for (unsigned i = 0; i < 2; i++) {
        const HidAnalogStickState st = padGetStickPos(&p, i);
        if (st.x > kHalf || st.x < -kHalf || st.y > kHalf || st.y < -kHalf) return true;
    }
    return false;
}

void update_source(const ::PadState& hh, const ::PadState& p1) {
    const bool hh_on = padIsConnected(&hh) && (padGetStyleSet(&hh) & HidNpadStyleTag_NpadHandheld);
    const bool p1_on = padIsConnected(&p1) &&
                       (padGetStyleSet(&p1) & (HidNpadStyleTag_NpadFullKey | HidNpadStyleTag_NpadJoyDual));
    int src = g_source;
    if (hh_on && p1_on) {
        const bool hh_used = pad_used(hh), p1_used = pad_used(p1);
        if (hh_used != p1_used) src = hh_used ? kHandheld : kPlayer1, g_source_used = true;
        else if (!g_source_used) src = kPlayer1;
        else if (src == kNone) src = kPlayer1;
    } else
        src = hh_on ? kHandheld : p1_on ? kPlayer1 : kNone;  // the one connected (also the fallback)
    if (src == g_source) return;
    g_source = src;
    if (src != kNone) LOG("[input] controller: %s", src == kHandheld ? "handheld" : "player 1");
}

#ifdef NEXO_GENERIC
// libounce six-axis states use turns/s and g. Only run the active sensor
// when the guest reads a GamePad. No sensor is needed for Pro mode.
struct Sensor {
    HidSixAxisSensorHandle handle{};
    int device=-1;
    uint64_t retry=0, fresh=0;
    void stop() {
        if (device<0) return;
        hidStopSixAxisSensor(handle);
        device=-1;
        std::lock_guard lk(coffee_vpad::mutex);
        coffee_vpad::state.pose.detach();
        coffee_vpad::state.origin={};
        coffee_vpad::state.flush();
    }
    void poll(const ::PadState& p1,bool focused) {
        const uint64_t now=armTicksToNs(armGetSystemTick());
        int id=-1;
        if (focused && !g_pro.load() && coffee_vpad::requested.load()) {
            if (g_source==kHandheld) id=0;
            if (g_source==kPlayer1) {
                const auto style=padGetStyleSet(&p1);
                if (style&HidNpadStyleTag_NpadFullKey) id=1;
                else if (style&HidNpadStyleTag_NpadJoyDual)
                    id=(padGetAttributes(&p1)&HidNpadAttribute_IsRightConnected) ? 3:2;
            }
        }
        if (device!=id) {
            stop();
            if (id<0 || now<retry) return;
            HidSixAxisSensorHandle h[2]{};
            const auto rc=hidGetSixAxisSensorHandles(h,id>=2?2:1,
                id ? HidNpadIdType_No1:HidNpadIdType_Handheld,
                !id ? HidNpadStyleTag_NpadHandheld:
                id==1 ? HidNpadStyleTag_NpadFullKey:HidNpadStyleTag_NpadJoyDual);
            if (R_FAILED(rc) || R_FAILED(hidStartSixAxisSensor(h[id==3]))) {
                if (!retry) LOG("[input] motion unavailable for controller %d",id);
                retry=now+5000000000ull;
                return;
            }
            device=id;
            handle=h[id==3];
            retry=0;
            fresh=now;
            LOG("[input] motion sensor %d active",id);
        }
        if (device<0) return;
        HidSixAxisSensorState data[16]{};
        size_t n=hidGetSixAxisSensorStates(handle,data,16);
        std::lock_guard lk(coffee_vpad::mutex);
        auto& pose=coffee_vpad::state.pose;
        if (now-fresh>100000000ull) pose.detach();
        if (!pose.started && n) n=1;
        for (size_t i=n;i-- > 0;) {
            const auto& s=data[i];
            if (!(s.attributes & HidSixAxisSensorAttribute_IsConnected)) continue;
            const auto& r=s.angular_velocity;
            const auto& a=s.acceleration;
            if (pose.update(s.sampling_number,s.delta_time,{r.x,r.y,r.z},{a.x,a.y,a.z},
                            coffee_vpad::gamepad[0])) fresh=now;
        }
    }
};
Sensor sensor;
#endif

// ---- rumble: what the game asks of its motors (rumble.h) on the active controller's two actuators, on this
// (host) thread: a level is sent when it changes and again every 100 ms while it runs. Still while the
// option is off, the menu is open or the game is not in focus (HOME menu), and when the host loop ends.
struct Rumble {
    bool init = false;
    HidVibrationDeviceHandle handles[3][2];  // handheld, Pro Controller (full key), Joy-Con pair
    bool ok[3] = {};
    int current = -1;  // the device that was sent a level
    float sent = 0;
    u64 sent_at = 0;
};
Rumble g_rumble;

// HD rumble at its neutral frequencies (160 / 320 Hz); kRumbleAmp: the amplitude of the game's full strength
// (1.0 is harsh on the Joy-Con; games mostly stay near half)
constexpr float kRumbleAmp = 0.6f;
void rumble_send(int device, float level) {
    if (device < 0 || !g_rumble.ok[device]) return;
    const float a = level * kRumbleAmp;
    const HidVibrationValue v[2] = {{a, 160.0f, a, 320.0f}, {a, 160.0f, a, 320.0f}};
    hidSendVibrationValues(g_rumble.handles[device], v, 2);
}

void update_rumble(const ::PadState& p1) {
    if (!g_rumble.init) {
        g_rumble.init = true;
        static const struct { HidNpadIdType id; HidNpadStyleTag style; } kDevices[3] = {
            {HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld},
            {HidNpadIdType_No1, HidNpadStyleTag_NpadFullKey},
            {HidNpadIdType_No1, HidNpadStyleTag_NpadJoyDual},
        };
        for (int i = 0; i < 3; i++) {
            const Result rc = hidInitializeVibrationDevices(g_rumble.handles[i], 2, kDevices[i].id, kDevices[i].style);
            g_rumble.ok[i] = R_SUCCEEDED(rc);
            if (!g_rumble.ok[i]) LOG("[rumble] vibration device %d: rc 0x%x", i, rc);
        }
    }
    // the active controller (update_source); for player 1 its own style
    const u32 style = padGetStyleSet(&p1);
    const int device = g_source == kHandheld ? 0
                       : g_source != kPlayer1 ? -1
                       : style & HidNpadStyleTag_NpadFullKey ? 1
                       : style & HidNpadStyleTag_NpadJoyDual ? 2 : -1;
    const u64 now = armTicksToNs(armGetSystemTick());
    static u64 last = 0;
    const u64 window_us = last ? std::clamp<u64>((now - last) / 1000, 1000, 50000) : 5000;  // until the next update
    last = now;
    float level = std::clamp(rumble::host_level(window_us), 0.0f, 1.0f);
    if (!g_focused.load(std::memory_order_relaxed)) level = 0;
    if (device != g_rumble.current) {
        if (g_rumble.sent > 0) rumble_send(g_rumble.current, 0);  // the controller that was put away
        g_rumble.current = device;
        g_rumble.sent = 0;
    }
    if (level == g_rumble.sent && (level == 0 || now - g_rumble.sent_at < 100000000ull)) return;
    if (rumble::log_enabled() && level != g_rumble.sent) LOG("[rumble] host: device %d motor %.2f", device, level);
    rumble_send(device, level);
    g_rumble.sent = level;
    g_rumble.sent_at = now;
}

}  // namespace

void stop_rumble() {
#ifdef NEXO_GENERIC
    sensor.stop();
#endif
    if (g_rumble.sent > 0) rumble_send(g_rumble.current, 0);
    g_rumble.sent = 0;
}
bool has_rumble() { return true; }

void init() {
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    hidInitializeTouchScreen();
    g_selection = nexo_display::Selection(startup_layout());
    gfxsw::set_screen_layout(g_selection.current);
    LOG("[input] layout=%s, L3 + R3 switches view", nexo_display::name(g_selection.current));
    LOG("[input] Switch controller acts as %s", g_pro.load() ? "Pro Controller" : "GamePad");
}

#ifdef NEXO_GENERIC
static bool return_to_library() {
    if (!envHasNextLoad() || !coffee_return::installed()) return false;
    const auto args = coffee_return::resume(nexo_base_path);
    return !args.empty() && appletGetFocusState() == AppletFocusState_InFocus &&
           R_SUCCEEDED(envSetNextLoad(coffee_return::launcher, args.c_str()));
}
#endif

void update() {
    // pad: both together (buttons, sticks); hh and p1 apart, for the controller rumble follows
    static ::PadState pad, hh, p1;
    static const bool initialized = [] {
        padInitializeDefault(&pad);
        padInitialize(&hh, HidNpadIdType_Handheld);
        padInitialize(&p1, HidNpadIdType_No1);
        return true;
    }();
    (void)initialized;
    padUpdate(&pad);
    padUpdate(&hh);
    padUpdate(&p1);
    update_source(hh, p1);
    const bool focused = appletGetFocusState() == AppletFocusState_InFocus;
    g_focused.store(focused, std::memory_order_relaxed);
    update_rumble(p1);
#ifdef NEXO_GENERIC
    sensor.poll(p1,focused);
    if (coffee_keyboard::requested.load()) {
        static const bool setup = [] { hidInitializeKeyboard(); return true; }();
        (void)setup;
        HidKeyboardState kb{};
        if (!focused) coffee_keyboard::sample({},0,false);
        else if (hidGetKeyboardStates(&kb,1)) {
            coffee_keyboard::Bits keys{};
            std::copy_n(kb.keys,keys.size(),keys.begin());
            coffee_keyboard::sample(keys,kb.modifiers,true);
        }
    }
#endif
    u64 held = focused ? padGetButtons(&pad) : 0;
#ifdef NEXO_GENERIC
    if (coffee_return::enabled) {
        static coffee_return::Gesture gesture;
        constexpr u64 chord = HidNpadButton_Plus | HidNpadButton_Minus | HidNpadButton_L | HidNpadButton_R;
        // Never combine partial button sets from two physical controllers.
        const unsigned device = padGetButtons(&hh) == chord ? 1 : padGetButtons(&p1) == chord ? 2 : 0;
        const auto status = gesture.poll(armTicksToNs(armGetSystemTick()), focused, !(held & chord),
            device, [] { return coffee_return::schedule(return_to_library); });
        coffee_return::progress.store(status, std::memory_order_relaxed);
        if (gesture.consumed) held &= ~chord;
        if (status == coffee_return::Status::leaving) {
            LOG("[launch] returning to CoffeePort Launcher");
            hostui::quit();
            return;
        }
    }
#endif
    static const struct { u64 hid; uint32_t vpad; } kMap[] = {
        {HidNpadButton_A, kA},         {HidNpadButton_B, kB},          {HidNpadButton_X, kX},
        {HidNpadButton_Y, kY},         {HidNpadButton_L, kL},          {HidNpadButton_R, kR},
        {HidNpadButton_ZL, kZL},       {HidNpadButton_ZR, kZR},        {HidNpadButton_Plus, kPlus},
        {HidNpadButton_Minus, kMinus}, {HidNpadButton_Up, kUp},        {HidNpadButton_Down, kDown},
        {HidNpadButton_Left, kLeft},   {HidNpadButton_Right, kRight},  {HidNpadButton_StickL, kStickL},
        {HidNpadButton_StickR, kStickR},
    };
    PadState s;
    for (auto& m : kMap)
        if (held & m.hid) s.buttons |= m.vpad;
    const HidAnalogStickState l = padGetStickPos(&pad, 0), r = padGetStickPos(&pad, 1);
    if (focused) {
        s.lx = l.x / (float)JOYSTICK_MAX;
        s.ly = l.y / (float)JOYSTICK_MAX;
        s.rx = r.x / (float)JOYSTICK_MAX;
        s.ry = r.y / (float)JOYSTICK_MAX;
        nexo_pad::deadzone(s.lx, s.ly, .14f);
        nexo_pad::deadzone(s.rx, s.ry, .17f);
    }
    // Raw controller values for host consumers. Individual menu buttons remain available.
    float v[input_map::kPadCount] = {};
    {
        using namespace input_map;
        static const struct { u64 hid; int pad; } kPads[] = {
            {HidNpadButton_A, kPadB},       {HidNpadButton_B, kPadA},           {HidNpadButton_X, kPadY},
            {HidNpadButton_Y, kPadX},       {HidNpadButton_L, kPadLB},          {HidNpadButton_R, kPadRB},
            {HidNpadButton_ZL, kPadLT},     {HidNpadButton_ZR, kPadRT},         {HidNpadButton_Plus, kPadMenu},
            {HidNpadButton_StickL, kPadL3}, {HidNpadButton_StickR, kPadR3},
            {HidNpadButton_Up, kPadDUp},    {HidNpadButton_Down, kPadDDown},    {HidNpadButton_Left, kPadDLeft},
            {HidNpadButton_Right, kPadDRight},
        };
        for (auto& p : kPads)
            if (held & p.hid) v[p.pad] = 1.0f;
        auto axis = [&](float a, int neg, int pos) {
            if (a < 0) v[neg] = -a;
            else v[pos] = a;
        };
        axis(s.lx, kPadLSLeft, kPadLSRight);
        axis(-s.ly, kPadLSUp, kPadLSDown);  // stick up is +y on the Switch
        axis(s.rx, kPadRSLeft, kPadRSRight);
        axis(-s.ry, kPadRSUp, kPadRSDown);
    }
    // The DRC rectangle is published by the renderer only when the image is
    // actually displayed. Letterbox bars and TV fallback frames must not tap.
    const uint64_t now = armTicksToNs(armGetSystemTick());
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!focused) {
            g_pad = {};
#ifdef NEXO_GENERIC
            std::lock_guard lock(coffee_vpad::mutex);
            coffee_vpad::state.reset_input();
#endif
            g_screen = {};
            g_contact.cancel();
        } else {
            if (g_screen.switch_pressed(s.buttons)) {
                gfxsw::set_screen_layout(g_selection.toggle());
                g_contact.cancel();
                g_pad.queued_touch = false;
            }
            const auto view = gfxsw::gamepad_area();
            if (view) {
                HidTouchScreenState ts{};
                if (hidGetTouchScreenStates(&ts, 1)) {
                    if (ts.count > 0) {
                        const auto& t = ts.touches[0];
                        // HID coordinates are logical pixels, independent of render resolution.
                        const bool inside = view.touch(t.x / 1280.f, t.y / 720.f, s.tx, s.ty);
                        s.touch = g_contact.accept(t.finger_id, inside && !g_screen.latched);
                    } else {
                        g_contact.release();
                    }
                }
            } else {
                g_contact.cancel();
                g_pad.queued_touch = false;
            }
            const bool passStick = g_pro.load() || (nexo_display::dual(g_selection.current) && (s.buttons & kStickL));
            g_screen.update(s, bool(view), bool(view), now, passStick);
            g_pad.push(s);
#ifdef NEXO_GENERIC
            if (!g_pro.load()) {
                std::lock_guard lock(coffee_vpad::mutex);
                coffee_vpad::state.push(s);
            }
#endif
        }
        memcpy(g_values, v, sizeof g_values);
    }
    show_keyboard();
}

bool drc_cursor(float& tx, float& ty) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_screen.visible) return false;
    tx = g_screen.x;
    ty = g_screen.y;
    return true;
}
void set_touch(bool, float, float) {}
bool gameplay_focused() { return g_focused.load(std::memory_order_relaxed); }
void set_controller_listener(void (*)(bool)) {}
bool pro_controller() { return g_pro.load(std::memory_order_relaxed); }
void set_pro_controller(bool on) {
    if (on == g_pro.exchange(on)) return;
    release_keys();
    LOG("[input] Virtual player 1: %s", on ? "Pro Controller" : "GamePad");
}
void release_keys() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_pad = {};
#ifdef NEXO_GENERIC
    std::lock_guard lock(coffee_vpad::mutex);
    coffee_vpad::state.reset_input();
#endif
    g_screen = {};
    g_contact.cancel();
    memset(g_values, 0, sizeof g_values);
}
void controller_values(float* v) {
    std::lock_guard<std::mutex> lk(g_mu);
    memcpy(v, g_values, sizeof g_values);
}
void host_controller_values(float* v) { controller_values(v); }
void held_keys(bool* keys) { memset(keys, 0, 256); }

void prompt_text(const std::u16string& initial, int max_len, std::function<void(bool ok, std::u16string text)> done) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_initial = initial;
    g_max_len = max_len;
    g_pending = std::move(done);
}

PadState read() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_pad.consume();
}

bool window_focused() { return gameplay_focused(); }
bool background_controllers() { return false; }
std::vector<ControllerInfo> controllers() { return {}; }
}  // namespace input

#ifdef NEXO_GENERIC
unsigned coffee_vpad::consume(Sample* dest,unsigned count) {
    std::lock_guard host(input::g_mu);
    std::lock_guard guest(mutex);
    return state.read(dest,count,input::g_pad.consume());
}
#endif
