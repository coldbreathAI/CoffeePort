// SPDX-License-Identifier: MPL-2.0
// No overlay or vWii instance exists on the target. Reject synchronous
// switches at the boundary without consuming arguments, creating a URL,
// following guest paths or putting ProcUI in a background wait.
namespace single_app {
std::atomic<uint32_t> screen{3};
void unavailable(Cpu* c) { ret(c,uint32_t(-1)); }
}
HLE(nn_cmpt, CMPTAcctSetScreenType) {
    auto mode=arg(c,0);
    if (!mode || mode>3) { single_app::unavailable(c); return; }
    single_app::screen=mode;
    ret(c,0);
}
HLE(nn_cmpt, CMPTCheckScreenState) {
    const auto mode=single_app::screen.load();
    ret(c, ((mode&1) && gx2::display::tv_enabled) || ((mode&2) && gx2::display::drc_enabled)
           ? 0u : uint32_t(-1));
}
HLE(nn_cmpt, CMPTGetDataSize) { single_app::unavailable(c); }
HLE(nn_cmpt, CMPTLaunchDataManager) { single_app::unavailable(c); }
HLE(nn_cmpt, CMPTLaunchMenu) { single_app::unavailable(c); }
HLE(nn_cmpt, CMPTLaunchTitle) { single_app::unavailable(c); }
HLE(sysapp, SYSSwitchTo) { single_app::unavailable(c); }
HLE(sysapp, SYSSwitchToBrowser) { single_app::unavailable(c); }
HLE(sysapp, SYSSwitchToBrowserForCallbackURL) { single_app::unavailable(c); }
HLE(sysapp, SYSSwitchToBrowserForViewer) { single_app::unavailable(c); }
HLE(sysapp, SYSSwitchToEManual) { single_app::unavailable(c); }
HLE(sysapp, SYSSwitchToEShop) { single_app::unavailable(c); }
HLE(sysapp, SYSSwitchToEShopTicketList) { single_app::unavailable(c); }
HLE(sysapp, _SYSDirectlyReturnToCaller) { single_app::unavailable(c); }
HLE(sysapp, _SYSDirectlySwitchTo) { single_app::unavailable(c); }
HLE(sysapp, _SYSSwitchTo) { single_app::unavailable(c); }
HLE(sysapp, _SYSSwitchToBrowserForCallbackURLFromHBM) { single_app::unavailable(c); }
HLE(sysapp, _SYSSwitchToEManual) { single_app::unavailable(c); }
HLE(sysapp, _SYSSwitchToEManualFromHBM) { single_app::unavailable(c); }
HLE(sysapp, _SYSSwitchToEShopFromHBM) { single_app::unavailable(c); }
HLE(sysapp, _SYSSwitchToHBMWithMode) { single_app::unavailable(c); }
HLE(sysapp, _SYSSwitchToOverlayFromHBM) { single_app::unavailable(c); }
