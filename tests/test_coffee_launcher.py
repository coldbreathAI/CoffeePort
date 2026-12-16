import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tests.test_community_services import ROOT, WW

MAIN = r"""
#include "coffee_launch.h"
#include <cassert>
using namespace coffee_launch;
int main(){
    assert(load("",false).mode==0 && prepare());
    assert(save("",true,{2,1,3,1,1}));
    cfg=load("",true);
    assert(cfg.layout==3 && !prepare() && cfg.fps && cfg.diag);
    assert(limit(1u<<30)==(64u<<20) && limit(12)==12);
    assert(!save("",true,{7}) && load("",false).mode==0);
    assert(save("",true,{3}));
    cfg=load("",true);
    assert(prepare() && !limit(200));
    auto f=fopen("coffee-dock.cfg","wb");fputs("CP1 9 2 0 1 1",f);fclose(f);
    assert(load("",true).mode==2);
    for(int i:{1,4}){cfg.mode=i;assert(!prepare() && !limit(200));}
    for(int i=0;i<Count;++i){
        Profile t;
        t.*member[i]=maxval[i];
        assert(valid(t)&&save("",false,t));
        auto loaded=load("",false);
        for(auto key:member)assert(loaded.*key==t.*key);
        ++(t.*member[i]);assert(!valid(t) && !save("",false,t));
    }
    Profile upgrade{0,3,2,1,1,6,2,1,4,2,1,1,1};
    assert(save("",false,upgrade) && !basic(upgrade));
    assert(load("",false).cap==2 && load("",true).mode==2);
    for(auto line:{"CP2 1","CP1 5 0 0 0 0","CP1 1 1 1 1 1 more",
         "CP2 0 3 2 1 1 6 2 1 4 2 1 1 9","CP2 0 3 2 1 1 6 2 1 4 2 1 1 1 1"}){
        auto bad=fopen("bad","wb");fputs(line,bad);fclose(bad);
        Profile t;assert(!read("bad",t));
    }
    upgrade.mode=5;
    cfg=effective(upgrade);assert(!prepare() && !limit(200));
    assert(!cfg.prefetch && !cfg.ram && !cfg.cap && !cfg.filter && !cfg.shadows && !cfg.fxaa);
    assert(cfg.scale==4 && cfg.copies==2 && cfg.diag && cfg.layout==2 && cfg.fps);
    assert(!available(upgrade,Scale) && available(upgrade,Layout));
    assert(describe(cfg,true).find("Safe mode")!=std::string::npos);
    upgrade.mode=3;assert(!effective(upgrade).prefetch);
    upgrade.mode=0;assert(effective(upgrade).prefetch);
    assert(load("",false).mode==0);
}
"""


