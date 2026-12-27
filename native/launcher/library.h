// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <algorithm>
#include <array>
#include "../src/coffee_game_dir.h"
#include "../src/coffee_return.h"
#include <cerrno>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#ifdef _WIN32
#include <direct.h>
#endif
#include <string>
#include <sys/stat.h>
#include <vector>

#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 512
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
namespace coffee_library {
using std::string;
inline bool sameName(std::string_view a,std::string_view b){
    return a.size()==b.size()&&std::equal(a.begin(),a.end(),b.begin(),
        [](unsigned char l,unsigned char r){return std::tolower(l)==std::tolower(r);});
}
inline bool extension(const string& path,std::string_view suffix){
    return path.size()>suffix.size()&&sameName(std::string_view(path).substr(path.size()-suffix.size()),suffix);
}
inline bool isDirectory(const string& path){
    struct stat st{};
    return !stat(path.c_str(),&st)&&S_ISDIR(st.st_mode);
}
struct Game {
    string folder,file,title,id,version,engine,expected;
    bool legacy=false, supportsReturn=false, shortReturn=false;
#ifdef COFFEE_LOCAL_UPDATES
    string replacement;
    const string& executable()const {return replacement.empty()?file:replacement;}
#else
    const string& executable()const {return file;}
#endif
    // Recognition and launchability are separate. A moved executable still
    // opens its compiled path, irrespective of the selected NRO or argv[0].
    bool ready()const {return !legacy&&!expected.empty()&&sameName(id,expected);}
    uint64_t imageAt=0,imageSize=0;
    int level=0;
    std::vector<uint32_t> icon;
    // Keep full resolution only for the visible page.
    std::vector<uint32_t> artwork;
    bool tried=false;
    bool installed()const {
        struct stat st{};
        if(!isDirectory(folder+"game/content"))return false;
        const auto code=folder+"game/code";
        DIR* dir=opendir(code.c_str());if(!dir)return false;
        bool found=false;
        while(auto item=readdir(dir)){
            string name=item->d_name;
            if(extension(name,".rpx")&&!stat((code+"/"+name).c_str(),&st)&&S_ISREG(st.st_mode)&&st.st_size>0){found=true;break;}
        }
        closedir(dir);return found;
    }
    void thumbnail(){
        if(tried||!imageSize)return;
        tried=true;
        FILE* f=std::fopen(file.c_str(),"rb");if(!f)return;
        std::vector<unsigned char> data(imageSize);
        const bool ok=!std::fseek(f,long(imageAt),SEEK_SET)&&std::fread(data.data(),1,data.size(),f)==imageSize;
        std::fclose(f);if(!ok)return;
        int w=0,h=0,n=0;
        auto raw=stbi_load_from_memory(data.data(),int(imageSize),&w,&h,&n,3);
        if(!raw)return;
        if(w==256&&h==256){
            artwork.resize(256*256);
            for(unsigned i=0;i<256*256;++i) {
                auto p=raw+i*3;
                artwork[i]=0xff000000u|p[0]|(unsigned(p[1])<<8)|(unsigned(p[2])<<16);
            }
            icon.resize(64*64);
            for(unsigned y=0;y<64;y++)for(unsigned x=0;x<64;x++){
                uint32_t r=0,g=0,b=0;
                for(unsigned j=0;j<4;j++)for(unsigned i=0;i<4;i++){
                    auto* p=raw+((4*y+j)*256+4*x+i)*3;
                    r+=p[0];g+=p[1];b+=p[2];
                }
                icon[64*y+x]=0xff000000|(r>>4)|((g>>4)<<8)|((b>>4)<<16);
            }
        }
        stbi_image_free(raw);
    }
};
inline bool readAt(FILE* f,uint64_t pos,void* out,size_t len,long end){
    return pos<=uint64_t(end) && len<=uint64_t(end)-pos && !std::fseek(f,long(pos),SEEK_SET)
        && std::fread(out,1,len,f)==len;
}
inline bool metadata(Game& g,FILE* f){
    uint32_t h[16]={};
    if(std::fseek(f,0,SEEK_END))return false;
    const auto end=std::ftell(f);
    if(end<128||!readAt(f,0,h,sizeof h,end)||std::memcmp(h+4,"NRO0",4)||h[6]<128||h[6]>uint64_t(end))return false;
    uint64_t a[5]={};
    uint64_t base=h[6];
    if(readAt(f,base,a,sizeof a,end)&&!std::memcmp(a,"ASET",4)){
        if(a[3]<32*1024*1024&&a[4]>=0x3070){
            char name[513]={},ver[17]={};
            if(readAt(f,base+a[3],name,512,end)&&name[0])g.title=name;
            if(readAt(f,base+a[3]+0x3060,ver,16,end))g.version=ver;
        }
        if(a[1]<32*1024*1024&&a[2]<=512*1024&&base+a[1]+a[2]<=uint64_t(end)){
            g.imageAt=base+a[1];g.imageSize=a[2];
        }
    }
    // The NACP title and user-selected version do not identify a runtime.
    // Pair each engine signature with its own generation's storage layout.
    if(h[10]<128||h[10]>=base||h[11]>base-h[10])return false;
    const string current=string(coffee_game_dir::root)+"/";
    constexpr std::string_view previous="sdmc:/switch/Nexo-";
    constexpr size_t block=256*1024;
    const size_t limit=std::min<size_t>(h[11],8u<<20);
    string data;
    bool oldPath=false,oldTag=false;
    for(size_t offset=0;offset<limit;){
        size_t count=std::min(block,limit-offset);
        size_t kept=data.size();
        data.resize(kept+count);
        if(!readAt(f,uint64_t(h[10])+offset,data.data()+kept,count,end))return false;
        auto readPath=[&](std::string_view prefix, bool legacy){
            for(size_t p=0;(p=data.find(prefix,p))!=string::npos;){
                p+=prefix.size();
                const auto endPath=data.find('\0',p);
                if(endPath==string::npos||endPath-p>255)continue;
                auto name=data.substr(p,endPath-p);
                if(legacy){
                    if(name=="Mario"||(name.size()==16&&name.find_first_not_of("0123456789ABCDEFabcdef")==string::npos)){
                        oldPath=true;break;
                    }
                }else if(coffee_game_dir::valid_folder(name)&&name.front()!='.'){
                    g.expected=name;break;
                }
            }
        };
        if(g.expected.empty())readPath(current,false);
        if(!oldPath)readPath(previous,true);
        auto readVersion=[&](std::string_view tag,bool legacy){
            size_t pos=0;
            while((pos=data.find(tag,pos))!=string::npos){
                const auto first=pos+tag.size();
                pos=first;
                const auto last=data.find(", build ",first);
                if(last==string::npos||last-first>14)continue;
                const auto version=data.substr(first,last-first);
                if(version.empty()||version.find_first_not_of("0123456789.")!=string::npos)continue;
                unsigned major=0,minor=0,patch=0;char extra=0;
                if(std::sscanf(version.c_str(),"%3u.%3u.%3u%c",&major,&minor,&patch,&extra)!=3)continue;
                // Wait for a complete format string at a block boundary.
                // A custom NACP version cannot confer the shortcut on old ports.
                if (offset+count<limit && data.find('\0',last)==string::npos) continue;
                g.supportsReturn=!legacy && data.compare(last,sizeof(coffee_return::marker)-1,coffee_return::marker)==0;
                g.shortReturn=g.supportsReturn && data.compare(last,sizeof(coffee_return::short_marker)-1,coffee_return::short_marker)==0;
                g.engine=version;
                oldTag=legacy;
                if(!legacy){
                    if(major||minor>4||(minor==4&&patch>=23)||(minor==1&&patch>=10))g.level=3;
                    else if(minor==4&&patch==22)g.level=2;
                }
                break;
            }
        };
        if(g.engine.empty())readVersion(", CoffeePort ",false);
        if(g.engine.empty())readVersion(", Nexo ",true);
        if(!g.engine.empty()&&!oldTag&&!g.expected.empty())return true;
        if(oldPath&&oldTag){g.legacy=true;g.expected.clear();return true;}
        if(data.size()>384)data.erase(0,data.size()-384);
        offset+=count;
    }
    return false;
}
struct Status {
    bool inaccessible=false;
    int incomplete=0,unsupported=0,archives=0,loose=0,raw=0,nested=0;
    bool clean()const{return !inaccessible&&!incomplete&&!unsupported&&!archives&&!loose&&!raw&&!nested;}
};
inline bool directory(const string& path){
    struct stat st{};
    if(!stat(path.c_str(),&st))return S_ISDIR(st.st_mode);
    if(errno!=ENOENT)return false;
#ifdef _WIN32
    return ::_mkdir(path.c_str())==0;
#else
    return !mkdir(path.c_str(),0777);
#endif
}
inline std::vector<Game> library(Status& status,const string& root=coffee_game_dir::root){
    status={};
    std::vector<Game> v;
    const auto slash=root.rfind('/');
    if(slash==string::npos||!directory(root.substr(0,slash))||!directory(root)){
        status.inaccessible=true;
        return v;
    }
    DIR* dir=opendir(root.c_str());
    if(!dir){status.inaccessible=true;return v;}
    while(auto e=readdir(dir)){
        string n=e->d_name;
        if(n.empty()||n.front()=='.'||!coffee_game_dir::valid_folder(n))continue;
        const auto path=root+"/"+n;
        struct stat st{};
        if(stat(path.c_str(),&st)){++status.incomplete;continue;}
        if(!S_ISDIR(st.st_mode)){
            if(extension(n,".zip")||extension(n,".7z")||extension(n,".rar"))++status.archives;
            else if(extension(n,".nro"))++status.loose;
            else if(extension(n,".wua")||extension(n,".wud")||extension(n,".wux")||extension(n,".rpx"))++status.raw;
            continue;
        }
        Game base;
        base.id=n;base.title=n;base.folder=path+"/";
        if(!base.installed()){
            if(isDirectory(path+"/code")&&isDirectory(path+"/content"))++status.raw;
            else if(isDirectory(path+"/switch/CoffeePort/games")||isDirectory(path+"/CoffeePort/games")||
                    (sameName(n,"CoffeePort")&&isDirectory(path+"/games")))++status.nested;
            else ++status.incomplete;
            continue;
        }
        // Prefer a correctly bound current NRO even if an old one was left
        // beside it. Never select arbitrarily between two renamed builds.
        DIR* contents=opendir(path.c_str());
        if(!contents){++status.unsupported;continue;}
        Game best;
        int priority=0;
        bool ambiguous=false;
        while(auto item=readdir(contents)){
            string leaf=item->d_name;
            if(!extension(leaf,".nro")||leaf.front()=='.'||!coffee_game_dir::valid_folder(leaf))continue;
            Game g=base;
            g.file=g.folder+leaf;
            if(stat(g.file.c_str(),&st)||!S_ISREG(st.st_mode))continue;
            FILE* f=std::fopen(g.file.c_str(),"rb");
            if(!f)continue;
            const bool ok=metadata(g,f);std::fclose(f);
            if(!ok)continue;
            const int rank=(g.ready()?5:g.legacy?1:3)+(sameName(leaf,n+".nro")?1:0);
            if(rank>priority){
                priority=rank;best=std::move(g);ambiguous=false;
                if(rank==6)break;
            }else if(rank==priority)ambiguous=true;
        }
        closedir(contents);
        if(!priority||ambiguous){++status.unsupported;continue;}
        v.push_back(std::move(best));
    }
    closedir(dir);
    std::sort(v.begin(),v.end(),[](auto& a,auto& b){return a.title==b.title?a.id<b.id:a.title<b.title;});
    return v;
}
}
