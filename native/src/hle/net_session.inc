// Process-local, disconnected network service. WUT's netconfig.h defines
// the two interfaces, DOWN states and proxy layout. No socket, host profile,
// certificate or credential is opened, read, logged or written here.
namespace cafe_net_session {
constexpr uint32_t error = uint32_t(-1);
constexpr uint32_t not_ready = uint32_t(-0x280011);  // NSSL_ERROR_LIB_NOT_READY
constexpr uint32_t ac_error = (5u << 29) | (13u << 20);  // failure, module NN_AC
static std::atomic<bool> closed{false};

static void transfer(Cpu* c) {
    const auto bytes = arg(c, 3);
    if (!(bytes & 3) && writable_buffer(bytes, 4)) st32(bytes, 0);
    ret(c, not_ready);
}
static void disconnected(Cpu* c, unsigned index) {
    const auto out = arg(c, index);
    if (!writable_buffer(out, 1)) { ret(c, ac_error); return; }
    st8(out, 0);
    ret(c, 0);
}
static void word(Cpu* c, uint32_t value) {
    const auto out = arg(c, 0);
    if ((out & 3) || !writable_buffer(out, 4)) { ret(c, ac_error); return; }
    st32(out, value);
    ret(c, 0);
}
static void connect(Cpu* c) {
    closed.store(false);
    ret(c, ac_error);
}
}

#include "net_config.inc"

// A configured interface has no physical lease. Leave unavailable outputs alone.
HLE(nsysnet, netconf_get_assigned_address) { ret(c, cafe_net_session::error); }
HLE(nsysnet, netconf_get_assigned_dns) { ret(c, cafe_net_session::error); }
HLE(nsysnet, netconf_get_assigned_gateway) { ret(c, cafe_net_session::error); }
HLE(nsysnet, netconf_get_assigned_subnet) { ret(c, cafe_net_session::error); }
HLE(nsysnet, netconf_get_if_macaddr) { ret(c, cafe_net_session::error); }
HLE(nsysnet, netconf_get_last_wifi_link_error) { ret(c, cafe_net_session::error); }
HLE(nsysnet, netconf_get_all_profile_state) { ret(c, cafe_net_session::error); }
HLE(nsysnet, netconf_get_profile_state) { ret(c, cafe_net_session::error); }
HLE(nsysnet, netconf_get_valid_flags) { ret(c, cafe_net_session::error); }
HLE(nsysnet, netconf_getopt) { ret(c, cafe_net_session::error); }
HLE(nsysnet, netconf_set_valid_flag) { ret(c, cafe_net_session::error); }
HLE(nsysnet, netconf_setopt) { ret(c, cafe_net_session::error); }

// The online transport is unavailable, including for the initial library
// call. All handle-producing functions return a negative NSSLError.
HLE(nsysnet, NSSLInit) { ret(c, cafe_net_session::not_ready); }
HLE(nsysnet, NSSLFinish) { ret(c, cafe_net_session::error); }
HLE(nsysnet, NSSLCreateContext) { ret(c, cafe_net_session::not_ready); }
HLE(nsysnet, NSSLDestroyContext) { ret(c, cafe_net_session::not_ready); }
HLE(nsysnet, NSSLCreateConnection) { ret(c, cafe_net_session::not_ready); }
HLE(nsysnet, NSSLDestroyConnection) { ret(c, cafe_net_session::not_ready); }
HLE(nsysnet, NSSLAddServerPKI) { ret(c, cafe_net_session::not_ready); }
HLE(nsysnet, NSSLAddServerPKIGroups) { ret(c, cafe_net_session::not_ready); }
HLE(nsysnet, NSSLAddServerPKIExternal) { ret(c, cafe_net_session::not_ready); }
HLE(nsysnet, NSSLRead) { cafe_net_session::transfer(c); }
HLE(nsysnet, NSSLWrite) { cafe_net_session::transfer(c); }

// nn/ac/ac_cpp.h uses byte-sized bool outputs, distinct from the C API's
// BOOLs. A successful status query may report a failed connection attempt.
HLE(nn_ac, Connect__Q2_2nn2acFv) { cafe_net_session::connect(c); }
HLE(nn_ac, ConnectAsync__Q2_2nn2acFv) { cafe_net_session::connect(c); }
HLE(nn_ac, GetLastErrorCode__Q2_2nn2acFPUi) { cafe_net_session::word(c, 1100); }
HLE(nn_ac, ACConnect) { cafe_net_session::connect(c); }
HLE(nn_ac, ACConnectAsync) { cafe_net_session::connect(c); }
HLE(nn_ac, ACConnectWithConfigId) { cafe_net_session::connect(c); }
HLE(nn_ac, ACGetStatus) { cafe_net_session::word(c, UINT32_MAX); }
HLE(nn_ac, ACGetConnectStatus) { cafe_net_session::word(c, UINT32_MAX); }
HLE(nn_ac, ACGetLastErrorCode) { cafe_net_session::word(c, 1100); }
HLE(nn_ac, ACReadConfig) { ret(c, cafe_net_session::ac_error); }
HLE(nn_ac, ACIsSuccess) {
    const auto p = arg(c, 0);
    ret(c, cafe_sync::mapped(p, 4) && int32_t(ld32(p)) >= 0);
}
HLE(nn_ac, ACIsFailure) {
    const auto p = arg(c, 0);
    ret(c, !cafe_sync::mapped(p, 4) || int32_t(ld32(p)) < 0);
}
HLE(nn_ac, BeginLocalConnection__Q2_2nn2acFb) { cafe_net_session::connect(c); }
HLE(nn_ac, EndLocalConnection__Q2_2nn2acFv) { ret(c, cafe_net_session::ac_error); }
HLE(nn_ac, Connect__Q2_2nn2acFPC16netconf_profile_) { cafe_net_session::connect(c); }
HLE(nn_ac, Connect__Q2_2nn2acFQ3_2nn2ac11ConfigIdNum) { cafe_net_session::connect(c); }
HLE(nn_ac, ConnectAsync__Q2_2nn2acFPC16netconf_profile_) { cafe_net_session::connect(c); }
HLE(nn_ac, ConnectAsync__Q2_2nn2acFQ3_2nn2ac11ConfigIdNum) { cafe_net_session::connect(c); }
HLE(nn_ac, ConnectWithRetry__Q2_2nn2acFv) { cafe_net_session::connect(c); }
HLE(nn_ac, CloseAll__Q2_2nn2acFv) {
    cafe_net_session::closed.store(true);
    ret(c, 0);
}
HLE(nn_ac, GetCloseStatus__Q2_2nn2acFPQ3_2nn2ac6Status) {
    cafe_net_session::word(c, cafe_net_session::closed.load() ? 0 : UINT32_MAX);
}
HLE(nn_ac, IsKeepingConnect__Q2_2nn2acFPb) { cafe_net_session::disconnected(c, 0); }
HLE(nn_ac, IsReadyToConnect__Q2_2nn2acFPb) { cafe_net_session::disconnected(c, 0); }
HLE(nn_ac, ClearConfig__Q2_2nn2acFP16netconf_profile_) {
    const auto out = arg(c, 0);
    if (writable_buffer(out, 0x280)) memset(mem::ptr(out), 0, 0x280);
}
