// SPDX-License-Identifier: MPL-2.0
#pragma once
#include "channels.h"
namespace menu {
using namespace channels;
static u32 ink, rim, edge, glass, cyan, tray, shadow;
static void palette(){
    bg=rgb(dark?0x121e2c:0xf1f5f7); panel=rgb(dark?0x283949:0xdce9ee);
    focus=rgb(dark?0x154869:0xd0f3ff);white=rgb(dark?0xf6fbff:0x263e50);
    muted=rgb(dark?0xb1c7d7:0x526c7c);blue=rgb(dark?0x69dcff:0x007da7);
    ink=rgb(dark?0xddecf7:0x405769);rim=rgb(dark?0x405464:0xc2d0d7);
    edge=rgb(dark?0x536d82:0xffffff);glass=rgb(dark?0x283b4c:0xffffff);
    cyan=rgb(dark?0x4fe3ff:0x06bdea);tray=rgb(dark?0x1d2c3c:0xe1e8ed);
    shadow=rgb(dark?0x06121e:0x8ea5b3);
}
inline u32 blend(u32 a,u32 b,int k){
    const u32 n=std::clamp(k,0,256);
    return 0xff000000u|((((a&0xff00ff)*(256-n)+(b&0xff00ff)*n)>>8)&0xff00ff)|
        ((((a&0xff00)*(256-n)+(b&0xff00)*n)>>8)&0xff00);
}
inline void dot(int x,int y,u32 c,int alpha=256){
    if(unsigned(x)>=1280||unsigned(y)>=720)return;
    auto& p=pixels[y*pitch+x]; p=blend(p,c,alpha);
}
inline void round(int x,int y,int w,int h,int radius,u32 a,u32 b,int opacity=256){
    for(int j=0;j<h;j++){
        int dy=std::max(0,radius-1-std::min(j,h-1-j));
        float off=dy?radius-std::sqrt(float(radius*radius)-float(dy+.5f)*float(dy+.5f)):0;
        int skip=int(off),left=x+skip,right=x+w-1-skip;
        u32 c=blend(a,b,256*j/h);
        int alpha=int((1.f-off+skip)*opacity);
        dot(left,y+j,c,alpha);dot(right,y+j,c,alpha);
        if(opacity==256)box(left+1,y+j,right-left-1,1,c);
        else for(int i=left+1;i<right;i++)dot(i,y+j,c,opacity);
    }
}
inline void fill(int x,int y,int w,int h,int r,u32 c,int opacity=256){round(x,y,w,h,r,c,c,opacity);}
inline void center(int cx,int y,int w,const string& s,int size,u32 c){
    label(cx-w/2,y,s,size,c,cx+w/2,true);
}
inline void surface(int x,int y,int w,int h,int r){
    fill(x-2,y+2,w+4,h+3,r+2,shadow,28);
    fill(x-1,y+1,w+2,h+2,r+1,shadow,60);
    round(x,y,w,h,r,edge,rim);
    round(x+1,y+1,w-2,h-2,r-1,glass,blend(glass,tray,140));
}
static void background(){
    palette();
    const auto topColor=rgb(dark?0x172b3c:0xe2ebf0), low=rgb(dark?0x132331:0xe9f0f3);
    for(int j=0;j<720;j++){
        auto c=j<300?blend(topColor,bg,j*256/300):blend(bg,low,(j-300)*256/420);
        if((j&3)==1)c=blend(c,glass,26);
        box(0,j,1280,1,c);
    }
}
static void masthead(const string& title,bool dock){
    draw_coffee_logo(pixels,pitch,channels::left,10);
    label(channels::left+64,18,"CoffeePort",28,white,346);
    center(640,20,590,title,24,ink);
    int x=963;
    if(dock){
        fill(x,27,32,21,4,muted);
        fill(x+3,30,26,15,2,bg);
        fill(x+10,50,12,2,1,muted);
    }else{
        fill(x,28,34,19,6,muted);
        fill(x+7,30,20,15,1,bg);
        fill(x+2,33,3,3,1,bg);fill(x+29,39,3,3,1,bg);
    }
    label(1007,25,dock?tr("Docked",launcher_es::docked):tr("Handheld",launcher_es::handheld),18,muted,1103);
    surface(1114,19,75,35,17);
    fill(1126,35,13,3,1,muted);
    label(1146,25,es?"ES":"EN",17,blue,1185);
}
static void iconBackdrop(const Game& g,int x,int y){
    // Fill the sides of a square NRO icon with soft samples from its edges.
    // The full icon stays intact, including any title or logo at the edges.
    const auto& img=g.artwork;
    constexpr int pad=(width-height)/2;
    u32 colors[2][8]{};
    for(int side=0;side<2;side++)for(int band=0;band<8;++band){
        unsigned r=0,gc=0,b=0;
        for(int v=0;v<32;v+=2)for(int u=0;u<32;u+=2){
            auto c=img[(band*32+v)*256+(side?224:0)+u];
            r+=c&255;gc+=(c>>8)&255;b+=(c>>16)&255;
        }
        colors[side][band]=0xff000000u|(b>>8)<<16|(gc>>8)<<8|(r>>8);
    }
    for(int j=0;j<height;j++){
        int v=j*7*256/height,k=v>>8;
        for(int side=0;side<2;side++){
            auto c=blend(colors[side][k],colors[side][k+1],v&255);
            for(int i=0;i<pad;i++){
                int dx=side?width-1-i:i;
                int dy=std::min(j,height-1-j);
                if(i<14&&dy<14&&(14-i)*(14-i)+(14-dy)*(14-dy)>196)continue;
                auto shade=blend(c,rgb(0x0b2433),80-i);
                auto original=img[(j*255/(height-1))*256+(side?255:0)];
                dot(x+dx,y+j,blend(shade,original,i*i*200/(pad*pad)));
            }
        }
        for(int i=0;i<height;++i){
            int u=i*255*256/(height-1),v=j*255*256/(height-1);
            int l=std::min(u>>8,254),t=std::min(v>>8,254);
            auto* p=&img[t*256+l];
            u-=l*256;v-=t*256;
            auto shade=blend(blend(p[0],p[1],u),blend(p[256],p[257],u),v);
            int mid=std::min(i,height-1-i);
            dot(x+pad+i,y+j,shade,std::min(256,96+mid*40));
        }
    }
}
static void channel(Game* g,int x,int y,bool selected){
    if(selected){
        fill(x-9,y-7,width+18,height+18,23,cyan,36);
        fill(x-7,y-6,width+14,height+14,21,cyan,68);
        round(x-6,y-6,width+12,height+12,20,cyan,rgb(dark?0x07b9f4:0x00a3d8));
        fill(x-2,y-2,width+4,height+4,16,rgb(0xffffff));
    }else if(g){
        fill(x-2,y+1,width+4,height+4,16,shadow,42);
        fill(x-1,y+1,width+2,height+2,15,shadow,110);
        fill(x-1,y-1,width+2,height+2,15,edge);
    }
    if(!g){
        fill(x,y+2,width,height,14,glass,190);
        fill(x,y,width,height,14,blend(bg,rim,128));
        round(x+1,y+2,width-2,height-3,13,rgb(dark?0x101b27:0xd7e0e6),rgb(dark?0x1c2b39:0xe7edf1));
        for(int n=0;n<4;++n){
            int u=x+width/2-18+20*(n%2),v=y+height/2-18+20*(n/2);
            fill(u,v+1,16,16,5,glass,165);
            fill(u,v,16,16,5,blend(rim,bg,30));
        }
        return;
    }
    const auto& img=g->artwork;
    if(img.size()==width*height){
        for(int j=0;j<height;++j){
            int d=std::max(0,14-std::min(j,height-1-j));
            int inset=d?int(14.5f-std::sqrt(float(196-d*d))):0;
            std::copy_n(&img[j*width+inset],width-2*inset,pixels+(y+j)*pitch+x+inset);
        }
    }else if(img.size()==256*256)iconBackdrop(*g,x,y);
    else{
        constexpr unsigned paint[]={0x168baa,0x4571ad,0x1f9983,0x82539a,0xd66c3a,0x955478};
        unsigned n=0;
        for(unsigned char letter:g->title)n=n*31+letter;
        auto shade=rgb(paint[n%6]);
        round(x,y,width,height,14,blend(shade,rgb(0xffffff),38),blend(shade,rgb(0x102233),72));
        center(x+width/2,y+55,width-18,g->title,24,rgb(0xffffff));
    }
    // A very thin glass edge keeps pale artwork legible against either theme.
    for(int i=13;i<width-13;++i){
        dot(x+i,y,rgb(0xffffff),115);
        dot(x+i,y+height-1,rgb(0x07121a),55);
    }
#ifdef COFFEE_LOCAL_UPDATES
    if(!g->replacement.empty()){
        fill(x+width-148,y+height-37,139,28,12,rgb(0x102336),225);
        center(x+width-79,y+height-33,132,tr("Engine  ",launcher_es::engine_prefix)+g->engine,16,rgb(0xffffff));
    }
#endif
    if(!g->ready()){
        fill(x+9,y+height-42,width-18,33,12,rgb(0x132c40),230);
        center(x+width/2,y+height-37,width-24,g->legacy?tr("Update needed",launcher_es::update_needed):
               tr("Check folder",launcher_es::check_folder),17,rgb(0xffdf8f));
    }
}
static void pager(int total,int selected){
    int pages=(total+capacity-1)/capacity;
    if(pages<2)return;
    int here=selected/capacity,lo=std::clamp(here-4,0,std::max(0,pages-9));
    int visible=std::min(9,pages);
    for(int j=0;j<visible;j++){
        int x=640+(2*j-visible+1)*10;
        bool active=lo+j==here;
        fill(x-(active?7:5),573-(active?7:5),active?14:10,active?14:10,active?7:5,active?cyan:rim);
    }
    for(int sign:{-1,1}){
        int x=640+sign*591;
        for(int y=-18;y<=18;++y)
            for(int j=0;j<6;++j)dot(x+sign*(7-std::abs(y)+j),318+y,blue);
        center(x,350,48,sign<0?"L":"R",16,muted);
    }
}
static void clockShelf(std::time_t now){
    for(int i=0;i<1280;++i){
        float t=std::clamp((178.f-std::abs(i-640))/75.f,0.f,1.f);
        float y=607+61*t*t*(3-2*t);
        int p=int(y);
        box(i,p,1,720-p,tray);
        dot(i,p-2,edge,180);dot(i,p-1,cyan,110);
        dot(i,p,cyan,int((1-(y-p))*250));dot(i,p+1,cyan,236);dot(i,p+2,cyan,int((y-p)*246));
        for(int j=3;j<12;++j)dot(i,p+j,shadow,(12-j)*8);
    }
    std::tm local{};
#ifdef __SWITCH__
    TimeCalendarTime time{};
    TimeCalendarAdditionalInfo info{};
    if(now>=0 && R_SUCCEEDED(timeToCalendarTimeWithMyRule(u64(now),&time,&info)) && info.wday<7){
        local.tm_hour=time.hour;local.tm_min=time.minute;
        local.tm_wday=info.wday;local.tm_mday=time.day;local.tm_mon=time.month-1;
    }else
#endif
    if(auto* value=std::localtime(&now))local=*value;
    char text[48]{};
    std::snprintf(text,sizeof text,"%02d:%02d",local.tm_hour,local.tm_min);
    center(640,591,245,text,34,blue);
    constexpr const char* days[]={"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
    std::snprintf(text,sizeof text,"%s  %02d / %02d",es?launcher_es::days[local.tm_wday]:days[local.tm_wday],
        es?local.tm_mday:local.tm_mon+1,es?local.tm_mon+1:local.tm_mday);
    center(640,634,238,text,19,ink);
    fill(616,690,48,5,2,rim);
}
static void shortcut(int x,int w,const char* key,const char* text,bool primary=false){
    int y=635;
    surface(x,y,w,54,27);
    if(primary)round(x+1,y+1,w-2,52,26,rgb(0x04b8df),rgb(0x008cc4));
    fill(x+10,y+10,34,34,17,primary?rgb(0xffffff):panel);
    center(x+27,y+16,31,key,17,primary?rgb(0x007fae):ink);
    label(x+50,y+14,text,19,primary?rgb(0xffffff):ink,x+w-10,true);
}
static void controls(bool any,bool ready,bool adjustable){
    shortcut(38,116,"B",tr("Exit",launcher_es::exit_menu));
    shortcut(167,142,"L3",tr("Theme",launcher_es::theme));
    shortcut(322,157,"R3",tr("Refresh",launcher_es::reload_menu));
    if(!any)return;
    if(adjustable)shortcut(805,130,"Y",tr("Cache",launcher_es::cache_menu));
    shortcut(948,154,"X",tr("Settings",launcher_es::open_menu));
    if(ready)shortcut(1115,127,"A",tr("Play",launcher_es::play_menu),true);
}
}
