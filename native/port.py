"""Build the private Nexo adaptation using our verified translation and local Switch 2 SDK."""
from pathlib import Path
import concurrent.futures as cf
import os,json,re,shlex,hashlib,subprocess,sys,shutil

ROOT=Path(__file__).resolve().parent
SRC=ROOT/'src'
HOME=Path.home()
WW=Path(os.getenv('NEXO_REFERENCE',HOME/'development/OunceWakerHD'))
DK=WW.parent/'Switch2-SDK/msys64/opt/devkitpro'
BIN=DK/'devkitA64/bin'
B=WW/'build/switch2-dk'
# Optional inputs for a maintainer rebuilding the legacy dedicated kit.
# Normal builds, including auto_engine, never open an old user workspace.
CODE=Path(os.environ.get("COFFEEPORT_DEDICATED_CODE",ROOT/"include"))
GAME=Path(os.environ.get("COFFEEPORT_DEDICATED_GAME",ROOT.parent/"local"/"dedicated-input"))
OUT=ROOT.parent/'local/native'
TRANSLATED=OUT/'regen-011'
OUT.mkdir(exist_ok=True,parents=True)
os.environ.update(DEVKITPRO=DK.as_posix(),DEVKITA64=(DK/'devkitA64').as_posix(),
                  PATH=os.pathsep.join(map(str,[BIN,DK/'tools/bin',DK.parent.parent/'usr/bin',os.getenv('PATH','')])))
PFX=(BIN/'aarch64-none-elf-').as_posix()
RPXSHA='1faa7ce3e07de9376a0495f95f32331c910282397e3eb7551bf714a6aba2a285'
HOOKS=['02B3BE30','024D76FC','029EB5C8','024E27C4','024E2B88','024F0028','024F026C','0250EF20','025CF2B0','0252FB74','0252DC34']


def runtime_labels_es():
    """Load Spanish repair labels shared by both runtime manifests."""
    source = ROOT.parent / "resources" / "es" / "runtime.json"
    return json.loads(source.read_text(encoding="utf-8"))


def run(args,log=None):
    if log is None:
        return subprocess.run(args,cwd=OUT,check=True)
    with (OUT/log).open('wb') as f:
        p=subprocess.run(args,cwd=OUT,stdout=f,stderr=subprocess.STDOUT)
    if p.returncode:
        print('FAILED',log,(OUT/log).read_text(errors='replace')[:1000],flush=True)
        return False
    return True

def prepare():
    if hashlib.sha256((GAME/'code/red-pro2.rpx').read_bytes()).hexdigest()!=RPXSHA:
        raise ValueError('Unexpected RPX file')
    h=hashlib.sha256((CODE/'libgamecode.a').read_bytes()).hexdigest()
    if h!='94577b1b630d9611596003a1319bfd5e94890e88a2a0c08215b43a788de3ea5b':
        raise ValueError('Code verification failed')
    (OUT/'patched').mkdir(exist_ok=True)
    info=json.loads((CODE/'translation.json').read_text())
    if not (TRANSLATED/'translation.json').exists():
        sys.path.insert(0,str(ROOT.parent))
        from core.translate import generate
        generate(GAME/'code/red-pro2.rpx',TRANSLATED,'000500001014B800',RPXSHA)
    regen=json.loads((TRANSLATED/'translation.json').read_text())
    if regen['sha256']!=RPXSHA or regen['functions']!=86431:raise ValueError('Unexpected translation profile')
    # Validate that the only generated changes are the rejoined function, its
    # declaration and dispatch table. Reuse unchanged ARM64 units bit-for-bit.
    generated={f.name:hashlib.sha256(f.read_bytes()).hexdigest() for f in TRANSLATED.iterdir() if f.suffix in ('.h','.c')}
    changed={k for k,h in info['integrity'].items() if generated.get(k)!=h}
    if changed!={'code_059.c','funcs.h','table.c'} or generated.keys()!=info['integrity'].keys():raise ValueError(changed)
    unit=(TRANSLATED/'code_059.c').read_text()
    if 'void f_02836384(' in unit or not all('case 0x%08Xu: goto L_%08X;'%(x,x) in unit for x in range(0x02836384,0x028363C4,4)):
        raise ValueError('Incomplete jump table')
    hits=set()
    files=[]
    pat=re.compile(r'void f_('+'|'.join(HOOKS)+r')\(Cpu\* __restrict c\) \{')
    for file in sorted([*CODE.glob('code_*.c'),CODE/'table.c']):
        raw=file.read_bytes()
        if hashlib.sha256(raw).hexdigest()!=info['integrity'][file.name]:raise ValueError(file.name)
        if file.name in changed:raw=(TRANSLATED/file.name).read_bytes()
        s=raw.decode()
        def rewrite(m):
            hits.add(m[1])
            return 'void f_'+m[1]+'_orig(Cpu* __restrict c) {'
        fixed=pat.sub(rewrite,s)
        if fixed!=s or file.name in changed:
            dest=OUT/'patched'/file.name
            if not dest.exists() or dest.read_bytes()!=fixed.encode():dest.write_bytes(fixed.encode())
            files.append(file.stem+'.o')
    if hits!=set(HOOKS):raise ValueError(set(HOOKS)-hits)
    lib=OUT/'base.a'
    shutil.copyfile(CODE/'libgamecode.a',lib)
    run([PFX+'ar.exe','d',lib,*files])
    print('Units to recompile',files,flush=True)
    (OUT/'replace.json').write_text(json.dumps(files))

