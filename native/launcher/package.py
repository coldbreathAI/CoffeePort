"""Make an empty, verifiable launcher distribution after build.py and check_ui.py."""
from pathlib import Path
from zipfile import ZipFile,ZIP_DEFLATED
import hashlib,re,struct,shutil,tempfile
project=Path(__file__).resolve().parents[2]
qa=project/'local/qa64'
out=project.parent/'outputs/CoffeePort-Launcher-1.4.1'
out.mkdir(parents=True,exist_ok=True)
data=(qa/'CoffeePort.nro').read_bytes()
assert b'NRO0'==data[16:20]
if b'sdmc:/switch/CoffeePort/updates/' in data:
    raise ValueError("A local launcher must never be distributed as the portable release")
base=struct.unpack_from('<I',data,24)[0]
assert data[base:base+4]==b'ASET'
off,length,meta,n=struct.unpack_from('<QQQQ',data,base+8)
assert data[base+off:base+off+length]==(qa/"CoffeePort.jpg").read_bytes()
def field(i,n):return data[base+meta+i:base+meta+i+n].split(b'\0')[0].decode()
assert field(0,512)=='CoffeePort Launcher' and field(0x200,256)=='CoffeePort' and field(0x3060,16)=='1.4.1'
# Only the old on-disk prefix and build marker are needed to identify moved ports.
assert b'nexo' not in data.lower().replace(b'sdmc:/switch/nexo-',b'').replace(b', nexo ',b'')
normalized = data.lower().replace(b'\\', b'/')
for forbidden in (b'sample title', b'/users/', b'documents/', b'/appdata/'):
    if forbidden in normalized:
        raise ValueError(f'Unexpected local reference in launcher: {forbidden!r}')
if re.search(rb'/[.][a-z0-9_-]+/', normalized):
    raise ValueError('Unexpected hidden directory in launcher')
assert b'sdmc:/switch/CoffeePort/games' in data
nro='switch/CoffeePort/CoffeePort.nro'
games='switch/CoffeePort/games/'
guides=project/'resources'
guide='\n'.join((guides/lang/'launcher.txt').read_text(encoding='utf-8') for lang in ('en','es'))
assert 'nexo' not in guide.lower()
artwork = {
    'artwork/NOTICE.txt': guides / 'artwork/NOTICE.txt',
    'artwork/COPYING': guides / 'artwork/COPYING',
    'artwork/CoffeePort.svg': project / 'coffee_assets/brand/CoffeePort.svg',
}
for source in artwork.values():
    if not source.is_file() or not source.stat().st_size:
        raise ValueError(f'Missing or empty artwork file: {source.name}')
z=out/'CoffeePort-Launcher-1.4.1.zip'
with ZipFile(z,'w',ZIP_DEFLATED,compresslevel=7) as f:
    f.writestr(nro,data)
    f.mkdir(games)
    f.writestr('LEEME.txt',guide.encode())
    f.write(qa/'DejaVu-LICENSE.txt','DejaVu-LICENSE.txt')
    for name, source in artwork.items():
        f.write(source, name)
    f.writestr('SHA256.txt',hashlib.sha256(data).hexdigest()+'  '+nro+'\n')
with ZipFile(z) as f,tempfile.TemporaryDirectory(dir=qa) as tmp:
    assert not f.testzip() and f.read(nro)==data
    expected = {nro, games, 'LEEME.txt', 'SHA256.txt', 'DejaVu-LICENSE.txt', *artwork}
    if sorted(f.namelist()) != sorted(expected):
        raise ValueError('Unexpected launcher ZIP contents')
    for name, source in artwork.items():
        if f.read(name) != source.read_bytes():
            raise ValueError(f'Changed artwork file in launcher ZIP: {name}')
    f.extractall(tmp)
    root=Path(tmp)/games
    assert root.is_dir() and not list(root.iterdir())
    assert len(list(Path(tmp).rglob('*.nro')))==1
    print(f.namelist())
for screen in ('light', 'dark', 'profile'):
    shutil.copyfile(qa/(screen+'.png'), out/(screen+'.png'))
print(z.resolve(),z.stat().st_size,hashlib.sha256(z.read_bytes()).hexdigest())
