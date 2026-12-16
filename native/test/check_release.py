"""Check a private Switch 2 build and the two independent CPU traces."""
import hashlib
from pathlib import Path
import re
import subprocess
import sys
import zipfile

sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from bundle import CODE, DEST, HOOKS, NRO, OUT, PFX, PREFIX, TRANSLATED, PATCH, NACP, VERSION

def check_elf():
    table=(TRANSLATED/'table.c').read_text()
    names=subprocess.check_output([PFX+'nm.exe', OUT/'nexo.elf'],text=True)
    symbols=set(re.findall(r' [tT] (\w+)$',names,re.M))
    guest=set(re.findall(r'\bf_[0-9A-F]{8}\b',table))
    imports=set(re.findall(r'\bimp_\w+',table))
    assert len(guest)==86431 and len(imports)==456
    assert 'f_02836384' not in symbols and 'f_028362A8' in symbols
    assert (guest|imports)<=symbols,sorted((guest|imports)-symbols)[:10]
    assert all(f'f_{s}_orig' in symbols for s in HOOKS if s!='029EB5C8')
    assert not re.search(r' [wW] imp_| U | hook_[0-9A-F]{8}| ppc_unimplemented|_ZN12debug_switch|_ZN6interp',names)
    print('ELF',len(guest),len(imports),len([i for i in imports if i.startswith('imp_gx2_')]))

def check_payload(full):
    assert NACP.read_bytes()[0x3060:0x3070].split(b'\0')[0]==VERSION.encode()
    with zipfile.ZipFile(PATCH,'r') as z:
        assert z.namelist()==[PREFIX+NRO.name,'ACTUALIZAR.txt']
        assert z.testzip() is None
        assert z.read(PREFIX+NRO.name)==NRO.read_bytes()
        assert z.read('ACTUALIZAR.txt').decode('utf-8')
    if '--patch-only' in sys.argv:
        return
    with zipfile.ZipFile(DEST,'r') as z:
        prefix=PREFIX+'game/'
        items=[s.split('  ',1) for s in (CODE.parent/'Archivos.sha256').read_text(encoding="utf-8-sig").splitlines()]
        expected={k:v for v,k in items}
        assert len(expected)==1492
        assert {prefix+k for k in expected}|{'LEEME.txt',PREFIX+NRO.name}==set(z.namelist())
        assert len(z.infolist())==1494 and all(e.file_size<2**32 for e in z.infolist())
        assert z.read(PREFIX+NRO.name)==NRO.read_bytes()
        z.read('LEEME.txt').decode('utf-8')
        if full:
            for k,v in expected.items():
                with z.open(prefix+k) as f:
                    if hashlib.file_digest(f,'sha256').hexdigest()!=v:raise ValueError(k)
        print('ZIP',len(z.infolist()),'payload SHA-256' if full else 'layout only')

def trace(name,end):
    data=(OUT/'qa'/name).read_text(errors='replace')
    steps=[tuple(map(int,m)) for m in re.findall(r'GX2 swaps=(\d+) draws=(\d+) TV=(\d+) DRC=(\d+)',data)]
    assert steps[-1][0]==end and all(a<b for a,b in zip(steps,steps[1:]))
    assert all(d>0 and tv>=n and pad>=n for n,d,tv,pad in steps)
    assert 'test-stop' not in data and '[fatal]' not in data.lower()
    assert '/EU/Spanish/message.msbt rb' in data
    print(name,steps[-1])
    return data

def check_dispatch():
    # Exit codes 65..79 are produced only after verifying the exact PPC state
    # in the old indirect dispatch. Exit zero validates the recovered target.
    report=(OUT/'qa/branch_4136.log').read_text().splitlines()
    assert len(report)==32
    for k,build in enumerate(('old','fixed')):
        for i in range(16):
            target=0x02836384+i*4
            rc=64+i if k==0 and i else 0
            assert report[16*k+i]==f'{build} case {i} target {target:08x} exit {rc} (expected {rc})'
    assert (OUT/'code_059.o').read_bytes()==(OUT/('symbols-'+VERSION)/'code_059.o').read_bytes()
    print('QEMU AArch64: 0.1.0 reproduced, 16/16 corrected destinations')

if __name__=='__main__':
    check_elf()
    check_payload('--full' in sys.argv)
    if '--traces' in sys.argv:
        check_dispatch()
        # Baseline from 0.1.0 supplies the save file for the new version.
        start=trace('pilot.log',10800)
        assert '[save] committed /vol/save/common/rp_savedata.dat' in start
        assert '/Common/demo/000.szs rb' in start
        level=trace('next011.log',5400)
        assert '/vol/save/common/rp_savedata.dat rb' in level
        assert '/Common/course_res_pack/1-1.szs rb' in level
        assert '/Common/distant_view/dv_Isiyama_3.szs rb' in level
