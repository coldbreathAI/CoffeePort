#ifdef NEXO_GENERIC
#include "../coffee_metrics.h"
#endif
// SPDX-License-Identifier: MPL-2.0
// Local Cafe OS adaptation for Nexo. The guest formatter and dynamic loader
// derive from OunceWakerHD. No calls into another game's menu or frame hooks.
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include "../runtime.h"
#ifdef NEXO_GENERIC
#include <unordered_set>
#include "recomp_table.h"
#include "../automatic.h"
#include <cstdio>
extern "C" const unsigned long long nexo_title_id;
HLE(coreinit,OSGetTitleID) { ret64(c,nexo_title_id); }
#endif

// ---------------------------------------------------------------- guest printf
// Arguments come either from registers (OSReport: r4.., f1..) or a PPC va_list.
struct GuestArgs {
    Cpu* c = nullptr;
    int gpr = 0, fpr = 0;             // next register index (0-based from r3 / f1)
    uint32_t reg_save = 0, overflow = 0;  // va_list mode when reg_save != 0
    uint32_t next_u32() {
        if (reg_save) {
            if (gpr < 8) return ld32(reg_save + 4 * gpr++);
            uint32_t v = ld32(overflow);
            overflow += 4;
            return v;
        }
        if (gpr < 8) return c->r[3 + gpr++];
        uint32_t v = ld32(overflow);
        overflow += 4;
        return v;
    }
    uint64_t next_u64() {
        if (gpr & 1) gpr++;  // 64-bit values use aligned register pairs
        uint64_t hi = next_u32();
        return hi << 32 | next_u32();
    }
    double next_f64() {
        if (reg_save) {
            if (fpr < 8) return u64_as_f64(ld64(reg_save + 32 + 8 * fpr++));
            overflow = (overflow + 7) & ~7u;
            double v = u64_as_f64(ld64(overflow));
            overflow += 8;
            return v;
        }
        if (fpr < 8) return c->f[1 + fpr++].ps0;
        overflow = (overflow + 7) & ~7u;
        double v = u64_as_f64(ld64(overflow));
        overflow += 8;
        return v;
    }
};

std::string guest_format(const std::string& fmt, GuestArgs& a) {
    std::string out;
    char buf[512];
    for (size_t i = 0; i < fmt.size(); i++) {
        if (fmt[i] != '%') { out += fmt[i]; continue; }
        size_t j = i + 1;
        std::string spec = "%";
        while (j < fmt.size() && strchr("-+ #0123456789.*", fmt[j])) spec += fmt[j++];
        int lcount = 0;
        while (j < fmt.size() && strchr("hlLqjzt", fmt[j])) { if (fmt[j] == 'l' || fmt[j] == 'q' || fmt[j] == 'L') lcount++; j++; }
        if (j >= fmt.size()) break;
        char conv = fmt[j];
        i = j;
        switch (conv) {
        case '%': out += '%'; break;
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'c':
            if (lcount >= 2) snprintf(buf, sizeof buf, (spec + "ll" + conv).c_str(), (long long)a.next_u64());
            else if (conv == 'd' || conv == 'i') snprintf(buf, sizeof buf, (spec + conv).c_str(), (int)a.next_u32());
            else snprintf(buf, sizeof buf, (spec + conv).c_str(), a.next_u32());
            out += buf;
            break;
        case 'p': snprintf(buf, sizeof buf, "0x%08X", a.next_u32()); out += buf; break;
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G':
            snprintf(buf, sizeof buf, (spec + conv).c_str(), a.next_f64());
            out += buf;
            break;
        case 's': {
            uint32_t p = a.next_u32();
            std::string s = p ? mem::read_cstr(p) : "(null)";
            snprintf(buf, sizeof buf, (spec + "s").c_str(), s.c_str());
            out += buf;
            break;
        }
        default: out += spec + conv; break;
        }
    }
    return out;
}

static void report(const std::string& s) {
    std::string t = s;
    while (!t.empty() && (t.back() == '\n' || t.back() == '\r')) t.pop_back();
    LOG("[game] %s", t.c_str());
}

