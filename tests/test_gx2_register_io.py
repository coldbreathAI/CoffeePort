"""Roundtrip real GX2 entry points using synthetic big-endian guest memory."""

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests.test_community_services import ROOT, WW

PROGRAM = r"""
#include <cassert>
#include <cstdint>
#include <bit>
#include <cstring>
#include <initializer_list>
struct Cpu{unsigned r[32];struct { double ps0; } f[32];};
using U=uint32_t;
uint8_t data[4096];
namespace cafe_sync { bool mapped(U a,U n){return a>=16 && uint64_t(a)+n<=sizeof(data);} }
void st8(U p,uint8_t v){assert(cafe_sync::mapped(p,1));data[p]=v;}
void st32(U p,U v){for(int i=0;i<4;i++)st8(p+i,v>>(24-8*i));}
U ld32(U p){assert(cafe_sync::mapped(p,4));U v=0;for(int i=0;i<4;i++)v=(v<<8)|data[p+i];return v;}
U arg(Cpu*c,unsigned i){assert(i<8);return c->r[3+i];}
namespace gx2 { U reg[65536],writes;void set_reg(U addr,U val){assert(addr<65536);reg[addr]=val;++writes;} }
#define HLE(lib,name) void name(Cpu* c)
#include "generic_reg_io.inc"
using Run=void(*)(Cpu*);
void check(Run init,Run get,Run set,std::initializer_list<U> words,std::initializer_list<float> floats={},U bytes=0){
    std::memset(data,0x55,sizeof(data));
    Cpu c{}; c.r[1]=128;c.r[3]=512;
    auto put=[&](U i,U v){if(i<8)c.r[i+3]=v;else st32(c.r[1]+8+(i-8)*4,v);};
    U j=0;
    for(U v:words)put(++j,v);
    unsigned k=0;
    for(float f:floats)c.f[++k].ps0=f;
    init(&c);
    for(U i=1;i<=j+k;i++)put(i,1024+i*8);
    get(&c);
    j=0;
    for(U v:words){U p=1024+8*(++j);if(bytes&(1u<<j)){assert(data[p]==v && data[p+1]==0x55);}else assert(ld32(p)==v);}
    for(float f:floats)assert(std::bit_cast<float>(ld32(1024+8*(++j)))==f);
    if(set){gx2::writes=0;set(&c);assert(gx2::writes>0);}
    c.r[3]=0xfffffffc;init(&c);get(&c);gx2::writes=0;if(set)set(&c);assert(!gx2::writes);
}
#define PAIR(X) GX2Init##X##Reg,GX2Get##X##Reg
#define TRIO(X) PAIR(X),GX2Set##X##Reg
int main(){
    {
        Cpu c{};
        c.r[3]=3;GX2SetAAMode(&c);assert(gx2::reg[0xa301]==3);
        c.r[3]=4;GX2SetAAMode(&c);assert(gx2::reg[0xa301]==3);
        c.r[3]=64;st32(88,0x44332211);st32(92,0x12345678);
        GX2SetHiStencilInfo(&c);
        assert(gx2::reg[0xa34a]==0x44332211&&gx2::reg[0xa34b]==0x12345678);
        c.r[3]=4072;gx2::writes=0;GX2SetHiStencilInfo(&c);assert(!gx2::writes);
        c.r[3]=0;c.r[4]=1;GX2SetSpecialState(&c);
        assert(gx2::reg[0xa206]==0x300&&gx2::reg[0xa204]==0x90000);
        c.r[4]=0;GX2SetSpecialState(&c);
        assert(gx2::reg[0xa206]==0x43f&&gx2::reg[0xa204]==0x1000000);
        c.r[3]=2;gx2::writes=0;GX2SetSpecialState(&c);assert(!gx2::writes);
    }
    check(TRIO(AAMask),{1,2,3,4},{},30);
    assert(ld32(512)==0x04030201 && gx2::reg[0x28c48/4]==ld32(512));
    Cpu c{}; c.r[3]=5;GX2SetAAMask(&c);assert(gx2::reg[0x28c48/4]==5);
    check(PAIR(AlphaTest),nullptr,{1,3},{.75f});assert(ld32(512)==11);
    for(U i=0;i<5;i++)check(TRIO(AlphaToMask),{1,i});
    check(PAIR(BlendConstantColor),nullptr,{},{0,.5f,.25f,1});
    check(PAIR(BlendControl),nullptr,{3,1,2,3,1,4,5,6});
    assert(ld32(516)==(1u|(2u<<8)|(3u<<5)|(1u<<29)|(4u<<16)|(5u<<24)|(6u<<21)));
    check(PAIR(ColorControl),nullptr,{0xcc,0xab,1,0},{},4);assert(ld32(512)==0xccab12);
    check(PAIR(DepthStencilControl),nullptr,{1,1,4,1,1,5,1,2,3,6,6,4,2});
    check(TRIO(LineWidth),{},{2.5f});assert(gx2::reg[0x28a08/4]==20);
    check(TRIO(PointLimits),{},{1,4});assert(ld32(512)==0x00200008);
    check(TRIO(PointSize),{},{1,4});assert(ld32(512)==0x00080020);
    check(PAIR(PolygonControl),nullptr,{1,0,1,1,3,4,0,1,1});
    check(PAIR(PolygonOffset),nullptr,{},{.5f,2,-1,-2,0});assert(ld32(512)==0x42000000);
    check(TRIO(Scissor),{35,50,1280,720});assert(ld32(512)==0x80320023);
    check(TRIO(StencilMask),{30,12,233,4,5,6},{},126);
    check(TRIO(TargetChannelMasks),{0,1,2,3,4,5,6,7});assert(ld32(512)==0x76543210);
    check(TRIO(Viewport),{},{2,4,1280,720,1,0});
    assert(gx2::reg[0x282d0/4]==0 && gx2::reg[0x282d0/4+1]==0x3f800000);
    check(TRIO(Viewport),{},{0,0,0,0,0,1});
    c.r[3]=512;c.r[4]=8000;c.r[5]=12;c.r[6]=0xffffffff;c.r[7]=30;
    GX2InitScissorReg(&c);assert((ld32(516)&0xffff)==8192);
}
"""


class RegisterIO(unittest.TestCase):
    def test_guest_register_io(self):
        compiler = (
            next(
                (WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"),
                None,
            )
            or shutil.which("clang++")
            or shutil.which("g++")
        )
        with tempfile.TemporaryDirectory() as work:
            f = Path(work) / "register.cpp"
            f.write_text(PROGRAM, encoding="utf-8")
            exe = f.with_suffix(".exe")
            subprocess.run(
                [
                    compiler,
                    "-std=c++20",
                    "-static",
                    "-I",
                    ROOT / "native/src/gx2",
                    f,
                    "-o",
                    exe,
                ],
                cwd=work,
                check=True,
                timeout=60,
            )
            subprocess.run([exe], cwd=work, check=True, timeout=12)
