// SPDX-License-Identifier: MPL-2.0
// Virtual Cafe idle timers. No request can switch off or reconfigure the host.
#include <chrono>
#include <mutex>
namespace idle_policy {
using Clock = std::chrono::steady_clock;
constexpr uint32_t invalid = uint32_t(-29), bad_handle = uint32_t(-28);
constexpr uint32_t base_handle = 0x494d0000u;
enum Parameter : uint32_t {
    inactive, dim, dim_period, apd, apd_period, reset, reset_time, power,
    powered_off, tv, drc, count
};
struct Timer {
    Clock::time_point start = Clock::now();
    uint32_t offset{};
    uint32_t elapsed() const {
        auto n = std::chrono::duration_cast<std::chrono::seconds>(Clock::now()-start).count();
        return uint64_t(n)+offset > UINT32_MAX ? UINT32_MAX : uint32_t(n)+offset;
    }
};
struct Policy { uint32_t value[count] = {0,0,300,0,3600,0,0,0,0,1,1}; };
std::mutex lock;
Policy current, saved;
Timer timers[2];
uint32_t handles{}, home_type{}, home_index{}, events{};
bool buffer(uint32_t p, uint32_t size=4) { return !(p&3) && writable_buffer(p,size); }
uint32_t put(uint32_t p, uint32_t v) {
    if (!buffer(p)) return invalid;
    st32(p,v);
    return 0;
}
uint32_t read(const Policy& source, uint32_t i, uint32_t dest) {
    if (i>=count) return invalid;
    return put(dest, i==inactive && &source==&current ? timers[0].elapsed() : source.value[i]);
}
uint32_t write(Policy& dest, uint32_t i, uint32_t v) {
    if (i>=count) return invalid;
    if (i!=inactive && i!=dim_period && i!=apd_period && i!=reset_time) v = v!=0;
    dest.value[i]=v;
    if (&dest == &current && i==inactive) timers[0]=timers[1]=Timer{Clock::now(),v};
    return 0;
}
uint32_t remaining(uint32_t id, uint32_t dest) {
    if (id>1) return invalid;
    uint32_t total=current.value[id ? apd_period : dim_period], used=timers[id].elapsed();
    return put(dest, !current.value[id ? apd : dim] ? 0x7fffffffu : used<total ? total-used : 0);
}
uint32_t bit(uint32_t h) { return h-base_handle < 32 ? 1u<<(h-base_handle) : 0; }
uint32_t activity(uint32_t state, uint32_t type, uint32_t index) {
    if (state>5) return invalid;
    if (state==0) events=0;
    else {
        constexpr uint32_t mask[] = {0,2,1,64,32,128};
        events |= mask[state];
    }
    if (state==3) { home_type=type; home_index=index; }
    if (state==2 || state==3) timers[0]=timers[1]=Timer{};
    return 0;
}
// Validate all inputs before changing state. Complete accepted IOS requests
// inline, after releasing the lock, so callbacks may re-enter IM.
template<typename F> void request(Cpu* c, unsigned index, F operation) {
    uint32_t cb=arg(c,index), context=arg(c,index+1), sp=c->r[1], result;
    if (!buffer(arg(c,1),0xb4) || (cb && ((cb&3) || !dispatch::lookup(cb) ||
        sp<0x60 || !buffer(sp-0x60,0x60)))) { ret(c,invalid); return; }
    {
        std::lock_guard guard(lock);
        if (!(handles & bit(arg(c,0)))) { ret(c,bad_handle); return; }
        result=operation();
    }
    if (cb && !result) guest_call(c,cb,{result,context});
    ret(c,result);
}
}
HLE(coreinit, IM_Open) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    if (handles==UINT32_MAX) { ret(c,uint32_t(-30)); return; }
    uint32_t i=0;
    while (handles & (1u<<i)) ++i;
    handles|=1u<<i;
    ret(c,base_handle+i);
}
HLE(coreinit, IM_Close) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    uint32_t mask=bit(arg(c,0));
    ret(c,(handles & mask) ? 0 : bad_handle);
    handles &= ~mask;
}
HLE(coreinit, IM_GetParameters) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    uint32_t out=arg(c,0);
    if (!buffer(out,20)) { ret(c,invalid); return; }
    for (uint32_t i : {reset,dim,dim_period,apd,apd_period}) {
        st32(out,current.value[i]);
        out+=4;
    }
    ret(c,0);
}
HLE(coreinit, IM_GetRuntimeParameter) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,read(current,arg(c,0),arg(c,1)));
}
HLE(coreinit, IM_SetRuntimeParameter) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,write(current,arg(c,0),arg(c,1)));
}
HLE(coreinit, IM_GetNvParameterWithoutHandleAndItb) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,read(saved,arg(c,0),arg(c,1)));
}
HLE(coreinit, IM_SetNvParameterWithoutHandleAndItb) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,write(saved,arg(c,0),arg(c,1)));
}
HLE(coreinit, IM_GetTimerRemainingSeconds) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,remaining(arg(c,0),arg(c,1)));
}
HLE(coreinit, IM_GetParameter) {
    using namespace idle_policy;
    request(c,4,[&]{ return read(current,arg(c,2),arg(c,3)); });
}
HLE(coreinit, IM_GetNvParameter) {
    using namespace idle_policy;
    request(c,4,[&]{ return read(saved,arg(c,2),arg(c,3)); });
}
HLE(coreinit, IM_SetParameter) {
    using namespace idle_policy;
    request(c,4,[&]{ return write(current,arg(c,2),arg(c,3)); });
}
HLE(coreinit, IM_SetNvParameter) {
    using namespace idle_policy;
    request(c,4,[&]{ return write(saved,arg(c,2),arg(c,3)); });
}
HLE(coreinit, IM_GetTimerRemaining) {
    using namespace idle_policy;
    request(c,4,[&]{ return remaining(arg(c,2),arg(c,3)); });
}
HLE(coreinit, IM_SetTimerElpasedSeconds) {
    using namespace idle_policy;
    request(c,4,[&]{
        if (arg(c,2)>1) return invalid;
        timers[arg(c,2)]={Clock::now(),arg(c,3)};
        return 0u;
    });
}
HLE(coreinit, IM_GetHomeButtonParams) {
    using namespace idle_policy;
    request(c,3,[&]{
        auto p=arg(c,2);
        if (!buffer(p,8)) return invalid;
        st32(p,home_type); st32(p+4,home_index);
        return 0u;
    });
}
HLE(coreinit, IM_SetHomeButtonParams) {
    using namespace idle_policy;
    request(c,3,[&]{
        auto p=arg(c,2);
        if (!buffer(p,8)) return invalid;
        home_type=ld32(p); home_index=ld32(p+4);
        return 0u;
    });
}
HLE(coreinit, IM_SetDeviceState) {
    idle_policy::request(c,3,[&]{ return idle_policy::activity(arg(c,2),4,0); });
}
HLE(coreinit, IM_SetDeviceStateEx) {
    using namespace idle_policy;
    request(c,3,[&]{
        auto p=arg(c,2);
        if (!buffer(p,12)) return invalid;
        return activity(ld32(p),ld32(p+4),ld32(p+8));
    });
}
HLE(coreinit, IM_SetSystemPolicy) {
    using namespace idle_policy;
    request(c,2,[]{ current=saved; timers[0]=timers[1]=Timer{}; return 0u; });
}
HLE(coreinit, IM_GetEventNotify) {
    using namespace idle_policy;
    request(c,3,[&]{
        if (!events) return uint32_t(-10); // IOS_ERROR_NOTREADY, no borrowed request retained
        auto result=put(arg(c,2),events);
        if (!result) events=0;
        return result;
    });
}
HLE(coreinit, IM_CancelGetEventNotify) {
    idle_policy::request(c,2,[]{ return uint32_t(-6); }); // no outstanding asynchronous waiter
}
HLE(coreinit, IMGetDimEnableDRC) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,read(current,drc,arg(c,0)));
}
HLE(coreinit, IMGetDimEnableTV) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,read(current,tv,arg(c,0)));
}
HLE(coreinit, IMGetDimPeriod) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,read(current,dim_period,arg(c,0)));
}
HLE(coreinit, IMIsDimEnabled) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,read(current,dim,arg(c,0)));
}
HLE(coreinit, IMIsAPDEnabled) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,read(current,apd,arg(c,0)));
}
HLE(coreinit, IMIsAPDEnabledBySysSettings) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,read(saved,apd,arg(c,0)));
}
HLE(coreinit, IMEnableDim) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,write(current,dim,1));
}
HLE(coreinit, IMDisableDim) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,write(current,dim,0));
}
HLE(coreinit, IMEnableAPD) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,write(current,apd,1));
}
HLE(coreinit, IMDisableAPD) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,write(current,apd,0));
}
HLE(coreinit, IMSetDimEnableDRC) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,write(current,drc,arg(c,0)));
}
HLE(coreinit, IMSetDimEnableTV) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,write(current,tv,arg(c,0)));
}
HLE(coreinit, IMStartAPDVideoMode) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,write(current,apd_period,14400));
}
HLE(coreinit, IMGetAPDPeriod) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,read(current,apd_period,arg(c,0)));
}
HLE(coreinit, IMGetTimeBeforeAPD) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,remaining(1,arg(c,0)));
}
HLE(coreinit, IMGetTimeBeforeDimming) {
    using namespace idle_policy;
    std::lock_guard guard(lock);
    ret(c,remaining(0,arg(c,0)));
}
