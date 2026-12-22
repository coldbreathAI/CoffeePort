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
    assert(sample(1) == Status::three && g.consumed);
    assert(sample(2) == Status::idle); // alternate controller
    for (int i = 0; i < 40; ++i) assert(sample(2) == Status::idle);
    assert(sample(0, true) == Status::idle && !g.consumed);
    assert(sample(2) == Status::three);
    now += Gesture::second * 10;
    assert(sample(2) == Status::idle);
    sample(0, true);
    assert(sample(1) == Status::three);
    assert(sample(1, false, false) == Status::idle);
    assert(sample(1) == Status::idle);
    sample(0, true);
    assert(sample(1) == Status::three);
    assert(sample(0) == Status::idle && g.consumed);
    sample(0, true);

    auto countdown = [&] {
        assert(sample(0, true) == Status::idle);
        for (auto stage : {Status::three, Status::two, Status::one})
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
    identity();
}
