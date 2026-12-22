// SPDX-License-Identifier: MPL-2.0
// Guest sample tables: Cemu snd_user/snd_user.cpp and Decaf snduser2_sp.h.
// Effect workspace sizes: Decaf snduser2_axfx_{chorus,delay,reverb*}.cpp.
// Memory queries use Cafe sample counts, independent of host vector storage.
namespace {
namespace ax_resources {
constexpr uint32_t entry_size = 0x1c;
uint32_t count(uint32_t p) {
    if (!ax_legacy::buffer(p,4)) return 0;
    const auto n=ld32(p);
    if (!n || n>(UINT32_MAX-4)/entry_size || !ax_legacy::buffer(p,4+n*entry_size))
        return 0;
    return n;
}
uint32_t sample_rate() { return ax::frame_samples()*1000/3; }
uint32_t size(double bytes) {
    return bytes>=0 && bytes<=INT32_MAX ? uint32_t(bytes) : 0;
}
uint32_t reverb(uint32_t p, bool high, bool expanded, bool quad = false) {
    const unsigned maximum = high ? (quad ? 0x144 : 0x114) : (quad ? 0xd4 : 0xb8);
    const unsigned standard = high ? (quad ? 0x188 : 0x158) : (quad ? 0x114 : 0xf8);
    const unsigned field = expanded ? maximum : standard;
    if (!ax_legacy::buffer(p, field + 4)) return 0;
    const float seconds = float(ldf32(p + field));
    if (!(seconds >= 0) || !std::isfinite(seconds)) return 0;
    // The Hi network adds one all-pass line per channel (47, 73, 67, 71).
    // Topology lengths agree in Cafe's size query and the Wii IPL Dpl2
    // reconstruction. Only the pre-delay samples depend on renderer rate.
    const float length = seconds * sample_rate() + (high ? 11512.f : 6213.f);
    const auto result = size(4.f * (length * (quad ? 4.f : 3.f) + (high ? (quad ? 258.f : 187.f) : 0.f)));
    if (result && !expanded && !quad) st32(p + maximum, ld32(p + field));
    return result;
}
uint32_t delay(uint32_t p, bool expanded, bool quad) {
    const unsigned channels = quad ? 4 : 3;
    if (expanded) {
        const unsigned field = quad ? 0x40 : 0x38;
        if (!ax_legacy::buffer(p, field + 4)) return 0;
        const float samples = float(ldf32(p + field)) * (sample_rate() / 1000.f);
        return size(4.f * (channels * samples));
    }
    const unsigned field = ax_legacy::controls(ax_legacy::Kind::Delay, quad);
    if (!ax_legacy::buffer(p, field + 4 * channels)) return 0;
    uint64_t ms = 0;
    for (unsigned i = 0; i < channels; ++i) ms += ld32(p + field + 4 * i);
    const auto bytes = 4 * ms * (sample_rate() / 1000);
    return bytes <= INT32_MAX ? uint32_t(bytes) : 0;
}
} // namespace ax_resources
} // namespace

HLE(snd_user, SPGetSoundEntry) {
    const auto p=arg(c,0), i=arg(c,1);
    ret(c,i<ax_resources::count(p) ? p+4+i*ax_resources::entry_size : 0);
}
HLE(snd_user, SPInitSoundTable) {
    const auto p=arg(c,0), samples=arg(c,1), out=arg(c,2);
    const auto count=ax_resources::count(p);
    constexpr auto stride=ax_resources::entry_size;
    if (!count || !cafe_sync::mapped(samples,1) || (out && !ax_legacy::buffer(out,4)) ||
        (out>=p && out<p+4+stride*count)) return;
    // Validate all six type/loop combinations before touching the table.
    // The returned value is the greatest byte offset, not a byte count.
    uint32_t maximum=0;
    for (unsigned i=0; i<count; ++i) {
        const auto entry=p+4+i*stride, type=ld32(entry), last=ld32(entry+16);
        if (type>5 || ld32(entry+20)>last) return;
        const uint64_t end=type<2 ? last/2 : type<4 ? uint64_t(last)*2 : last;
        const unsigned width=type==2 || type==3 ? 2 : 1;
        if (end>UINT32_MAX-width || !cafe_sync::mapped(samples,uint32_t(end)+width)) return;
        maximum=std::max(maximum,uint32_t(end));
    }
    for (unsigned i=0; i<count; ++i) {
        const auto entry=p+4+i*stride;
        if (!(ld32(entry)&1)) {
            st32(entry+8,ld32(entry+20));
            st32(entry+12,0);
        }
    }
    if (out) st32(out,maximum);
}
HLE(snd_user, AXFXChorusExpGetMemSize) { ret(c,12*(ax_resources::sample_rate()/10)); }
HLE(snduser2, AXFXChorusGetMemSize) { ret(c,12*(ax_resources::sample_rate()/10)); }
HLE(snd_user, AXFXDelayExpGetMemSize) { ret(c, ax_resources::delay(arg(c, 0), true, false)); }
HLE(snduser2, AXFXDelayGetMemSize) { ret(c, ax_resources::delay(arg(c, 0), false, false)); }
HLE(snduser2, AXFXReverbHiGetMemSize) { ret(c,ax_resources::reverb(arg(c,0),true,false)); }
HLE(snduser2, AXFXReverbStdGetMemSize) { ret(c,ax_resources::reverb(arg(c,0),false,false)); }
HLE(snd_user, AXFXReverbHiExpGetMemSize) { ret(c,ax_resources::reverb(arg(c,0),true,true)); }
HLE(snd_user, AXFXReverbStdExpGetMemSize) { ret(c,ax_resources::reverb(arg(c,0),false,true)); }
HLE(snduser2, AXFXChorusExpGetMemSizeDpl2) { ret(c, 16 * (ax_resources::sample_rate() / 10)); }
HLE(snduser2, AXFXChorusGetMemSizeDpl2) { ret(c, 16 * (ax_resources::sample_rate() / 10)); }
HLE(snduser2, AXFXDelayExpGetMemSizeDpl2) { ret(c, ax_resources::delay(arg(c, 0), true, true)); }
HLE(snduser2, AXFXDelayGetMemSizeDpl2) { ret(c, ax_resources::delay(arg(c, 0), false, true)); }
HLE(snduser2, AXFXReverbHiExpGetMemSizeDpl2) { ret(c, ax_resources::reverb(arg(c, 0), true, true, true)); }
HLE(snduser2, AXFXReverbHiGetMemSizeDpl2) { ret(c, ax_resources::reverb(arg(c, 0), true, false, true)); }
HLE(snduser2, AXFXReverbStdExpGetMemSizeDpl2) { ret(c, ax_resources::reverb(arg(c, 0), false, true, true)); }
HLE(snduser2, AXFXReverbStdGetMemSizeDpl2) { ret(c, ax_resources::reverb(arg(c, 0), false, false, true)); }
