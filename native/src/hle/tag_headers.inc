// SPDX-License-Identifier: MPL-2.0
// Parses a plain 512-byte guest data structure. This service does not
// operate on physical tags. See WUT ntag/ntag.h and Cemu ntag.cpp.
#include <mutex>
#include <cstring>
namespace cafe_tag {
static std::mutex guard;
struct Format { uint8_t version; uint32_t maker, identity; };
static Format format{};
static uint32_t parse(Cpu* c) {
    constexpr uint32_t invalid=uint32_t(-0x3e1);
    const auto src=arg(c,0);
    if (!cafe_sync::mapped(src,512)) return invalid;
    uint32_t out[4]{arg(c,1),arg(c,2),arg(c,3),arg(c,4)};
    constexpr unsigned size[4]{8,16,16,16};
    for (unsigned i=0;i<4;++i) {
        if (!cafe_peripheral::error_output(out[i]) || !cafe_sync::mapped(out[i],size[i])) return invalid;
        for (unsigned j=0;j<i;++j)
            if (out[i]<out[j]+size[j] && out[j]<out[i]+size[i]) return invalid;
    }
    uint8_t data[512];
    std::memcpy(data,mem::ptr(src),sizeof data);
    auto half=[&](unsigned pos)->uint32_t { return uint32_t(data[pos])<<8 | data[pos+1]; };
    auto word=[&](unsigned pos)->uint32_t { return half(pos)<<16 | half(pos+2); };
    Format f;
    { std::lock_guard hold(guard); f=format; }
    constexpr unsigned info=0x198;
    const auto a=half(info), b=half(info+4);
    if (a>496 || b>496) return invalid;
    if (data[0x24]!=1 || data[info+15]!=f.version) return uint32_t(-0x2710);
    if (word(0x20)!=0x4e4f4654 || half(a)!=0x5257 || half(b)!=0x524f) return uint32_t(-0x270f);
    if (word(a+8)!=f.maker || word(b+8)!=f.maker) return uint32_t(-0x270e);
    if (f.version && (word(a+12)!=f.identity || word(b+12)!=f.identity)) return uint32_t(-0x2709);
    if (half(a+4)+half(b+4)!=0x130) return uint32_t(-0x270d);
    const unsigned offsets[]{0x20,info,a,b};
    for (unsigned i=0;i<4;++i) std::memcpy(mem::ptr(out[i]),data+offsets[i],size[i]);
    return 0;
}
}
HLE(ntag, NTAGSetFormatSettings) {
    const auto p=arg(c,0);
    if (!cafe_sync::mapped(p,0x28)) return;
    std::lock_guard hold(cafe_tag::guard);
    cafe_tag::format={ld8(p),ld32(p+4),ld32(p+8)};
}
HLE(ntag, NTAGParseHeader) { ret(c,cafe_tag::parse(c)); }
