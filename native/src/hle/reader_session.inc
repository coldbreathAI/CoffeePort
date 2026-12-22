// SPDX-License-Identifier: MPL-2.0
// WUT nn/nfp/nfp_cpp.h. Keep an empty reader in the same process.
// Searching never produces an activation, tag data or a mounted volume.
extern "C" void imp_coreinit_OSInitEvent(Cpu*);
namespace cafe_reader {
constexpr uint32_t module=0xa0000000u | (27u<<20);
constexpr uint32_t invalid=module | 0x3780, wrongState=module | 0x6400;
static std::mutex guard;
static uint32_t state, events[2];
enum class Op { Start, Finish, Search, Stop, State, Activate, Deactivate, Data };
static uint32_t request(Cpu* c, Op op) {
    std::lock_guard hold(guard);
    switch (op) {
    case Op::Start:
        if (state) return wrongState;
        state=1;
        break;
    case Op::Finish:
        if (!state) return wrongState;
        state=events[0]=events[1]=0;
        break;
    case Op::State: return state;
    case Op::Search:
        if (state!=1) return wrongState;
        state=2;
        break;
    case Op::Stop:
        if (state!=2) return wrongState;
        state=1;
        break;
    case Op::Activate: case Op::Deactivate: {
        if (state!=1) return wrongState;
        const auto p=arg(c,0);
        if ((p&3) || !writable_buffer(p,0x24)) return invalid;
        Cpu init{};
        init.r[3]=p;
        init.r[5]=1;
        imp_coreinit_OSInitEvent(&init);
        events[op==Op::Deactivate]=p;
        break;
    }
    case Op::Data:
        return state==2 ? module|0xc800 : wrongState;
    }
    return 0;
}
static uint32_t blank(Cpu* c, uint32_t bytes) {
    const auto p=arg(c,0);
    if (!writable_buffer(p,bytes)) return invalid;
    std::memset(mem::ptr(p),0,bytes);
    return 0;
}
}