def fix(path):
    return (path.replace('/c/'+WW.as_posix()[3:]+'/runtime/src',SRC.as_posix())
         .replace('/c/'+WW.as_posix()[3:]+'/runtime/include',(ROOT/'include').as_posix())
         .replace('/c/'+WW.as_posix()[3:]+'/build/gen',CODE.as_posix())
         .replace('/c/Users/','C:/Users/').replace('/opt/devkitpro',DK.as_posix()))

def params():
    commands=json.loads((B/'compile_commands.json').read_text())
    item=next(x for x in commands if x['file'].endswith('/runtime/src/core.cpp'))
    args=shlex.split(item['command'])
    args=[fix(p) for p in args[:args.index('-o')] if p not in ['-g','-DPPC_BASE_REG=1','-ffixed-x28','-DWWHD_EDITOR_MCP=1']]
    return [*args,'-DNEXO=1','-Wno-unused-parameter']

def compile_all(picks=None):
    flags=params()
    changed={str(f.relative_to(SRC).with_suffix('')).replace('\\','/') for f in SRC.rglob('*.cpp')
             if not (WW/'runtime/src'/f.relative_to(SRC)).is_file() or f.stat().st_size!=(WW/'runtime/src'/f.relative_to(SRC)).stat().st_size or f.read_bytes()!=(WW/'runtime/src'/f.relative_to(SRC)).read_bytes()}
    changed.update(['main','core','threads','hle/ax','hle/fs','hle/coreinit_mem','hle/coreinit_misc','hle/padscore','hle/system_stubs','platform/main_switch','platform/input_switch','platform/hostui_switch','gfx/deko/memory','gfx/deko/shader_manifest','platform/core_switch','mods/content'])
    (OUT/'changed.json').write_text(json.dumps(sorted(changed)))
    def job(name):
        file=SRC/(name+'.cpp')
        obj=OUT/(name.replace('/','_')+'.o')
        if picks and name not in picks:return True
        if not picks and obj.exists() and obj.stat().st_mtime>max(file.stat().st_mtime,Path(__file__).stat().st_mtime):return True
        print(name,flush=True)
        extra=['-include',str(WW/'runtime/third_party/cemu/cemu_shim.h')] if name.startswith(('gx2/','gfx/deko/')) else []
        return run(flags+extra+['-o',obj,'-c',file],obj.stem+'.log')
    def game(name):
        file=OUT/'patched'/(Path(name).stem+'.c')
        obj=OUT/name
        if picks or (obj.exists() and obj.stat().st_mtime>file.stat().st_mtime):return True
        return run([PFX+'gcc.exe','-I'+TRANSLATED.as_posix(),*('-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -ftls-model=local-exec -D__SWITCH__ -D__SWITCH2__ -DNDEBUG -ffunction-sections -fdata-sections -std=gnu11 -fPIC -fsigned-char -O1 -ffp-contract=off -fno-strict-aliasing -fwrapv -fomit-frame-pointer -Werror=implicit-function-declaration -fvisibility=hidden'.split()),'-c',file,'-o',obj],obj.stem+'.log')
    with cf.ThreadPoolExecutor(5) as pool:
        jobs=[pool.submit(job,n) for n in sorted(changed)]+[pool.submit(game,n) for n in json.loads((OUT/'replace.json').read_text())]
        return all([f.result() for f in jobs])

