"""Build the standalone launcher with the local Switch 2 SDK."""
import subprocess
import sys
from pathlib import Path
from PIL import ImageFont

src = Path(__file__).resolve().parent
sys.path.insert(0,str(src.parent))
import port

out=src.parents[1]/"local/qa64"
out.mkdir(parents=True,exist_ok=True)
dk=port.DK
sdk=dk/"libounce"
tools=dk/"tools/bin"
def run(*args):
    subprocess.run(args,cwd=out,check=True)
font_path=out/"DejaVuSans.ttf"
if not font_path.is_file():
    import shutil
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
run(port.PFX+"g++.exe",*maps,"-std=c++20","-O2","-mcpu=cortex-a78c+crypto","-mtp=soft","-fPIE","-D__SWITCH__","-D__SWITCH2__","-isystem",str(stb),"-I"+str(sdk/"include"),"-I"+str(out),"-L"+str(sdk/"lib"),"-specs="+str(sdk/"switch.specs"),"-Wall","-Wextra","-Wno-missing-field-initializers",src/"main.cpp","-o","CoffeePort.elf","-lounce","-lm")
run(tools/"nacptool.exe","--create","CoffeePort Launcher","CoffeePort","1.3.1","CoffeePort.nacp")
run("pwsh.exe","-NoProfile","-NonInteractive","-File",src/"package_icon.ps1",out/"CoffeePort.jpg")
run(tools/"elf2nro.exe","CoffeePort.elf","CoffeePort.nro","--icon="+str(out/"CoffeePort.jpg"),"--nacp=CoffeePort.nacp")
