# Building and testing CoffeePort

[Back to CoffeePort](../README.md)

The Windows installer includes a portable compiler for people creating ports. Building CoffeePort itself requires a separate development environment. The source checkout omits compiled tools, runtime archives, the prepared SDK and game data.

## Source checks

Run this from the repository root on Windows x64 with Python 3.13. It uses only the standard library. No SDK, console, game, engine kit or network connection is needed.

```powershell
py -3.13 -B -S -m unittest tests.test_wua tests.test_sd_layout tests.test_report tests.test_source_checkout tests.test_packaged_guides tests.test_locales
```

The 33 checks cover synthetic archives, SD layout, reporting, packaged guides, the catalog seal, Python logic and portable kit inventory. Do this before installing the development packages.

If a Windows checkout predates the line-ending fix, run `git ls-files --eol core/knowledge_catalog.json resources/es/catalog.json`. Both the index and the working file should show LF. If they differ, preserve your edits and test in a fresh clone. Never regenerate the seal just to accept an altered checkout.

## Desktop environment

```powershell
py -3.13 -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r requirements.txt
```

The full suite also uses native compilers, reference headers, tool binaries and the two release kits. Missing components can cause setup errors before a test runs. A source-only run of full discovery is not a release check. See the [architecture guide](ARCHITECTURE.md) for the boundaries between components.

## Source map

| Location | Responsibility |
| --- | --- |
| `gui.py`, `coffee_*.py`, `studio.py` | Windows interface, previews, settings and progress |
| `core/` | Importers, translation, linking, package verification, diagnostics and the fix catalog |
| `vendor/` | PowerPC translation helpers, readers, headers and the service declaration index |
| `native/src/` | Runtime services, rendering, input, asset loading and metrics |
| `native/launcher/` | Switch 2 library, settings, session viewer and packaging |
| `native/shader_host/` | Windows shader translation and compilation helpers |
| `resources/` | Application translations, package guides and third-party notices |
| `tools/` and `tests/` | Build tooling, installer sources, checks and regression fixtures |

## Language resources

English is the source language. The Spanish resources for the [desktop](../resources/es/desktop.json), [installer](../resources/es/SetupStrings.cs), [launcher](../resources/es/launcher_ui.inc), [reports](../resources/es/reports.json) and [diagnostics](../resources/es/diagnostics.json) live under `resources/es/`. The [test fixtures](../tests/fixtures/es/expectations.json) keep their own expected values. Older project filenames and session log markers are part of the file format. Keep those literal values intact when revising a translation.

The [change catalog](../core/knowledge_catalog.json) and [Spanish entries](../resources/es/catalog.json) share stable IDs. The release check covers both files. The installer also verifies the message files against the checkout.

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

The launcher uses PowerShell 7 (`pwsh.exe`), devkitA64, libounce, the Switch tools, `stb_image.h`, Pillow, the layered CoffeePort SVG icon and DejaVu Sans with its license. The build script can copy the font and license from an Ubuntu 24.04 WSL installation. Otherwise stage both files in `local/qa64/` as `DejaVuSans.ttf` and `DejaVu-LICENSE.txt` first. The host UI check uses LLVM-MinGW and simulated controller input.

```powershell
.\.venv\Scripts\python.exe -B native\launcher\build.py
.\.venv\Scripts\python.exe -B native\launcher\check_ui.py
.\.venv\Scripts\python.exe -B native\launcher\package.py
```

Inspect the resulting ZIP under the sibling `outputs/` directory. It should contain one launcher NRO, an empty `games/` folder, documentation, the icon source and notices, a font license and a checksum.

## Release inputs

The following inputs are required for a release build. Obtain them through the maintainer's approved development environment. The two packaged kits and the older rebuild baseline have different roles.

| Role | Release | Directory under `local/engines/` |
| --- | --- | --- |
| Automatic | 0.4.23 | `db36a2a753fd1c831ae19c15ad4da4deb38fe47ac9dead17e31fc38e1e8135a5` |
| Dedicated | 0.1.10 | `62ee4e18c0539c66475c167369d42e23085a430c8741a6962a318f2cbaa2f8da` |
| Rebuild baseline | Development only | `04337a0c50e14801380da1cd45633722be23d7d71a2895616c12a926715e3250` |

- **Runtime kits.** Each kit lives in `local/engines/<manifest SHA-256>/`. The two release hashes are pinned in `core/edition.py`. Both engine rebuild scripts require the existing game-free baseline named by their `BASE` constants and the reference build's compilation database. The source checkout alone cannot regenerate that baseline.
- **Portable tools.** The packager reads `local/portable/manifest.json` and verifies each listed file. `tools/portable_kit.py` assembles a kit from a prepared SDK and `local/portable-notices/`. It requires an unused destination.
- **Windows helpers.** Stage the archive reader, standalone converter and shader helpers listed in [the packager](../tools/pack.py) in the corresponding `tools/` subdirectories with their notices. The shader helpers need the matching Cemu sources, LLVM-MinGW, glslang and prepared UAM2 and Mesa host dependencies. The automatic runtime also uses an OpenH264 decoder built for the target.
- **Installer.** The Windows setup builder uses the .NET Framework x64 C# compiler, PyInstaller and the original UI assets. Setup targets .NET Framework 4.8.

To assemble a **new** portable toolchain, first stage both release kits and the license texts named in [portable_kit.py](../tools/portable_kit.py). The SDK layout also needs the associated source notices under `Switch2-SDK/src/`. Use an explicit SDK path to avoid a legacy local setting. The default destination `local/portable/` must be absent. To test alongside an existing kit, pass a fresh directory with `--output` and validate that candidate separately.

```powershell
.\.venv\Scripts\python.exe -B tools\portable_kit.py --sdk '..\Switch2-SDK\msys64\opt\devkitpro'
.\.venv\Scripts\python.exe -B -c "from core import portable; print(portable.verify())"
```

The verification command checks the default kit. A matching inventory does not imply byte-identical builds. Compare archive contents and build inputs when hashes differ.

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

The packager creates `local/candidateCoffee/CoffeePort-Setup-0.4.24.exe` and refuses to overwrite an existing installer. Verify the extracted payload and check the launcher and a port separately on hardware. Host tests can check code paths and package structure. They cannot measure console performance.

Keep local build directories, compiled games, converted inputs, logs, saves and SDK artifacts out of commits. Preserve the [third-party notices](../resources/THIRD_PARTY_NOTICES.txt) with the components they describe.
