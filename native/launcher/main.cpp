// SPDX-License-Identifier: MPL-2.0
#include <switch.h>
#include "brand.h"
#include <dirent.h>
#include <cerrno>
#include <sys/stat.h>
#include <vector>
#include <cctype>
#include <cstring>
#include "../src/coffee_launch.h"
#include "font.inc"

using namespace coffee_launch;
using std::string;
#include "library.h"
#include "reports.h"
using coffee_library::Game;
using coffee_library::library;
static u32 *pixels,pitch;
constexpr u32 rgb(u32 c){return 0xff000000|((c&255)<<16)|(c&0xff00)|(c>>16);}
constexpr u32 bg=rgb(0x0c111c), panel=rgb(0x151f30),focus=rgb(0x203b55),white=rgb(0xf1f6fc),muted=rgb(0xa6b8cf),blue=rgb(0x66ccff);
static void box(int x,int y,int w,int h,u32 c){
    for(int j=y;j<y+h;j++)std::fill_n(pixels+j*pitch+x,w,c);
}
static void label(int x,int y,const string& s,int size=23,u32 col=white,int bound=1230){
    unsigned char codes[520];
    int count=0;
    for(size_t i=0;i<s.size()&&count<512;i++){
        unsigned ch=(unsigned char)s[i];
        if(ch>=192){
            unsigned cp=ch&31;
            while(i+1<s.size()&&(s[i+1]&192)==128)cp=(cp<<6)|(s[++i]&63);
            if(cp==0x2122||cp==0xae)continue;
            ch=cp<=255?cp:'?';
        }
        if(ch>=32&&ch<=255)codes[count++]=unsigned(ch-32);
    }
    const int goal=std::clamp(size,14,34);
    size=goal;
    int width=0;
    for(;;){
        width=0;
        for(int i=0;i<count;++i)width+=glyph[size-14][codes[i]].step;
        if(width<=bound-x||size<=std::max(15,goal-5))break;
        --size;
    }
    auto& font=glyph[size-14];
    if(width>bound-x){
        int dots=3*font['.'-32].step;
        while(count&&width+dots>bound-x)width-=font[codes[--count]].step;
        if(!count)return;
        for(int i=0;i<3;i++)codes[count++]='.'-32;
    }
    y+=(goal-size)/2;
    for(int i=0;i<count;++i){
        auto& g=font[codes[i]];
        for(int j=0;j<g.h;j++)for(int k=0;k<g.w;k++){
            unsigned a=atlas[g.offset+j*g.w+k];if(!a)continue;
            int dx=x+g.x+k,dy=y+g.y+j;
            if((unsigned)dx>=1280||(unsigned)dy>=720)continue;
            u32& d=pixels[dy*pitch+dx];
            d=0xff000000|((((col&0xff00ff)*a+(d&0xff00ff)*(256-a))>>8)&0xff00ff)|
                ((((col&0xff00)*a+(d&0xff00)*(256-a))>>8)&0xff00);
        }
        x+=g.step;
    }
}
static bool es;
static const char* tr(const char* en,const char* sp){return es?sp:en;}
// Preserve harvested sources and the bundled offline cache. Rotate only local products.
static const char* reset_cache(const Game& g){
    std::vector<string> sources;
    struct stat st{};
    for(auto leaf:{"shadercache_dksh_local.bin","shadercache_dksh_local_dual.bin","shadercache_dk_translations.bin"}){
        auto path=g.folder+leaf;
        if(!stat(path.c_str(),&st)){
            if(!S_ISREG(st.st_mode))return tr("Unexpected cache path","Ruta de caché inesperada");
            sources.push_back(path);
        }else if(errno!=ENOENT)return tr("Cannot read cache","No se puede leer la caché");
    }
    if(sources.empty())return tr("No local cache to rebuild","No hay caché local para reconstruir");
    for(int i=1;i<=99;++i){
        auto suffix=".coffee-"+std::to_string(i)+".bak";
        bool free=true;
        for(auto& path:sources)if(!stat((path+suffix).c_str(),&st)||errno!=ENOENT)free=false;
        if(!free)continue;
        size_t j=0;
        for(;j<sources.size();++j)
            if(std::rename(sources[j].c_str(),(sources[j]+suffix).c_str()))break;
        if(j==sources.size())return tr("Backup saved. Cache will rebuild as you play.","Copia guardada. La caché se regenerará al jugar.");
        bool restored=true;
        while(j){
            --j;if(std::rename((sources[j]+suffix).c_str(),sources[j].c_str()))restored=false;
        }
        return !restored?tr("Check cache backup files on SD","Comprueba los archivos .bak de la SD"):
           tr("Backup failed. Cache unchanged.","No se pudo guardar la copia. Caché sin cambios.");
    }
    return tr("No free backup slot","Sin espacio para más copias");
}
static const char* heading(int tab){
    switch(tab){
        case 0:return tr("Startup","Inicio");
        case 1:return tr("Picture","Imagen");
        case 2:return tr("Performance","Rendimiento");
        default:return tr("Last run","Última sesión");
    }
}
constexpr int pages[3][5]={{Mode,Ram,Layout,Diagnostics,Counter},
    {Scale,Filter,Shadows,Fxaa,-1},{Cap,Sync,Copies,Prefetch,-1}};
