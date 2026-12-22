// SPDX-License-Identifier: MPL-2.0
namespace ax_output_tests {
constexpr uint32_t data=0x88000, out=0x89200, samples=0x8b000, meta=0x8c000;

void controls() {
    call(imp_sndcore2_AXInit);
    assert(resolve("sndcore2","AXGetAuxReturnVolume")==imp_sndcore2_AXGetAuxReturnVolume);
    assert(resolve("sndcore2","AXGetDeviceVolume")==imp_sndcore2_AXGetDeviceVolume);
    std::memset(mem::ptr(out),0xab,32);
    for (unsigned dev=0; dev<3; ++dev) {
        const auto channel=dev==2 ? 3u : 0u;
        assert(!call(imp_sndcore2_AXSetDeviceVolume,{dev,channel,0x7321+dev}));
        assert(!call(imp_sndcore2_AXGetDeviceVolume,{dev,channel,out+2}));
        assert(ld32(out)==0xabab7321+dev && ld32(out+4)==0xabababab);
    }
    assert(call(imp_sndcore2_AXGetDeviceVolume,{1,1,out})==uint32_t(-2));
    assert(call(imp_sndcore2_AXGetDeviceVolume,{1,0,out+1})==uint32_t(-3));
    assert(call(imp_sndcore2_AXGetAuxReturnVolume,{0,0,3,out})==uint32_t(-5));
    assert(!call(imp_snd_core_AXSetAuxReturnVolume,{1,0,2,0x3434}));
    assert(!call(imp_sndcore2_AXGetAuxReturnVolume,{1,0,2,out+6}));
    assert(ld32(out+4)==0xabab3434);
    assert(!call(imp_sndcore2_AXSetDeviceUpsampleStage,{1,1}));
    assert(!call(imp_snd_core_AXGetDeviceUpsampleStage,{1,out}) && ld32(out)==1);
    assert(!call(imp_sndcore2_AXGetDeviceUpsampleStage,{0,out}) && !ld32(out));
    assert(call(imp_sndcore2_AXGetDeviceUpsampleStage,{1,UINT32_MAX})==uint32_t(-3));
    for (unsigned dev = 0; dev < 3; ++dev) {
        assert(!call(imp_sndcore2_AXSetDeviceUpsampleStage,{dev,0xabcd}));
        assert(!call(imp_sndcore2_AXGetDeviceUpsampleStage,{dev,out}) && ld32(out)==1);
    }
    assert(call(imp_sndcore2_AXSetDeviceUpsampleStage,{3,0}) == uint32_t(-1));
    assert(call(imp_sndcore2_AXGetDeviceUpsampleStage,{3,out}) == uint32_t(-1));
    assert(!call(imp_sndcore2_AXGetDeviceUpsampleStage,{3,0}));
    assert(call(imp_avm_AVMGetTVAudioMode,{out}) && ld32(out)==2);
    assert(!call(imp_avm_AVMGetTVAudioMode,{out+1}));
    const auto id=call(imp_sndcore2_AXAcquireVoice,{1,0,0});
    assert(id);
    for (unsigned fmt : {ADPCM,PCM16,PCM8}) {
        st16(data,uint16_t(fmt)); st16(data+2,1);
        st32(data+4,10); st32(data+8,78); st32(data+12,14);
        st32(data+16,0x12345678);
        call(imp_snd_core_AXSetVoiceOffsetsEx,{id,data,samples});
        assert(ld32(data+16)==0x12345678 && voice(id)->samples==samples);
        const auto cursor=voice(id)->cur_abs;
        const unsigned delta=fmt==PCM16 ? 2 : fmt==PCM8 ? 4 : 8;
        call(imp_sndcore2_AXGetVoiceOffsetsEx,{id,out,samples+4});
        assert(ld16(out)==fmt && ld16(out+2)==1 && ld32(out+4)==10-delta);
        assert(ld32(out+8)==78-delta && ld32(out+12)==14-delta && ld32(out+16)==samples+4);
        assert(ld32(id+kVpbOffsets+16)==samples+4 && voice(id)->cur_abs==cursor);
        call(imp_sndcore2_AXGetVoiceOffsetsEx,{id,UINT32_MAX-3,samples});
        assert(voice(id)->samples==samples+4);
    }
    call(imp_sndcore2_AXQuit);
}

void source_ranges() {
    // At a scene change one invalid stream must not abort the other voices.
    call(imp_sndcore2_AXInit);
    Cpu cpu{};
    g_output.source = audio::OutputSelect::kTv;
    const auto first = call(imp_sndcore2_AXAcquireVoice, {1,0,0});
    const auto second = call(imp_sndcore2_AXAcquireVoice, {1,0,0});
    st16(samples, 4500);
    st16(data, PCM16);
    st16(data+2, 1);
    st32(data+16, 0x12345678);
    for (auto id : {first,second}) {
        call(imp_sndcore2_AXSetVoiceOffsetsEx, {id,data,samples});
        call(imp_sndcore2_AXSetVoiceSrcType, {id,0});
        voice(id)->tv[0][0].vol=0x8000;
        call(imp_sndcore2_AXSetVoiceState, {id,1});
    }
    voice(first)->cur_abs=UINT32_MAX;
    mix_frame(&cpu);
    mix_frame(&cpu);
    assert(!call(imp_sndcore2_AXIsVoiceRunning, {first}));
    assert(call(imp_sndcore2_AXIsVoiceRunning, {second}));
    assert(audio::captured[120] == 4500);
    assert(ld32(data+16) == 0x12345678);
    for (auto fmt : {PCM8,PCM16,ADPCM}) {
        Voice v{};
        v.state=1;
        v.format=fmt;
        v.cur_abs=base_units(fmt,mem::kMem2End);
        assert(!next_sample(v) && !v.state);
    }
    // ADPCM still uses nibble units when sample data is in upper memory.
    st16(mem::kMem1,0x0178);
    Voice v{};
    v.samples=mem::kMem1;
    v.cur_abs=base_units(ADPCM,v.samples);
    v.end_abs=v.cur_abs+3;
    v.state=1;
    v.format=ADPCM;
    assert(next_sample(v)==14 && v.state);
    assert(next_sample(v)==-16 && !v.state);
    // Saturation after a predictor sum beyond signed 32-bit range.
    v.cur_abs=base_units(ADPCM,v.samples);
    v.state=1;
    v.yn1=v.yn2=v.coef[0]=v.coef[1]=INT16_MIN;
    assert(next_sample(v)==32767);
    call(imp_sndcore2_AXQuit);
}

void output() {
    auto dma = resolve("sndcore2", "AIGetDMAStartAddr");
    auto length = resolve("sndcore2", "AIGetDMALength");
    assert(dma && length && !call(dma) && !call(length));
    call(imp_sndcore2_AXInit);
    assert(!call(dma) && !call(length));
    assert(call(imp_sndcore2_AXGetDeviceFinalOutput,{0,out,576,meta})==uint32_t(-4));
    assert(!call(imp_sndcore2_AXSetDeviceMode,{1,5}));
    assert(!call(imp_sndcore2_AXGetDeviceMode,{1,out}) && ld32(out)==5);
    assert(call(imp_sndcore2_AXSetDeviceMode,{1,3})==uint32_t(-5));
    audio::count=6;
    assert(call(imp_avm_AVMGetTVAudioMode,{out}) && ld32(out)==3);
    assert(!call(imp_sndcore2_AXSetDeviceMode,{0,3}));
    const auto id=call(imp_sndcore2_AXAcquireVoice,{1,0,0});
    st16(data,PCM16); st16(data+2,1); st32(data+16,samples);
    st16(samples,12000);
    call(imp_sndcore2_AXSetVoiceOffsets,{id,data});
    call(imp_sndcore2_AXSetVoiceSrcType,{id,0});
    call(imp_snduser2_MIXInit);
    call(imp_snduser2_MIXSetDeviceSoundMode,{0,4});
    call(imp_snduser2_MIXAssignChannel,{id});
    st16(data+6,127); st16(data+8,127); st16(data+12,uint16_t(-960));
    call(imp_snduser2_MIXInitDeviceControl,{id,0,0,data,0});
    call(imp_snduser2_MIXSetDeviceLFE,{id,0,0,uint32_t(-60)});
    call(imp_snduser2_MIXSetDeviceLFE,{id,1,0,0});
    call(imp_snduser2_MIXUpdateSettings);
    call(imp_sndcore2_AXSetVoiceState,{id,1});
    g_output.source=audio::OutputSelect::kTv;
    Cpu c{};
    mix_frame(&c); mix_frame(&c);
    st32(meta+8,0xaabbccdd); st32(meta+12,0x1234);
    st32(out,1234); st32(out+1728,4321);
    assert(call(imp_snd_core_AXGetDeviceFinalOutput,{0,out,1727,meta})==uint32_t(-11));
    assert(ld32(out)==1234);
    assert(call(imp_sndcore2_AXGetDeviceFinalOutput,{0,out,1728,out+8})==uint32_t(-3));
    assert(call(imp_sndcore2_AXGetDeviceFinalOutput,{0,out,1728,UINT32_MAX-7})==uint32_t(-3));
    assert(!call(imp_sndcore2_AXGetDeviceFinalOutput,{0,out,1728,meta}));
    assert(ld32(meta)==6 && ld32(meta+4)==1 && ld32(meta+16)==1728);
    assert(ld32(meta+8)==0xaabbccdd && ld32(meta+12)==0x1234 && ld32(out+1728)==4321);
    for (unsigned i=0; i<144*6; ++i) assert(int16_t(ld16(out+2*i))==audio::captured[i]);
    assert(audio::captured[600+3]>5990 && audio::captured[600+3]<6030);
    // Both frames were submitted before either query. Address reads must
    // have no side effects on the transfer queue, even inside a callback.
    assert(g_tv_transfer.slot == 2 && g_tv_transfer.bytes == 1728);
    const auto first = call(dma);
    assert(first == g_tv_transfer.base + 2 * TvTransfer::stride);
    assert(first && !(first & 63) && call(length) == 1728);
    assert(call(imp_snd_core_AIGetDMAStartAddr) == first && call(imp_snd_core_AIGetDMALength) == 1728);
    for (unsigned i = 0; i < 144*6; ++i) assert(ld16(first + i*2) == ld16(out + i*2));
    assert(!call(imp_sndcore2_AXSetDeviceMode, {0, 5}));
    mix_frame(&c);
    const auto second = call(dma);
    assert(second && second != first && call(length) == 288);
    for (unsigned i = 0; i < 144*6; ++i) assert(ld16(first + i*2) == ld16(out + i*2));
    assert(!call(imp_sndcore2_AXSetDeviceMode, {0, 0}));
    mix_frame(&c);
    const auto third = call(dma);
    assert(third && third != first && third != second && call(length) == 576);
    mix_frame(&c);
    assert(call(dma) == first && call(length) == 576);
    for (unsigned i = 576; i < 1728; i += 2) assert(!ld16(first + i));
    assert(!call(imp_sndcore2_AXGetDeviceFinalOutput,{1,out,288,meta}));
    assert(ld32(meta)==1 && ld32(meta+16)==288);
    ss::Writer saved;
    ax_ss_save(saved);
    call(imp_snduser2_MIXSetDeviceLFE,{id,0,0,0});
    call(imp_sndcore2_AXSetDeviceMode,{1,0});
    std::string why;
    ss::Reader restored(saved.b.data(),saved.b.size());
    assert(ax_ss_check(restored,why));
    ax_ss_load(restored);
    assert(restored.at_end() && g_edits[0].lfe==-60 && g_pad_mode==5);
    assert(!call(dma) && !call(length));
    for (unsigned i = 0; i < 1728; i += 2) assert(!ld16(first + i));
    mix_frame(&c);
    assert(call(dma) && call(length) == 576);
    call(imp_sndcore2_AXQuit);
    assert(!call(dma) && !call(length));
    assert(call(imp_sndcore2_AXGetDeviceFinalOutput,{1,out,576,meta})==uint32_t(-4));
}

void resources() {
    call(imp_sndcore2_AXInit);
    st32(data,6);
    for (unsigned i=0; i<6; ++i) {
        const auto p=data+4+28*i;
        st32(p,i); st32(p+8,20); st32(p+12,50); st32(p+16,100); st32(p+20,i);
        assert(call(imp_snduser2_SPGetSoundEntry,{data,i})==p);
    }
    assert(!call(imp_snd_user_SPGetSoundEntry,{data,6}));
    call(imp_snd_user_SPInitSoundTable,{data,samples,out});
    assert(ld32(out)==200);
    for (unsigned i=0; i<6; ++i) {
        const auto p=data+4+28*i;
        assert(ld32(p+8)==(i&1 ? 20u : i) && ld32(p+12)==(i&1 ? 50u : 0u));
    }
    st32(data,UINT32_MAX);
    assert(!call(imp_snduser2_SPGetSoundEntry,{data,0}));
    st32(data,6); st32(data+4+5*28,9); st32(data+12,45);
    call(imp_snduser2_SPInitSoundTable,{data,samples,out});
    assert(ld32(data+12)==45);
    std::memset(mem::ptr(data),0,0x200);
    assert(call(imp_snduser2_AXFXChorusExpGetMemSize,{data})==38400);
    assert(call(imp_snduser2_AXFXChorusGetMemSize,{data})==38400);
    st32(data+0x40,3); st32(data+0x44,7); st32(data+0x48,9);
    assert(call(imp_snduser2_AXFXDelayGetMemSize,{data})==19*128);
    stf32(data+0x38,1.5f);
    assert(call(imp_snduser2_AXFXDelayExpGetMemSize,{data})==576);
    stf32(data+0xf8,.125f); stf32(data+0x158,.0625f);
    assert(call(imp_snduser2_AXFXReverbStdGetMemSize,{data})==12*(6213+4000));
    assert(call(imp_snduser2_AXFXReverbStdExpGetMemSize,{data})==12*(6213+4000));
    assert(call(imp_snduser2_AXFXReverbHiGetMemSize,{data})==12*(11512+2000)+748);
    assert(call(imp_snduser2_AXFXReverbHiExpGetMemSize,{data})==12*(11512+2000)+748);
    st32(data+0x38,0x7fc00000); st32(data+0x40,UINT32_MAX);
    assert(!call(imp_snduser2_AXFXDelayExpGetMemSize,{data}));
    assert(!call(imp_snduser2_AXFXDelayGetMemSize,{data}));
    assert(!call(imp_snduser2_AXFXReverbStdGetMemSize,{UINT32_MAX-3}));
    call(imp_sndcore2_AXQuit);
    st32(data,1);
    assert(!call(imp_sndcore2_AXInitWithParams,{data}));
    assert(call(imp_snd_user_AXFXChorusExpGetMemSize,{data})==57600);
    call(imp_sndcore2_AXQuit);
}
} // namespace ax_output_tests
