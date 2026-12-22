// SPDX-License-Identifier: MPL-2.0
// Isolated storage for the two guest controller slots. The public Cafe
// CCRCDCUicConfigId table defines each writable field and its exact size.
namespace station {
struct Field { uint8_t id; uint16_t offset; uint8_t size; };
constexpr Field fields[] = {
    {0,0x200,3}, {2,0x20d,6}, {3,0x213,14}, {5,0x244,18},
    {7,0x203,3}, {8,0x206,3}, {9,0x256,6}, {10,0x289,12},
    {11,0x262,6}, {12,0x268,6}, {13,0x26e,6}, {14,0x274,3},
    {15,0x277,15}, {16,0x286,3}, {17,0x25c,6}, {18,0x295,3},
    {19,0x298,3}, {20,0x29b,3}, {21,0x29e,3}, {22,0x2a1,3},
    {23,0x2a4,3}, {24,0x2a7,4}
};
static uint8_t settings[2][0x300]{};
static uint8_t count=1, secondary=12;
static uint8_t& device(unsigned index) { return index ? secondary : controller; }

static uint32_t cached(Cpu* c, bool write) {
    const auto slot=arg(c,0), offset=arg(c,1), addr=arg(c,2), n=arg(c,3);
    std::lock_guard hold(guard);
    if (!cfg_ready || slot>=count || offset>=0x300 || !n || n>0x300-offset)
        return failed;
    auto* data=settings[slot]+offset;
    if (write) {
        if (!cafe_sync::mapped(addr,n)) return failed;
        std::memcpy(data,mem::ptr(addr),n);
    } else {
        if (!writable_buffer(addr,n)) return failed;
        std::memcpy(mem::ptr(addr),data,n);
    }
    return 0;
}
static uint32_t dump(Cpu* c) {
    const auto slot=arg(c,0)-2, dst=arg(c,1);
    std::lock_guard hold(guard);
    if (slot>=count || !cfg_ready || !writable_buffer(dst,0x304)) return failed;
    st32(dst,0);
    std::memcpy(mem::ptr(dst+4),settings[slot],0x300);
    return 0;
}
static uint32_t configure(Cpu* c, bool clear) {
    const auto slot=arg(c,0)-2, p=arg(c,1);
    std::lock_guard hold(guard);
    if (slot>=count || !cfg_ready) return failed;
    if (clear) {
        for (auto f:fields) std::memset(settings[slot]+f.offset,0,f.size);
        return 0;
    }
    if (!cafe_sync::mapped(p,2)) return failed;
    for (auto f:fields) if (f.id==ld8(p)) {
        if (ld8(p+1)!=f.size || !cafe_sync::mapped(p+2,f.size)) return failed;
        std::memcpy(settings[slot]+f.offset,mem::ptr(p+2),f.size);
        return 0;
    }
    return failed;
}
}
HLE(nsysccr, CCRCFGGetCachedEeprom) { ret(c,station::cached(c,false)); }
HLE(nsysccr, CCRCFGSetCachedEeprom) { ret(c,station::cached(c,true)); }
HLE(nsysccr, CCRCDCPerGetUicEeprom) { ret(c,station::dump(c)); }
HLE(nsysccr, CCRCDCPerGetUicEepromEx) {
    const auto fn=arg(c,2), context=arg(c,3);
    if (!fn || (fn&3) || !dispatch::lookup(fn) || c->r[1]<0x80 ||
        (c->r[1]&3) || !writable_buffer(c->r[1]-0x80,0x80) || station::dump(c)) {
        ret(c,failed); return;
    }
    guest_call(c,fn,{0,context});
    ret(c,0);
}
HLE(nsysccr, CCRCDCPerSetUicConfig) { ret(c,station::configure(c,false)); }
HLE(nsysccr, CCRCDCPerClearUicConfig) { ret(c,station::configure(c,true)); }
HLE(nsysccr, CCRCDCSetMultiDrc) {
    auto n=arg(c,0);
    if (!n || n>2) { ret(c,failed); return; }
    std::lock_guard hold(station::guard);
    station::count=n;
    ret(c,0);
}
HLE(nsysccr, CCRCDCGetMultiDrc) {
    std::lock_guard hold(station::guard);
    station::byte(c,arg(c,0),station::count);
}
// WiiUBrew Avm.rpl: active DRC slots are numbered 0 and 1. AVM
// and CCR share attachment status, distinct from display blanking.
namespace station {
static bool attached(unsigned index) { return index<count && device(index)!=6; }
static unsigned active_count() { return unsigned(attached(0))+unsigned(attached(1)); }
}
HLE(avm, AVMProbeDRCState) {
    std::lock_guard hold(station::guard);
    ret(c,station::attached(arg(c,0)));
}
HLE(avm, AVMProbeDRCNum) {
    std::lock_guard hold(station::guard);
    ret(c,station::active_count());
}
HLE(avm, AVMGetDRCMode) {
    std::lock_guard hold(station::guard);
    video_session::read(c,station::active_count());
}
HLE(nsysccr, CCRCDCDevicePing) {
    std::lock_guard hold(station::guard);
    auto dest=arg(c,0);
    ret(c,dest==1 || station::attached(dest-2) ? 0 : failed);
}
HLE(nn_ccr, __CCRSysInitReattach) {
    std::lock_guard hold(station::guard);
    if (arg(c,0)<station::count) {
        station::device(arg(c,0))=arg(c,0)?12:0;
        station::ccr_ready=true;
    }
}
HLE(nn_ccr, CCRSysDRCShutdown) {
    std::lock_guard hold(station::guard);
    if (!station::ccr_ready) { ret(c,failed); return; }
    for (unsigned i=0;i<station::count;++i) station::device(i)=6;
    ret(c,0);
}
HLE(nsysccr, CCRCDCSysConsoleShutdownInd) {
    std::lock_guard hold(station::guard);
    const auto i=arg(c,0)-2;
    if (i>=station::count) { ret(c,failed); return; }
    station::device(i)=6;
    ret(c,0);
}