#ifdef NEXO_GENERIC
// Keep UC consistent with the region exposed through MCP. Titles with a mask
// covering several markets use the same area priority as MCP_GetSysProdSettings.
struct LocalSettings { uint32_t language, country; };
static LocalSettings local_settings() {
    if (nexo_region & 0x04) return {5,105};
    if (nexo_region & 0x02) return {1,49};
    if (nexo_region & 0x01) return {0,1};
    if (nexo_region & 0x10) return {6,160};
    if (nexo_region & 0x20) return {7,136};
    if (nexo_region & 0x40) return {11,128};
    return {1,49};
}
#endif
// Explicit language overrides are useful for host tests.
uint32_t console_language() {
    static const uint32_t lang = []() -> uint32_t {
        const char* setting = std::getenv("NEXO_LANGUAGE");
        if (setting && *setting) {
            char* end = nullptr;
            const long v = std::strtol(setting, &end, 10);
            if (!*end && ((v >= 1 && v <= 5) || (v >= 8 && v <= 10))) return uint32_t(v);
        }
#ifdef NEXO_GENERIC
        return local_settings().language;
#else
        return 5; // Spanish
#endif
    }();
    return lang;
}

HLE(coreinit, OSReport) {
    GuestArgs a;
    a.c = c;
    a.gpr = 1;
    a.overflow = c->r[1] + 8;
    report(guest_format(mem::read_cstr(arg(c, 0)), a));
}

HLE(coreinit, OSVReport) {
    uint32_t va = arg(c, 1);
    GuestArgs a;
    a.c = c;
    a.gpr = ld8(va);
    a.fpr = ld8(va + 1);
    a.overflow = ld32(va + 4);
    a.reg_save = ld32(va + 8);
    report(guest_format(mem::read_cstr(arg(c, 0)), a));
}

HLE(coreinit, OSConsoleWrite) {
    report(std::string((const char*)mem::ptr(arg(c, 0)), arg(c, 1)));
}


HLE(coreinit, OSPanic) {
    GuestArgs a;
    a.c = c;
    a.gpr = 3;
    a.overflow = c->r[1] + 8;
    std::string msg = guest_format(mem::read_cstr(arg(c, 2)), a);
    LOG("[game] OSPanic lr=%08X sp=%08X", c->lr, c->r[1]);
    log_flush();
    fatal("OSPanic at %s:%d: %s", mem::read_cstr(arg(c, 0)).c_str(), arg(c, 1), msg.c_str());
}

// ---------------------------------------------------------------- OSDynLoad
static std::mutex g_dyn_mutex;
static std::unordered_map<uint32_t, std::string> g_dyn_modules;
static std::unordered_map<std::string, uint32_t> g_dyn_exports;

#ifdef NEXO_GENERIC
// Called only under g_dyn_mutex. A lookup is not evidence of a call. Keep
// separate budgets so optional probes cannot crowd out resolved symbols.
static void normalize_module(std::string& module) {
    for(char& c : module) if(c >= 'A' && c <= 'Z') c += 'a' - 'A';
    if(module.size() > 4 && module.ends_with(".rpl")) module.resize(module.size() - 4);
}

