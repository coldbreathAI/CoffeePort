// SPDX-License-Identifier: MPL-2.0
// Guest layout and signatures checked against Decaf's nsyskbd_kpr.h and
// nsyskbd_enum.h. All queue state lives in guest memory, including the mode.
#include <mutex>

namespace cafe_kpr {
constexpr uint32_t bytes=24, cells=6, mode=12, ready=16, pending=17, auxiliary=20;
constexpr uint32_t initial_mode=1;
static std::mutex guard;

static bool valid(uint32_t q) {
    return writable_buffer(q,bytes);
}
static void reset(uint32_t q) {
    st8(q+ready,0);
    st8(q+pending,0);
    st32(q+auxiliary,0);
}
static void select_mode(uint32_t q,uint32_t value) {
    std::lock_guard hold(guard);
    if(!valid(q))return;
    st32(q+mode,value);
    reset(q);
}
static uint32_t length(uint32_t q) {
    return uint32_t(ld8(q+ready))+ld8(q+pending);
}
static uint32_t unit(uint32_t address) {
    // The guest return type is a signed 16-bit character.
    return uint32_t(int32_t(int16_t(ld16(address))));
}
static uint32_t peek(uint32_t q,uint32_t dest,uint32_t capacity) {
    std::lock_guard hold(guard);
    if(!valid(q)||!capacity||!dest)return 0;
    const auto n=length(q);
    if(n>cells)return 0;
    const auto count=capacity<n?capacity:n;
    const auto span=2*(count+uint32_t(capacity>n));
    if(!writable_buffer(dest,span)||(dest<q+bytes&&uint64_t(dest)+span>q))return 0;
    for(uint32_t i=0;i<count;++i)st16(dest+2*i,ld16(q+2*i));
    if(capacity>n)st16(dest+2*n,0);
    return n;
}
static uint32_t remove_pending(uint32_t q) {
    std::lock_guard hold(guard);
    if(!valid(q)||!ld8(q+pending))return 0;
    const auto n=length(q);
    if(n>cells)return 0;
    st8(q+pending,ld8(q+pending)-1);
    return unit(q+2*(n-1));
}

// The known AltCode bit may be set or clear for already translated text.
// Don't interpret composition state or modes with other bits set.
static bool direct_text(uint32_t q) {
    return valid(q)&&!(ld32(q+mode)&~initial_mode)&&!ld32(q+auxiliary);
}
static uint32_t append(uint32_t q,uint16_t ch) {
    std::lock_guard hold(guard);
    if(!direct_text(q)||ld8(q+pending))return 0;
    const auto n=ld8(q+ready);
    // The public decoder checks for fewer than five buffered units on input.
    if(n>=cells-1)return 0;
    st16(q+2*n,ch);
    st8(q+ready,n+1);
    return n+1;
}
static uint32_t take(uint32_t q) {
    std::lock_guard hold(guard);
    if(!direct_text(q))return 0;
    const auto n=length(q);
    const auto available=ld8(q+ready);
    if(!available||n>cells)return 0;
    // The pending suffix moves with the ready prefix, but cannot itself
    // be delivered until the guest has finished composing it.
    const auto first=unit(q);
    for(unsigned i=1;i<n;++i)st16(q+2*(i-1),ld16(q+2*i));
    st16(q+2*(n-1),0);
    st8(q+ready,available-1);
    return first;
}
}

HLE(nsyskbd, KPRInitQueue) { cafe_kpr::select_mode(arg(c,0),cafe_kpr::initial_mode); }
HLE(nsyskbd, KPRSetMode) { cafe_kpr::select_mode(arg(c,0),arg(c,1)); }
HLE(nsyskbd, KPRGetMode) {
    std::lock_guard hold(cafe_kpr::guard);
    const auto q=arg(c,0);
    ret(c,cafe_kpr::valid(q)?ld32(q+cafe_kpr::mode):0);
}
HLE(nsyskbd, KPRClearQueue) {
    std::lock_guard hold(cafe_kpr::guard);
    if(cafe_kpr::valid(arg(c,0)))cafe_kpr::reset(arg(c,0));
}
HLE(nsyskbd, KPRRemoveChar) { ret(c,cafe_kpr::remove_pending(arg(c,0))); }
HLE(nsyskbd, KPRLookAhead) { ret(c,cafe_kpr::peek(arg(c,0),arg(c,1),arg(c,2))); }
HLE(nsyskbd, KPRPutChar) { ret(c,cafe_kpr::append(arg(c,0),uint16_t(arg(c,1)))); }
HLE(nsyskbd, KPRGetChar) { ret(c,cafe_kpr::take(arg(c,0))); }
