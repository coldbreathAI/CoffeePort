# Credits and third-party components

[Back to CoffeePort](../README.md)

CoffeePort is an independent homebrew project maintained by **CoffeePort**. The project builds on work by the following authors and communities. This list describes where the components came from. Each component retains its own license and copyright notices.

## Recompilation and Wii U compatibility

| Project | Contribution |
| --- | --- |
| [OunceWakerHD](https://github.com/PalindromicBreadLoaf/OunceWakerHD) at `a11127f` | Runtime foundation, PowerPC translation, headers, disc reader and service declarations. CoffeePort adapts these for its desktop pipeline and multiple titles. |
| [NSMBU-Recomp](https://github.com/nsmbu-recomp/nsmbu-recomp) at `d35573d` | Source used in the dedicated runtime adaptation. |
| [Cemu](https://github.com/cemu-project/Cemu) and [ZArchive](https://github.com/Exzap/ZArchive) | Disc and WUA format references. The shader translator uses Cemu's Latte decompiler from the reference tree. |
| [devkitPro wut v1.9.2](https://github.com/devkitPro/wut/tree/0e216c360a305f2fa9ff7eca948132204bfc13ae) | Public declarations and symbols reformatted into CoffeePort's offline reference index. The original notice is preserved in the generated index. |
| [devkitPro wut-tools](https://github.com/devkitPro/wut-tools/tree/master/src/wuhbtool) | Reference for parsing WUHB packages. |

The Mozilla Public License 2.0 text for covered sources is retained in [native/LICENSE](../native/LICENSE) and [vendor/LICENSE](../vendor/LICENSE). Source headers identify the applicable terms for individual files.

## Console runtime and development tools

- [devkitPro](https://devkitpro.org/), devkitA64, GCC, GNU binutils, newlib and [switch-tools](https://github.com/switchbrew/switch-tools) provide the ARM64 compilation and NRO packaging tools.
- [libounce](https://github.com/ouncebrew/libounce), libnx, mimalloc and [drako3d](https://github.com/ouncebrew/drako3d) provide platform, allocation and graphics support.
- [UAM](https://github.com/devkitPro/uam), [UAM2](https://github.com/ouncebrew/uam2), Mesa, NAK, NIR, [glslang](https://github.com/KhronosGroup/glslang), SPIR-V and fmt support shader processing. The Windows tools also use LLVM-MinGW, Rust libraries, BLAKE3 and zlib.
- [Cisco OpenH264 2.7.0](https://github.com/cisco/openh264/releases/tag/v2.7.0) provides the automatic runtime's video decoder. The adapter uses a custom build from source.
- Other runtime dependencies include [Dear ImGui](https://github.com/ocornut/imgui), [Zstandard](https://github.com/facebook/zstd), [LZ4](https://github.com/lz4/lz4) and [stb_image](https://github.com/nothings/stb).

## Windows and interface

- Python, Qt for Python (PySide6 and Shiboken), Pillow, PyInstaller, PyCryptodome and python-zstandard support the desktop application and its packaging.
- [7-Zip](https://www.7-zip.org/) by Igor Pavlov and [CDecrypt 4.8](https://github.com/VitaSmith/cdecrypt/releases/tag/v4.8) by VitaSmith and contributors are independent conversion tools.
- CoffeePort uses its own vector logo on Windows and Switch 2. [Nunito](https://github.com/googlefonts/nunito) is by The Nunito Project Authors. [Lucide](https://lucide.dev/) includes work by Lucide Contributors and Cole Bemis. The launcher uses DejaVu Sans.

## Distribution review

The repository contains component-specific notices. A project-wide license for original work has yet to be declared. Keep the scope of each notice explicit and review the exact binaries, source obligations and Qt notices before any public release.

The Windows distribution keeps component notices alongside its tools and libraries. The launcher ZIP includes the DejaVu license. Keep these notices with the corresponding files. A source checkout excludes the prepared compiler binaries, runtime archives and generated games.
