// SPDX-License-Identifier: MPL-2.0
// Isolated UDS endpoints for a single guest process. See WUT
// nn/uds/Cafe.h and nn/dlp/Cafe.h. No access point, host sockets or
// remote peers are created. Connection and client counts reflect this.
#include <array>
#include <chrono>
#include <condition_variable>
extern "C" void imp_coreinit_OSTestThreadCancel(Cpu*);
namespace cafe_radio {
static std::mutex guard;
static std::condition_variable changed;
static uint64_t sessionEpoch, networkEpoch, serverEpoch;

// UDS and DLP use bit zero for nonblocking calls. The isolated backend has
// no external peer that could wake a guest indefinitely. Bound a blocking
// attempt and periodically give cancellation requests a chance to run.
template<class Ready, class Live>
static bool waitFor(Cpu* c, std::unique_lock<std::mutex>& hold, uint32_t flags,
                    Ready ready, Live live) {
    if (flags > 1) return false;
    if (flags || ready()) return ready() && live();
    using Clock = std::chrono::steady_clock;
    const auto limit = Clock::now() + std::chrono::milliseconds(250);
    while (live() && !ready()) {
        const auto now = Clock::now();
        if (now >= limit) return false;
        const auto check = now + std::chrono::milliseconds(20);
        hold.unlock();
        imp_coreinit_OSTestThreadCancel(c);
        {
            // Both scheduler transitions must happen outside the radio
            // lock. Recheck under the lock so an early wake cannot be lost.
            BlockingScope blocked;
            std::unique_lock sleeper(guard);
            changed.wait_until(sleeper, check < limit ? check : limit, [&] {
                return !live() || ready();
            });
        }
        imp_coreinit_OSTestThreadCancel(c);
        hold.lock();
    }
    return live() && ready();
}
constexpr uint32_t noLink = 0xa0000000;
constexpr uint32_t self = 1, all = 0xffff;
constexpr size_t maxBody = 1478;
struct Message {
    uint32_t length{};
    uint8_t bytes[maxBody]{};
};
struct Endpoint {
    uint64_t revision{};
    uint32_t id{}, node{}, channel{}, capacity{}, occupied{}, first{}, count{};
    Message packets[8]{};
};
struct Session {
    bool active{}, hosting{}, changed{}, admitting{}, spectators{};
    uint8_t channel{}, maxNodes{};
    uint32_t size{};
    std::array<uint16_t,12> username{}; // nn::cfg::CTR::UserName
    uint8_t beacon[200]{};
    Endpoint endpoints[8]{};
};
static Session state;
static uint32_t next;
static void clearHost() {
    ++networkEpoch;
    state.hosting=false;
    state.admitting=state.spectators=false;
    state.maxNodes=state.channel=state.size=0;
    state.changed=true;
    std::memset(state.beacon,0,sizeof state.beacon);
    for (auto& e:state.endpoints) {
        e.count=e.first=e.occupied=0;
        for (auto& m:e.packets) m.length=0;
    }
    changed.notify_all();
}
static void finish() {
    std::lock_guard hold(guard);
    ++sessionEpoch;
    clearHost();
    state.active=state.changed=false;
    state.username={};
    for (auto& e:state.endpoints) e.id=0;
}
static bool word(uint32_t p) { return !(p&3) && writable_buffer(p,4); }
static bool validChannel(uint32_t v) { return !v || v==1 || v==6 || v==11; }
static bool validName(uint32_t p) {
    return !p || (!(p&1) && cafe_sync::mapped(p,0x18));
}
static bool blob(uint32_t address, uint32_t size) {
    if (size>sizeof state.beacon || (size && !cafe_sync::mapped(address,size))) return false;
    if (size) std::memcpy(state.beacon,mem::ptr(address),size);
    state.size=size;
    return true;
}
enum class Radio { Init, InitNamed, Create, CreateData, CreateDataFlag, Destroy, Channel, Status, Node,
                   ReadBeacon, WriteBeacon, Allow, Deny, Spectate, Poll,
                   NewEndpoint, FreeEndpoint, Attach, Send, Receive, ReceiveFrom };
static uint32_t radio(Cpu* c, Radio op) {
    std::unique_lock hold(guard);
    const auto a=arg(c,0), b=arg(c,1), d=arg(c,2), f=arg(c,3), g=arg(c,4), h=arg(c,5);
    if (op==Radio::Init || op==Radio::InitNamed) {
        const auto name=op==Radio::InitNamed ? d : 0;
        if (state.active || !word(a) || b<0x14000 || !writable_buffer(a,b) || !validName(name))
            return noLink;
        // Snapshot only the guest's fixed-size UTF-16 field. The default
        // matches the local profile and needs no account or device lookup.
        if (name) {
            state.username={};
            for (unsigned i=0;i<state.username.size();++i) {
                state.username[i]=ld16(name+2*i);
                if (!state.username[i]) break;
            }
        } else state.username={'P','l','a','y','e','r'};
        state.active=true;
        return 0;
    }
    if (!state.active) return noLink;
    if (op==Radio::Create || op==Radio::CreateData || op==Radio::CreateDataFlag) {
        // WUT's nine-argument form inserts an unused bool before channel.
        // Its final word is on the PPC stack, beyond r3 through r10.
        const bool extra=op==Radio::CreateDataFlag;
        const auto channel=extra ? arg(c,6) : h;
        if (state.hosting || a>=0xff || b<2 || b>9 || !validChannel(channel) ||
            g<9 || g>255 || !cafe_sync::mapped(f,g)) return noLink;
        // The guest memory range is validated, but its passphrase is never read.
        if (extra) {
            const auto sp=c->r[1];
            if ((sp&3) || !writable_buffer(sp,12) || !blob(arg(c,7),ld32(sp+8))) return noLink;
        } else if (op==Radio::CreateData && !blob(arg(c,6),arg(c,7))) return noLink;
        state.hosting=state.changed=state.admitting=true;
        state.maxNodes=b;
        state.channel=channel?channel:1;
        changed.notify_all();
        return 0;
    }
    if (op==Radio::Status) {
        if (!word(a) || !writable_buffer(a,0x30)) return noLink;
        std::memset(mem::ptr(a),0,0x30);
        if (state.hosting) {
            st32(a,6); // Local host
            st16(a+8,self); st16(a+12,self);
            st8(a+44,1); st8(a+45,state.maxNodes); st16(a+46,1);
        } else st32(a,3); // Disconnected
        st16(a+10,state.changed ? 1 : 0);
        return 0;
    }
    if (op==Radio::Poll) {
        const auto generation = sessionEpoch;
        if (!waitFor(c,hold,a,[]{ return state.changed; },
                     [=]{ return state.active && generation==sessionEpoch; })) return noLink;
        state.changed=false;
        return 0;
    }
    if (op==Radio::NewEndpoint) {
        if (!word(a)) return noLink;
        for (auto& e:state.endpoints) if (!e.id) {
            if (++next==0) ++next;
            e.id=next;
            e.node=e.channel=e.capacity=e.count=e.occupied=e.first=0;
            st32(a,e.id);
            return 0;
        }
        return noLink;
    }
    if (op==Radio::FreeEndpoint || op==Radio::Attach ||
        op==Radio::Send || op==Radio::Receive || op==Radio::ReceiveFrom) {
        if ((a&3) || !cafe_sync::mapped(a,4)) return noLink;
        auto id=ld32(a);
        Endpoint* endpoint=nullptr;
        for (auto& e:state.endpoints) if (id && e.id==id) endpoint=&e;
        if (!endpoint) return noLink;
        auto& e=*endpoint;
        if (op==Radio::FreeEndpoint) {
            if (!word(a)) return noLink;
            e.id=0; st32(a,0);
            ++e.revision;
            changed.notify_all();
            return 0;
        }
        if (op==Radio::Attach) {
            if (!b || b>all || !d || d>255 || f<1536 || e.count) return noLink;
            e.node=b; e.channel=d; e.capacity=f;
            ++e.revision;
            changed.notify_all();
            return 0;
        }
        if (!state.hosting) return noLink;
        if (op==Radio::Send) {
            if ((f!=self && f!=all) || !d || d>maxBody || !g || g>255 ||
                !cafe_sync::mapped(b,d)) return noLink;
            unsigned hits=0;
            for (auto& dest:state.endpoints) {
                if (!dest.id || dest.channel!=g || (dest.node!=self && dest.node!=all)) continue;
                if (dest.count>=8 || d>dest.capacity-dest.occupied) return noLink;
                ++hits;
            }
            if (!hits) return noLink;
            for (auto& dest:state.endpoints) {
                if (!dest.id || dest.channel!=g || (dest.node!=self && dest.node!=all)) continue;
                auto& packet=dest.packets[(dest.first+dest.count)%8];
                std::memcpy(packet.bytes,mem::ptr(b),d);
                packet.length=d;
                dest.occupied+=d; ++dest.count;
            }
            changed.notify_all();
            return 0;
        }
        const bool from=op==Radio::ReceiveFrom;
        const auto cap=from?g:f;
        const auto flags = from ? h : g;
        if (flags>1 || !cap || !e.channel || !word(d) || ((b|cap)&3) || (from && ((f&1) || !writable_buffer(f,2))) ||
            !writable_buffer(b,cap)) return noLink;
        const auto revision=e.revision, generation=networkEpoch;
        const auto live = [&] {
            return generation==networkEpoch && state.hosting && e.id==id && e.revision==revision;
        };
        const bool available = waitFor(c,hold,flags,[&]{ return e.count!=0; },live);
        // Never publish into a cancelled request's output, even if its slot
        // was released and reused before the guest regained its core.
        if (!live() || ld32(a)!=id) return noLink;
        if (!available) { st32(d,0); return noLink; }
        auto& packet=e.packets[e.first];
        if (cap<packet.length) return noLink;
        std::memcpy(mem::ptr(b),packet.bytes,packet.length);
        st32(d,packet.length);
        if (from) st16(f,self);
        e.occupied-=packet.length; --e.count;
        e.first=(e.first+1)%8;
        return 0;
    }
    if (!state.hosting) return noLink;
    switch(op) {
    case Radio::Channel:
        if (!writable_buffer(a,1)) return noLink;
        st8(a,state.channel);
        break;
    case Radio::Node:
        if (b!=self || !writable_buffer(a,0x28)) return noLink;
        std::memset(mem::ptr(a),0,0x28);
        for (unsigned i=0;i<state.username.size();++i) st16(a+0x0c+2*i,state.username[i]);
        st16(a+0x24,self);
        break;
    case Radio::ReadBeacon:
        if (!word(b) || d<state.size || (state.size && (!writable_buffer(a,state.size) ||
            (b<a+state.size && a<b+4)))) return noLink;
        if (state.size) std::memcpy(mem::ptr(a),state.beacon,state.size);
        st32(b,state.size);
        break;
    case Radio::WriteBeacon: return blob(a,b)?0:noLink;
    case Radio::Allow: state.admitting=true; break;
    case Radio::Deny: state.admitting=false; break;
    case Radio::Spectate: state.spectators=true; break;
    case Radio::Destroy: clearHost(); break;
    default: return noLink;
    }
    return 0;
}

// Download Play can be opened locally, but does not advertise or distribute
// content. With zero clients, accepting or rebooting a remote peer fails.
struct Server {
    uint32_t state{}, capacity{}, channel{};
    bool changed{}, manual{};
};
static Server server;
static uint32_t start(Cpu* c, bool notice, bool custom) {
    std::lock_guard hold(guard);
    const auto limit=arg(c,notice);
    const auto name=arg(c,(custom?5:3)+notice);
    if (server.state || !limit || limit>8 || !validName(name) ||
        (notice && (!writable_buffer(arg(c,0),1) ||
                    (name && arg(c,0)>=name && arg(c,0)<name+0x18)))) return noLink;
    if (custom) {
        const auto block=arg(c,3+notice), count=arg(c,4+notice);
        if (block<0x4000 || block>0x80000 || count<2 || count>4) return noLink;
    }
    server={1,limit,0,true,false};
    if (notice) st8(arg(c,0),0);
    return 0;
}
enum class Dlp { State, Open, Close, Clients, Poll, Finish };
static uint32_t dlp(Cpu* c, Dlp op) {
    std::unique_lock hold(guard);
    const auto a=arg(c,0), b=arg(c,1), n=arg(c,2);
    if (op==Dlp::State && word(a)) { st32(a,server.state); return 0; }
    if (!server.state) return noLink;
    switch (op) {
    case Dlp::Open:
        if (server.state!=1 || !validChannel(b)) return noLink;
        server={2,server.capacity,b?b:1,true,bool(a)};
        changed.notify_all();
        break;
    case Dlp::Clients:
        if (server.state!=2 || (a&1) || !writable_buffer(a,2) ||
            (n && (n>0xffff || (b&1) || !writable_buffer(b,2*n) ||
                   (a<b+2*n && b<a+2)))) return noLink;
        st16(a,0);
        break;
    case Dlp::Close:
        if (server.state!=2) return noLink;
        server.state=1; server.changed=true;
        changed.notify_all();
        break;
    case Dlp::Finish: ++serverEpoch; server={}; changed.notify_all(); break;
    case Dlp::Poll: {
        const auto generation=serverEpoch;
        if (!waitFor(c,hold,a,[]{ return server.changed; },
                     [=]{ return server.state && generation==serverEpoch; })) return noLink;
        server.changed=false;
        break;
    }
    default: return noLink;
    }
    return 0;
}
}