class Launcher(unittest.TestCase):
    def test_profiles(self):
        self.compile_driver(MAIN)

    def test_maximum_preload(self):
        self.compile_driver(r"""
#include "coffee_launch.h"
#include "coffee_files.h"
#include <cassert>
using namespace coffee_files;
struct Hash {
    size_t n=0;
    void update(const uint8_t*,size_t len) { n+=len; }
    bool matches(const uint8_t* expected) const { return n==*expected; }
};
int main(){
    using namespace coffee_launch;
    Profile p{0,5};
    assert(maximum(p)&&!basic(p)&&save("",false,p));
    cfg=effective(load("",false));
    assert(maximum(cfg)&&prepare()&&limit(3000ull*MiB)==3000ull*MiB);
    auto fp=fopen("coffee-handheld.cfg","rb");assert(fp);
    char tag[4]={};assert(fread(tag,1,3,fp)==3);fclose(fp);
    assert(std::string(tag)=="CP2");
    p.mode=2;assert(!save("",false,p));
    p.mode=0;p.prefetch=1;assert(!save("",false,p));
    assert(!maximum_budget(2560ull*MiB));
    assert(maximum_budget(4096ull*MiB)==1024*MiB);
    assert(maximum_budget(6844ull*MiB)==2236ull*MiB);
    assert(maximum_budget(8192ull*MiB)==3584ull*MiB);
    assert(ram_budget(8192ull*MiB)==1536ull*MiB);

    // Test a multi-GiB inventory without allocating or writing those files.
    std::vector<uint8_t> v(48);
    memcpy(v.data(),"CFI1",4);
    uint32_t count=0;uint64_t total=0;
    auto add=[&](std::string path,uint32_t bytes){
        const auto n=v.size();v.resize(n+38+path.size());
        uint16_t len=uint16_t(path.size());
        memcpy(v.data()+n,&bytes,4);memcpy(v.data()+n+4,&len,2);
        memcpy(v.data()+n+38,path.data(),path.size());
        ++count; total+=bytes;
    };
    add("code/test.rpx",100);
    add("content/a",128*MiB);
    add("content/b",1920*MiB);
    add("content/c",3072ull*MiB);
    memcpy(v.data()+4,&count,4);memcpy(v.data()+8,&total,8);
    Plan warm;
    const auto budget=maximum_budget(6844ull*MiB);
    assert(parse(warm,v.data(),v.size(),false,budget)&&!warm.count);
    assert(parse(warm,v.data(),v.size(),false,budget,nullptr,"",nullptr,true));
    assert(warm.count==2&&warm.ram==2048ull*MiB);
    // A lower heap after shader preparation must honor the new reserve.
    fit(warm,256*MiB);
    assert(warm.count==1&&warm.ram==128*MiB);
    Plan cold;
    assert(parse(cold,v.data(),v.size(),true,budget,nullptr,"",nullptr,true));
    Cache store;
    reserve(cold,store,budget,[](size_t)->void*{return nullptr;});
    assert(!store.data&&!cold.ram&&cold.count==4&&cold.work==total);
    for(auto& file:cold.list)assert(!file.keep);
    uint8_t a[32]={4},b[32]={5};
    warm.list={{5,b,"b",true},{4,a,"a",true,64}};
    warm.count=2;warm.ram=9;
    int allocations=0;
    reserve(warm,store,9,[&](size_t n)->void*{
        ++allocations;
        return n>4?nullptr:std::malloc(n);
    });
    assert(allocations==2&&warm.ram==4&&warm.count==1&&store.capacity==4);
    fp=fopen("a","wb");fwrite("test",1,4,fp);fclose(fp);
    auto ok=[](auto&&...){ return true; };
    auto result=load<Hash>(warm,".",store,ok,ok);
    assert(result.finished==1&&!result.errors&&store.used==4&&!store.find("./b"));
    assert(!memcmp(store.find("./a")->p,"test",4));
}
""")

    def test_compiler_start(self):
        self.compile_driver(r"""
#include "gfx/deko/coffee_compiler.h"
#include <cassert>
#include <thread>
using namespace coffee_compiler;
int main(){
    unsigned tries=0,pauses=0;
    auto pause=[&]{++pauses;};
    assert(warm([&]{
        if(++tries==1)throw std::bad_alloc();
        return true;
    },pause));
    assert(tries==2&&pauses==1);
    assert(!warm([&]()->bool{++tries;throw std::bad_alloc();},pause));
    assert(tries==4&&pauses==2);
    assert(!warm([&]{++tries;return false;},pause));
    assert(tries==5&&pauses==2);
    std::mutex guard;std::condition_variable cv;bool initialized=false;
    auto done=[&]{return initialized;};
    assert(!ready(cv,guard,done,std::chrono::milliseconds(2)));
    std::thread worker([&]{
        std::lock_guard lock(guard);
        initialized=true;
        cv.notify_all();
    });
    assert(ready(cv,guard,done));worker.join();
    assert(ready(cv,guard,done,std::chrono::milliseconds(0)));
}
""")

    def test_present_counter(self):
        self.compile_driver(r"""
#include "coffee_metrics.h"
#include <cassert>
int main(){
    coffee_metrics::PresentationRate rate;
    assert(rate.update(0));
    // 15 frames actually displayed over half a second, independent of how
    // much guest work retired while a shader request held other frames.
    for(int i=1;i<15;++i)assert(!rate.update(i*30000000ull));
    assert(rate.update(500000000)&&rate.fps==30);
    assert(rate.update(1500000000)&&rate.fps==1);
    assert(rate.update(0)&&rate.fps==0);
    for(int i=1;i<30;++i)assert(!rate.update(i*16000000ull));
    assert(rate.update(500000000)&&rate.fps==60);
}
""")

    def test_prefetch(self):
        self.compile_driver(r"""
#include "coffee_prefetch.h"
#include <cassert>
#include <thread>
struct TestHash {
    unsigned sum=0;
    void update(const unsigned char* p,size_t n){while(n--)sum+=*p++;}
    bool matches(const unsigned char* sha){return sha && sum==sha[0];}
};
int main(){
    using namespace coffee_files;
    using namespace coffee_prefetch;
    Plan p;
    unsigned char sha[32]={6};
    p.list={{3,sha,"one",true},{3,sha,"bad",true},{3,sha,"missing",true}};
    p.count=3;p.ram=9;
    assert(!eligible(p,1024*MiB,true)&&!eligible(p,3072*MiB,false));
    p.cold=true;assert(!eligible(p,3072*MiB,true));p.cold=false;
    assert(eligible(p,3072*MiB,true));
    auto f=fopen("one","wb");fwrite("\1\2\3",1,3,f);fclose(f);
    f=fopen("bad","wb");fwrite("abc",1,3,f);fclose(f);
    Job j;
    Cache visible;
    assert(!j.publish(visible,3072*MiB));
    std::thread reader([&]{j.run<TestHash>(p,".");});
    reader.join();
    assert(!visible.find("./one")&&j.errors==2&&j.result.errors==2);
    assert(j.issues[0].first==2&&!j.issues[0].second&&j.issues[1].second);
    assert(j.publish(visible,3072*MiB)&&visible.used==3);
    assert(visible.find("./one")->p[1]==2&&!visible.find("./bad")&&!visible.find("./missing"));
    Job cancelled;
    cancelled.stop.store(true);cancelled.run<TestHash>(p,".");
    assert(!cancelled.publish(visible,3072*MiB)&&visible.used==3);
    Job low;low.run<TestHash>(p,".");
    assert(!low.publish(visible,1)&&!low.staged.data);
    p.ram=129*MiB;assert(!eligible(p,4096ull*MiB,true));
}
""")

    def compile_driver(self, code):
        host = next((WW.parent / "Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"), None)
        compiler = host or shutil.which("clang++") or shutil.which("g++")
        self.assertTrue(compiler)
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "profiles.cpp"
            path.write_text(code, encoding="utf-8")
            exe = path.with_suffix(".exe")
            subprocess.run([compiler, "-std=c++20", "-static", "-I", ROOT / "native/src",
                            path, "-o", exe], cwd=work, check=True, timeout=60)
            subprocess.run([exe], cwd=work, check=True, timeout=15)
