// SPDX-License-Identifier: MPL-2.0
// Local NDM lifecycle. One client process owns its three foreground service
// counters. This state never starts a host task or changes network policy.
namespace ndm_session {
struct State {
    uint32_t users{}, resumeHolds{}, schedulerHolds{};
    std::array<uint32_t,3> holds{};
    bool pendingConnect{};
};
static State state;
static std::mutex guard;
static void init(Cpu* c) {
    std::lock_guard hold(guard);
    if(state.users==UINT32_MAX)return ret(c,unavailable);
    ++state.users;
    ret(c,0);
}
static void finish(Cpu* c) {
    std::lock_guard hold(guard);
    if(!state.users)return ret(c,unavailable);
    if(!--state.users)state={};
    ret(c,0);
}
static void change(Cpu* c,bool pause) {
    std::lock_guard hold(guard);
    if(!state.users)return ret(c,unavailable);
    auto next=state.holds;
    for(unsigned i=0;i<next.size();++i) if(arg(c,0)&(1u<<i)){
        if(pause){
            if(next[i]>=INT32_MAX-state.schedulerHolds)return ret(c,unavailable);
            ++next[i];
        }else if(next[i])--next[i];
    }
    state.holds=next;
    ret(c,0);
}
static void gate(Cpu* c,bool disable) {
    std::lock_guard hold(guard);
    if(!state.users)return ret(c,unavailable);
    if(disable){
        if(state.resumeHolds==INT32_MAX)return ret(c,unavailable);
        ++state.resumeHolds;
    }else if(state.resumeHolds){
        --state.resumeHolds;
#ifdef NEXO_GENERIC
        if(!state.resumeHolds && !state.schedulerHolds && state.pendingConnect){
            state.pendingConnect=false;
            return cafe_net_session::connect(c);
        }
#endif
    }
    ret(c,0);
}
static void query(Cpu* c,bool status) {
    std::lock_guard hold(guard);
    unsigned i=arg(c,1);
    if(!state.users||i>=state.holds.size())return ret(c,unavailable);
    auto n=state.holds[i]+state.schedulerHolds;
    reply_word(c,status?((n||state.resumeHolds||!background_enabled.load())?3u:1u):n);
}
static void scheduler(Cpu* c){
    std::lock_guard hold(guard);
    if(!state.users)return ret(c,unavailable);
    reply_word(c,state.schedulerHolds);
}
#ifdef NEXO_GENERIC
// Bulk pauses have their own nesting level. A paired resume must not
// consume a hold acquired explicitly with SuspendDaemons(mask).
static void suspend_all(Cpu* c,bool wirelessOnly){
    std::lock_guard hold(guard);
    if(!state.users)return ret(c,unavailable);
    for(auto count:state.holds)
        if(state.schedulerHolds>=INT32_MAX-count)return ret(c,unavailable);
    ++state.schedulerHolds;
    // The local AC implementation has no connected wireless interface.
    // The conditional form leaves a wired or offline AC session intact.
    if(!wirelessOnly)cafe_net_session::closed.store(true);
    ret(c,0);
}
static void resume_all(Cpu* c){
    std::lock_guard hold(guard);
    if(!state.users||!state.schedulerHolds)return ret(c,unavailable);
    --state.schedulerHolds;
    if(state.schedulerHolds)return ret(c,0);
    // A resume gate can outlive the last scheduler hold. Defer the local
    // AC attempt until the final gate opens instead of dropping the request.
    state.pendingConnect=state.resumeHolds!=0;
    if(state.pendingConnect)return ret(c,0);
    // Propagate the AC result, including failure to establish a connection.
    cafe_net_session::connect(c);
}
#endif
}
HLE(nn_ndm,GetSchedulerDisableCount__Q2_2nn3ndmFPi) { ndm_session::scheduler(c); }
#ifdef NEXO_GENERIC
HLE(nn_ndm,SuspendDaemonsAndDisconnect__Q2_2nn3ndmFv) { ndm_session::suspend_all(c,false); }
HLE(nn_ndm,SuspendDaemonsAndDisconnectIfWireless__Q2_2nn3ndmFv) { ndm_session::suspend_all(c,true); }
HLE(nn_ndm,ResumeDaemonsAndConnect__Q2_2nn3ndmFv) { ndm_session::resume_all(c); }
#endif
HLE(nn_ndm,Initialize__Q2_2nn3ndmFv) { ndm_session::init(c); }
HLE(nn_ndm,NDMInitialize) { ndm_session::init(c); }
HLE(nn_ndm,Finalize__Q2_2nn3ndmFv) { ndm_session::finish(c); }
HLE(nn_ndm,NDMFinalize) { ndm_session::finish(c); }
HLE(nn_ndm,IsInitialized__Q2_2nn3ndmFv) {
    std::lock_guard hold(ndm_session::guard);
    ret(c,ndm_session::state.users!=0);
}
HLE(nn_ndm,ResumeDaemons__Q2_2nn3ndmFUi) { ndm_session::change(c,false); }
HLE(nn_ndm,SuspendDaemons__Q2_2nn3ndmFUi) { ndm_session::change(c,true); }
HLE(nn_ndm,DisableResumeDaemons__Q2_2nn3ndmFv) { ndm_session::gate(c,true); }
HLE(nn_ndm,EnableResumeDaemons__Q2_2nn3ndmFv) { ndm_session::gate(c,false); }
HLE(nn_ndm,NDMDisableResumeDaemons) { ndm_session::gate(c,true); }
HLE(nn_ndm,NDMEnableResumeDaemons) { ndm_session::gate(c,false); }
HLE(nn_ndm,GetDaemonStatus__Q2_2nn3ndmFPQ4_2nn3ndm7IDaemon6StatusQ4_2nn3ndm4Cafe10DaemonName) { ndm_session::query(c,true); }
HLE(nn_ndm,GetDaemonDisableCountByProcess__Q2_2nn3ndmFPiQ4_2nn3ndm4Cafe10DaemonName) { ndm_session::query(c,false); }
HLE(nn_ndm,GetDaemonDisableCount__Q2_2nn3ndmFPiQ4_2nn3ndm4Cafe10DaemonName) { ndm_session::query(c,false); }
