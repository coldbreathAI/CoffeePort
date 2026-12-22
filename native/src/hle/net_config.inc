// SPDX-License-Identifier: MPL-2.0
// Guest-only profiles following WUT nsysnet/netconfig.h and nn/ac/ac_cpp.h.
// A profile describes requested settings, never a lease. Neither a profile
// nor an admin-state change can bring a physical link up. All bytes stay
// in the guest process, including the six emulated nonvolatile slots.
namespace cafe_cfg {
enum class Op {
    start, finish, state, admin, setAdmin, mtu, setMtu, dns, setDns,
    ip, setIp, ipEx, setIpEx, eth, setEth, wifi, setWifi, proxy, setProxy,
    soProxy, running, setRunning, read, write, load, store, erase, exists,
    readAoss, writeAoss, getDefault, setDefault, getCompat, setCompat,
    acStart, acFinish, acClose, acClosed, isOnline
};
using Profile = std::array<uint8_t, 0x280>;
using Aoss = std::array<uint8_t, 0x1b0>;
struct Slot {
    Profile config{};
    Aoss aoss{};
    bool present{}, hasAoss{};
};
constexpr uint32_t none = UINT32_MAX;
static Slot slots[6];
static std::mutex guard;
static uint32_t clients{}, acClients{}, startup = none, compat = none;

static void put(uint8_t* p, uint32_t v) {
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}
static Profile initial() {
    Profile p{};
    p[3] = p[0x93] = 2;  // admin state DOWN
    p[0x91] = 1;          // Ethernet
    put(&p[4], 1500);
    put(&p[0x94], 1500);
    p[0xb1] = 100; p[0xb3] = 2; p[0xb5] = 2;
    return p;
}
static Profile current = initial();

// A caller can supply a partially filled profile. Empty fields are allowed,
// but reject lengths that would let a later reader run off a fixed array.
static bool wifiValid(const uint8_t* data) {
    return !data[0x20] && data[0x21] <= 0x20 &&
           !data[0x28] && data[0x29] <= 0x40;
}
static bool valid(const Profile& p) {
    return wifiValid(&p[0x24]) && !p[2] && p[3] <= 2 && !p[0x92] && p[0x93] <= 2 &&
           !p[0xb8] && p[0xb9] <= 1 && !p[0xbe] && p[0xbf] <= 1;
}
static uint32_t execute(Cpu* c, Op op, bool ac) {
    std::lock_guard<std::mutex> lock(guard);
    const auto a = arg(c, 0), b = arg(c, 1), d = arg(c, 2);
    const auto fail = ac ? cafe_net_session::ac_error : none;
    const auto index = ac ? a - 1 : a; // ConfigIdNum 1..6, NetConfProfile 0..5
    auto output = [&](uint32_t dst, const uint8_t* bytes, uint32_t n) {
        if (!writable_buffer(dst, n)) return fail;
        std::memcpy(mem::ptr(dst), bytes, n);
        return 0u;
    };
    auto word = [&](uint32_t value) {
        if ((a & 3) || !writable_buffer(a, 4)) return fail;
        st32(a, value);
        return 0u;
    };
    auto input = [&](uint32_t src, uint32_t offset, uint32_t n) {
        if (!cafe_sync::mapped(src, n)) return fail;
        Profile next = current;
        std::memcpy(next.data() + offset, mem::ptr(src), n);
        if (!valid(next)) return fail;
        current = next;
        return 0u;
    };
    if (op == Op::start || op == Op::acStart) {
        auto& count = ac ? acClients : clients;
        if (count == none) return fail;
        if (ac && !count) cafe_net_session::closed.store(false);
        ++count;
        return 0;
    }
    if (op == Op::finish || op == Op::acFinish) {
        auto& count = ac ? acClients : clients;
        if (count) --count;
        else if (!ac) return fail;
        if (ac && !count) cafe_net_session::closed.store(false);
        return 0;
    }
    if (op == Op::soProxy) return output(a, &current[0xb8], 0x1c8);
    if (!ac && !clients) return op == Op::admin ? 2 : fail;
    switch (op) {
    case Op::acClose:
        if (!acClients) return fail;
        cafe_net_session::closed.store(true);
        return 0;
    case Op::acClosed: return acClients && cafe_net_session::closed.load() ? 0 : fail;
    case Op::isOnline: return acClients ? word(0) : fail;
    case Op::getDefault: case Op::getCompat: {
        const auto id = op == Op::getDefault ? startup : compat;
        if (id == none) return fail;
        return !ac && op == Op::getDefault ? id : word(id + unsigned(ac));
    }
    case Op::setDefault: case Op::setCompat:
        if (index >= 6 || !slots[index].present) return fail;
        (op == Op::setDefault ? startup : compat) = index;
        return 0;
    case Op::exists: case Op::erase: case Op::read: case Op::write:
    case Op::store: case Op::load: case Op::readAoss: case Op::writeAoss: {
        if (index >= 6) return fail;
        Slot& slot = slots[index];
        if (op == Op::exists) {
            if (!writable_buffer(b, 1)) return fail;
            st8(b, slot.present);
        } else if (op == Op::writeAoss) {
            if (!cafe_sync::mapped(b, sizeof(Aoss))) return fail;
            Aoss next{};
            std::memcpy(next.data(), mem::ptr(b), next.size());
            for (unsigned i = 0; i < 4; ++i)
                if (!wifiValid(&next[0x6c * i])) return fail;
            slot.aoss = next;
            slot.hasAoss = true;
        } else if (op == Op::readAoss) {
            return slot.hasAoss ? output(b, slot.aoss.data(), slot.aoss.size()) : fail;
        } else if (op == Op::erase) {
            if (!slot.present && !slot.hasAoss) return fail;
            slot = {};
            if (index == startup) startup = none;
            if (index == compat) compat = none;
        } else if (op == Op::write || op == Op::store) {
            Profile next = current;
            if (op == Op::write) {
                if (!cafe_sync::mapped(b, next.size())) return fail;
                std::memcpy(next.data(), mem::ptr(b), next.size());
                if (!valid(next)) return fail;
            }
            slot.config = next;
            slot.present = true;
        } else if (!slot.present) return fail;
        else if (op == Op::load) current = slot.config;
        else return output(b, slot.config.data(), slot.config.size());
        return 0;
    }
    case Op::running: return output(a, current.data(), current.size());
    case Op::setRunning: return input(a, 0, current.size());
    case Op::proxy: return output(a, &current[0xb8], 0x1c8);
    case Op::setProxy: return input(a, 0xb8, 0x1c8);
    case Op::eth: return output(a, &current[0xb0], 8);
    case Op::setEth: return input(a, 0xb0, 8);
    case Op::wifi: return output(a, &current[0x20], 0x70);
    case Op::setWifi: return input(a, 0x20, 0x70);
    case Op::ip: return output(a, &current[8], 0x18);
    case Op::setIp: return input(a, 8, 0x18);
    default: break;
    }
    if (a > 1) return op == Op::admin ? 2 : fail;
    const unsigned off = a ? 0x90 : 0;
    auto* p = &current[off];
    const unsigned state = p[3] == 1 ? 1 : 2;
    switch (op) {
    case Op::admin: return state;
    case Op::setAdmin:
        if (b != 1 && b != 2) return fail;
        p[3] = b;
        return 0;
    case Op::state:
        if ((b & 1) || !writable_buffer(b, 8)) return fail;
        st16(b, state); st16(b + 2, 2); st16(b + 4, 2); st16(b + 6, 0);
        return 0;
    case Op::mtu: return output(b, p + 4, 4);
    case Op::setMtu:
        if (b < 68 || b > 65535) return fail;
        put(p + 4, b);
        return 0;
    case Op::ipEx: return output(b, p + 8, 0x18);
    case Op::setIpEx: return input(b, off + 8, 0x18);
    case Op::dns: case Op::setDns: {
        const bool read = op == Op::dns;
        if (((b | d) & 3) || (read && b == d)) return fail;
        if (read) {
            if (!writable_buffer(b, 4) || !writable_buffer(d, 4)) return fail;
            std::memcpy(mem::ptr(b), p + 24, 4);
            std::memcpy(mem::ptr(d), p + 28, 4);
        } else {
            if (!cafe_sync::mapped(b, 4) || !cafe_sync::mapped(d, 4)) return fail;
            put(p + 24, ld32(b)); put(p + 28, ld32(d));
        }
        return 0;
    }
    default: return fail;
    }
}
static void dispatch(Cpu* c, Op op, bool ac = false) {
    const auto result = execute(c, op, ac);
    if (op != Op::acFinish) ret(c, result);
}
}

