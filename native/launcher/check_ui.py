"""On the build host, run the launcher against a synthetic SD card. No games or private project inputs."""
import sys
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[2]))
from tests.test_community_services import ROOT, WW
from tests.test_launcher_reports import MAIN as METRICS_TEST
import tempfile,subprocess,struct,zlib
compiler=next((WW.parent/"Switch2-SDK/host").glob("llvm-mingw-*/bin/clang++.exe"))
qa=ROOT/'local/qa64'
src=ROOT/'native/launcher'
def screenshot(data):
    def chunk(tag, b):
        return struct.pack('>I',len(b))+tag+b+struct.pack('>I',zlib.crc32(tag+b)&0xffffffff)
    assert len(data)==1280*720*4
    rows=b''.join(b'\0'+data[i:i+5120] for i in range(0,len(data),5120))
    return (b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',1280,720,8,6,0,0,0))+
            chunk(b'IDAT',zlib.compress(rows,6))+chunk(b'IEND',b''))
seq=[0,8,16384,2048,2,2048,1024,1024,16,64,16,64,16,64,16,64,8192,64,16,64,16,64,16,64,8192,64,64,16,64,16,64,16,64,1,1,512,1024,2,8192,4096,256,2,1]
with tempfile.TemporaryDirectory(dir=qa) as tmp:
    t=Path(tmp)
    (t/"switch.h").write_text(r"""
#define COFFEE_MENU_TEST 1
#include <cstdint>
#include <cassert>
#include <cstdio>
#include <cstring>
using u32=uint32_t;
struct Framebuffer{};struct PadState{};
enum {HidNpadStyleSet_NpadStandard,PIXEL_FORMAT_RGBA_8888,AppletOperationMode_Console};
enum {HidNpadButton_A=1,HidNpadButton_B=2,HidNpadButton_Plus=4,HidNpadButton_Minus=8,HidNpadButton_AnyDown=16,HidNpadButton_AnyUp=32,HidNpadButton_AnyRight=64,HidNpadButton_AnyLeft=128,HidNpadButton_L=256,HidNpadButton_R=512,HidNpadButton_X=1024,HidNpadButton_Y=2048,HidNpadButton_ZL=4096,HidNpadButton_ZR=8192,HidNpadButton_StickR=16384,HidNpadButton_StickL=32768};
#define R_FAILED(x) (x)
#define R_SUCCEEDED(x) (!(x))
void padConfigureInput(int,int){} void padInitializeDefault(PadState*){} void padUpdate(PadState*){}
int nwindowGetDefault(){return 0;}int framebufferCreate(Framebuffer*,int,int,int,int,int){return 0;}
int framebufferMakeLinear(Framebuffer*){return 0;}
static int step=0;
static int seq[]={SEQ};
constexpr int total=sizeof(seq)/sizeof(int);
int appletGetOperationMode(){return 0;}bool appletMainLoop(){assert(step<total);return true;}
int padGetButtons(PadState*){return 0;}
int padGetButtonsDown(PadState*){
    if(::step==2)assert(!std::rename("staged","sd/switch/CoffeePort/games/Sample Title"));
    return seq[step++];
}
bool envHasNextLoad(){return step==total;}
int envSetNextLoad(const char* p,const char* a){assert(!strcmp(p,"sd/switch/CoffeePort/games/Sample Title/Sample Title.nro"));assert(a[0]=='"' && a[strlen(a)-1]=='"');return 0;}
void svcSleepThread(int){}
static u32 mem[1280*720+2];
void* framebufferBegin(Framebuffer*,u32* pitch){*pitch=1280*4;return mem+1;}
void framebufferEnd(Framebuffer*){assert(!mem[0]&&!mem[1280*720+1]);
    if(::step==1||step==3||step==18||step==27||step==34||step==39||step==2||step==40) {
        char path[80];sprintf(path,"frame%d.raw",step);
        auto file=fopen(path,"wb");fwrite(mem+1,4,1280*720,file);fclose(file);
    }
}
void framebufferClose(Framebuffer*){assert(step==total);}
""".replace("SEQ",",".join(map(str,seq))))
    main=(src/"main.cpp").read_text(encoding="utf-8").replace("library(status)",'library(status,"sd/switch/CoffeePort/games")')
    main=main.replace("int sel=0,row=-1,tab=0;",'int sel=0,row=-1,tab=0;assert(!status.inaccessible && games.empty());')
    main=main.replace("sel=0;\n            for",'''sel=0;
            assert(games.size()==1&&games[0].level==2&&games[0].title=="Sample Title");
            games[0].thumbnail();assert(games[0].icon.size()==4096);
            for''')
    (t/"probe.cpp").write_text(main,encoding="utf-8")
    (t/'sd/switch').mkdir(parents=True)
    (t/'staged/game/code').mkdir(parents=True)
    (t/'staged/game/content').mkdir()
    (t/'staged/game/code/demo.rpx').write_bytes(b"fixture")
    (t/'staged/game/content/resource').write_bytes(b"sample")
    (t/'staged/save').mkdir()
    (t/'staged/save/test').write_bytes(b'keep')
    for name in ('shadercache_dksh_local.bin','shadercache_dksh.bin','shadercache_gl.bin'):
        (t/'staged'/name).write_bytes(b"keep")
    data=bytearray(128)
    data[16:20]=b'NRO0'
    ro=b'foo\0[coffeeport] %s, CoffeePort 0.4.22, build %s %s\0sdmc:/switch/CoffeePort/games/Sample Title\0'
    icon=(qa/'CoffeePort.jpg').read_bytes()
    meta=b"Sample Title".ljust(0x4000,b'\0')
    ase=struct.pack("<4sIQQQQ",b"ASET",0,40,len(icon),40+len(icon),len(meta))
    struct.pack_into("<II",data,40,128,len(ro))
    struct.pack_into("<I",data,24,128+len(ro))
    (t/'staged/Sample Title.nro').write_bytes(data+ro+ase+icon+meta)
    # A complete port outside games must never populate the library.
    import shutil
    shutil.copytree(t/'staged',t/'sd/switch/Sample Title')
    (t/"sample.cpp").write_text(METRICS_TEST)
    subprocess.run([compiler,"-std=c++20","-static","-pthread","-I",ROOT/"native/src","-I",src,"sample.cpp","-o","sample.exe"],cwd=t,check=True)
    subprocess.run([t/"sample.exe","write"],cwd=t/"staged",check=True)
    subprocess.run([compiler,"-std=c++20","-static","-I",t,"-I",qa,"-I",src,"-I",WW/"runtime/third_party/stb","probe.cpp","-o","probe.exe"],cwd=t,check=True)
    subprocess.run([t/"probe.exe"],cwd=t,check=True,timeout=18)
    configs=list(t.rglob('*.cfg'))
    for raw in t.glob("*.raw"):
        (qa/(raw.stem+".png")).write_bytes(screenshot(raw.read_bytes()))
    assert len(configs)==1 and configs[0].read_text().strip()=='CP2 0 1 1 1 1 1 2 1 1 1 1 1 1', [c.read_text() for c in configs]
    root=configs[0].parent
    assert (root/'shadercache_dksh_local.bin.coffee-1.bak').read_bytes()==b"keep"
    assert all((root/name).read_bytes()==b"keep" for name in ('shadercache_dksh.bin','shadercache_gl.bin'))
    assert not list(t.rglob('coffee-dock.cfg'))
    assert (root/'save/test').read_bytes()==b"keep" and root.parent.name=='games'
    assert not list((t/'sd/switch/Sample Title').glob("*.cfg"))
    print('Host UI OK, empty library, rescan, NACP + icon, %d events, full profile, two modes and next-load paths'%len(seq),root.name)
    # Load every supported preset on a new dedicated build, save Max, relaunch.
    base_header=(t/"switch.h").read_text().replace('if(::step==2)assert(!std::rename("staged","sd/switch/CoffeePort/games/Sample Title"));','')
    ui=(src/"main.cpp").read_text(encoding="utf-8").replace("library(status)",'library(status,"sd/switch/CoffeePort/games")')
    old_header=(t/"switch.h").read_text()
    for version,level,events in (("0.1.9",0,"0,8,1024,64,2048,2,1"),("0.1.10",3,"0,1024,64,8,1,1")):
        newer=ro.replace(b"0.4.22",version.encode())
        struct.pack_into("<II",data,40,128,len(newer))
        struct.pack_into("<I",data,24,128+len(newer))
        (root/"Sample Title.nro").write_bytes(data+newer+ase+icon+meta)
        configs[0].unlink(missing_ok=True)
        (t/"switch.h").write_text(base_header.replace(",".join(map(str,seq)),events))
        probe=ui.replace("int sel=0,row=-1,tab=0;",f"int sel=0,row=-1,tab=0;assert(games.size()==1&&games[0].level=={level});")
        probe=probe.replace("padConfigureInput(1,", """
        for(int level:{2,3})for(int d:{-1,1})for(int mode=0;mode<6;mode++){
            Profile test;test.mode=mode;
            for(int i=0;i<36;i++){
                for(int f:{Ram,Prefetch,Mode}){
                    if(available(test,f))adjust(test,f,d,level);
                    assert(valid(test)&&(level>=3||test.ram<=4));
                }
            }
        }
        padConfigureInput(1,""")
        (t/"probe.cpp").write_text(probe,encoding="utf-8")
        subprocess.run([compiler,"-std=c++20","-static","-I",t,"-I",qa,"-I",src,"-I",WW/"runtime/third_party/stb","probe.cpp","-o","probe.exe"],cwd=t,check=True)
        subprocess.run([t/"probe.exe"],cwd=t,check=True,timeout=18)
        if level==0:
            assert not configs[0].exists()
            (qa/"automatic.png").write_bytes(screenshot((t/"frame2.raw").read_bytes()))
        else:
            assert configs[0].read_text().strip()=="CP2 0 5 0 0 0 0 0 0 0 0 0 0 0"
            (qa/"maximum.png").write_bytes(screenshot((t/"frame3.raw").read_bytes()))
        assert (root/"save/test").read_bytes()==b"keep"
        print(version,"load controls OK")
    (t/"switch.h").write_text(old_header)
    # A complete port moved into games should be visible even when the engine
    # would still try to load its old location. No play, edit, or cache actions.
    legacy=root.with_name("Nexo-00050000DEADBEEF")
    root.rename(legacy)
    oldro=b'\0, Nexo 0.4.17, build %s %s\0sdmc:/switch/Nexo-00050000DEADBEEF\0'
    struct.pack_into("<II",data,40,128,len(oldro))
    struct.pack_into("<I",data,24,128+len(oldro))
    (legacy/"Sample Title.nro").write_bytes(data+oldro+ase+icon+meta)
    probe=(src/"main.cpp").read_text(encoding="utf-8").replace("library(status)",'library(status,"sd/switch/CoffeePort/games")')
    probe=probe.replace("int sel=0,row=-1,tab=0;",'int sel=0,row=-1,tab=0;assert(games.size()==1&&games[0].legacy&&!games[0].ready());')
    probe=probe.replace("bool current=appletGetOperationMode()", "assert(row<0&&!confirming);bool current=appletGetOperationMode()")
    (t/"probe.cpp").write_text(probe,encoding="utf-8")
    header=(t/"switch.h").read_text().replace('if(::step==2)assert(!std::rename("staged","sd/switch/CoffeePort/games/Sample Title"));','')
    header=header.replace(",".join(map(str,seq)),"0,8,1,1024,2048,16384,4")
    header=header.replace("return step==total;","assert(false);return false;")
    (t/"switch.h").write_text(header)
    before={f.name:f.read_bytes() for f in legacy.iterdir() if f.is_file()}
    subprocess.run([compiler,"-std=c++20","-static","-I",t,"-I",qa,"-I",src,"-I",WW/"runtime/third_party/stb","probe.cpp","-o","probe.exe"],cwd=t,check=True)
    subprocess.run([t/"probe.exe"],cwd=t,check=True,timeout=18)
    (qa/'legacy.png').write_bytes(screenshot((t/'frame2.raw').read_bytes()))
    assert before=={f.name:f.read_bytes() for f in legacy.iterdir() if f.is_file()}
    assert (legacy/"save/test").read_bytes()==b"keep"
    print("Moved legacy port detected. Launch, edit, and cache reset blocked.")

    # Drive a second, larger library through the real input loop.
    for i in range(13):
        game_folder=root.parent/f"Tile {i:02d}"
        shutil.copytree(legacy,game_folder)
        title=game_folder.name.encode()
        code=ro.replace(b"Sample Title",title)
        struct.pack_into("<II",data,40,128,len(code))
        struct.pack_into("<I",data,24,128+len(code))
        (game_folder/"Sample Title.nro").write_bytes(data+code+ase+icon+title.ljust(0x4000,b'\0'))
    # The moved legacy port sorts before the tiles. Navigate to the partial
    # page, change the theme, visit the report, return, then rescan.
    events="0,32768,512,64,1024,4096,2,16384,256,4"
    header=base_header.replace(",".join(map(str,seq)),events)
    (t/"switch.h").write_text(header)
    probe=ui.replace("bool current=appletGetOperationMode()", """
        static bool initial=dark;
        if(::step==1)assert(games.size()==14);
        if(::step==2)assert(initial!=dark);
        if(::step==3)assert(sel==12);
        if(::step==4)assert(sel==13);
        if(::step==5)assert(row==0&&tab==0);
        if(::step==6)assert(row>=0&&tab==3);
        if(::step==7||::step==8)assert(row<0&&sel==13);
        if(::step==9)assert(sel==1);
        bool current=appletGetOperationMode()""")
    (t/"probe.cpp").write_text(probe,encoding="utf-8")
    command=[compiler,"-std=c++20","-O2","-static","-I",t,"-I",qa,"-I",src,"-I",WW/"runtime/third_party/stb","probe.cpp","-o","probe.exe"]
    subprocess.run(command,cwd=t,check=True)
    subprocess.run([t/"probe.exe"],cwd=t,check=True,timeout=18)
    assert all(f.read_bytes()==b"keep" for f in (root.parent).glob("*/save/test"))
    (t/"probe.cpp").write_text(ui.replace("int main(int argc,char** argv){","int runLauncher(int argc,char** argv){")+'\n#include "check_channels.inc"\n',encoding="utf8")
    subprocess.run(command,cwd=t,check=True)
    subprocess.run([t/"probe.exe"],cwd=t,check=True,timeout=18)
    for name in ("light","dark","profile"):
        (qa/(name+".png")).write_bytes(screenshot((t/(name+".raw")).read_bytes()))

    # Re-enter the actual menu with the shortcut still down. The capability
    # crosses a scanner block boundary, while the path and title contain spaces.
    legacy_code=b"sdmc:/switch/CoffeePort/games/Tile 10\0, CoffeePort 0.4.34, build %s %s, CP_RETURN_V1\0"
    struct.pack_into("<II",data,40,128,len(legacy_code))
    struct.pack_into("<I",data,24,128+len(legacy_code))
    (root.parent/"Tile 10/Sample Title.nro").write_bytes(data+legacy_code+ase+icon+b"Tile 10".ljust(0x4000,b'\0'))
    target=root.parent/"Tile 12/Sample Title.nro"
    stamp=b", CoffeePort 0.4.36, build %s %s, CP_RETURN_V1, CP_SHORT_EXIT\0"
    code=b"sdmc:/switch/CoffeePort/games/Tile 12\0"
    code=code.ljust(256*1024-len(stamp)+6,b"\0")+stamp
    struct.pack_into("<II",data,40,128,len(code))
    struct.pack_into("<I",data,24,128+len(code))
    target.write_bytes(data+code+ase+icon+b"Tile 12".ljust(0x4000,b'\0'))
    shutil.copyfile(qa/"CoffeePort.nro", t/"launcher.nro")
    held="HidNpadButton_Plus|HidNpadButton_Minus"
    header=base_header.replace(",".join(map(str,seq)),f"{held},4,0,8,1")
    header=header.replace("int padGetButtons(PadState*){return 0;}",
                          "int padGetButtons(PadState*){return seq[step-1];}")
    header=header.replace("return step==total;", "return true;")
    header=header.replace("games/Sample Title/Sample Title.nro","games/Tile 12/Sample Title.nro")
    header=header.replace("assert(a[0]",r'''assert(!strcmp(a,"\"sd/switch/CoffeePort/games/Tile 12/Sample Title.nro\" \"--coffee-return-v1-en\""));assert(a[0]''')
    (t/"switch.h").write_text(header)
    probe=ui.replace("coffee_return::installed();",
        '[] { auto* f=std::fopen("launcher.nro","rb");assert(coffee_return::is_launcher(f));std::fclose(f);return true;}();')
    probe=probe.replace("channels::readSettings();","channels::readSettings();es=true;")
    probe=probe.replace("bool current=appletGetOperationMode()", """
        assert(sel==13);
        assert(games[sel].supportsReturn && games[sel].shortReturn);
        assert(es==(::step<4));
        assert(games[11].supportsReturn && !games[11].shortReturn);
        assert(!games[12].supportsReturn && !games[12].shortReturn);
        bool current=appletGetOperationMode()""")
    (t/"probe.cpp").write_text(probe,encoding="utf-8")
    subprocess.run(command,cwd=t,check=True)
    subprocess.run([t/"probe.exe","--coffee-resume-v1","Tile 12"],cwd=t,check=True,timeout=18)
    (qa/"return.png").write_bytes(screenshot((t/"frame3.raw").read_bytes()))
    assert all(f.read_bytes()==b"keep" for f in (root.parent).glob("*/save/test"))
    print("Return handoff, selected page, held buttons, language, launcher identity and version marker OK")
