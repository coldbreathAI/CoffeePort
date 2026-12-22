// SPDX-License-Identifier: MPL-2.0
// Virtual LED state for the single GamePad. Test patterns temporarily
// override the application pattern and never touch hardware indicators.
namespace guest_led {
struct Light {
    bool on{};
    uint32_t pattern{};
    uint32_t duration{};
};
struct Settings {
    Light regular, preview;
    bool testing{};
    uint8_t power{};
    uint32_t speed{1};
    uint64_t period[2]{};
};
Settings state;
std::mutex guard;
void read(Cpu* c,bool specific) {
    std::lock_guard hold(guard);
    const auto& active=state.testing ? state.preview : state.regular;
    station::byte(c,arg(c,0),active.on && (!specific || active.pattern==arg(c,1)));
}
}
HLE(nn_acp, ACPInitialize) { std::lock_guard hold(guest_led::guard); guest_led::state={}; }
HLE(nn_acp, ACPFinalize) { std::lock_guard hold(guest_led::guard); guest_led::state={}; }
HLE(nn_acp, ACPDrcLedStartTest) { std::lock_guard hold(guest_led::guard); guest_led::state.testing=true; }
HLE(nn_acp, ACPDrcLedStopTest) { std::lock_guard hold(guest_led::guard); guest_led::state.testing=false; }
HLE(nn_acp, ACPGetDrcLedStat) { guest_led::read(c,false); }
HLE(nn_acp, ACPGetDrcLedStatusOfPattern) { guest_led::read(c,true); }
HLE(nn_acp, ACPSetDrcLedDummyPowerStat) {
    std::lock_guard hold(guest_led::guard);
    guest_led::state.power=uint8_t(arg(c,0));
}
HLE(nn_acp, ACPSetDrcLedTimerLength) {
    std::lock_guard hold(guest_led::guard);
    guest_led::state.period[0]=arg64(c,3);
    guest_led::state.period[1]=arg64(c,5);
}
HLE(nn_acp, ACPSetDrcLedTimerSpeed) {
    std::lock_guard hold(guest_led::guard);
    guest_led::state.speed=arg(c,0);
}
HLE(nn_acp, ACPTurnOffDrcLed) { std::lock_guard hold(guest_led::guard); guest_led::state.regular={}; }
HLE(nn_acp, ACPTurnOffDrcLedTest) { std::lock_guard hold(guest_led::guard); guest_led::state.preview={}; }
HLE(nn_acp, ACPTurnOnDrcLed) {
    std::lock_guard hold(guest_led::guard);
    guest_led::state.regular={true,arg(c,1),arg(c,0)};
}
HLE(nn_acp, ACPTurnOnDrcLedTest) {
    std::lock_guard hold(guest_led::guard);
    guest_led::state.preview={true,arg(c,2),arg(c,1)};
}
// One live title in guest slot 1. Start timing on the first valid diary or
// statistics read and discard everything on the last Finalize. No save I/O.
namespace local_diary {
std::mutex guard;
uint32_t active{};
bool adjusting{}, converting{};
constexpr uint64_t minute=60*timebase::kTicksPerSec, day=1440*minute;
constexpr uint32_t count_error=0x00ffffff; // WUT's direct-count overloads

struct Session {
    uint64_t stamp{}, today{}, total{};
    uint16_t first{};
    bool started{};

    bool sample(bool charge=true) {
        // Guest OSTime is signed ticks since 2000. Use a separate CPU for
        // the r3:r4 result so no caller argument is lost.
        Cpu clock{};
        imp_coreinit_OSGetTime(&clock);
        const uint64_t now=arg64(&clock,3), date=now/day;
        if (date>UINT16_MAX) { *this={}; return false; }
        if (!started || date<first) {
            *this={now,0,0,uint16_t(date),true};
            return true;
        }
        const uint64_t delta=charge && now>stamp ? now-stamp : 0;
        constexpr uint64_t limit=UINT32_MAX*minute;
        total=delta>limit-total ? limit : total+delta;
        // Only the current day is exposed. Never bill a clock change,
        // count a rewind as a forward interval or wrap either counter.
        if (date!=stamp/day) today=delta ? now%day : 0;
        else today=delta>day-today ? day : today+delta;
        stamp=now;
        return true;
    }

