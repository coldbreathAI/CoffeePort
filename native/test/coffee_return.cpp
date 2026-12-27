// SPDX-License-Identifier: MPL-2.0
#include "coffee_return.h"
#include <cassert>
#include <vector>
using namespace coffee_return;

static void protocol() {
    char app[] = "Game.nro", en[] = "--coffee-return-v1-en", language[] = "--coffee-return-v1-es";
    char title[] = "A Story + A Sequel", invalid[] = "../save", opt[] = "--coffee-resume-v1";
    char* argv[] = {app, en, title};
    init(1, argv);
    assert(!enabled && !es);
    init(2, argv);
    assert(enabled && !es);
    assert(arguments(app, true, false) == "\"Game.nro\" \"--coffee-return-v1-en\"");
    argv[1] = language;
    init(2, argv);
    assert(enabled && es);
    assert(arguments(app, true, true) == "\"Game.nro\" \"--coffee-return-v1-es\"");
    assert(arguments(app, false, true) == "\"Game.nro\"");
    init(3, argv);
    assert(!enabled && selection(3, argv).empty());
    argv[1] = opt;
    assert(selection(3, argv) == title);
    argv[2] = invalid;
    assert(selection(3, argv).empty());
    assert(resume("sdmc:/switch/CoffeePort/games/A Story + A Sequel/") ==
           "\"sdmc:/switch/CoffeePort/CoffeePort.nro\" \"--coffee-resume-v1\" \"A Story + A Sequel\"");
    assert(resume("sdmc:/switch/CoffeePort/games/../foreign.nro").empty());
}

static void controller() {
    constexpr auto tick = Gesture::second / 10;
    auto never = [] { assert(false); return Status::unavailable; };
    Gesture g;
    uint64_t now = 0;
    auto sample = [&](unsigned device, bool released = false, bool focused = true) {
        return g.poll(now += tick, focused, released, device, never);
    };
    for (int i = 0; i < 50; ++i) assert(sample(1) == Status::idle); // held during startup
    assert(sample(0, true) == Status::idle);
    for (int i = 0; i < 40; ++i) assert(sample(0) == Status::idle && !g.consumed); // individual buttons
    assert(sample(1) == Status::two && g.consumed);
    assert(sample(2) == Status::idle); // alternate controller
    for (int i = 0; i < 40; ++i) assert(sample(2) == Status::idle);
    assert(sample(0, true) == Status::idle && !g.consumed);
    assert(sample(2) == Status::two);
    now += Gesture::second * 10;
    assert(sample(2) == Status::idle);
    sample(0, true);
    assert(sample(1) == Status::two);
    assert(sample(1, false, false) == Status::idle);
    assert(sample(1) == Status::idle);
    sample(0, true);
    assert(sample(1) == Status::two);
    assert(sample(0) == Status::idle && g.consumed);
    sample(0, true);

    auto countdown = [&] {
        assert(sample(0, true) == Status::idle);
        for (auto stage : {Status::two, Status::one})
            for (int i = 0; i < 10; ++i) assert(sample(1) == stage);
    };
    countdown();
    assert(sample(0, true) == Status::idle); // release exactly at threshold
    countdown();
    assert(g.poll(now += tick, true, false, 1, [] { return Status::unavailable; }) == Status::unavailable);
    assert(sample(1) == Status::unavailable);
    countdown();
    auto busy = [] { return Status::busy; };
    for (int i = 0; i < 20; ++i) assert(g.poll(now += tick, true, false, 1, busy) == Status::busy);
    assert(sample(1) == Status::retry);
    assert(sample(1) == Status::retry);
    countdown();
    assert(g.poll(now += tick, true, false, 1, busy) == Status::busy);
    assert(sample(0, true) == Status::idle);
    countdown();
    assert(g.poll(now += tick, true, false, 1, [] { return Status::leaving; }) == Status::leaving);
    assert(sample(1) == Status::leaving); // schedule only once
}

