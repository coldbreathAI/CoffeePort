// SPDX-License-Identifier: MPL-2.0
// Guest-only client lists. The port never enumerates the host's USB bus.
#include <vector>
#include "../coffee_keyboard.h"
namespace usb_session {
std::mutex guard;
bool hid{}, kbd{}, adapter{};
std::vector<uint32_t> clients;
uint32_t keys[3]{}, countries[4]{}, connects[8]{}, attach[2]{}, power[2]{}, sample[2]{};
void keyboard(Cpu* c, unsigned first) {
    std::lock_guard hold(guard);
    if (kbd) { ret(c,3); return; }
    for (unsigned i=0;i<3;i++){
        auto fn=arg(c,first+i);
        if(fn&&((fn&3)||!dispatch::lookup(fn)))return ret(c,unavailable);
    }
    for (unsigned i=0;i<3;i++) keys[i]=arg(c,first+i);
    coffee_keyboard::reset(true);
    kbd=true; ret(c,0);
}
template<size_t N> void callback(Cpu* c, uint32_t (&slots)[N]) {
    std::lock_guard hold(guard);
    auto channel=arg(c,0), fn=arg(c,1);
    if (!adapter || channel>=N || (fn && ((fn&3) || !dispatch::lookup(fn)))) { ret(c,0); return; }
    uint32_t old=slots[channel];
    slots[channel]=fn;
    ret(c,old);
}
void detach() {
    clients.clear();
    hid=false;
}
}
HLE(nsyskbd, KBDInit) { usb_session::keyboard(c,1); }
HLE(nsyskbd, KBDSetup) { usb_session::keyboard(c,0); }
HLE(nsyskbd, KBDSetCountry) {
    using namespace usb_session;
    std::lock_guard hold(guard);
    if (!kbd) { ret(c,2); return; }
    if (arg(c,0)>=4 || arg(c,1)>18) { ret(c,4); return; }
    countries[arg(c,0)]=arg(c,1);
    ret(c,0);
}
namespace usb_session {
static void emit_key(uint32_t p,uint32_t channel,coffee_keyboard::Event e){
    st8(p,channel);st8(p+1,e.hid);st32(p+4,e.down?1:0);st32(p+8,0);st16(p+12,e.text);
}
// Run title code on the guest thread, outside both the input and USB locks.
static void pump_keys(Cpu* c,const uint64_t* expected){
    static std::atomic_flag pumping=ATOMIC_FLAG_INIT;
    // Keep callbacks queued until guest_call can reserve its 64-byte frame.
    const auto sp=c->r[1];
    if(!coffee_keyboard::requested.load()||sp<64||(sp&3)||
       !writable_buffer(sp-64,64)||pumping.test_and_set())return;
    struct Release{~Release(){pumping.clear();}} release;
    uint64_t start=0;
    for(unsigned i=0;i<128;++i){
        uint32_t fn{};
        coffee_keyboard::Event e;
        {
            std::lock_guard local(guard);
            std::lock_guard queue(coffee_keyboard::guard);
            if(!kbd||!coffee_keyboard::callbacks.count)return;
            if(!i)start=expected ? *expected : coffee_keyboard::generation;
            if(start!=coffee_keyboard::generation)return;
            e=coffee_keyboard::callbacks.pop();
            fn=keys[e.action];
        }
        if(!fn||!dispatch::lookup(fn))continue;
        static thread_local const auto event=mem::runtime_alloc(16,4);
        if(!writable_buffer(event,16))return;
        // GuestExit must propagate to the guest thread, with no keyboard
        // report left behind in the callback's scratch buffer.
        struct ClearReport {
            uint32_t address;
            ~ClearReport(){std::memset(mem::ptr(address),0,16);}
        } clear{event};
        std::memset(mem::ptr(event),0,16);
        if(e.action==2)emit_key(event,0,e);
        guest_call(c,fn,{event});
    }
}
void poll_keys(Cpu* c){ pump_keys(c,nullptr); }
static void read_keyboard(Cpu* c,bool key) {
    const auto channel=arg(c,0),p=arg(c,1);
    uint64_t start;
    {
        std::lock_guard hold(guard);
        if(!kbd)return ret(c,2);
        if(channel>=4||(!key&&(p&3))||!writable_buffer(p,key?16:4))return ret(c,unavailable);
        std::lock_guard queue(coffee_keyboard::guard);
        start=coffee_keyboard::generation;
    }
    // Invalid queries never drain callbacks. Title code may tear down and
    // reinitialize KBD during a callback. Leave the new queue untouched.
    pump_keys(c,&start);
    std::lock_guard hold(guard);
    if(!kbd)return ret(c,2);
    std::lock_guard queue(coffee_keyboard::guard);
    if(start!=coffee_keyboard::generation)return ret(c,unavailable);
    if(key)emit_key(p,channel,channel?coffee_keyboard::Event{}:coffee_keyboard::events.pop());
    else st32(p,channel==0&&coffee_keyboard::connected?0:1);
    ret(c,0);
}
}
HLE(nsyskbd, KBDGetChannelStatus) { usb_session::read_keyboard(c,false); }
HLE(nsyskbd, KBDGetKey) { usb_session::read_keyboard(c,true); }
HLE(nsyskbd, KBDTeardown) {
    using namespace usb_session;
    std::lock_guard hold(guard);
    if (!kbd) { ret(c,2); return; }
    for (auto& k:keys) k=0;
    for (auto& v:countries) v=0;
    coffee_keyboard::reset(false);
    kbd=false; ret(c,0);
}
HLE(nsyshid, HIDSetup) {
    std::lock_guard hold(usb_session::guard);
    usb_session::hid=true; ret(c,0);
}
HLE(nsyshid, HIDTeardown) {
    std::lock_guard hold(usb_session::guard);
    usb_session::detach(); ret(c,0);
}
HLE(nsyshid, HIDAddClient) {
    using namespace usb_session;
    uint32_t p=arg(c,0), fn=arg(c,1);
    if (!idle_policy::buffer(p,8) || !fn || (fn&3) || !dispatch::lookup(fn)) { ret(c,failed); return; }
    std::lock_guard hold(guard);
    if (!hid || clients.size()>=256) { ret(c,failed); return; }
    for (auto item:clients) if (p+8>item && p<item+8) { ret(c,failed); return; }
    st32(p,clients.empty() ? 0u : clients.back());
    st32(p+4,fn);
    clients.push_back(p); ret(c,0);
}
HLE(nsyshid, HIDDelClient) {
    using namespace usb_session;
    std::lock_guard hold(guard);
    auto p=arg(c,0);
    for (size_t i=0;i<clients.size();i++) if (clients[i]==p) {
        if (i+1<clients.size()) st32(clients[i+1],i ? clients[i-1] : 0);
        st32(p,0); st32(p+4,0);
        clients.erase(clients.begin()+i);
        ret(c,0); return;
    }
    ret(c,failed);
}
HLE(nn_hpad, HPADInit) {
    std::lock_guard hold(usb_session::guard); usb_session::adapter=true; ret(c,0);
}
HLE(nn_hpad, HPADShutdown) {
    using namespace usb_session;
    std::lock_guard hold(guard);
    adapter=false;
    for (auto& fn:connects) fn=0;
    for (unsigned i=0;i<2;i++) attach[i]=power[i]=sample[i]=0;
    ret(c,0);
}
HLE(nn_hpad, HPADGetGGGGStatus) {
    std::lock_guard hold(usb_session::guard);
    if (!usb_session::adapter || arg(c,0)>=2 || !idle_policy::buffer(arg(c,1),12)) { ret(c,failed); return; }
    std::memset(mem::ptr(arg(c,1)),0,12);
    ret(c,0);
}
HLE(nn_hpad, HPADSetConnectCallback) { usb_session::callback(c,usb_session::connects); }
HLE(nn_hpad, HPADSetGgggConnectCallback) { usb_session::callback(c,usb_session::attach); }
HLE(nn_hpad, HPADSetPowerSupplyCallback) { usb_session::callback(c,usb_session::power); }
HLE(nn_hpad, HPADSetSamplingCallback) { usb_session::callback(c,usb_session::sample); }
