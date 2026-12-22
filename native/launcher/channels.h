// SPDX-License-Identifier: MPL-2.0
#pragma once
// The launcher owns these two preferences. Never write into a title folder.
namespace channels {
constexpr int columns=4, rows=3, capacity=columns*rows;
constexpr int width=264,height=148, gutter=14;
constexpr int left=(1280-width*columns-gutter*(columns-1))/2, top=83;
#ifdef COFFEE_MENU_TEST
constexpr auto settingsFile="sd/switch/CoffeePort/menu.ini";
#else
constexpr auto settingsFile="sdmc:/switch/CoffeePort/menu.ini";
#endif
inline bool preferences(const string& file,bool& night,bool& spanish){
    FILE* f=std::fopen(file.c_str(),"rb");if(!f)return false;
    char data[10]{};
    const auto n=std::fread(data,1,sizeof data,f);std::fclose(f);
    if(n!=8||std::memcmp(data,"CP1 ",4)||data[5]!=' '||data[7]!='\n'||
       (data[4]!='0'&&data[4]!='1')||(data[6]!='0'&&data[6]!='1'))return false;
    night=data[4]=='1';spanish=data[6]=='1';return true;
}
inline void readSettings(){
    if(!preferences(settingsFile,dark,es)&&!preferences(string(settingsFile)+".bak",dark,es))
        preferences(string(settingsFile)+".new",dark,es);
}
inline bool saveSettings(){
    const string file=settingsFile,tmp=file+".new",bak=file+".bak";
    bool previousDark,previousEs;
    struct stat s{};
    bool exists=stat(file.c_str(),&s)==0;
    if(exists&&(!S_ISREG(s.st_mode)||!preferences(file,previousDark,previousEs)))return false;
    if(stat(tmp.c_str(),&s)==0){
        if(!preferences(tmp,previousDark,previousEs)||std::remove(tmp.c_str()))return false;
    }
    FILE* f=std::fopen(tmp.c_str(),"wb");if(!f)return false;
    bool ok=std::fprintf(f,"CP1 %d %d\n",dark?1:0,es?1:0)==8;
    if(std::fclose(f)!=0||!ok){std::remove(tmp.c_str());return false;}
    if(exists){
        if(stat(bak.c_str(),&s)==0&&(!preferences(bak,previousDark,previousEs)||std::remove(bak.c_str()))){
            std::remove(tmp.c_str());return false;
        }
        if(std::rename(file.c_str(),bak.c_str())){std::remove(tmp.c_str());return false;}
    }
    if(!std::rename(tmp.c_str(),file.c_str()))return true;
    if(exists)std::rename(bak.c_str(),file.c_str());
    std::remove(tmp.c_str());return false;
}
inline int move(int index,int total,int dx,int dy,int turn){
    if(total<2)return 0;
    int page=index/capacity, pageCount=(total+capacity-1)/capacity;
    if(turn){
        int next=(page+turn+pageCount)%pageCount;
        return std::min(total-1,next*capacity+index%capacity);
    }
    if(dx)return (index+dx+total)%total;
    if(!dy)return index;
    int start=page*capacity, count=std::min(total-start,capacity);
    int column=index%columns, line=(index-start)/columns;
    int full=(count+columns-1)/columns;
    int target=(line+dy+full)%full;
    return start+std::min(count-1,target*columns+column);
}
// Uncompressed 24/32-bit TGA artwork, if present in an existing port.
// Decode at most one scanline at a time, keeping only the channel-sized image.
inline bool banner(const string& file,std::vector<u32>& result){
    FILE* f=std::fopen(file.c_str(),"rb");if(!f)return false;
    struct Close { FILE* f; ~Close(){std::fclose(f);} } close{f};
    unsigned char hdr[18];
    if(std::fread(hdr,1,18,f)!=18||hdr[1]||hdr[2]!=2||(hdr[17]&0xc0)||
       (hdr[16]!=24&&hdr[16]!=32))return false;
    int w=hdr[12]+256*hdr[13],h=hdr[14]+256*hdr[15],size=hdr[16]/8;
    if(w<width||h<height||w>1920||h>1080||std::abs(w*9-h*16)>32)return false;
    int bytes=w*size,start=18+hdr[0];
    if(std::fseek(f,0,SEEK_END)||std::ftell(f)<start+h*bytes)return false;
    std::vector<unsigned char> row(bytes);
    std::vector<u32> view(width*height);
    for(int y=0;y<height;y++){
        int scan=(2*y+1)*h/(2*height);
        if(std::fseek(f,start+scan*bytes,SEEK_SET)||std::fread(row.data(),1,bytes,f)!=size_t(bytes))return false;
        for(int x=0;x<width;x++){
            int pos=(2*x+1)*w/(2*width);
            const auto* p=row.data()+pos*size;
            view[((hdr[17]&32)?y:height-y-1)*width+((hdr[17]&16)?width-x-1:x)]=
                rgb((unsigned(p[2])<<16)|(p[1]<<8)|p[0]);
        }
    }
    result.swap(view);return true;
}
inline void loadImage(Game& g){
    if(g.tried)return;
    if(!banner(g.folder+"game/meta/bootDrcTex.tga",g.artwork)&&
       !banner(g.folder+"game/meta/bootTvTex.tga",g.artwork))g.thumbnail();
    g.tried=true;
}
inline void retainPage(std::vector<Game>& games,int sel){
    for(int i=0;i<int(games.size());i++) {
        auto& g=games[i];
        if(i/capacity==sel/capacity) loadImage(g);
        else if(g.tried){
            std::vector<u32>().swap(g.icon);
            std::vector<u32>().swap(g.artwork);
            g.tried=false;
        }
    }
}
}