def link():
    changed=set(json.loads((OUT/'changed.json').read_text()))
    old=shlex.split((B/'CMakeFiles/wwhd.dir/link.txt').read_text())
    flags=[fix(s) for s in old[1:old.index('CMakeFiles/wwhd.dir/runtime/src/aspect.o')] if not 'section-ordering' in s and s!='-g']
    direct=[]; opt=[]
    for token in old:
        if not token.endswith('.o'):continue
        name=token.removeprefix('CMakeFiles/wwhd.dir/runtime/src/')[:-2]
        if name in changed:continue
        # A library member's static constructors run even if its menu is never opened.
        # Do not import the previous game's editor, hooks, save states or overlay.
        if name in {'interp','savestate','platform/debug_switch','overlay/overlay','platform/overlay_switch','platform/one_screen_switch'}:continue
        if name.startswith(('mods/','editor/','story_','platform/editor','interp_','guest_builtin')) and name not in {'mods/mod_hash','mods/archive','mods/mod_archive','mods/mod_paths','mods/file_io'}:continue
        if name in ['guest_addr_identity','platform/overlay_switch','platform/one_screen_switch'] or name.startswith(('mods/','editor/','overlay/','platform/','motion/','gfx/','hle/','gx2/')) or name.startswith('CMakeFiles/wwhd.dir/generated/'):
            opt.append(B/token)
        elif token.startswith('CMakeFiles/deko_shaders') or name in ('runtime_error_bridge',):
            direct.append(B/token)
        else:opt.append(B/token)
    # Archive members are selected by actual symbol references. Only Mario's code supplies game functions.
    archive=OUT/'support.a'
    if not archive.exists() or (OUT/'support.txt').read_text().splitlines()!=[p.as_posix() for p in opt]:
        archive.unlink(missing_ok=True)
        (OUT/'support.txt').write_text('\n'.join(p.as_posix() for p in opt))
        run([PFX+'ar.exe','rcs',archive,'@support.txt'])
    direct+=[OUT/(n.replace('/','_')+'.o') for n in sorted(changed)]
    direct+=[OUT/n for n in json.loads((OUT/'replace.json').read_text())]
    for n in ['platform/thread_heap_switch','platform/sm_session_switch2']:
        p=B/'CMakeFiles/wwhd.dir/runtime/src'/(n+'.o')
        if p.is_file():direct.append(p)
    libs=[fix(x) if x.startswith(('-','/')) else (B/x).as_posix() for x in old[old.index('libgamecode.a')+1:]]
    args=[*flags,'-Wl,-Map=nexo.map,--gc-sections','-o','nexo.elf',*[p.as_posix() for p in direct],'-Wl,--start-group','base.a','support.a',*libs,'-Wl,--end-group']
    (OUT/'link.rsp').write_text('\n'.join('"'+x+'"' for x in args))
    return run([PFX+'g++.exe','@link.rsp'],'link.log')

if __name__=='__main__':
    args=sys.argv[1:]
    if 'prep' in args:prepare()
    if 'compile' in args and not compile_all(args[args.index('only')+1:] if 'only' in args else None): sys.exit(1)
    if 'link' in args and not link():sys.exit(1)