constexpr int rows[]={5,4,4,0};
static const char* title(int f){
    switch(f){
        case Mode:return tr("Load","Carga");
        case Ram:return tr("Preload limit","Límite de precarga");
        case Layout:return tr("Screen layout","Pantalla");
        case Diagnostics:return tr("Session report","Informe de sesión");
        case Counter:return tr("FPS counter","Contador FPS");
        case Scale:return tr("Internal resolution","Resolución interna");
        case Filter:return tr("Anisotropic filtering","Filtrado anisotrópico");
        case Shadows:return tr("Shadow maps","Mapas de sombras");
        case Fxaa:return tr("Anti-aliasing (FXAA)","Suavizado (FXAA)");
        case Cap:return tr("Frame rate limit","Límite de FPS");
        case Sync:return tr("Display sync","Sincronización");
        case Copies:return tr("Async vertex copies","Copia asíncrona de vértices");
        default:return tr("Parallel preload","Precarga en paralelo");
    }
}
static void adjust(Profile& p,int f,int direction,int level){
    // Max preload is a CP2 preset. Keep older builds on their original wire values.
    if(f==Mode&&level>=3){
        const int index=maximum(p)?1:p.mode?p.mode+1:0;
        const int next=(index+direction+7)%7;
        p.mode=next>1?next-1:0;
        if(next==1){p.ram=5;p.prefetch=0;}
        else if(p.ram==5)p.ram=0;
        return;
    }
    int& v=p.*member[f];
    int count=maxval[f]+1;
    if(f==Ram){
        if(p.mode==0&&p.prefetch)count=3;
        else if(level<3||p.mode!=0)count=5;
    }
    v=(std::min(v,count-1)+direction+count)%count;
    if(f==Prefetch&&v&&p.ram>2)p.ram=2;
}
static string value(int f){
    static const char* names[]={"Balanced","Quick","Files only","Shaders only","Verify files","Safe mode"};
    static const char* modos[]={"Equilibrada","Rápida","Solo archivos","Solo shaders","Verificar archivos","Modo seguro"};
    static const char* pantallas[]={"Predeterminada","TV","GamePad","Ventana flotante","Dividida"};
    const int v=cfg.*member[f];
    if(!available(cfg,f))return tr("Inactive","Inactivo");
    const auto normal=tr("Game default","Predeterminado");
    const auto automatic=tr("Automatic","Automático");
    switch(f){
        case Mode:if(maximum(cfg))return tr("Max preload","Precarga máxima");
            return es?modos[v]:names[v];
        case Ram:if(maximum(cfg))return tr("Available RAM","RAM disponible");
            if(cfg.mode==0&&cfg.prefetch)return v==1?"64 MiB":v==2?"128 MiB":tr("Auto (max. 128 MiB)","Auto (máx. 128 MiB)");
            return es&&!v?"Automático":ramnames[v];
        case Layout:return es?pantallas[v]:layouts[v];
        case Scale:if(v==1)return tr("Dynamic 75-100%","Dinámica 75-100%");return v?scales[v]:normal;
        case Cap:return v?std::to_string(caps[v])+" FPS":normal;
        case Sync:return v==2?tr("Request off","Solicitar sin VSync"):v==1?tr("Fixed sync","VSync fija"):automatic;
        case Filter:return v?std::to_string(aniso[v])+"x":normal;
        case Shadows:return v==1?"50%":v==2?"200%":normal;
        case Copies:case Fxaa:return v==1?tr("On","Sí"):v==2?tr("Off","No"):normal;
        default:return v?tr("On","Sí"):tr("Off","No");
    }
}
static const char* hint(int f){
    if(cfg.mode==5&&f>=Scale)return tr("Safe mode uses native scale and synchronous copies.","El modo seguro usa escala nativa y copias síncronas.");
    switch(f){
        case Mode:if(maximum(cfg))return tr("Loads as much as fits in RAM. The rest streams from SD.","Carga lo que cabe en RAM. El resto se lee desde la SD.");
            switch(cfg.mode){
            case 1:return tr("Skips optional warmup. Keeps first-run checks.","Omite la precarga opcional. Mantiene la primera revisión.");
            case 2:return tr("Selects files using read history. Skips shader warmup.","Elige archivos según el historial. Omite preparar shaders.");
            case 3:return tr("Prepares known shaders without preloading game files.","Prepara shaders conocidos sin precargar archivos.");
            case 4:return tr("Checks the inventory and file hashes on each start.","Comprueba el inventario y los archivos en cada inicio.");
            case 5:return tr("Native scale. No optional preload or graphics overrides.","Escala nativa sin precarga opcional ni mejoras gráficas.");
            default:return tr("Prepares known shaders and frequently used files.","Prepara shaders conocidos y archivos de uso frecuente.");
        }
        case Ram:if(!available(cfg,f))return tr("Choose Balanced or Files only to preload.","Elige Equilibrada o Solo archivos para precargar.");
            return tr("Maximum only. Leaves space for gameplay.","Es un máximo. El motor reserva memoria para jugar.");
        case Layout:return tr("Selects the TV or GamePad view at launch.","Selecciona la vista de TV o GamePad al arrancar.");
        case Diagnostics:return tr("Saves local JSON on normal exit. See Last run.","Guarda un JSON al salir. Consulta Última sesión.");
        case Counter:return tr("Shows the engine's frame counter while playing.","Muestra el contador del motor durante la partida.");
        case Scale:return tr("Scales compatible 3D surfaces. Higher values use more RAM.","Escala superficies 3D compatibles. Subirla consume más RAM.");
        case Filter:return tr("Sharpens compatible surfaces viewed at an angle.","Mejora las texturas compatibles vistas en ángulo.");
        case Shadows:return tr("Scales only compatible depth maps.","Ajusta solo mapas de profundidad compatibles.");
        case Fxaa:return tr("Smooths jagged edges where the scene pass allows it.","Suaviza bordes cuando la escena lo permite.");
        case Cap:return cfg.cap==2?tr("40 FPS may be uneven on a fixed 60 Hz screen.","A 40 FPS puede haber saltos en pantallas fijas de 60 Hz."):
            tr("Sets a ceiling. Games keep their own timing.","Fija un máximo. Cada juego conserva su propio ritmo.");
        case Sync:return tr("The display may require sync even when disabled.","La pantalla puede imponer sincronización al desactivarla.");
        case Copies:return tr("Uses a worker for compatible vertex transfers.","Usa un hilo auxiliar para transferir vértices compatibles.");
        default:return cfg.mode?tr("Only available with Balanced loading.","Disponible con la carga Equilibrada."):
            tr("After verification, reads up to 128 MiB during shader prep.","Tras verificar, lee hasta 128 MiB mientras prepara shaders.");
    }
}
static string metric(double value,int digits,const char* suffix=""){
    if(!(value>=0&&value<1e12))return "-";
    char s[64];std::snprintf(s,sizeof s,"%.*f%s",digits,value,suffix);return s;
}
static void show_report(const coffee_reports::Report& r){
    if(r.file.empty()){
        label(524,280,tr("No report yet","Aún no hay informes"),29);
        label(524,335,tr("Enable Session report in Startup and exit the game normally.","Activa Informe de sesión en Inicio y sal del juego con normalidad."),20,muted);
        return;
    }
    const char* labels[]={tr("Mean FPS","FPS medios"),tr("1% low (est.)","1% bajo (est.)"),tr("Over 50 ms","Más de 50 ms"),
        "p95","p99",tr("Session*","Sesión*"),tr("Peak memory*","Memoria máx.*"),tr("SD reads","Lecturas SD"),tr("RAM reads","Lecturas RAM"),
        tr("Warmup jobs","Compil. iniciales"),tr("In-game jobs","Al jugar"),tr("Load time","Carga")};
    const string values[]={metric(r.mean,1),metric(r.low,1),metric(r.spikes,0),
        metric(r.p95,1," ms"),metric(r.p99,1," ms"),metric(r.seconds/60,1," min"),
        metric(r.peak,0," MiB"),metric(r.sd,1," MiB"),metric(r.ram,1," MiB"),
        metric(r.prepared,0),metric(r.compiled,0),metric(r.load,1," s")};
    for(int i=0;i<12;i++){
        int x=522+i%3*239,y=226+i/3*82;
        label(x,y,labels[i],19,muted);
        label(x,y+24,values[i],27,i==0?blue:white);
    }
    label(520,557,tr("* Session includes startup. Memory is sampled.","* La sesión incluye el inicio. Memoria medida por muestreo."),19,muted);
    label(520,587,tr("Unresolved function lookups  ","Consultas de funciones sin resolver  ")+metric(r.missing,0),19,muted);
}
static void pill(int x,int y,int w,int h,int radius,u32 c){
    for(int j=0;j<h;j++){
        int gap=0,dy=std::max(0,radius-1-std::min(j,h-1-j));
        while((radius-gap)*(radius-gap)+dy*dy>radius*radius)++gap;
        box(x+gap,y+j,w-2*gap,1,c);
    }
}
static void brand(){
    draw_coffee_logo(pixels,pitch,42,28);
    label(112,29,"CoffeePort",34);
    label(320,42,"LAUNCHER  1.3.1",17,muted);
}
static void draw_library(std::vector<Game>& games,int sel){
    int top=std::clamp(sel-3,0,std::max(0,int(games.size())-5));
    label(44,118,tr("LIBRARY","BIBLIOTECA"),18,muted);
    label(342,118,std::to_string(sel+1)+" / "+std::to_string(games.size()),18,muted,439);
    for(int i=top;i<int(games.size())&&i<top+5;i++){
        auto& game=games[i];game.thumbnail();
        int y=164+(i-top)*91;bool active=i==sel;
        if(active)pill(40,y,408,82,13,focus);
        if(active)pill(40,y+16,4,50,2,blue);
        if(!game.icon.empty()){
            for(int j=0;j<64;j++){
                int edge=j<4||j>59?3:(j<7||j>56?1:0);
                std::copy_n(game.icon.data()+64*j+edge,64-2*edge,pixels+(y+9+j)*pitch+56+edge);
            }
        }else{
            pill(56,y+9,64,64,9,panel);
            label(73,y+23,"CP",22,blue);
        }
        label(136,y+11,game.title,21,active?white:rgb(0xd1deec),437);
        const string subtitle=game.legacy?tr("Update needed","Necesita actualización"):
            !game.ready()?tr("Check folder","Revisar carpeta"):tr("Engine  ","Motor  ")+game.engine;
        label(136,y+45,subtitle,18,!game.ready()?rgb(0xffcc79):active?blue:muted,437);
    }
    for(int i=0;i<int(games.size());i++)if((i<top||i>=top+5)&&!games[i].icon.empty()){
        std::vector<uint32_t>().swap(games[i].icon);games[i].tried=false;
    }
}
static void draw_profile(const Game& game,int tab,int row,bool editDock,bool dock){
    box(473,117,1,489,panel);
    label(516,113,game.title,27,white,1000);
    if(!game.ready()){
        if(game.legacy){
            label(517,201,tr("Update this port","Actualiza este port"),29,blue);
            label(518,258,tr("This build looks for its files outside games.","Esta versión busca los archivos fuera de games."),22);
            label(518,298,tr("Renaming the executable alone will not change that path.","Cambiar el nombre del ejecutable no cambia esa ruta."),21,muted);
            label(518,377,tr("1. Back up the entire game folder.","1. Guarda una copia de la carpeta completa."),21);
            label(518,418,tr("2. Generate an update for this edition in CoffeePort for PC.","2. Genera una actualización de esta edición en CoffeePort para PC."),21);
            label(518,459,tr("3. Match the folder name in the update and replace the NRO.","3. Usa el nombre de carpeta de la actualización y sustituye el NRO."),21);
        }else{
            label(517,201,tr("Check the installation folder","Revisa la carpeta de instalación"),29,blue);
            label(518,267,tr("This executable expects the following folder inside games.","Este ejecutable necesita esta carpeta dentro de games."),21);
            pill(514,320,720,70,12,panel);
            label(532,337,game.expected,24,blue,1216);
            label(518,427,tr("Check the edition before renaming the whole folder.","Comprueba la edición antes de renombrar la carpeta completa."),21);
            label(518,468,tr("Keep different copies and their saves separate.","Mantén separadas las distintas copias y sus partidas."),21,muted);
        }
        label(518,546,tr("Keep game and save together. Press R3 after the update.","Conserva game y save juntos. Pulsa R3 al terminar."),21,blue);
        return;
    }
    if(!game.level){
        label(519,205,tr("Ready to play","Listo para jugar"),30,blue);
        label(519,261,tr("This version manages loading automatically.","Esta versión gestiona la carga automáticamente."),22);
        pill(514,330,715,196,16,panel);
        label(538,354,tr("Want to change loading or show FPS?","¿Quieres cambiar la carga o ver los FPS?"),24);
        label(538,407,tr("Create an update for this game in CoffeePort 0.4.24 on PC.","Crea una actualización del juego en CoffeePort 0.4.24 para PC."),20,muted,1207);
        label(538,449,tr("Replace the matching NRO. Keep your game and saves.","Sustituye el NRO de esta edición. Conserva los datos y partidas."),20,muted,1207);
        return;
    }
    const auto type=editDock?tr("Docked","En base"):tr("Handheld","Portátil");
    pill(1016,111,213,40,12,editDock==dock?focus:panel);
    label(1034,119,"L / R     "+string(type),19,editDock==dock?blue:muted);
    const int starts[]={519,666,810,1047};
    for(int i=0;i<4;i++){
        label(starts[i],170,heading(i),21,i==tab?blue:muted);
    }
    box(515,206,716,2,panel);box(starts[tab],205,tab==2?140:tab==3?126:82,3,blue);
    if(tab==3){
        static string previous;
        static coffee_reports::Report report;
        if(previous!=game.folder){report=coffee_reports::latest(game.folder);previous=game.folder;}
        show_report(report);return;
    }
    for(int i=0;i<rows[tab];i++){
        const int f=pages[tab][i];int y=228+i*61;
        bool selected=i==row,enabled=available(cfg,f);
        if(selected)pill(511,y,722,55,10,focus);
        else box(523,y+56,697,1,panel);
        label(530,y+11,title(f),22,selected?blue:enabled?white:muted,875);
        if(selected&&enabled){label(882,y+11,"<",22,blue);label(1195,y+11,">",22,blue);}
        label(910,y+11,value(f),21,selected?white:enabled?blue:muted,1194);
    }
    label(519,555,hint(pages[tab][std::max(row,0)]),20,muted);
    if(editDock==dock&&tab==0&&row<=0){
        if(game.level<3)label(519,588,tr("Update this port with CoffeePort 0.4.24 to unlock Max preload.","Actualiza el port con CoffeePort 0.4.24 para usar Precarga máxima."),18,blue);
        else if(maximum(cfg))label(519,588,tr("Reserves memory for play. Startup can take longer.","Reserva memoria para jugar. El inicio puede tardar más."),18,blue);
        else label(519,588,row<0?tr("X   Choose how to load, including Max preload","X   Elige la carga, incluida la precarga máxima"):tr("< >   Choose a loading mode, then A to save","< >   Elige la carga y pulsa A para guardar"),18,blue);
    }
    if(editDock!=dock)label(519,588,tr("Editing the other profile. Launch uses the current mode.","Editas el otro perfil. Al jugar se usa el modo actual."),18,blue);

}
int main(){
    padConfigureInput(1,HidNpadStyleSet_NpadStandard);
    PadState pad{};padInitializeDefault(&pad);
    Framebuffer fb{};
    if(R_FAILED(framebufferCreate(&fb,nwindowGetDefault(),1280,720,PIXEL_FORMAT_RGBA_8888,2)))return 1;
    if(R_FAILED(framebufferMakeLinear(&fb))){framebufferClose(&fb);return 1;}
    coffee_library::Status status;
    auto games=library(status);int sel=0,row=-1,tab=0;
    bool dock=appletGetOperationMode()==AppletOperationMode_Console,editDock=dock;
    string notice;bool confirming=false;
    auto reload=[&](){
        if(games.empty()||!games[sel].ready())return;
        const auto& g=games[sel];
        cfg=load(g.folder,editDock);
        if(g.level<3&&maximum(cfg)){
            Profile backup;
            cfg=read(g.folder+path(editDock)+".bak",backup)&&!maximum(backup)?backup:Profile{};
        }
    };
    reload();int refresh=3;
    while(appletMainLoop()){
        padUpdate(&pad);auto b=padGetButtonsDown(&pad);
        if(b&HidNpadButton_Plus)break;
        if(b){refresh=3;notice.clear();}
        if(b&HidNpadButton_Minus)es=!es;
        int dy=!!(b&HidNpadButton_AnyDown)-!!(b&HidNpadButton_AnyUp);
        int dx=!!(b&HidNpadButton_AnyRight)-!!(b&HidNpadButton_AnyLeft);
        int step=!!(b&HidNpadButton_ZR)-!!(b&HidNpadButton_ZL);
        if(confirming){
            if(b&HidNpadButton_X){confirming=false;notice=reset_cache(games[sel]);}
            else if(b&HidNpadButton_B)confirming=false;
        }else if(b&HidNpadButton_B){if(row<0)break;row=-1;reload();}
        else if(row<0 && (b&HidNpadButton_StickR)){
            const string selected=games.empty()?"":games[sel].id;
            games=library(status);
            sel=0;
            for(int i=0;i<int(games.size());i++)if(games[i].id==selected){sel=i;break;}
            reload();
            if(status.clean())
                notice=tr("Library refreshed","Biblioteca actualizada");
        }
        else if(!games.empty()){
            const auto& g=games[sel];
            if(row<0){
                if(dy){sel=(sel+dy+int(games.size()))%int(games.size());reload();}
                else if(!g.ready()){
                    if(b&(HidNpadButton_A|HidNpadButton_X|HidNpadButton_Y))
                        notice=tr("Launch and settings are disabled until the path matches.","Inicio y ajustes desactivados hasta que coincida la ruta.");
                }
                else if(g.level&&(b&(HidNpadButton_L|HidNpadButton_R))){editDock=!editDock;reload();}
                else if(g.level&&(step||dx)){tab=(tab+(step?step:dx)+4)%4;}
                else if(g.level&&(b&HidNpadButton_Y))confirming=true;
                else if(g.level&&(b&HidNpadButton_X)){
                    if(tab==3)tab=0;
                    row=0;
                }else if(b&HidNpadButton_A){
                    if(!g.installed())notice=tr("Game files missing. Copy the full game package to the SD card.","Faltan datos. Copia el paquete completo del juego a la SD.");
                    else if(envHasNextLoad()&&R_SUCCEEDED(envSetNextLoad(g.file.c_str(),("\""+g.file+"\"").c_str())))break;
                    else notice=tr("Direct launch unavailable. Open the game from homebrew.","Arranque directo no disponible. Abre el juego desde homebrew.");
                }
            }else if(step&&g.level>=2){
                tab=(tab+step+3)%3;row=0;
            }else{
                row=(row+dy+rows[tab])%rows[tab];
                const int f=pages[tab][row];
                if(dx&&available(cfg,f))adjust(cfg,f,dx,g.level);
                if(b&HidNpadButton_Y){cfg={};notice=tr("Defaults restored. Press A to save the profile.","Valores iniciales restaurados. Pulsa A para guardar el perfil.");}
                if(b&HidNpadButton_A){
                    if(save(g.folder,editDock,cfg)){row=-1;notice=tr("Profile saved","Perfil guardado");}
                    else notice=tr("Could not save. Check the SD card.","No se pudo guardar. Comprueba la SD.");
                }
            }
        }
        bool current=appletGetOperationMode()==AppletOperationMode_Console;
        if(current!=dock){dock=current;if(row<0){editDock=dock;reload();}refresh=3;}
        if(refresh<=0){svcSleepThread(16000000);continue;}
        --refresh;
        u32 stride=0;pixels=(u32*)framebufferBegin(&fb,&stride);pitch=stride/4;
        if(!pixels)break;
        if(pitch<1280){framebufferEnd(&fb);break;}
        box(0,0,1280,720,bg);brand();
        label(837,44,dock?tr("Docked","En base"):tr("Handheld","Portátil"),20,muted);
        label(1080,44,es?"-   English":"-   Español",20,blue);
        box(41,98,1188,2,panel);
        if(games.empty()){
            pill(90,183,94,77,12,focus);
            pill(90,170,44,28,8,focus);
            pill(90,195,94,65,10,blue);
            box(134,211,6,33,bg);box(120,225,34,6,bg);
            label(211,167,status.inaccessible?tr("Cannot open the games folder","No se puede abrir la carpeta de juegos"):
                tr("Your library is empty","Tu biblioteca está vacía"),34);
            label(212,222,tr("Copy each complete port folder to your microSD.","Copia la carpeta completa de cada port en tu microSD."),23,muted);
            pill(90,303,1096,83,14,panel);
            label(118,326,"SD   /   switch   /   CoffeePort   /   games",28,blue);
            label(91,427,tr("Keep the game folder name. The executable and game data go together.",
                         "Conserva el nombre del juego y guarda juntos el ejecutable y los datos."),22);
            label(91,473,tr("CoffeePort Desktop creates this layout when you extract the full ZIP.",
                         "El ZIP completo de CoffeePort para PC ya incluye esta estructura."),21,muted);
        }else{draw_library(games,sel);draw_profile(games[sel],tab,row,editDock,dock);}
        string statusLine=notice;
        if(statusLine.empty()&&row<0){
            if(status.inaccessible)statusLine=tr("Check the microSD and its write permissions.","Comprueba la microSD y sus permisos de escritura.");
            else if(status.nested)statusLine=tr("Extra folders detected. Extract the full ZIP at the root of the microSD.","Hay carpetas de más. Extrae el ZIP completo en la raíz de la microSD.");
            else if(status.archives)statusLine=tr("Extract the full port ZIP at the root of the microSD.","Extrae el ZIP completo del port en la raíz de la microSD.");
            else if(status.loose)statusLine=tr("Loose NRO detected. Copy its complete folder with game/code and game/content.","Hay un NRO suelto. Copia su carpeta completa con game/code y game/content.");
            else if(status.raw)statusLine=tr("Wii U source detected. Create a port in CoffeePort for PC first.","Se detectó un juego de Wii U sin convertir. Crea el port en CoffeePort para PC.");
            else if(status.unsupported)statusLine=tr("Check for a missing, invalid or duplicate CoffeePort NRO.","Comprueba si falta el NRO de CoffeePort, está dañado o hay varios candidatos.");
            else if(status.incomplete)statusLine=tr("Incomplete folders skipped. Check game/code and game/content.","Se han omitido carpetas incompletas. Revisa game/code y game/content.");
        }
        label(43,616,confirming?tr("Back up local cache and rebuild during play?","¿Guardar copia de la caché local y regenerarla al jugar?"):statusLine,20,blue);
        box(41,653,1188,2,panel);
        label(43,668,confirming?tr("X   Confirm        B   Cancel","X   Confirmar        B   Cancelar"):games.empty()||!games[sel].ready()?tr("R3   Refresh library          B   Exit","R3   Actualizar biblioteca          B   Salir"):!games[sel].level?
          tr("A   Play          R3   Refresh          B   Exit","A   Jugar          R3   Actualizar          B   Salir"):row<0?
          tr("A   Play       X   Edit       ZL / ZR   Tabs       Y   Rebuild cache       R3   Refresh       B   Exit","A   Jugar      X   Editar      ZL / ZR   Pestañas      Y   Reconstruir caché      R3   Actualizar      B   Salir"):
          tr("< >   Adjust         ZL / ZR   Tabs         A   Save         Y   Defaults         B   Cancel","< >   Ajustar         ZL / ZR   Pestañas         A   Guardar         Y   Restaurar         B   Cancelar"),22);
        framebufferEnd(&fb);
    }
    framebufferClose(&fb);return 0;
}