HLE(nsysnet, netconf_init) { cafe_cfg::dispatch(c, cafe_cfg::Op::start); }
HLE(nsysnet, netconf_close) { cafe_cfg::dispatch(c, cafe_cfg::Op::finish); }
HLE(nsysnet, netconf_get_ifstate) { cafe_cfg::dispatch(c, cafe_cfg::Op::state); }
HLE(nsysnet, netconf_get_if_adminstate) { cafe_cfg::dispatch(c, cafe_cfg::Op::admin); }
HLE(nsysnet, netconf_set_if_admin_state) { cafe_cfg::dispatch(c, cafe_cfg::Op::setAdmin); }
HLE(nsysnet, netconf_get_interface_mtu) { cafe_cfg::dispatch(c, cafe_cfg::Op::mtu); }
HLE(nsysnet, netconf_set_interface_mtu) { cafe_cfg::dispatch(c, cafe_cfg::Op::setMtu); }
HLE(nsysnet, netconf_get_dns) { cafe_cfg::dispatch(c, cafe_cfg::Op::dns); }
HLE(nsysnet, netconf_set_dns) { cafe_cfg::dispatch(c, cafe_cfg::Op::setDns); }
HLE(nsysnet, netconf_get_if_ipv4_info) { cafe_cfg::dispatch(c, cafe_cfg::Op::ip); }
HLE(nsysnet, netconf_set_if_ipv4_info) { cafe_cfg::dispatch(c, cafe_cfg::Op::setIp); }
HLE(nsysnet, netconf_get_if_ipv4_info_ex) { cafe_cfg::dispatch(c, cafe_cfg::Op::ipEx); }
HLE(nsysnet, netconf_set_if_ipv4_info_ex) { cafe_cfg::dispatch(c, cafe_cfg::Op::setIpEx); }
HLE(nsysnet, netconf_get_eth_cfg) { cafe_cfg::dispatch(c, cafe_cfg::Op::eth); }
HLE(nsysnet, netconf_set_eth_cfg) { cafe_cfg::dispatch(c, cafe_cfg::Op::setEth); }
HLE(nsysnet, netconf_get_wifi_cfg) { cafe_cfg::dispatch(c, cafe_cfg::Op::wifi); }
HLE(nsysnet, netconf_set_wifi_cfg) { cafe_cfg::dispatch(c, cafe_cfg::Op::setWifi); }
HLE(nsysnet, netconf_get_proxy_config) { cafe_cfg::dispatch(c, cafe_cfg::Op::proxy); }
HLE(nsysnet, netconf_set_proxy_config) { cafe_cfg::dispatch(c, cafe_cfg::Op::setProxy); }
HLE(nsysnet, SOGetProxyConfig) { cafe_cfg::dispatch(c, cafe_cfg::Op::soProxy); }
HLE(nsysnet, netconf_set_running) { cafe_cfg::dispatch(c, cafe_cfg::Op::setRunning); }
HLE(nsysnet, netconf_get_running) { cafe_cfg::dispatch(c, cafe_cfg::Op::running); }
HLE(nsysnet, netconf_nv_read) { cafe_cfg::dispatch(c, cafe_cfg::Op::read); }
HLE(nsysnet, netconf_nv_write) { cafe_cfg::dispatch(c, cafe_cfg::Op::write); }
HLE(nsysnet, netconf_nv_load) { cafe_cfg::dispatch(c, cafe_cfg::Op::load); }
HLE(nsysnet, netconf_nv_store) { cafe_cfg::dispatch(c, cafe_cfg::Op::store); }
HLE(nsysnet, netconf_delete_profile) { cafe_cfg::dispatch(c, cafe_cfg::Op::erase); }
HLE(nsysnet, netconf_read_aoss_config) { cafe_cfg::dispatch(c, cafe_cfg::Op::readAoss); }
HLE(nsysnet, netconf_write_aoss_config) { cafe_cfg::dispatch(c, cafe_cfg::Op::writeAoss); }
HLE(nsysnet, netconf_set_startup_profile_id) { cafe_cfg::dispatch(c, cafe_cfg::Op::setDefault); }
HLE(nsysnet, netconf_get_startup_profile_id) { cafe_cfg::dispatch(c, cafe_cfg::Op::getDefault); }
HLE(nsysnet, netconf_write_compat_profile_id) { cafe_cfg::dispatch(c, cafe_cfg::Op::setCompat); }
HLE(nsysnet, netconf_read_compat_profile_id) { cafe_cfg::dispatch(c, cafe_cfg::Op::getCompat); }
HLE(nn_ac, Initialize__Q2_2nn2acFv) { cafe_cfg::dispatch(c, cafe_cfg::Op::acStart, true); }
HLE(nn_ac, Finalize__Q2_2nn2acFv) { cafe_cfg::dispatch(c, cafe_cfg::Op::acFinish, true); }
HLE(nn_ac, Close__Q2_2nn2acFv) { cafe_cfg::dispatch(c, cafe_cfg::Op::acClose, true); }
HLE(nn_ac, ACInitialize) { cafe_cfg::dispatch(c, cafe_cfg::Op::acStart, true); }
HLE(nn_ac, ACFinalize) { cafe_cfg::dispatch(c, cafe_cfg::Op::acFinish, true); }
HLE(nn_ac, ACClose) { cafe_cfg::dispatch(c, cafe_cfg::Op::acClose, true); }
HLE(nn_ac, ACGetCloseStatus) { cafe_cfg::dispatch(c, cafe_cfg::Op::acClosed, true); }
HLE(nn_ac, ACGetStartupId) { cafe_cfg::dispatch(c, cafe_cfg::Op::getDefault, true); }
HLE(nn_ac, ACIsApplicationConnected) { cafe_cfg::dispatch(c, cafe_cfg::Op::isOnline, true); }
HLE(nn_ac, GetCompatId__Q2_2nn2acFPQ3_2nn2ac11ConfigIdNum) { cafe_cfg::dispatch(c, cafe_cfg::Op::getCompat, true); }
HLE(nn_ac, GetRunningConfig__Q2_2nn2acFP16netconf_profile_) { cafe_cfg::dispatch(c, cafe_cfg::Op::running, true); }
HLE(nn_ac, GetStartupId__Q2_2nn2acFPQ3_2nn2ac11ConfigIdNum) { cafe_cfg::dispatch(c, cafe_cfg::Op::getDefault, true); }
HLE(nn_ac, SetCompatId__Q2_2nn2acFQ3_2nn2ac11ConfigIdNum) { cafe_cfg::dispatch(c, cafe_cfg::Op::setCompat, true); }
HLE(nn_ac, SetStartupId__Q2_2nn2acFQ3_2nn2ac11ConfigIdNum) { cafe_cfg::dispatch(c, cafe_cfg::Op::setDefault, true); }
HLE(nn_ac, DeleteConfig__Q2_2nn2acFQ3_2nn2ac11ConfigIdNum) { cafe_cfg::dispatch(c, cafe_cfg::Op::erase, true); }
HLE(nn_ac, ReadConfig__Q2_2nn2acFQ3_2nn2ac11ConfigIdNumP16netconf_profile_) { cafe_cfg::dispatch(c, cafe_cfg::Op::read, true); }
HLE(nn_ac, WriteConfig__Q2_2nn2acFQ3_2nn2ac11ConfigIdNumPC16netconf_profile_) { cafe_cfg::dispatch(c, cafe_cfg::Op::write, true); }
HLE(nn_ac, IsConfigExisting__Q2_2nn2acFQ3_2nn2ac11ConfigIdNumPb) { cafe_cfg::dispatch(c, cafe_cfg::Op::exists, true); }
