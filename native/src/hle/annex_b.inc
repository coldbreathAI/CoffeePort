// SPDX-License-Identifier: MPL-2.0
// Guest offsets are relative to the original Annex B buffer. Never read a
// speculative word past the last byte, including at a MEM2 boundary.
namespace annex_b {
constexpr uint32_t invalid = 0x1010000, missing = 0x1000000;
enum class Query { start, idr, skippable, length };
void scan(Cpu* c, Query query) {
    const bool length = query == Query::length;
    const auto p=arg(c,length), size=arg(c,length+1);
    const auto first=length ? arg(c,3) : 0u, out=arg(c,length ? 4 : 2);
    if (size<4 || size>INT32_MAX || first>=size || !cafe_sync::mapped(p,size) ||
        (out & 3) || !writable_buffer(out,4) || (length && !writable_buffer(arg(c,0),4))) {
        ret(c,invalid); return;
    }
    auto finish=[&](uint32_t value){ st32(out,value); ret(c,0); };
    uint32_t sps=size, pps=size, zeros=0;
    bool seen=false, referenced=false, slice=false;
    for (uint32_t i=first;i+1<size;++i) {
        uint8_t byte=ld8(p+i);
        if (!byte) { ++zeros; continue; }
        if (byte!=1 || zeros<2) { zeros=0; continue; }
        const uint32_t start=i-(zeros>2 ? 3 : 2);
        zeros=0;
        uint8_t header=ld8(p+(++i)), type=header & 31;
        if ((header&0x80) || !type) { ret(c,missing); return; }
        seen=true;
        referenced |= (header&0x60)!=0;
        if (type==7) {
            if (query==Query::start) { finish(start); return; }
            sps=start;
        }
        if (type==8) pps=start;
        if (type==1) pps=sps=size;
        if (type==5 && query==Query::idr) {
            uint32_t pos=sps<pps ? sps : pps;
            finish(pos<size ? pos : start); return;
        }
        if (!length) continue;
        // A leading one bit is the unsigned Exp-Golomb code for
        // first_mb_in_slice == 0. Keep additional slices in this unit.
        const bool vcl=type==1 || type==2 || type==5;
        if (vcl && i+1==size) { ret(c,missing); return; }
        if (slice && ((vcl && (ld8(p+i+1)&128)) || (type>=6 && type<=9) ||
                      (type>=14 && type<=18))) {
            finish(start-first); return;
        }
        slice |= vcl;
    }
    if (length && slice) finish(size-first);
    else if (query==Query::skippable && seen) finish(!referenced);
    else ret(c,missing);
}
}
HLE(h264, H264DECFindDecstartpoint) { annex_b::scan(c,annex_b::Query::start); }
HLE(h264, H264DECFindIdrpoint) { annex_b::scan(c,annex_b::Query::idr); }
HLE(h264, H264DECCheckDecunitLength) { annex_b::scan(c,annex_b::Query::length); }
HLE(h264, H264DECCheckSkipableFrame) { annex_b::scan(c,annex_b::Query::skippable); }
