// SPDX-License-Identifier: MPL-2.0
// Linux host: g++ -std=c++20 -O2 test/screen.cpp -o /tmp/nexo-screen && /tmp/nexo-screen
#include "../src/gfx/deko/pad_viewport.h"
#include "../src/nexo_pad.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>

using gfxdk::PadViewport;
using gfxdk::PictureSize;
using gfxdk::arrange;
using nexo_display::Layout;

static void check_rect(const PadViewport& area, PictureSize source, int w, int h) {
    assert(area && area.winW == w && area.winH == h);
    assert(area.x >= 0 && area.y >= 0 && area.x + area.w <= w && area.y + area.h <= h);
    assert(std::abs(area.w * int(source.height) - area.h * int(source.width)) <=
           int(std::max(source.width, source.height)) / 2);
    const auto xy = [&](float x, float y, bool hit) {
        float u = -1, v = -1;
        assert(area.touch(x / w, y / h, u, v) == hit);
        if (hit) {
            assert(std::abs(u - (x - area.x) / area.w) < .00001f);
            assert(std::abs(v - (y - area.y) / area.h) < .00001f);
        }
    };
    xy(area.x + .5f, area.y + .5f, true);
    xy(area.x + area.w * .5f, area.y + area.h * .5f, true);
    xy(area.x + area.w - .5f, area.y + area.h - .5f, true);
    xy(area.x - 1, area.y, false);
    xy(area.x, area.y - 1, false);
    xy(area.x + area.w + .5f, area.y, false);
    xy(area.x, area.y + area.h + .5f, false);
    xy(std::numeric_limits<float>::quiet_NaN(), area.y, false);
    for (float tx : {0.f, .25f, .5f, .75f, 1.f}) {
        for (float ty : {0.f, .25f, .5f, .75f, 1.f}) {
            int x, y, scale;
            assert(area.cursor(tx, ty, x, y, scale));
            assert(x >= area.x && x + 5 * scale <= area.x + area.w);
            assert(y >= area.y && y + 7 * scale <= area.y + area.h);
        }
    }
}

int main() {
    using namespace nexo_display;
    for (auto mode : {Layout::TV, Layout::GamePad, Layout::PiP, Layout::Split}) {
        Layout result = Layout::TV;
        assert(parse(std::string("layout=") + name(mode), result) && result == mode);
        Selection selection(mode);
        assert(selection.current == mode);
        assert(selection.toggle() == (mode == Layout::GamePad ? Layout::TV : Layout::GamePad));
        assert(selection.toggle() == mode);
        for (const PictureSize win : {PictureSize{1280,720}, {1920,1080}, {1024,768}, {1511,835}, {3840,2160}}) {
            const int w = int(win.width), h = int(win.height);
            const PictureSize tv{1280,720};
            for (const PictureSize pad : {PictureSize{854,480}, {1280,720}, {640,480}, {480,854}}) {
                const auto views = arrange(mode, w, h, tv, pad);
                assert(bool(views.tv) == (mode != Layout::GamePad));
                assert(bool(views.pad) == (mode != Layout::TV));
                if (views.tv) check_rect(views.tv, tv, w, h);
                if (views.pad) check_rect(views.pad, pad, w, h);
                if (mode == Layout::Split) assert(views.tv.x + views.tv.w < views.pad.x);
                if (mode == Layout::PiP) {
                    assert(views.pad.x >= views.tv.x && views.pad.y >= views.tv.y);
                    assert(views.pad.x + views.pad.w < views.tv.x + views.tv.w);
                    assert(views.pad.y + views.pad.h < views.tv.y + views.tv.h);
                    float x, y;
                    assert(!views.pad.touch(.5f,.5f,x,y));
                }
                const auto fallbackTV = arrange(mode, w, h, tv, {});
                assert(fallbackTV.tv && !fallbackTV.pad);
                check_rect(fallbackTV.tv, tv, w, h);
                const auto fallbackPad = arrange(mode, w, h, {}, pad);
                assert(!fallbackPad.tv && fallbackPad.pad);
                check_rect(fallbackPad.pad, pad, w, h);
            }
        }
        auto black = arrange(mode, 1280, 720, {}, {});
        assert(!black.pad && !black.tv);
    }
    Layout result = Layout::TV;
    assert(parse("\xEF\xBB\xBF# File\r\n Layout = PiP ; inset\r\n",result) && result == Layout::PiP);
    for (const auto* bad : {"", "# Test", "layout", "layout=split2", "layout=TV\nlayout=GamePad", "layout=unknown"}) {
        result = Layout::TV;
        assert(!parse(bad,result) && result == Layout::TV);
    }
    assert(!parse(std::string(4097, ' ') + "layout=pip",result));
    assert(!parse(std::string("layout=pip\0xx",13),result));

    nexo_pad::Contact c;
    assert(!c.accept(1, false) && !c.accept(1, true));
    c.release();
    assert(c.accept(2, true) && c.accept(2, true));
    assert(!c.accept(3, true));
    c.release();
    c.cancel();
    assert(!c.accept(3, true));
    c.release();
    assert(c.accept(3, true));
    assert(!c.accept(3, false) && !c.accept(3, true));

    using namespace input;
    nexo_pad::Screen s;
    constexpr uint32_t triggers = kL | kR | kZL | kZR;
    PadState p{};
    p.buttons = triggers | kStickL;
    p.rx = .8f;
    s.update(p,true,true,1000000000ull,true);
#ifdef NEXO_GENERIC
    assert(p.rx == .8f && p.buttons == (triggers|kStickL) && !p.touch && !s.visible);
    assert(nexo_pad::directions(p,0)&0x02000000u);
    assert(nexo_display::use_pro("layout=tv\ncontroller=pro\n"));
    assert(!nexo_display::use_pro("controller=pro\ncontroller=gamepad"));
    assert(!nexo_display::use_pro("controller = gamepad"));
    PadState tv{};tv.buttons=kStickR;tv.rx=-.9f;tv.ry=1;
    nexo_pad::Screen normal;
    normal.update(tv,false,false,1300000000ull);
    assert(tv.buttons==kStickR && tv.rx==-.9f && tv.ry==1);
    assert((nexo_pad::directions(tv,0)&0x07800000u)==0x05000000u);
#else
    assert(p.rx == .8f && p.buttons == triggers && !p.touch && !s.visible);
#endif
    p.touch = true; p.tx = .3f; p.ty = .5f;
    s.update(p,true,true,1010000000ull,true);
    assert(p.rx == .8f && p.touch && !s.visible);
    p.touch = false;
    s.update(p,true,true,1020000000ull);
    assert(p.rx == 0.f && !p.touch && s.visible);
    p.buttons = triggers | kStickL | kStickR;
    assert(s.switch_pressed(p.buttons));
    s.update(p,true,true,1030000000ull,true);
    assert(p.buttons == triggers && !p.touch && !s.visible);
    assert(!s.switch_pressed(kStickR));
    assert(!s.switch_pressed(0));
    p.buttons = kStickR;
    s.update(p,true,true,1040000000ull);
    p.buttons = 0;
    s.update(p,true,true,1050000000ull);
    assert(p.touch);
    puts("Nexo: 4 layouts, 5 window sizes, 4 source sizes, both fallback paths, touch and input passed");
}
