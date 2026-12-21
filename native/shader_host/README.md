# CoffeePort shader translator

This Windows x64 helper uses the Latte decompiler to generate candidate
pixel and vertex shaders in GLSL. The [desktop compiler](../../core/shader_native.py)
can turn supported candidates into DKSH programs for the automatic runtime.
The console can compile additional variants during play when a texture layout,
vertex program, render target or other draw state changes.
Vertex candidates use the same default viewport transform as GX2 at startup.
Games that later request window-space positions still compile their own variants.

## Build

From the project directory, run the following command in PowerShell.

```powershell
& .\.venv\Scripts\python.exe -B native\shader_host\build.py
```

The local build uses the OunceWakerHD source tree and LLVM-MinGW UCRT
x64. Set `NEXO_REFERENCE` to a different tree or `COFFEEPORT_HOST_BIN` to
the directory containing `clang++.exe` and `llvm-readobj.exe`. The output
is `local/shaderhost/coffee-shaders.exe`. The script checks the imported DLLs.
The executable needs only Windows system libraries. The Cemu and fmt sources
come from the reference tree and retain their upstream licenses.

## File protocol

Use an empty, private working directory per invocation. Start the helper
without arguments after writing `input.dat`. Every integer is an unsigned
32-bit little-endian value. The GPU program itself is a raw byte stream.

* The input begins with ASCII `CPS2`. Each record holds the program size
  in bytes, a mode and texture word, all 41 register words from GX2PixelShader and the
  exact program bytes. The size must be divisible by 8 and between 8 and
  262144. Up to 65536 records are accepted. EOF terminates the stream.
  Bit 0 holds the uniform mode, bits 1 to 18 flag volume texture slots 0 to 17,
  and higher bits must be zero. Legacy `CPS1` accepts only the uniform mode.
* For vertex candidates, the alternative magic is `CVS1`. Each record holds
  the byte length followed by a raw Gfx2 7.1 file, up to 4 MiB. The block
  sequence must be 3, 5, 6, 7, 1. The program and attribute layouts are
  checked before translating the two representative fetch configurations.
* On exit code 0, read `output.dat`. ASCII `CGL1` is followed by one entry
  per pixel record or two per vertex record, in input order. Vertex entries
  are always float first, packed second. Each entry holds the GLSL byte count and the
  uncompressed UTF-8 bytes, without a terminator. An empty entry represents
  a skipped program. Each source is limited to 4 MiB.
* On any other exit code, discard the entire batch, including any partial
  output. Remove the working directory after processing. The helper leaves
  the original input untouched.

The candidate state uses triangles, a single RGBA8 UNORM target and
noninteger 2D textures by default. For Gfx2 7.1 pixel programs, validated
sampler declarations can specify 3D textures instead. Latte then receives
the texture dimension before translating sample instructions. A second pass can infer cube-map units from the
first translation. The packed layout uses normalized RGBA8 for colors,
signed normalized bytes for normals and tangents, and half-precision pairs
for two-component texture coordinates. Other attributes stay full precision.
Both layouts use the runtime's compact fetch decoder. Keep source hashing
and cache encoding in the caller.
