"""Build the standalone launcher with the local Switch 2 SDK."""
import argparse
import shutil
import subprocess
import sys
from pathlib import Path
from PIL import ImageFont

src = Path(__file__).resolve().parent
sys.path.insert(0,str(src.parent))
import port

parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument("--updates", type=Path, help="Local-only reviewed update receipts in JSON format")
options=parser.parse_args()
qa=src.parents[1]/"local/qa64"
out=options.updates.resolve().parent/"launcher" if options.updates else qa
out.mkdir(parents=True,exist_ok=True)
extra=[]
if options.updates:
    from approvals import generate
    (out/"approved.inc").write_text(generate(options.updates),encoding="ascii")
    extra.append("-DCOFFEE_LOCAL_UPDATES=1")
    for filename in ("DejaVuSans.ttf", "DejaVu-LICENSE.txt"):
        if (qa/filename).is_file():
            shutil.copyfile(qa/filename, out/filename)
dk=port.DK
sdk=dk/"libounce"
tools=dk/"tools/bin"
def run(*args):
    subprocess.run(args,cwd=out,check=True)
font_path=out/"DejaVuSans.ttf"
if not font_path.is_file():
    shared=Path(r"\\wsl.localhost\Ubuntu-24.04\usr\share")
    shutil.copyfile(shared/"fonts/truetype/dejavu/DejaVuSans.ttf",font_path)
    shutil.copyfile(shared/"doc/fonts-dejavu-core/copyright",out/"DejaVu-LICENSE.txt")
bitmap=bytearray()
with (out/"font.inc").open("w") as f:
    f.write("struct Glyph {int x,y,w,h,step,offset;};static const Glyph glyph[21][224]={\n")
    for size in range(14,35):
        font=ImageFont.truetype(str(font_path),size)
        f.write("{\n")
        for n in range(32,256):
            c=chr(n) if n<127 or n>=160 else "?"
            m=font.getmask(c,mode="L")
            x,y,*_=font.getbbox(c)
            f.write("{%d,%d,%d,%d,%d,%d},\n"%(x,y,*m.size,round(font.getlength(c)),len(bitmap)))
            bitmap.extend(bytes(m))
        f.write("},\n")
    f.write("};\nstatic const unsigned char atlas[]={\n")
    for pos in range(0,len(bitmap),96):
        f.write(",".join(map(str,bitmap[pos:pos+96]))+",\n")
    f.write("};\n")
# GCC applies the last matching prefix first. Strip the home directory only
# as a fallback, and cover mixed separators in Windows header paths.
stb = port.WW / "runtime/third_party/stb"
prefixes = {
    variant
    for root in (port.HOME, port.ROOT, port.DK, port.WW, stb)
    for variant in (str(root), root.as_posix())
}
prefixes.update({
    str(port.WW) + "/runtime/third_party/stb",
    port.WW.as_posix() + r"\runtime\third_party\stb",
})
maps = [
    f"-ffile-prefix-map={prefix}=."
    for prefix in sorted(prefixes, key=lambda value: (len(value), value))
]
run(port.PFX+"g++.exe",*maps,*extra,"-std=c++20","-O2","-mcpu=cortex-a78c+crypto","-mtp=soft","-fPIE","-D__SWITCH__","-D__SWITCH2__","-isystem",str(stb),"-I"+str(sdk/"include"),"-I"+str(out),"-L"+str(sdk/"lib"),"-specs="+str(sdk/"switch.specs"),"-Wall","-Wextra","-Wno-missing-field-initializers",src/"main.cpp","-o","CoffeePort.elf","-lounce","-lm")
run(tools/"nacptool.exe","--create","CoffeePort Launcher","CoffeePort","1.4.2","CoffeePort.nacp")
run("pwsh.exe","-NoProfile","-NonInteractive","-File",src/"package_icon.ps1",out/"CoffeePort.jpg")
run(tools/"elf2nro.exe","CoffeePort.elf","CoffeePort.nro","--icon="+str(out/"CoffeePort.jpg"),"--nacp=CoffeePort.nacp")
