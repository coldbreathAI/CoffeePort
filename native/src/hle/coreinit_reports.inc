#include "../rpx_process.h"
namespace cafe_reports {
static std::string format(Cpu* c, unsigned index) {
    const auto p = arg(c, index);
    if (!cafe_sync::mapped(p, 1)) return {};
    GuestArgs args;
    args.c = c;
    args.gpr = int(index + 1);
    args.overflow = c->r[1] + 8;
    return guest_format(print_string(p), args);
}
static std::mutex gate;
static uint32_t callback, user;
static void panic(Cpu* c) {
    uint32_t fn, context;
    {
        std::lock_guard<std::mutex> hold(gate);
        fn = callback;
        context = user;
        callback = 0; // A panic inside this callback cannot recurse.
    }
    if (fn && c->r[1] >= 0x40 && cafe_sync::mapped(c->r[1] - 0x40, 0x40))
        guest_call(c, fn, {context});
}
}
HLE(coreinit, OSSetPanicCallback) {
    const auto fn = arg(c, 0);
    if (fn && ((fn & 3) || !dispatch::lookup(fn))) return;
    std::lock_guard<std::mutex> hold(cafe_reports::gate);
    cafe_reports::callback = fn;
    cafe_reports::user = arg(c, 1);
}
HLE(coreinit, COSError) { report(cafe_reports::format(c, 1)); }
HLE(coreinit, COSInfo) { report(cafe_reports::format(c, 1)); }
HLE(coreinit, COSWarn) { report(cafe_reports::format(c, 1)); }
HLE(coreinit, COSVerbose) { report(cafe_reports::format(c, 1)); }
HLE(coreinit, COSVReport) { report(cafe_reports::format(c, 2)); }
HLE(coreinit, OSLogPrintf) { report(cafe_reports::format(c, 3)); }
HLE(coreinit, __os_snprintf) {
    const auto dst = arg(c, 0), size = arg(c, 1);
    if (size && !cafe_sync::mapped(dst, size)) { ret(c, UINT32_MAX); return; }
    const auto text = cafe_reports::format(c, 2);
    if (size) {
        const auto n = std::min<size_t>(text.size(), size - 1);
        memcpy(mem::ptr(dst), text.data(), n);
        st8(dst + uint32_t(n), 0);
    }
    ret(c, uint32_t(text.size()));
}
// Foreground application on a retail Cafe profile, never a standby boot.
HLE(coreinit, __OSGetProcessSDKVersion) { ret(c, cafe_process::sdk_version); }
HLE(coreinit, OSIsOffBoot) { ret(c, true); } // Every local process starts from power-off.
HLE(coreinit, OSGetConsoleType) { ret(c, 0x03000050); }
HLE(coreinit, OSGetSecurityLevel) { ret(c, 0); } // Retail Cafe OS, no development privileges.
HLE(coreinit, OSGetSystemMode) { ret(c, 0); } // Foreground, as in MCP_GetSystemMode.
HLE(coreinit, OSSendFatalError) {
    const auto p = arg(c, 0);
    if (!cafe_sync::mapped(p, 0xd4)) return;
    // Report the originating numeric diagnostic. Never forward a guest path,
    // a binary error attachment or a system crash report to a host service.
    const auto type = ld32(p), code = ld32(p + 4), detail = ld32(p + 12), line = arg(c, 2);
    cafe_reports::panic(c);
    fatal("Guest fatal error %u (type %u, detail %08X, line %u)", code, type, detail, line);
}
// Retail Cafe OS title ID for the same profile.
HLE(coreinit, OSGetOSID) { ret64(c, 0x000500101000400aULL); }
HLE(coreinit, OSIsECOBoot) { ret(c, false); }
HLE(coreinit, OSIsECOMode) { ret(c, false); }
#include "coreinit_disassembly.inc"
