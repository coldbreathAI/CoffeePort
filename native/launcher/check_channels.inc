// SPDX-License-Identifier: MPL-2.0
// Test-only, original channel art drawn into a mock framebuffer. No ROM assets.
namespace fixture {
using namespace menu;
static void capture(const char* name){
    auto f=std::fopen(name,"wb");assert(f);
    for(int y=0;y<720;y++)assert(std::fwrite(pixels+y*pitch,4,1280,f)==1280);
    assert(!std::fclose(f));
}
static void art(int index,Game& game){
    constexpr int w=channels::width,h=channels::height;
    constexpr u32 color[][2]={
        {0x267ce3,0xa0e7fd},{0x2a233e,0x904598},{0x087bac,0x3bd7cd},
        {0xfaa03d,0xee4425},{0xbdeafb,0xf6fcff},{0x4ab964,0xa8d745},
        {0x035fd3,0x282e88},{0xe51e36,0xb70b35},{0xe587b2,0xfbcca0}};
    auto a=rgb(color[index][0]),b=rgb(color[index][1]),paper=rgb(0xffffff);
    auto circle=[](int x,int y,int r,u32 c,int opacity=256){fill(x-r,y-r,2*r,2*r,r,c,opacity);};
    round(0,0,w,h,0,a,b);
    switch(index){
    case 0:
        circle(193,40,23,rgb(0xffe6a3));
        for(int x=0;x<w;x++){
            int y=27+int(0.88f*std::abs(x-112));
            int back=58+int(0.67f*std::abs(x-195));
            box(x,back,1,h-back,rgb(0x567fc0));
            box(x,y,1,h-y,x<112?rgb(0x184892):rgb(0x205dba));
            if(y<51+8*std::sin(x*.25))box(x,y,1,7+int(4*std::cos(x*.32)),paper);
            int lake=104+int(10*std::cos(.036*x));
            box(x,lake,1,h-lake,rgb(0x174471));
        }
        center(132,84,240,"A L P I N E",28,paper);break;
    case 1:
        for(int i=1;i<96;i++)circle((i*73)%257,(i*37)%140,1,paper,70+(i*29%160));
        circle(131,70,53,rgb(0xffb98a));circle(131,70,50,rgb(0x352356));
        center(132,47,238,"ORBIT",34,paper);center(132,90,150,"O D Y S S E Y",14,rgb(0xffdbac));break;
    case 2:
        for(int i=0;i<30;i++)circle((i*73)%257,(i*57)%145,3+i%9,paper,39);
        center(132,37,240,"Blue Hour",33,paper);
        for(int y=0;y<3;y++)for(int x=0;x<w;x++){
            int y1=98+17*y+int(8*std::sin(.037*x+y));
            box(x,y1,1,h-y1,blend(rgb(0x087bab),rgb(0x10cfc5),y*64));
        }
        break;
    case 3:
        for(int i=0;i<11;++i)for(int y=0;y<h;y++)box(i*29-y/2,y,9,1,blend(a,b,100));
        fill(43,39,178,70,35,paper);
        center(132,52,172,"D A S H",32,rgb(0xe6491c));break;
    case 4:
        circle(130,70,58,rgb(0xa6cde2));circle(130,70,56,paper);
        for(int i=0;i<9;i++){
            int bh=12+(i*28)%62;
            fill(78+i*12,70-bh/2,8,bh,4,blend(rgb(0x205ebf),rgb(0x02bfbb),i*30));
        }
        break;
    case 5:
        for(int i=0;i<10;i++){
            int x=13+29*i,y=13+(23*i%20);
            for(int j=0;j<4;j++)circle(x+5*(j%2),y+5*(j/2),5,paper,170);
            circle(x+3,y+3,4,rgb(0xffdc27));
        }
        center(132,53,235,"Meadow",33,paper);
        for(int i=0;i<11;i++)circle(i*27,155,27+i%7,rgb(0x218761),144);
        break;
    case 6:
        for(int y=1;y<149;y+=12)for(int x=0;x<270;x+=26)
            fill(x+(y%5)*7,y,17,7,3,rgb(0x1775dc),127);
        center(132,35,245,"PIXEL",34,paper);center(132,78,246,"A R C A D E",19,rgb(0xffea65));break;
    case 7:
        for(int i=0;i<6;i++)for(int j=0;j<2;j++)
            fill(99+i*12,22+12*j,12,12,0,(i+j)%2?paper:rgb(0x4c1026));
        center(132,54,252,"RALLY  8",34,paper);
        fill(71,104,121,3,1,paper);break;
    case 8:
        circle(134,61,35,rgb(0xffecb2));
        for(int x=0;x<w;x++){
            int y=98+int(13*std::sin(.04*x));
            box(x,y,1,h-y,rgb(0x843761));
            int near=123+int(9*std::cos(.05*x));
            box(x,near,1,h-near,rgb(0x48295b));
        }
        center(132,94,229,"D U S K",24,paper);break;
    }
    game.artwork.resize(w*h);
    for(int y=0;y<h;y++)std::copy_n(pixels+y*pitch,w,game.artwork.data()+y*w);
    game.tried=true;
}
static void checkBanner(){
    std::vector<u32> result;
    for(int orientation:{0,16,32,48}){
        unsigned char hdr[18]={};hdr[2]=2;hdr[12]=64;hdr[13]=1;hdr[14]=180;
        hdr[16]=24;hdr[17]=orientation;
        auto f=fopen("banner.tga","wb");assert(f);fwrite(hdr,1,18,f);
        for(int y=0;y<180;y++)for(int x=0;x<320;x++){
            fputc(46,f);fputc(x>=160?0:245,f);fputc(y<90?222:0,f);
        }
        fclose(f);assert(channels::banner("banner.tga",result));
        assert(result.size()==channels::width*channels::height);
        assert(result.front()==rgb(46+((orientation&16)?0:245*256)+((orientation&32)?222*65536:0)));
        f=fopen("banner.tga","wb");fwrite(hdr,1,18,f);fclose(f);
        assert(!channels::banner("banner.tga",result));
    }
}
}
int main(){
    using namespace fixture;
    for(int n=1;n<52;n++)for(int i=0;i<n;++i){
        for(int t:{-1,1}){
            int next=channels::move(i,n,0,0,t);
            assert(next>=0&&next<n);
            next=channels::move(i,n,0,t,0);assert(next>=0&&next<n&&next/12==i/12);
            next=channels::move(i,n,t,0,0);assert(next>=0&&next<n);
        }
    }
    assert(channels::move(11,14,1,0,0)==12&&channels::move(11,14,0,0,1)==13);
    assert(channels::move(2,10,0,1,0)==6&&channels::move(6,10,0,1,0)==9);
    checkBanner();
    std::vector<u32> buf(1312*720+2,0xdeadbeef);
    pitch=1312;pixels=buf.data()+1;
    std::vector<Game> games(9);
    const char* names[]={"Alpine","Orbit Odyssey","Blue Hour","Dash","Sound Lab","Meadow","Pixel Arcade","Rally 8","Dusk"};
    for(int i=0;i<9;++i){
        auto& g=games[i];g.id=g.expected=g.title=names[i];g.level=3;g.engine="0.4.30";
        art(i,g);
    }
    for(bool mode:{false,true}){
        dark=mode; es=true;
        assert(channels::saveSettings());dark=!mode;es=false;
        channels::readSettings();assert(dark==mode&&es);
        menu::background();menu::masthead(games[2].title,false);menu::clockShelf(std::time(nullptr));
        menu::controls(true,true,true);
        for(int i=0;i<12;i++)
            menu::channel(i<9?&games[i]:nullptr,channels::left+i%4*278,channels::top+i/4*162,i==2);
        assert(buf.front()==0xdeadbeef&&buf.back()==0xdeadbeef);
        for(int y=0;y<720;y++)for(int x=1280;x<1312;x++)assert(pixels[y*pitch+x]==0xdeadbeef);
        capture(dark?"dark.raw":"light.raw");
    }
    menu::background();cover(games[2],false);draw_profile(games[2],0,0,false,false);
    menu::center(640,665,1190,launcher_es::edit_controls,21,menu::ink);
    capture("profile.raw");
    auto file=std::fopen(channels::settingsFile,"wb");assert(file);
    std::fputs("unrecognized contents",file);std::fclose(file);
    assert(!channels::saveSettings());
    dark=true;es=false;channels::readSettings();assert(!dark&&es);
    std::puts("Channel paging, TGA orientation, theme and language persistence, backup and framebuffer bounds passed");
}