static void input_masks() {
    constexpr uint64_t plus = 1, minus = 2, pair = plus | minus, shoulders = 12;
    constexpr auto tick = Gesture::second / 10;
    auto never = [] { assert(false); return Status::unavailable; };
    for (bool portable : {true,false}) {
        Gesture g;
        uint64_t now = 0;
        auto sample = [&](uint64_t pad, uint64_t other = 0) {
            return g.buttons(now += tick, true, portable ? pad : other, portable ? other : pad, pair, shoulders, never);
        };
        // A held button on start and split gestures across pads never arm.
        for (int i = 0; i < 40; ++i) assert(sample(pair) == Status::idle && !g.consumed);
        sample(0);
        for (auto mask : {plus, minus, pair | 16}) {
            for (int i = 0; i < 40; ++i) assert(sample(mask) == Status::idle && !g.consumed);
        }
        for (int i = 0; i < 40; ++i) assert(sample(plus, minus) == Status::idle && !g.consumed);
        assert(sample(0) == Status::idle);
        for (int i=0; i<20; ++i) assert(sample(pair) == (i<10 ? Status::two : Status::one));
        assert(sample(minus) == Status::idle && g.consumed);
        assert(sample(0) == Status::idle && !g.consumed);
        // The last tick must be held too. It must schedule exactly one exit.
        Gesture shortOnly;
        int exits = 0;
        auto shortcut = [&](uint64_t t, uint64_t pad) {
            return shortOnly.buttons(t, true, portable ? pad : 0, portable ? 0 : pad,
                                     pair, shoulders, [&] { ++exits; return Status::leaving; });
        };
        assert(shortcut(0, 0) == Status::idle);
        for (int i = 0; i < 20; ++i)
            assert(shortcut((i + 1) * tick, pair) == (i < 10 ? Status::two : Status::one));
        assert(shortcut(21 * tick - 1, pair) == Status::one && exits == 0);
        assert(shortcut(21 * tick, pair) == Status::leaving && exits == 1);
        assert(shortcut(22 * tick, pair) == Status::leaving && exits == 1);

        // Releasing just the shoulders cannot shorten a legacy countdown.
        for (int i=0; i<24; ++i) sample(pair | shoulders);
        assert(sample(pair)==Status::idle);
        for (int i=0; i<30; ++i) assert(sample(pair)==Status::idle);
        sample(0);
        for (int i=0; i<30; ++i)
            assert(sample(pair | shoulders)==(i<10 ? Status::three : i<20 ? Status::two : Status::one));
        auto leave=[] {return Status::leaving;};
        const auto all=pair | shoulders;
        assert(g.buttons(now+tick,true,portable ? all : 0,portable ? 0 : all,pair,shoulders,leave)==Status::leaving);
    }
}

static void identity() {
    std::vector<unsigned char> data(128 + 40 + 0x4000);
    auto test = [&] {
        auto* f = std::fopen("target.nro", "wb+");
        assert(f && std::fwrite(data.data(), 1, data.size(), f) == data.size());
        const auto result = is_launcher(f);
        std::fclose(f);
        return result;
    };
    assert(!is_launcher(nullptr) && !test());
    std::memcpy(&data[16], "NRO0", 4);
    data[24] = 128;
    std::memcpy(&data[128], "ASET", 4);
    data[128 + 24] = 40;
    data[128 + 33] = 0x40;
    std::memcpy(&data[168], "CoffeePort Launcher", sizeof("CoffeePort Launcher"));
    assert(!test());
    std::memcpy(&data[168 + 0x200], "CoffeePort", sizeof("CoffeePort"));
    assert(test());
    data[128 + 31] = 0xff;
    assert(!test());
    data[128 + 31] = 0;
    data.pop_back();
    assert(!test());
}
int main() {
    protocol();
    controller();
    input_masks();
    identity();
}
