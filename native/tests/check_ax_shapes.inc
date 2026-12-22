// SPDX-License-Identifier: MPL-2.0
// Resolve the real RPL entry points and feed known planar PCM into each effect.
namespace aux_shapes {
constexpr uint32_t fx = 0x8a000, params = 0x8a800, ptrs = 0x8b000;
constexpr uint32_t sample(unsigned ch, unsigned i = 0) { return 0x8c000 + ch * 0x400 + 4*i; }

void sweep(bool quad, unsigned khz) {
    const unsigned channels = quad ? 4 : 3;
    const unsigned n = khz * 3;
    for (unsigned ch = 0; ch < 4; ++ch) st32(ptrs + ch*4, sample(ch));
    const auto clear = [&] {
        for (unsigned ch = 0; ch < 4; ++ch) {
            std::memset(mem::ptr(sample(ch)), 0, n*4);
            st32(sample(ch,n), 0x65786163);
        }
    };
    for (const std::string kind : {"Chorus","Delay","ReverbHi","ReverbStd"}) {
        const bool chorus = kind == "Chorus", delay = kind == "Delay", hi = kind == "ReverbHi";
        const std::string prefix = "AXFX" + kind;
        const auto fn = [&](const char* op) {
            auto f = resolve("snduser2", (prefix + op + (quad ? "Dpl2" : "")).c_str());
            assert(f);
            return f;
        };
        std::memset(mem::ptr(fx), 0, 0x200);
        const auto init = fn("ExpInit"), cb = fn("ExpCallback"), update = fn("ExpSettingsUpdate");
        const auto reset = fn("ExpSettings"), stop = fn("ExpShutdown");
        const auto size = fn("ExpGetMemSize"), standard_size = fn("GetMemSize");
        uint32_t expected = 0, control = 0, level = 0;
        if (chorus) {
            control = fx + (quad ? 0x94 : 0x80);
            level = control + 24;
            stf32(control, 1.f);
            stf32(control + 8, 1.f);
            stf32(control + 12, .5f);
            expected = 4 * channels * khz * 100;
            assert(call(standard_size, {fx}) == expected);
        } else if (delay) {
            control = fx + (quad ? 0x40 : 0x38);
            level = control + 24;
            stf32(control, 5.f);
            stf32(control + 4, 1.f);
            stf32(control + 8, .5f);
            expected = 4 * channels * khz * 5;
            constexpr uint32_t regular = fx + 0x400;
            for (unsigned ch = 0; ch < channels; ++ch)
                st32(regular + (quad ? 0x54 : 0x40) + ch*4, 1+ch);
            assert(call(standard_size, {regular}) == 4 * khz * (quad ? 10 : 6));
        } else {
            control = fx + (hi ? (quad ? 0x144 : 0x114) : (quad ? 0xd4 : 0xb8));
            level = control + (hi ? 44 : 40);
            stf32(control, .125f);
            stf32(control + 4, .001f);
            stf32(control + 12, 1.f);
            stf32(control + (hi ? 28 : 24), .5f);
            expected = 4 * (channels * ((hi ? 11512 : 6213) + khz * 125) +
                            (hi ? (quad ? 258 : 187) : 0));
            stf32(fx + (hi ? (quad ? 0x188 : 0x158) : (quad ? 0x114 : 0xf8)), .125f);
            assert(call(standard_size, {fx}) == expected);
        }
        stf32(level, .5f);
        assert(call(size, {fx}) == expected);
        assert(!call(init, {0xfffffffc}) && !call(init, {fx + 1}));
        assert(!call(update, {fx}) && call(init, {fx}));
        clear();
        for (unsigned ch = 0; ch < 4; ++ch) st32(sample(ch), 1600*(ch+1));
        // A bad final plane must not mutate either samples or filter state.
        st32(ptrs + (channels-1)*4, 0xfffffffcu);
        call(cb, {ptrs,fx});
        assert(ld32(sample(0)) == 1600);
        st32(ptrs + (channels-1)*4, sample(channels-1));
        call(cb, {ptrs,fx});
        for (unsigned ch = 0; ch < channels; ++ch) {
            const unsigned pos = khz + (chorus || delay ? 0 : 3*ch);
            assert(!ld32(sample(ch)) && ld32(sample(ch,pos)) == (chorus || delay ? 800 : 400)*(ch+1));
            if (chorus || delay) assert(ld32(sample(ch,2*khz)) == 400*(ch+1));
            assert(ld32(sample(ch,n)) == 0x65786163);
        }
        if (!quad) assert(ld32(sample(3)) == 6400);
        st32(level, 0x7fc00000);
        assert(!call(update, {fx}));
        stf32(level, .25f);
        assert(call(update, {fx}));
        clear();
        call(cb, {ptrs,fx});
        if (chorus || delay) assert(ld32(sample(0)) == 100);
        assert(call(reset, {fx}));
        clear();
        call(cb, {ptrs,fx});
        for (unsigned i = 0; i < n; ++i) assert(!ld32(sample(0,i)));
        call(stop, {fx});
        assert(!call(update, {fx}) && !call(reset, {fx}));
    }
}

void bus() {
    // Match the mapped runtime memory window for test allocations.
    mem::next = 0x10000;
    call(imp_sndcore2_AXInit);
    stf32(fx + 0x40, 1.f);
    assert(call(imp_snduser2_AXFXDelayExpInitDpl2, {fx}));
    constexpr auto get = imp_sndcore2_AXGetAuxCallback;
    constexpr auto set = imp_sndcore2_AXRegisterAuxCallback;
    assert(call(set, {0, 1, 0, 600, fx}) == uint32_t(-2));
    assert(call(set, {2, 0, 0, 600, fx}) == uint32_t(-1));
    for (unsigned bus = 0; bus < 3; ++bus) {
        const auto suffix = std::string("Aux") + char('A' + bus) + "Callback";
        const auto legacy_get = resolve("sndcore2", ("AXGet" + suffix).c_str());
        const auto legacy_set = resolve("sndcore2", ("AXRegister" + suffix).c_str());
        assert(legacy_set && legacy_get);
        assert(!call(set, {0, 0, bus, 600, fx}));
        st32(params, 1234);
        call(legacy_get, {params, 0xfffffffc});
        assert(ld32(params) == 1234);
        call(legacy_get, {params, params+4});
        assert(ld32(params) == 600 && ld32(params+4) == fx);
        call(legacy_set, {0, 0});
        assert(!call(get, {0, 0, bus, params, params+4}) && !ld32(params) && !ld32(params+4));
        call(legacy_set, {600, fx});
        assert(!call(get, {0, 0, bus, params, params+4}) && ld32(params) == 600);
        Cpu c{};
        mix_frame(&c); // The first frame invalidates the previous effect's scratch buffers.
        assert(callbacks.back()==fx);
        callbacks.pop_back();
        const auto rear = G.aux[1-g_aux_frame][bus] + 3*96*4;
        st32(rear, 1900+bus);
        mix_frame(&c);
        assert(!ld32(rear) && ld32(rear+32*4) == 1900+bus);
        assert(!call(set, {0, 0, bus, 0, 0}));
    }
    assert((callbacks == std::vector<uint32_t>{fx, fx, fx}));
    assert(!call(set, {0, 0, 0, 604, fx}));
    Cpu frame{};
    mix_frame(&frame);
    assert(g_aux_changed[0][0]);
    int32_t mixed[kTvChannels][kSamples48]{};
    merge_tv(mixed);
    assert(!mixed[0][0]);
    mix_frame(&frame);
    assert(callbacks.back()==608 && !g_aux_changed[0][0]);
    call(imp_snduser2_AXFXDelayExpShutdownDpl2, {fx});
    call(imp_sndcore2_AXQuit);
}

void multich() {
    const auto size = resolve("snduser2", "AXFXMultiChReverbGetMemSize");
    const auto resume = resolve("snduser2", "AXFXMultiChReverbSettingsUpdateNoReset");
    const auto cb = imp_snduser2_AXFXMultiChReverbCallback;
    assert(size && resume && !call(size, {0xfffffffc}) && !call(size, {fx+1}));
    for (unsigned khz : {32u, 48u}) {
        const auto n = khz * 3;
        assert(call(imp_snduser2_AXFXMultiChReverbParametersPreset, {fx,1}));
        stf32(fx + 8, .5f);
        stf32(fx + 0x10, .004f);
        stf32(fx + 0x20, 0.f);
        st32(fx + 0x28, 0);
        const auto budget = call(size, {fx});
        assert(call(imp_snduser2_AXFXMultiChReverbInit, {fx,1,khz==32 ? 1u : 2u}));
        auto storage = [&] {
            unsigned samples = 0;
            for (const auto& ch : g_reverbs.at(fx)->channels) {
                samples += ch.predelay.data.size();
                for (const auto& d : ch.comb) samples += d.data.size();
                for (const auto& d : ch.diffuse) samples += d.data.size();
            }
            return 4 * samples;
        };
        assert(call(size,{fx}) == storage() && storage() <= budget);
        for (unsigned ch=0; ch<6; ++ch) {
            st32(ptrs + ch*4, sample(ch));
            std::memset(mem::ptr(sample(ch)), 0, 144*4);
            st32(sample(ch), 1000*(ch+1));
            st32(sample(ch,n), 0x77777777);
        }
        st32(params,6);
        st32(params+4,n);
        st32(ptrs+20,0xfffffffcu);
        call(cb,{ptrs,fx,params});
        st32(ptrs+20,sample(5));
        call(cb,{ptrs,fx,0xfffffffc});
        assert(ld32(sample(0)) == 1000);
        call(cb,{ptrs,fx,params});
        assert(!ld32(sample(0)));
        st32(fx + 0x28, khz == 32 ? 48000 : 32000);
        assert(!call(resume,{fx}));
        st32(fx + 0x28, khz*1000);
        st32(fx + 8, 0x7fc00000);
        assert(!call(resume,{fx}) && !call(size,{fx}));
        stf32(fx + 8, .25f);
        stf32(fx + 0x10, .005f);
        assert(call(resume,{fx}));
        assert(storage() == call(size,{fx}));
        call(cb,{ptrs,fx,params});
        for (unsigned ch=0; ch<6; ++ch) {
            assert(ld32(sample(ch,2*khz+ch*3)) == 250*(ch+1));
            assert(ld32(sample(ch,n)) == 0x77777777);
        }
        call(imp_snduser2_AXFXMultiChReverbShutdown, {fx});
        assert(!call(resume,{fx}) && g_reverbs.empty());
    }
}

void scalars() {
    call(imp_sndcore2_AXInit);
    st32(ptrs, sample(0));
    stf32(fx + 0x38, 5.f);
    stf32(fx + 0x3c, 1.015625f); // 32.5 samples
    stf32(fx + 0x40, .5f);
    stf32(fx + 0x44, .5f);
    stf32(fx + 0x50, 1.f);
    assert(call(imp_snduser2_AXFXDelayExpInit, {fx}));
    st32(sample(0), 1600);
    call(imp_snduser2_AXFXDelayExpCallback, {ptrs,fx});
    assert(ld32(sample(0,32)) == 800 && ld32(sample(0,33)) == 800);
    assert(ld32(sample(0,64)) == 100 && ld32(sample(0,65)) == 250);
    stf32(fx + 0x3c, 5.1f);
    assert(!call(imp_snduser2_AXFXDelayExpSettingsUpdate, {fx}));
    call(imp_snduser2_AXFXDelayExpShutdown, {fx});

    std::memset(mem::ptr(sample(0)),0,96*4);
    stf32(fx + 0x80, 1.f);
    stf32(fx + 0x84, .5f);
    stf32(fx + 0x88, 2.f);
    stf32(fx + 0x98, 1.f);
    assert(call(imp_snd_user_AXFXChorusExpInit, {fx}));
    st32(sample(0), 8192);
    call(imp_snduser2_AXFXChorusExpCallback, {ptrs,fx});
    // A nonzero sweep must displace and interpolate the 32-sample tap.
    assert(!ld32(sample(0,32)));
    assert(ld32(sample(0,47)) > 5500 && ld32(sample(0,47)) < 5700);
    assert(ld32(sample(0,48)) > 2500 && ld32(sample(0,48)) < 2700);
    const float phase = ax_legacy::effects.at(fx)->phase;
    assert(phase > 0 && call(imp_snduser2_AXFXChorusExpSettingsUpdate, {fx}));
    assert(ax_legacy::effects.at(fx)->phase == phase);
    assert(call(imp_snduser2_AXFXChorusExpSettings, {fx}));
    assert(!ax_legacy::effects.at(fx)->phase);
    call(imp_snd_user_AXFXChorusExpShutdown, {fx});
    call(imp_sndcore2_AXQuit);
}

void run() {
    for (unsigned khz : {32u, 48u}) {
        st32(params, khz == 48);
        assert(!call(imp_sndcore2_AXInitWithParams, {params}));
        sweep(false, khz);
        sweep(true, khz);
        call(imp_sndcore2_AXQuit);
    }
}
} // namespace aux_shapes