    // Packed, big-endian layouts in WUT include/nn/pdm/pdm_cpp.h.
    void write(uint32_t p, bool stats) const {
        st64(p,title_catalog::id());
        st32(p+8,uint32_t((stats ? total : today)/minute));
        if (stats) {
            st16(p+12,1); // a single launch, regardless of repeated reads
            st16(p+14,first);
            st16(p+16,uint16_t(stamp/day));
            st16(p+18,0);
        } else {
            st16(p+12,uint16_t(stamp/day));
            st16(p+14,0); // PLAYDIARY_FLAG_DEFAULT
        }
    }
};
Session live;

enum class Kind { diary, stats, log, event };
enum class Query { maximum, length, start };
enum class Form { counted, direct, by_title };
// PlayLog and PlayEvent have opaque payloads. Keep both lists empty.
bool supported(Kind kind) { return kind==Kind::diary || kind==Kind::stats; }
bool present(Kind kind, uint32_t slot) {
    return supported(kind) && slot==1 && title_catalog::id() && title_catalog::id()!=UINT64_MAX;
}
bool valid_slot(uint32_t slot) { return slot>=1 && slot<=12; }

void query(Cpu* c,Kind kind,Query what) {
    std::lock_guard hold(guard);
    const auto out=arg(c,0), slot=arg(c,1);
    if (!active || adjusting || !idle_policy::buffer(out)) return ret(c,unavailable);
    // Existing callers also probe the empty log with slot zero.
    if (what!=Query::maximum && !valid_slot(slot) &&
        !(kind==Kind::log && what==Query::length && !slot)) return ret(c,unavailable);
    const bool entry=what==Query::length && present(kind,slot);
    if (entry && !live.sample()) return ret(c,unavailable);
    st32(out,what==Query::maximum ? supported(kind) : entry);
    ret(c,0);
}

void read(Cpu* c,Kind kind,Form form=Form::counted) {
    std::lock_guard hold(guard);
    const bool counted=form==Form::counted, single=form==Form::by_title;
    const unsigned i=counted ? 1 : 0;
    const auto count=arg(c,0), out=arg(c,i), slot=arg(c,i+1);
    const auto amount=single ? 1u : arg(c,i+2);
    const auto error=form==Form::direct ? count_error : unavailable;
    const uint32_t stride=kind==Kind::diary ? 16 : kind==Kind::log ? 24 : 20;
    if (!active || adjusting || !valid_slot(slot) || amount>UINT32_MAX/stride)
        return ret(c,error);
    // Arrays are packed. Only the optional count word requires alignment.
    // Validate the full advertised span and both destinations before writing.
    const auto size=amount ? amount*stride : 1u;
    if (!writable_buffer(out,size) || (counted && (!idle_policy::buffer(count) ||
        (out<count+4 && count<out+size)))) return ret(c,error);
    const bool entry=amount && present(kind,slot);
    if (single && (!entry || arg64(c,5)!=title_catalog::id())) return ret(c,error);
    if (entry) {
        if (!live.sample()) return ret(c,error);
        live.write(out,kind==Kind::stats);
    }
    if (counted) st32(count,entry);
    ret(c,form==Form::direct ? entry : 0);
}
}
HLE(nn_pdm, PDMInitialize) {
    std::lock_guard hold(local_diary::guard);
    if (local_diary::active==UINT32_MAX) return ret(c,unavailable);
    ++local_diary::active;
    ret(c,0);
}
HLE(nn_pdm, PDMFinalize) {
    std::lock_guard hold(local_diary::guard);
    if (local_diary::active && !--local_diary::active) {
        local_diary::adjusting=local_diary::converting=false;
        local_diary::live={};
    }
}
HLE(nn_pdm, PDMCloseAllFiles) {
    std::lock_guard hold(local_diary::guard); local_diary::converting=false;
}
HLE(nn_pdm, PDMNotifySetTimeBeginEvent) {
    std::lock_guard hold(local_diary::guard);
    if (!local_diary::adjusting && local_diary::live.started) local_diary::live.sample();
    local_diary::adjusting=local_diary::active!=0;
}
HLE(nn_pdm, PDMNotifySetTimeEndEvent) {
    std::lock_guard hold(local_diary::guard);
    if (local_diary::adjusting && local_diary::live.started) local_diary::live.sample(false);
    local_diary::adjusting=false;
}
HLE(nn_pdm, Convert__Q2_2nn3pdmFi) {
    std::lock_guard hold(local_diary::guard);
    local_diary::converting=local_diary::active && !local_diary::adjusting;
    ret(c,local_diary::converting ? 0 : unavailable);
}
HLE(nn_pdm, WaitForConvertDone__Q2_2nn3pdmFv) {
    std::lock_guard hold(local_diary::guard);
    ret(c,local_diary::converting ? 0 : unavailable);
    local_diary::converting=false;
}
HLE(nn_acp, GetDrcLedStatusOfPattern__Q2_2nn3acpFPQ3_2nn3acp12DrcLedStatusQ3_2nn3acp13DrcLedPattern) { hle_impl_nn_acp_ACPGetDrcLedStatusOfPattern(c); }
HLE(nn_acp, SetDrcLedDummyPowerStat__Q2_2nn3acpFUc) { hle_impl_nn_acp_ACPSetDrcLedDummyPowerStat(c); }
HLE(nn_acp, SetDrcLedTimerLength__Q2_2nn3acpFULT1) { hle_impl_nn_acp_ACPSetDrcLedTimerLength(c); }
HLE(nn_acp, SetDrcLedTimerSpeed__Q2_2nn3acpFUi) { hle_impl_nn_acp_ACPSetDrcLedTimerSpeed(c); }
HLE(nn_acp, TurnOffDrcLedTest__Q2_2nn3acpFUc) { hle_impl_nn_acp_ACPTurnOffDrcLedTest(c); }
HLE(nn_acp, TurnOffDrcLed__Q2_2nn3acpFv) { hle_impl_nn_acp_ACPTurnOffDrcLed(c); }
HLE(nn_acp, TurnOnDrcLedTest__Q2_2nn3acpFUcUiQ3_2nn3acp13DrcLedPattern) { hle_impl_nn_acp_ACPTurnOnDrcLedTest(c); }
HLE(nn_acp, TurnOnDrcLed__Q2_2nn3acpFUiQ3_2nn3acp13DrcLedPattern) { hle_impl_nn_acp_ACPTurnOnDrcLed(c); }
HLE(nn_pdm, CloseAllFiles__Q2_2nn3pdmFv) { hle_impl_nn_pdm_PDMCloseAllFiles(c); }
HLE(nn_pdm, Finalize__Q2_2nn3pdmFv) { hle_impl_nn_pdm_PDMFinalize(c); }
HLE(nn_pdm, GetPlayDiaryLength__Q2_2nn3pdmFPii) {
    local_diary::query(c,local_diary::Kind::diary,local_diary::Query::length);
}
HLE(nn_pdm, GetPlayDiaryMaxLength__Q2_2nn3pdmFPi) {
    local_diary::query(c,local_diary::Kind::diary,local_diary::Query::maximum);
}
HLE(nn_pdm, GetPlayDiaryStart__Q2_2nn3pdmFPii) {
    local_diary::query(c,local_diary::Kind::diary,local_diary::Query::start);
}
HLE(nn_pdm, GetPlayDiary__Q2_2nn3pdmFPiPQ3_2nn3pdm9PlayDiaryiT3) {
    local_diary::read(c,local_diary::Kind::diary);
}
HLE(nn_pdm, GetPlayDiary__Q2_2nn3pdmFPQ3_2nn3pdm9PlayDiaryiT2) {
    local_diary::read(c,local_diary::Kind::diary,local_diary::Form::direct);
}
HLE(nn_pdm, GetPlayEventMaxLength__Q2_2nn3pdmFPi) {
    local_diary::query(c,local_diary::Kind::event,local_diary::Query::maximum);
}
HLE(nn_pdm, GetPlayEvent__Q2_2nn3pdmFPiPQ3_2nn3pdm9PlayEventiT3) {
    local_diary::read(c,local_diary::Kind::event);
}
HLE(nn_pdm, GetPlayLogLength__Q2_2nn3pdmFPii) {
    local_diary::query(c,local_diary::Kind::log,local_diary::Query::length);
}
HLE(nn_pdm, GetPlayLogMaxLength__Q2_2nn3pdmFPi) {
    local_diary::query(c,local_diary::Kind::log,local_diary::Query::maximum);
}
HLE(nn_pdm, GetPlayLogStart__Q2_2nn3pdmFPii) {
    local_diary::query(c,local_diary::Kind::log,local_diary::Query::start);
}
HLE(nn_pdm, GetPlayLog__Q2_2nn3pdmFPiPQ3_2nn3pdm7PlayLogiT3) {
    local_diary::read(c,local_diary::Kind::log);
}
HLE(nn_pdm, GetPlayLog__Q2_2nn3pdmFPQ3_2nn3pdm7PlayLogiT2) {
    local_diary::read(c,local_diary::Kind::log,local_diary::Form::direct);
}
HLE(nn_pdm, GetPlayStatsLength__Q2_2nn3pdmFPii) {
    local_diary::query(c,local_diary::Kind::stats,local_diary::Query::length);
}
HLE(nn_pdm, GetPlayStatsMaxLength__Q2_2nn3pdmFPi) {
    local_diary::query(c,local_diary::Kind::stats,local_diary::Query::maximum);
}
HLE(nn_pdm, GetPlayStats__Q2_2nn3pdmFPiPQ3_2nn3pdm9PlayStatsiT3) {
    local_diary::read(c,local_diary::Kind::stats);
}
HLE(nn_pdm, GetPlayStats__Q2_2nn3pdmFPQ3_2nn3pdm9PlayStatsiT2) {
    local_diary::read(c,local_diary::Kind::stats,local_diary::Form::direct);
}
HLE(nn_pdm, GetPlayStatsOfTitleId__Q2_2nn3pdmFPQ3_2nn3pdm9PlayStatsiUL) {
    local_diary::read(c,local_diary::Kind::stats,local_diary::Form::by_title);
}
HLE(nn_pdm, Initialize__Q2_2nn3pdmFv) { hle_impl_nn_pdm_PDMInitialize(c); }
HLE(nn_pdm, NotifySetTimeBeginEvent__Q2_2nn3pdmFv) { hle_impl_nn_pdm_PDMNotifySetTimeBeginEvent(c); }
HLE(nn_pdm, NotifySetTimeEndEvent__Q2_2nn3pdmFv) { hle_impl_nn_pdm_PDMNotifySetTimeEndEvent(c); }
