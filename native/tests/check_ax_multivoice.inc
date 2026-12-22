// SPDX-License-Identifier: MPL-2.0
// Registry, ABI, sample mixing and group ownership with synthetic guest data.
namespace multi_cases {
constexpr uint32_t header=0x88000, out=0x88200, input=0x88400, pcm=0x88a00;
uint32_t group(unsigned channels, unsigned priority=5, unsigned callback=0) {
    st16(header+0x4a, uint16_t(channels));
    st32(out, 0xdec0de);
    const auto rc = call(imp_sndcore2_AXAcquireMultiVoice,{priority,callback,0xdecaf,header,out});
    if (rc) {
        assert(ld32(out)==0xdec0de);
        return rc;
    }
    const auto address = ld32(out);
    assert(address && ld32(address)==1 && ld32(address+4)==channels);
    for (unsigned i=0; i<6; ++i) {
        const auto vpb = ld32(address+8+4*i);
        if (i>=channels) { assert(!vpb); continue; }
        assert(voice(vpb));
        assert(ld32(vpb+kVpbPriority)==priority && ld32(vpb+kVpbCallbackEx)==callback);
        assert(ld32(vpb+kVpbUser)==0xdecaf && !ld32(vpb+kVpbCallback));
    }
    return address;
}

void channels() {
    for (const char* name : {"AXAcquireMultiVoice","AXFreeMultiVoice","AXGetMultiVoiceReformatBufferSize",
                             "AXSetMultiVoiceType","AXSetMultiVoiceAdpcm","AXSetMultiVoiceAdpcmLoop",
                             "AXSetMultiVoiceSrcType","AXSetMultiVoiceOffsets","AXSetMultiVoiceVe",
                             "AXSetMultiVoiceSrcRatio","AXSetMultiVoiceSrc","AXSetMultiVoiceLoop",
                             "AXSetMultiVoiceState","AXIsMultiVoiceRunning","AXSetMultiVoiceDeviceMix"}) {
        assert(resolve("sndcore2",name) && !resolve("snd_core",name));
    }
    assert(group(2)==uint32_t(-22));
    call(imp_sndcore2_AXInit);
    for (unsigned n : {0u,7u,0xffffu}) assert(group(n)==uint32_t(-21));
    assert(call(imp_sndcore2_AXAcquireMultiVoice,{5,0,0,UINT32_MAX-6,out})==uint32_t(-21));
    assert(call(imp_sndcore2_AXAcquireMultiVoice,{5,0,0,header,out+1})==uint32_t(-21));
    auto reformat = [&](unsigned fmt,unsigned len) {
        return call(imp_sndcore2_AXGetMultiVoiceReformatBufferSize,{fmt,3,len,out});
    };
    assert(!reformat(ADPCM,9) && ld32(out)==48);
    assert(!reformat(PCM8,9) && ld32(out)==18);
    assert(!reformat(PCM16,9) && ld32(out)==9);
    assert(reformat(1,9)==uint32_t(-23) && ld32(out)==9);
    assert(reformat(ADPCM,UINT32_MAX)==uint32_t(-3) && ld32(out)==9);
    const auto six = group(6);
    assert(call(imp_sndcore2_AXGetNumVoices)==6);
    assert(!call(imp_sndcore2_AXSetMultiVoiceDeviceMix,{six,0,0,2,1234,uint32_t(-80)}));
    constexpr unsigned dest[] = {0,1,5,4,2,3};
    for (unsigned ch=0; ch<6; ++ch) {
        auto* v=voice(ld32(six+8+4*ch));
        for (unsigned i=0; i<6; ++i) {
            assert(v->tv[i][2].vol==(i==dest[ch] ? 1234 : 0));
            assert(v->tv[i][2].delta==(i==dest[ch] ? -80 : 0));
        }
        st16(input+0x60*ch+0x1c, uint16_t(-20-int(ch)));
        st16(input+0x60*ch+0x3e, uint16_t(6+ch));
        st16(input+0x60*ch+0x42, uint16_t(100+ch));
        st16(header+6*ch+2, uint16_t(8+ch));
    }
    call(imp_sndcore2_AXSetMultiVoiceAdpcm,{six,input});
    call(imp_sndcore2_AXSetMultiVoiceAdpcmLoop,{six,header});
    call(imp_sndcore2_AXSetMultiVoiceAdpcmLoop,{six,UINT32_MAX-7});
    for (unsigned ch=0; ch<6; ++ch) {
        auto* v=voice(ld32(six+8+4*ch));
        assert(v->coef[0]==-20-int(ch) && v->scale==6+ch);
        assert(v->yn2==100+ch && v->loop_yn1==8+ch);
    }
    call(imp_sndcore2_AXFreeMultiVoice,{six});
    assert(!ld32(six) && !call(imp_sndcore2_AXGetNumVoices));

    const auto pair = group(2), left = ld32(pair+8), right = ld32(pair+12);
    auto* a=voice(left); auto* b=voice(right);
    st16(input,1); st16(input+2,0x8000); st16(input+4,0x200);
    st16(input+6,uint16_t(-100)); st16(input+8,300);
    call(imp_sndcore2_AXSetMultiVoiceSrc,{pair,input});
    assert(a->ratio==0x18000 && b->ratio==a->ratio && b->frac==0x200);
    assert(a->prev==-100 && b->cur==300);
    Cpu cpu{};
    cpu.r[3]=pair;
    cpu.f[1].ps0=.5;
    imp_sndcore2_AXSetMultiVoiceSrcRatio(&cpu);
    assert(a->ratio==0x8000 && b->ratio==0x8000);
    st16(input,0x8000); st16(input+2,uint16_t(-200));
    call(imp_sndcore2_AXSetMultiVoiceVe,{pair,input});
    assert(a->ve_vol==0x8000 && b->ve_delta==-200);
    st16(input+2,0);
    call(imp_sndcore2_AXSetMultiVoiceVe,{pair,input});
    std::memset(mem::ptr(input),0,40);
    for (unsigned ch=0; ch<2; ++ch) {
        st16(input+20*ch,PCM16);
        st32(input+20*ch+16,pcm+2*ch);
        st16(pcm+2*ch,ch ? 3000 : 12000);
    }
    call(imp_sndcore2_AXSetMultiVoiceOffsets,{pair,input});
    call(imp_sndcore2_AXSetMultiVoiceOffsets,{pair,UINT32_MAX-15});
    assert(a->samples==pcm && b->samples==pcm+2);
    call(imp_sndcore2_AXSetMultiVoiceType,{pair,1});
    call(imp_sndcore2_AXSetMultiVoiceLoop,{pair,1});
    call(imp_sndcore2_AXSetMultiVoiceSrcType,{pair,0});
    assert(a->type==1 && b->type==1 && a->loop && b->loop);
    assert(a->filter==FILTER_NONE && b->filter==FILTER_NONE);
    assert(call(imp_sndcore2_AXSetMultiVoiceDeviceMix,{pair,3,0,0,1,0})==uint32_t(-1));
    assert(call(imp_sndcore2_AXSetMultiVoiceDeviceMix,{pair,1,2,0,1,0})==uint32_t(-2));
    assert(!call(imp_sndcore2_AXSetMultiVoiceDeviceMix,{pair,1,0,1,123,0}));
    assert(g_drc.mix[b-g_voices][1][1].vol==123 && !g_drc.mix[a-g_voices][1][1].vol);
    assert(!call(imp_sndcore2_AXSetMultiVoiceDeviceMix,{pair,0,0,0,0x8000,0}));
    assert(!call(imp_sndcore2_AXSetMultiVoiceDeviceMix,{pair,0,0,4,0,0}));
    call(imp_sndcore2_AXSetMultiVoiceState,{pair,1});
    assert(call(imp_sndcore2_AXIsMultiVoiceRunning,{pair}));
    assert(ld32(left+kVpbState)==1 && ld32(right+kVpbState)==1);
    g_output.source=audio::OutputSelect::kTv;
    mix_frame(&cpu);
    mix_frame(&cpu);
    assert(audio::captured[100]>11990 && audio::captured[101]>2990 && audio::captured[101]<=3000);
    call(imp_sndcore2_AXSetVoiceState,{left,0});
    assert(!call(imp_sndcore2_AXIsMultiVoiceRunning,{pair}));
    assert(call(imp_sndcore2_AXIsVoiceRunning,{right}));
    call(imp_sndcore2_AXFreeMultiVoice,{pair});
    call(imp_sndcore2_AXQuit);
}

void reservation() {
    // Drop the second voice while the first is held for a multi-channel request.
    for (unsigned count : {1u, 2u}) {
        call(imp_sndcore2_AXInit);
        assert(!call(imp_sndcore2_AXSetMaxVoices,{count}));
        group(1,1,508);
        try {
            if (count == 1) call(imp_sndcore2_AXAcquireVoice, {9,0,0});
            else group(2,9);
            assert(false);
        } catch (const EndAudioThread&) {}
        assert(!call(imp_sndcore2_AXGetNumVoices));
        for (const auto& edit : g_edits) assert(!edit.recycling);
        const auto all=group(count,1);
        assert(ld32(all+4)==count);
        call(imp_sndcore2_AXQuit);
    }
    call(imp_sndcore2_AXInit);
    assert(!call(imp_sndcore2_AXSetMaxVoices,{3}));
    auto pair = group(2,2,500);
    const auto first=ld32(pair+8), second=ld32(pair+12);
    assert(group(2,2)==uint32_t(-22));
    assert(group(4,3)==uint32_t(-22));
    assert(call(imp_sndcore2_AXGetNumVoices)==2 && callbacks.empty());
    const auto third = call(imp_sndcore2_AXAcquireVoice,{8,0,0});
    Cpu owner{};
    owner.r[3]=second;
    imp_sndcore2_AXVoiceBegin(&owner);
    call(imp_sndcore2_AXSetMultiVoiceType,{pair,1});
    call(imp_sndcore2_AXFreeMultiVoice,{pair});
    assert(voice(first) && voice(second) && !voice(first)->type && !voice(second)->type);
    owner.r[3]=second;
    imp_sndcore2_AXVoiceEnd(&owner);
    const auto stolen = call(imp_sndcore2_AXAcquireVoice,{9,0,0});
    assert(stolen==first && !ld32(pair+8));
    assert(callbacks.size()==1 && callbacks[0]==stolen);
    // Stale or forged guest descriptor fields cannot alias recycled voices.
    st32(pair+4,UINT32_MAX);
    st32(pair+8,stolen); st32(pair+12,third);
    call(imp_sndcore2_AXSetMultiVoiceType,{pair,1});
    assert(voice(second)->type==1 && !voice(stolen)->type && !voice(third)->type);
    call(imp_sndcore2_AXFreeMultiVoice,{pair+4});
    assert(voice(second));
    call(imp_sndcore2_AXFreeMultiVoice,{pair});
    assert(!voice(second) && voice(stolen) && voice(third));
    call(imp_sndcore2_AXFreeMultiVoice,{pair});
    assert(call(imp_sndcore2_AXGetNumVoices)==2);
    call(imp_sndcore2_AXQuit);
    call(imp_sndcore2_AXInit);
    assert(!call(imp_sndcore2_AXSetMaxVoices,{2}));
    group(1,1,504);
    // The first reserved voice belongs to the old generation, even when
    // a drop callback reinitializes AX and reuses the same virtual addresses.
    assert(group(2,3)==uint32_t(-22));
    assert(call(imp_sndcore2_AXGetNumVoices)==1 && voice(g_vpb_base));
    assert(ld32(g_vpb_base+kVpbPriority)==7);
    call(imp_sndcore2_AXQuit);
}

void snapshot() {
    call(imp_sndcore2_AXInit);
    auto pair=group(2);
    ss::Writer saved;
    ax_ss_save(saved);
    std::string why;
    ss::Reader reader(saved.b.data(),saved.b.size());
    assert(ax_ss_check(reader,why));
    auto damaged=saved.b;
    auto* pool = damaged.data()+damaged.size()-sizeof(MultiPool);
    pool[2]=pool[1];
    ss::Reader duplicate(damaged.data(),damaged.size());
    assert(!ax_ss_check(duplicate,why));
    ss::Reader truncated(saved.b.data(),saved.b.size()-1);
    assert(!ax_ss_check(truncated,why));
    g_multi={};
    ax_ss_load(reader);
    assert(reader.at_end());
    call(imp_sndcore2_AXSetMultiVoiceType,{pair,1});
    assert(voice(ld32(pair+8))->type==1 && voice(ld32(pair+12))->type==1);
    call(imp_sndcore2_AXQuit);
    assert(!ld32(pair) && !ld32(pair+8));
}
} // namespace multi_cases
