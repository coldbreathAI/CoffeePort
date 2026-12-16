// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <cerrno>

namespace coffee_launch {
struct Profile {
    // Preserve the five original CP1 fields and their meanings.
    int mode=0, ram=0, layout=0, diag=0, fps=0;
    int scale=0, cap=0, sync=0, filter=0, shadows=0, fxaa=0, copies=0, prefetch=0;
};
inline Profile cfg;
enum Field { Mode, Ram, Layout, Diagnostics, Counter, Scale, Cap, Sync, Filter, Shadows, Fxaa, Copies, Prefetch, Count };
inline constexpr std::array<int Profile::*,Count> member={
    &Profile::mode,&Profile::ram,&Profile::layout,&Profile::diag,&Profile::fps,
    &Profile::scale,&Profile::cap,&Profile::sync,&Profile::filter,&Profile::shadows,&Profile::fxaa,
    &Profile::copies,&Profile::prefetch
};
inline constexpr std::array<int,Count> maxval={5,5,4,1,1,6,3,2,4,2,2,2,1};
inline constexpr const char* modes[]={"Normal","Quick","Smart preload","Shaders only","Verify files","Safe mode"};
inline constexpr const char* ramnames[]={"Automatic","64 MiB","128 MiB","256 MiB","512 MiB","Maximum"};
inline constexpr const char* layouts[]={"Game default","TV","GamePad","Picture in picture","Split screen"};
inline constexpr const char* scales[]={"Auto","75-100%","50%","75%","100%","125%","150%"};
inline constexpr int caps[]={0,30,40,60}, aniso[]={0,2,4,8,16};
inline constexpr float factors[]={1.f,1.f,.50f,.75f,1.f,1.25f,1.50f};
inline std::string path(bool dock){return dock?"coffee-dock.cfg":"coffee-handheld.cfg";}
inline constexpr bool maximum(const Profile& p){return p.mode==0 && p.ram==5 && !p.prefetch;}
inline bool valid(const Profile& p){
    for(size_t i=0;i<Count;++i)if(p.*member[i]<0 || p.*member[i]>maxval[i])return false;
    return p.ram!=5 || maximum(p);
}
inline bool basic(const Profile& p){
    if(p.mode>4 || p.ram>4)return false;
    for(size_t i=Scale;i<Count;++i)if(p.*member[i])return false;
    return true;
}
inline bool read(const std::string& file,Profile& p){
    FILE* f=std::fopen(file.c_str(),"rb"); if(!f)return false;
    char data[64]{};
    const size_t n=std::fread(data,1,sizeof data,f);
    bool ok=n>=13 && n<sizeof data && !std::ferror(f);
    std::fclose(f);
    if(!ok||data[0]!='C'||data[1]!='P'||(data[2]!='1'&&data[2]!='2'))return false;
    const bool legacy=data[2]=='1';
    const size_t count=legacy?5:size_t(Count);
    Profile t;
    size_t i=3;
    for(size_t k=0;k<count;k++){
        if(i+1>=n||data[i]!=' '||data[i+1]<'0'||data[i+1]>'9')return false;
        t.*member[k]=data[i+1]-'0';
        i+=2;
    }
    if(i<n&&data[i]=='\r')++i;
    if(i<n&&data[i]=='\n')++i;
    if(i!=n || (legacy&&!basic(t)) || !valid(t))return false;
    p=t;return true;
}
inline Profile load(const std::string& dir,bool dock){
    Profile t;auto file=dir+path(dock);if(!read(file,t))read(file+".bak",t);return t;
}
inline bool save(const std::string& dir,bool dock,const Profile& p){
    if(!valid(p))return false;
    const bool legacy=basic(p);
    std::string data=legacy?"CP1":"CP2";
    for(size_t i=0;i<(legacy?5:size_t(Count));++i){
        data+=' ';data+=char('0'+p.*member[i]);
    }
    data+='\n';
    auto file=dir+path(dock),tmp=file+".tmp",bak=file+".bak";
    FILE* f=std::fopen(tmp.c_str(),"wb");if(!f)return false;
    const bool ok=std::fwrite(data.data(),1,data.size(),f)==data.size();
    if(std::fclose(f)||!ok)return false;
    Profile test;
    if(!read(tmp,test))return false;
    for(auto field:member)if(test.*field!=p.*field)return false;
    if(read(file,test)){
        if(std::remove(bak.c_str()) && errno!=ENOENT)return false;
        if(std::rename(file.c_str(),bak.c_str()))return false;
    }else if(std::remove(file.c_str()) && errno!=ENOENT)return false;
    if(!std::rename(tmp.c_str(),file.c_str()))return true;
    std::rename(bak.c_str(),file.c_str());return false;
}
inline bool usesRam(int mode){return mode==0||mode==2;}
inline bool available(const Profile& p,int field){
    if(field==Ram)return usesRam(p.mode);
    if(field==Prefetch)return p.mode==0;
    return p.mode!=5||field<Scale;
}
inline Profile effective(Profile p){
    if(!valid(p))return {};
    if(!usesRam(p.mode))p.ram=0;
    if(p.mode!=0)p.prefetch=0;
    if(p.mode==5){
        // Fixed native scale, game timing, default sampler states and synchronous copies.
        p=Profile{5,0,p.layout,p.diag,p.fps};
        p.scale=4;p.copies=2;
    }
    return p;
}
inline bool prepare(){return cfg.mode==0||cfg.mode==3;}
inline size_t limit(size_t budget){
    if(!usesRam(cfg.mode))return 0;
    if(maximum(cfg))return budget;
    return cfg.ram?std::min(budget,size_t(32*1024*1024)<<cfg.ram):budget;
}
inline std::string describe(const Profile& p,bool dock){
    char mode[288];
    std::snprintf(mode,sizeof mode,"%s / %s / %s / %s / fps=%d scale=%s cap=%d sync=%d aniso=%d shadows=%d fxaa=%d copies=%d prefetch=%d",
        dock?"dock":"handheld",modes[p.mode],usesRam(p.mode)?ramnames[p.ram]:"No preload",layouts[p.layout],p.fps,
        scales[p.scale],caps[p.cap],p.sync,aniso[p.filter],p.shadows,p.fxaa,p.copies,p.prefetch);
    return mode;
}
}
