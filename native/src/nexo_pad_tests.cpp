// SPDX-License-Identifier: MPL-2.0
// Host sanity checks: g++ -std=c++20 -DNEXO_PAD_TESTS nexo_pad_tests.cpp -o pad_tests
#ifdef NEXO_PAD_TESTS
#include "nexo_pad.h"
#include <cassert>
#include <cstdio>

int main() {
    using namespace nexo_pad;
    using namespace input;
    float x = .06f, y = -.08f;
    deadzone(x,y,.14f);
    assert(x == 0 && y == 0);
    x = 1; y = -1;
    deadzone(x,y,.14f);
    assert(std::abs(x*x+y*y-1) < .00001f);
    PadState p{};
    p.buttons = kMinus | kA;
    p.lx = .55f;
    auto first = directions(p,0);
    assert(first == (kMinus | kA | 0x20000000u));
    p.lx = .30f;
    assert(directions(p,first)==first);
    p.lx = .1f;
    assert(directions(p,first)==p.buttons);
    p.lx = -.8f;
    assert(directions(p,first)==(kMinus | kA | 0x40000000u));
    assert(calibrated(0,3883,1280)==0);
    assert(calibrated(-100,3883,1280)==0);
    assert(calibrated(3883,3883,1280)==1279);
    assert(calibrated(3694,3694,720)==719);
    for (int i=0;i<1280;++i)
        assert(calibrated(int(std::lround(float(i)/1280*3883)),3883,1280)==i);
    for (int i=0;i<720;++i)
        assert(calibrated(int(std::lround(float(i)/720*3694)),3694,720)==i);
    for (int i=-10;i<=10;++i) for (int j=-10;j<=10;++j) {
        Tilt t(float(i)/10, float(j)/10);
        assert(std::abs(t.ax*t.ax+t.ay*t.ay+t.az*t.az-1)<.00001f);
        for (int a=0;a<3;++a) for (int b=0;b<3;++b) {
            float dot = 0;
            for (int k=0;k<3;++k) dot+=t.basis[a][k]*t.basis[b][k];
            assert(std::abs(dot - float(a==b))<.00001f);
        }
    }
    const Tilt neutral(0,0);
    assert(neutral.ax==0 && neutral.ay==0 && neutral.az==1);
    Screen screen{};
    const uint32_t both = kStickL|kStickR;
    assert(screen.switch_pressed(both));
    assert(!screen.switch_pressed(both));
    assert(!screen.switch_pressed(kStickR));
    p = {}; p.buttons = kStickR;
    screen.update(p,true,true,1000000000ull);
    assert(!p.touch && !p.buttons && !screen.visible);
    assert(!screen.switch_pressed(0));
    p = {}; p.rx = .9f; p.ry = .7f;
    screen.update(p,true,true,1010000000ull);
    assert(screen.visible && screen.x>.5f && screen.y<.5f && !p.rx && !p.ry);
    p = {}; p.buttons = kStickR;
    screen.update(p,true,true,1030000000ull);
    assert(!p.touch);
    p = {};
    screen.update(p,true,true,1050000000ull);
    assert(p.touch);
    p = {};
    screen.update(p,true,true,1070000000ull);
    assert(!p.touch);
    p.buttons = kStickR;
    screen.update(p,true,true,1090000000ull);
    p.buttons = kStickR;
    screen.update(p,true,true,1190000000ull);
    assert(p.touch);
    p = {};
    screen.update(p,true,true,1210000000ull);
    assert(!p.touch);
    p = {}; p.touch = true; p.tx=.1f; p.ty=.8f;
    screen.update(p,true,true,1230000000ull);
    assert(p.touch && !screen.visible && screen.x==.1f && screen.y==.8f);
    p = {}; p.touch = true;
    screen.update(p,true,false,1250000000ull);
    assert(!p.touch && !screen.visible);
    p = {}; p.rx = 1.f;
    screen.update(p,false,false,1270000000ull);
    assert(!p.touch && p.rx==1.f);
    Sample latch{};
    p = {}; p.touch = true; p.tx=.2f; p.ty=.9f; p.buttons = kA|kB;
    latch.push(p);
    latch.push({});
    auto tap=latch.consume();
    assert(tap.touch && tap.tx==.2f && tap.ty==.9f && tap.buttons==(kA|kB));
    auto release=latch.consume();
    assert(!release.touch && !release.buttons);
    puts("Nexo GamePad checks passed");
}
#endif
