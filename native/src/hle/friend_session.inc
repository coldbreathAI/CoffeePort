// SPDX-License-Identifier: MPL-2.0
// Guest-only FP state. WUT nn/fp/fp_cpp.h specifies the object sizes.
// Network requests can complete with a failure. No remote identity, host
// account or network is consulted. This session never persists a profile.
namespace cafe_friends {
using Hold = std::lock_guard<std::mutex>;
static std::mutex guard;
struct Profile {
    std::array<uint8_t, 0x10> game{}, overlayGame{};
    std::array<uint8_t, 0xb0> presence{}, overlay{};
    std::array<uint8_t, 0x24> comment{};
    std::array<uint8_t, 4> preference{};
    uint32_t mask{}, handler{}, context{}, led{}, event{}, subject{};
    bool changed{};
};
static Profile profile;
static bool admin;

static uint32_t initialize(bool enabled) {
    Hold hold(guard);
    if (!enabled || !friends_ready) profile = {};
    friends_ready = enabled;
    return 0;
}
static uint32_t administration(bool enabled) {
    Hold hold(guard);
    admin = enabled;
    return 0;
}
static bool registered() { Hold hold(guard); return admin; }
static uint32_t handler(Cpu* c) {
    const auto f = arg(c,1);
    if (f && ((f & 3) || !dispatch::lookup(f))) return unavailable;
    Hold hold(guard);
    if (!friends_ready) return unavailable;
    profile.mask = arg(c,0);
    profile.handler = f;
    profile.context = arg(c,2);
    return 0;
}
enum class Led { Set, Clear, Get };
static uint32_t led(Cpu* c, Led op) {
    Hold hold(guard);
    if (!friends_ready) return unavailable;
    const auto a = arg(c,0), b = arg(c,1);
    if (op == Led::Set) profile.led = a;
    else if (op == Led::Clear) profile.event = profile.subject = 0;
    else {
        if (a == b || ((a|b)&3) || !writable_buffer(a,4) || !writable_buffer(b,4))
            return unavailable;
        st32(a,profile.event);
        st32(b,profile.subject);
    }
    return 0;
}

static bool text(uint32_t src, uint8_t* dst, unsigned units) {
    if (!src || (src & 1)) return false;
    for (unsigned i=0; i<units; ++i) {
        if (!cafe_sync::mapped(src,2)) return false;
        const auto ch = ld16(src);
        dst[2*i] = ch >> 8; dst[2*i+1] = ch;
        if (!ch) return true;
        src += 2;
    }
    return false;
}
template<size_t N> static uint32_t get(Cpu* c, const std::array<uint8_t,N>& field) {
    Hold hold(guard);
    if (!friends_ready || !writable_buffer(arg(c,0),N)) return unavailable;
    std::memcpy(mem::ptr(arg(c,0)),field.data(),N);
    return 0;
}
static uint32_t updateGame(Cpu* c, bool overlay) {
    Hold hold(guard);
    if (!friends_ready || !cafe_sync::mapped(arg(c,0),0x10)) return unavailable;
    auto& dest = overlay ? profile.overlayGame : profile.game;
    std::memcpy(dest.data(),mem::ptr(arg(c,0)),dest.size());
    return 0;
}
static uint32_t updateMode(Cpu* c, bool overlay, bool descriptionOnly=false) {
    // Strings are guest UTF-16. Stage all reads before publishing either half.
    std::array<uint8_t,0x80> message{};
    const auto address = arg(c,descriptionOnly ? 0 : 1);
    if (address && !text(address,message.data(),64)) return unavailable;
    if (!descriptionOnly && !cafe_sync::mapped(arg(c,0),0x2c)) return unavailable;
    Hold hold(guard);
    if (!friends_ready) return unavailable;
    auto& dest = overlay ? profile.overlay : profile.presence;
    if (!descriptionOnly) std::memcpy(dest.data(),mem::ptr(arg(c,0)),0x2c);
    std::memcpy(dest.data()+0x30,message.data(),message.size());
    return 0;
}
static uint32_t lookup(Cpu* c, unsigned count) {
    // The local contact and request sets are empty. A zero-length query
    // succeeds, an unknown principal does not yield invented profile data.
    return friends_ready && !arg(c,count) ? 0 : unavailable;
}
enum class Change { Remote, Preference, Comment };
static void submit(Cpu* c, unsigned index, Change change=Change::Remote) {
    const auto fn = arg(c,index), context = arg(c,index+1), sp = c->r[1];
    if (!friends_ready || !fn || (fn & 3) || !dispatch::lookup(fn) ||
        (sp & 3) || sp < 0x60 || !writable_buffer(sp-0x60,0x60)) {
        ret(c,unavailable); return;
    }
    uint32_t result = unavailable, notification = 0, target = 0;
    if (change != Change::Remote) {
        Hold hold(guard);
        if (!friends_ready) { ret(c,unavailable); return; }
        if (change == Change::Preference && cafe_sync::mapped(arg(c,0),4)) {
            std::array<uint8_t,4> pref{};
            std::memcpy(pref.data(),mem::ptr(arg(c,0)),3);
            if (pref[0]<=1 && pref[1]<=1 && pref[2]<=1) {
                profile.preference = pref;
                profile.changed = true;
                if (profile.mask & (1u<<3)) {
                    notification=profile.handler; target=profile.context;
                }
                if (profile.led & (1u<<3)) profile.event=3;
                result=0;
            }
        } else if (change == Change::Comment) {
            std::array<uint8_t,0x24> value{};
            if (text(arg(c,0),value.data()+2,17)) {
                profile.comment=value;
                result=0;
            }
        }
    }
    // Deliver exactly one completion for accepted calls, including errors.
    // nn::Result is passed indirectly. Keep the callback outside the lock and
    // allocate scratch space on this guest's stack so nested calls are safe.
    struct Restore { Cpu* cpu; uint32_t sp; ~Restore(){ cpu->r[1]=sp; } } restore{c,sp};
    c->r[1]=sp-0x20;
    st32(c->r[1],sp);
    st32(sp-8,result);
    guest_call(c,fn,{sp-8,context});
    if (notification) {
        bool send;
        {
            Hold hold(guard);
            send = friends_ready && profile.handler==notification && profile.context==target &&
                   (profile.mask & (1u<<3));
        }
        if (send) guest_call(c,notification,{3,0,target});
    }
    ret(c,0);
}
static uint32_t validPreference() {
    Hold hold(guard);
    return friends_ready && profile.changed;
}
}
