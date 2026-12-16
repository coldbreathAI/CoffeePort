"""Check launcher picture controls and the actual depth-clear transition on a host."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests.test_community_services import ROOT, WW

MAIN = r"""
#include "coffee_image.h"
#include <cassert>
#include <stdexcept>
#define NEXO_GENERIC 1
#define LOG(...)
enum {DkImageType_2D=1, DkImageType_3D=2};
namespace Latte { enum class E_DIM { DIM_2D=1, DIM_2D_MSAA=6 }; }
struct Surface {
    bool renderTarget=true, isDepth=true, scalable=false, hudFull=false;
    uint32_t width=1024, height=1024, format=5, slices=1, mips=1, dim=1;
    struct { bool valid=true; int type=1, layers=1; } img;
    struct { bool stencil=false; int image=1; } fmt;
    float scale=1.f;
};
float g_resFrame=1.f, g_shadowFrame=1.f;
int filtering=0, smoothing=-1, transitions=0;
bool fail=false;
bool screen_shaped(const Surface*) {return false;}
bool format_can_2d(int format) {return format!=0;}
void rescale_surface(Surface* s,float scale,bool keep,bool twin) {
    assert(!keep && twin);
    ++transitions;
    if(fail) throw std::runtime_error("heap full");
    s->scale=scale;
}
#include "policy.inc"
void clear(Surface* s, bool d=true, int first=0, int num=1) {
#include "clear.inc"
}
void profile(int filter,int quality,int fxaa) {
    coffee_image::apply(filter,quality,fxaa,
        [](int n){filtering=n;}, [](float scale){g_shadowFrame=scale;},
        [](bool enabled){smoothing=enabled;});
}
int main() {
    using coffee_image::shadows;
    Surface s;
    profile(0,0,0);
    assert(!filtering && smoothing==-1 && !shadows.enabled);
    assert(is_shadow_map(&s) && wanted_scale(&s)==1.f);
    profile(99,99,-4);
    assert(!filtering && smoothing==-1 && !shadows.enabled);
    for(int n=1;n<=4;n++) {
        profile(n,1,1);
        assert(filtering==(1<<n) && g_shadowFrame==.5f && smoothing==1);
    }
    // Neither size nor comparison sampling alone is sufficient.
    assert(!is_shadow_map(&s) && wanted_scale(&s)==1.f);
    clear(&s);
    shadows.sample(&s,true);
    clear(&s);
    shadows.draw(&s,false);
    clear(&s,false);
    clear(&s,true,1);
    clear(&s,true,0,0);
    s.fmt.image=0;
    clear(&s);
    s.fmt.image=1;
    assert(!transitions);
    clear(&s);
    clear(&s);
    assert(transitions==1 && wanted_scale(&s)==.5f);
    shadows.draw(&s,true);
    assert(wanted_scale(&s)==1.f);
    shadows.forget(&s);
    s.scale=1.f;
    clear(&s);
    assert(transitions==1);
    profile(4,2,2);
    assert(filtering==16 && g_shadowFrame==2.f && smoothing==0);
    Surface maps[5];
    for(auto& m:maps) {
        m.format=0x80e;
        shadows.draw(&m,false);
        shadows.sample(&m,true);
        clear(&m);
    }
    // Each 2048x2048 D32F target costs 16 MiB. Further maps stay native.
    assert(transitions==3 && maps[1].scale==2.f && maps[2].scale==1.f);
    shadows.forget(&maps[0]);
    fail=true;
    clear(&maps[2]);
    fail=false;
    clear(&maps[2]);
    assert(transitions==4 && !shadows.active(&maps[2]) && maps[2].scale==1.f);
    clear(&maps[3]);
    assert(transitions==5 && maps[3].scale==2.f);
    profile(1,1,0);
    for(int i=0;i<8;i++){
        Surface t;
        if(i==0)t.slices=2;
        if(i==1)t.mips=2;
        if(i==2)t.format=0x11;
        if(i==3)t.height=720;
        if(i==4)t.isDepth=false;
        if(i==5)t.renderTarget=false;
        shadows.draw(&t,i==6);
        shadows.sample(&t,true);
        if(i==7)shadows.sample(&t,false);
        clear(&t);
        assert(t.scale==1.f);
        shadows.forget(&t);
    }
}
"""


class CoffeeImage(unittest.TestCase):
    def test_controls(self):
        source = ROOT / "native/src"
        host = next((WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None)
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler)
        code = (source / "gfx/deko/surfaces.cpp").read_text(encoding="utf-8")
        start = code.index("bool is_shadow_map(")
        shape = code[start:code.index("// Images a rescale", start)]
        start = code.index("before_write(s);", code.index("void clear_depth_stencil("))
        clear = code[start + len("before_write(s);"):code.index("fit_scale(s,", start)]
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "image.cpp"
            path.write_text(MAIN, encoding="utf-8")
            path.with_name("policy.inc").write_text(shape, encoding="utf-8")
            path.with_name("clear.inc").write_text(clear, encoding="utf-8")
            exe = path.with_suffix(".exe")
            subprocess.run([compiler, "-std=c++20", "-static", "-I", source, path, "-o", exe],
                           cwd=work, check=True, timeout=60)
            subprocess.run([exe], cwd=work, check=True, timeout=15)
