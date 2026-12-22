// SPDX-License-Identifier: MPL-2.0
// Guest controls and planar signed PCM, exercised via OSDynLoad.
static void expanded_effects() {
    constexpr uint32_t fx = 0x84000, ptrs = 0x85000, plane = 0x86000, info = 0x87000;
    auto clear = [&] { std::memset(mem::ptr(plane), 0, 144 * 4); };
    auto silent = [&] {
        for (unsigned i = 0; i < 96; ++i) if (ld32(plane + i * 4)) return false;
        return true;
    };
    st32(ptrs, plane);
    call(imp_sndcore2_AXInit);
    st32(fx + 0x34, 0xa0);
    stf32(fx + 0x38, 4.f);
    auto init = resolve("snduser2", "AXFXDelayExpInit");
    auto callback = resolve("snduser2", "AXFXDelayExpCallback");
    auto update = resolve("snduser2", "AXFXDelayExpSettingsUpdate");
    assert(init && update && callback);
    assert(!call(update, {fx}) && !call(init, {0xfffffffc}));
    assert(call(init, {fx}) && ld32(fx + 0x34) == 0xa2);
    st32(plane, 357);
    auto prepare = resolve("sndcore2", "AXPrepareEfxData");
    assert(prepare);
    call(prepare, {plane, 384});
    call(prepare, {0xfffffffc, 16});
    assert(ld32(plane) == 357);
    st32(ptrs + 4, 0xfffffffc);
    call(callback, {ptrs, fx});
    assert(ld32(plane) == 357);
    st32(ptrs + 4, 0);
    call(imp_snduser2_AXFXDelayCallback, {ptrs, fx});
    assert(ld32(plane) == 357); // Standard and expanded controls never mix.
    call(callback, {ptrs, fx});
    assert(silent());
    stf32(fx + 0x38, 5.f);
    assert(call(update, {fx}));
    stf32(fx + 0x38, -1.f);
    assert(!call(update, {fx}));
    call(resolve("snd_user", "AXFXDelayExpCallback"), {ptrs, fx});
    assert(ld32(plane + 64 * 4) == 357);
    stf32(fx + 0x38, 1.f);
    assert(call(resolve("snduser2", "AXFXDelayExpSettings"), {fx}));
    clear();
    st32(plane, 541);
    call(callback, {ptrs, fx});
    assert(!ld32(plane) && ld32(plane + 32 * 4) == 541);
    call(resolve("snduser2", "AXFXDelayExpShutdown"), {fx});
    assert(ld32(fx + 0x34) == 0xa1 && !call(update, {fx}));

    for (bool hi : {false, true}) {
        const std::string prefix = hi ? "AXFXReverbHiExp" : "AXFXReverbStdExp";
        auto effect = [&](const char* name) {
            auto f = resolve("snduser2", (prefix + name).c_str());
            assert(f);
            return f;
        };
        const auto control = fx + (hi ? 0x114 : 0xb8);
        stf32(control, .004f);
        clear();
        st32(plane, 100000);
        assert(call(effect("Init"), {fx}));
        call(effect("Callback"), {ptrs, fx});
        assert(silent());
        assert(call(effect("SettingsUpdate"), {fx}));
        call(effect("Callback"), {ptrs, fx});
        assert(ld32(plane + (hi ? 53 : 39) * 4));
        clear();
        st32(plane, 200000);
        call(effect("Callback"), {ptrs, fx});
        assert(call(effect("Settings"), {fx}));
        clear();
        call(effect("Callback"), {ptrs, fx});
        assert(silent());
        st32(control, 0x7fc00000); // NaN
        assert(!call(effect("SettingsUpdate"), {fx}));
        call(effect("Shutdown"), {fx});
        stf32(control, 0.f);
        assert(!call(effect("Settings"), {fx}));
    }
    assert(call(imp_snduser2_AXFXMultiChReverbParametersPreset, {fx, 1}));
    stf32(fx + 0x10, .004f);
    assert(call(imp_snduser2_AXFXMultiChReverbInit, {fx, 1, 1}));
    st32(info, 1);
    st32(info + 4, 96);
    st32(plane, 10000);
    call(imp_snduser2_AXFXMultiChReverbCallback, {ptrs, fx, info});
    assert(silent());
    auto resume = resolve("snduser2", "AXFXMultiChReverbSettingsUpdateNoReset");
    stf32(fx + 8, .25f);
    assert(resume && call(resume, {fx}));
    call(imp_snduser2_AXFXMultiChReverbCallback, {ptrs, fx, info});
    assert(ld32(plane + 32 * 4) == 2500);
    call(imp_snduser2_AXFXMultiChReverbShutdown, {fx});
    assert(!call(resume, {fx}));
    call(imp_sndcore2_AXQuit);

    st32(info, 1); st32(info + 4, 0); st32(info + 8, 1);
    call(imp_sndcore2_AXInitWithParams, {info});
    stf32(fx + 0x38, 1.f);
    assert(call(init, {fx}));
    clear();
    st32(plane + 95 * 4, 97);
    st32(plane + 144 * 4, 0xabcd);
    call(callback, {ptrs, fx});
    assert(ld32(plane + 143 * 4) == 97 && ld32(plane + 144 * 4) == 0xabcd);
    call(imp_snd_user_AXFXDelayExpShutdown, {fx});
    call(imp_sndcore2_AXQuit);
}
