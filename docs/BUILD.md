# Building and testing CoffeePort

[Back to CoffeePort](../README.md)

The Windows installer includes a portable compiler for people creating ports. Building CoffeePort itself requires a separate development environment. The source checkout omits compiled tools, runtime archives, the prepared SDK and game data.

## Run a first check

Use Python 3.13 x64 and PowerShell on Windows. Run the following from the repository root.

```powershell
py -3.13 -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r requirements.txt
.\.venv\Scripts\python.exe -B -m unittest tests.test_wua tests.test_sd_layout tests.test_report
```

These tests use generated fixtures to check archive handling, title-folder selection, ZIP contents and reports. They require no console or commercial game. The full suite also checks the local toolchain and verified runtime manifests.

## Source map

| Location | Responsibility |
| --- | --- |
| `gui.py`, `coffee_*.py`, `studio.py` | Windows interface, previews, settings and progress |
| `core/` | Importers, translation, linking, package verification, diagnostics and the fix catalog |
| `vendor/` | PowerPC translation helpers, readers, headers and the service declaration index |
| `native/src/` | Runtime services, rendering, input, asset loading and metrics |
| `native/launcher/` | Switch 2 library, settings, session viewer and packaging |
| `native/shader_host/` | Windows shader translation and compilation helpers |
| `tools/` and `tests/` | Build tooling, installer sources, checks and regression fixtures |

## Prepare the native toolchain

The native scripts use an external OunceWakerHD source checkout and SDK. Set `NEXO_REFERENCE` to the checkout root. The environment variable retains its historical name. The scripts expect a sibling `Switch2-SDK` directory. A typical development layout is shown below.

```text
development/
├── CoffeePort/
├── OunceWakerHD/
│   ├── runtime/third_party/
│   └── build/switch2-dk/compile_commands.json
└── Switch2-SDK/
    ├── host/llvm-mingw-…/bin/
    └── msys64/opt/devkitpro/
        ├── devkitA64/
        ├── libounce/
        └── tools/bin/
```

```powershell
$env:NEXO_REFERENCE = (Resolve-Path -LiteralPath '..\OunceWakerHD').Path
```

The launcher uses devkitA64, libounce, the Switch tools, `stb_image.h`, Pillow, the CoffeePort SVG icon and DejaVu Sans with its license. The build script can copy the font and license from an Ubuntu 24.04 WSL installation. Otherwise stage both files in the script's output directory first. The host UI check uses LLVM-MinGW and simulated controller input.

```powershell
.\.venv\Scripts\python.exe -B native\launcher\build.py
.\.venv\Scripts\python.exe -B native\launcher\check_ui.py
.\.venv\Scripts\python.exe -B native\launcher\package.py
```

Inspect the resulting ZIP under the sibling `outputs/` directory. It should contain one launcher NRO, an empty `games/` folder, documentation, a font license and a checksum.

## Prepare the Windows build

The following inputs are required for a release build.

- **Runtime kits.** Each kit lives in `local/engines/<manifest SHA-256>/`. The two release hashes are pinned in `core/edition.py`. Both engine rebuild scripts require the existing game-free baseline named by their `BASE` constants and the reference build's compilation database. The source checkout alone cannot regenerate that baseline.
- **Portable tools.** The packager reads `local/portable/manifest.json` and verifies each listed file. `tools/portable_kit.py` assembles a kit from a prepared SDK and `local/portable-notices/`. It requires an unused destination.
- **Windows helpers.** Stage the required 7-Zip, CDecrypt and shader tools in the corresponding `tools/` subdirectories with their notices. The shader helpers need the matching Cemu sources, LLVM-MinGW, glslang and prepared UAM2 and Mesa host dependencies. The automatic runtime also uses an OpenH264 decoder built for the target.
- **Installer.** The Windows setup builder uses the .NET Framework x64 C# compiler, PyInstaller and the original UI assets. Setup targets .NET Framework 4.8.

When modifying a runtime, rebuild the affected kit with `native/auto_engine.py` or `native/dedicated_engine.py`. Review the manifest and its input hashes before updating `core/edition.py`. Add a regression test and a matching English and Spanish catalog entry. Use `tools/learn.py --seal` only after a deliberate, reviewed catalog or runtime change.

## Verify and package

Run these checks in a prepared build environment. Stop at the first failing command and inspect its output.

```powershell
$env:QT_QPA_PLATFORM = 'offscreen'
.\.venv\Scripts\python.exe -B tools\learn.py
.\.venv\Scripts\python.exe -B -m unittest discover -s tests
.\.venv\Scripts\ruff.exe check nexo.py studio.py gui.py coffee_home.py coffee_views.py coffee_theme.py tests core tools
.\.venv\Scripts\python.exe -B tools\setup\smoke.py
.\.venv\Scripts\python.exe -B tools\pack.py --installer
```

The packager creates `local/candidateCoffee/CoffeePort-Setup-0.4.23.exe` and refuses to overwrite an existing installer. Verify the extracted payload and check the launcher and a port separately on hardware. Host tests can check code paths and package structure. They cannot measure console performance.

Keep local build directories, compiled games, converted inputs, logs, saves and SDK artifacts out of commits. Preserve the [third-party notices](CREDITS.md) with the components they describe.
