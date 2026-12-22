// SPDX-License-Identifier: MPL-2.0
// devkitPro/wut sndcore2/core.h, voice.h, device.h, drcvs.h.
// AXDSPADPCM and mixer selection follow Cemu snd_core/ax.h and ax_mix.cpp.
namespace ax {
unsigned frame_samples() {
    std::lock_guard lk(g_ax_mutex);
    return unsigned(input_samples());
}
}

// Decaf sndcore2_config.cpp documents AXPrepareEfxData(void*, uint32_t)
// as a cache-coherency operation. The host mixer shares guest memory. A
// fence orders the effect writes without clearing or copying the samples.
static void prepare_effect_data(Cpu* c) {
    const auto p = arg(c, 0), size = arg(c, 1);
    if (size && cafe_sync::mapped(p, size)) std::atomic_thread_fence(std::memory_order_seq_cst);
}
HLE(sndcore2, AXPrepareEfxData) { prepare_effect_data(c); }

// coreinit/transition.h. Process-local transfer storage only. This does
// not attempt to decode an undocumented cross-title stream. Limit the
// total cost of repeated growth by doubling the reservation on demand.
namespace ax_transition {
std::mutex gate;
uint32_t storage=0, size=0, capacity=0;
}
HLE(coreinit, __OSSetTransitionAudioSize) {
    namespace t=ax_transition;
    const auto n=arg(c,0);
    if (n>4u*1024*1024) return;
    std::lock_guard guard(t::gate);
    if (n>t::capacity) {
        uint32_t cap=4096;
        while (cap<n) cap*=2;
        const auto p=mem::runtime_alloc(cap,64);
        if (t::size) {
            std::memcpy(mem::ptr(p),mem::ptr(t::storage),t::size);
            std::memset(mem::ptr(t::storage),0,t::size);
        }
        t::storage=p;
        t::capacity=cap;
    }
    const auto first=std::min(n,t::size), last=std::max(n,t::size);
    if (first!=last) std::memset(mem::ptr(t::storage+first),0,last-first);
    t::size=n;
}
HLE(coreinit, __OSGetTransitionAudioBuffer) {
    const auto p=arg(c,0),n=arg(c,1);
    if (!valid_aux_output(p) || !valid_aux_output(n) || p==n) { ret(c,-1); return; }
    std::lock_guard guard(ax_transition::gate);
    st32(p,ax_transition::size ? ax_transition::storage : 0);
    st32(n,ax_transition::size);
    ret(c,ax_transition::size ? 0 : -1);
}
// WiiUBrew, Sndcore2.rpl: current 3 ms renderer parameters.
HLE(sndcore2, AXGetCurrentParams) {
    const auto p=arg(c,0);
    if (!valid_aux_output(p) || !cafe_sync::mapped(p,12)) return;
    std::lock_guard lk(g_ax_mutex);
    st32(p,g_renderer.high_rate);
    st32(p+4,0);
    st32(p+8,g_renderer.pipeline);
}
HLE(sndcore2, AXIsAudioOutReady) {
    std::lock_guard lk(g_ax_mutex);
    ret(c,g_running.load() && g_ax_worker);
}
HLE(snd_core, AXInitWithParams) {
    const auto p=arg(c,0);
    if (g_running.load()) { ret(c,-1); return; }
    if ((p&3) || !cafe_sync::mapped(p,12)) { ret(c,-2); return; }
    const auto rate=ld32(p), pipeline=ld32(p+8);
    if (rate>1) { ret(c,-2); return; }
    if (ld32(p+4)) { ret(c,-3); return; }
    if (pipeline>1) { ret(c,-4); return; }
    // The host schedules both pipeline modes in a single 3 ms pass.
    start_renderer(rate,pipeline);
    ret(c,g_running.load() ? 0 : -1);
}
HLE(snd_core, AXInitEx) { if (!arg(c,0)) start_renderer(0,0); }
HLE(snd_core, AXGetRendererFreq) { std::lock_guard lk(g_ax_mutex); ret(c,g_renderer.high_rate); }
HLE(snd_core, AXSetVoiceInitialTimeDelay) {
    std::lock_guard lk(g_ax_mutex);
    auto* v=writable_voice(c);
    if (!v) { ret(c,-4); return; }
    g_renderer.delay[v-g_voices]=uint16_t(arg(c,1));
    ret(c,0);
}
// DSP and PPC voices use the same host renderer. Preserve the requested
// selection on each acquired voice independently of the current default.
HLE(snd_core, AXSetDefaultMixerSelect) {
    const auto choice=arg(c,0);
    if (choice>2) { ret(c,-5); return; }
    std::lock_guard lk(g_ax_mutex);
    g_renderer.mixer=uint8_t(choice);
    ret(c,0);
}
HLE(snd_core, AXGetDefaultMixerSelect) {
    std::lock_guard lk(g_ax_mutex);
    ret(c,g_renderer.mixer);
}
HLE(snd_core, AXSetVoiceMixerSelect) {
    std::lock_guard lk(g_ax_mutex);
    auto* v=writable_voice(c);
    if (!v) { ret(c,-4); return; }
    if (arg(c,1)>2) { ret(c,-5); return; }
    g_renderer.voice_mixer[v-g_voices]=uint8_t(arg(c,1));
    ret(c,0);
}
HLE(snd_core, AXGetVoiceMixerSelect) {
    std::lock_guard lk(g_ax_mutex);
    const auto* v=voice(arg(c,0));
    ret(c,v ? g_renderer.voice_mixer[v-g_voices] : -4);
}
HLE(snd_core, AXSetDeviceLinearUpsampler) {
    const auto dev=arg(c,0);
    if (dev>1 || arg(c,1)!=0 || arg(c,2)>1) { ret(c,-5); return; }
    std::lock_guard lk(g_ax_mutex);
    g_renderer.linear[dev]=uint8_t(arg(c,2));
    ret(c,0);
}
namespace {
void drc_parameter(Cpu* c,float (&field)[2],float high) {
    const auto device=arg(c,0);
    const float f=float(c->f[1].ps0);
    if (device>1 || !(f>=0 && f<=high)) { ret(c,-5); return; }
    std::lock_guard lk(g_ax_mutex);
    field[device]=f;
    ret(c,0);
}
} // namespace
HLE(snd_core, AXSetDRCVSOutputGain) { drc_parameter(c,g_renderer.gain,4.f); }
HLE(snd_core, AXSetDRCVSDownmixBalance) { drc_parameter(c,g_renderer.balance,1.f); }
HLE(snd_core, AXSetDRCVSSurroundDepth) { drc_parameter(c,g_renderer.depth,2.f); }
HLE(snd_core, AXSetDRCVSLimiterThreshold) {
    const float level=float(c->f[1].ps0);
    if (!(level>0 && level<=1)) { ret(c,-5); return; }
    std::lock_guard lk(g_ax_mutex);
    g_renderer.threshold=level;
    ret(c,0);
}
HLE(snd_core, AXSetDRCVSLimiter) {
    std::lock_guard lk(g_ax_mutex);
    g_renderer.limiter=bool(arg(c,0));
    ret(c,0);
}
HLE(snd_core, AXDecodeAdpcmData) {
    const auto input=arg(c,0), info=arg(c,1), requested=arg(c,2), output=arg(c,3);
    ret(c,0);
    if (!requested || requested>INT32_MAX || (info&3) || !cafe_sync::mapped(info,0x60) ||
        (output&1) || output<mem::kMem2Start ||
        (output>=mem::kRuntimeEnd && output<mem::kFgBucket) ||
        !cafe_sync::mapped(output,2*requested)) return;
    const auto count=ld32(info), nibbles=ld32(info+4), loop=ld32(info+16), end=ld32(info+20);
    const auto repeat=ld16(info+12);
    auto cursor=ld32(info+24);
    const uint64_t expected=uint64_t(count)+2*((uint64_t(count)+13)/14);
    if (!count || expected!=nibbles || ld16(info+14)!=ADPCM || repeat>1 ||
        cursor>end || end>=nibbles || (repeat && loop>end) ||
        !cafe_sync::mapped(input,nibbles/2+(nibbles&1))) return;
    int16_t coefs[16];
    for (unsigned i=0;i<16;++i) coefs[i]=int16_t(ld16(info+28+2*i));
    int32_t h1=int16_t(ld16(info+64)), h2=int16_t(ld16(info+66));
    uint16_t scale=ld16(info+62);
    uint32_t written=0;
    while (written<requested) {
        if ((cursor&15)<2) {
            scale=*mem::ptr(input+(cursor>>1));
            cursor=(cursor&~15u)+2;
        }
        if (cursor>end || scale>=128) break;
        const unsigned byte=*mem::ptr(input+(cursor>>1));
        const int residual=int((cursor&1 ? byte&15 : byte>>4)^8)-8;
        const unsigned k=(scale>>4)*2;
        const int64_t predicted=int64_t(h1)*coefs[k]+int64_t(h2)*coefs[k+1];
        const int64_t next=(predicted+1024)>>11;
        const int64_t scaled=residual*(1<<(scale&15));
        h2=h1;
        h1=int32_t(std::clamp<int64_t>(next+scaled,-32768,32767));
        st16(output+2*written++,uint16_t(h1));
        if (++cursor>end) {
            if (!repeat) break;
            cursor=loop;
            scale=ld16(info+68);
            h1=int16_t(ld16(info+70));
            h2=int16_t(ld16(info+72));
        }
    }
    ret(c,written);
}
