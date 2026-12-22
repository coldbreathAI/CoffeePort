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
#include <algorithm>
#include "coreinit_generic_range.inc"
#include "recomp_table.h"
#include "../automatic.h"
#include <cstdio>
extern "C" const unsigned long long nexo_title_id;
extern "C" const unsigned nexo_code_end;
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

static std::string print_string(uint32_t address) {
#ifdef NEXO_GENERIC
    std::string text;
    for (uint32_t n = 0; n < 65535 && cafe_sync::mapped(address + n, 1); ++n) {
        char ch = char(ld8(address + n));
        if (!ch) break;
        text.push_back(ch);
    }
    return text;
#else
    return mem::read_cstr(address);
#endif
}

std::string guest_format(const std::string& fmt, GuestArgs& a) {
    std::string out;
    auto append = [&](const std::string& format, auto value) {
        char buf[512];
        const int n = snprintf(buf, sizeof buf, format.c_str(), value);
        if (n <= 0) return;
        if (size_t(n) < sizeof buf) out.append(buf, size_t(n));
        else {
            std::string large(size_t(n), 0);
            snprintf(large.data(), large.size() + 1, format.c_str(), value);
            out += large;
        }
    };
    for (size_t i = 0; i < fmt.size() && out.size() < 0x100000; i++) {
        if (fmt[i] != '%') { out += fmt[i]; continue; }
        size_t j = i + 1;
        std::string spec = "%";
        // Consume guest width/precision arguments here. A host printf
        // call below always receives exactly one conversion argument.
        while (j < fmt.size() && strchr("-+ #0", fmt[j])) spec += fmt[j++];
        for (int field = 0; field < 2; ++field) {
            if (field && (j == fmt.size() || fmt[j] != '.')) break;
            if (field) ++j;
            int width = 0;
            if (j < fmt.size() && fmt[j] == '*') {
                ++j;
                width = int32_t(a.next_u32());
                if (field && width < 0) break;
                if (width < 0) { spec += '-'; width = width < -65535 ? 65535 : -width; }
            } else {
                while (j < fmt.size() && fmt[j] >= '0' && fmt[j] <= '9') {
                    if (width < 65535) width = width * 10 + fmt[j] - '0';
                    ++j;
                }
            }
            if (field) spec += '.';
            if (width || field) spec += std::to_string(width > 65535 ? 65535 : width);
        }
        int lcount = 0;
        while (j < fmt.size() && strchr("hlLqjzt", fmt[j])) { if (fmt[j] == 'l' || fmt[j] == 'q' || fmt[j] == 'L') lcount++; j++; }
        if (j >= fmt.size()) break;
        char conv = fmt[j];
        i = j;
        switch (conv) {
        case '%': out += '%'; break;
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'c':
            if (conv == 'c') append(spec + conv, int(a.next_u32()));
            else if (conv == 'd' || conv == 'i') {
                if (lcount >= 2) append(spec + "ll" + conv, (long long)a.next_u64());
                else append(spec + conv, int(a.next_u32()));
            } else if (lcount >= 2) append(spec + "ll" + conv, (unsigned long long)a.next_u64());
            else append(spec + conv, a.next_u32());
            break;
        case 'p': append("0x%08X", a.next_u32()); break;
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G':
            append(spec + conv, a.next_f64());
            break;
        case 's': {
            uint32_t p = a.next_u32();
            std::string s = p ? print_string(p) : "(null)";
            append(spec + "s", s.c_str());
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


#ifdef NEXO_GENERIC
#include "coreinit_reports.inc"
#endif
HLE(coreinit, OSPanic) {
    GuestArgs a;
    a.c = c;
    a.gpr = 3;
    a.overflow = c->r[1] + 8;
    std::string msg = guest_format(mem::read_cstr(arg(c, 2)), a);
    LOG("[game] OSPanic lr=%08X sp=%08X", c->lr, c->r[1]);
    log_flush();
    const auto file = mem::read_cstr(arg(c, 0));
    const auto line = arg(c, 1);
#ifdef NEXO_GENERIC
    cafe_reports::panic(c);
#endif
    fatal("OSPanic at %s:%d: %s", file.c_str(), line, msg.c_str());
}

// ---------------------------------------------------------------- OSDynLoad
static std::mutex g_dyn_mutex;
static std::unordered_map<uint32_t, std::string> g_dyn_modules;
static std::unordered_map<std::string, uint32_t> g_dyn_exports;
#ifdef NEXO_GENERIC
static std::unordered_map<uint32_t, uint32_t> g_dyn_refs;
static uint32_t g_dyn_alloc_fn, g_dyn_free_fn;
#include "coreinit_notifications.inc"
#endif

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
    if(!cafe_sync::mapped(arg(c,1),4)){ret(c,0xBAD10011u);return;}
    std::vector<cafe_notifications::Listener> listeners;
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
#ifdef NEXO_GENERIC
        if (++g_dyn_refs[h] == 1) listeners = cafe_notifications::subscribers;
#endif
    }
    TRACE("[dynload] Acquire(%s) -> %08X", name.c_str(), h);
    st32(arg(c, 1), h);
#ifdef NEXO_GENERIC
    cafe_notifications::deliver(c, listeners, h, name, true);
#endif
    ret(c, 0);
}

#ifdef NEXO_GENERIC
HLE(coreinit, OSDynLoad_Release) {
    const auto h = arg(c, 0);
    std::vector<cafe_notifications::Listener> listeners;
    std::string name;
    {
        std::lock_guard<std::mutex> hold(g_dyn_mutex);
        auto it = g_dyn_refs.find(h);
        if (it != g_dyn_refs.end() && !--it->second) {
            listeners = cafe_notifications::subscribers;
            name = g_dyn_modules.at(h);
            g_dyn_modules.erase(h);
            g_dyn_refs.erase(it);
        }
    }
    cafe_notifications::deliver(c, listeners, h, name, false);
}
HLE(coreinit, OSDynLoad_SetAllocator) {
    if (!arg(c, 0) || !arg(c, 1)) { ret(c, 0xbad10017); return; }
    std::lock_guard<std::mutex> hold(g_dyn_mutex);
    g_dyn_alloc_fn = arg(c, 0);
    g_dyn_free_fn = arg(c, 1);
    ret(c, 0);
}
#else
HLE(coreinit, OSDynLoad_Release) {}
HLE(coreinit, OSDynLoad_SetAllocator) { ret(c, 0); }
#endif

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
#ifdef NEXO_GENERIC
#include "coreinit_transfer.inc"
#include "coreinit_mp.inc"
#include "osscreen.inc"
#include "coreinit_loader.inc"
#include "coreinit_drivers.inc"
HLE(coreinit, OSReportInfo) { hle_impl_coreinit_OSReport(c); }
HLE(coreinit, OSReportVerbose) { hle_impl_coreinit_OSReport(c); }
HLE(coreinit, OSReportWarn) { hle_impl_coreinit_OSReport(c); }
HLE(coreinit, __OSConsoleWrite) {
    if (cafe_sync::mapped(arg(c, 0), arg(c, 1))) hle_impl_coreinit_OSConsoleWrite(c);
}
HLE(coreinit, OSFatal) {
    const auto p = arg(c, 0);
    char msg[512]{};
    for (unsigned i = 0; i + 1 < sizeof(msg) && cafe_sync::mapped(p + i, 1); ++i) {
        msg[i] = char(ld8(p + i));
        if (!msg[i]) break;
        if (uint8_t(msg[i]) < 32) msg[i] = ' ';
    }
    fatal("Guest OSFatal: %s", msg);
}
#endif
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
#include "guest_menu.h"
HLE(coreinit, OSEnableHomeButtonMenu) {
    home_menu_enabled.store(arg(c, 0) != 0, std::memory_order_relaxed);
    ret(c, 1);
}
HLE(coreinit, OSIsHomeButtonMenuEnabled) { ret(c, home_menu_enabled.load(std::memory_order_relaxed)); }
#else
HLE(coreinit, OSEnableHomeButtonMenu) { ret(c, 1); }
#endif
HLE(coreinit, OSSavesDone_ReadyToRelease) {}
#ifndef NEXO_GENERIC
HLE(coreinit, IMDisableDim) { ret(c, 0); }
HLE(coreinit, IMEnableDim) { ret(c, 0); }
HLE(coreinit, IMIsDimEnabled) { if (arg(c, 0)) st32(arg(c, 0), 0); ret(c, 0); }
#endif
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
HLE(coreinit, exit) {
    const auto status=arg(c,0);
    cafe_drivers::finish(c);
    ret(c,status);
    std::exit(report_guest_exit(c, "exit"));
}
HLE(coreinit, _Exit) { std::_Exit(report_guest_exit(c, "_Exit")); }
#else
HLE(coreinit, exit) { LOG("[game] exit(%d)", (int)arg(c, 0)); std::exit((int)arg(c, 0)); }
HLE(coreinit, _Exit) { LOG("[game] _Exit(%d)", (int)arg(c, 0)); std::_Exit((int)arg(c, 0)); }
#endif

// ---------------------------------------------------------------- UC (system settings)
#include "coreinit_userconfig.inc"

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
#ifndef NEXO_GENERIC
HLE(coreinit, OSDriver_Register) {
    // OS driver callbacks concern foreground transitions. The local port
    // remains in the foreground and owns no physical legacy controllers.
    TRACE("[os] register foreground driver priority %u", arg(c, 1));
    ret(c, 0);
}
#endif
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
#ifdef NEXO_GENERIC
    const auto out = arg(c, 0);
    if (!cafe_sync::mapped(out, 4)) { ret(c, 0x4000); return; }
    st32(out, 0x26100028); // WUT BSP_HARDWARE_VERSION_LATTE_B1X_CAFE
    ret(c, 0);
#else
    if (!arg(c, 0)) { ret(c, 0); return; }
    st32(arg(c, 0), 0x11000000u); // Cafe device family
    ret(c, 1);
#endif
}
#ifndef NEXO_GENERIC
HLE(coreinit, IMGetTimeBeforeAPD) {
    if (arg(c, 0)) st32(arg(c, 0), 0x7FFFFFFFu);
    ret(c, 0);
}
HLE(coreinit, IMIsAPDEnabledBySysSettings) {
    if (arg(c, 0)) st32(arg(c, 0), 0); // power management is owned by the host
    ret(c, 0);
}
#endif
HLE(coreinit, __PPCExit) {
#ifdef NEXO_GENERIC
    std::exit(report_guest_exit(c, "__PPCExit"));
#else
    LOG("[game] __PPCExit(%d), lr=%08X", int(arg(c, 0)), c->lr);
    log_flush();
    std::exit(int(arg(c, 0)));
#endif
}
