// Host-only test. No physical input devices or game files.
#define NEXO_GENERIC 1
#include "../src/hle/padscore.cpp"
#include <cassert>
#include <sys/mman.h>
#include <map>

static auto& functions() {
    static std::map<std::string,PpcFunc> names;
    return names;
}
HleReg::HleReg(const char*, const char* symbol, PpcFunc fn) {
    assert(functions().emplace(symbol, fn).second);
}
bool g_trace_hle = false;
void log_msg(const char*, ...) {}
static bool pro = false, motor = false;
namespace input {
bool pro_controller() { return pro; }
PadState read() { return {.buttons=kA, .rx=.75f}; }
}
namespace nexo_pad { void player_one(bool) {} }
namespace rumble { void pro_motor(uint32_t chan, bool on) { assert(!chan); motor = on; } }

static std::vector<std::vector<uint32_t>> events;
uint32_t guest_call(Cpu* c, uint32_t fn, std::initializer_list<uint32_t> args) {
    events.emplace_back(args);
    events.back().insert(events.back().begin(), fn);
    nexo_pad::service_pro(c); // recursive polling cannot double-notify
    return 0;
}
static Cpu cpu{};
static uint32_t call(const char* name, uint32_t chan = 0, uint32_t a = 0, uint32_t b = 0,
                     float x = 0.f, float y = 0.f, float z = 0.f) {
    cpu.r[3] = chan; cpu.r[4] = a; cpu.r[5] = b; cpu.r[6] = 0;
    cpu.f[1].ps0 = x; cpu.f[2].ps0 = y; cpu.f[3].ps0 = z;
    functions().at(name)(&cpu);
    return cpu.r[3];
}
int main() {
    constexpr uint32_t base = 0x10000000;
    assert(mmap(mem::ptr(base), 4096, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) == mem::ptr(base));
    assert(!call("WPADGetStatus"));
    call("KPADInit");
    assert(call("WPADGetStatus") == 1);
    assert(!call("KPADSetConnectCallback", 0, 5));
    assert(call("WPADSetConnectCallback", 0, 6) == 5);
    assert(!call("KPADSetConnectCallback", 4, 9));
    nexo_pad::service_pro(&cpu);
    assert(events.empty());
    pro = true;
    nexo_pad::service_pro(&cpu);
    call("WPADSetExtensionCallback", 0, 7);
    nexo_pad::service_pro(&cpu);
    nexo_pad::service_pro(&cpu);
    assert((events == std::vector<std::vector<uint32_t>>{{6,0,0},{7,0,31}}));
    for (auto prefix : {"Pos", "Dist", "Acc"}) {
        const auto key = std::string(prefix) + "Param";
        call(("KPADSet"+key).c_str(), 2, 0, 0, .125f, .5f);
        call(("KPADGet"+key).c_str(), 2, base, base+4);
        assert(ldf32(base) == .125f && ldf32(base+4) == .5f);
        call(("KPADGet"+key).c_str(), 1, base, base+4);
        assert(!ldf32(base) && ldf32(base+4) == 1);
    }
    call("KPADEnableDPD");
    assert(pad_config::remote[0].request_ir);
    call("KPADDisableDPD");
    assert(!pad_config::remote[0].request_ir);
    call("WPADControlMotor", 0, 1);
    assert(motor && call("KPADRead", 0, base, 1) == 1 && ld32(base + 4) == 0x10);
    assert(call("KPADRead", 0, base, 1) == 1 && !ld32(base+4));
    call("KPADReset");
    assert(!motor && call("KPADRead", 0, base, 1) == 1 && ld32(base + 4) == 0x10);
    pro = false;
    nexo_pad::service_pro(&cpu);
    assert((events.back() == std::vector<uint32_t>{6,0,0xffffffff}));
    call("KPADShutdown");
    assert(!call("WPADGetStatus"));
    call("WPADInit");
    assert(call("WPADGetStatus"));
    call("WPADShutdown");
    assert(!call("WPADGetStatus"));
    call("VPADSetGyroZeroDriftMode", 0, 3);
    assert(!call("VPADIsEnableGyroZeroDrift") && call("VPADIsEnableGyroZeroDrift", 1));
    call("VPADGetGyroZeroDriftMode", 0, base);
    assert(ld32(base) == 3);
    call("VPADInitGyroZeroDriftMode");
    call("VPADGetGyroZeroDriftMode", 0, base);
    assert(ld32(base) == 1);
    for (auto name : {"ZeroPlay", "AccRevise", "DirRevise"}) {
        const auto key = std::string("Gyro") + name;
        call(("VPADEnable"+key).c_str());
        assert(call(("VPADIsEnable"+key).c_str()));
        call(("VPADDisable"+key).c_str());
        assert(!call(("VPADIsEnable"+key).c_str()));
        call(("VPADSet"+key+"Param").c_str(), 0, 0, 0, .25f, .75f);
        call(("VPADGet"+key+"Param").c_str(), 0, base, base+4);
        assert(ldf32(base) == .25f);
        if (key == "GyroAccRevise") assert(ldf32(base+4) == .75f);
    }
    call("VPADSetGyroMagnification", 0, 0, 0, 1.f, -1.f, 2.f);
    assert(pad_config::gamepad[0].gain[1] == -1.f && pad_config::gamepad[0].gain[2] == 2.f);
    call("VPADSetAccParam", 0, 0, 0, .75f, .25f);
    call("VPADGetAccParam", 0, base, base+4);
    assert(ldf32(base) == .75f && ldf32(base+4) == .25f);
    call("VPADGetAccParam", 0, 0xfffffffe, 0);
    call("KPADGetDistParam", 0xffffffff, 0xfffffffc, 0);
    std::puts("Pad preferences, connection events, reset, IR requests and neutral motion passed");
}