static void record_lookup(const std::string& key, const std::string& lib, bool data, bool resolved) {
    static std::unordered_set<std::string> seen[2][2];
    auto& group = seen[resolved];
    if (group[0].size() + group[1].size() >= (resolved ? 256u : 128u)) return;
    // Guest strings must fit on one line and contain no paths or log markers.
    if (key.size() > 250 || lib.empty() || lib == "?" || key.size() <= lib.size() + 1 ||
        key.find('.') != lib.size() ||
        key.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.@$?") != std::string::npos)
        return;
    if (group[data].insert(key).second) {
        if(!resolved) coffee_metrics::unresolved(data);
        LOG("[dynload] FindExport(%s, %s) %s", key.c_str(), data ? "data" : "func",
            resolved ? "resolved" : "not implemented");
    }
}
#endif

HLE(coreinit, OSDynLoad_Acquire) {
#ifdef NEXO_GENERIC
    if(!arg(c,0)){ret(c,0xBAD1000Fu);return;}
    if(!arg(c,1)){ret(c,0xBAD10011u);return;}
#endif
    std::string name = mem::read_cstr(arg(c, 0));
#ifdef NEXO_GENERIC
    if(name.empty()){st32(arg(c,1),0);ret(c,0xBAD10012u);return;}
#endif
#ifdef NEXO_GENERIC
    normalize_module(name);
#else
    if (name.size() > 4 && name.substr(name.size() - 4) == ".rpl") name.resize(name.size() - 4);
#endif
    uint32_t h = 0x70000000 | (uint32_t)(std::hash<std::string>()(name) & 0x0FFFFFFF);
    {
        std::lock_guard<std::mutex> lk(g_dyn_mutex);
        g_dyn_modules[h] = name;
    }
    TRACE("[dynload] Acquire(%s) -> %08X", name.c_str(), h);
    st32(arg(c, 1), h);
    ret(c, 0);
}

HLE(coreinit, OSDynLoad_Release) {}
HLE(coreinit, OSDynLoad_SetAllocator) { ret(c, 0); }

HLE(coreinit, OSDynLoad_FindExport) {
    uint32_t h = arg(c, 0), is_data = arg(c, 1), out = arg(c, 3);
#ifdef NEXO_GENERIC
    if (!arg(c,2) || !out) {ret(c,0xFFFFFFFAu);return;}
#endif
    std::string sym = mem::read_cstr(arg(c, 2));
    std::lock_guard<std::mutex> lk(g_dyn_mutex);
    std::string lib = g_dyn_modules.count(h) ? g_dyn_modules[h] : "?";
    std::string key = lib + "." + sym;
#ifdef NEXO_GENERIC
    if(is_data) {
        for(unsigned i=0;i<g_recomp_import_count;++i) {
            const auto &im=g_recomp_imports[i];
            if(im.is_func || sym!=im.name) continue;
            std::string module=im.lib;
            normalize_module(module);
            if(module==lib){
                st32(out,im.addr);ret(c,0);
                record_lookup(key,lib,true,true);
                return;
            }
        }
        st32(out,0);ret(c,0xFFFFFFFAu);
        record_lookup(key,lib,true,false);
        return;
    }
#endif
    auto it = g_dyn_exports.find(key);
    if (it == g_dyn_exports.end()) {
        uint32_t addr = 0;
        if (!is_data) {
            PpcFunc fn = hle_find(lib.c_str(), sym.c_str());
            if (fn) addr = dispatch::register_host(fn, strdup(key.c_str()));
        }
        if (!addr) {
#ifdef NEXO_GENERIC
            record_lookup(key,lib,false,false);
            // Let the caller select its fallback. A manufactured function pointer
            // would claim success and make optional service detection unreliable.
            st32(out,0);ret(c,0xFFFFFFFAu);return;
#else
            LOG("[dynload] FindExport(%s, %s) not implemented", key.c_str(), is_data ? "data" : "func");
            // hand out a stub that logs when called, so the game can still look it up
            static void (*stub)(Cpu*) = [](Cpu* c) { log_msg("[dynload] call to unimplemented dynamic export (lr=%08X)", c->lr); c->r[3] = 0; };
            addr = is_data ? mem::runtime_alloc(0x100) : dispatch::register_host(stub, strdup(key.c_str()));
#endif
        }
        it = g_dyn_exports.emplace(key, addr).first;
#ifdef NEXO_GENERIC
        record_lookup(key,lib,false,true);
#endif
    }
    st32(out, it->second);
    ret(c, 0);
}

// ---------------------------------------------------------------- system info
HLE(coreinit, OSGetSystemInfo) {
    static const uint32_t info = [] {
        const uint32_t info = mem::runtime_alloc(0x20);
        st32(info + 0x00, 248625000);   // bus clock
        st32(info + 0x04, 1243125000);  // core clock
        st64(info + 0x08, 0);           // base time
        st32(info + 0x10, 0);
        return info;
    }();
    ret(c, info);
}

HLE(coreinit, OSGetSharedData) { ret(c, 0); }
HLE(coreinit, OSIsDebuggerPresent) { ret(c, 0); }
HLE(coreinit, OSIsDebuggerInitialized) { ret(c, 0); }
#ifdef NEXO_GENERIC
// Cafe's process-wide permission is independent of the host's HOME handling.
static std::atomic<bool> home_menu_enabled{true};
HLE(coreinit, OSEnableHomeButtonMenu) {
    home_menu_enabled.store(arg(c, 0) != 0, std::memory_order_relaxed);
    ret(c, 1);
}
HLE(coreinit, OSIsHomeButtonMenuEnabled) { ret(c, home_menu_enabled.load(std::memory_order_relaxed)); }
#else
HLE(coreinit, OSEnableHomeButtonMenu) { ret(c, 1); }
#endif
HLE(coreinit, OSSavesDone_ReadyToRelease) {}
HLE(coreinit, IMDisableDim) { ret(c, 0); }
HLE(coreinit, IMEnableDim) { ret(c, 0); }
HLE(coreinit, IMIsDimEnabled) { if (arg(c, 0)) st32(arg(c, 0), 0); ret(c, 0); }
HLE(coreinit, ENVGetEnvironmentVariable) { if (arg(c, 1) && arg(c, 2)) st8(arg(c, 1), 0); ret(c, 1); }
#ifdef NEXO_GENERIC
static uint32_t guest_errno() {
    static thread_local uint32_t addr=mem::runtime_alloc(4);
    return addr;
}
HLE(coreinit, __gh_set_errno) { st32(guest_errno(),arg(c,0)); }
HLE(coreinit, __gh_get_errno) { ret(c,ld32(guest_errno())); }
HLE(coreinit, __gh_errno_ptr) { ret(c,guest_errno()); }
#else
HLE(coreinit, __gh_set_errno) {}
#endif

#ifdef NEXO_GENERIC
// Keep the final marker compatible with the report reader and bypass the
// bounded asynchronous log queue, even when the guest requests _Exit.
static int report_guest_exit(Cpu* c, const char* api) {
    const int status = int(arg(c, 0));
    log_flush();
    std::fprintf(stderr, "[exit] reason=guest api=%s code=%d lr=%08X\n[game] %s(%d)\n",
                 api, status, unsigned(c->lr), api, status);
    std::fflush(stderr);
    coffee_metrics::finish();
    return status;
}
HLE(coreinit, exit) { std::exit(report_guest_exit(c, "exit")); }
HLE(coreinit, _Exit) { std::_Exit(report_guest_exit(c, "_Exit")); }
#else
HLE(coreinit, exit) { LOG("[game] exit(%d)", (int)arg(c, 0)); std::exit((int)arg(c, 0)); }
HLE(coreinit, _Exit) { LOG("[game] _Exit(%d)", (int)arg(c, 0)); std::_Exit((int)arg(c, 0)); }
#endif

// ---------------------------------------------------------------- UC (system settings)
// UCSysConfig entries are 0x54 bytes: name[64], access u32, dataType u32, error s32, dataSize u32, dataPtr u32
HLE(coreinit, UCOpen) { ret(c, 1); }
HLE(coreinit, UCClose) { ret(c, 0); }
HLE(coreinit, UCReadSysConfig) {
    uint32_t count = arg(c, 1), items = arg(c, 2);
    for (uint32_t i = 0; i < count; i++) {
        uint32_t e = items + i * 0x54;
        std::string name = mem::read_cstr(e);
        uint32_t size = ld32(e + 0x4C), data = ld32(e + 0x50);
        uint32_t value = 0;
        if (name == "cafe.language") value = console_language(); 
#ifdef NEXO_GENERIC
        else if (name == "cafe.cntry_reg") value = local_settings().country;
#else
        else if (name == "cafe.cntry_reg") value = 105;  // Spain
#endif
        else if (name == "cafe.eula_agree") value = 1;
        else if (name == "cafe.initial_launch") value = 2;
        else if (name == "parent.enable") value = 0;
        else if (name == "p_acct1.network_launcher") value = 0;
        TRACE("[uc] read %s (size %u) -> %u", name.c_str(), size, value);
        if (data && size) {
            memset(mem::ptr(data), 0, size);
            if (size == 1) st8(data, value);
            else if (size == 2) st16(data, value);
            else if (size >= 4) st32(data, value);
        }
        st32(e + 0x48, 0);
    }
    ret(c, 0);
}


// Game-facing device state only. The title probes legacy serial devices in
// addition to the VPAD/WPAD interfaces. Complete the serial probe immediately,
// with no device attached, rather than forwarding addresses to the host.
namespace {
std::mutex g_device_mutex;
std::array<uint16_t, 256> g_regs16{};
std::array<uint32_t, 64> g_serial{};
uint32_t g_selector = 0;
uint32_t g_control = 0;
}

HLE(coreinit, OSGetMainCoreId) { ret(c, 1); }
HLE(coreinit, OSEnforceInorderIO) { std::atomic_thread_fence(std::memory_order_seq_cst); }
HLE(coreinit, OSDriver_Register) {
    // OS driver callbacks concern foreground transitions. The local port
    // remains in the foreground and owns no physical legacy controllers.
    TRACE("[os] register foreground driver priority %u", arg(c, 1));
    ret(c, 0);
}
HLE(coreinit, OSReadRegister16) {
    std::lock_guard<std::mutex> lk(g_device_mutex);
    const auto offset = arg(c, 1) / 2;
    ret(c, arg(c, 0) == 0 && offset < g_regs16.size() ? g_regs16[offset] : 0);
}
HLE(coreinit, OSWriteRegister16) {
    std::lock_guard<std::mutex> lk(g_device_mutex);
    const auto offset = arg(c, 2) / 2;
    if (arg(c, 1) == 0 && offset < g_regs16.size()) g_regs16[offset] = uint16_t(arg(c, 0));
}
HLE(coreinit, __OSReadRegister32Ex) {
    std::lock_guard<std::mutex> lk(g_device_mutex);
    const auto device = arg(c, 0), index = arg(c, 1);
    uint32_t result = 0;
    if (device == 3 && index == 0 && g_selector < g_regs16.size()) result = g_regs16[g_selector];
    if (device == 3 && index == 3) result = g_control;
    if (device == 6 && index < g_serial.size()) result = g_serial[index];
    ret(c, result);
}
HLE(coreinit, __OSWriteRegister32Ex) {
    std::lock_guard<std::mutex> lk(g_device_mutex);
    const auto device = arg(c, 0), index = arg(c, 1), data = arg(c, 2);
    if (device == 3 && index == 0 && g_selector < g_regs16.size()) g_regs16[g_selector] = uint16_t(data);
    if (device == 3 && index == 2) g_selector = data;
    if (device == 3 && index == 3) g_control = data;
    if (device == 6 && index < g_serial.size()) {
        if (index == 13) g_serial[index] = data & ~1u; // no pending transaction
        else if (index == 14) g_serial[index] &= ~data;
        else g_serial[index] = data;
    }
}
HLE(coreinit, bspGetHardwareVersion) {
    if (!arg(c, 0)) { ret(c, 0); return; }
    st32(arg(c, 0), 0x11000000u); // Cafe device family
    ret(c, 1);
}
HLE(coreinit, IMGetTimeBeforeAPD) {
    if (arg(c, 0)) st32(arg(c, 0), 0x7FFFFFFFu);
    ret(c, 0);
}
HLE(coreinit, IMIsAPDEnabledBySysSettings) {
    if (arg(c, 0)) st32(arg(c, 0), 0); // power management is owned by the host
    ret(c, 0);
}
HLE(coreinit, __PPCExit) {
#ifdef NEXO_GENERIC
    std::exit(report_guest_exit(c, "__PPCExit"));
#else
    LOG("[game] __PPCExit(%d), lr=%08X", int(arg(c, 0)), c->lr);
    log_flush();
    std::exit(int(arg(c, 0)));
#endif
}
